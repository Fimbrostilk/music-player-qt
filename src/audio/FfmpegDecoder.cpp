#include "audio/FfmpegDecoder.h"

#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
}

namespace music {

namespace {

QString avErrString(int errnum) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(errnum, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

std::optional<double> parseDbTag(const QString &raw) {
    static const QRegularExpression kNumRe(QStringLiteral(R"(([+-]?\d+(?:\.\d+)?))"));
    const auto m = kNumRe.match(raw.trimmed());
    if (!m.hasMatch()) return std::nullopt;
    bool ok = false;
    const double val = m.captured(1).toDouble(&ok);
    if (!ok || !std::isfinite(val)) return std::nullopt;
    return val;
}

void scanDictionaryForReplayGain(AVDictionary *dict, DecodedTrackInfo &info) {
    if (!dict) return;
    AVDictionaryEntry *tag = nullptr;
    while ((tag = av_dict_get(dict, "", tag, AV_DICT_IGNORE_SUFFIX)) != nullptr) {
        const QString key = QString::fromUtf8(tag->key).trimmed().toUpper();
        const QString val = QString::fromUtf8(tag->value).trimmed();
        if (key == QLatin1String("REPLAYGAIN_TRACK_GAIN") && !info.replayGainTrackDb) {
            info.replayGainTrackDb = parseDbTag(val);
        } else if (key == QLatin1String("REPLAYGAIN_ALBUM_GAIN") && !info.replayGainAlbumDb) {
            info.replayGainAlbumDb = parseDbTag(val);
        } else if (key == QLatin1String("REPLAYGAIN_TRACK_PEAK") && !info.replayGainTrackPeak) {
            info.replayGainTrackPeak = parseDbTag(val);
        } else if (key == QLatin1String("REPLAYGAIN_ALBUM_PEAK") && !info.replayGainAlbumPeak) {
            info.replayGainAlbumPeak = parseDbTag(val);
        } else if (key == QLatin1String("R128_TRACK_GAIN") && !info.replayGainTrackDb) {
            if (auto q78 = parseDbTag(val)) {
                // Opus R128 tags are stored in Q7.8 fixed point dB (relative to -23 LUFS -> +5 dB for RG -18 LUFS)
                info.replayGainTrackDb = (*q78 / 256.0) + 5.0;
            }
        } else if (key == QLatin1String("R128_ALBUM_GAIN") && !info.replayGainAlbumDb) {
            if (auto q78 = parseDbTag(val)) {
                info.replayGainAlbumDb = (*q78 / 256.0) + 5.0;
            }
        }
    }
}

} // namespace

FfmpegDecoder::FfmpegDecoder() = default;

FfmpegDecoder::~FfmpegDecoder() {
    close();
}

void FfmpegDecoder::close() {
    if (m_swrCtx) {
        swr_free(&m_swrCtx);
    }
    if (m_frame) {
        av_frame_free(&m_frame);
    }
    if (m_packet) {
        av_packet_free(&m_packet);
    }
    if (m_codecCtx) {
        avcodec_free_context(&m_codecCtx);
    }
    if (m_fmtCtx) {
        avformat_close_input(&m_fmtCtx);
    }
    m_streamIndex = -1;
    m_info = {};
    m_floatBuffer.clear();
    m_floatReadOffset = 0;
    m_s32Buffer.clear();
    m_s32ReadOffset = 0;
    m_packetEof = false;
    m_decoderDrained = false;
    m_eof = false;
    m_framesDelivered = 0;
    m_seekBaseMs = 0;
}

bool FfmpegDecoder::open(const QString &filePath, QString *errorOut) {
    close();

    const QByteArray pathUtf8 = filePath.toUtf8();
    int ret = avformat_open_input(&m_fmtCtx, pathUtf8.constData(), nullptr, nullptr);
    if (ret < 0) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo abrir archivo: %1").arg(avErrString(ret));
        close();
        return false;
    }

    ret = avformat_find_stream_info(m_fmtCtx, nullptr);
    if (ret < 0) {
        if (errorOut) *errorOut = QStringLiteral("Error al analizar streams: %1").arg(avErrString(ret));
        close();
        return false;
    }

