#pragma once

#include "audio/AudioConfig.h"

#include <QList>
#include <QObject>
#include <QString>
#include <optional>

namespace music {

class WindowsHardwareProbe {
public:
    // Enumerates active Windows WASAPI audio render endpoints.
    // When probeExclusiveCaps is true, probes native Exclusive PCM formats & sample rates per DAC.
    static QList<WasapiDeviceInfo> enumerateDevices(bool probeExclusiveCaps = false);
    static std::optional<WasapiDeviceInfo> probeDeviceCapabilities(const QString &deviceId);
    static QString defaultDeviceId();

    // Hardware / endpoint volume control via IAudioEndpointVolume (works in both Shared & Exclusive)
    static std::optional<float> readEndpointVolume(const QString &deviceId);
    static bool setEndpointVolume(const QString &deviceId, float linear01);
    static bool setEndpointMute(const QString &deviceId, bool muted);

    // Pure cross-platform helpers (unit-tested on all platforms)
    static int chooseBestSampleRate(int requestedRate, const QList<int> &supportedRates);
    static QString formatPcmSpecLabel(int containerBits, int validBits, bool isFloat);
    static QList<int> standardAudiophileSampleRates();
};

// Hotplug / default-device change monitor using IMMNotificationClient on Windows
class WindowsEndpointWatcher : public QObject {
    Q_OBJECT

public:
    explicit WindowsEndpointWatcher(QObject *parent = nullptr);
    ~WindowsEndpointWatcher() override;

signals:
    void endpointsChanged();
    void defaultEndpointChanged(const QString &newDefaultDeviceId);

private:
    class Impl;
    Impl *m_impl = nullptr;
};

} // namespace music
