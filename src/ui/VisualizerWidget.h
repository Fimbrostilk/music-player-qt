#pragma once

#include <QTimer>
#include <QVector>
#include <QWidget>

namespace music {

class VisualizerWidget : public QWidget {
    Q_OBJECT

public:
    enum class Mode {
        Spectrum = 0,
        Waveform = 1,
        Combined = 2
    };

    explicit VisualizerWidget(QWidget *parent = nullptr);

    void setPlaying(bool playing);
    Mode mode() const { return m_mode; }
    void setMode(Mode mode);

public slots:
    void pushAudioSamples(const QVector<float> &monoSamples, int sampleRate);
    void clear();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private slots:
    void onAnimationTick();

private:
    void computeSpectrum();
    void drawSpectrum(class QPainter &p, const QRectF &rect);
    void drawWaveform(class QPainter &p, const QRectF &rect, bool subtle);

    static constexpr int kFftSize = 1024;
    static constexpr int kBandCount = 32;

    Mode m_mode = Mode::Spectrum;
    bool m_playing = false;
    int m_sampleRate = 44100;

    QVector<float> m_ringBuffer;
    int m_writePos = 0;

    QVector<float> m_bars;
    QVector<float> m_targetBars;
    QVector<float> m_peaks;
    QVector<float> m_waveform;

    QTimer *m_timer = nullptr;
};

} // namespace music
