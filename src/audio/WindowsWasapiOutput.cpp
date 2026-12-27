#include "audio/WindowsWasapiOutput.h"
#include "audio/WindowsHardwareProbe.h"

#include <QCoreApplication>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>

namespace music {

namespace {

template <typename T>
void safeRelease(T *&ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

int32_t floatToS32(float v) {
    const double clamped = std::clamp(static_cast<double>(v), -1.0, 1.0);
    if (clamped >= 1.0) return std::numeric_limits<int32_t>::max();
    if (clamped <= -1.0) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(std::llround(clamped * 2147483647.0));
}

QString formatHresult(HRESULT hr) {
    return QStringLiteral("0x%1").arg(static_cast<uint32_t>(hr), 8, 16, QLatin1Char('0')).toUpper();
}

WAVEFORMATEXTENSIBLE makePcmExtensible(int sampleRate, int channels, int containerBits, int validBits) {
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

QString readFriendlyName(IMMDevice *dev) {
    if (!dev) return QString();
    QString name;
    IPropertyStore *props = nullptr;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
        PROPVARIANT varName;
        PropVariantInit(&varName);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &varName)) &&
            varName.vt == VT_LPWSTR && varName.pwszVal) {
            name = QString::fromWCharArray(varName.pwszVal);
        }
        PropVariantClear(&varName);
        safeRelease(props);
    }
    return name;
}

} // namespace

WasapiOutput::~WasapiOutput() {
    close();
}

bool WasapiOutput::open(const QString &deviceId,
                        bool exclusive,
                        int requestedRate,
                        int requestedChannels,
                        QString *errorOut) {
    close();
    m_deviceInvalidated.store(false, std::memory_order_release);
    m_exclusive = exclusive;

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    m_comInitialized = (comHr == S_OK || comHr == S_FALSE);

    IMMDeviceEnumerator *enumerator = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator));
    if (FAILED(hr) || !enumerator) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "No se pudo inicializar IMMDeviceEnumerator (%1).")
                            .arg(formatHresult(hr));
        }
        close();
        return false;
    }

    if (deviceId.isEmpty()) {
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &m_device);
    } else {
        const std::wstring wid = deviceId.toStdWString();
        hr = enumerator->GetDevice(wid.c_str(), &m_device);
    }
    safeRelease(enumerator);

    if (FAILED(hr) || !m_device) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "No se pudo abrir el dispositivo de audio WASAPI (%1).")
                            .arg(formatHresult(hr));
        }
        close();
        return false;
    }

    m_deviceLabel = readFriendlyName(m_device);
    if (m_deviceLabel.isEmpty()) {
        m_deviceLabel = deviceId.isEmpty()
                            ? QCoreApplication::translate("WasapiOutput", "Dispositivo predeterminado (WASAPI)")
                            : deviceId;
    }

    // Elevate worker thread to Windows MMCSS "Pro Audio" for minimal scheduling jitter
    DWORD mmcssTaskIdx = 0;
    m_mmcssHandle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcssTaskIdx);

    const bool ok = exclusive
                        ? openExclusive(m_device, requestedRate, requestedChannels, errorOut)
                        : openShared(m_device, errorOut);
    if (!ok) {
        close();
        return false;
    }

    return true;
}

