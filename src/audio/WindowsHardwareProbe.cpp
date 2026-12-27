#include "audio/WindowsHardwareProbe.h"

#include <QMetaObject>
#include <algorithm>
#include <cmath>
#include <cstdlib>

#ifdef HAVE_WINDOWS_AUDIO_ENGINE
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <atomic>
#endif

namespace music {

QList<int> WindowsHardwareProbe::standardAudiophileSampleRates() {
    return {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000};
}

QString WindowsHardwareProbe::formatPcmSpecLabel(int containerBits, int validBits, bool isFloat) {
    if (isFloat) {
        return QStringLiteral("F%1_LE").arg(containerBits > 0 ? containerBits : 32);
    }
    if (containerBits == 32 && validBits == 24) {
        return QStringLiteral("S24_IN_32");
    }
    if (containerBits == 24 && validBits == 24) {
        return QStringLiteral("S24_3LE");
    }
    if (containerBits == 32) {
        return QStringLiteral("S32_LE");
    }
    if (containerBits == 16) {
        return QStringLiteral("S16_LE");
    }
    return QStringLiteral("S%1_LE").arg(containerBits);
}

int WindowsHardwareProbe::chooseBestSampleRate(int requestedRate, const QList<int> &supportedRates) {
    if (supportedRates.isEmpty()) {
        return requestedRate > 0 ? requestedRate : 48000;
    }
    const int req = requestedRate > 0 ? requestedRate : 44100;

    // 1. Exact native match (Bit-Perfect!)
    if (supportedRates.contains(req)) {
        return req;
    }

    // 2. Prefer exact integer upsampling multiple (e.g., 44.1 -> 88.2 -> 176.4, 48 -> 96 -> 192)
    int bestMultiple = 0;
    for (int r : supportedRates) {
        if (r > req && (r % req) == 0) {
            if (bestMultiple == 0 || r < bestMultiple) {
                bestMultiple = r;
            }
        }
    }
    if (bestMultiple > 0) {
        return bestMultiple;
    }

    // 3. Prefer nearest higher rate to avoid losing ultrasonic bandwidth, else highest available
    int nearestHigher = 0;
    for (int r : supportedRates) {
        if (r > req && (nearestHigher == 0 || r < nearestHigher)) {
            nearestHigher = r;
        }
    }
    if (nearestHigher > 0) {
        return nearestHigher;
    }

    // 4. Closest rate overall
    int closest = supportedRates.first();
    int bestDiff = std::abs(closest - req);
    for (int r : supportedRates) {
        const int diff = std::abs(r - req);
        if (diff < bestDiff) {
            bestDiff = diff;
            closest = r;
        }
    }
    return closest;
}

#ifdef HAVE_WINDOWS_AUDIO_ENGINE

namespace {

struct ScopedComInit {
    bool shouldUninit = false;
    ScopedComInit() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        shouldUninit = (hr == S_OK || hr == S_FALSE);
    }
    ~ScopedComInit() {
        if (shouldUninit) {
            CoUninitialize();
        }
    }
};

template <typename T>
void safeRelease(T *&ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

QString qStringFromCoTaskWStr(LPWSTR wstr) {
    if (!wstr) return QString();
    const QString out = QString::fromWCharArray(wstr);
    CoTaskMemFree(wstr);
    return out;
}

WAVEFORMATEXTENSIBLE makePcmExtensibleFormat(int sampleRate, int channels, int containerBits, int validBits) {
    WAVEFORMATEXTENSIBLE wfx{};
    wfx.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wfx.Format.nChannels = static_cast<WORD>(channels);
    wfx.Format.nSamplesPerSec = static_cast<DWORD>(sampleRate);
    wfx.Format.wBitsPerSample = static_cast<WORD>(containerBits);
    wfx.Format.nBlockAlign = static_cast<WORD>((channels * containerBits) / 8);
    wfx.Format.nAvgBytesPerSec = wfx.Format.nSamplesPerSec * wfx.Format.nBlockAlign;
    wfx.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfx.Samples.wValidBitsPerSample = static_cast<WORD>(validBits);
    wfx.dwChannelMask = (channels == 1) ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);
    wfx.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    return wfx;
}

IMMDevice *resolveDeviceById(IMMDeviceEnumerator *enumerator, const QString &deviceId) {
    if (!enumerator) return nullptr;
    IMMDevice *dev = nullptr;
    if (deviceId.isEmpty()) {
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) {
            return dev;
        }
        return nullptr;
    }
    const std::wstring wid = deviceId.toStdWString();
    if (SUCCEEDED(enumerator->GetDevice(wid.c_str(), &dev))) {
        return dev;
    }
    return nullptr;
}

