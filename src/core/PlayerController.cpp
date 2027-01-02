#include "core/PlayerController.h"
#include "audio/EngineAudioBridge.h"
#include "core/LibraryDatabase.h"

#include <QAudioFormat>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>

namespace music {

PlayerController::PlayerController(QObject *parent)
    : QObject(parent)
    , m_mediaDevices(new QMediaDevices(this))
    , m_engineSettings(AudioEngineSettings::load())
    , m_cachedAudioDevice(QMediaDevices::defaultAudioOutput()) {
    qRegisterMetaType<AudioEngineSettings>("music::AudioEngineSettings");
    qRegisterMetaType<SignalPathInfo>("music::SignalPathInfo");
    qRegisterMetaType<QAudioDevice>("QAudioDevice");
    qRegisterMetaType<QMediaPlayer::PlaybackState>("QMediaPlayer::PlaybackState");
    qRegisterMetaType<QMediaPlayer::MediaStatus>("QMediaPlayer::MediaStatus");
    qRegisterMetaType<QMediaPlayer::Error>("QMediaPlayer::Error");
    qRegisterMetaType<QVector<float>>("QVector<float>");

    m_mediaWorker = new QObject();
#ifndef Q_OS_ANDROID
    m_mediaThread = new QThread(this);
    m_mediaThread->setObjectName(QStringLiteral("QtMediaWorker"));
    m_mediaWorker->moveToThread(m_mediaThread);
    m_mediaThread->start();
#else
    m_mediaWorker->setParent(this);
#endif

    dispatchMediaTask([this]() {
        m_player = new QMediaPlayer(m_mediaWorker);
        m_audioOutput = new QAudioOutput(m_mediaWorker);
        m_audioOutput->setVolume(m_volume);
        m_audioOutput->setMuted(m_muted);
        m_player->setAudioOutput(m_audioOutput);
        m_cachedAudioDevice = m_audioOutput->device();

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        // Configure audio buffer tap for real-time spectrum/waveform visualizer
        QAudioFormat tapFmt;
        tapFmt.setSampleFormat(QAudioFormat::Float);
        tapFmt.setChannelConfig(QAudioFormat::ChannelConfigMono);
        tapFmt.setSampleRate(44100);
        m_bufferOutput = new QAudioBufferOutput(tapFmt, m_mediaWorker);
        m_player->setAudioBufferOutput(m_bufferOutput);

        connect(m_bufferOutput, &QAudioBufferOutput::audioBufferReceived,
                this, &PlayerController::onAudioBufferReceived, Qt::DirectConnection);
#endif

        connect(m_audioOutput, &QAudioOutput::deviceChanged, this, [this]() {
            dispatchMediaTask([this]() {
                const QAudioDevice dev = m_audioOutput ? m_audioOutput->device() : QAudioDevice();
                QMetaObject::invokeMethod(this, [this, dev]() {
                    m_cachedAudioDevice = dev;
                    emit audioDeviceChanged(dev);
                }, Qt::QueuedConnection);
            });
        }, Qt::QueuedConnection);

        connect(m_player, &QMediaPlayer::playbackStateChanged,
                this, [this](QMediaPlayer::PlaybackState st) {
            m_cachedPlaybackState = st;
            if (!isUsingLinuxAudioEngine()) emit playbackStateChanged(st);
        }, Qt::QueuedConnection);
        connect(m_player, &QMediaPlayer::positionChanged,
                this, [this](qint64 pos) {
            m_cachedPositionMs = pos;
            if (!isUsingLinuxAudioEngine()) emit positionChanged(pos);
        }, Qt::QueuedConnection);
        connect(m_player, &QMediaPlayer::durationChanged,
                this, [this](qint64 dur) {
            m_cachedDurationMs = dur;
            if (!isUsingLinuxAudioEngine()) emit durationChanged(dur);
        }, Qt::QueuedConnection);
        connect(m_player, &QMediaPlayer::mediaStatusChanged,
                this, &PlayerController::onMediaStatusChanged, Qt::QueuedConnection);
        connect(m_player, &QMediaPlayer::errorOccurred,
                this, [this](QMediaPlayer::Error, const QString &errorString) {
            if (!isUsingLinuxAudioEngine() && !errorString.isEmpty()) {
                emit mediaLoadingChanged(false);
                emit playbackError(errorString);
            }
        }, Qt::QueuedConnection);

        connect(m_audioOutput, &QAudioOutput::volumeChanged,
                this, [this](float v) {
            if (!isUsingLinuxAudioEngine()) {
                m_volume = v;
                emit volumeChanged(v);
            }
        }, Qt::QueuedConnection);
        connect(m_audioOutput, &QAudioOutput::mutedChanged,
                this, [this](bool m) {
            if (!isUsingLinuxAudioEngine()) {
                m_muted = m;
                emit mutedChanged(m);
            }
        }, Qt::QueuedConnection);
    }, true);

#ifdef HAVE_NATIVE_AUDIO_ENGINE
    m_nativeEngine = new EngineAudioBridge(this);
    m_nativeEngine->setSettings(m_engineSettings);
    if (isUsingPipeWireSharedVolume()) {
        syncVolumeFromHardware();
        m_nativeEngine->setVolume(1.0f);
        m_nativeEngine->setMuted(false);
        m_nativeEngine->startSystemVolumeWatch(m_engineSettings.pipewireTarget);
    } else {
        m_nativeEngine->setVolume(m_volume);
        m_nativeEngine->setMuted(m_muted);
    }

    connect(m_nativeEngine, &EngineAudioBridge::systemVolumeChanged,
            this, [this](float vol, bool muted) {
        if (!isUsingPipeWireSharedVolume()) return;
        const float clamped = std::clamp(vol, 0.0f, 1.0f);
        if (std::abs(m_volume - clamped) > 0.004f) {
            m_volume = clamped;
            emit volumeChanged(m_volume);
        }
        if (m_muted != muted) {
            m_muted = muted;
            emit mutedChanged(m_muted);
        }
    });
    connect(m_nativeEngine, &EngineAudioBridge::playbackStateChanged,
            this, [this](QMediaPlayer::PlaybackState st) {
        if (isUsingNativeAudioEngine()) {
            if (st == QMediaPlayer::PlayingState) {
                syncVolumeFromHardware();
            }
            emit playbackStateChanged(st);
        }
    });
    connect(m_nativeEngine, &EngineAudioBridge::positionChanged,
            this, [this](qint64 pos) {
        if (isUsingNativeAudioEngine()) emit positionChanged(pos);
    });
    connect(m_nativeEngine, &EngineAudioBridge::durationChanged,
            this, [this](qint64 dur) {
        if (isUsingNativeAudioEngine()) emit durationChanged(dur);
    });
    connect(m_nativeEngine, &EngineAudioBridge::endOfMedia,
            this, [this]() {
        if (isUsingNativeAudioEngine()) handleNativeEndOfMedia();
    });
    connect(m_nativeEngine, &EngineAudioBridge::gaplessTransitioned,
            this, [this](const QString &newFilePath) {
        if (isUsingNativeAudioEngine()) handleNativeGaplessTransition(newFilePath);
    });
    connect(m_nativeEngine, &EngineAudioBridge::audioSamplesReady,
            this, [this](const QVector<float> &samples, int sr) {
        if (isUsingNativeAudioEngine()) emit audioSamplesReady(samples, sr);
    });
    connect(m_nativeEngine, &EngineAudioBridge::signalPathChanged,
            this, [this](const SignalPathInfo &info) {
        if (isUsingNativeAudioEngine()) emit signalPathChanged(info);
    });
    connect(m_nativeEngine, &EngineAudioBridge::mediaLoadingChanged,
            this, [this](bool loading) {
        if (isUsingNativeAudioEngine()) emit mediaLoadingChanged(loading);
    });
    connect(m_nativeEngine, &EngineAudioBridge::errorOccurred,
            this, [this](const QString &msg) {
        if (isUsingNativeAudioEngine() && !msg.isEmpty()) emit playbackError(msg);
    });
#else
    m_engineSettings.backend = AudioBackendType::QtMultimedia;
#endif

    connect(m_mediaDevices, &QMediaDevices::audioOutputsChanged, this, [this]() {
        const auto outputs = QMediaDevices::audioOutputs();
        const QByteArray curId = m_cachedAudioDevice.id();
        bool stillPresent = false;
        for (const auto &d : outputs) {
            if (d.id() == curId) {
                stillPresent = true;
                break;
            }
        }
        if (!stillPresent && !outputs.isEmpty()) {
            setAudioDevice(QMediaDevices::defaultAudioOutput());
        }
        emit audioDevicesChanged();
        emit audioDeviceChanged(m_cachedAudioDevice);
    });
}

PlayerController::~PlayerController() {
    m_loadGeneration.fetch_add(1);
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (m_nativeEngine) {
        m_nativeEngine->stop();
    }
#endif
    if (m_mediaWorker) {
        dispatchMediaTask([this]() {
            if (m_player) {
                m_player->stop();
                m_player->setSource(QUrl());
            }
            if (m_mediaThread) {
                delete m_mediaWorker;
                m_mediaWorker = nullptr;
                m_player = nullptr;
                m_audioOutput = nullptr;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                m_bufferOutput = nullptr;
#endif
            }
        }, true);
    }
    if (m_mediaThread) {
        m_mediaThread->quit();
        m_mediaThread->wait();
    }
}

void PlayerController::dispatchMediaTask(std::function<void()> task, bool blocking) {
    if (!m_mediaWorker) return;
    if (!m_mediaThread || QThread::currentThread() == m_mediaWorker->thread()) {
        task();
        return;
    }
    QMetaObject::invokeMethod(
        m_mediaWorker,
        std::move(task),
        blocking ? Qt::BlockingQueuedConnection : Qt::QueuedConnection);
}

bool PlayerController::isNativeAudioEngineAvailable() {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    return true;
#else
    return false;
#endif
}

bool PlayerController::isLinuxAudioEngineAvailable() {
#ifdef HAVE_LINUX_AUDIO_ENGINE
    return true;
#else
    return false;
#endif
}

bool PlayerController::isUsingNativeAudioEngine() const {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    return m_nativeEngine != nullptr && m_engineSettings.backend != AudioBackendType::QtMultimedia;
#else
    return false;
#endif
}

bool PlayerController::isUsingPipeWireSharedVolume() const {
#ifdef HAVE_LINUX_AUDIO_ENGINE
    return isUsingNativeAudioEngine() && m_engineSettings.backend == AudioBackendType::PipeWireNative;
#else
    return false;
#endif
}

void PlayerController::setAudioEngineSettings(const AudioEngineSettings &settings) {
    const bool wasUsingNative = isUsingNativeAudioEngine();
    const bool wasPlaying = isPlaying();
    const qint64 curPos = positionMs();

    m_engineSettings = settings;
#ifndef HAVE_NATIVE_AUDIO_ENGINE
    m_engineSettings.backend = AudioBackendType::QtMultimedia;
#endif
    m_engineSettings.save();

    const bool nowUsingNative = isUsingNativeAudioEngine();

#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (m_nativeEngine) {
        if (wasUsingNative && !nowUsingNative) {
            m_nativeEngine->stop();
        } else if (!wasUsingNative && nowUsingNative) {
            m_loadGeneration.fetch_add(1);
            dispatchMediaTask([this]() {
                if (m_player) m_player->stop();
            });
            m_cachedPlaybackState = QMediaPlayer::StoppedState;
        }
        m_nativeEngine->setSettings(m_engineSettings);

        if (isUsingPipeWireSharedVolume()) {
            m_nativeEngine->setVolume(1.0f);
            m_nativeEngine->setMuted(false);
            m_nativeEngine->startSystemVolumeWatch(m_engineSettings.pipewireTarget);
            syncVolumeFromHardware();
        } else {
            m_nativeEngine->stopSystemVolumeWatch();
            // If switching into Hardware mixer mode, sync slider with hardware ALSA volume
            if (nowUsingNative && m_engineSettings.volumeControlMode == VolumeControlMode::HardwareAlsa) {
                syncVolumeFromHardware();
            } else if (nowUsingNative) {
                m_nativeEngine->setVolume(m_volume);
                m_nativeEngine->setMuted(m_muted);
            }
        }
    }
#endif