bool WasapiOutput::openShared(IMMDevice *dev, QString *errorOut) {
    HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void **>(&m_client));
    if (FAILED(hr) || !m_client) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "No se pudo activar IAudioClient (%1).")
                            .arg(formatHresult(hr));
        }
        return false;
    }

    WAVEFORMATEX *mixFmt = nullptr;
    hr = m_client->GetMixFormat(&mixFmt);
    if (FAILED(hr) || !mixFmt) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "GetMixFormat falló (%1).").arg(formatHresult(hr));
        }
        return false;
    }

    m_sampleRate = static_cast<int>(mixFmt->nSamplesPerSec);
    m_channels = static_cast<int>(mixFmt->nChannels);

    // Inspect shared mix format (Windows Audio Engine normally mixes in IEEE Float32)
    bool isFloat = (mixFmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
    int validBits = mixFmt->wBitsPerSample;
    if (mixFmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mixFmt->cbSize >= 22) {
        const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(mixFmt);
        isFloat = (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0);
        if (ext->Samples.wValidBitsPerSample > 0) {
            validBits = ext->Samples.wValidBitsPerSample;
        }
    }

    if (isFloat && mixFmt->wBitsPerSample == 32) {
        m_packing = PcmPacking::Float32;
    } else if (mixFmt->wBitsPerSample == 32 && validBits == 24) {
        m_packing = PcmPacking::Int24In32;
    } else if (mixFmt->wBitsPerSample == 32) {
        m_packing = PcmPacking::Int32;
    } else if (mixFmt->wBitsPerSample == 24) {
        m_packing = PcmPacking::Int24Packed;
    } else {
        m_packing = PcmPacking::Int16;
    }
    m_bytesPerFrame = static_cast<size_t>(mixFmt->nBlockAlign);

    REFERENCE_TIME defPeriod = 0, minPeriod = 0;
    m_client->GetDevicePeriod(&defPeriod, &minPeriod);

    // ~80 ms shared buffer for rock-solid playback even over slow WSL/USB/network mounts
    constexpr REFERENCE_TIME kSharedBufferDur = 800000; // 80 ms in 100ns units

    // Prefer event-driven shared mode, fall back to timer-driven if unsupported
    m_eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_eventDriven = false;
    if (m_eventHandle) {
        hr = m_client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                  AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                  kSharedBufferDur,
                                  0,
                                  mixFmt,
                                  nullptr);
        if (SUCCEEDED(hr)) {
            if (SUCCEEDED(m_client->SetEventHandle(m_eventHandle))) {
                m_eventDriven = true;
            }
        }
    }

    if (!m_eventDriven) {
        if (m_eventHandle) {
            CloseHandle(m_eventHandle);
            m_eventHandle = nullptr;
        }
        safeRelease(m_client);
        hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void **>(&m_client));
        if (FAILED(hr) || !m_client) {
            CoTaskMemFree(mixFmt);
            if (errorOut) {
                *errorOut = QCoreApplication::translate("WasapiOutput", "No se pudo reactivar IAudioClient (%1).")
                                .arg(formatHresult(hr));
            }
            return false;
        }
        hr = m_client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, kSharedBufferDur, 0, mixFmt, nullptr);
        if (FAILED(hr)) {
            CoTaskMemFree(mixFmt);
            if (errorOut) {
                *errorOut = QCoreApplication::translate("WasapiOutput", "No se pudo inicializar WASAPI Compartido (%1).")
                                .arg(formatHresult(hr));
            }
            return false;
        }
    }

    CoTaskMemFree(mixFmt);

    hr = m_client->GetBufferSize(&m_bufferFrames);
    if (FAILED(hr) || m_bufferFrames == 0) {
        if (errorOut) *errorOut = QCoreApplication::translate("WasapiOutput", "GetBufferSize falló.");
        return false;
    }

    if (defPeriod > 0) {
        m_periodFrames = static_cast<uint32_t>(std::llround(
            static_cast<double>(defPeriod) * static_cast<double>(m_sampleRate) / 10000000.0));
    } else {
        m_periodFrames = m_bufferFrames / 4;
    }

    hr = m_client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&m_renderClient));
    if (FAILED(hr) || !m_renderClient) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "No se pudo obtener IAudioRenderClient (%1).")
                            .arg(formatHresult(hr));
        }
        return false;
    }

    // Pre-fill silence and start engine
    BYTE *initData = nullptr;
    if (SUCCEEDED(m_renderClient->GetBuffer(m_bufferFrames, &initData)) && initData) {
        m_renderClient->ReleaseBuffer(m_bufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    hr = m_client->Start();
    if (FAILED(hr)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "IAudioClient::Start falló (%1).")
                            .arg(formatHresult(hr));
        }
        return false;
    }
    m_started = true;

    m_formatLabel = WindowsHardwareProbe::formatPcmSpecLabel(
                        static_cast<int>(m_bytesPerFrame * 8 / static_cast<size_t>(std::max(1, m_channels))),
                        validBits,
                        m_packing == PcmPacking::Float32) +
                    QStringLiteral(" (WASAPI Shared)");
    return true;
}