WasapiDeviceInfo inspectImmDevice(IMMDevice *dev, const QString &defaultId, bool probeExclusiveCaps) {
    WasapiDeviceInfo info;
    if (!dev) return info;

    LPWSTR rawId = nullptr;
    if (SUCCEEDED(dev->GetId(&rawId))) {
        info.id = qStringFromCoTaskWStr(rawId);
    }
    info.isDefault = (!defaultId.isEmpty() && info.id == defaultId);

    IPropertyStore *props = nullptr;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
        PROPVARIANT varName;
        PropVariantInit(&varName);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName))) {
            if (varName.vt == VT_LPWSTR && varName.pwszVal) {
                info.friendlyName = QString::fromWCharArray(varName.pwszVal);
            }
        }
        PropVariantClear(&varName);
        safeRelease(props);
    }
    if (info.friendlyName.isEmpty()) {
        info.friendlyName = info.id;
    }

    // Check hardware / endpoint volume support
    IAudioEndpointVolume *epVol = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void **>(&epVol))) && epVol) {
        DWORD hwSupport = 0;
        if (SUCCEEDED(epVol->QueryHardwareSupport(&hwSupport))) {
            info.hasHardwareVolume = (hwSupport & ENDPOINT_HARDWARE_SUPPORT_VOLUME) != 0;
        }
        // Even without dedicated USB hardware knob, IAudioEndpointVolume always controls endpoint volume cleanly
        if (!info.hasHardwareVolume) {
            float dummy = 0.0f;
            info.hasHardwareVolume = SUCCEEDED(epVol->GetMasterVolumeLevelScalar(&dummy));
        }
        safeRelease(epVol);
    }

    // Query mix format & optionally probe exclusive mode format/rate matrix
    IAudioClient *client = nullptr;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void **>(&client))) && client) {
        WAVEFORMATEX *mixFmt = nullptr;
        if (SUCCEEDED(client->GetMixFormat(&mixFmt)) && mixFmt) {
            info.mixSampleRate = static_cast<int>(mixFmt->nSamplesPerSec);
            info.mixChannels = static_cast<int>(mixFmt->nChannels);
            info.mixBitDepth = static_cast<int>(mixFmt->wBitsPerSample);
            bool isFloat = (mixFmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
            int validBits = info.mixBitDepth;
            if (mixFmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFmt->cbSize >= 22) {
                const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(mixFmt);
                isFloat = (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0);
                if (ext->Samples.wValidBitsPerSample > 0) {
                    validBits = ext->Samples.wValidBitsPerSample;
                }
            }
            info.mixFormatLabel = WindowsHardwareProbe::formatPcmSpecLabel(info.mixBitDepth, validBits, isFloat);
            CoTaskMemFree(mixFmt);
        }

        if (probeExclusiveCaps) {
            struct FormatProbe {
                int containerBits;
                int validBits;
                const char *label;
            };
            static constexpr FormatProbe kFormats[] = {
                {32, 32, "S32_LE"},
                {32, 24, "S24_IN_32"},
                {24, 24, "S24_3LE"},
                {16, 16, "S16_LE"}
            };

            const int probeCh = 2;
            const QList<int> rates = WindowsHardwareProbe::standardAudiophileSampleRates();

            for (const auto &fp : kFormats) {
                bool formatSupportedAnyRate = false;
                for (int rate : rates) {
                    WAVEFORMATEXTENSIBLE wfx = makePcmExtensibleFormat(rate, probeCh, fp.containerBits, fp.validBits);
                    HRESULT hr = client->IsFormatSupported(
                        AUDCLNT_SHAREMODE_EXCLUSIVE,
                        reinterpret_cast<const WAVEFORMATEX *>(&wfx),
                        nullptr);
                    if (FAILED(hr) && fp.containerBits == 16) {
                        // Some legacy USB Audio 1.0 drivers only accept plain WAVE_FORMAT_PCM for 16-bit
                        WAVEFORMATEX plain{};
                        plain.wFormatTag = WAVE_FORMAT_PCM;
                        plain.nChannels = static_cast<WORD>(probeCh);
                        plain.nSamplesPerSec = static_cast<DWORD>(rate);
                        plain.wBitsPerSample = 16;
                        plain.nBlockAlign = static_cast<WORD>(probeCh * 2);
                        plain.nAvgBytesPerSec = plain.nSamplesPerSec * plain.nBlockAlign;
                        hr = client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &plain, nullptr);
                    }
                    if (hr == S_OK) {
                        formatSupportedAnyRate = true;
                        if (!info.supportedExclusiveRates.contains(rate)) {
                            info.supportedExclusiveRates.append(rate);
                        }
                    }
                }
                if (formatSupportedAnyRate) {
                    info.supportedExclusiveFormats.append(QString::fromLatin1(fp.label));
                }
            }
            std::sort(info.supportedExclusiveRates.begin(), info.supportedExclusiveRates.end());
        }

        safeRelease(client);
    }

    return info;
}

} // namespace