    if (wasUsingNative != nowUsingNative && wasPlaying && currentTrack().has_value()) {
        loadCurrentIndex(true, curPos > 0 ? curPos : -1);
    } else if (nowUsingNative) {
        syncNextGaplessTrack();
    }

    emit audioEngineSettingsChanged(m_engineSettings);
    emit signalPathChanged(signalPath());
}

SignalPathInfo PlayerController::signalPath() const {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        return m_nativeEngine->signalPath();
    }
#endif
    SignalPathInfo info;
    info.backendName = QStringLiteral("Qt Multimedia");
    info.outputDeviceName = m_cachedAudioDevice.isNull() ? QString() : m_cachedAudioDevice.description();
    if (const auto t = currentTrack()) {
        info.sourceCodec = t->formatBadge();
        info.sourceSampleRate = t->sampleRate;
        info.sourceBitrateKbps = t->bitrate;
    }
    if (!m_cachedAudioDevice.isNull()) {
        const auto pref = m_cachedAudioDevice.preferredFormat();
        info.outputSampleRate = pref.sampleRate();
        info.outputFormat = sampleFormatName(pref.sampleFormat());
    }
    return info;
}

void PlayerController::refreshSignalPath() {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        m_nativeEngine->refreshLiveHardwareInfo();
        return;
    }