bool WasapiOutput::openExclusive(IMMDevice *dev,
                                 int requestedRate,
                                 int requestedChannels,
                                 QString *errorOut) {
    const int targetCh = std::clamp(requestedChannels > 0 ? requestedChannels : 2, 1, 2);
    const int reqRate = requestedRate > 0 ? requestedRate : 44100;

    // Activate a temporary probe client to negotiate the best native DAC rate & bit-exact PCM format
    IAudioClient *probeClient = nullptr;
    HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void **>(&probeClient));
    if (FAILED(hr) || !probeClient) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "No se pudo activar IAudioClient en modo exclusivo (%1).")
                            .arg(formatHresult(hr));
        }
        return false;
    }

    struct FormatSpec {
        PcmPacking packing;
        int containerBits;
        int validBits;
        bool tryPlainWaveEx;
    };
    static constexpr FormatSpec kSpecs[] = {
        {PcmPacking::Int32, 32, 32, false},
        {PcmPacking::Int24In32, 32, 24, false},
        {PcmPacking::Int24Packed, 24, 24, false},
        {PcmPacking::Int16, 16, 16, true}
    };

    // Build ordered candidate rates: exact source rate first, then all supported DAC rates ordered by best match
    QList<int> supportedRates;
    for (int r : WindowsHardwareProbe::standardAudiophileSampleRates()) {
        for (const auto &spec : kSpecs) {
            WAVEFORMATEXTENSIBLE wfx = makePcmExtensible(r, targetCh, spec.containerBits, spec.validBits);
            HRESULT sHr = probeClient->IsFormatSupported(
                AUDCLNT_SHAREMODE_EXCLUSIVE, reinterpret_cast<const WAVEFORMATEX *>(&wfx), nullptr);
            if (FAILED(sHr) && spec.tryPlainWaveEx) {
                WAVEFORMATEX plain{};
                plain.wFormatTag = WAVE_FORMAT_PCM;
                plain.nChannels = static_cast<WORD>(targetCh);
                plain.nSamplesPerSec = static_cast<DWORD>(r);
                plain.wBitsPerSample = 16;
                plain.nBlockAlign = static_cast<WORD>(targetCh * 2);
                plain.nAvgBytesPerSec = plain.nSamplesPerSec * plain.nBlockAlign;
                sHr = probeClient->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &plain, nullptr);
            }
            if (sHr == S_OK) {
                supportedRates.append(r);
                break;
            }
        }
    }

    QList<int> candidateRates;
    if (!supportedRates.isEmpty()) {
        // Choose optimal rate (exact match -> integer multiple -> nearest higher -> closest)
        const int best = WindowsHardwareProbe::chooseBestSampleRate(reqRate, supportedRates);
        candidateRates.append(best);
        for (int r : supportedRates) {
            if (!candidateRates.contains(r)) candidateRates.append(r);
        }
    } else {
        candidateRates << reqRate << 48000 << 44100;
    }

    // Pick first (rate, highest-resolution PCM spec) accepted by IsFormatSupported
    bool foundFormat = false;
    WAVEFORMATEXTENSIBLE chosenExt{};
    WAVEFORMATEX chosenPlain{};
    bool usePlain = false;
    PcmPacking chosenPacking = PcmPacking::Int32;
    int chosenContainerBits = 32;
    int chosenValidBits = 32;
    int chosenRate = reqRate;

    for (int rate : candidateRates) {
        for (const auto &spec : kSpecs) {
            WAVEFORMATEXTENSIBLE wfx = makePcmExtensible(rate, targetCh, spec.containerBits, spec.validBits);
            if (probeClient->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                               reinterpret_cast<const WAVEFORMATEX *>(&wfx),
                                               nullptr) == S_OK) {
                chosenExt = wfx;
                usePlain = false;
                chosenPacking = spec.packing;
                chosenContainerBits = spec.containerBits;
                chosenValidBits = spec.validBits;
                chosenRate = rate;
                foundFormat = true;
                break;
            }
            if (spec.tryPlainWaveEx) {
                WAVEFORMATEX plain{};
                plain.wFormatTag = WAVE_FORMAT_PCM;
                plain.nChannels = static_cast<WORD>(targetCh);
                plain.nSamplesPerSec = static_cast<DWORD>(rate);
                plain.wBitsPerSample = 16;
                plain.nBlockAlign = static_cast<WORD>(targetCh * 2);
                plain.nAvgBytesPerSec = plain.nSamplesPerSec * plain.nBlockAlign;
                if (probeClient->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &plain, nullptr) == S_OK) {
                    chosenPlain = plain;
                    usePlain = true;
                    chosenPacking = spec.packing;
                    chosenContainerBits = 16;
                    chosenValidBits = 16;
                    chosenRate = rate;
                    foundFormat = true;
                    break;
                }
            }
        }
        if (foundFormat) break;
    }

    REFERENCE_TIME defPeriod = 0, minPeriod = 0;
    probeClient->GetDevicePeriod(&defPeriod, &minPeriod);
    safeRelease(probeClient);

    if (!foundFormat) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate(
                            "WasapiOutput",
                            "El DAC no acepta ningún formato PCM exclusivo compatible (¿modo exclusivo deshabilitado en Windows?).");
        }
        return false;
    }

    const WAVEFORMATEX *activeFmt = usePlain ? &chosenPlain : reinterpret_cast<const WAVEFORMATEX *>(&chosenExt);

    // Helper implementing Microsoft's official AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED alignment retry
    auto tryInitExclusive = [&](bool eventDriven, REFERENCE_TIME desiredDur, HRESULT &lastHr) -> bool {
        safeRelease(m_client);
        if (m_eventHandle) {
            CloseHandle(m_eventHandle);
            m_eventHandle = nullptr;
        }

        lastHr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void **>(&m_client));
        if (FAILED(lastHr) || !m_client) return false;

        const DWORD streamFlags = eventDriven ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0;
        const REFERENCE_TIME periodicity = eventDriven ? desiredDur : 0;

        lastHr = m_client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                      streamFlags,
                                      desiredDur,
                                      periodicity,
                                      activeFmt,
                                      nullptr);

        if (lastHr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
            UINT32 alignedFrames = 0;
            if (SUCCEEDED(m_client->GetBufferSize(&alignedFrames)) && alignedFrames > 0) {
                const REFERENCE_TIME alignedDur = static_cast<REFERENCE_TIME>(
                    (10000000.0 * static_cast<double>(alignedFrames) / static_cast<double>(chosenRate)) + 0.5);
                safeRelease(m_client);
                lastHr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                       reinterpret_cast<void **>(&m_client));
                if (FAILED(lastHr) || !m_client) return false;
                lastHr = m_client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                              streamFlags,
                                              alignedDur,
                                              eventDriven ? alignedDur : 0,
                                              activeFmt,
                                              nullptr);
            }
        }

        if (FAILED(lastHr)) {
            safeRelease(m_client);
            return false;
        }

        if (eventDriven) {
            m_eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!m_eventHandle || FAILED(m_client->SetEventHandle(m_eventHandle))) {
                if (m_eventHandle) {
                    CloseHandle(m_eventHandle);
                    m_eventHandle = nullptr;
                }
                safeRelease(m_client);
                return false;
            }
        }
        return true;
    };

    // Safe ~60 ms exclusive period/buffer (or driver default if larger) for glitch-free WSL/USB playback
    const REFERENCE_TIME targetEventDur = std::max<REFERENCE_TIME>(defPeriod > 0 ? defPeriod : 100000, 600000);
    const REFERENCE_TIME fallbackEventDur = (defPeriod > 0) ? defPeriod : 100000;
    constexpr REFERENCE_TIME kTimerBufferDur = 800000; // 80 ms for timer-driven push fallback

    HRESULT lastHr = E_FAIL;
    bool initialized = false;
    m_eventDriven = false;

    // 1. Try Event-Driven Exclusive at safe 60ms buffer, then at driver default period
    if (tryInitExclusive(true, targetEventDur, lastHr)) {
        initialized = true;
        m_eventDriven = true;
    } else if (fallbackEventDur != targetEventDur && tryInitExclusive(true, fallbackEventDur, lastHr)) {
        initialized = true;
        m_eventDriven = true;
    } else if (tryInitExclusive(false, kTimerBufferDur, lastHr)) {
        // 2. Automatic fallback to Timer-Driven Exclusive for USB DAC drivers that reject EVENTCALLBACK
        initialized = true;
        m_eventDriven = false;
    }

    if (!initialized) {
        if (errorOut) {
            if (lastHr == AUDCLNT_E_DEVICE_IN_USE) {
                *errorOut = QCoreApplication::translate(
                    "WasapiOutput",
                    "El DAC está siendo usado en modo exclusivo por otra aplicación.");
            } else if (lastHr == AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED) {
                *errorOut = QCoreApplication::translate(
                    "WasapiOutput",
                    "Windows tiene deshabilitado el modo exclusivo en las propiedades de este dispositivo de audio.");
            } else {
                *errorOut = QCoreApplication::translate(
                                "WasapiOutput",
                                "No se pudo abrir WASAPI Exclusivo en %1 (%2).")
                                .arg(m_deviceLabel, formatHresult(lastHr));
            }
        }
        return false;
    }

    m_sampleRate = chosenRate;
    m_channels = targetCh;
    m_packing = chosenPacking;
    m_bytesPerFrame = static_cast<size_t>(activeFmt->nBlockAlign);

    hr = m_client->GetBufferSize(&m_bufferFrames);
    if (FAILED(hr) || m_bufferFrames == 0) {
        if (errorOut) *errorOut = QCoreApplication::translate("WasapiOutput", "GetBufferSize falló en modo exclusivo.");
        return false;
    }
    m_periodFrames = m_eventDriven ? m_bufferFrames : std::max<uint32_t>(1, m_bufferFrames / 4);

    hr = m_client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&m_renderClient));
    if (FAILED(hr) || !m_renderClient) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "No se pudo obtener IAudioRenderClient (%1).")
                            .arg(formatHresult(hr));
        }
        return false;
    }

    // Prime exclusive buffer with silence before Start() (required by WASAPI Exclusive spec)
    BYTE *primeBuf = nullptr;
    if (SUCCEEDED(m_renderClient->GetBuffer(m_bufferFrames, &primeBuf)) && primeBuf) {
        m_renderClient->ReleaseBuffer(m_bufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    hr = m_client->Start();
    if (FAILED(hr)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("WasapiOutput", "IAudioClient::Start falló en modo exclusivo (%1).")
                            .arg(formatHresult(hr));
        }
        return false;
    }
    m_started = true;

    const QString modeTag = m_eventDriven
                                ? QStringLiteral("WASAPI Exclusive Event")
                                : QStringLiteral("WASAPI Exclusive Push");
    m_formatLabel = WindowsHardwareProbe::formatPcmSpecLabel(chosenContainerBits, chosenValidBits, false) +
                    QStringLiteral(" (") + modeTag + QLatin1Char(')');
    return true;
}