QString WindowsHardwareProbe::defaultDeviceId() {
    ScopedComInit com;
    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator))) || !enumerator) {
        return QString();
    }
    IMMDevice *defDev = nullptr;
    QString id;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
        LPWSTR raw = nullptr;
        if (SUCCEEDED(defDev->GetId(&raw))) {
            id = qStringFromCoTaskWStr(raw);
        }
        safeRelease(defDev);
    }
    safeRelease(enumerator);
    return id;
}

QList<WasapiDeviceInfo> WindowsHardwareProbe::enumerateDevices(bool probeExclusiveCaps) {
    QList<WasapiDeviceInfo> out;
    ScopedComInit com;

    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator))) || !enumerator) {
        return out;
    }

    QString defId;
    {
        IMMDevice *defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
            LPWSTR raw = nullptr;
            if (SUCCEEDED(defDev->GetId(&raw))) {
                defId = qStringFromCoTaskWStr(raw);
            }
            safeRelease(defDev);
        }
    }

    IMMDeviceCollection *collection = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) && collection) {
        UINT count = 0;
        if (SUCCEEDED(collection->GetCount(&count))) {
            for (UINT i = 0; i < count; ++i) {
                IMMDevice *dev = nullptr;
                if (SUCCEEDED(collection->Item(i, &dev)) && dev) {
                    WasapiDeviceInfo info = inspectImmDevice(dev, defId, probeExclusiveCaps);
                    if (!info.id.isEmpty()) {
                        out.append(std::move(info));
                    }
                    safeRelease(dev);
                }
            }
        }
        safeRelease(collection);
    }

    safeRelease(enumerator);
    return out;
}

std::optional<WasapiDeviceInfo> WindowsHardwareProbe::probeDeviceCapabilities(const QString &deviceId) {
    ScopedComInit com;
    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator))) || !enumerator) {
        return std::nullopt;
    }

    QString defId;
    {
        IMMDevice *defDev = nullptr;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defDev)) && defDev) {
            LPWSTR raw = nullptr;
            if (SUCCEEDED(defDev->GetId(&raw))) {
                defId = qStringFromCoTaskWStr(raw);
            }
            safeRelease(defDev);
        }
    }

    IMMDevice *dev = resolveDeviceById(enumerator, deviceId);
    std::optional<WasapiDeviceInfo> result;
    if (dev) {
        result = inspectImmDevice(dev, defId, true);
        safeRelease(dev);
    }
    safeRelease(enumerator);
    return result;
}

std::optional<float> WindowsHardwareProbe::readEndpointVolume(const QString &deviceId) {
    ScopedComInit com;
    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator))) || !enumerator) {
        return std::nullopt;
    }
    std::optional<float> result;
    if (IMMDevice *dev = resolveDeviceById(enumerator, deviceId)) {
        IAudioEndpointVolume *epVol = nullptr;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void **>(&epVol))) && epVol) {
            float scalar = 0.0f;
            if (SUCCEEDED(epVol->GetMasterVolumeLevelScalar(&scalar))) {
                result = std::clamp(scalar, 0.0f, 1.0f);
            }
            safeRelease(epVol);
        }
        safeRelease(dev);
    }
    safeRelease(enumerator);
    return result;
}

bool WindowsHardwareProbe::setEndpointVolume(const QString &deviceId, float linear01) {
    ScopedComInit com;
    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator))) || !enumerator) {
        return false;
    }
    bool ok = false;
    if (IMMDevice *dev = resolveDeviceById(enumerator, deviceId)) {
        IAudioEndpointVolume *epVol = nullptr;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void **>(&epVol))) && epVol) {
            const float clamped = std::clamp(linear01, 0.0f, 1.0f);
            ok = SUCCEEDED(epVol->SetMasterVolumeLevelScalar(clamped, nullptr));
            safeRelease(epVol);
        }
        safeRelease(dev);
    }
    safeRelease(enumerator);
    return ok;
}