#endif
    emit signalPathChanged(signalPath());
}

int PlayerController::resolveHardwareMixerCardIndex() const {
#ifdef HAVE_LINUX_AUDIO_ENGINE
    if (m_nativeEngine) {
        const int liveCard = m_nativeEngine->activeAlsaCardIndex();
        if (liveCard >= 0) {
            return liveCard;
        }
    }
#endif
    if (m_engineSettings.backend == AudioBackendType::AlsaDirect) {
        static const QRegularExpression hwRe(QStringLiteral(R"re(hw:(\d+))re"));
        const auto m = hwRe.match(m_engineSettings.alsaDevice);
        if (m.hasMatch()) return m.captured(1).toInt();
        return m_engineSettings.alsaCardIndex;
    }
    if (auto hw = EngineAudioBridge::findActiveHardwareCard(m_engineSettings.pipewireTarget)) {
        return hw->cardIndex;
    }
    return m_engineSettings.alsaCardIndex;
}

bool PlayerController::syncVolumeFromHardware() {
    if (!isUsingNativeAudioEngine()) {
        return false;
    }
#ifdef HAVE_LINUX_AUDIO_ENGINE
    if (isUsingPipeWireSharedVolume()) {
        const auto pwVol = EngineAudioBridge::readPipeWireSinkVolume(m_engineSettings.pipewireTarget);
        const auto pwMute = EngineAudioBridge::readPipeWireSinkMute(m_engineSettings.pipewireTarget);
        bool updated = false;
        if (pwVol.has_value()) {
            const float v = std::clamp(*pwVol, 0.0f, 1.0f);
            if (std::abs(m_volume - v) > 0.004f) {
                m_volume = v;
                emit volumeChanged(m_volume);
            }
            updated = true;
        }
        if (pwMute.has_value()) {
            if (m_muted != *pwMute) {
                m_muted = *pwMute;
                emit mutedChanged(m_muted);
            }
            updated = true;
        }
        return updated;
    }
    if (m_engineSettings.volumeControlMode != VolumeControlMode::HardwareAlsa) {
        return false;
    }
    const int cardIdx = resolveHardwareMixerCardIndex();
    if (cardIdx >= 0) {
        if (const auto hwVol = EngineAudioBridge::readAlsaMixerVolume(cardIdx)) {
            m_volume = std::clamp(*hwVol, 0.0f, 1.0f);
            emit volumeChanged(m_volume);
            return true;
        }
    }
#endif
    return false;
}

void PlayerController::syncNextGaplessTrack() {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (!m_nativeEngine || !isUsingNativeAudioEngine()) return;
    if (!m_engineSettings.gaplessPlayback) {
        m_nativeEngine->setNextTrackFile(QString());
        return;
    }
    const int nxt = nextIndex();
    if (nxt >= 0 && nxt < m_queue.size()) {
        m_nativeEngine->setNextTrackFile(m_queue[nxt].filePath);
    } else {
        m_nativeEngine->setNextTrackFile(QString());
    }
#endif
}

void PlayerController::handleNativeEndOfMedia() {
    if (m_repeatMode == RepeatMode::RepeatOne && m_currentIndex >= 0) {
        loadCurrentIndex(true);
    } else {
        next();
    }
}