bool WasapiOutput::writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) {
    if (!m_client || !m_renderClient || frames == 0) return false;
    if (m_packing == PcmPacking::Float32) {
        return writeEncodedBytes(reinterpret_cast<const uint8_t *>(samples), frames, abortFlag);
    }
    const size_t totalSamples = frames * static_cast<size_t>(m_channels);
    m_s32Scratch.resize(totalSamples);
    for (size_t i = 0; i < totalSamples; ++i) {
        m_s32Scratch[i] = floatToS32(samples[i]);
    }
    return writeS32(m_s32Scratch.data(), frames, abortFlag);
}

bool WasapiOutput::writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) {
    if (!m_client || !m_renderClient || frames == 0) return false;
    const size_t totalSamples = frames * static_cast<size_t>(m_channels);

    switch (m_packing) {
    case PcmPacking::Int32:
        return writeEncodedBytes(reinterpret_cast<const uint8_t *>(samples), frames, abortFlag);

    case PcmPacking::Int24In32: {
        m_packBuf.resize(totalSamples * 4);
        auto *dst = reinterpret_cast<uint32_t *>(m_packBuf.data());
        for (size_t i = 0; i < totalSamples; ++i) {
            dst[i] = static_cast<uint32_t>(samples[i]) & 0xFFFFFF00u;
        }
        return writeEncodedBytes(m_packBuf.data(), frames, abortFlag);
    }

    case PcmPacking::Int24Packed: {
        m_packBuf.resize(totalSamples * 3);
        uint8_t *dst = m_packBuf.data();
        for (size_t i = 0; i < totalSamples; ++i) {
            const uint32_t u = static_cast<uint32_t>(samples[i]);
            dst[i * 3 + 0] = static_cast<uint8_t>((u >> 8) & 0xFFu);
            dst[i * 3 + 1] = static_cast<uint8_t>((u >> 16) & 0xFFu);
            dst[i * 3 + 2] = static_cast<uint8_t>((u >> 24) & 0xFFu);
        }
        return writeEncodedBytes(m_packBuf.data(), frames, abortFlag);
    }

    case PcmPacking::Int16: {
        m_packBuf.resize(totalSamples * 2);
        auto *dst = reinterpret_cast<int16_t *>(m_packBuf.data());
        for (size_t i = 0; i < totalSamples; ++i) {
            dst[i] = static_cast<int16_t>(samples[i] >> 16);
        }
        return writeEncodedBytes(m_packBuf.data(), frames, abortFlag);
    }

    case PcmPacking::Float32: {
        m_floatScratch.resize(totalSamples);
        constexpr float kInvS32 = 1.0f / 2147483648.0f;
        for (size_t i = 0; i < totalSamples; ++i) {
            m_floatScratch[i] = static_cast<float>(samples[i]) * kInvS32;
        }
        return writeEncodedBytes(reinterpret_cast<const uint8_t *>(m_floatScratch.data()), frames, abortFlag);
    }
    }
    return false;
}

