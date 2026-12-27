#pragma once

#include "audio/AudioConfig.h"
#include "audio/AudioDsp.h"
#include "audio/AudioOutputSink.h"
#include "audio/FfmpegDecoder.h"

#include <QMediaPlayer>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QVector>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace music {

#ifdef HAVE_LINUX_AUDIO_ENGINE
class AlsaCardReservation;
#endif

// Unified native audiophile audio engine shared across Linux (PipeWire Native + ALSA Direct)
// and Windows (WASAPI Shared + WASAPI Exclusive), powered by FFmpeg + SoXR VHQ 28-bit + 64-bit AudioDsp.
class NativeAudioEngine : public QObject {
    Q_OBJECT

public:
    explicit NativeAudioEngine(QObject *parent = nullptr);
    ~NativeAudioEngine() override;

    void setSettings(const AudioEngineSettings &settings);
    AudioEngineSettings settings() const;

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

signals:
    void playbackStateChanged(QMediaPlayer::PlaybackState state);
    void positionChanged(qint64 positionMs);
    void durationChanged(qint64 durationMs);
    void endOfMedia();
    void gaplessTransitioned(const QString &newFilePath);
    void audioSamplesReady(const QVector<float> &monoSamples, int sampleRate);
    void signalPathChanged(const SignalPathInfo &info);
    void mediaLoadingChanged(bool loading);
    void errorOccurred(const QString &message);

private:
    struct Command {
        enum class Type {
            LoadAndPlay,
            Play,
            Pause,
            Stop,
            Seek,
            UpdateSettings,
            SetNextTrack,
            RefreshHardware,
            Shutdown
        };
        Type type = Type::Stop;
        QString filePath;
        qint64 seekMs = 0;
        AudioEngineSettings settings;
    };

    void workerLoop();
    void enqueueCommand(Command cmd);
    bool openTrackInternal(const QString &filePath, qint64 startMs = 0);
    bool openOutputForDecoder(FfmpegDecoder &decoder);
    void closeOutput(bool releaseExclusiveReservation = true);
    void tryPreloadNextTrack();
    bool performGaplessSwap();
    void updateDspParameters(const FfmpegDecoder *decoder);
    void publishSignalPath(bool queryHardware);
    void setState(QMediaPlayer::PlaybackState newState);
    bool isExclusiveBackend(AudioBackendType backend) const;

    // Synchronization
    mutable std::mutex m_cmdMutex;
    std::condition_variable m_cmdCv;
    std::condition_variable m_syncCv;
    std::deque<Command> m_commands;
    std::atomic<bool> m_abortWait{false};
    std::atomic<bool> m_running{true};
    bool m_filesReleased = true;

    // Shared observable state
    mutable QMutex m_stateMutex;
    AudioEngineSettings m_publicSettings;
    SignalPathInfo m_signalPath;
    std::atomic<int> m_playbackState{static_cast<int>(QMediaPlayer::StoppedState)};
    std::atomic<qint64> m_positionMs{0};
    std::atomic<qint64> m_durationMs{0};

    // Fast-path real-time DSP controls (updated from UI thread without stopping stream)
    std::atomic<float> m_volume{0.8f};
    std::atomic<bool> m_muted{false};
    mutable std::mutex m_liveDspMutex;
    AudioEngineSettings m_workerSettings;
    bool m_liveDspDirty = false;

    // Worker-thread-only state
    std::unique_ptr<FfmpegDecoder> m_decoder;
    std::unique_ptr<FfmpegDecoder> m_nextDecoder;
    QString m_currentFilePath;
    QString m_nextTrackFilePath;
    bool m_nextPreloadAttempted = false;

    AudioDsp m_dsp;
#ifdef HAVE_LINUX_AUDIO_ENGINE
    std::unique_ptr<AlsaCardReservation> m_alsaReservation;
#endif
    std::unique_ptr<AudioOutputSink> m_output;
    int m_activeSampleRate = 0;
    int m_activeChannels = 2;
    bool m_useBitExactInt32 = false;
    QString m_activeOutputFormatLabel;
    QString m_activeOutputDeviceLabel;
    std::atomic<int> m_activeAlsaCardIndex{-1};
    int m_activeAlsaDeviceIndex = 0;
    double m_currentReplayGainDb = 0.0;

    std::thread m_workerThread;
};

} // namespace music