void PlayerController::handleNativeGaplessTransition(const QString &newFilePath) {
    const int nxt = nextIndex();
    if (nxt >= 0 && nxt < m_queue.size() && LibraryDatabase::pathsEqual(m_queue[nxt].filePath, newFilePath)) {
        m_currentIndex = nxt;
        if (m_shuffle && !m_shuffleOrder.isEmpty()) {
            m_shufflePos = m_shuffleOrder.indexOf(m_currentIndex);
        }
    } else {
        for (int i = 0; i < m_queue.size(); ++i) {
            if (LibraryDatabase::pathsEqual(m_queue[i].filePath, newFilePath)) {
                m_currentIndex = i;
                if (m_shuffle && !m_shuffleOrder.isEmpty()) {
                    m_shufflePos = m_shuffleOrder.indexOf(i);
                }
                break;
            }
        }
    }

    if (const auto t = currentTrack()) {
        emit currentTrackChanged(*t, m_currentIndex);
        emit trackStartedPlaying(*t);
    }
    syncNextGaplessTrack();
}

void PlayerController::setQueueAndPlay(const QList<Track> &tracks, int startIndex) {
    m_queue = tracks;
    if (m_queue.isEmpty()) {
        m_currentIndex = -1;
        m_shuffleOrder.clear();
        m_shufflePos = -1;
        stop();
        emit queueChanged();
        emit currentTrackChanged(std::nullopt, -1);
        return;
    }

    m_currentIndex = std::clamp(startIndex, 0, static_cast<int>(m_queue.size()) - 1);
    if (m_shuffle) {
        rebuildShuffleOrder(m_currentIndex);
    }
    emit queueChanged();
    loadCurrentIndex(true);
}

void PlayerController::setQueue(const QList<Track> &tracks, int startIndex) {
    m_queue = tracks;
    m_currentIndex = (startIndex >= 0 && startIndex < m_queue.size()) ? startIndex : -1;
    if (m_shuffle) {
        rebuildShuffleOrder(m_currentIndex);
    }
    emit queueChanged();
    if (m_currentIndex >= 0) {
        loadCurrentIndex(false);
    } else {
        emit currentTrackChanged(std::nullopt, -1);
        syncNextGaplessTrack();
    }
}

void PlayerController::enqueueTracks(const QList<Track> &tracks) {
    if (tracks.isEmpty()) return;
    const bool wasEmpty = m_queue.isEmpty();
    const int oldSize = static_cast<int>(m_queue.size());
    m_queue.append(tracks);

    if (m_shuffle) {
        for (int i = oldSize; i < m_queue.size(); ++i) {
            m_shuffleOrder.append(i);
        }
    }

    emit queueChanged();
    if (wasEmpty && m_currentIndex < 0) {
        m_currentIndex = 0;
        if (m_shuffle) {
            rebuildShuffleOrder(0);
        }
        loadCurrentIndex(true);
    } else {
        syncNextGaplessTrack();
    }
}

void PlayerController::enqueueNext(const Track &track) {
    if (m_queue.isEmpty() || m_currentIndex < 0) {
        setQueueAndPlay({track}, 0);
        return;
    }
    const int insertPos = m_currentIndex + 1;
    m_queue.insert(insertPos, track);
    if (m_shuffle) {
        rebuildShuffleOrder(m_currentIndex);
    }
    emit queueChanged();
    syncNextGaplessTrack();
}

void PlayerController::playQueueIndex(int index) {
    if (index < 0 || index >= m_queue.size()) return;
    m_currentIndex = index;
    if (m_shuffle) {
        const int pos = m_shuffleOrder.indexOf(index);
        if (pos >= 0) {
            m_shufflePos = pos;
        } else {
            rebuildShuffleOrder(index);
        }
    }
    loadCurrentIndex(true);
}

void PlayerController::removeQueueItem(int index) {
    if (index < 0 || index >= m_queue.size()) return;
    const bool removedCurrent = (index == m_currentIndex);
    m_queue.removeAt(index);

    if (m_queue.isEmpty()) {
        m_currentIndex = -1;
        m_shuffleOrder.clear();
        m_shufflePos = -1;
        stop();
        emit queueChanged();
        emit currentTrackChanged(std::nullopt, -1);
        return;
    }

    if (index < m_currentIndex) {
        --m_currentIndex;
    } else if (removedCurrent) {
        m_currentIndex = std::min(m_currentIndex, static_cast<int>(m_queue.size()) - 1);
    }

    if (m_shuffle) {
        rebuildShuffleOrder(m_currentIndex);
    }
    emit queueChanged();
    if (removedCurrent) {
        loadCurrentIndex(isPlaying());
    } else {
        syncNextGaplessTrack();
    }
}

void PlayerController::moveQueueItem(int fromIndex, int toIndex) {
    if (fromIndex < 0 || fromIndex >= m_queue.size() ||
        toIndex < 0 || toIndex >= m_queue.size() || fromIndex == toIndex) {
        return;
    }

    m_queue.move(fromIndex, toIndex);
    if (m_currentIndex == fromIndex) {
        m_currentIndex = toIndex;
    } else if (fromIndex < m_currentIndex && toIndex >= m_currentIndex) {
        --m_currentIndex;
    } else if (fromIndex > m_currentIndex && toIndex <= m_currentIndex) {
        ++m_currentIndex;
    }

    if (m_shuffle) {
        rebuildShuffleOrder(m_currentIndex);
    }
    emit queueChanged();
    syncNextGaplessTrack();
}

void PlayerController::clearQueue() {
    m_queue.clear();
    m_currentIndex = -1;
    m_shuffleOrder.clear();
    m_shufflePos = -1;
    stop();
    emit queueChanged();
    emit currentTrackChanged(std::nullopt, -1);
}

