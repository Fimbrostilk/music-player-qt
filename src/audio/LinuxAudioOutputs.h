#pragma once

#include "audio/AudioOutputSink.h"

#include <QString>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

struct pw_thread_loop;
struct pw_stream;
struct _snd_pcm;
using snd_pcm_t = _snd_pcm;

namespace music {

// FreeDesktop Audio Device Reservation (org.freedesktop.ReserveDevice1.Audio<N>)
// Coordinates exclusive ALSA access cleanly with WirePlumber / PipeWire / PulseAudio.
class AlsaCardReservation {
public:
    AlsaCardReservation();
    ~AlsaCardReservation();

    int cardIndex() const { return m_active ? m_cardIndex : -1; }
    bool isActiveFor(int cardIndex) const { return m_active && m_cardIndex == cardIndex; }

    void acquire(int cardIndex, const QString &matchingPipeWireSink);
    void nudgeRelease();
    void release();

private:
#ifdef HAVE_MPRIS
    bool acquireDbusReservation(int cardIndex);
#endif

    QString m_dbusConnName;
    QString m_dbusServiceName;
    QString m_pipewireSinkHint;
    QString m_suspendedPipeWireSink;
    int m_cardIndex = -1;
    bool m_dbusReserved = false;
    bool m_active = false;
};

// PipeWire Native Output (libpipewire-0.3) with dynamic PW_KEY_NODE_RATE & PW_KEY_TARGET_OBJECT
class PipeWireOutput final : public AudioOutputSink {
public:
    PipeWireOutput();
    ~PipeWireOutput() override;

    bool open(int sampleRate,
              int channels,
              bool useS32,
              const QString &targetNodeName,
              QString *errorOut = nullptr);

    int negotiatedSampleRate() const override { return m_sampleRate; }
    int negotiatedChannels() const override { return m_channels; }
    QString formatLabel() const override;
    QString deviceLabel() const override { return m_deviceLabel; }

    bool writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) override;
    bool writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) override;

    void setPaused(bool paused) override;
    void flush() override;
    void drain(const std::atomic<bool> &abortFlag) override;
    void close() override;

private:
    class ByteRingBuffer;
    static void onProcessStatic(void *userdata);
    void onProcess();

    pw_thread_loop *m_loop = nullptr;
    pw_stream *m_stream = nullptr;
    void *m_streamEvents = nullptr;
    std::unique_ptr<ByteRingBuffer> m_ring;
    int m_sampleRate = 48000;
    int m_channels = 2;
    size_t m_stride = 8;
    bool m_useS32 = false;
    QString m_deviceLabel;
    std::atomic<bool> m_paused{false};
};

// ALSA Direct Exclusive Output (hw:X,Y via libasound)
class AlsaDirectOutput final : public AudioOutputSink {
public:
    AlsaDirectOutput() = default;
    ~AlsaDirectOutput() override { close(); }

    bool open(const QString &hwId,
              AlsaCardReservation *reservation,
              int requestedRate,
              int requestedChannels,
              QString *errorOut = nullptr);

    int negotiatedSampleRate() const override { return m_sampleRate; }
    int negotiatedChannels() const override { return m_channels; }
    QString formatLabel() const override;
    QString deviceLabel() const override { return m_hwId; }
    bool isExclusiveHardware() const override { return true; }

    bool writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) override;
    bool writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) override;

    void setPaused(bool paused) override;
    void flush() override;
    void drain(const std::atomic<bool> &abortFlag) override;
    void close() override;

private:
    snd_pcm_t *m_pcm = nullptr;
    int m_alsaFormat = 0;
    int m_sampleRate = 44100;
    int m_channels = 2;
    QString m_hwId;
    std::vector<int32_t> m_s32Scratch;
    std::vector<uint8_t> m_packBuf;
};

} // namespace music
