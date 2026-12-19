#pragma once

#include "audio/AudioConfig.h"

#include <QList>
#include <QString>
#include <optional>

namespace music {

class LinuxHardwareProbe {
public:
    static QList<AlsaCardInfo> enumerateAlsaCards();
    static std::optional<AlsaCardInfo> queryLiveAlsaHardware(int cardIndex, int deviceIndex = 0);
    static std::optional<AlsaCardInfo> findActiveHardwareCard(const QString &hintName = QString());

    static QList<PipeWireSinkInfo> enumeratePipeWireSinks();
    static QList<int> queryPipeWireAllowedRates();
    static bool suspendPipeWireSink(const QString &sinkName, bool suspend);

    // Hardware ALSA Mixer volume control (0.0 .. 1.0)
    static QString findPlaybackMixerControl(int cardIndex);
    static std::optional<float> readAlsaMixerVolume(int cardIndex, const QString &controlName = QString());
    static bool setAlsaMixerVolume(int cardIndex, float linear01, const QString &controlName = QString());
    static bool setAlsaMixerMute(int cardIndex, bool muted, const QString &controlName = QString());

    // Pure parsing helpers (unit-testable without real hardware!)
    static void parseProcStream0(const QString &text, QStringList &formatsOut, QList<int> &ratesOut);
    static void parseProcHwParams(const QString &text, AlsaCardInfo &infoOut);
    static QList<int> parsePipeWireAllowedRatesOutput(const QString &text);
};

} // namespace music