bool WasapiOutput::writeEncodedBytes(const uint8_t *srcBytes,
                                     size_t frames,
                                     const std::atomic<bool> &abortFlag) {
    if (m_exclusive && m_eventDriven) {
        // Accumulate incoming bytes and submit exact full m_bufferFrames bursts on each event
        const size_t inBytes = frames * m_bytesPerFrame;
        const size_t fullBufBytes = static_cast<size_t>(m_bufferFrames) * m_bytesPerFrame;
        if (m_exclusivePendingOffset > 0 && m_exclusivePendingOffset >= m_exclusivePendingBytes.size()) {
            m_exclusivePendingBytes.clear();
            m_exclusivePendingOffset = 0;
        } else if (m_exclusivePendingOffset > fullBufBytes * 2) {
            m_exclusivePendingBytes.erase(
                m_exclusivePendingBytes.begin(),
                m_exclusivePendingBytes.begin() + static_cast<ptrdiff_t>(m_exclusivePendingOffset));
            m_exclusivePendingOffset = 0;
        }
        m_exclusivePendingBytes.insert(m_exclusivePendingBytes.end(), srcBytes, srcBytes + inBytes);

        while ((m_exclusivePendingBytes.size() - m_exclusivePendingOffset) >= fullBufBytes) {
            if (abortFlag.load(std::memory_order_relaxed)) {
                return false;
            }
            const DWORD waitRes = WaitForSingleObject(m_eventHandle, 120);
            if (abortFlag.load(std::memory_order_relaxed)) return false;
            if (waitRes == WAIT_TIMEOUT) {
                continue;
            }
            if (waitRes != WAIT_OBJECT_0) {
                return false;
            }

            BYTE *dst = nullptr;
            HRESULT hr = m_renderClient->GetBuffer(m_bufferFrames, &dst);
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
                m_deviceInvalidated.store(true, std::memory_order_release);
                return false;
            }
            if (FAILED(hr) || !dst) {
                return false;
            }
            std::memcpy(dst, m_exclusivePendingBytes.data() + m_exclusivePendingOffset, fullBufBytes);
            hr = m_renderClient->ReleaseBuffer(m_bufferFrames, 0);
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                m_deviceInvalidated.store(true, std::memory_order_release);
                return false;
            }
            m_exclusivePendingOffset += fullBufBytes;
        }
        return true;
    }

    size_t written = 0;
    while (written < frames) {
        if (abortFlag.load(std::memory_order_relaxed)) {
            return false;
        }

        UINT32 padding = 0;
        HRESULT hr = m_client->GetCurrentPadding(&padding);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
            m_deviceInvalidated.store(true, std::memory_order_release);
            return false;
        }
        if (FAILED(hr)) {
            return false;
        }
        const uint32_t availFrames = (padding < m_bufferFrames) ? (m_bufferFrames - padding) : 0;
        if (availFrames == 0) {
            if (m_eventDriven && m_eventHandle) {
                WaitForSingleObject(m_eventHandle, 50);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            continue;
        }

        const uint32_t toWrite = static_cast<uint32_t>(std::min<size_t>(frames - written, availFrames));
        BYTE *dst = nullptr;
        hr = m_renderClient->GetBuffer(toWrite, &dst);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
            m_deviceInvalidated.store(true, std::memory_order_release);
            return false;
        }
        if (FAILED(hr) || !dst) {
            return false;
        }
        std::memcpy(dst, srcBytes + written * m_bytesPerFrame, static_cast<size_t>(toWrite) * m_bytesPerFrame);
        hr = m_renderClient->ReleaseBuffer(toWrite, 0);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
            m_deviceInvalidated.store(true, std::memory_order_release);
            return false;
        }
        written += toWrite;
    }

    return true;
}