    const AVCodec *codec = nullptr;
    m_streamIndex = av_find_best_stream(m_fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (m_streamIndex < 0 || !codec) {
        if (errorOut) *errorOut = QStringLiteral("No se encontró una pista de audio válida.");
        close();
        return false;
    }

    AVStream *stream = m_fmtCtx->streams[m_streamIndex];
    m_codecCtx = avcodec_alloc_context3(codec);
    if (!m_codecCtx) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo reservar contexto de decodificación.");
        close();
        return false;
    }

    ret = avcodec_parameters_to_context(m_codecCtx, stream->codecpar);
    if (ret < 0) {
        if (errorOut) *errorOut = QStringLiteral("Error al leer parámetros del códec: %1").arg(avErrString(ret));
        close();
        return false;
    }

    m_codecCtx->pkt_timebase = stream->time_base;

    ret = avcodec_open2(m_codecCtx, codec, nullptr);
    if (ret < 0) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo iniciar el decodificador (%1): %2")
                                      .arg(QString::fromUtf8(codec->name), avErrString(ret));
        close();
        return false;
    }

    m_frame = av_frame_alloc();
    m_packet = av_packet_alloc();
    if (!m_frame || !m_packet) {
        if (errorOut) *errorOut = QStringLiteral("Sin memoria para buffers de decodificación.");
        close();
        return false;
    }

    m_info.filePath = filePath;
    m_info.codecName = QString::fromUtf8(codec->name).toUpper();
    m_info.sampleRate = m_codecCtx->sample_rate > 0 ? m_codecCtx->sample_rate : 44100;
    m_info.channels = m_codecCtx->ch_layout.nb_channels > 0 ? m_codecCtx->ch_layout.nb_channels : 2;

    int bits = m_codecCtx->bits_per_raw_sample;
    if (bits <= 0) bits = stream->codecpar->bits_per_coded_sample;
    if (bits <= 0) {
        const int bytesPerSample = av_get_bytes_per_sample(m_codecCtx->sample_fmt);
        bits = bytesPerSample > 0 ? bytesPerSample * 8 : 16;
    }
    m_info.bitDepth = bits;

    int64_t br = m_codecCtx->bit_rate;
    if (br <= 0) br = m_fmtCtx->bit_rate;
    m_info.bitrateKbps = br > 0 ? static_cast<int>(br / 1000) : 0;

    if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0) {
        m_info.durationMs = av_rescale_q(stream->duration, stream->time_base, AVRational{1, 1000});
    } else if (m_fmtCtx->duration != AV_NOPTS_VALUE && m_fmtCtx->duration > 0) {
        m_info.durationMs = (m_fmtCtx->duration * 1000) / AV_TIME_BASE;
    } else {
        m_info.durationMs = 0;
    }

    readReplayGainTags();
    return true;
}

void FfmpegDecoder::readReplayGainTags() {
    if (!m_fmtCtx) return;
    scanDictionaryForReplayGain(m_fmtCtx->metadata, m_info);
    if (m_streamIndex >= 0 && m_streamIndex < static_cast<int>(m_fmtCtx->nb_streams)) {
        scanDictionaryForReplayGain(m_fmtCtx->streams[m_streamIndex]->metadata, m_info);
    }
}

