#pragma once

#include "audio/AudioConfig.h"

#include <QMap>
#include <QString>
#include <array>
#include <cstddef>

namespace music {

class AudioDsp {
public:
    AudioDsp();

    void configure(int sampleRate, int channels);
    void setEqualizer(const EqualizerSettings &eq);
    void setReplayGainDb(double gainDb);
    void setSoftwareVolume(double linearVolume); // 0.0 .. 1.0
    void setBypassAll(bool bypass);              // true in Bit-Perfect mode
    void resetState();

    bool isProcessingActive() const;
    bool isEqActive() const;
    bool isSoftwareVolumeActive() const;

    // Processes interleaved float32 PCM samples in-place (frameCount * channels samples)
    void processInterleavedFloat(float *samples, size_t frameCount);

    static QMap<QString, std::array<double, 10>> eqPresets();

private:
    struct Biquad {
        double b0 = 1.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
        // Direct Form II Transposed state per channel (up to 8 channels)
        std::array<double, 8> z1{};
        std::array<double, 8> z2{};
        bool active = false;

        void reset() {
            z1.fill(0.0);
            z2.fill(0.0);
        }

        inline double processSample(double x, int ch) {
            const double y = b0 * x + z1[ch];
            z1[ch] = b1 * x - a1 * y + z2[ch];
            z2[ch] = b2 * x - a2 * y;
            return y;
        }
    };

    void rebuildFilters();

    int m_sampleRate = 48000;
    int m_channels = 2;
    EqualizerSettings m_eq;
    double m_replayGainDb = 0.0;
    double m_softwareVolume = 1.0;
    bool m_bypassAll = false;

    double m_combinedGain = 1.0;
    std::array<Biquad, 10> m_bands;
};

} // namespace music