bool WindowsHardwareProbe::setEndpointMute(const QString &deviceId, bool muted) {
    ScopedComInit com;
    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator))) || !enumerator) {
        return false;
    }
    bool ok = false;
    if (IMMDevice *dev = resolveDeviceById(enumerator, deviceId)) {
        IAudioEndpointVolume *epVol = nullptr;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void **>(&epVol))) && epVol) {
            ok = SUCCEEDED(epVol->SetMute(muted ? TRUE : FALSE, nullptr));
            safeRelease(epVol);
        }
        safeRelease(dev);
    }
    safeRelease(enumerator);
    return ok;
}

// ============================================================================
// WindowsEndpointWatcher (IMMNotificationClient)
// ============================================================================
class WindowsEndpointWatcher::Impl final : public IMMNotificationClient {
public:
    explicit Impl(WindowsEndpointWatcher *owner)
        : m_owner(owner) {
        const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        m_shouldUninit = (comHr == S_OK || comHr == S_FALSE);

        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&m_enumerator))) &&
            m_enumerator) {
            if (SUCCEEDED(m_enumerator->RegisterEndpointNotificationCallback(this))) {
                m_registered = true;
            }
        }
    }

    ~Impl() {
        stop();
    }

    void stop() {
        m_alive.store(false, std::memory_order_release);
        if (m_enumerator && m_registered) {
            m_enumerator->UnregisterEndpointNotificationCallback(this);
            m_registered = false;
        }
        safeRelease(m_enumerator);
        if (m_shouldUninit) {
            CoUninitialize();
            m_shouldUninit = false;
        }
    }

    // IUnknown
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

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppv = static_cast<IMMNotificationClient *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    // IMMNotificationClient callbacks (called on Windows MMDevice worker thread)
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        notifyEndpointsChanged();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        notifyEndpointsChanged();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        notifyEndpointsChanged();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR pwstrDefaultDeviceId) override {
        if (flow == eRender && role == eConsole && m_alive.load(std::memory_order_acquire) && m_owner) {
            const QString newId = pwstrDefaultDeviceId ? QString::fromWCharArray(pwstrDefaultDeviceId) : QString();
            QMetaObject::invokeMethod(m_owner, [owner = m_owner, newId]() {
                emit owner->defaultEndpointChanged(newId);
                emit owner->endpointsChanged();
            }, Qt::QueuedConnection);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }

private:
    void notifyEndpointsChanged() {
        if (!m_alive.load(std::memory_order_acquire) || !m_owner) return;
        QMetaObject::invokeMethod(m_owner, [owner = m_owner]() {
            emit owner->endpointsChanged();
        }, Qt::QueuedConnection);
    }

    WindowsEndpointWatcher *m_owner = nullptr;
    IMMDeviceEnumerator *m_enumerator = nullptr;
    std::atomic<long> m_refCount{1};
    std::atomic<bool> m_alive{true};
    bool m_registered = false;
    bool m_shouldUninit = false;
};

WindowsEndpointWatcher::WindowsEndpointWatcher(QObject *parent)
    : QObject(parent)
    , m_impl(new Impl(this)) {}

WindowsEndpointWatcher::~WindowsEndpointWatcher() {
    if (m_impl) {
        m_impl->stop();
        m_impl->Release();
        m_impl = nullptr;
    }
}

#else

QList<WasapiDeviceInfo> WindowsHardwareProbe::enumerateDevices(bool) { return {}; }
std::optional<WasapiDeviceInfo> WindowsHardwareProbe::probeDeviceCapabilities(const QString &) { return std::nullopt; }
QString WindowsHardwareProbe::defaultDeviceId() { return {}; }
std::optional<float> WindowsHardwareProbe::readEndpointVolume(const QString &) { return std::nullopt; }
bool WindowsHardwareProbe::setEndpointVolume(const QString &, float) { return false; }
bool WindowsHardwareProbe::setEndpointMute(const QString &, bool) { return false; }

class WindowsEndpointWatcher::Impl {};
WindowsEndpointWatcher::WindowsEndpointWatcher(QObject *parent) : QObject(parent) {}
WindowsEndpointWatcher::~WindowsEndpointWatcher() = default;

#endif

} // namespace music
