#include "audio/AudioConfig.h"

#include <QSettings>

namespace music {

AudioEngineSettings AudioEngineSettings::load() {
    QSettings s;
    AudioEngineSettings cfg;
#ifdef HAVE_LINUX_AUDIO_ENGINE
    constexpr int defaultBackend = static_cast<int>(AudioBackendType::PipeWireNative);
#elif defined(HAVE_WINDOWS_AUDIO_ENGINE)
    constexpr int defaultBackend = static_cast<int>(AudioBackendType::WasapiShared);
#else
    constexpr int defaultBackend = static_cast<int>(AudioBackendType::QtMultimedia);
#endif
    cfg.backend = static_cast<AudioBackendType>(s.value(QStringLiteral("audioEngine/backend"), defaultBackend).toInt());
#ifdef HAVE_LINUX_AUDIO_ENGINE
    if (cfg.backend == AudioBackendType::WasapiShared || cfg.backend == AudioBackendType::WasapiExclusive) {
        cfg.backend = AudioBackendType::PipeWireNative;
    }
#elif defined(HAVE_WINDOWS_AUDIO_ENGINE)
    if (cfg.backend == AudioBackendType::PipeWireNative || cfg.backend == AudioBackendType::AlsaDirect) {
        cfg.backend = AudioBackendType::WasapiShared;
    }
#else
    cfg.backend = AudioBackendType::QtMultimedia;
#endif
    cfg.pipewireTarget = s.value(QStringLiteral("audioEngine/pipewireTarget")).toString();
    cfg.alsaDevice = s.value(QStringLiteral("audioEngine/alsaDevice"), QStringLiteral("hw:0,0")).toString();
    cfg.alsaCardIndex = s.value(QStringLiteral("audioEngine/alsaCardIndex"), 0).toInt();
    cfg.wasapiDeviceId = s.value(QStringLiteral("audioEngine/wasapiDeviceId")).toString();
    cfg.bitPerfectMode = s.value(QStringLiteral("audioEngine/bitPerfect"), false).toBool();
    cfg.gaplessPlayback = s.value(QStringLiteral("audioEngine/gapless"), true).toBool();
    cfg.resamplerQuality = static_cast<ResamplerQuality>(
        s.value(QStringLiteral("audioEngine/resamplerQuality"), static_cast<int>(ResamplerQuality::SoXrVhq)).toInt());
    cfg.replayGainMode = static_cast<ReplayGainMode>(
        s.value(QStringLiteral("audioEngine/replayGainMode"), static_cast<int>(ReplayGainMode::Off)).toInt());
    cfg.replayGainPreampDb = s.value(QStringLiteral("audioEngine/replayGainPreampDb"), 0.0).toDouble();
    cfg.volumeControlMode = static_cast<VolumeControlMode>(
        s.value(QStringLiteral("audioEngine/volumeControlMode"), static_cast<int>(VolumeControlMode::Software)).toInt());

    cfg.eq.enabled = s.value(QStringLiteral("audioEngine/eqEnabled"), false).toBool();
    cfg.eq.preampDb = s.value(QStringLiteral("audioEngine/eqPreampDb"), 0.0).toDouble();
    for (int i = 0; i < 10; ++i) {
        cfg.eq.bandGainsDb[i] = s.value(QStringLiteral("audioEngine/eqBand%1").arg(i), 0.0).toDouble();
    }
    return cfg;
}

void AudioEngineSettings::save() const {
    QSettings s;
    s.setValue(QStringLiteral("audioEngine/backend"), static_cast<int>(backend));
    s.setValue(QStringLiteral("audioEngine/pipewireTarget"), pipewireTarget);
    s.setValue(QStringLiteral("audioEngine/alsaDevice"), alsaDevice);
    s.setValue(QStringLiteral("audioEngine/alsaCardIndex"), alsaCardIndex);
    s.setValue(QStringLiteral("audioEngine/wasapiDeviceId"), wasapiDeviceId);
    s.setValue(QStringLiteral("audioEngine/bitPerfect"), bitPerfectMode);
    s.setValue(QStringLiteral("audioEngine/gapless"), gaplessPlayback);
    s.setValue(QStringLiteral("audioEngine/resamplerQuality"), static_cast<int>(resamplerQuality));
    s.setValue(QStringLiteral("audioEngine/replayGainMode"), static_cast<int>(replayGainMode));
    s.setValue(QStringLiteral("audioEngine/replayGainPreampDb"), replayGainPreampDb);
    s.setValue(QStringLiteral("audioEngine/volumeControlMode"), static_cast<int>(volumeControlMode));

    s.setValue(QStringLiteral("audioEngine/eqEnabled"), eq.enabled);
    s.setValue(QStringLiteral("audioEngine/eqPreampDb"), eq.preampDb);
    for (int i = 0; i < 10; ++i) {
        s.setValue(QStringLiteral("audioEngine/eqBand%1").arg(i), eq.bandGainsDb[i]);
    }
}

QString AlsaCardInfo::displayName() const {
    if (!deviceName.isEmpty() && deviceName != cardName) {
        return QStringLiteral("%1 — %2 (%3)").arg(cardName, deviceName, hwId);
    }
    return QStringLiteral("%1 (%2)").arg(cardName, hwId);
}

QString WasapiDeviceInfo::displayName() const {
    QString label = friendlyName.isEmpty() ? id : friendlyName;
    if (mixSampleRate > 0) {
        const QString rateStr = QString::number(mixSampleRate / 1000.0, 'f', (mixSampleRate % 1000 == 0) ? 0 : 1);
        label += QStringLiteral(" [%1 kHz").arg(rateStr);
        if (!mixFormatLabel.isEmpty()) {
            label += QStringLiteral(" • %1").arg(mixFormatLabel);
        }
        label += QLatin1Char(']');
    }
    return label;
}

QString SignalPathInfo::summaryBadge() const {
    const int rate = hardwareRate > 0 ? hardwareRate : outputSampleRate;
    const QString rateStr = rate > 0
                                ? QStringLiteral("%1 kHz").arg(QString::number(rate / 1000.0, 'f', (rate % 1000 == 0) ? 0 : 1))
                                : QString();
    const QString fmt = !hardwareFormat.isEmpty() ? hardwareFormat : outputFormat;

    QStringList parts;
    if (isBitPerfect) {
        parts << QStringLiteral("Bit-Perfect");
    } else if (!backendName.isEmpty()) {
        parts << backendName;
    }
    if (!outputDeviceName.isEmpty()) {
        parts << outputDeviceName;
    }
    if (!rateStr.isEmpty()) {
        parts << rateStr;
    }
    if (!fmt.isEmpty()) {
        parts << fmt;
    }
    return parts.join(QStringLiteral(" • "));
}

} // namespace music