bool FfmpegDecoder::configureOutput(int targetSampleRate,
                                    int targetChannels,
                                    OutputFormat format,
                                    ResamplerQuality quality,
                                    QString *errorOut) {
    if (!isOpen()) {
        if (errorOut) *errorOut = QStringLiteral("Decodificador no abierto.");
        return false;
    }

    if (m_swrCtx) {
        swr_free(&m_swrCtx);
    }

    m_outSampleRate = targetSampleRate > 0 ? targetSampleRate : m_info.sampleRate;
    m_outChannels = std::clamp(targetChannels > 0 ? targetChannels : m_info.channels, 1, 8);
    m_outFormat = format;
    m_resamplerQuality = quality;

    AVChannelLayout inLayout{};
    if (m_codecCtx->ch_layout.nb_channels > 0) {
        av_channel_layout_copy(&inLayout, &m_codecCtx->ch_layout);
    } else {
        av_channel_layout_default(&inLayout, m_info.channels);
    }

    AVChannelLayout outLayout{};
    av_channel_layout_default(&outLayout, m_outChannels);

    const AVSampleFormat outAvFmt = (format == OutputFormat::Int32) ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_FLT;

    int ret = swr_alloc_set_opts2(&m_swrCtx,
                                  &outLayout,
                                  outAvFmt,
                                  m_outSampleRate,
                                  &inLayout,
                                  m_codecCtx->sample_fmt,
                                  m_codecCtx->sample_rate,
                                  0,
                                  nullptr);
    av_channel_layout_uninit(&inLayout);
    av_channel_layout_uninit(&outLayout);

    if (ret < 0 || !m_swrCtx) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo crear SwrContext: %1").arg(avErrString(ret));
        return false;
    }

    const bool resampling = (m_outSampleRate != m_codecCtx->sample_rate);
    if (resampling) {
        if (quality == ResamplerQuality::SoXrVhq) {
            if (av_opt_set_int(m_swrCtx, "resampler", SWR_ENGINE_SOXR, 0) == 0) {
                av_opt_set_int(m_swrCtx, "precision", 28, 0);
                m_resamplerLabel = QStringLiteral("SoXR VHQ (28-bit)");
            } else {
                // Fallback if FFmpeg was built without libsoxr
                av_opt_set_int(m_swrCtx, "filter_size", 64, 0);
                av_opt_set_int(m_swrCtx, "phase_shift", 12, 0);
                av_opt_set_double(m_swrCtx, "cutoff", 0.98, 0);
                m_resamplerLabel = QStringLiteral("FFmpeg SWR Alta");
            }
        } else if (quality == ResamplerQuality::High) {
            av_opt_set_int(m_swrCtx, "filter_size", 64, 0);
            av_opt_set_int(m_swrCtx, "phase_shift", 12, 0);
            av_opt_set_double(m_swrCtx, "cutoff", 0.98, 0);
            m_resamplerLabel = QStringLiteral("FFmpeg SWR Alta");
        } else {
            av_opt_set_int(m_swrCtx, "filter_size", 16, 0);
            av_opt_set_int(m_swrCtx, "linear_interp", 1, 0);
            m_resamplerLabel = QStringLiteral("FFmpeg SWR Rápida");
        }
    } else {
        // Same sample rate: pure format packing (no sample rate conversion)
        m_resamplerLabel = QStringLiteral("Ninguno (frecuencia nativa)");
    }

    ret = swr_init(m_swrCtx);
    if (ret < 0) {
        if (errorOut) *errorOut = QStringLiteral("No se pudo inicializar SwrContext: %1").arg(avErrString(ret));
        swr_free(&m_swrCtx);
        return false;
    }

    m_floatBuffer.clear();
    m_floatReadOffset = 0;
    m_s32Buffer.clear();
    m_s32ReadOffset = 0;
    return true;
}

void FfmpegDecoder::convertFrameToOutput(const AVFrame *frame) {
    if (!m_swrCtx || !frame || frame->nb_samples <= 0) return;

    const int64_t delay = swr_get_delay(m_swrCtx, m_codecCtx->sample_rate);
    const int maxOutSamples = static_cast<int>(
        av_rescale_rnd(delay + frame->nb_samples, m_outSampleRate, m_codecCtx->sample_rate, AV_ROUND_UP));
    if (maxOutSamples <= 0) return;

    if (m_outFormat == OutputFormat::Float32) {
        const size_t oldSize = m_floatBuffer.size();
        m_floatBuffer.resize(oldSize + static_cast<size_t>(maxOutSamples) * static_cast<size_t>(m_outChannels));
        uint8_t *outPlanes[1] = {reinterpret_cast<uint8_t *>(m_floatBuffer.data() + oldSize)};
        const int converted = swr_convert(m_swrCtx,
                                          outPlanes,
                                          maxOutSamples,
                                          const_cast<const uint8_t **>(frame->extended_data),
                                          frame->nb_samples);
        if (converted > 0) {
            m_floatBuffer.resize(oldSize + static_cast<size_t>(converted) * static_cast<size_t>(m_outChannels));
        } else {
            m_floatBuffer.resize(oldSize);
        }
    } else {
        const size_t oldSize = m_s32Buffer.size();
        m_s32Buffer.resize(oldSize + static_cast<size_t>(maxOutSamples) * static_cast<size_t>(m_outChannels));
        uint8_t *outPlanes[1] = {reinterpret_cast<uint8_t *>(m_s32Buffer.data() + oldSize)};
        const int converted = swr_convert(m_swrCtx,
                                          outPlanes,
                                          maxOutSamples,
                                          const_cast<const uint8_t **>(frame->extended_data),
                                          frame->nb_samples);
        if (converted > 0) {
            m_s32Buffer.resize(oldSize + static_cast<size_t>(converted) * static_cast<size_t>(m_outChannels));
        } else {
            m_s32Buffer.resize(oldSize);
        }
    }
}

