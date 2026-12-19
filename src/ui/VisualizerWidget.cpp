#include "ui/VisualizerWidget.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace music {

namespace {

constexpr double kPi = 3.14159265358979323846;

// In-place iterative Cooley-Tukey Radix-2 FFT
void fftInPlace(std::vector<std::complex<double>> &a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(a[i], a[j]);
        }
    }

    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * kPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                const auto u = a[i + j];
                const auto v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

} // namespace

VisualizerWidget::VisualizerWidget(QWidget *parent)
    : QWidget(parent)
    , m_ringBuffer(kFftSize, 0.0f)
    , m_bars(kBandCount, 0.0f)
    , m_targetBars(kBandCount, 0.0f)
    , m_peaks(kBandCount, 0.0f)
    , m_waveform(256, 0.0f)
    , m_timer(new QTimer(this)) {
    setMinimumHeight(96);
    setMaximumHeight(160);
    setCursor(Qt::PointingHandCursor);
    setToolTip(QStringLiteral("Haz clic para cambiar modo: Espectro / Forma de onda / Combinado"));

    m_timer->setInterval(33); // ~30 FPS smooth animation
    connect(m_timer, &QTimer::timeout, this, &VisualizerWidget::onAnimationTick);
    m_timer->start();
}

void VisualizerWidget::setPlaying(bool playing) {
    m_playing = playing;
}

void VisualizerWidget::setMode(Mode mode) {
    m_mode = mode;
    update();
}

void VisualizerWidget::clear() {
    m_playing = false;
    m_ringBuffer.fill(0.0f);
    m_targetBars.fill(0.0f);
    m_waveform.fill(0.0f);
    update();
}

void VisualizerWidget::pushAudioSamples(const QVector<float> &monoSamples, int sampleRate) {
    if (monoSamples.isEmpty()) return;
    m_sampleRate = sampleRate > 0 ? sampleRate : 44100;

    // Copy into ring buffer
    const int n = static_cast<int>(monoSamples.size());
    const int start = std::max(0, n - kFftSize);
    for (int i = start; i < n; ++i) {
        m_ringBuffer[m_writePos] = monoSamples[i];
        m_writePos = (m_writePos + 1) % kFftSize;
    }

    // Downsample recent window for crisp waveform display
    const int wfLen = static_cast<int>(m_waveform.size());
    for (int i = 0; i < wfLen; ++i) {
        const int offset = (i * kFftSize) / wfLen;
        const int idx = (m_writePos + offset) % kFftSize;
        m_waveform[i] = std::clamp(m_ringBuffer[idx], -1.0f, 1.0f);
    }

    computeSpectrum();
}

void VisualizerWidget::computeSpectrum() {
    std::vector<std::complex<double>> fftData(kFftSize);
    for (int i = 0; i < kFftSize; ++i) {
        const int idx = (m_writePos + i) % kFftSize;
        // Hann window reduces spectral leakage
        const double window = 0.5 * (1.0 - std::cos(2.0 * kPi * i / (kFftSize - 1)));
        fftData[i] = std::complex<double>(static_cast<double>(m_ringBuffer[idx]) * window, 0.0);
    }

    fftInPlace(fftData);

    const int half = kFftSize / 2;
    const double minFreq = 35.0;
    const double maxFreq = std::min(16000.0, m_sampleRate * 0.48);
    const double binHz = static_cast<double>(m_sampleRate) / static_cast<double>(kFftSize);

    for (int b = 0; b < kBandCount; ++b) {
        const double t0 = static_cast<double>(b) / kBandCount;
        const double t1 = static_cast<double>(b + 1) / kBandCount;
        const double f0 = minFreq * std::pow(maxFreq / minFreq, t0);
        const double f1 = minFreq * std::pow(maxFreq / minFreq, t1);

        int i0 = std::clamp(static_cast<int>(std::floor(f0 / binHz)), 1, half - 1);
        int i1 = std::clamp(static_cast<int>(std::ceil(f1 / binHz)), i0 + 1, half);

        double peakMag = 0.0;
        for (int i = i0; i < i1; ++i) {
            const double mag = std::abs(fftData[i]) / (kFftSize * 0.25);
            if (mag > peakMag) peakMag = mag;
        }

        // Convert to dB scale in [0.0, 1.0]
        const double db = 20.0 * std::log10(peakMag + 1e-6);
        const double norm = std::clamp((db + 58.0) / 52.0, 0.0, 1.0);
        m_targetBars[b] = static_cast<float>(norm);
    }
}

