#pragma once

#include <QString>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace music {

// Platform-neutral audio output sink interface implemented by:
//  - Linux: PipeWireOutput, AlsaDirectOutput
//  - Windows: WasapiOutput (Shared & Exclusive)
class AudioOutputSink {
public:
    virtual ~AudioOutputSink() = default;

    virtual int negotiatedSampleRate() const = 0;
    virtual int negotiatedChannels() const = 0;
    virtual QString formatLabel() const = 0;
    virtual QString deviceLabel() const = 0;

    // Optional live hardware / stream timing telemetry for Signal Path
    virtual int bufferFrames() const { return 0; }
    virtual int periodFrames() const { return 0; }
    virtual bool isExclusiveHardware() const { return false; }
    virtual bool wasDeviceInvalidated() const { return false; }

    virtual bool writeFloat(const float *samples, size_t frames, const std::atomic<bool> &abortFlag) = 0;
    virtual bool writeS32(const int32_t *samples, size_t frames, const std::atomic<bool> &abortFlag) = 0;

    virtual void setPaused(bool paused) = 0;
    virtual void flush() = 0;
    virtual void drain(const std::atomic<bool> &abortFlag) = 0;
    virtual void close() = 0;
};

} // namespace music