void PlayerController::updateTrackMetadata(const Track &updated) {
    bool changed = false;
    for (int i = 0; i < m_queue.size(); ++i) {
        if ((updated.id > 0 && m_queue[i].id == updated.id) ||
            LibraryDatabase::pathsEqual(m_queue[i].filePath, updated.filePath)) {
            m_queue[i] = updated;
            changed = true;
            if (i == m_currentIndex) {
                emit currentTrackChanged(m_queue[i], m_currentIndex);
            }
        }
    }
    if (changed) {
        emit queueChanged();
    }
}

void PlayerController::updateRenamedPaths(const QString &oldPath, const QString &newPath) {
    const QString cleanOld = QDir::cleanPath(oldPath);
    const QString cleanNew = QDir::cleanPath(newPath);
    if (cleanOld.isEmpty() || cleanNew.isEmpty()) return;

    bool changed = false;
    for (int i = 0; i < m_queue.size(); ++i) {
        const QString fp = QDir::cleanPath(m_queue[i].filePath);
        const QString cp = QDir::cleanPath(m_queue[i].coverPath);
        bool itemChanged = false;
        if (LibraryDatabase::pathsEqual(fp, cleanOld)) {
            m_queue[i].filePath = cleanNew;
            itemChanged = true;
        } else if (LibraryDatabase::isPathUnderFolder(fp, cleanOld)) {
            m_queue[i].filePath = cleanNew + fp.mid(cleanOld.size());
            itemChanged = true;
        }
        if (!cp.isEmpty()) {
            if (LibraryDatabase::pathsEqual(cp, cleanOld)) {
                m_queue[i].coverPath = cleanNew;
                itemChanged = true;
            } else if (LibraryDatabase::isPathUnderFolder(cp, cleanOld)) {
                m_queue[i].coverPath = cleanNew + cp.mid(cleanOld.size());
                itemChanged = true;
            }
        }
        if (itemChanged) {
            changed = true;
            if (i == m_currentIndex) {
                emit currentTrackChanged(m_queue[i], m_currentIndex);
            }
        }
    }
    if (changed) {
        emit queueChanged();
    }
}

PlayerController::SuspendedMediaState PlayerController::suspendMediaForFileOperation(const QStringList &targetPaths) {
    SuspendedMediaState state;
    const auto cur = currentTrack();
    if (!cur.has_value() || targetPaths.isEmpty()) {
        return state;
    }

    bool affectsCurrent = false;
    for (const QString &p : targetPaths) {
        if (LibraryDatabase::pathsEqual(cur->filePath, p) ||
            LibraryDatabase::isPathUnderFolder(cur->filePath, p)) {
            affectsCurrent = true;
            break;
        }
    }
    if (!affectsCurrent) {
        return state;
    }

    state.wasActive = true;
    state.wasPlaying = isPlaying();
    state.positionMs = positionMs();
    state.queueIndex = m_currentIndex;

    m_loadGeneration.fetch_add(1);
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        m_nativeEngine->stopAndWaitForFileRelease();
        return state;
    }
#endif
    // Synchronously release the file handle in QMediaPlayer before TagLib/rename
    dispatchMediaTask([this]() {
        if (m_player) {
            m_player->stop();
            m_player->setSource(QUrl());
        }
    }, true);
    m_sourceLoaded = false;
    m_cachedPlaybackState = QMediaPlayer::StoppedState;
    return state;
}

void PlayerController::resumeMediaAfterFileOperation(const SuspendedMediaState &state) {
    if (!state.wasActive || m_currentIndex != state.queueIndex ||
        m_currentIndex < 0 || m_currentIndex >= m_queue.size()) {
        return;
    }
    loadCurrentIndex(state.wasPlaying, state.positionMs);
}

std::optional<Track> PlayerController::currentTrack() const {
    if (m_currentIndex >= 0 && m_currentIndex < m_queue.size()) {
        return m_queue[m_currentIndex];
    }
    return std::nullopt;
}

QMediaPlayer::PlaybackState PlayerController::playbackState() const {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        return m_nativeEngine->playbackState();
    }
#endif
    return m_cachedPlaybackState;
}

bool PlayerController::isPlaying() const {
    return playbackState() == QMediaPlayer::PlayingState;
}

qint64 PlayerController::positionMs() const {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        return m_nativeEngine->position();
    }
#endif
    return m_cachedPositionMs;
}

qint64 PlayerController::durationMs() const {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        const qint64 d = m_nativeEngine->duration();
        if (d > 0) return d;
    } else
#endif
    {
        if (m_cachedDurationMs > 0) return m_cachedDurationMs;
    }
    if (const auto t = currentTrack()) {
        return t->durationMs;
    }
    return 0;
}

float PlayerController::volume() const {
    return m_volume;
}

bool PlayerController::isMuted() const {
    return m_muted;
}

bool PlayerController::canGoNext() const {
    return !m_queue.isEmpty() && nextIndex() >= 0;
}

bool PlayerController::canGoPrevious() const {
    return !m_queue.isEmpty() && (positionMs() > 3000 || previousIndex() >= 0);
}

QAudioDevice PlayerController::audioDevice() const {
    return m_cachedAudioDevice;
}

QList<QAudioDevice> PlayerController::availableAudioDevices() const {
    return QMediaDevices::audioOutputs();
}

bool PlayerController::setAudioDevice(const QAudioDevice &device) {
    if (device.isNull()) return false;
    m_cachedAudioDevice = device;
    dispatchMediaTask([this, device]() {
        if (m_audioOutput) {
            m_audioOutput->setDevice(device);
        }
    });
    emit audioDeviceChanged(m_cachedAudioDevice);
    return true;
}