void FfmpegDecoder::flushResampler() {
    if (!m_swrCtx) return;
    const int buffered = swr_get_out_samples(m_swrCtx, 0);
    if (buffered <= 0) return;

    if (m_outFormat == OutputFormat::Float32) {
        const size_t oldSize = m_floatBuffer.size();
        m_floatBuffer.resize(oldSize + static_cast<size_t>(buffered) * static_cast<size_t>(m_outChannels));
        uint8_t *outPlanes[1] = {reinterpret_cast<uint8_t *>(m_floatBuffer.data() + oldSize)};
        const int converted = swr_convert(m_swrCtx, outPlanes, buffered, nullptr, 0);
        if (converted > 0) {
            m_floatBuffer.resize(oldSize + static_cast<size_t>(converted) * static_cast<size_t>(m_outChannels));
        } else {
            m_floatBuffer.resize(oldSize);
        }
    } else {
        const size_t oldSize = m_s32Buffer.size();
        m_s32Buffer.resize(oldSize + static_cast<size_t>(buffered) * static_cast<size_t>(m_outChannels));
        uint8_t *outPlanes[1] = {reinterpret_cast<uint8_t *>(m_s32Buffer.data() + oldSize)};
        const int converted = swr_convert(m_swrCtx, outPlanes, buffered, nullptr, 0);
        if (converted > 0) {
            m_s32Buffer.resize(oldSize + static_cast<size_t>(converted) * static_cast<size_t>(m_outChannels));
        } else {
            m_s32Buffer.resize(oldSize);
        }
    }
}

bool FfmpegDecoder::decodeMoreFrames() {
    if (!isOpen() || !m_swrCtx || m_decoderDrained) return false;

    while (true) {
        int ret = avcodec_receive_frame(m_codecCtx, m_frame);
        if (ret == 0) {
            convertFrameToOutput(m_frame);
            av_frame_unref(m_frame);
            return true;
        }
        if (ret == AVERROR_EOF) {
            flushResampler();
            m_decoderDrained = true;
            return false;
        }
        if (ret != AVERROR(EAGAIN)) {
            m_decoderDrained = true;
            return false;
        }

        if (m_packetEof) {
            avcodec_send_packet(m_codecCtx, nullptr);
            continue;
        }

        bool sent = false;
        while (!sent) {
            ret = av_read_frame(m_fmtCtx, m_packet);
            if (ret == AVERROR_EOF) {
                m_packetEof = true;
                avcodec_send_packet(m_codecCtx, nullptr);
                sent = true;
            } else if (ret < 0) {
                m_packetEof = true;
                avcodec_send_packet(m_codecCtx, nullptr);
                sent = true;
            } else {
                if (m_packet->stream_index == m_streamIndex) {
                    avcodec_send_packet(m_codecCtx, m_packet);
                    sent = true;
                }
                av_packet_unref(m_packet);
            }
        }
    }
}

size_t FfmpegDecoder::readFramesFloat(float *dest, size_t maxFrames) {
    if (!dest || maxFrames == 0 || m_outFormat != OutputFormat::Float32) return 0;

    const size_t ch = static_cast<size_t>(m_outChannels);
    const size_t neededSamples = maxFrames * ch;

    while ((m_floatBuffer.size() - m_floatReadOffset) < neededSamples && !m_decoderDrained) {
        if (!decodeMoreFrames()) break;
    }

    const size_t availSamples = m_floatBuffer.size() - m_floatReadOffset;
    const size_t copyFrames = std::min(maxFrames, availSamples / ch);
    if (copyFrames > 0) {
        const size_t copySamples = copyFrames * ch;
        std::memcpy(dest, m_floatBuffer.data() + m_floatReadOffset, copySamples * sizeof(float));
        m_floatReadOffset += copySamples;
        m_framesDelivered += static_cast<int64_t>(copyFrames);

        if (m_floatReadOffset == m_floatBuffer.size()) {
            m_floatBuffer.clear();
            m_floatReadOffset = 0;
        } else if (m_floatReadOffset > 65536) {
            m_floatBuffer.erase(m_floatBuffer.begin(),
                                m_floatBuffer.begin() + static_cast<std::ptrdiff_t>(m_floatReadOffset));
            m_floatReadOffset = 0;
        }
    }

    if (copyFrames == 0 && m_decoderDrained) {
        m_eof = true;
    }
    return copyFrames;
}

