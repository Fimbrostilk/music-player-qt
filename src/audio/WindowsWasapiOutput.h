#pragma once

#include "audio/AudioOutputSink.h"

#include <QString>
#include <atomic>
#include <cstdint>
#include <vector>

struct IMMDevice;
struct IAudioClient;
struct IAudioRenderClient;
using HANDLE = void *;

namespace music {

// Native Windows Core Audio (WASAPI) output sink supporting both:
//  - Shared mode (AUDCLNT_SHAREMODE_SHARED): plays alongside system audio with Float32 + SoXR + 64-bit DSP
//  - Exclusive mode (AUDCLNT_SHAREMODE_EXCLUSIVE): direct bit-exact integer PCM to DAC (Bit-Perfect)
// Features event-driven Pro Audio MMCSS scheduling with automatic timer-driven fallback.
class WasapiOutput final : public AudioOutputSink {
public:
    WasapiOutput() = default;
    ~WasapiOutput() override;

    bool open(const QString &deviceId,
              bool exclusive,
              int requestedRate,
              int requestedChannels,
              QString *errorOut = nullptr);

    int negotiatedSampleRate() const override { return m_sampleRate; }
    int negotiatedChannels() const override { return m_channels; }
    QString formatLabel() const override { return m_formatLabel; }
    QString deviceLabel() const override { return m_deviceLabel; }
    int bufferFrames() const override { return static_cast<int>(m_bufferFrames); }
    int periodFrames() const override { return static_cast<int>(m_periodFrames); }
    bool isExclusiveHardware() const override { return m_exclusive; }
    bool wasDeviceInvalidated() const override { return m_deviceInvalidated.load(std::memory_order_acquire); }

    bool writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) override;
    bool writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) override;

    void setPaused(bool paused) override;
    void flush() override;
    void drain(const std::atomic<bool> &abortFlag) override;
    void close() override;

private:
    enum class PcmPacking {
        Float32,
        Int32,      // S32_LE (32-bit valid in 32-bit container)
        Int24In32,  // S24_IN_32 (24-bit MSB-aligned in 32-bit container)
        Int24Packed,// S24_3LE (packed 3-byte 24-bit)
        Int16       // S16_LE
    };

    bool openShared(IMMDevice *dev, QString *errorOut);
    bool openExclusive(IMMDevice *dev, int requestedRate, int requestedChannels, QString *errorOut);
    bool writeEncodedBytes(const uint8_t *srcBytes, size_t frames, const std::atomic<bool> &abortFlag);

    IMMDevice *m_device = nullptr;
    IAudioClient *m_client = nullptr;
    IAudioRenderClient *m_renderClient = nullptr;
    HANDLE m_eventHandle = nullptr;
    HANDLE m_mmcssHandle = nullptr;
    bool m_comInitialized = false;

    bool m_exclusive = false;
    bool m_eventDriven = false;
    bool m_started = false;
    PcmPacking m_packing = PcmPacking::Float32;
    int m_sampleRate = 48000;
    int m_channels = 2;
    size_t m_bytesPerFrame = 8;
    uint32_t m_bufferFrames = 0;
    uint32_t m_periodFrames = 0;

    QString m_deviceLabel;
    QString m_formatLabel;
    std::atomic<bool> m_deviceInvalidated{false};
    std::vector<int32_t> m_s32Scratch;
    std::vector<float> m_floatScratch;
    std::vector<uint8_t> m_packBuf;
    std::vector<uint8_t> m_exclusivePendingBytes;
    size_t m_exclusivePendingOffset = 0;
};

} // namespace music
