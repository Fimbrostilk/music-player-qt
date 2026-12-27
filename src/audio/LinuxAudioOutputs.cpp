#include "audio/LinuxAudioOutputs.h"
#include "audio/LinuxHardwareProbe.h"

#include <QUuid>
#ifdef HAVE_MPRIS
#include <QDBusConnection>
#include <QDBusMessage>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>

#include <alsa/asoundlib.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace music {

namespace {

std::once_flag g_pipewireInitFlag;

void ensurePipeWireInitialized() {
    std::call_once(g_pipewireInitFlag, []() {
        pw_init(nullptr, nullptr);
    });
}

QString alsaFormatToString(snd_pcm_format_t fmt) {
    switch (fmt) {
    case SND_PCM_FORMAT_S32_LE: return QStringLiteral("S32_LE");
    case SND_PCM_FORMAT_S24_3LE: return QStringLiteral("S24_3LE");
    case SND_PCM_FORMAT_S24_LE: return QStringLiteral("S24_LE");
    case SND_PCM_FORMAT_S16_LE: return QStringLiteral("S16_LE");
    default: return QString::fromUtf8(snd_pcm_format_name(fmt));
    }
}

int32_t floatToS32(float v) {
    const double clamped = std::clamp(static_cast<double>(v), -1.0, 1.0);
    if (clamped >= 1.0) return std::numeric_limits<int32_t>::max();
    if (clamped <= -1.0) return std::numeric_limits<int32_t>::min();
    return static_cast<int32_t>(std::llround(clamped * 2147483647.0));
}

} // namespace

// ============================================================================
// PipeWireOutput::ByteRingBuffer
// ============================================================================
class PipeWireOutput::ByteRingBuffer {
public:
    explicit ByteRingBuffer(size_t capacityBytes)
        : m_buf(capacityBytes, 0), m_capacity(capacityBytes) {}

    void clear() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_readPos = 0;
        m_writePos = 0;
        m_size = 0;
        m_spaceCv.notify_all();
    }

    bool writeBlocking(const uint8_t *data, size_t bytes, const std::atomic<bool> &abortFlag) {
        size_t written = 0;
        while (written < bytes) {
            if (abortFlag.load(std::memory_order_relaxed)) return false;
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_capacity - m_size == 0) {
                m_spaceCv.wait_for(lock, std::chrono::milliseconds(15));
                continue;
            }
            const size_t freeSpace = m_capacity - m_size;
            const size_t toWrite = std::min(bytes - written, freeSpace);
            const size_t firstPart = std::min(toWrite, m_capacity - m_writePos);
            std::memcpy(m_buf.data() + m_writePos, data + written, firstPart);
            if (toWrite > firstPart) {
                std::memcpy(m_buf.data(), data + written + firstPart, toWrite - firstPart);
            }
            m_writePos = (m_writePos + toWrite) % m_capacity;
            m_size += toWrite;
            written += toWrite;
        }
        return true;
    }

    size_t readNonBlocking(uint8_t *dest, size_t maxBytes) {
        std::lock_guard<std::mutex> lock(m_mutex);
        const size_t toRead = std::min(maxBytes, m_size);
        if (toRead == 0) return 0;
        const size_t firstPart = std::min(toRead, m_capacity - m_readPos);
        std::memcpy(dest, m_buf.data() + m_readPos, firstPart);
        if (toRead > firstPart) {
            std::memcpy(dest + firstPart, m_buf.data(), toRead - firstPart);
        }
        m_readPos = (m_readPos + toRead) % m_capacity;
        m_size -= toRead;
        m_spaceCv.notify_one();
        return toRead;
    }

    size_t bufferedBytes() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_size;
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_spaceCv;
    std::vector<uint8_t> m_buf;
    size_t m_capacity = 0;
    size_t m_readPos = 0;
    size_t m_writePos = 0;
    size_t m_size = 0;
};

// ============================================================================
// PipeWireOutput
// ============================================================================
PipeWireOutput::PipeWireOutput()
    : m_streamEvents(new pw_stream_events{}) {}

