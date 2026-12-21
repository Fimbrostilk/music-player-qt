#include "audio/LinuxAudioEngine.h"
#include "audio/LinuxHardwareProbe.h"

#include <QMetaObject>
#include <QUuid>
#ifdef HAVE_MPRIS
#include <QDBusConnection>
#include <QDBusMessage>
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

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

// Simple thread-safe byte ring buffer for feeding PipeWire's real-time process callback
class ByteRingBuffer {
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
// OutputSink base class
// ============================================================================
class LinuxAudioEngine::OutputSink {
public:
    virtual ~OutputSink() = default;
    virtual int negotiatedSampleRate() const = 0;
    virtual int negotiatedChannels() const = 0;
    virtual QString formatLabel() const = 0;
    virtual QString deviceLabel() const = 0;
    virtual bool writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) = 0;
    virtual bool writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) = 0;
    virtual void setPaused(bool paused) = 0;
    virtual void flush() = 0;
    virtual void drain(const std::atomic<bool> &abortFlag) = 0;
    virtual void close() = 0;
};

// ============================================================================
// PipeWire Native Output (libpipewire-0.3)
// ============================================================================
class LinuxAudioEngine::PipeWireOutput final : public LinuxAudioEngine::OutputSink {
public:
    PipeWireOutput() = default;
    ~PipeWireOutput() override { close(); }

    bool open(int sampleRate,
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

        // ~180 ms ring buffer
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

        // Request native sample rate from PipeWire graph (enables dynamic rate switching!)
        const QByteArray rateProp = QByteArrayLiteral("1/") + QByteArray::number(m_sampleRate);
        pw_properties_set(props, PW_KEY_NODE_RATE, rateProp.constData());

        if (!targetNodeName.isEmpty()) {
            const QByteArray targetUtf8 = targetNodeName.toUtf8();
            pw_properties_set(props, PW_KEY_TARGET_OBJECT, targetUtf8.constData());
        }

        std::memset(&m_streamEvents, 0, sizeof(m_streamEvents));
        m_streamEvents.version = PW_VERSION_STREAM_EVENTS;
        m_streamEvents.process = &PipeWireOutput::onProcessStatic;

        m_stream = pw_stream_new_simple(
            pw_thread_loop_get_loop(m_loop),
            "Music Player Qt",
            props,
            &m_streamEvents,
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

    int negotiatedSampleRate() const override { return m_sampleRate; }
    int negotiatedChannels() const override { return m_channels; }
    QString formatLabel() const override {
        return m_useS32 ? QStringLiteral("S32_LE (PipeWire)") : QStringLiteral("F32_LE (PipeWire)");
    }
    QString deviceLabel() const override { return m_deviceLabel; }

    bool writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) override {
        if (!m_ring || m_useS32) return false;
        return m_ring->writeBlocking(reinterpret_cast<const uint8_t *>(samples), frames * m_stride, abortFlag);
    }

    bool writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) override {
        if (!m_ring || !m_useS32) return false;
        return m_ring->writeBlocking(reinterpret_cast<const uint8_t *>(samples), frames * m_stride, abortFlag);
    }

    void setPaused(bool paused) override {
        m_paused.store(paused, std::memory_order_release);
        if (m_loop && m_stream) {
            pw_thread_loop_lock(m_loop);
            pw_stream_set_active(m_stream, !paused);
            pw_thread_loop_unlock(m_loop);
        }
    }

    void flush() override {
        if (m_ring) m_ring->clear();
    }