bool PlayerController::setAudioDeviceById(const QByteArray &deviceId) {
    if (deviceId.isEmpty()) {
        return setAudioDevice(QMediaDevices::defaultAudioOutput());
    }
    for (const auto &dev : QMediaDevices::audioOutputs()) {
        if (dev.id() == deviceId) {
            return setAudioDevice(dev);
        }
    }
    return false;
}

QString PlayerController::sampleFormatName(QAudioFormat::SampleFormat fmt) {
    switch (fmt) {
        case QAudioFormat::UInt8: return QStringLiteral("UInt 8-bit");
        case QAudioFormat::Int16: return QStringLiteral("PCM 16-bit");
        case QAudioFormat::Int32: return QStringLiteral("PCM 32-bit");
        case QAudioFormat::Float: return QStringLiteral("Float 32-bit");
        default: return tr("Desconocido");
    }
}

void PlayerController::play() {
    if (m_queue.isEmpty()) return;
    if (m_currentIndex < 0) {
        m_currentIndex = 0;
        loadCurrentIndex(true);
        return;
    }
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        if (m_nativeEngine->playbackState() == QMediaPlayer::PausedState) {
            m_nativeEngine->play();
        } else if (m_nativeEngine->playbackState() == QMediaPlayer::StoppedState) {
            loadCurrentIndex(true);
        }
        return;
    }
#endif
    if (!m_sourceLoaded) {
        loadCurrentIndex(true);
        return;
    }
    dispatchMediaTask([this]() {
        if (m_player) m_player->play();
    });
}

void PlayerController::pause() {
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        m_nativeEngine->pause();
        return;
    }
#endif
    dispatchMediaTask([this]() {
        if (m_player) m_player->pause();
    });
}

void PlayerController::togglePlayPause() {
    if (isPlaying()) {
        pause();
    } else {
        play();
    }
}

void PlayerController::stop() {
    m_loadGeneration.fetch_add(1);
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (m_nativeEngine) {
        m_nativeEngine->stop();
    }
#endif
    dispatchMediaTask([this]() {
        if (m_player) m_player->stop();
    });
    m_cachedPlaybackState = QMediaPlayer::StoppedState;
    emit mediaLoadingChanged(false);
}

void PlayerController::next() {
    if (m_queue.isEmpty()) return;
    const int nxt = nextIndex();
    if (nxt < 0) {
        stop();
        return;
    }
    m_currentIndex = nxt;
    if (m_shuffle && !m_shuffleOrder.isEmpty()) {
        m_shufflePos = m_shuffleOrder.indexOf(m_currentIndex);
    }
    loadCurrentIndex(true);
}

void PlayerController::previous() {
    if (m_queue.isEmpty()) return;
    // Smart previous: restart track if past 3 seconds
    if (positionMs() > 3000) {
        seek(0);
        return;
    }
    const int prev = previousIndex();
    if (prev < 0) {
        seek(0);
        return;
    }
    m_currentIndex = prev;
    if (m_shuffle && !m_shuffleOrder.isEmpty()) {
        m_shufflePos = m_shuffleOrder.indexOf(m_currentIndex);
    }
    loadCurrentIndex(true);
}

void PlayerController::seek(qint64 positionMs) {
    const qint64 dur = durationMs();
    const qint64 clamped = dur > 0 ? std::clamp<qint64>(positionMs, 0, dur) : std::max<qint64>(0, positionMs);
#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        m_nativeEngine->seek(clamped);
        emit seeked(clamped);
        return;
    }
#endif
    m_cachedPositionMs = clamped;
    dispatchMediaTask([this, clamped]() {
        if (m_player) m_player->setPosition(clamped);
    });
    emit seeked(clamped);
}

void PlayerController::setVolume(float volume) {
    const float clamped = std::clamp(volume, 0.0f, 1.0f);
    m_volume = clamped;

    // Raising volume above 0 automatically unmutes (essential for MPRIS2 / KDE Media Player wheel control)
    if (clamped > 0.001f && m_muted) {
        m_muted = false;
#ifdef HAVE_NATIVE_AUDIO_ENGINE
        if (isUsingNativeAudioEngine() && m_nativeEngine) {
            if (isUsingPipeWireSharedVolume()) {
                m_nativeEngine->markSystemVolumeSelfWrite(clamped, false);
                EngineAudioBridge::setPipeWireSinkMute(m_engineSettings.pipewireTarget, false);
            } else if (m_engineSettings.volumeControlMode == VolumeControlMode::HardwareAlsa) {
#ifdef HAVE_LINUX_AUDIO_ENGINE
                const int cardIdx = resolveHardwareMixerCardIndex();
                if (cardIdx >= 0) {
                    EngineAudioBridge::setAlsaMixerMute(cardIdx, false);
                }
#endif
            }
            m_nativeEngine->setMuted(false);
        } else
#endif
        {
            dispatchMediaTask([this]() {
                if (m_audioOutput) m_audioOutput->setMuted(false);
            });
        }
        emit mutedChanged(false);
    }

#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        if (isUsingPipeWireSharedVolume()) {
            m_nativeEngine->markSystemVolumeSelfWrite(clamped, m_muted);
            EngineAudioBridge::setPipeWireSinkVolume(m_engineSettings.pipewireTarget, clamped);
            m_nativeEngine->setVolume(1.0f);
        } else if (m_engineSettings.volumeControlMode == VolumeControlMode::HardwareAlsa) {
            bool hwOk = false;
#ifdef HAVE_LINUX_AUDIO_ENGINE
            const int cardIdx = resolveHardwareMixerCardIndex();
            if (cardIdx >= 0) {
                hwOk = EngineAudioBridge::setAlsaMixerVolume(cardIdx, clamped);
                if (hwOk) {
                    EngineAudioBridge::setAlsaMixerMute(cardIdx, clamped <= 0.0001f);
                }
            }
#endif
            m_nativeEngine->setVolume(hwOk ? 1.0f : clamped);
        } else {
            m_nativeEngine->setVolume(clamped);
        }
        emit volumeChanged(clamped);
        return;
    }