PipeWireOutput::~PipeWireOutput() {
    close();
    delete static_cast<pw_stream_events *>(m_streamEvents);
    m_streamEvents = nullptr;
}

bool PipeWireOutput::open(int sampleRate,
                          int channels,
                          bool useS32,
                          const QString &targetNodeName,
                          QString *errorOut) {
    ensurePipeWireInitialized();

    m_sampleRate = sampleRate > 0 ? sampleRate : 48000;
    m_channels = std::clamp(channels, 1, 8);
    m_useS32 = useS32;
    m_stride = static_cast<size_t>(m_channels) * 4;
    m_deviceLabel = targetNodeName.isEmpty() ? QStringLiteral("PipeWire (predeterminado)") : targetNodeName;

    const size_t ringBytes = std::max<size_t>(
        static_cast<size_t>(m_sampleRate) * m_stride * 180 / 1000,
        32768);
    m_ring = std::make_unique<ByteRingBuffer>(ringBytes);

    m_loop = pw_thread_loop_new("music-player-pw", nullptr);
    if (!m_loop) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo crear el bucle de PipeWire.");
        return false;
    }

    pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio",
        PW_KEY_MEDIA_CATEGORY, "Playback",
        PW_KEY_MEDIA_ROLE, "Music",
        PW_KEY_APP_NAME, "Music Player Qt",
        PW_KEY_NODE_NAME, "music-player-qt",
        PW_KEY_NODE_DESCRIPTION, "Music Player Qt",
        nullptr);

    const QByteArray rateProp = QByteArrayLiteral("1/") + QByteArray::number(m_sampleRate);
    pw_properties_set(props, PW_KEY_NODE_RATE, rateProp.constData());

    if (!targetNodeName.isEmpty()) {
        const QByteArray targetUtf8 = targetNodeName.toUtf8();
        pw_properties_set(props, PW_KEY_TARGET_OBJECT, targetUtf8.constData());
    }

    auto *events = static_cast<pw_stream_events *>(m_streamEvents);
    std::memset(events, 0, sizeof(pw_stream_events));
    events->version = PW_VERSION_STREAM_EVENTS;
    events->process = &PipeWireOutput::onProcessStatic;

    m_stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(m_loop),
        "Music Player Qt",
        props,
        events,
        this);

    if (!m_stream) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo crear el stream nativo de PipeWire.");
        close();
        return false;
    }

    uint8_t podBuf[1024];
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
    spa_pod_builder b = SPA_POD_BUILDER_INIT(podBuf, sizeof(podBuf));
    spa_audio_info_raw rawInfo{};
    rawInfo.format = m_useS32 ? SPA_AUDIO_FORMAT_S32 : SPA_AUDIO_FORMAT_F32;
    rawInfo.rate = static_cast<uint32_t>(m_sampleRate);
    rawInfo.channels = static_cast<uint32_t>(m_channels);
    if (m_channels == 2) {
        rawInfo.position[0] = SPA_AUDIO_CHANNEL_FL;
        rawInfo.position[1] = SPA_AUDIO_CHANNEL_FR;
    } else if (m_channels == 1) {
        rawInfo.position[0] = SPA_AUDIO_CHANNEL_MONO;
    }

    const spa_pod *params[1];
    params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &rawInfo);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

    const pw_stream_flags flags = static_cast<pw_stream_flags>(
        PW_STREAM_FLAG_AUTOCONNECT |
        PW_STREAM_FLAG_MAP_BUFFERS |
        PW_STREAM_FLAG_RT_PROCESS);

    if (pw_stream_connect(m_stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, params, 1) < 0) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo conectar el stream de PipeWire.");
        close();
        return false;
    }

    if (pw_thread_loop_start(m_loop) < 0) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo iniciar el hilo de PipeWire.");
        close();
        return false;
    }

    return true;
}

QString PipeWireOutput::formatLabel() const {
    return m_useS32 ? QStringLiteral("S32_LE (PipeWire)") : QStringLiteral("F32_LE (PipeWire)");
}

bool PipeWireOutput::writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) {
    if (!m_ring || m_useS32) return false;
    return m_ring->writeBlocking(reinterpret_cast<const uint8_t *>(samples), frames * m_stride, abortFlag);
}