    void drain(const std::atomic<bool> &abortFlag) override {
        if (!m_ring) return;
        for (int i = 0; i < 40 && m_ring->bufferedBytes() > 0; ++i) {
            if (abortFlag.load(std::memory_order_relaxed)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    void close() override {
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

private:
    static void onProcessStatic(void *userdata) {
        static_cast<PipeWireOutput *>(userdata)->onProcess();
    }

    void onProcess() {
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

    pw_thread_loop *m_loop = nullptr;
    pw_stream *m_stream = nullptr;
    pw_stream_events m_streamEvents{};
    std::unique_ptr<ByteRingBuffer> m_ring;
    int m_sampleRate = 48000;
    int m_channels = 2;
    size_t m_stride = 8;
    bool m_useS32 = false;
    QString m_deviceLabel;
    std::atomic<bool> m_paused{false};
};

// ============================================================================
// FreeDesktop Audio Device Reservation (org.freedesktop.ReserveDevice1.Audio<N>)
// Coordinates exclusive ALSA access cleanly with WirePlumber / PipeWire / PulseAudio
// so other desktop sounds (e.g. libcanberra button clicks, notifications, browsers)
// cannot steal or block the DAC, and the DAC is always returned cleanly on release.
// ============================================================================
class LinuxAudioEngine::AlsaCardReservation {
public:
    AlsaCardReservation()
        : m_dbusConnName(QStringLiteral("music_alsa_reserve_") +
                         QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

    ~AlsaCardReservation() { release(); }

    int cardIndex() const { return m_active ? m_cardIndex : -1; }
    bool isActiveFor(int cardIndex) const { return m_active && m_cardIndex == cardIndex; }

    void acquire(int cardIndex, const QString &matchingPipeWireSink) {
        if (m_active && m_cardIndex == cardIndex) {
            // Already holding exclusive reservation for this card — keep it uninterrupted!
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

    // Called if snd_pcm_open still reports -EBUSY (e.g., another app raced mid-sound)
    void nudgeRelease() {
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

    void release() {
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

private:
#ifdef HAVE_MPRIS
    bool acquireDbusReservation(int cardIndex) {
        constexpr int32_t kReservationPriority = 20; // Higher than WirePlumber's -20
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

        // Ask WirePlumber / current holder to release the ALSA card immediately
        QDBusMessage reqRel = QDBusMessage::createMethodCall(
            service, objPath, QStringLiteral("org.freedesktop.ReserveDevice1"), QStringLiteral("RequestRelease"));
        reqRel << kReservationPriority;
        bus.call(reqRel, QDBus::Block, 1500);

        // Claim ownership of org.freedesktop.ReserveDevice1.Audio<cardIndex>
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

    QString m_dbusConnName;
    QString m_dbusServiceName;
    QString m_pipewireSinkHint;
    QString m_suspendedPipeWireSink;
    int m_cardIndex = -1;
    bool m_dbusReserved = false;
    bool m_active = false;
};

// ============================================================================
// ALSA Direct Exclusive Output (hw:X,Y via libasound)
// ============================================================================
class LinuxAudioEngine::AlsaDirectOutput final : public LinuxAudioEngine::OutputSink {
public:
    AlsaDirectOutput() = default;
    ~AlsaDirectOutput() override { close(); }

    bool open(const QString &hwId,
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

        // Choose highest-resolution hardware PCM format supported by the DAC
        const std::array<snd_pcm_format_t, 4> preferredFormats = {
            SND_PCM_FORMAT_S32_LE,
            SND_PCM_FORMAT_S24_3LE,
            SND_PCM_FORMAT_S24_LE,
            SND_PCM_FORMAT_S16_LE
        };
        bool fmtChosen = false;
        for (snd_pcm_format_t fmt : preferredFormats) {
            if (snd_pcm_hw_params_set_format(m_pcm, hwParams, fmt) == 0) {
                m_format = fmt;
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

        unsigned int bufferTimeUs = 120000; // 120 ms
        unsigned int periodTimeUs = 30000;  // 30 ms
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

    int negotiatedSampleRate() const override { return m_sampleRate; }
    int negotiatedChannels() const override { return m_channels; }
    QString formatLabel() const override { return alsaFormatToString(m_format) + QStringLiteral(" (ALSA hw)"); }
    QString deviceLabel() const override { return m_hwId; }

    bool writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) override {
        if (!m_pcm || frames == 0) return false;
        const size_t totalSamples = frames * static_cast<size_t>(m_channels);
        m_s32Scratch.resize(totalSamples);
        for (size_t i = 0; i < totalSamples; ++i) {
            m_s32Scratch[i] = floatToS32(samples[i]);
        }
        return writeS32(m_s32Scratch.data(), frames, abortFlag);
    }

    bool writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) override {
        if (!m_pcm || frames == 0) return false;
        const size_t totalSamples = frames * static_cast<size_t>(m_channels);
        const void *srcPtr = nullptr;

        if (m_format == SND_PCM_FORMAT_S32_LE) {
            srcPtr = samples;
        } else if (m_format == SND_PCM_FORMAT_S24_3LE) {
            m_packBuf.resize(totalSamples * 3);
            uint8_t *dst = m_packBuf.data();
            for (size_t i = 0; i < totalSamples; ++i) {
                const uint32_t u = static_cast<uint32_t>(samples[i]);
                dst[i * 3 + 0] = static_cast<uint8_t>((u >> 8) & 0xFFu);
                dst[i * 3 + 1] = static_cast<uint8_t>((u >> 16) & 0xFFu);
                dst[i * 3 + 2] = static_cast<uint8_t>((u >> 24) & 0xFFu);
            }
            srcPtr = m_packBuf.data();
        } else if (m_format == SND_PCM_FORMAT_S24_LE) {
            m_packBuf.resize(totalSamples * 4);
            auto *dst = reinterpret_cast<int32_t *>(m_packBuf.data());
            for (size_t i = 0; i < totalSamples; ++i) {
                dst[i] = samples[i] >> 8;
            }
            srcPtr = m_packBuf.data();
        } else { // S16_LE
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

    void setPaused(bool paused) override {
        if (!m_pcm) return;
        if (paused) {
            snd_pcm_drop(m_pcm);
        } else {
            snd_pcm_prepare(m_pcm);
        }
    }

    void flush() override {
        if (!m_pcm) return;
        snd_pcm_drop(m_pcm);
        snd_pcm_prepare(m_pcm);
    }

    void drain(const std::atomic<bool> &abortFlag) override {
        if (!m_pcm || abortFlag.load(std::memory_order_relaxed)) return;
        snd_pcm_drain(m_pcm);
    }

    void close() override {
        if (m_pcm) {
            snd_pcm_drop(m_pcm);
            snd_pcm_close(m_pcm);
            m_pcm = nullptr;
        }
    }

private:
    snd_pcm_t *m_pcm = nullptr;
    snd_pcm_format_t m_format = SND_PCM_FORMAT_S32_LE;
    int m_sampleRate = 44100;
    int m_channels = 2;
    QString m_hwId;
    std::vector<int32_t> m_s32Scratch;
    std::vector<uint8_t> m_packBuf;
};

// ============================================================================
// LinuxAudioEngine implementation
// ============================================================================
LinuxAudioEngine::LinuxAudioEngine(QObject *parent)
    : QObject(parent)
    , m_alsaReservation(std::make_unique<AlsaCardReservation>()) {
    m_publicSettings = AudioEngineSettings::load();
    m_workerSettings = m_publicSettings;
    m_workerThread = std::thread(&LinuxAudioEngine::workerLoop, this);
}

LinuxAudioEngine::~LinuxAudioEngine() {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Shutdown;
    enqueueCommand(std::move(cmd));
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
}

void LinuxAudioEngine::enqueueCommand(Command cmd) {
    {
        std::lock_guard<std::mutex> lock(m_cmdMutex);
        m_commands.push_back(std::move(cmd));
    }
    m_cmdCv.notify_one();
}

void LinuxAudioEngine::setSettings(const AudioEngineSettings &settings) {
    {
        QMutexLocker lock(&m_stateMutex);
        m_publicSettings = settings;
    }
    {
        std::lock_guard<std::mutex> lock(m_liveDspMutex);
        m_liveDspDirty = true;
    }
    Command cmd;
    cmd.type = Command::Type::UpdateSettings;
    cmd.settings = settings;
    enqueueCommand(std::move(cmd));
}

AudioEngineSettings LinuxAudioEngine::settings() const {
    QMutexLocker lock(&m_stateMutex);
    return m_publicSettings;
}

void LinuxAudioEngine::setVolume(float linear01) {
    m_volume.store(std::clamp(linear01, 0.0f, 1.0f), std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_liveDspMutex);
    m_liveDspDirty = true;
}

void LinuxAudioEngine::setMuted(bool muted) {
    m_muted.store(muted, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_liveDspMutex);
    m_liveDspDirty = true;
}

void LinuxAudioEngine::loadAndPlay(const QString &filePath) {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::LoadAndPlay;
    cmd.filePath = filePath;
    enqueueCommand(std::move(cmd));
}

void LinuxAudioEngine::setNextTrackFile(const QString &filePath) {
    Command cmd;
    cmd.type = Command::Type::SetNextTrack;
    cmd.filePath = filePath;
    enqueueCommand(std::move(cmd));
}

void LinuxAudioEngine::play() {
    Command cmd;
    cmd.type = Command::Type::Play;
    enqueueCommand(std::move(cmd));
}

void LinuxAudioEngine::pause() {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Pause;
    enqueueCommand(std::move(cmd));
}

void LinuxAudioEngine::stop() {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Stop;
    enqueueCommand(std::move(cmd));
}

void LinuxAudioEngine::seek(qint64 positionMs) {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Seek;
    cmd.seekMs = std::max<qint64>(0, positionMs);
    enqueueCommand(std::move(cmd));
}

void LinuxAudioEngine::refreshLiveHardwareInfo() {
    Command cmd;
    cmd.type = Command::Type::RefreshHardware;
    enqueueCommand(std::move(cmd));
}

QMediaPlayer::PlaybackState LinuxAudioEngine::playbackState() const {
    return static_cast<QMediaPlayer::PlaybackState>(m_playbackState.load(std::memory_order_acquire));
}

qint64 LinuxAudioEngine::position() const {
    return m_positionMs.load(std::memory_order_acquire);
}

qint64 LinuxAudioEngine::duration() const {
    return m_durationMs.load(std::memory_order_acquire);
}

int LinuxAudioEngine::activeAlsaCardIndex() const {
    return m_activeAlsaCardIndex.load(std::memory_order_acquire);
}

SignalPathInfo LinuxAudioEngine::signalPath() const {
    QMutexLocker lock(&m_stateMutex);
    return m_signalPath;
}

void LinuxAudioEngine::setState(QMediaPlayer::PlaybackState newState) {
    const int oldVal = m_playbackState.exchange(static_cast<int>(newState), std::memory_order_acq_rel);
    if (oldVal != static_cast<int>(newState)) {
        QMetaObject::invokeMethod(this, [this, newState]() {
            emit playbackStateChanged(newState);
        }, Qt::QueuedConnection);
    }
}

void LinuxAudioEngine::updateDspParameters(const FfmpegDecoder *decoder) {
    m_dsp.setBypassAll(m_workerSettings.bitPerfectMode);
    m_dsp.setEqualizer(m_workerSettings.eq);

    double rgDb = 0.0;
    if (decoder && !m_workerSettings.bitPerfectMode) {
        rgDb = decoder->computeReplayGainDb(m_workerSettings.replayGainMode, m_workerSettings.replayGainPreampDb);
    }
    m_currentReplayGainDb = rgDb;
    m_dsp.setReplayGainDb(rgDb);

    // If hardware ALSA mixer is selected, keep digital DSP volume at 1.0 (bit-transparent!)
    const bool useHardwareVol = (m_workerSettings.volumeControlMode == VolumeControlMode::HardwareAlsa);
    if (useHardwareVol) {
        m_dsp.setSoftwareVolume(1.0);
    } else {
        const double vol = m_muted.load(std::memory_order_acquire)
                               ? 0.0
                               : static_cast<double>(m_volume.load(std::memory_order_acquire));
        m_dsp.setSoftwareVolume(vol);
    }
}

void LinuxAudioEngine::closeOutput(bool releaseAlsaReservation) {
    if (m_output) {
        m_output->close();
        m_output.reset();
    }
    if (releaseAlsaReservation && m_alsaReservation) {
        m_alsaReservation->release();
    }
    m_activeSampleRate = 0;
    m_activeOutputFormatLabel.clear();
    m_activeOutputDeviceLabel.clear();
    m_activeAlsaCardIndex.store(-1, std::memory_order_release);
    m_activeAlsaDeviceIndex = 0;
}

bool LinuxAudioEngine::openOutputForDecoder(FfmpegDecoder &decoder) {
    const int srcRate = decoder.info().sampleRate > 0 ? decoder.info().sampleRate : 44100;
    const int srcChannels = std::clamp(decoder.info().channels > 0 ? decoder.info().channels : 2, 1, 2);

    updateDspParameters(&decoder);
    // Bit-exact integer S32 pipeline when Bit-Perfect is enabled (zero float roundtrip!)
    m_useBitExactInt32 = m_workerSettings.bitPerfectMode;

    QString err;
    if (m_workerSettings.backend == AudioBackendType::AlsaDirect) {
        QString hwId = m_workerSettings.alsaDevice;
        QString matchingSink;
        int cardIdx = m_workerSettings.alsaCardIndex;
        int devIdx = 0;

        const auto cards = LinuxHardwareProbe::enumerateAlsaCards();
        QString resolvedLabel;
        for (const auto &c : cards) {
            if (!hwId.isEmpty() && c.hwId == hwId) {
                matchingSink = c.pipewireSink;
                cardIdx = c.cardIndex;
                devIdx = c.deviceIndex;
                resolvedLabel = c.cardName + QStringLiteral(" (") + c.hwId + QLatin1Char(')');
                break;
            }
        }
        if (hwId.isEmpty() && !cards.isEmpty()) {
            hwId = cards.first().hwId;
            matchingSink = cards.first().pipewireSink;
            cardIdx = cards.first().cardIndex;
            devIdx = cards.first().deviceIndex;
            resolvedLabel = cards.first().cardName + QStringLiteral(" (") + hwId + QLatin1Char(')');
        }
        if (resolvedLabel.isEmpty()) {
            resolvedLabel = hwId;
        }

        // Keep existing D-Bus / PipeWire reservation held when reopening the SAME ALSA card
        // (e.g. track skip or sample-rate switch) so no other desktop sound can steal the DAC!
        const bool keepReservation = m_alsaReservation && m_alsaReservation->isActiveFor(cardIdx);
        closeOutput(!keepReservation);

        if (m_alsaReservation) {
            m_alsaReservation->acquire(cardIdx, matchingSink);
        }

        auto alsaOut = std::make_unique<AlsaDirectOutput>();
        if (!alsaOut->open(hwId, m_alsaReservation.get(), srcRate, srcChannels, &err)) {
            if (m_alsaReservation) {
                m_alsaReservation->release();
            }
            QMetaObject::invokeMethod(this, [this, err]() {
                emit errorOccurred(err);
            }, Qt::QueuedConnection);
            return false;
        }

        m_activeOutputDeviceLabel = resolvedLabel;
        m_activeSampleRate = alsaOut->negotiatedSampleRate();
        m_activeChannels = alsaOut->negotiatedChannels();
        m_activeOutputFormatLabel = alsaOut->formatLabel();
        m_activeAlsaCardIndex.store(cardIdx, std::memory_order_release);
        m_activeAlsaDeviceIndex = devIdx;
        m_output = std::move(alsaOut);
    } else {
        closeOutput(true);

        // PipeWire Native
        auto pwOut = std::make_unique<PipeWireOutput>();
        if (!pwOut->open(srcRate, srcChannels, m_useBitExactInt32, m_workerSettings.pipewireTarget, &err)) {
            QMetaObject::invokeMethod(this, [this, err]() {
                emit errorOccurred(err);
            }, Qt::QueuedConnection);
            return false;
        }

        m_activeSampleRate = pwOut->negotiatedSampleRate();
        m_activeChannels = pwOut->negotiatedChannels();
        m_activeOutputFormatLabel = pwOut->formatLabel();
        m_activeOutputDeviceLabel = pwOut->deviceLabel();
        m_activeAlsaCardIndex.store(-1, std::memory_order_release);
        m_activeAlsaDeviceIndex = 0;
        m_output = std::move(pwOut);
    }

    const FfmpegDecoder::OutputFormat decFmt =
        m_useBitExactInt32 ? FfmpegDecoder::OutputFormat::Int32 : FfmpegDecoder::OutputFormat::Float32;

    if (!decoder.configureOutput(m_activeSampleRate, m_activeChannels, decFmt, m_workerSettings.resamplerQuality, &err)) {
        closeOutput();
        QMetaObject::invokeMethod(this, [this, err]() {
            emit errorOccurred(err);
        }, Qt::QueuedConnection);
        return false;
    }

    m_dsp.configure(m_activeSampleRate, m_activeChannels);
    updateDspParameters(&decoder);
    return true;
}

bool LinuxAudioEngine::openTrackInternal(const QString &filePath, qint64 startMs) {
    m_nextDecoder.reset();
    m_nextPreloadAttempted = false;

    auto dec = std::make_unique<FfmpegDecoder>();
    QString err;
    if (!dec->open(filePath, &err)) {
        QMetaObject::invokeMethod(this, [this, err]() {
            emit errorOccurred(err);
        }, Qt::QueuedConnection);
        return false;
    }

    if (!openOutputForDecoder(*dec)) {
        return false;
    }

    if (startMs > 0) {
        dec->seekMs(startMs);
    }

    m_decoder = std::move(dec);
    m_currentFilePath = filePath;

    const qint64 dur = m_decoder->info().durationMs;
    m_durationMs.store(dur, std::memory_order_release);
    m_positionMs.store(startMs, std::memory_order_release);

    QMetaObject::invokeMethod(this, [this, dur, startMs]() {
        emit durationChanged(dur);
        emit positionChanged(startMs);
    }, Qt::QueuedConnection);

    setState(QMediaPlayer::PlayingState);
    publishSignalPath(true);
    return true;
}

void LinuxAudioEngine::tryPreloadNextTrack() {
    if (!m_workerSettings.gaplessPlayback || m_nextPreloadAttempted || m_nextTrackFilePath.isEmpty()) {
        return;
    }
    m_nextPreloadAttempted = true;

    auto nextDec = std::make_unique<FfmpegDecoder>();
    if (!nextDec->open(m_nextTrackFilePath)) {
        return;
    }

    // If format matches currently open stream, pre-configure for zero-gap swap!
    const FfmpegDecoder::OutputFormat decFmt =
        m_useBitExactInt32 ? FfmpegDecoder::OutputFormat::Int32 : FfmpegDecoder::OutputFormat::Float32;
    const int targetRate = (nextDec->info().sampleRate == m_activeSampleRate)
                               ? m_activeSampleRate
                               : nextDec->info().sampleRate;
    const int targetCh = std::clamp(nextDec->info().channels > 0 ? nextDec->info().channels : 2, 1, 2);

    if (nextDec->configureOutput(targetRate, targetCh, decFmt, m_workerSettings.resamplerQuality)) {
        m_nextDecoder = std::move(nextDec);
        publishSignalPath(false);
    }
}

bool LinuxAudioEngine::performGaplessSwap() {
    if (!m_workerSettings.gaplessPlayback) return false;
    if (!m_nextDecoder && !m_nextTrackFilePath.isEmpty()) {
        tryPreloadNextTrack();
    }
    if (!m_nextDecoder) return false;

    const QString newPath = m_nextDecoder->info().filePath;
    const bool sameFormat = (m_nextDecoder->outputSampleRate() == m_activeSampleRate &&
                             m_nextDecoder->outputChannels() == m_activeChannels);

    m_decoder = std::move(m_nextDecoder);
    m_currentFilePath = newPath;
    m_nextTrackFilePath.clear();
    m_nextPreloadAttempted = false;

    if (!sameFormat) {
        // Different sample rate (e.g. 44.1 kHz -> 96 kHz): reopen output to match new native rate!
        if (!openOutputForDecoder(*m_decoder)) {
            return false;
        }
    } else {
        updateDspParameters(m_decoder.get());
    }

    const qint64 dur = m_decoder->info().durationMs;
    m_durationMs.store(dur, std::memory_order_release);
    m_positionMs.store(0, std::memory_order_release);

    QMetaObject::invokeMethod(this, [this, newPath, dur]() {
        emit durationChanged(dur);
        emit positionChanged(0);
        emit gaplessTransitioned(newPath);
    }, Qt::QueuedConnection);

    publishSignalPath(true);
    return true;
}

void LinuxAudioEngine::publishSignalPath(bool queryKernelHw) {
    SignalPathInfo info;

    if (m_decoder && m_decoder->isOpen()) {
        const auto &ti = m_decoder->info();
        info.sourceCodec = ti.codecName;
        info.sourceSampleRate = ti.sampleRate;
        info.sourceBitDepth = ti.bitDepth;
        info.sourceChannels = ti.channels;
        info.sourceBitrateKbps = ti.bitrateKbps;
        info.appliedReplayGainDb = m_currentReplayGainDb;
        info.resamplingActive = m_decoder->isResampling();
        info.resamplerLabel = m_decoder->resamplerLabel();
    }

    info.bitPerfectRequested = m_workerSettings.bitPerfectMode;
    info.eqActive = m_dsp.isEqActive();
    info.replayGainActive = (!m_workerSettings.bitPerfectMode && std::abs(m_currentReplayGainDb) > 0.05);
    info.softwareVolumeActive = m_dsp.isSoftwareVolumeActive();
    info.hardwareMixerActive = (m_workerSettings.volumeControlMode == VolumeControlMode::HardwareAlsa);
    info.gaplessArmed = (m_workerSettings.gaplessPlayback && m_nextDecoder != nullptr);

    switch (m_workerSettings.backend) {
    case AudioBackendType::PipeWireNative:
        info.backendName = QStringLiteral("PipeWire Nativo");
        break;
    case AudioBackendType::AlsaDirect:
        info.backendName = QStringLiteral("ALSA Directo Exclusivo");
        break;
    case AudioBackendType::QtMultimedia:
        info.backendName = QStringLiteral("Qt Multimedia");
        break;
    }

    info.outputDeviceName = m_activeOutputDeviceLabel;
    info.outputSampleRate = m_activeSampleRate;
    info.outputFormat = m_activeOutputFormatLabel;

    if (queryKernelHw) {
        std::optional<AlsaCardInfo> hw;
        const int activeCard = m_activeAlsaCardIndex.load(std::memory_order_acquire);
        if (m_workerSettings.backend == AudioBackendType::AlsaDirect && activeCard >= 0) {
            hw = LinuxHardwareProbe::queryLiveAlsaHardware(activeCard, m_activeAlsaDeviceIndex);
        } else {
            hw = LinuxHardwareProbe::findActiveHardwareCard(m_workerSettings.pipewireTarget);
        }
        if (hw) {
            info.hardwareDetected = true;
            info.hardwareRunning = hw->isRunning;
            info.hardwareRate = hw->activeRate;
            info.hardwareFormat = hw->activeFormat;
            info.hardwarePeriodSize = hw->activePeriodSize;
            info.hardwareBufferSize = hw->activeBufferSize;
            if (info.outputDeviceName.isEmpty() || info.outputDeviceName.startsWith(QLatin1String("PipeWire"))) {
                info.outputDeviceName = hw->cardName;
            }
        }
    } else {
        QMutexLocker lock(&m_stateMutex);
        info.hardwareDetected = m_signalPath.hardwareDetected;
        info.hardwareRunning = m_signalPath.hardwareRunning;
        info.hardwareRate = m_signalPath.hardwareRate;
        info.hardwareFormat = m_signalPath.hardwareFormat;
        info.hardwarePeriodSize = m_signalPath.hardwarePeriodSize;
        info.hardwareBufferSize = m_signalPath.hardwareBufferSize;
    }

    const bool noDsp = !m_dsp.isProcessingActive();
    const bool noResample = !info.resamplingActive && info.sourceSampleRate > 0 &&
                            info.outputSampleRate == info.sourceSampleRate;
    const bool hwMatches = (!info.hardwareRunning || info.hardwareRate <= 0 ||
                            info.hardwareRate == info.sourceSampleRate);

    info.isBitPerfect = info.bitPerfectRequested && noDsp && noResample && hwMatches;

    {
        QMutexLocker lock(&m_stateMutex);
        m_signalPath = info;
    }

    QMetaObject::invokeMethod(this, [this, info]() {
        emit signalPathChanged(info);
    }, Qt::QueuedConnection);
}

void LinuxAudioEngine::workerLoop() {
    constexpr size_t kChunkFrames = 1024;
    std::vector<float> floatBuf;
    std::vector<int32_t> s32Buf;

    auto lastPosEmit = std::chrono::steady_clock::now();
    auto lastVisEmit = std::chrono::steady_clock::now();
    auto lastHwRefresh = std::chrono::steady_clock::now();
    bool pendingPostStartHwCheck = false;
    auto playStartTime = std::chrono::steady_clock::now();

    while (m_running.load(std::memory_order_acquire)) {
        // 1. Drain pending commands
        while (true) {
            Command cmd;
            {
                std::unique_lock<std::mutex> lock(m_cmdMutex);
                if (m_commands.empty()) {
                    const auto st = playbackState();
                    if (st != QMediaPlayer::PlayingState || !m_decoder || !m_output) {
                        m_cmdCv.wait(lock, [this]() { return !m_commands.empty(); });
                    } else {
                        break;
                    }
                }
                cmd = std::move(m_commands.front());
                m_commands.pop_front();
            }

            m_abortWait.store(false, std::memory_order_release);

            switch (cmd.type) {
            case Command::Type::Shutdown:
                closeOutput();
                m_decoder.reset();
                m_nextDecoder.reset();
                m_running.store(false, std::memory_order_release);
                return;

            case Command::Type::LoadAndPlay:
                if (openTrackInternal(cmd.filePath, 0)) {
                    playStartTime = std::chrono::steady_clock::now();
                    pendingPostStartHwCheck = true;
                } else {
                    setState(QMediaPlayer::StoppedState);
                }
                break;

            case Command::Type::Play:
                if (m_decoder && m_output) {
                    if (playbackState() == QMediaPlayer::PausedState) {
                        m_output->setPaused(false);
                        setState(QMediaPlayer::PlayingState);
                        playStartTime = std::chrono::steady_clock::now();
                        pendingPostStartHwCheck = true;
                    }
                } else if (!m_currentFilePath.isEmpty()) {
                    if (openTrackInternal(m_currentFilePath, m_positionMs.load())) {
                        playStartTime = std::chrono::steady_clock::now();
                        pendingPostStartHwCheck = true;
                    }
                }
                break;

            case Command::Type::Pause:
                if (m_output && playbackState() == QMediaPlayer::PlayingState) {
                    if (m_decoder) {
                        m_positionMs.store(m_decoder->currentPositionMs(), std::memory_order_release);
                    }
                    if (m_workerSettings.backend == AudioBackendType::AlsaDirect) {
                        // Release exclusive ALSA hardware on pause so PipeWire/desktop audio stays usable
                        closeOutput();
                    } else {
                        m_output->setPaused(true);
                    }
                    setState(QMediaPlayer::PausedState);
                    publishSignalPath(true);
                }
                break;

            case Command::Type::Stop:
                closeOutput();
                m_decoder.reset();
                m_nextDecoder.reset();
                m_nextPreloadAttempted = false;
                m_positionMs.store(0, std::memory_order_release);
                setState(QMediaPlayer::StoppedState);
                publishSignalPath(true);
                break;

            case Command::Type::Seek:
                if (m_decoder) {
                    if (m_output) {
                        m_output->flush();
                    }
                    if (m_decoder->seekMs(cmd.seekMs)) {
                        m_dsp.resetState();
                        m_positionMs.store(cmd.seekMs, std::memory_order_release);
                        QMetaObject::invokeMethod(this, [this, pos = cmd.seekMs]() {
                            emit positionChanged(pos);
                        }, Qt::QueuedConnection);
                    }
                }
                break;

            case Command::Type::SetNextTrack:
                if (m_nextTrackFilePath != cmd.filePath) {
                    m_nextTrackFilePath = cmd.filePath;
                    m_nextDecoder.reset();
                    m_nextPreloadAttempted = false;
                }
                break;

            case Command::Type::RefreshHardware:
                publishSignalPath(true);
                break;

            case Command::Type::UpdateSettings: {
                const bool needReopen =
                    (cmd.settings.backend != m_workerSettings.backend) ||
                    (cmd.settings.pipewireTarget != m_workerSettings.pipewireTarget) ||
                    (cmd.settings.alsaDevice != m_workerSettings.alsaDevice) ||
                    (cmd.settings.bitPerfectMode != m_workerSettings.bitPerfectMode) ||
                    (cmd.settings.resamplerQuality != m_workerSettings.resamplerQuality);

                m_workerSettings = cmd.settings;
                {
                    std::lock_guard<std::mutex> lock(m_liveDspMutex);
                    m_liveDspDirty = false;
                }

                if (needReopen && m_decoder && !m_currentFilePath.isEmpty()) {
                    const bool wasPlaying = (playbackState() == QMediaPlayer::PlayingState);
                    const qint64 curPos = m_positionMs.load(std::memory_order_acquire);
                    if (wasPlaying) {
                        if (openTrackInternal(m_currentFilePath, curPos)) {
                            playStartTime = std::chrono::steady_clock::now();
                            pendingPostStartHwCheck = true;
                        }
                    } else {
                        closeOutput();
                        publishSignalPath(true);
                    }
                } else {
                    updateDspParameters(m_decoder.get());
                    publishSignalPath(false);
                }
                break;
            }
            }
        }

        if (playbackState() != QMediaPlayer::PlayingState || !m_decoder || !m_output) {
            continue;
        }

        // 2. Apply live DSP/volume updates without restarting output
        {
            std::lock_guard<std::mutex> lock(m_liveDspMutex);
            if (m_liveDspDirty) {
                m_liveDspDirty = false;
                updateDspParameters(m_decoder.get());
                publishSignalPath(false);
            }
        }

        // 3. Preload next track for gapless when within 5 seconds of the end
        const qint64 durMs = m_durationMs.load(std::memory_order_acquire);
        const qint64 curPosMs = m_decoder->currentPositionMs();
        if (durMs > 0 && (durMs - curPosMs) < 5000 && !m_nextPreloadAttempted && !m_nextTrackFilePath.isEmpty()) {
            tryPreloadNextTrack();
        }

        // 4. Decode and output one chunk
        const int ch = m_activeChannels;
        size_t framesRead = 0;

        if (m_useBitExactInt32) {
            s32Buf.resize(kChunkFrames * static_cast<size_t>(ch));
            framesRead = m_decoder->readFramesS32(s32Buf.data(), kChunkFrames);

            // Sample-accurate gapless top-up if EOF hit mid-chunk and next track has same format
            if (framesRead < kChunkFrames && m_decoder->isEof() && m_nextDecoder &&
                m_nextDecoder->outputSampleRate() == m_activeSampleRate &&
                m_nextDecoder->outputChannels() == m_activeChannels) {
                if (performGaplessSwap()) {
                    const size_t extra = m_decoder->readFramesS32(
                        s32Buf.data() + framesRead * static_cast<size_t>(ch),
                        kChunkFrames - framesRead);
                    framesRead += extra;
                }
            }

            if (framesRead > 0) {
                if (!m_output->writeS32(s32Buf.data(), framesRead, m_abortWait)) {
                    if (!m_abortWait.load(std::memory_order_acquire)) {
                        m_positionMs.store(m_decoder->currentPositionMs(), std::memory_order_release);
                        closeOutput(true);
                        setState(QMediaPlayer::PausedState);
                        publishSignalPath(true);
                        QMetaObject::invokeMethod(this, [this]() {
                            emit errorOccurred(QStringLiteral("Se perdió la salida de audio del DAC. Presiona Play para reconectar."));
                        }, Qt::QueuedConnection);
                    }
                    continue;
                }

                // Feed visualizer (read-only tap, never modifies bit-exact integer samples)
                const auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastVisEmit).count() >= 33) {
                    lastVisEmit = now;
                    QVector<float> mono;
                    mono.reserve(static_cast<int>(framesRead));
                    constexpr float kInvS32 = 1.0f / 2147483648.0f;
                    for (size_t i = 0; i < framesRead; ++i) {
                        float sum = 0.0f;
                        for (int c = 0; c < ch; ++c) {
                            sum += static_cast<float>(s32Buf[i * static_cast<size_t>(ch) + static_cast<size_t>(c)]) * kInvS32;
                        }
                        mono.append(sum / static_cast<float>(ch));
                    }
                    const int sr = m_activeSampleRate;
                    QMetaObject::invokeMethod(this, [this, mono, sr]() {
                        emit audioSamplesReady(mono, sr);
                    }, Qt::QueuedConnection);
                }
            }
        } else {
            floatBuf.resize(kChunkFrames * static_cast<size_t>(ch));
            framesRead = m_decoder->readFramesFloat(floatBuf.data(), kChunkFrames);

            if (framesRead < kChunkFrames && m_decoder->isEof() && m_nextDecoder &&
                m_nextDecoder->outputSampleRate() == m_activeSampleRate &&
                m_nextDecoder->outputChannels() == m_activeChannels) {
                if (performGaplessSwap()) {
                    const size_t extra = m_decoder->readFramesFloat(
                        floatBuf.data() + framesRead * static_cast<size_t>(ch),
                        kChunkFrames - framesRead);
                    framesRead += extra;
                }
            }

            if (framesRead > 0) {
                m_dsp.processInterleavedFloat(floatBuf.data(), framesRead);

                if (!m_output->writeFloat(floatBuf.data(), framesRead, m_abortWait)) {
                    if (!m_abortWait.load(std::memory_order_acquire)) {
                        m_positionMs.store(m_decoder->currentPositionMs(), std::memory_order_release);
                        closeOutput(true);
                        setState(QMediaPlayer::PausedState);
                        publishSignalPath(true);
                        QMetaObject::invokeMethod(this, [this]() {
                            emit errorOccurred(QStringLiteral("Se perdió la salida de audio del DAC. Presiona Play para reconectar."));
                        }, Qt::QueuedConnection);
                    }
                    continue;
                }

                const auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastVisEmit).count() >= 33) {
                    lastVisEmit = now;
                    QVector<float> mono;
                    mono.reserve(static_cast<int>(framesRead));
                    for (size_t i = 0; i < framesRead; ++i) {
                        float sum = 0.0f;
                        for (int c = 0; c < ch; ++c) {
                            sum += floatBuf[i * static_cast<size_t>(ch) + static_cast<size_t>(c)];
                        }
                        mono.append(sum / static_cast<float>(ch));
                    }
                    const int sr = m_activeSampleRate;
                    QMetaObject::invokeMethod(this, [this, mono, sr]() {
                        emit audioSamplesReady(mono, sr);
                    }, Qt::QueuedConnection);
                }
            }
        }

        // 5. Handle End-of-Track
        if (framesRead == 0 && m_decoder->isEof()) {
            if (performGaplessSwap()) {
                playStartTime = std::chrono::steady_clock::now();
                pendingPostStartHwCheck = true;
                continue;
            }
            if (m_output) {
                m_output->drain(m_abortWait);
            }
            closeOutput();
            m_decoder.reset();
            setState(QMediaPlayer::StoppedState);
            QMetaObject::invokeMethod(this, [this]() {
                emit endOfMedia();
            }, Qt::QueuedConnection);
            continue;
        }

        // 6. Throttled position & post-start kernel DAC verification updates
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPosEmit).count() >= 120) {
            lastPosEmit = now;
            const qint64 pos = m_decoder->currentPositionMs();
            m_positionMs.store(pos, std::memory_order_release);
            QMetaObject::invokeMethod(this, [this, pos]() {
                emit positionChanged(pos);
            }, Qt::QueuedConnection);
        }

        if (pendingPostStartHwCheck &&
            std::chrono::duration_cast<std::chrono::milliseconds>(now - playStartTime).count() >= 350) {
            pendingPostStartHwCheck = false;
            lastHwRefresh = now;
            publishSignalPath(true);
        } else if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastHwRefresh).count() >= 2500) {
            lastHwRefresh = now;
            publishSignalPath(true);
        }
    }
}

} // namespace music