void VisualizerWidget::onAnimationTick() {
    bool needsRepaint = false;

    for (int i = 0; i < kBandCount; ++i) {
        const float target = m_playing ? m_targetBars[i] : 0.0f;
        if (target > m_bars[i]) {
            m_bars[i] += (target - m_bars[i]) * 0.55f;
        } else {
            m_bars[i] = std::max(0.0f, m_bars[i] - 0.045f);
        }

        if (m_bars[i] > m_peaks[i]) {
            m_peaks[i] = m_bars[i];
        } else {
            m_peaks[i] = std::max(0.0f, m_peaks[i] - 0.018f);
        }

        if (m_bars[i] > 0.002f || m_peaks[i] > 0.002f) {
            needsRepaint = true;
        }
    }

    if (!m_playing) {
        for (float &s : m_waveform) {
            if (std::abs(s) > 0.002f) {
                s *= 0.8f;
                needsRepaint = true;
            } else {
                s = 0.0f;
            }
        }
    } else {
        needsRepaint = true;
    }

    if (needsRepaint) {
        update();
    }
}

void VisualizerWidget::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        const int next = (static_cast<int>(m_mode) + 1) % 3;
        m_mode = static_cast<Mode>(next);
        update();
    }
    QWidget::mousePressEvent(event);
}

void VisualizerWidget::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF fullRect = rect().adjusted(2, 2, -2, -2);
    const QColor bg = palette().color(QPalette::Base);
    const QColor border = palette().color(QPalette::Mid);

    p.setPen(QPen(border, 1.0));
    p.setBrush(bg);
    p.drawRoundedRect(fullRect, 8, 8);

    const QRectF inner = fullRect.adjusted(8, 10, -8, -18);
    if (m_mode == Mode::Spectrum) {
        drawSpectrum(p, inner);
    } else if (m_mode == Mode::Waveform) {
        drawWaveform(p, inner, false);
    } else {
        drawSpectrum(p, inner);
        drawWaveform(p, inner, true);
    }

    // Mode label hint at bottom-right
    QString modeText;
    switch (m_mode) {
        case Mode::Spectrum: modeText = QStringLiteral("Espectro"); break;
        case Mode::Waveform: modeText = QStringLiteral("Forma de onda"); break;
        case Mode::Combined: modeText = QStringLiteral("Espectro + Onda"); break;
    }
    QColor subtleText = palette().color(QPalette::Text);
    subtleText.setAlpha(130);
    p.setPen(subtleText);
    QFont f = font();
    f.setPointSize(std::max(7, f.pointSize() - 2));
    p.setFont(f);
    p.drawText(fullRect.adjusted(8, 0, -8, -3), Qt::AlignRight | Qt::AlignBottom, modeText);
}

void VisualizerWidget::drawSpectrum(QPainter &p, const QRectF &rect) {
    const QColor accent = palette().color(QPalette::Highlight);
    QColor accentTop = accent.lighter(135);

    QLinearGradient grad(rect.bottomLeft(), rect.topLeft());
    grad.setColorAt(0.0, accent.darker(115));
    grad.setColorAt(0.65, accent);
    grad.setColorAt(1.0, accentTop);

    const double gap = 3.0;
    const double barW = std::max(2.0, (rect.width() - gap * (kBandCount - 1)) / kBandCount);

    p.setPen(Qt::NoPen);
    for (int i = 0; i < kBandCount; ++i) {
        const double x = rect.left() + i * (barW + gap);
        const double h = std::max(2.0, static_cast<double>(m_bars[i]) * rect.height());
        const QRectF barRect(x, rect.bottom() - h, barW, h);

        p.setBrush(grad);
        p.drawRoundedRect(barRect, 2.0, 2.0);

        if (m_peaks[i] > 0.03f) {
            const double py = rect.bottom() - static_cast<double>(m_peaks[i]) * rect.height();
            p.setBrush(accentTop);
            p.drawRoundedRect(QRectF(x, py - 2.5, barW, 2.5), 1.0, 1.0);
        }
    }
}

void VisualizerWidget::drawWaveform(QPainter &p, const QRectF &rect, bool subtle) {
    const int n = static_cast<int>(m_waveform.size());
    if (n < 2) return;

    QPainterPath path;
    const double midY = rect.center().y();
    const double amp = rect.height() * 0.45;

    for (int i = 0; i < n; ++i) {
        const double x = rect.left() + (rect.width() * i) / (n - 1);
        const double y = midY - static_cast<double>(m_waveform[i]) * amp;
        if (i == 0) {
            path.moveTo(x, y);
        } else {
            path.lineTo(x, y);
        }
    }

    QColor lineColor = subtle ? palette().color(QPalette::Text) : palette().color(QPalette::Highlight);
    if (subtle) lineColor.setAlpha(190);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(lineColor, subtle ? 1.5 : 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(path);
}

} // namespace music