#endif
    dispatchMediaTask([this, clamped]() {
        if (m_audioOutput) m_audioOutput->setVolume(clamped);
    });
    emit volumeChanged(clamped);
}

void PlayerController::setMuted(bool muted) {
    m_muted = muted;

#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        if (isUsingPipeWireSharedVolume()) {
            m_nativeEngine->markSystemVolumeSelfWrite(m_volume, muted);
            EngineAudioBridge::setPipeWireSinkMute(m_engineSettings.pipewireTarget, muted);
            m_nativeEngine->setMuted(false);
        } else if (m_engineSettings.volumeControlMode == VolumeControlMode::HardwareAlsa) {
#ifdef HAVE_LINUX_AUDIO_ENGINE
            const int cardIdx = resolveHardwareMixerCardIndex();
            if (cardIdx >= 0) {
                EngineAudioBridge::setAlsaMixerMute(cardIdx, muted);
            }
#endif
            m_nativeEngine->setMuted(false);
        } else {
            m_nativeEngine->setMuted(muted);
        }
        emit mutedChanged(muted);
        return;
    }
#endif
    dispatchMediaTask([this, muted]() {
        if (m_audioOutput) m_audioOutput->setMuted(muted);
    });
    emit mutedChanged(muted);
}

void PlayerController::setShuffle(bool enabled) {
    if (m_shuffle == enabled) return;
    m_shuffle = enabled;
    if (m_shuffle) {
        rebuildShuffleOrder(m_currentIndex);
    } else {
        m_shuffleOrder.clear();
        m_shufflePos = -1;
    }
    emit shuffleChanged(m_shuffle);
    syncNextGaplessTrack();
}

void PlayerController::setRepeatMode(RepeatMode mode) {
    if (m_repeatMode == mode) return;
    m_repeatMode = mode;
    emit repeatModeChanged(m_repeatMode);
    syncNextGaplessTrack();
}

void PlayerController::cycleRepeatMode() {
    switch (m_repeatMode) {
        case RepeatMode::Off: setRepeatMode(RepeatMode::RepeatAll); break;
        case RepeatMode::RepeatAll: setRepeatMode(RepeatMode::RepeatOne); break;
        case RepeatMode::RepeatOne: setRepeatMode(RepeatMode::Off); break;
    }
}

void PlayerController::loadCurrentIndex(bool autoPlay, qint64 seekAfterLoadMs) {
    if (m_currentIndex < 0 || m_currentIndex >= m_queue.size()) {
        m_loadGeneration.fetch_add(1);
        m_sourceLoaded = false;
        emit mediaLoadingChanged(false);
        emit currentTrackChanged(std::nullopt, -1);
        syncNextGaplessTrack();
        return;
    }
    const Track track = m_queue[m_currentIndex];
    const uint64_t gen = m_loadGeneration.fetch_add(1) + 1;

#ifdef HAVE_NATIVE_AUDIO_ENGINE
    if (isUsingNativeAudioEngine() && m_nativeEngine) {
        dispatchMediaTask([this]() {
            if (m_player) m_player->stop();
        });
        emit currentTrackChanged(track, m_currentIndex);
        if (autoPlay) {
            // Non-blocking: NativeAudioEngine opens FFmpeg on its dedicated worker thread
            m_nativeEngine->loadAndPlay(track.filePath, seekAfterLoadMs > 0 ? seekAfterLoadMs : 0);
            emit trackStartedPlaying(track);
        }
        syncNextGaplessTrack();
        return;
    }
#endif

    m_cachedPositionMs = (seekAfterLoadMs > 0) ? seekAfterLoadMs : 0;
    m_cachedDurationMs = track.durationMs;
    m_sourceLoaded = true;
    emit currentTrackChanged(track, m_currentIndex);
    if (autoPlay) {
        emit mediaLoadingChanged(true);
    }

    // Run filesystem access + FFmpeg/WMF media probing OFF the GUI thread so slow USB/WSL/network
    // filesystems never freeze the interface.
    dispatchMediaTask([this, track, autoPlay, seekAfterLoadMs, gen]() {
        if (gen != m_loadGeneration.load() || !m_player) {
            return;
        }
        if (autoPlay && !QFileInfo::exists(track.filePath)) {
            m_player->stop();
            QMetaObject::invokeMethod(this, [this, track, gen]() {
                if (gen != m_loadGeneration.load()) return;
                m_sourceLoaded = false;
                m_cachedPlaybackState = QMediaPlayer::StoppedState;
                emit mediaLoadingChanged(false);
                emit playbackError(
                    tr("Archivo no accesible (¿carpeta de biblioteca desconectada?): %1").arg(track.filePath));
            }, Qt::QueuedConnection);
            return;
        }

        if (gen != m_loadGeneration.load()) {
            return;
        }

        m_player->setSource(QUrl::fromLocalFile(track.filePath));
        if (gen != m_loadGeneration.load()) {
            m_player->stop();
            return;
        }

        if (seekAfterLoadMs > 0) {
            m_player->setPosition(seekAfterLoadMs);
        }
        if (autoPlay) {
            m_player->play();
            QMetaObject::invokeMethod(this, [this, track, gen]() {
                if (gen != m_loadGeneration.load()) return;
                emit mediaLoadingChanged(false);
                emit trackStartedPlaying(track);
            }, Qt::QueuedConnection);
        } else {
            QMetaObject::invokeMethod(this, [this, gen]() {
                if (gen != m_loadGeneration.load()) return;
                emit mediaLoadingChanged(false);
            }, Qt::QueuedConnection);
        }
    });
}

