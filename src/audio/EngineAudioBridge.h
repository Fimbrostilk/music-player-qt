#pragma once

#include "audio/AudioConfig.h"

#include <QList>
#include <QMap>
#include <QMediaPlayer>
#include <QObject>
#include <QString>
#include <QVector>
#include <array>
#include <memory>
#include <optional>

namespace me {
class NativeAudioEngine;
class LinuxSystemVolumeWatcher;
} // namespace me

namespace music {

// Thin Qt6 bridge wrapping music-engine's pure C++20 audio engine, hardware probes,
// PipeWire system volume watcher, and EQ presets.
class EngineAudioBridge : public QObject {
    Q_OBJECT

public:
    explicit EngineAudioBridge(QObject *parent = nullptr);
    ~EngineAudioBridge() override;

    void setSettings(const AudioEngineSettings &settings);
    void setVolume(float linear01);
    void setMuted(bool muted);

    void loadAndPlay(const QString &filePath, qint64 startMs = 0);
    void setNextTrackFile(const QString &filePath);
    void play();
    void pause();
    void stop();
    void stopAndWaitForFileRelease();
    void seek(qint64 positionMs);
    void refreshLiveHardwareInfo();

    QMediaPlayer::PlaybackState playbackState() const;
    qint64 position() const;
    qint64 duration() const;
    int activeAlsaCardIndex() const;
    SignalPathInfo signalPath() const;

    void startSystemVolumeWatch(const QString &pipewireSink);
    void stopSystemVolumeWatch();
    void markSystemVolumeSelfWrite(float linear01, bool muted);

    // Hardware & PipeWire helpers returning Qt types
    static QList<AlsaCardInfo> enumerateAlsaCards();
    static QList<PipeWireSinkInfo> enumeratePipeWireSinks();
    static QList<int> queryPipeWireAllowedRates();
    static std::optional<AlsaCardInfo> findActiveHardwareCard(const QString &hintName = {});
    static std::optional<float> readAlsaMixerVolume(int cardIndex, const QString &controlName = {});
    static bool setAlsaMixerVolume(int cardIndex, float linear01, const QString &controlName = {});
    static bool setAlsaMixerMute(int cardIndex, bool muted, const QString &controlName = {});
    static std::optional<float> readPipeWireSinkVolume(const QString &sinkName = {});
    static std::optional<bool> readPipeWireSinkMute(const QString &sinkName = {});
    static bool setPipeWireSinkVolume(const QString &sinkName, float linear01);
    static bool setPipeWireSinkMute(const QString &sinkName, bool muted);

    static QMap<QString, std::array<double, 10>> eqPresets();

signals:
    void playbackStateChanged(QMediaPlayer::PlaybackState state);
    void positionChanged(qint64 positionMs);
    void durationChanged(qint64 durationMs);
    void endOfMedia();
    void gaplessTransitioned(const QString &newFilePath);
    void audioSamplesReady(const QVector<float> &monoSamples, int sampleRate);
    void signalPathChanged(const music::SignalPathInfo &info);
    void mediaLoadingChanged(bool loading);
    void errorOccurred(const QString &message);
    void systemVolumeChanged(float linear01, bool muted);

private:
#ifdef HAVE_MUSIC_ENGINE_AUDIO
    std::unique_ptr<me::NativeAudioEngine> m_engine;
    std::unique_ptr<me::LinuxSystemVolumeWatcher> m_volumeWatcher;
#endif
};

} // namespace music
