#include "audio/EngineAudioBridge.h"

#include <QMetaObject>

#ifdef HAVE_MUSIC_ENGINE_AUDIO
#include "audio/audio_dsp.hpp"
#include "audio/linux_hardware_probe.hpp"
#include "audio/native_audio_engine.hpp"
#endif

namespace music {

#ifdef HAVE_MUSIC_ENGINE_AUDIO

namespace {

me::AudioEngineSettings toEngineSettings(const AudioEngineSettings &cfg) {
    me::AudioEngineSettings out;
    switch (cfg.backend) {
    case AudioBackendType::PipeWireNative: out.backend = me::AudioBackendType::PipeWireNative; break;
    case AudioBackendType::AlsaDirect:     out.backend = me::AudioBackendType::AlsaDirect; break;
    case AudioBackendType::QtMultimedia:   out.backend = me::AudioBackendType::QtMultimedia; break;
    }
    out.pipewireTarget = cfg.pipewireTarget.toStdString();
    out.alsaDevice = cfg.alsaDevice.toStdString();
    out.alsaCardIndex = cfg.alsaCardIndex;
    out.bitPerfectMode = cfg.bitPerfectMode;
    out.gaplessPlayback = cfg.gaplessPlayback;
    out.resamplerQuality = static_cast<me::ResamplerQuality>(static_cast<int>(cfg.resamplerQuality));
    out.replayGainMode = static_cast<me::ReplayGainMode>(static_cast<int>(cfg.replayGainMode));
    out.replayGainPreampDb = cfg.replayGainPreampDb;
    out.volumeControlMode = static_cast<me::VolumeControlMode>(static_cast<int>(cfg.volumeControlMode));
    out.eq.enabled = cfg.eq.enabled;
    out.eq.preampDb = cfg.eq.preampDb;
    out.eq.bandGainsDb = cfg.eq.bandGainsDb;
    return out;
}

QMediaPlayer::PlaybackState fromEngineState(me::PlaybackState st) {
    switch (st) {
    case me::PlaybackState::Playing: return QMediaPlayer::PlayingState;
    case me::PlaybackState::Paused:  return QMediaPlayer::PausedState;
    case me::PlaybackState::Stopped:
    default:                         return QMediaPlayer::StoppedState;
    }
}

SignalPathInfo fromEngineSignalPath(const me::SignalPathInfo &in) {
    SignalPathInfo out;
    out.sourceCodec = QString::fromStdString(in.sourceCodec);
    out.sourceSampleRate = in.sourceSampleRate;
    out.sourceBitDepth = in.sourceBitDepth;
    out.sourceChannels = in.sourceChannels;
    out.sourceBitrateKbps = in.sourceBitrateKbps;
    out.appliedReplayGainDb = in.appliedReplayGainDb;
    out.bitPerfectRequested = in.bitPerfectRequested;
    out.isBitPerfect = in.isBitPerfect;
    out.eqActive = in.eqActive;
    out.replayGainActive = in.replayGainActive;
    out.resamplingActive = in.resamplingActive;
    out.resamplerLabel = QString::fromStdString(in.resamplerLabel);
    out.softwareVolumeActive = in.softwareVolumeActive;
    out.hardwareMixerActive = in.hardwareMixerActive;
    out.gaplessArmed = in.gaplessArmed;
    out.backendName = QString::fromStdString(in.backendName);
    out.outputDeviceName = QString::fromStdString(in.outputDeviceName);
    out.outputSampleRate = in.outputSampleRate;
    out.outputFormat = QString::fromStdString(in.outputFormat);
    out.hardwareDetected = in.hardwareDetected;
    out.hardwareRunning = in.hardwareRunning;
    out.hardwareRate = in.hardwareRate;
    out.hardwareFormat = QString::fromStdString(in.hardwareFormat);
    out.hardwarePeriodSize = in.hardwarePeriodSize;
    out.hardwareBufferSize = in.hardwareBufferSize;
    return out;
}

AlsaCardInfo fromEngineAlsaCard(const me::AlsaCardInfo &in) {
    AlsaCardInfo out;
    out.cardIndex = in.cardIndex;
    out.deviceIndex = in.deviceIndex;
    out.hwId = QString::fromStdString(in.hwId);
    out.cardId = QString::fromStdString(in.cardId);
    out.cardName = QString::fromStdString(in.cardName);
    out.deviceName = QString::fromStdString(in.deviceName);
    out.pipewireSink = QString::fromStdString(in.pipewireSink);
    out.mixerControl = QString::fromStdString(in.mixerControl);
    for (const auto &f : in.supportedFormats) out.supportedFormats.append(QString::fromStdString(f));
    for (int r : in.supportedRates) out.supportedRates.append(r);
    out.isRunning = in.isRunning;
    out.activeFormat = QString::fromStdString(in.activeFormat);
    out.activeRate = in.activeRate;
    out.activeChannels = in.activeChannels;
    out.activePeriodSize = in.activePeriodSize;
    out.activeBufferSize = in.activeBufferSize;
    return out;
}

PipeWireSinkInfo fromEnginePwSink(const me::PipeWireSinkInfo &in) {
    PipeWireSinkInfo out;
    out.nodeId = in.nodeId;
    out.alsaCardIndex = in.alsaCardIndex;
    out.name = QString::fromStdString(in.name);
    out.description = QString::fromStdString(in.description);
    out.sampleSpec = QString::fromStdString(in.sampleSpec);
    out.state = QString::fromStdString(in.state);
    out.isDefault = in.isDefault;
    return out;
}

} // namespace

EngineAudioBridge::EngineAudioBridge(QObject *parent)
    : QObject(parent)
    , m_engine(std::make_unique<me::NativeAudioEngine>())
    , m_volumeWatcher(std::make_unique<me::LinuxSystemVolumeWatcher>()) {
    me::EngineCallbacks cbs;
    cbs.onStateChanged = [this](me::PlaybackState st) {
        const auto qst = fromEngineState(st);
        QMetaObject::invokeMethod(this, [this, qst]() {
            emit playbackStateChanged(qst);
        }, Qt::QueuedConnection);
    };
    cbs.onPositionChanged = [this](int64_t pos) {
        QMetaObject::invokeMethod(this, [this, pos]() {
            emit positionChanged(static_cast<qint64>(pos));
        }, Qt::QueuedConnection);
    };
    cbs.onDurationChanged = [this](int64_t dur) {
        QMetaObject::invokeMethod(this, [this, dur]() {
            emit durationChanged(static_cast<qint64>(dur));
        }, Qt::QueuedConnection);
    };
    cbs.onEndOfMedia = [this]() {
        QMetaObject::invokeMethod(this, [this]() {
            emit endOfMedia();
        }, Qt::QueuedConnection);
    };
    cbs.onGaplessTransitioned = [this](const std::string &path) {
        const QString qpath = QString::fromStdString(path);
        QMetaObject::invokeMethod(this, [this, qpath]() {
            emit gaplessTransitioned(qpath);
        }, Qt::QueuedConnection);
    };
    cbs.onAudioSamplesReady = [this](const float *samples, size_t count, int sampleRate) {
        QVector<float> copy(static_cast<qsizetype>(count));
        if (count > 0) {
            std::copy_n(samples, count, copy.data());
        }
        QMetaObject::invokeMethod(this, [this, copy = std::move(copy), sampleRate]() {
            emit audioSamplesReady(copy, sampleRate);
        }, Qt::QueuedConnection);
    };
    cbs.onSignalPathChanged = [this](const me::SignalPathInfo &info) {
        const SignalPathInfo qinfo = fromEngineSignalPath(info);
        QMetaObject::invokeMethod(this, [this, qinfo]() {
            emit signalPathChanged(qinfo);
        }, Qt::QueuedConnection);
    };
    cbs.onMediaLoadingChanged = [this](bool loading) {
        QMetaObject::invokeMethod(this, [this, loading]() {
            emit mediaLoadingChanged(loading);
        }, Qt::QueuedConnection);
    };
    cbs.onError = [this](const std::string &err) {
        const QString qerr = QString::fromStdString(err);
        QMetaObject::invokeMethod(this, [this, qerr]() {
            emit errorOccurred(qerr);
        }, Qt::QueuedConnection);
    };
    m_engine->setCallbacks(std::move(cbs));

    m_volumeWatcher->setCallback([this](float vol, bool muted) {
        QMetaObject::invokeMethod(this, [this, vol, muted]() {
            emit systemVolumeChanged(vol, muted);
        }, Qt::QueuedConnection);
    });
}

EngineAudioBridge::~EngineAudioBridge() {
    if (m_volumeWatcher) m_volumeWatcher->stop();
    if (m_engine) m_engine->stop();
}

void EngineAudioBridge::setSettings(const AudioEngineSettings &settings) {
    m_engine->setSettings(toEngineSettings(settings));
}

void EngineAudioBridge::setVolume(float linear01) { m_engine->setVolume(linear01); }
void EngineAudioBridge::setMuted(bool muted) { m_engine->setMuted(muted); }
void EngineAudioBridge::loadAndPlay(const QString &filePath, qint64 startMs) {
    m_engine->loadAndPlay(filePath.toStdString(), static_cast<int64_t>(startMs));
}
void EngineAudioBridge::setNextTrackFile(const QString &filePath) {
    m_engine->setNextTrackFile(filePath.toStdString());
}
void EngineAudioBridge::play() { m_engine->play(); }
void EngineAudioBridge::pause() { m_engine->pause(); }
void EngineAudioBridge::stop() { m_engine->stop(); }
void EngineAudioBridge::stopAndWaitForFileRelease() { m_engine->stopAndWaitForFileRelease(); }
void EngineAudioBridge::seek(qint64 positionMs) { m_engine->seek(static_cast<int64_t>(positionMs)); }
void EngineAudioBridge::refreshLiveHardwareInfo() { m_engine->refreshLiveHardwareInfo(); }
QMediaPlayer::PlaybackState EngineAudioBridge::playbackState() const { return fromEngineState(m_engine->playbackState()); }
qint64 EngineAudioBridge::position() const { return static_cast<qint64>(m_engine->position()); }
qint64 EngineAudioBridge::duration() const { return static_cast<qint64>(m_engine->duration()); }
int EngineAudioBridge::activeAlsaCardIndex() const { return m_engine->activeAlsaCardIndex(); }
SignalPathInfo EngineAudioBridge::signalPath() const { return fromEngineSignalPath(m_engine->signalPath()); }

void EngineAudioBridge::startSystemVolumeWatch(const QString &pipewireSink) {
    m_volumeWatcher->setTargetSink(pipewireSink.toStdString());
    m_volumeWatcher->start();
}

void EngineAudioBridge::stopSystemVolumeWatch() {
    m_volumeWatcher->stop();
}

void EngineAudioBridge::markSystemVolumeSelfWrite(float linear01, bool muted) {
    m_volumeWatcher->markSelfWrite(linear01, muted);
}

QList<AlsaCardInfo> EngineAudioBridge::enumerateAlsaCards() {
    QList<AlsaCardInfo> out;
    for (const auto &c : me::LinuxHardwareProbe::enumerateAlsaCards()) {
        out.append(fromEngineAlsaCard(c));
    }
    return out;
}

QList<PipeWireSinkInfo> EngineAudioBridge::enumeratePipeWireSinks() {
    QList<PipeWireSinkInfo> out;
    for (const auto &s : me::LinuxHardwareProbe::enumeratePipeWireSinks()) {
        out.append(fromEnginePwSink(s));
    }
    return out;
}

QList<int> EngineAudioBridge::queryPipeWireAllowedRates() {
    QList<int> out;
    for (int r : me::LinuxHardwareProbe::queryPipeWireAllowedRates()) out.append(r);
    return out;
}

std::optional<AlsaCardInfo> EngineAudioBridge::findActiveHardwareCard(const QString &hintName) {
    if (auto c = me::LinuxHardwareProbe::findActiveHardwareCard(hintName.toStdString())) {
        return fromEngineAlsaCard(*c);
    }
    return std::nullopt;
}

std::optional<float> EngineAudioBridge::readAlsaMixerVolume(int cardIndex, const QString &controlName) {
    return me::LinuxHardwareProbe::readAlsaMixerVolume(cardIndex, controlName.toStdString());
}

bool EngineAudioBridge::setAlsaMixerVolume(int cardIndex, float linear01, const QString &controlName) {
    return me::LinuxHardwareProbe::setAlsaMixerVolume(cardIndex, linear01, controlName.toStdString());
}

bool EngineAudioBridge::setAlsaMixerMute(int cardIndex, bool muted, const QString &controlName) {
    return me::LinuxHardwareProbe::setAlsaMixerMute(cardIndex, muted, controlName.toStdString());
}

std::optional<float> EngineAudioBridge::readPipeWireSinkVolume(const QString &sinkName) {
    return me::LinuxHardwareProbe::readPipeWireSinkVolume(sinkName.toStdString());
}

std::optional<bool> EngineAudioBridge::readPipeWireSinkMute(const QString &sinkName) {
    return me::LinuxHardwareProbe::readPipeWireSinkMute(sinkName.toStdString());
}

bool EngineAudioBridge::setPipeWireSinkVolume(const QString &sinkName, float linear01) {
    return me::LinuxHardwareProbe::setPipeWireSinkVolume(sinkName.toStdString(), linear01);
}

bool EngineAudioBridge::setPipeWireSinkMute(const QString &sinkName, bool muted) {
    return me::LinuxHardwareProbe::setPipeWireSinkMute(sinkName.toStdString(), muted);
}

QMap<QString, std::array<double, 10>> EngineAudioBridge::eqPresets() {
    QMap<QString, std::array<double, 10>> map;
    for (const auto &kv : me::AudioDsp::eqPresets()) {
        map.insert(QString::fromStdString(kv.first), kv.second);
    }
    return map;
}

#else

EngineAudioBridge::EngineAudioBridge(QObject *parent) : QObject(parent) {}
EngineAudioBridge::~EngineAudioBridge() = default;
void EngineAudioBridge::setSettings(const AudioEngineSettings &) {}
void EngineAudioBridge::setVolume(float) {}
void EngineAudioBridge::setMuted(bool) {}
void EngineAudioBridge::loadAndPlay(const QString &, qint64) {}
void EngineAudioBridge::setNextTrackFile(const QString &) {}
void EngineAudioBridge::play() {}
void EngineAudioBridge::pause() {}
void EngineAudioBridge::stop() {}
void EngineAudioBridge::stopAndWaitForFileRelease() {}
void EngineAudioBridge::seek(qint64) {}
void EngineAudioBridge::refreshLiveHardwareInfo() {}
QMediaPlayer::PlaybackState EngineAudioBridge::playbackState() const { return QMediaPlayer::StoppedState; }
qint64 EngineAudioBridge::position() const { return 0; }
qint64 EngineAudioBridge::duration() const { return 0; }
int EngineAudioBridge::activeAlsaCardIndex() const { return -1; }
SignalPathInfo EngineAudioBridge::signalPath() const { return {}; }
void EngineAudioBridge::startSystemVolumeWatch(const QString &) {}
void EngineAudioBridge::stopSystemVolumeWatch() {}
void EngineAudioBridge::markSystemVolumeSelfWrite(float, bool) {}
QList<AlsaCardInfo> EngineAudioBridge::enumerateAlsaCards() { return {}; }
QList<PipeWireSinkInfo> EngineAudioBridge::enumeratePipeWireSinks() { return {}; }
QList<int> EngineAudioBridge::queryPipeWireAllowedRates() { return {}; }
std::optional<AlsaCardInfo> EngineAudioBridge::findActiveHardwareCard(const QString &) { return std::nullopt; }
std::optional<float> EngineAudioBridge::readAlsaMixerVolume(int, const QString &) { return std::nullopt; }
bool EngineAudioBridge::setAlsaMixerVolume(int, float, const QString &) { return false; }
bool EngineAudioBridge::setAlsaMixerMute(int, bool, const QString &) { return false; }
std::optional<float> EngineAudioBridge::readPipeWireSinkVolume(const QString &) { return std::nullopt; }
std::optional<bool> EngineAudioBridge::readPipeWireSinkMute(const QString &) { return std::nullopt; }
bool EngineAudioBridge::setPipeWireSinkVolume(const QString &, float) { return false; }
bool EngineAudioBridge::setPipeWireSinkMute(const QString &, bool) { return false; }
QMap<QString, std::array<double, 10>> EngineAudioBridge::eqPresets() { return {}; }

#endif

} // namespace music