void PlayerController::rebuildShuffleOrder(int anchorIndex) {
    m_shuffleOrder.clear();
    const int n = static_cast<int>(m_queue.size());
    if (n <= 0) {
        m_shufflePos = -1;
        return;
    }

    QList<int> rest;
    rest.reserve(n);
    for (int i = 0; i < n; ++i) {
        if (i != anchorIndex) {
            rest.append(i);
        }
    }

    auto *rng = QRandomGenerator::global();
    for (int i = static_cast<int>(rest.size()) - 1; i > 0; --i) {
        const int j = rng->bounded(i + 1);
        rest.swapItemsAt(i, j);
    }

    if (anchorIndex >= 0 && anchorIndex < n) {
        m_shuffleOrder.append(anchorIndex);
        m_shuffleOrder.append(rest);
        m_shufflePos = 0;
    } else {
        m_shuffleOrder = rest;
        m_shufflePos = -1;
    }
}

int PlayerController::nextIndex() const {
    const int n = static_cast<int>(m_queue.size());
    if (n == 0) return -1;

    if (m_repeatMode == RepeatMode::RepeatOne && m_currentIndex >= 0) {
        return m_currentIndex;
    }

    if (m_shuffle && !m_shuffleOrder.isEmpty()) {
        const int nextPos = m_shufflePos + 1;
        if (nextPos < m_shuffleOrder.size()) {
            return m_shuffleOrder[nextPos];
        }
        return (m_repeatMode == RepeatMode::RepeatAll) ? m_shuffleOrder.first() : -1;
    }

    if (m_currentIndex + 1 < n) {
        return m_currentIndex + 1;
    }
    return (m_repeatMode == RepeatMode::RepeatAll) ? 0 : -1;
}

int PlayerController::previousIndex() const {
    const int n = static_cast<int>(m_queue.size());
    if (n == 0) return -1;

    if (m_shuffle && !m_shuffleOrder.isEmpty()) {
        const int prevPos = m_shufflePos - 1;
        if (prevPos >= 0) {
            return m_shuffleOrder[prevPos];
        }
        return (m_repeatMode == RepeatMode::RepeatAll) ? m_shuffleOrder.last() : -1;
    }

    if (m_currentIndex - 1 >= 0) {
        return m_currentIndex - 1;
    }
    return (m_repeatMode == RepeatMode::RepeatAll) ? (n - 1) : -1;
}

void PlayerController::onMediaStatusChanged(QMediaPlayer::MediaStatus status) {
    if (isUsingLinuxAudioEngine()) return;
    if (status == QMediaPlayer::LoadingMedia || status == QMediaPlayer::BufferingMedia) {
        emit mediaLoadingChanged(true);
    } else if (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia ||
               status == QMediaPlayer::InvalidMedia || status == QMediaPlayer::NoMedia) {
        emit mediaLoadingChanged(false);
    }
    if (status == QMediaPlayer::EndOfMedia) {
        if (m_repeatMode == RepeatMode::RepeatOne && m_currentIndex >= 0) {
            dispatchMediaTask([this]() {
                if (m_player) {
                    m_player->setPosition(0);
                    m_player->play();
                }
            });
        } else {
            next();
        }
    }
}

void PlayerController::onAudioBufferReceived(const QAudioBuffer &buffer) {
    if (isUsingLinuxAudioEngine()) return;
    if (!buffer.isValid() || buffer.frameCount() <= 0) {
        return;
    }

    const QAudioFormat fmt = buffer.format();
    const int frames = buffer.frameCount();
    const int channels = std::max(1, fmt.channelCount());
    QVector<float> mono;
    mono.resize(frames);

    switch (fmt.sampleFormat()) {
        case QAudioFormat::Float: {
            const auto *src = buffer.constData<float>();
            for (int i = 0; i < frames; ++i) {
                float sum = 0.0f;
                for (int c = 0; c < channels; ++c) {
                    sum += src[i * channels + c];
                }
                mono[i] = sum / static_cast<float>(channels);
            }
            break;
        }
        case QAudioFormat::Int16: {
            const auto *src = buffer.constData<int16_t>();
            for (int i = 0; i < frames; ++i) {
                float sum = 0.0f;
                for (int c = 0; c < channels; ++c) {
                    sum += static_cast<float>(src[i * channels + c]) / 32768.0f;
                }
                mono[i] = sum / static_cast<float>(channels);
            }
            break;
        }
        case QAudioFormat::Int32: {
            const auto *src = buffer.constData<int32_t>();
            for (int i = 0; i < frames; ++i) {
                float sum = 0.0f;
                for (int c = 0; c < channels; ++c) {
                    sum += static_cast<float>(src[i * channels + c]) / 2147483648.0f;
                }
                mono[i] = sum / static_cast<float>(channels);
            }
            break;
        }
        case QAudioFormat::UInt8: {
            const auto *src = buffer.constData<uint8_t>();
            for (int i = 0; i < frames; ++i) {
                float sum = 0.0f;
                for (int c = 0; c < channels; ++c) {
                    sum += (static_cast<float>(src[i * channels + c]) - 128.0f) / 128.0f;
                }
                mono[i] = sum / static_cast<float>(channels);
            }
            break;
        }
        default:
            return;
    }

    emit audioSamplesReady(mono, fmt.sampleRate() > 0 ? fmt.sampleRate() : 44100);
}

} // namespace music
