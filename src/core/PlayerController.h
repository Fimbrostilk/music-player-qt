#pragma once

#include "audio/AudioConfig.h"
#include "models/Track.h"

#include <QAudioBuffer>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QAudioBufferOutput>
#endif
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioOutput>
#include <QList>
#include <QMediaDevices>
#include <QMediaPlayer>
#include <QObject>
#include <QStringList>
#include <QThread>
#include <QVector>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>

namespace music {

#ifdef HAVE_NATIVE_AUDIO_ENGINE
class NativeAudioEngine;
#endif
#ifdef HAVE_WINDOWS_AUDIO_ENGINE
class WindowsEndpointWatcher;
#endif

class PlayerController : public QObject {
    Q_OBJECT

public:
    explicit PlayerController(QObject *parent = nullptr);
    ~PlayerController() override;

    // Queue management
    void setQueueAndPlay(const QList<Track> &tracks, int startIndex = 0);
    void setQueue(const QList<Track> &tracks, int startIndex = -1);
    void enqueueTracks(const QList<Track> &tracks);
    void enqueueNext(const Track &track);
    void playQueueIndex(int index);
    void removeQueueItem(int index);
    void moveQueueItem(int fromIndex, int toIndex);
    void clearQueue();
    void updateTrackMetadata(const Track &updated);
    void updateRenamedPaths(const QString &oldPath, const QString &newPath);

    struct SuspendedMediaState {
        bool wasActive = false;
        bool wasPlaying = false;
        qint64 positionMs = 0;
        int queueIndex = -1;
    };
    SuspendedMediaState suspendMediaForFileOperation(const QStringList &targetPaths);
    void resumeMediaAfterFileOperation(const SuspendedMediaState &state);

    const QList<Track> &queue() const { return m_queue; }
    int currentIndex() const { return m_currentIndex; }
    std::optional<Track> currentTrack() const;

    // Playback state & controls
    QMediaPlayer::PlaybackState playbackState() const;
    bool isPlaying() const;
    qint64 positionMs() const;
    qint64 durationMs() const;
    float volume() const;
    bool isMuted() const;
    bool isShuffle() const { return m_shuffle; }
    RepeatMode repeatMode() const { return m_repeatMode; }

    bool canGoNext() const;
    bool canGoPrevious() const;

    // Audio output device inspection & selection (QtMultimedia fallback + cross-platform)
    QAudioDevice audioDevice() const;
    QList<QAudioDevice> availableAudioDevices() const;
    bool setAudioDevice(const QAudioDevice &device);
    bool setAudioDeviceById(const QByteArray &deviceId);
    static QString sampleFormatName(QAudioFormat::SampleFormat fmt);

    // High-resolution native audiophile engine (Linux PipeWire/ALSA & Windows WASAPI Shared/Exclusive)
    static bool isNativeAudioEngineAvailable();
    static bool isLinuxAudioEngineAvailable();
    static bool isWindowsAudioEngineAvailable();
    bool isUsingNativeAudioEngine() const;
    bool isUsingLinuxAudioEngine() const { return isUsingNativeAudioEngine(); }
    AudioEngineSettings audioEngineSettings() const { return m_engineSettings; }
    void setAudioEngineSettings(const AudioEngineSettings &settings);
    SignalPathInfo signalPath() const;
    void refreshSignalPath();
    bool syncVolumeFromHardware();

public slots:
    void play();
    void pause();
    void togglePlayPause();
    void stop();
    void next();
    void previous();
    void seek(qint64 positionMs);
    void setVolume(float volume);
    void setMuted(bool muted);
    void setShuffle(bool enabled);
    void setRepeatMode(music::RepeatMode mode);
    void cycleRepeatMode();

signals:
    void currentTrackChanged(const std::optional<music::Track> &track, int queueIndex);
    void playbackStateChanged(QMediaPlayer::PlaybackState state);
    void positionChanged(qint64 positionMs);
    void durationChanged(qint64 durationMs);
    void seeked(qint64 positionMs);
    void volumeChanged(float volume);
    void mutedChanged(bool muted);
    void queueChanged();
    void shuffleChanged(bool enabled);
    void repeatModeChanged(music::RepeatMode mode);
    void trackStartedPlaying(const music::Track &track);
    void mediaLoadingChanged(bool loading);
    void playbackError(const QString &errorMessage);
    void audioSamplesReady(const QVector<float> &monoSamples, int sampleRate);
    void audioDeviceChanged(const QAudioDevice &device);
    void audioDevicesChanged();
    void audioEngineSettingsChanged(const music::AudioEngineSettings &settings);
    void signalPathChanged(const music::SignalPathInfo &info);

private slots:
    void onMediaStatusChanged(QMediaPlayer::MediaStatus status);
    void onAudioBufferReceived(const QAudioBuffer &buffer);

private:
    void loadCurrentIndex(bool autoPlay, qint64 seekAfterLoadMs = -1);
    void rebuildShuffleOrder(int anchorIndex);
    int nextIndex() const;
    int previousIndex() const;
    void syncNextGaplessTrack();
    int resolveHardwareMixerCardIndex() const;
    void handleNativeEndOfMedia();
    void handleNativeGaplessTransition(const QString &newFilePath);
    void dispatchMediaTask(std::function<void()> task, bool blocking = false);

    QThread *m_mediaThread = nullptr;
    QObject *m_mediaWorker = nullptr;
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audioOutput = nullptr;
    QMediaDevices *m_mediaDevices = nullptr;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QAudioBufferOutput *m_bufferOutput = nullptr;
#endif
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    NativeAudioEngine *m_nativeEngine = nullptr;
#endif
#ifdef HAVE_WINDOWS_AUDIO_ENGINE
    WindowsEndpointWatcher *m_wasapiWatcher = nullptr;
#endif

    AudioEngineSettings m_engineSettings;
    float m_volume = 0.8f;
    bool m_muted = false;

    QMediaPlayer::PlaybackState m_cachedPlaybackState = QMediaPlayer::StoppedState;
    qint64 m_cachedPositionMs = 0;
    qint64 m_cachedDurationMs = 0;
    QAudioDevice m_cachedAudioDevice;
    std::atomic<uint64_t> m_loadGeneration{0};
    bool m_sourceLoaded = false;

    QList<Track> m_queue;
    int m_currentIndex = -1;
    bool m_shuffle = false;
    RepeatMode m_repeatMode = RepeatMode::Off;

    // Shuffle ordering stores indices into m_queue
    QList<int> m_shuffleOrder;
    int m_shufflePos = -1;
};

} // namespace music