bool PipeWireOutput::writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) {
    if (!m_ring || !m_useS32) return false;
    return m_ring->writeBlocking(reinterpret_cast<const uint8_t *>(samples), frames * m_stride, abortFlag);
}

void PipeWireOutput::setPaused(bool paused) {
    m_paused.store(paused, std::memory_order_release);
    if (m_loop && m_stream) {
        pw_thread_loop_lock(m_loop);
        pw_stream_set_active(m_stream, !paused);
        pw_thread_loop_unlock(m_loop);
    }
}

void PipeWireOutput::flush() {
    if (m_ring) m_ring->clear();
}

void PipeWireOutput::drain(const std::atomic<bool> &abortFlag) {
    if (!m_ring) return;
    for (int i = 0; i < 40 && m_ring->bufferedBytes() > 0; ++i) {
        if (abortFlag.load(std::memory_order_relaxed)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void PipeWireOutput::close() {
    if (m_loop) {
        pw_thread_loop_stop(m_loop);
    }
    if (m_stream) {
        pw_stream_destroy(m_stream);
        m_stream = nullptr;
    }
    if (m_loop) {
        pw_thread_loop_destroy(m_loop);
        m_loop = nullptr;
    }
    m_ring.reset();
}

void PipeWireOutput::onProcessStatic(void *userdata) {
    static_cast<PipeWireOutput *>(userdata)->onProcess();
}

void PipeWireOutput::onProcess() {
    pw_buffer *b = pw_stream_dequeue_buffer(m_stream);
    if (!b) return;

    spa_buffer *buf = b->buffer;
    if (!buf || buf->n_datas == 0 || !buf->datas[0].data) {
        pw_stream_queue_buffer(m_stream, b);
        return;
    }

    auto *dst = static_cast<uint8_t *>(buf->datas[0].data);
    uint32_t maxBytes = buf->datas[0].maxsize;
#if PW_CHECK_VERSION(0, 3, 49)
    if (b->requested > 0) {
        const uint32_t reqBytes = static_cast<uint32_t>(b->requested * m_stride);
        if (reqBytes > 0 && reqBytes < maxBytes) {
            maxBytes = reqBytes;
        }
    }
#endif
    const size_t maxFrames = maxBytes / m_stride;
    const size_t targetBytes = maxFrames * m_stride;

    if (m_paused.load(std::memory_order_acquire) || !m_ring) {
        std::memset(dst, 0, targetBytes);
    } else {
        const size_t got = m_ring->readNonBlocking(dst, targetBytes);
        if (got < targetBytes) {
            std::memset(dst + got, 0, targetBytes - got);
        }
    }

    buf->datas[0].chunk->offset = 0;
    buf->datas[0].chunk->stride = static_cast<int32_t>(m_stride);
    buf->datas[0].chunk->size = static_cast<uint32_t>(targetBytes);
    pw_stream_queue_buffer(m_stream, b);
}

// ============================================================================
// AlsaCardReservation
// ============================================================================
AlsaCardReservation::AlsaCardReservation()
    : m_dbusConnName(QStringLiteral("music_alsa_reserve_") +
                     QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

AlsaCardReservation::~AlsaCardReservation() {
    release();
}

void AlsaCardReservation::acquire(int cardIndex, const QString &matchingPipeWireSink) {
    if (m_active && m_cardIndex == cardIndex) {
        if (m_pipewireSinkHint.isEmpty() && !matchingPipeWireSink.isEmpty()) {
            m_pipewireSinkHint = matchingPipeWireSink;
        }
        return;
    }

    release();
    m_cardIndex = cardIndex;
    m_pipewireSinkHint = matchingPipeWireSink;
    m_active = true;

    bool reservedViaDbus = false;
#ifdef HAVE_MPRIS
    if (cardIndex >= 0) {
        reservedViaDbus = acquireDbusReservation(cardIndex);
    }
#endif
    if (!reservedViaDbus && !matchingPipeWireSink.isEmpty()) {
        if (LinuxHardwareProbe::suspendPipeWireSink(matchingPipeWireSink, true)) {
            m_suspendedPipeWireSink = matchingPipeWireSink;
        }
    }
}

void AlsaCardReservation::nudgeRelease() {
    if (!m_active) return;
#ifdef HAVE_MPRIS
    if (m_cardIndex >= 0 && !m_dbusReserved) {
        acquireDbusReservation(m_cardIndex);
    }
#endif
    if (m_suspendedPipeWireSink.isEmpty() && !m_pipewireSinkHint.isEmpty()) {
        if (LinuxHardwareProbe::suspendPipeWireSink(m_pipewireSinkHint, true)) {
            m_suspendedPipeWireSink = m_pipewireSinkHint;
        }
    }
}

void AlsaCardReservation::release() {
#ifdef HAVE_MPRIS
    if (m_dbusReserved) {
        QDBusConnection bus(m_dbusConnName);
        if (bus.isConnected() && !m_dbusServiceName.isEmpty()) {
            QDBusMessage rel = QDBusMessage::createMethodCall(
                QStringLiteral("org.freedesktop.DBus"),
                QStringLiteral("/org/freedesktop/DBus"),
                QStringLiteral("org.freedesktop.DBus"),
                QStringLiteral("ReleaseName"));
            rel << m_dbusServiceName;
            bus.call(rel, QDBus::Block, 500);
        }
        QDBusConnection::disconnectFromBus(m_dbusConnName);
        m_dbusReserved = false;
        m_dbusServiceName.clear();
    }
#endif
    if (!m_suspendedPipeWireSink.isEmpty()) {
        LinuxHardwareProbe::suspendPipeWireSink(m_suspendedPipeWireSink, false);
        m_suspendedPipeWireSink.clear();
    }
    m_pipewireSinkHint.clear();
    m_cardIndex = -1;
    m_active = false;
}

#ifdef HAVE_MPRIS
bool AlsaCardReservation::acquireDbusReservation(int cardIndex) {
    constexpr int32_t kReservationPriority = 20;
    constexpr uint32_t kDbusNameFlagDoNotQueue = 0x4u;
    constexpr uint32_t kDbusReplyPrimaryOwner = 1u;
    constexpr uint32_t kDbusReplyAlreadyOwner = 4u;

    const QString service = QStringLiteral("org.freedesktop.ReserveDevice1.Audio%1").arg(cardIndex);
    const QString objPath = QStringLiteral("/org/freedesktop/ReserveDevice1/Audio%1").arg(cardIndex);

    QDBusConnection bus(m_dbusConnName);
    if (!bus.isConnected()) {
        bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, m_dbusConnName);
    }
    if (!bus.isConnected()) {
        return false;
    }

    QDBusMessage reqRel = QDBusMessage::createMethodCall(
        service, objPath, QStringLiteral("org.freedesktop.ReserveDevice1"), QStringLiteral("RequestRelease"));
    reqRel << kReservationPriority;
    bus.call(reqRel, QDBus::Block, 1500);

    for (int attempt = 0; attempt < 15; ++attempt) {
        QDBusMessage reqName = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("/org/freedesktop/DBus"),
            QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("RequestName"));
        reqName << service << kDbusNameFlagDoNotQueue;

        const QDBusMessage reply = bus.call(reqName, QDBus::Block, 500);
        if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
            const uint32_t code = reply.arguments().first().toUInt();
            if (code == kDbusReplyPrimaryOwner || code == kDbusReplyAlreadyOwner) {
                m_dbusReserved = true;
                m_dbusServiceName = service;
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(35));
    }

    QDBusConnection::disconnectFromBus(m_dbusConnName);
    return false;
}
#endif

// ============================================================================
// AlsaDirectOutput
// ============================================================================
bool AlsaDirectOutput::open(const QString &hwId,
                            AlsaCardReservation *reservation,
                            int requestedRate,
                            int requestedChannels,
                            QString *errorOut) {
    close();

    m_hwId = hwId.isEmpty() ? QStringLiteral("hw:0,0") : hwId;

    const QByteArray hwUtf8 = m_hwId.toUtf8();
    int err = -EBUSY;
    for (int attempt = 0; attempt < 35; ++attempt) {
        err = snd_pcm_open(&m_pcm, hwUtf8.constData(), SND_PCM_STREAM_PLAYBACK, 0);
        if (err >= 0) break;
        if (err != -EBUSY) break;
        if (reservation && (attempt == 3 || attempt == 12)) {
            reservation->nudgeRelease();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }

    if (err < 0 || !m_pcm) {
        if (errorOut) {
            *errorOut = QStringLiteral("No se pudo abrir %1 en modo exclusivo ALSA: %2")
                            .arg(m_hwId, QString::fromUtf8(snd_strerror(err)));
        }
        close();
        return false;
    }

    snd_pcm_hw_params_t *hwParams = nullptr;
    snd_pcm_hw_params_alloca(&hwParams);
    if ((err = snd_pcm_hw_params_any(m_pcm, hwParams)) < 0) {
        if (errorOut) *errorOut = QStringLiteral("snd_pcm_hw_params_any falló: %1").arg(QString::fromUtf8(snd_strerror(err)));
        close();
        return false;
    }

    if ((err = snd_pcm_hw_params_set_access(m_pcm, hwParams, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0) {
        if (errorOut) *errorOut = QStringLiteral("Modo interleaved no soportado: %1").arg(QString::fromUtf8(snd_strerror(err)));
        close();
        return false;
    }

    const std::array<snd_pcm_format_t, 4> preferredFormats = {
        SND_PCM_FORMAT_S32_LE,
        SND_PCM_FORMAT_S24_3LE,
        SND_PCM_FORMAT_S24_LE,
        SND_PCM_FORMAT_S16_LE
    };
    bool fmtChosen = false;
    for (snd_pcm_format_t fmt : preferredFormats) {
        if (snd_pcm_hw_params_set_format(m_pcm, hwParams, fmt) == 0) {
            m_alsaFormat = static_cast<int>(fmt);
            fmtChosen = true;
            break;
        }
    }
    if (!fmtChosen) {
        if (errorOut) *errorOut = QStringLiteral("Ningún formato PCM compatible encontrado en %1.").arg(m_hwId);
        close();
        return false;
    }

    unsigned int channels = static_cast<unsigned int>(std::clamp(requestedChannels, 1, 8));
    if ((err = snd_pcm_hw_params_set_channels_near(m_pcm, hwParams, &channels)) < 0) {
        if (errorOut) *errorOut = QStringLiteral("Error al configurar canales ALSA: %1").arg(QString::fromUtf8(snd_strerror(err)));
        close();
        return false;
    }
    m_channels = static_cast<int>(channels);

    unsigned int rate = static_cast<unsigned int>(requestedRate > 0 ? requestedRate : 44100);
    if ((err = snd_pcm_hw_params_set_rate_near(m_pcm, hwParams, &rate, nullptr)) < 0) {
        if (errorOut) *errorOut = QStringLiteral("Error al configurar frecuencia ALSA: %1").arg(QString::fromUtf8(snd_strerror(err)));
        close();
        return false;
    }
    m_sampleRate = static_cast<int>(rate);

    unsigned int bufferTimeUs = 120000;
    unsigned int periodTimeUs = 30000;
    snd_pcm_hw_params_set_buffer_time_near(m_pcm, hwParams, &bufferTimeUs, nullptr);
    snd_pcm_hw_params_set_period_time_near(m_pcm, hwParams, &periodTimeUs, nullptr);

    if ((err = snd_pcm_hw_params(m_pcm, hwParams)) < 0) {
        if (errorOut) *errorOut = QStringLiteral("No se pudieron aplicar parámetros de hardware ALSA: %1").arg(QString::fromUtf8(snd_strerror(err)));
        close();
        return false;
    }

    if ((err = snd_pcm_prepare(m_pcm)) < 0) {
        if (errorOut) *errorOut = QStringLiteral("snd_pcm_prepare falló: %1").arg(QString::fromUtf8(snd_strerror(err)));
        close();
        return false;
    }

    return true;
}

QString AlsaDirectOutput::formatLabel() const {
    return alsaFormatToString(static_cast<snd_pcm_format_t>(m_alsaFormat)) + QStringLiteral(" (ALSA hw)");
}

bool AlsaDirectOutput::writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) {
    if (!m_pcm || frames == 0) return false;
    const size_t totalSamples = frames * static_cast<size_t>(m_channels);
    m_s32Scratch.resize(totalSamples);
    for (size_t i = 0; i < totalSamples; ++i) {
        m_s32Scratch[i] = floatToS32(samples[i]);
    }
    return writeS32(m_s32Scratch.data(), frames, abortFlag);
}

bool AlsaDirectOutput::writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) {
    if (!m_pcm || frames == 0) return false;
    const size_t totalSamples = frames * static_cast<size_t>(m_channels);
    const void *srcPtr = nullptr;
    const auto fmt = static_cast<snd_pcm_format_t>(m_alsaFormat);

    if (fmt == SND_PCM_FORMAT_S32_LE) {
        srcPtr = samples;
    } else if (fmt == SND_PCM_FORMAT_S24_3LE) {
        m_packBuf.resize(totalSamples * 3);
        uint8_t *dst = m_packBuf.data();
        for (size_t i = 0; i < totalSamples; ++i) {
            const uint32_t u = static_cast<uint32_t>(samples[i]);
            dst[i * 3 + 0] = static_cast<uint8_t>((u >> 8) & 0xFFu);
            dst[i * 3 + 1] = static_cast<uint8_t>((u >> 16) & 0xFFu);
            dst[i * 3 + 2] = static_cast<uint8_t>((u >> 24) & 0xFFu);
        }
        srcPtr = m_packBuf.data();
    } else if (fmt == SND_PCM_FORMAT_S24_LE) {
        m_packBuf.resize(totalSamples * 4);
        auto *dst = reinterpret_cast<int32_t *>(m_packBuf.data());
        for (size_t i = 0; i < totalSamples; ++i) {
            dst[i] = samples[i] >> 8;
        }
        srcPtr = m_packBuf.data();
    } else {
        m_packBuf.resize(totalSamples * 2);
        auto *dst = reinterpret_cast<int16_t *>(m_packBuf.data());
        for (size_t i = 0; i < totalSamples; ++i) {
            dst[i] = static_cast<int16_t>(samples[i] >> 16);
        }
        srcPtr = m_packBuf.data();
    }

    const size_t bytesPerFrame = static_cast<size_t>(snd_pcm_frames_to_bytes(m_pcm, 1));
    const auto *bytePtr = static_cast<const uint8_t *>(srcPtr);
    size_t writtenFrames = 0;

    while (writtenFrames < frames) {
        if (abortFlag.load(std::memory_order_relaxed)) return false;
        const snd_pcm_sframes_t res = snd_pcm_writei(
            m_pcm,
            bytePtr + writtenFrames * bytesPerFrame,
            frames - writtenFrames);
        if (res == -EPIPE) {
            snd_pcm_prepare(m_pcm);
            continue;
        }
        if (res == -ESTRPIPE) {
            while (snd_pcm_resume(m_pcm) == -EAGAIN) {
                if (abortFlag.load(std::memory_order_relaxed)) return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            snd_pcm_prepare(m_pcm);
            continue;
        }
        if (res == -EINTR) {
            continue;
        }
        if (res < 0) {
            return false;
        }
        writtenFrames += static_cast<size_t>(res);
    }
    return true;
}

void AlsaDirectOutput::setPaused(bool paused) {
    if (!m_pcm) return;
    if (paused) {
        snd_pcm_drop(m_pcm);
    } else {
        snd_pcm_prepare(m_pcm);
    }
}

void AlsaDirectOutput::flush() {
    if (!m_pcm) return;
    snd_pcm_drop(m_pcm);
    snd_pcm_prepare(m_pcm);
}

void AlsaDirectOutput::drain(const std::atomic<bool> &abortFlag) {
    if (!m_pcm || abortFlag.load(std::memory_order_relaxed)) return;
    snd_pcm_drain(m_pcm);
}

void AlsaDirectOutput::close() {
    if (m_pcm) {
        snd_pcm_drop(m_pcm);
        snd_pcm_close(m_pcm);
        m_pcm = nullptr;
    }
}

} // namespace music
