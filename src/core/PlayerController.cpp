#include "core/PlayerController.h"

#include <QAudioFormat>
#include <QRandomGenerator>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace music {

PlayerController::PlayerController(QObject *parent)
    : QObject(parent)
    , m_player(new QMediaPlayer(this))
    , m_audioOutput(new QAudioOutput(this))
    , m_mediaDevices(new QMediaDevices(this)) {
    m_audioOutput->setVolume(0.8f);
    m_player->setAudioOutput(m_audioOutput);

    connect(m_audioOutput, &QAudioOutput::deviceChanged, this, [this]() {
        emit audioDeviceChanged(m_audioOutput->device());
    });
    connect(m_mediaDevices, &QMediaDevices::audioOutputsChanged, this, [this]() {
        const auto outputs = QMediaDevices::audioOutputs();
        const QByteArray curId = m_audioOutput->device().id();
        bool stillPresent = false;
        for (const auto &d : outputs) {
            if (d.id() == curId) {
                stillPresent = true;
                break;
            }
        }
        if (!stillPresent && !outputs.isEmpty()) {
            m_audioOutput->setDevice(QMediaDevices::defaultAudioOutput());
        }
        emit audioDevicesChanged();
        emit audioDeviceChanged(m_audioOutput->device());
    });

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Configure audio buffer tap for real-time spectrum/waveform visualizer
    QAudioFormat tapFmt;
    tapFmt.setSampleFormat(QAudioFormat::Float);
    tapFmt.setChannelConfig(QAudioFormat::ChannelConfigMono);
    tapFmt.setSampleRate(44100);
    m_bufferOutput = new QAudioBufferOutput(tapFmt, this);
    m_player->setAudioBufferOutput(m_bufferOutput);

    connect(m_bufferOutput, &QAudioBufferOutput::audioBufferReceived,
            this, &PlayerController::onAudioBufferReceived);
#endif

    connect(m_player, &QMediaPlayer::playbackStateChanged,
            this, &PlayerController::playbackStateChanged);
    connect(m_player, &QMediaPlayer::positionChanged,
            this, &PlayerController::positionChanged);
    connect(m_player, &QMediaPlayer::durationChanged,
            this, &PlayerController::durationChanged);
    connect(m_player, &QMediaPlayer::mediaStatusChanged,
            this, &PlayerController::onMediaStatusChanged);
    connect(m_player, &QMediaPlayer::errorOccurred,
            this, [this](QMediaPlayer::Error, const QString &errorString) {
        if (!errorString.isEmpty()) {
            emit playbackError(errorString);
        }
    });

    connect(m_audioOutput, &QAudioOutput::volumeChanged,
            this, &PlayerController::volumeChanged);
    connect(m_audioOutput, &QAudioOutput::mutedChanged,
            this, &PlayerController::mutedChanged);
}

PlayerController::~PlayerController() {
    m_player->stop();
}

