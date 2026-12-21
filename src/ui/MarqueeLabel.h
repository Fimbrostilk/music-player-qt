#pragma once

#include <QString>
#include <QTimer>
#include <QWidget>

namespace music {

// Single-line text label that stays static (respecting alignment) when the text fits,
// and smoothly scrolls horizontally as a continuous marquee with soft edge fades
// whenever the text overflows the available width.
class MarqueeLabel : public QWidget {
    Q_OBJECT

public:
    explicit MarqueeLabel(QWidget *parent = nullptr);
    explicit MarqueeLabel(const QString &text, QWidget *parent = nullptr);

    QString text() const { return m_text; }
    void setText(const QString &text);
    void clear();

    Qt::Alignment alignment() const { return m_alignment; }
    void setAlignment(Qt::Alignment alignment);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void changeEvent(QEvent *event) override;

private slots:
    void onTick();

private:
    void updateAnimationState(bool resetOffset);
    int textWidthPx() const;

    static constexpr int kTickIntervalMs = 30;
    static constexpr double kSpeedPxPerSec = 34.0;
    static constexpr int kPauseTicks = 50; // ~1.5 s pause at start/loop origin
    static constexpr int kGapPx = 48;
    static constexpr int kFadePx = 14;

    QString m_text;
    Qt::Alignment m_alignment = Qt::AlignLeft | Qt::AlignVCenter;
    QTimer *m_timer = nullptr;
    double m_offset = 0.0;
    int m_pauseRemaining = 0;
    bool m_hovered = false;
};

} // namespace music