void WasapiOutput::setPaused(bool paused) {
    if (!m_client) return;
    if (paused) {
        m_client->Stop();
        m_started = false;
    } else {
        if (SUCCEEDED(m_client->Start())) {
            m_started = true;
        }
    }
}

void WasapiOutput::flush() {
    m_exclusivePendingBytes.clear();
    m_exclusivePendingOffset = 0;
    if (!m_client) return;
    const bool wasStarted = m_started;
    m_client->Stop();
    m_client->Reset();
    if (wasStarted) {
        if (m_exclusive && m_renderClient && m_bufferFrames > 0) {
            BYTE *prime = nullptr;
            if (SUCCEEDED(m_renderClient->GetBuffer(m_bufferFrames, &prime)) && prime) {
                m_renderClient->ReleaseBuffer(m_bufferFrames, AUDCLNT_BUFFERFLAGS_SILENT);
            }
        }
        m_client->Start();
    }
}

void WasapiOutput::drain(const std::atomic<bool> &abortFlag) {
    if (!m_client) return;
    if (m_exclusive && m_eventDriven) {
        const size_t tailBytes = m_exclusivePendingBytes.size() - m_exclusivePendingOffset;
        if (tailBytes > 0 && m_renderClient && m_eventHandle && !abortFlag.load(std::memory_order_relaxed)) {
            if (WaitForSingleObject(m_eventHandle, 150) == WAIT_OBJECT_0) {
                BYTE *dst = nullptr;
                if (SUCCEEDED(m_renderClient->GetBuffer(m_bufferFrames, &dst)) && dst) {
                    const size_t fullBytes = static_cast<size_t>(m_bufferFrames) * m_bytesPerFrame;
                    const size_t toCopy = std::min(tailBytes, fullBytes);
                    std::memcpy(dst, m_exclusivePendingBytes.data() + m_exclusivePendingOffset, toCopy);
                    if (toCopy < fullBytes) {
                        std::memset(dst + toCopy, 0, fullBytes - toCopy);
                    }
                    m_renderClient->ReleaseBuffer(m_bufferFrames, 0);
                }
            }
        }
        m_exclusivePendingBytes.clear();
        m_exclusivePendingOffset = 0;
        if (m_eventHandle && !abortFlag.load(std::memory_order_relaxed)) {
            WaitForSingleObject(m_eventHandle, 120);
        }
        return;
    }
    if (m_exclusive) return;
    for (int i = 0; i < 40; ++i) {
        if (abortFlag.load(std::memory_order_relaxed)) break;
        UINT32 padding = 0;
        if (FAILED(m_client->GetCurrentPadding(&padding)) || padding == 0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void WasapiOutput::close() {
    m_exclusivePendingBytes.clear();
    m_exclusivePendingOffset = 0;
    if (m_client) {
        m_client->Stop();
        m_client->Reset();
        m_started = false;
    }
    safeRelease(m_renderClient);
    safeRelease(m_client);
    safeRelease(m_device);
    if (m_eventHandle) {
        CloseHandle(m_eventHandle);
        m_eventHandle = nullptr;
    }
    if (m_mmcssHandle) {
        AvRevertMmThreadCharacteristics(m_mmcssHandle);
        m_mmcssHandle = nullptr;
    }
    if (m_comInitialized) {
        CoUninitialize();
        m_comInitialized = false;
    }
    m_bufferFrames = 0;
    m_periodFrames = 0;
}

} // namespace music