void PlayerController::setQueueAndPlay(const QList<Track> &tracks, int startIndex) {
    m_queue = tracks;
    if (m_queue.isEmpty()) {
        m_currentIndex = -1;
        m_shuffleOrder.clear();
        m_shufflePos = -1;
        m_player->stop();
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
        m_player->stop();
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
}

void PlayerController::clearQueue() {
    m_queue.clear();
    m_currentIndex = -1;
    m_shuffleOrder.clear();
    m_shufflePos = -1;
    m_player->stop();
    emit queueChanged();
    emit currentTrackChanged(std::nullopt, -1);
}

void PlayerController::updateTrackMetadata(const Track &updated) {
    bool changed = false;
    for (int i = 0; i < m_queue.size(); ++i) {
        if ((updated.id > 0 && m_queue[i].id == updated.id) ||
            m_queue[i].filePath == updated.filePath) {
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

std::optional<Track> PlayerController::currentTrack() const {
    if (m_currentIndex >= 0 && m_currentIndex < m_queue.size()) {
        return m_queue[m_currentIndex];
    }
    return std::nullopt;
}

QMediaPlayer::PlaybackState PlayerController::playbackState() const {
    return m_player->playbackState();
}

bool PlayerController::isPlaying() const {
    return m_player->playbackState() == QMediaPlayer::PlayingState;
}

qint64 PlayerController::positionMs() const {
    return m_player->position();
}

qint64 PlayerController::durationMs() const {
    const qint64 d = m_player->duration();
    if (d > 0) return d;
    if (const auto t = currentTrack()) {
        return t->durationMs;
    }
    return 0;
}

float PlayerController::volume() const {
    return m_audioOutput->volume();
}

bool PlayerController::isMuted() const {
    return m_audioOutput->isMuted();
}

bool PlayerController::canGoNext() const {
    return !m_queue.isEmpty() && nextIndex() >= 0;
}

bool PlayerController::canGoPrevious() const {
    return !m_queue.isEmpty() && (m_player->position() > 3000 || previousIndex() >= 0);
}

QAudioDevice PlayerController::audioDevice() const {
    return m_audioOutput->device();
}

QList<QAudioDevice> PlayerController::availableAudioDevices() const {
    return QMediaDevices::audioOutputs();
}

bool PlayerController::setAudioDevice(const QAudioDevice &device) {
    if (device.isNull()) return false;
    m_audioOutput->setDevice(device);
    emit audioDeviceChanged(m_audioOutput->device());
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
        default: return QStringLiteral("Desconocido");
    }
}

void PlayerController::play() {
    if (m_queue.isEmpty()) return;
    if (m_currentIndex < 0) {
        m_currentIndex = 0;
        loadCurrentIndex(true);
        return;
    }
    if (m_player->source().isEmpty()) {
        loadCurrentIndex(true);
        return;
    }
    m_player->play();
}

void PlayerController::pause() {
    m_player->pause();
}

void PlayerController::togglePlayPause() {
    if (isPlaying()) {
        pause();
    } else {
        play();
    }
}

void PlayerController::stop() {
    m_player->stop();
}

void PlayerController::next() {
    if (m_queue.isEmpty()) return;
    const int nxt = nextIndex();
    if (nxt < 0) {
        m_player->stop();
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
    if (m_player->position() > 3000) {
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
    m_player->setPosition(clamped);
    emit seeked(clamped);
}

void PlayerController::setVolume(float volume) {
    m_audioOutput->setVolume(std::clamp(volume, 0.0f, 1.0f));
}

void PlayerController::setMuted(bool muted) {
    m_audioOutput->setMuted(muted);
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
}

void PlayerController::setRepeatMode(RepeatMode mode) {
    if (m_repeatMode == mode) return;
    m_repeatMode = mode;
    emit repeatModeChanged(m_repeatMode);
}

void PlayerController::cycleRepeatMode() {
    switch (m_repeatMode) {
        case RepeatMode::Off: setRepeatMode(RepeatMode::RepeatAll); break;
        case RepeatMode::RepeatAll: setRepeatMode(RepeatMode::RepeatOne); break;
        case RepeatMode::RepeatOne: setRepeatMode(RepeatMode::Off); break;
    }
}

void PlayerController::loadCurrentIndex(bool autoPlay) {
    if (m_currentIndex < 0 || m_currentIndex >= m_queue.size()) {
        emit currentTrackChanged(std::nullopt, -1);
        return;
    }
    const Track &track = m_queue[m_currentIndex];
    m_player->setSource(QUrl::fromLocalFile(track.filePath));
    emit currentTrackChanged(track, m_currentIndex);
    if (autoPlay) {
        m_player->play();
        emit trackStartedPlaying(track);
    }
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
    if (status == QMediaPlayer::EndOfMedia) {
        if (m_repeatMode == RepeatMode::RepeatOne && m_currentIndex >= 0) {
            m_player->setPosition(0);
            m_player->play();
        } else {
            next();
        }
    }
}

void PlayerController::onAudioBufferReceived(const QAudioBuffer &buffer) {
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
