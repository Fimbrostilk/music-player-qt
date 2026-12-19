#include "audio/AudioDsp.h"

#include <algorithm>
#include <cmath>

namespace music {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

AudioDsp::AudioDsp() {
    rebuildFilters();
}

void AudioDsp::configure(int sampleRate, int channels) {
    const int sr = std::max(8000, sampleRate);
    const int ch = std::clamp(channels, 1, 8);
    if (sr != m_sampleRate || ch != m_channels) {
        m_sampleRate = sr;
        m_channels = ch;
        rebuildFilters();
        resetState();
    }
}

void AudioDsp::setEqualizer(const EqualizerSettings &eq) {
    m_eq = eq;
    rebuildFilters();
}

void AudioDsp::setReplayGainDb(double gainDb) {
    m_replayGainDb = std::clamp(gainDb, -24.0, 24.0);
    rebuildFilters();
}

void AudioDsp::setSoftwareVolume(double linearVolume) {
    m_softwareVolume = std::clamp(linearVolume, 0.0, 1.0);
    rebuildFilters();
}

void AudioDsp::setBypassAll(bool bypass) {
    m_bypassAll = bypass;
    rebuildFilters();
}

void AudioDsp::resetState() {
    for (auto &band : m_bands) {
        band.reset();
    }
}

bool AudioDsp::isEqActive() const {
    if (m_bypassAll || !m_eq.enabled) return false;
    if (std::abs(m_eq.preampDb) > 0.05) return true;
    for (double g : m_eq.bandGainsDb) {
        if (std::abs(g) > 0.05) return true;
    }
    return false;
}

bool AudioDsp::isSoftwareVolumeActive() const {
    return !m_bypassAll && std::abs(m_softwareVolume - 1.0) > 1e-4;
}

bool AudioDsp::isProcessingActive() const {
    if (m_bypassAll) return false;
    return isEqActive() || std::abs(m_replayGainDb) > 0.05 || isSoftwareVolumeActive();
}

void AudioDsp::rebuildFilters() {
    const double totalDb = (m_eq.enabled ? m_eq.preampDb : 0.0) + m_replayGainDb;
    const double dbGain = std::pow(10.0, totalDb / 20.0);
    m_combinedGain = m_bypassAll ? 1.0 : (dbGain * m_softwareVolume);

    constexpr double Q = 1.41421356237; // 1-octave peaking filter
    const double nyquistLimit = m_sampleRate * 0.45;

    for (size_t i = 0; i < m_bands.size(); ++i) {
        auto &b = m_bands[i];
        const double gainDb = m_eq.enabled ? std::clamp(m_eq.bandGainsDb[i], -15.0, 15.0) : 0.0;
        const double freq = EqualizerSettings::kBandFrequencies[i];

        if (m_bypassAll || !m_eq.enabled || std::abs(gainDb) < 0.05 || freq >= nyquistLimit) {
            b.active = false;
            b.b0 = 1.0;
            b.b1 = 0.0;
            b.b2 = 0.0;
            b.a1 = 0.0;
            b.a2 = 0.0;
            continue;
        }

        // Robert Bristow-Johnson Audio EQ Cookbook peaking EQ
        const double A = std::pow(10.0, gainDb / 40.0);
        const double w0 = 2.0 * kPi * freq / static_cast<double>(m_sampleRate);
        const double cosW0 = std::cos(w0);
        const double sinW0 = std::sin(w0);
        const double alpha = sinW0 / (2.0 * Q);

        const double a0 = 1.0 + alpha / A;
        b.b0 = (1.0 + alpha * A) / a0;
        b.b1 = (-2.0 * cosW0) / a0;
        b.b2 = (1.0 - alpha * A) / a0;
        b.a1 = (-2.0 * cosW0) / a0;
        b.a2 = (1.0 - alpha / A) / a0;
        b.active = true;
    }
}

void AudioDsp::processInterleavedFloat(float *samples, size_t frameCount) {
    if (!samples || frameCount == 0 || m_bypassAll) {
        return;
    }

    const bool anyBand = isEqActive();
    const bool applyGain = std::abs(m_combinedGain - 1.0) > 1e-5;
    if (!anyBand && !applyGain) {
        return;
    }

    const int chCount = m_channels;
    for (size_t f = 0; f < frameCount; ++f) {
        for (int ch = 0; ch < chCount; ++ch) {
            const size_t idx = f * static_cast<size_t>(chCount) + static_cast<size_t>(ch);
            double x = static_cast<double>(samples[idx]) * m_combinedGain;

            if (anyBand) {
                for (auto &band : m_bands) {
                    if (band.active) {
                        x = band.processSample(x, ch);
                    }
                }
            }

            // Transparent soft limiter only above 0.985 to prevent harsh digital clipping
            if (x > 0.985) {
                x = 0.985 + 0.015 * std::tanh((x - 0.985) / 0.015);
            } else if (x < -0.985) {
                x = -0.985 + 0.015 * std::tanh((x + 0.985) / 0.015);
            }
            samples[idx] = static_cast<float>(x);
        }
    }
}

QMap<QString, std::array<double, 10>> AudioDsp::eqPresets() {
    return {
        {QStringLiteral("Plano (Flat)"),       { 0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0}},
        {QStringLiteral("Hi-Fi (V-Shape)"),    { 3.5,  2.5,  1.0,  0.0, -1.0, -0.5,  1.0,  2.5,  3.5,  3.0}},
        {QStringLiteral("Bajos profundos"),    { 5.5,  4.5,  3.0,  1.0,  0.0,  0.0,  0.0,  0.5,  1.0,  1.0}},
        {QStringLiteral("Rock"),               { 4.0,  3.0,  1.5, -0.5, -1.5,  0.5,  2.5,  3.5,  3.5,  2.5}},
        {QStringLiteral("Pop"),                {-1.0,  1.5,  3.0,  3.5,  1.5,  0.0, -1.0, -1.0,  1.0,  1.5}},
        {QStringLiteral("Clásica"),            { 0.0,  0.0,  0.0,  0.0,  0.0,  0.0, -1.5, -1.5, -1.5, -2.5}},
        {QStringLiteral("Jazz"),               { 2.5,  2.0,  1.0,  1.5, -1.0, -1.0,  0.0,  1.5,  2.5,  3.0}},
        {QStringLiteral("Acústico"),           { 2.0,  1.5,  1.0,  0.5,  1.5,  1.5,  2.0,  2.0,  1.5,  1.0}},
        {QStringLiteral("Voces / Claridad"),   {-2.0, -1.5, -0.5,  1.5,  3.5,  4.0,  3.0,  1.5,  0.0, -1.0}}
    };
}

} // namespace music
