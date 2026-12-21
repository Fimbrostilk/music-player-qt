#include "core/MprisAdaptor.h"

#include "core/MetadataReader.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QFileInfo>
#include <QUrl>
#include <algorithm>

namespace music {

MprisRootAdaptor::MprisRootAdaptor(QObject *parent)
    : QDBusAbstractAdaptor(parent) {}

QStringList MprisRootAdaptor::supportedMimeTypes() const {
    return {
        QStringLiteral("audio/mpeg"),
        QStringLiteral("audio/flac"),
        QStringLiteral("audio/ogg"),
        QStringLiteral("audio/opus"),
        QStringLiteral("audio/mp4"),
        QStringLiteral("audio/aac"),
        QStringLiteral("audio/x-wav")
    };
}

void MprisRootAdaptor::Raise() {
    emit raiseRequested();
}

void MprisRootAdaptor::Quit() {
    emit quitRequested();
}

MprisPlayerAdaptor::MprisPlayerAdaptor(PlayerController *controller, QObject *parent)
    : QDBusAbstractAdaptor(parent)
    , m_controller(controller) {
    connect(m_controller, &PlayerController::currentTrackChanged, this, [this]() {
        notifyPropertiesChanged({
            {QStringLiteral("Metadata"), metadata()},
            {QStringLiteral("CanGoNext"), canGoNext()},
            {QStringLiteral("CanGoPrevious"), canGoPrevious()},
            {QStringLiteral("CanPlay"), canPlay()},
            {QStringLiteral("CanPause"), canPause()},
            {QStringLiteral("CanSeek"), canSeek()}
        });
    });

    connect(m_controller, &PlayerController::playbackStateChanged, this, [this]() {
        notifyPropertiesChanged({
            {QStringLiteral("PlaybackStatus"), playbackStatus()},
            {QStringLiteral("CanPlay"), canPlay()},
            {QStringLiteral("CanPause"), canPause()}
        });
    });

    connect(m_controller, &PlayerController::volumeChanged, this, [this]() {
        notifyPropertiesChanged({{QStringLiteral("Volume"), volume()}});
    });

    connect(m_controller, &PlayerController::mutedChanged, this, [this]() {
        notifyPropertiesChanged({{QStringLiteral("Volume"), volume()}});
    });

    connect(m_controller, &PlayerController::shuffleChanged, this, [this]() {
        notifyPropertiesChanged({
            {QStringLiteral("Shuffle"), shuffle()},
            {QStringLiteral("CanGoNext"), canGoNext()},
            {QStringLiteral("CanGoPrevious"), canGoPrevious()}
        });
    });

    connect(m_controller, &PlayerController::repeatModeChanged, this, [this]() {
        notifyPropertiesChanged({
            {QStringLiteral("LoopStatus"), loopStatus()},
            {QStringLiteral("CanGoNext"), canGoNext()},
            {QStringLiteral("CanGoPrevious"), canGoPrevious()}
        });
    });

    connect(m_controller, &PlayerController::seeked, this, [this](qint64 posMs) {
        emit Seeked(posMs * 1000);
    });
}

QString MprisPlayerAdaptor::playbackStatus() const {
    switch (m_controller->playbackState()) {
        case QMediaPlayer::PlayingState: return QStringLiteral("Playing");
        case QMediaPlayer::PausedState: return QStringLiteral("Paused");
        case QMediaPlayer::StoppedState: return QStringLiteral("Stopped");
    }
    return QStringLiteral("Stopped");
}

QString MprisPlayerAdaptor::loopStatus() const {
    switch (m_controller->repeatMode()) {
        case RepeatMode::Off: return QStringLiteral("None");
        case RepeatMode::RepeatAll: return QStringLiteral("Playlist");
        case RepeatMode::RepeatOne: return QStringLiteral("Track");
    }
    return QStringLiteral("None");
}

void MprisPlayerAdaptor::setLoopStatus(const QString &status) {
    if (status == QStringLiteral("Track")) {
        m_controller->setRepeatMode(RepeatMode::RepeatOne);
    } else if (status == QStringLiteral("Playlist")) {
        m_controller->setRepeatMode(RepeatMode::RepeatAll);
    } else {
        m_controller->setRepeatMode(RepeatMode::Off);
    }
}

bool MprisPlayerAdaptor::shuffle() const {
    return m_controller->isShuffle();
}

void MprisPlayerAdaptor::setShuffle(bool value) {
    m_controller->setShuffle(value);
}

QVariantMap MprisPlayerAdaptor::metadata() const {
    QVariantMap map;
    const auto track = m_controller->currentTrack();
    if (!track.has_value()) {
        map.insert(QStringLiteral("mpris:trackid"),
                   QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/mpris/MediaPlayer2/TrackList/NoTrack"))));
        return map;
    }

    const QString tidPath = QStringLiteral("/org/mpris/MediaPlayer2/Track/%1")
                                .arg(track->id > 0 ? track->id : std::max(0, m_controller->currentIndex()));
    map.insert(QStringLiteral("mpris:trackid"), QVariant::fromValue(QDBusObjectPath(tidPath)));
    map.insert(QStringLiteral("mpris:length"), static_cast<qlonglong>(m_controller->durationMs() * 1000));
    map.insert(QStringLiteral("xesam:title"), track->displayTitle());
    map.insert(QStringLiteral("xesam:artist"), QStringList{track->displayArtist()});
    if (!track->albumArtist.trimmed().isEmpty()) {
        map.insert(QStringLiteral("xesam:albumArtist"), QStringList{track->albumArtist.trimmed()});
    }
    map.insert(QStringLiteral("xesam:album"), track->displayAlbum());
    map.insert(QStringLiteral("xesam:url"), QUrl::fromLocalFile(track->filePath).toString());
    if (track->trackNumber > 0) {
        map.insert(QStringLiteral("xesam:trackNumber"), track->trackNumber);
    }
    if (!track->coverPath.isEmpty() && QFileInfo::exists(track->coverPath)) {
        map.insert(QStringLiteral("mpris:artUrl"), QUrl::fromLocalFile(track->coverPath).toString());
    }
    return map;
}

double MprisPlayerAdaptor::volume() const {
    if (m_controller->isMuted()) {
        return 0.0;
    }
    return static_cast<double>(m_controller->volume());
}

void MprisPlayerAdaptor::setVolume(double value) {
    const double clamped = std::clamp(value, 0.0, 1.0);
    m_controller->setVolume(static_cast<float>(clamped));
    // Always publish updated Volume property so KDE Plasma Media Player OSD stays in sync
    notifyPropertiesChanged({{QStringLiteral("Volume"), volume()}});
}

qlonglong MprisPlayerAdaptor::position() const {
    return static_cast<qlonglong>(m_controller->positionMs() * 1000);
}

bool MprisPlayerAdaptor::canGoNext() const {
    return m_controller->canGoNext();
}

bool MprisPlayerAdaptor::canGoPrevious() const {
    return m_controller->canGoPrevious();
}

bool MprisPlayerAdaptor::canPlay() const {
    return !m_controller->queue().isEmpty();
}

bool MprisPlayerAdaptor::canPause() const {
    return !m_controller->queue().isEmpty();
}

bool MprisPlayerAdaptor::canSeek() const {
    return m_controller->currentTrack().has_value();
}

void MprisPlayerAdaptor::Next() {
    m_controller->next();
}

void MprisPlayerAdaptor::Previous() {
    m_controller->previous();
}

void MprisPlayerAdaptor::Pause() {
    m_controller->pause();
}

void MprisPlayerAdaptor::PlayPause() {
    m_controller->togglePlayPause();
}

void MprisPlayerAdaptor::Stop() {
    m_controller->stop();
}

void MprisPlayerAdaptor::Play() {
    m_controller->play();
}

void MprisPlayerAdaptor::Seek(qlonglong offsetUs) {
    m_controller->seek(m_controller->positionMs() + offsetUs / 1000);
}

void MprisPlayerAdaptor::SetPosition(const QDBusObjectPath &, qlonglong positionUs) {
    m_controller->seek(positionUs / 1000);
}

void MprisPlayerAdaptor::OpenUri(const QString &uri) {
    const QUrl url(uri);
    if (url.isLocalFile() && QFileInfo::exists(url.toLocalFile())) {
        const Track t = MetadataReader::readTrack(url.toLocalFile());
        m_controller->setQueueAndPlay({t}, 0);
    }
}

void MprisPlayerAdaptor::notifyPropertiesChanged(const QVariantMap &changedProps) {
    QDBusMessage msg = QDBusMessage::createSignal(
        QStringLiteral("/org/mpris/MediaPlayer2"),
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("PropertiesChanged"));
    msg << QStringLiteral("org.mpris.MediaPlayer2.Player")
        << changedProps
        << QStringList{};
    QDBusConnection::sessionBus().send(msg);
}

MprisService::MprisService(PlayerController *controller, QObject *parent)
    : QObject(parent)
    , m_rootAdaptor(new MprisRootAdaptor(this))
    , m_playerAdaptor(new MprisPlayerAdaptor(controller, this)) {
    connect(m_rootAdaptor, &MprisRootAdaptor::raiseRequested, this, &MprisService::raiseRequested);
    connect(m_rootAdaptor, &MprisRootAdaptor::quitRequested, this, &MprisService::quitRequested);

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return;
    }

    m_serviceName = QStringLiteral("org.mpris.MediaPlayer2.musicplayerqt");
    if (!bus.registerService(m_serviceName)) {
        m_serviceName = QStringLiteral("org.mpris.MediaPlayer2.musicplayerqt.instance%1")
                            .arg(QCoreApplication::applicationPid());
        if (!bus.registerService(m_serviceName)) {
            return;
        }
    }

    m_registered = bus.registerObject(QStringLiteral("/org/mpris/MediaPlayer2"), this);
}

MprisService::~MprisService() {
    if (m_registered) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterObject(QStringLiteral("/org/mpris/MediaPlayer2"));
        bus.unregisterService(m_serviceName);
    }
}

} // namespace music
