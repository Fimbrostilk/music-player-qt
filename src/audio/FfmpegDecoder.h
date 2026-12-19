#pragma once

#include "audio/AudioConfig.h"

#include <QString>
#include <cstdint>
#include <optional>
#include <vector>

struct AVFormatContext;
struct AVCodecContext;
struct SwrContext;
struct AVFrame;
struct AVPacket;

namespace music {

struct DecodedTrackInfo {
    QString filePath;
    QString codecName;
    int sampleRate = 0;
    int channels = 0;
    int bitDepth = 0;
    int bitrateKbps = 0;
    qint64 durationMs = 0;

    std::optional<double> replayGainTrackDb;
    std::optional<double> replayGainAlbumDb;
    std::optional<double> replayGainTrackPeak;
    std::optional<double> replayGainAlbumPeak;
};

class FfmpegDecoder {
public:
    enum class OutputFormat {
        Float32,
        Int32
    };

    FfmpegDecoder();
    ~FfmpegDecoder();

    FfmpegDecoder(const FfmpegDecoder &) = delete;
    FfmpegDecoder &operator=(const FfmpegDecoder &) = delete;

    bool open(const QString &filePath, QString *errorOut = nullptr);
    void close();
    bool isOpen() const { return m_fmtCtx != nullptr && m_codecCtx != nullptr; }

    const DecodedTrackInfo &info() const { return m_info; }

    bool configureOutput(int targetSampleRate,
                         int targetChannels,
                         OutputFormat format,
                         ResamplerQuality quality,
                         QString *errorOut = nullptr);

    int outputSampleRate() const { return m_outSampleRate; }
    int outputChannels() const { return m_outChannels; }
    OutputFormat outputFormat() const { return m_outFormat; }
    bool isResampling() const { return m_outSampleRate > 0 && m_info.sampleRate > 0 && m_outSampleRate != m_info.sampleRate; }
    QString resamplerLabel() const { return m_resamplerLabel; }

    // Reads up to maxFrames interleaved frames. Returns frames read (0 on EOF or error).
    size_t readFramesFloat(float *dest, size_t maxFrames);
    size_t readFramesS32(int32_t *dest, size_t maxFrames);

    bool seekMs(qint64 positionMs);
    bool isEof() const { return m_eof; }
    qint64 currentPositionMs() const;

    // Computes effective ReplayGain in dB (with peak protection) for the given mode.
    double computeReplayGainDb(ReplayGainMode mode, double preampDb) const;

private:
    bool decodeMoreFrames();
    void convertFrameToOutput(const AVFrame *frame);
    void flushResampler();
    void readReplayGainTags();

    AVFormatContext *m_fmtCtx = nullptr;
    AVCodecContext *m_codecCtx = nullptr;
    SwrContext *m_swrCtx = nullptr;
    AVFrame *m_frame = nullptr;
    AVPacket *m_packet = nullptr;

    int m_streamIndex = -1;
    DecodedTrackInfo m_info;

    int m_outSampleRate = 0;
    int m_outChannels = 2;
    OutputFormat m_outFormat = OutputFormat::Float32;
    ResamplerQuality m_resamplerQuality = ResamplerQuality::SoXrVhq;
    QString m_resamplerLabel;

    // Interleaved residual queues (elements = frames * m_outChannels)
    std::vector<float> m_floatBuffer;
    size_t m_floatReadOffset = 0;
    std::vector<int32_t> m_s32Buffer;
    size_t m_s32ReadOffset = 0;

    bool m_packetEof = false;
    bool m_decoderDrained = false;
    bool m_eof = false;
    int64_t m_framesDelivered = 0;
    qint64 m_seekBaseMs = 0;
};

} // namespace music