size_t FfmpegDecoder::readFramesS32(int32_t *dest, size_t maxFrames) {
    if (!dest || maxFrames == 0 || m_outFormat != OutputFormat::Int32) return 0;

    const size_t ch = static_cast<size_t>(m_outChannels);
    const size_t neededSamples = maxFrames * ch;

    while ((m_s32Buffer.size() - m_s32ReadOffset) < neededSamples && !m_decoderDrained) {
        if (!decodeMoreFrames()) break;
    }

    const size_t availSamples = m_s32Buffer.size() - m_s32ReadOffset;
    const size_t copyFrames = std::min(maxFrames, availSamples / ch);
    if (copyFrames > 0) {
        const size_t copySamples = copyFrames * ch;
        std::memcpy(dest, m_s32Buffer.data() + m_s32ReadOffset, copySamples * sizeof(int32_t));
        m_s32ReadOffset += copySamples;
        m_framesDelivered += static_cast<int64_t>(copyFrames);

        if (m_s32ReadOffset == m_s32Buffer.size()) {
            m_s32Buffer.clear();
            m_s32ReadOffset = 0;
        } else if (m_s32ReadOffset > 65536) {
            m_s32Buffer.erase(m_s32Buffer.begin(),
                              m_s32Buffer.begin() + static_cast<std::ptrdiff_t>(m_s32ReadOffset));
            m_s32ReadOffset = 0;
        }
    }

    if (copyFrames == 0 && m_decoderDrained) {
        m_eof = true;
    }
    return copyFrames;
}

bool FfmpegDecoder::seekMs(qint64 positionMs) {
    if (!isOpen() || m_streamIndex < 0) return false;
    positionMs = std::max<qint64>(0, positionMs);

    AVStream *stream = m_fmtCtx->streams[m_streamIndex];
    const int64_t targetTs = av_rescale_q(positionMs, AVRational{1, 1000}, stream->time_base);

    const int ret = av_seek_frame(m_fmtCtx, m_streamIndex, targetTs, AVSEEK_FLAG_BACKWARD);
    if (ret < 0) return false;

    avcodec_flush_buffers(m_codecCtx);
    m_floatBuffer.clear();
    m_floatReadOffset = 0;
    m_s32Buffer.clear();
    m_s32ReadOffset = 0;
    m_packetEof = false;
    m_decoderDrained = false;
    m_eof = false;
    m_seekBaseMs = positionMs;
    m_framesDelivered = 0;

    // Re-init SwrContext to flush internal resampler delay line cleanly
    if (m_swrCtx) {
        swr_init(m_swrCtx);
    }
    return true;
}

qint64 FfmpegDecoder::currentPositionMs() const {
    if (m_outSampleRate <= 0) return m_seekBaseMs;
    const qint64 deltaMs = (m_framesDelivered * 1000) / m_outSampleRate;
    return m_seekBaseMs + deltaMs;
}

double FfmpegDecoder::computeReplayGainDb(ReplayGainMode mode, double preampDb) const {
    if (mode == ReplayGainMode::Off) return 0.0;

    std::optional<double> gain;
    std::optional<double> peak;

    if (mode == ReplayGainMode::Album) {
        gain = m_info.replayGainAlbumDb ? m_info.replayGainAlbumDb : m_info.replayGainTrackDb;
        peak = m_info.replayGainAlbumPeak ? m_info.replayGainAlbumPeak : m_info.replayGainTrackPeak;
    } else {
        gain = m_info.replayGainTrackDb ? m_info.replayGainTrackDb : m_info.replayGainAlbumDb;
        peak = m_info.replayGainTrackPeak ? m_info.replayGainTrackPeak : m_info.replayGainAlbumPeak;
    }

    if (!gain) return 0.0;

    double totalDb = *gain + preampDb;
    // Prevent clipping using peak metadata if present
    if (peak && *peak > 0.0) {
        const double maxSafeDb = -20.0 * std::log10(*peak);
        if (totalDb > maxSafeDb) {
            totalDb = maxSafeDb;
        }
    }
    return std::clamp(totalDb, -24.0, 12.0);
}

} // namespace music
