#include "core/WindowsSmtcAdaptor.h"

#include <QBuffer>
#include <QFileInfo>
#include <QImage>
#include <QMetaObject>
#include <QPointer>
#include <QtConcurrent>
#include <algorithm>
#include <atomic>
#include <functional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidlbase.h>
#include <roapi.h>
#include <shcore.h>
#include <shlwapi.h>
#include <systemmediatransportcontrolsinterop.h>
#include <windows.foundation.h>
#include <windows.media.h>
#include <windows.storage.streams.h>
#include <winstring.h>
#endif

namespace music {

#ifdef Q_OS_WIN

namespace {

using namespace ABI::Windows::Foundation;
using namespace ABI::Windows::Media;
using namespace ABI::Windows::Storage::Streams;

template <typename T>
void safeRelease(T *&ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

class ScopedHString {
public:
    ScopedHString() = default;
    explicit ScopedHString(const QString &str) {
        if (!str.isEmpty()) {
            const auto *utf16 = reinterpret_cast<const WCHAR *>(str.utf16());
            WindowsCreateString(utf16, static_cast<UINT32>(str.size()), &m_hstr);
        }
    }
    explicit ScopedHString(const wchar_t *literal) {
        if (literal && literal[0] != L'\0') {
            WindowsCreateString(literal, static_cast<UINT32>(wcslen(literal)), &m_hstr);
        }
    }
    ~ScopedHString() {
        if (m_hstr) {
            WindowsDeleteString(m_hstr);
        }
    }
    ScopedHString(const ScopedHString &) = delete;
    ScopedHString &operator=(const ScopedHString &) = delete;

    HSTRING get() const { return m_hstr; }

private:
    HSTRING m_hstr = nullptr;
};

template <typename THandler, typename TSender, typename TArgs>
class SmtcEventHandler final : public THandler {
public:
    using Callback = std::function<void(TArgs *)>;

    explicit SmtcEventHandler(Callback cb)
        : m_callback(std::move(cb)) {}

    void invalidate() {
        m_alive.store(false, std::memory_order_release);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IAgileObject || riid == __uuidof(THandler)) {
            *ppv = static_cast<THandler *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = static_cast<ULONG>(m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1);
        if (n == 0) {
            delete this;
        }
        return n;
    }

    HRESULT STDMETHODCALLTYPE Invoke(TSender *, TArgs *args) override {
        if (m_alive.load(std::memory_order_acquire) && m_callback) {
            m_callback(args);
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> m_refCount{1};
    std::atomic<bool> m_alive{true};
    Callback m_callback;
};

using ButtonPressedHandler = SmtcEventHandler<
    ITypedEventHandler<SystemMediaTransportControls *, SystemMediaTransportControlsButtonPressedEventArgs *>,
    ISystemMediaTransportControls,
    ISystemMediaTransportControlsButtonPressedEventArgs>;

using PositionChangeHandler = SmtcEventHandler<
    ITypedEventHandler<SystemMediaTransportControls *, PlaybackPositionChangeRequestedEventArgs *>,
    ISystemMediaTransportControls,
    IPlaybackPositionChangeRequestedEventArgs>;

using ShuffleChangeHandler = SmtcEventHandler<
    ITypedEventHandler<SystemMediaTransportControls *, ShuffleEnabledChangeRequestedEventArgs *>,
    ISystemMediaTransportControls,
    IShuffleEnabledChangeRequestedEventArgs>;

using RepeatChangeHandler = SmtcEventHandler<
    ITypedEventHandler<SystemMediaTransportControls *, AutoRepeatModeChangeRequestedEventArgs *>,
    ISystemMediaTransportControls,
    IAutoRepeatModeChangeRequestedEventArgs>;

QByteArray encodeCoverForSmtc(const QString &coverPath) {
    if (coverPath.isEmpty() || !QFileInfo::exists(coverPath)) {
        return {};
    }
    QImage img(coverPath);
    if (img.isNull()) {
        return {};
    }
    constexpr int kMaxDim = 512;
    if (img.width() > kMaxDim || img.height() > kMaxDim) {
        img = img.scaled(kMaxDim, kMaxDim, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray out;
    QBuffer buf(&out);
    if (buf.open(QIODevice::WriteOnly)) {
        img.save(&buf, "JPG", 88);
    }
    return out;
}

} // namespace

struct WindowsSmtcService::Impl {
    bool roInitialized = false;
    bool registered = false;

    ISystemMediaTransportControls *smtc = nullptr;
    ISystemMediaTransportControls2 *smtc2 = nullptr;
    ISystemMediaTransportControlsDisplayUpdater *updater = nullptr;
    IRandomAccessStreamReferenceStatics *streamRefStatics = nullptr;

    // Keep backing stream alive so Windows Shell can read cover art asynchronously
    IRandomAccessStream *activeThumbStream = nullptr;
    IRandomAccessStreamReference *activeThumbRef = nullptr;

    ButtonPressedHandler *buttonHandler = nullptr;
    PositionChangeHandler *posHandler = nullptr;
    ShuffleChangeHandler *shuffleHandler = nullptr;
    RepeatChangeHandler *repeatHandler = nullptr;

    EventRegistrationToken buttonToken{};
    EventRegistrationToken posToken{};
    EventRegistrationToken shuffleToken{};
    EventRegistrationToken repeatToken{};
    bool hasButtonToken = false;
    bool hasPosToken = false;
    bool hasShuffleToken = false;
    bool hasRepeatToken = false;
};

WindowsSmtcService::WindowsSmtcService(PlayerController *controller, QObject *parent)
    : QObject(parent)
    , m_controller(controller)
    , m_impl(std::make_unique<Impl>()) {
    if (!m_controller) {
        return;
    }

    connect(m_controller, &PlayerController::currentTrackChanged, this, [this]() {
        updateMetadataAndThumbnail();
        updateNavigationAndModes();
        updatePlaybackStatus();
        updateTimeline(true);
    });
    connect(m_controller, &PlayerController::playbackStateChanged, this, [this]() {
        updatePlaybackStatus();
        updateNavigationAndModes();
        updateTimeline(true);
    });
    connect(m_controller, &PlayerController::durationChanged, this, [this]() {
        updateTimeline(true);
    });
    connect(m_controller, &PlayerController::positionChanged, this, [this]() {
        updateTimeline(false);
    });
    connect(m_controller, &PlayerController::seeked, this, [this]() {
        updateTimeline(true);
    });
    connect(m_controller, &PlayerController::shuffleChanged, this, [this]() {
        updateNavigationAndModes();
    });
    connect(m_controller, &PlayerController::repeatModeChanged, this, [this]() {
        updateNavigationAndModes();
    });
    connect(m_controller, &PlayerController::queueChanged, this, [this]() {
        updateNavigationAndModes();
    });
}

WindowsSmtcService::~WindowsSmtcService() {
    detach();
}

bool WindowsSmtcService::isRegistered() const {
    return m_impl && m_impl->registered;
}

bool WindowsSmtcService::attachToWindow(quintptr nativeWinId) {
    if (!m_impl || m_impl->registered || nativeWinId == 0) {
        return m_impl && m_impl->registered;
    }

    HWND hwnd = reinterpret_cast<HWND>(nativeWinId);
    if (!IsWindow(hwnd)) {
        return false;
    }

    const HRESULT roHr = RoInitialize(RO_INIT_SINGLETHREADED);
    if (roHr == S_OK) {
        m_impl->roInitialized = true;
    }

    ScopedHString smtcClass(L"Windows.Media.SystemMediaTransportControls");
    ISystemMediaTransportControlsInterop *interop = nullptr;
    HRESULT hr = RoGetActivationFactory(
        smtcClass.get(),
        __uuidof(ISystemMediaTransportControlsInterop),
        reinterpret_cast<void **>(&interop));
    if (FAILED(hr) || !interop) {
        detach();
        return false;
    }

    hr = interop->GetForWindow(
        hwnd,
        __uuidof(ISystemMediaTransportControls),
        reinterpret_cast<void **>(&m_impl->smtc));
    safeRelease(interop);
    if (FAILED(hr) || !m_impl->smtc) {
        detach();
        return false;
    }

    m_impl->smtc->get_DisplayUpdater(&m_impl->updater);
    m_impl->smtc->QueryInterface(
        __uuidof(ISystemMediaTransportControls2),
        reinterpret_cast<void **>(&m_impl->smtc2));

    ScopedHString rasRefClass(L"Windows.Storage.Streams.RandomAccessStreamReference");
    RoGetActivationFactory(
        rasRefClass.get(),
        __uuidof(IRandomAccessStreamReferenceStatics),
        reinterpret_cast<void **>(&m_impl->streamRefStatics));

    QPointer<WindowsSmtcService> self(this);

    m_impl->buttonHandler = new ButtonPressedHandler(
        [self](ISystemMediaTransportControlsButtonPressedEventArgs *args) {
            if (!args || !self) return;
            SystemMediaTransportControlsButton btn = SystemMediaTransportControlsButton_Play;
            if (FAILED(args->get_Button(&btn))) return;
            QMetaObject::invokeMethod(self, [self, btn]() {
                if (!self || !self->m_controller) return;
                switch (btn) {
                    case SystemMediaTransportControlsButton_Play:
                        self->m_controller->play();
                        break;
                    case SystemMediaTransportControlsButton_Pause:
                        self->m_controller->pause();
                        break;
                    case SystemMediaTransportControlsButton_Stop:
                        self->m_controller->stop();
                        break;
                    case SystemMediaTransportControlsButton_Next:
                        self->m_controller->next();
                        break;
                    case SystemMediaTransportControlsButton_Previous:
                        self->m_controller->previous();
                        break;
                    default:
                        break;
                }
            }, Qt::QueuedConnection);
        });
    if (SUCCEEDED(m_impl->smtc->add_ButtonPressed(m_impl->buttonHandler, &m_impl->buttonToken))) {
        m_impl->hasButtonToken = true;
    }

    if (m_impl->smtc2) {
        m_impl->posHandler = new PositionChangeHandler(
            [self](IPlaybackPositionChangeRequestedEventArgs *args) {
                if (!args || !self) return;
                TimeSpan ts{0};
                if (FAILED(args->get_RequestedPlaybackPosition(&ts))) return;
                const qint64 targetMs = std::max<qint64>(0, ts.Duration / 10000);
                QMetaObject::invokeMethod(self, [self, targetMs]() {
                    if (self && self->m_controller) {
                        self->m_controller->seek(targetMs);
                    }
                }, Qt::QueuedConnection);
            });
        if (SUCCEEDED(m_impl->smtc2->add_PlaybackPositionChangeRequested(m_impl->posHandler, &m_impl->posToken))) {
            m_impl->hasPosToken = true;
        }

        m_impl->shuffleHandler = new ShuffleChangeHandler(
            [self](IShuffleEnabledChangeRequestedEventArgs *args) {
                if (!args || !self) return;
                boolean enabled = FALSE;
                if (FAILED(args->get_RequestedShuffleEnabled(&enabled))) return;
                const bool val = (enabled != FALSE);
                QMetaObject::invokeMethod(self, [self, val]() {
                    if (self && self->m_controller) {
                        self->m_controller->setShuffle(val);
                    }
                }, Qt::QueuedConnection);
            });
        if (SUCCEEDED(m_impl->smtc2->add_ShuffleEnabledChangeRequested(m_impl->shuffleHandler, &m_impl->shuffleToken))) {
            m_impl->hasShuffleToken = true;
        }

        m_impl->repeatHandler = new RepeatChangeHandler(
            [self](IAutoRepeatModeChangeRequestedEventArgs *args) {
                if (!args || !self) return;
                MediaPlaybackAutoRepeatMode mode = MediaPlaybackAutoRepeatMode_None;
                if (FAILED(args->get_RequestedAutoRepeatMode(&mode))) return;
                QMetaObject::invokeMethod(self, [self, mode]() {
                    if (!self || !self->m_controller) return;
                    switch (mode) {
                        case MediaPlaybackAutoRepeatMode_Track:
                            self->m_controller->setRepeatMode(RepeatMode::RepeatOne);
                            break;
                        case MediaPlaybackAutoRepeatMode_List:
                            self->m_controller->setRepeatMode(RepeatMode::RepeatAll);
                            break;
                        case MediaPlaybackAutoRepeatMode_None:
                        default:
                            self->m_controller->setRepeatMode(RepeatMode::Off);
                            break;
                    }
                }, Qt::QueuedConnection);
            });
        if (SUCCEEDED(m_impl->smtc2->add_AutoRepeatModeChangeRequested(m_impl->repeatHandler, &m_impl->repeatToken))) {
            m_impl->hasRepeatToken = true;
        }
    }

    m_impl->registered = true;
    m_impl->smtc->put_IsEnabled(TRUE);
    m_impl->smtc->put_IsPlayEnabled(TRUE);
    m_impl->smtc->put_IsPauseEnabled(TRUE);
    m_impl->smtc->put_IsStopEnabled(TRUE);

    updateMetadataAndThumbnail();
    updateNavigationAndModes();
    updatePlaybackStatus();
    updateTimeline(true);
    return true;
}

void WindowsSmtcService::detach() {
    m_coverRequestGen.fetch_add(1, std::memory_order_acq_rel);
    if (!m_impl) {
        return;
    }

    if (m_impl->buttonHandler) m_impl->buttonHandler->invalidate();
    if (m_impl->posHandler) m_impl->posHandler->invalidate();
    if (m_impl->shuffleHandler) m_impl->shuffleHandler->invalidate();
    if (m_impl->repeatHandler) m_impl->repeatHandler->invalidate();

    if (m_impl->smtc) {
        if (m_impl->hasButtonToken) {
            m_impl->smtc->remove_ButtonPressed(m_impl->buttonToken);
            m_impl->hasButtonToken = false;
        }
        m_impl->smtc->put_PlaybackStatus(MediaPlaybackStatus_Closed);
        m_impl->smtc->put_IsEnabled(FALSE);
    }

    if (m_impl->smtc2) {
        if (m_impl->hasPosToken) {
            m_impl->smtc2->remove_PlaybackPositionChangeRequested(m_impl->posToken);
            m_impl->hasPosToken = false;
        }
        if (m_impl->hasShuffleToken) {
            m_impl->smtc2->remove_ShuffleEnabledChangeRequested(m_impl->shuffleToken);
            m_impl->hasShuffleToken = false;
        }
        if (m_impl->hasRepeatToken) {
            m_impl->smtc2->remove_AutoRepeatModeChangeRequested(m_impl->repeatToken);
            m_impl->hasRepeatToken = false;
        }
    }

    safeRelease(m_impl->buttonHandler);
    safeRelease(m_impl->posHandler);
    safeRelease(m_impl->shuffleHandler);
    safeRelease(m_impl->repeatHandler);

    safeRelease(m_impl->activeThumbRef);
    safeRelease(m_impl->activeThumbStream);
    safeRelease(m_impl->streamRefStatics);
    safeRelease(m_impl->updater);
    safeRelease(m_impl->smtc2);
    safeRelease(m_impl->smtc);

    if (m_impl->roInitialized) {
        RoUninitialize();
        m_impl->roInitialized = false;
    }
    m_impl->registered = false;
}

void WindowsSmtcService::updateMetadataAndThumbnail() {
    if (!m_impl || !m_impl->registered || !m_impl->updater || !m_controller) {
        return;
    }

    const auto track = m_controller->currentTrack();
    if (!track.has_value()) {
        m_lastCoverPath.clear();
        m_coverRequestGen.fetch_add(1, std::memory_order_acq_rel);
        safeRelease(m_impl->activeThumbRef);
        safeRelease(m_impl->activeThumbStream);
        m_impl->updater->ClearAll();
        m_impl->updater->Update();
        return;
    }

    m_impl->updater->put_Type(MediaPlaybackType_Music);

    IMusicDisplayProperties *musicProps = nullptr;
    if (SUCCEEDED(m_impl->updater->get_MusicProperties(&musicProps)) && musicProps) {
        const ScopedHString title(track->displayTitle());
        const ScopedHString artist(track->displayArtist());
        const QString albumArtistStr = track->albumArtist.trimmed().isEmpty()
                                           ? track->displayArtist()
                                           : track->albumArtist.trimmed();
        const ScopedHString albumArtist(albumArtistStr);

        musicProps->put_Title(title.get());
        musicProps->put_Artist(artist.get());
        musicProps->put_AlbumArtist(albumArtist.get());

        IMusicDisplayProperties2 *musicProps2 = nullptr;
        if (SUCCEEDED(musicProps->QueryInterface(__uuidof(IMusicDisplayProperties2),
                                                 reinterpret_cast<void **>(&musicProps2))) && musicProps2) {
            const ScopedHString albumTitle(track->displayAlbum());
            musicProps2->put_AlbumTitle(albumTitle.get());
            musicProps2->put_TrackNumber(static_cast<UINT32>(std::max(0, track->trackNumber)));
            safeRelease(musicProps2);
        }
        safeRelease(musicProps);
    }

    // Publish text metadata immediately without blocking on cover I/O
    if (track->coverPath != m_lastCoverPath) {
        m_lastCoverPath = track->coverPath;
        const quint64 gen = m_coverRequestGen.fetch_add(1, std::memory_order_acq_rel) + 1;

        if (track->coverPath.isEmpty()) {
            safeRelease(m_impl->activeThumbRef);
            safeRelease(m_impl->activeThumbStream);
            m_impl->updater->put_Thumbnail(nullptr);
            m_impl->updater->Update();
            return;
        }

        m_impl->updater->Update();

        const QString coverPathCopy = track->coverPath;
        QPointer<WindowsSmtcService> self(this);
        (void)QtConcurrent::run([self, coverPathCopy, gen]() {
            const QByteArray jpg = encodeCoverForSmtc(coverPathCopy);
            if (!self) return;
            QMetaObject::invokeMethod(self, [self, jpg, gen]() {
                if (!self || self->m_coverRequestGen.load(std::memory_order_acquire) != gen) {
                    return;
                }
                self->applyThumbnailBytes(jpg);
            }, Qt::QueuedConnection);
        });
    } else {
        m_impl->updater->Update();
    }
}

void WindowsSmtcService::applyThumbnailBytes(const QByteArray &jpegBytes) {
    if (!m_impl || !m_impl->registered || !m_impl->updater || !m_impl->streamRefStatics) {
        return;
    }

    safeRelease(m_impl->activeThumbRef);
    safeRelease(m_impl->activeThumbStream);

    if (jpegBytes.isEmpty()) {
        m_impl->updater->put_Thumbnail(nullptr);
        m_impl->updater->Update();
        return;
    }

    IStream *memStream = SHCreateMemStream(
        reinterpret_cast<const BYTE *>(jpegBytes.constData()),
        static_cast<UINT>(jpegBytes.size()));
    if (!memStream) {
        return;
    }

    IRandomAccessStream *ras = nullptr;
    const HRESULT hrRas = CreateRandomAccessStreamOverStream(
        memStream,
        BSOS_DEFAULT,
        __uuidof(IRandomAccessStream),
        reinterpret_cast<void **>(&ras));
    safeRelease(memStream);
    if (FAILED(hrRas) || !ras) {
        return;
    }

    IRandomAccessStreamReference *ref = nullptr;
    const HRESULT hrRef = m_impl->streamRefStatics->CreateFromStream(ras, &ref);
    if (FAILED(hrRef) || !ref) {
        safeRelease(ras);
        return;
    }

    m_impl->activeThumbStream = ras;
    m_impl->activeThumbRef = ref;
    m_impl->updater->put_Thumbnail(ref);
    m_impl->updater->Update();
}

void WindowsSmtcService::updatePlaybackStatus() {
    if (!m_impl || !m_impl->registered || !m_impl->smtc || !m_controller) {
        return;
    }

    const bool hasTrack = m_controller->currentTrack().has_value() || !m_controller->queue().isEmpty();
    m_impl->smtc->put_IsEnabled(hasTrack ? TRUE : FALSE);

    MediaPlaybackStatus status = MediaPlaybackStatus_Stopped;
    switch (m_controller->playbackState()) {
        case QMediaPlayer::PlayingState:
            status = MediaPlaybackStatus_Playing;
            break;
        case QMediaPlayer::PausedState:
            status = MediaPlaybackStatus_Paused;
            break;
        case QMediaPlayer::StoppedState:
        default:
            status = hasTrack ? MediaPlaybackStatus_Stopped : MediaPlaybackStatus_Closed;
            break;
    }
    m_impl->smtc->put_PlaybackStatus(status);
}

void WindowsSmtcService::updateNavigationAndModes() {
    if (!m_impl || !m_impl->registered || !m_impl->smtc || !m_controller) {
        return;
    }

    const bool hasQueue = !m_controller->queue().isEmpty();
    m_impl->smtc->put_IsPlayEnabled(hasQueue ? TRUE : FALSE);
    m_impl->smtc->put_IsPauseEnabled(hasQueue ? TRUE : FALSE);
    m_impl->smtc->put_IsStopEnabled(hasQueue ? TRUE : FALSE);
    m_impl->smtc->put_IsNextEnabled(m_controller->canGoNext() ? TRUE : FALSE);
    m_impl->smtc->put_IsPreviousEnabled(m_controller->canGoPrevious() ? TRUE : FALSE);

    if (m_impl->smtc2) {
        m_impl->smtc2->put_ShuffleEnabled(m_controller->isShuffle() ? TRUE : FALSE);
        MediaPlaybackAutoRepeatMode repeat = MediaPlaybackAutoRepeatMode_None;
        switch (m_controller->repeatMode()) {
            case RepeatMode::RepeatOne:
                repeat = MediaPlaybackAutoRepeatMode_Track;
                break;
            case RepeatMode::RepeatAll:
                repeat = MediaPlaybackAutoRepeatMode_List;
                break;
            case RepeatMode::Off:
            default:
                repeat = MediaPlaybackAutoRepeatMode_None;
                break;
        }
        m_impl->smtc2->put_AutoRepeatMode(repeat);
        m_impl->smtc2->put_PlaybackRate(1.0);
    }
}

void WindowsSmtcService::updateTimeline(bool force) {
    if (!m_impl || !m_impl->registered || !m_impl->smtc2 || !m_controller) {
        return;
    }

    const qint64 durMs = std::max<qint64>(0, m_controller->durationMs());
    const qint64 posMs = std::clamp<qint64>(m_controller->positionMs(), 0, durMs);

    if (!force &&
        durMs == m_lastTimelineDurationMs &&
        m_lastTimelinePushMs >= 0 &&
        std::abs(posMs - m_lastTimelinePushMs) < 4000) {
        return;
    }

    m_lastTimelinePushMs = posMs;
    m_lastTimelineDurationMs = durMs;

    ScopedHString timelineClass(L"Windows.Media.SystemMediaTransportControlsTimelineProperties");
    IInspectable *insp = nullptr;
    if (FAILED(RoActivateInstance(timelineClass.get(), &insp)) || !insp) {
        return;
    }

    ISystemMediaTransportControlsTimelineProperties *timeline = nullptr;
    if (SUCCEEDED(insp->QueryInterface(__uuidof(ISystemMediaTransportControlsTimelineProperties),
                                       reinterpret_cast<void **>(&timeline))) && timeline) {
        const TimeSpan zeroTs{0};
        const TimeSpan endTs{durMs * 10000};
        const TimeSpan posTs{posMs * 10000};

        timeline->put_StartTime(zeroTs);
        timeline->put_MinSeekTime(zeroTs);
        timeline->put_EndTime(endTs);
        timeline->put_MaxSeekTime(endTs);
        timeline->put_Position(posTs);

        m_impl->smtc2->UpdateTimelineProperties(timeline);
        safeRelease(timeline);
    }
    safeRelease(insp);
}

#else

struct WindowsSmtcService::Impl {};
WindowsSmtcService::WindowsSmtcService(PlayerController *controller, QObject *parent)
    : QObject(parent), m_controller(controller), m_impl(std::make_unique<Impl>()) {}
WindowsSmtcService::~WindowsSmtcService() = default;
bool WindowsSmtcService::attachToWindow(quintptr) { return false; }
void WindowsSmtcService::detach() {}
bool WindowsSmtcService::isRegistered() const { return false; }
void WindowsSmtcService::updateMetadataAndThumbnail() {}
void WindowsSmtcService::updatePlaybackStatus() {}
void WindowsSmtcService::updateNavigationAndModes() {}
void WindowsSmtcService::updateTimeline(bool) {}
void WindowsSmtcService::applyThumbnailBytes(const QByteArray &) {}

#endif

} // namespace music
