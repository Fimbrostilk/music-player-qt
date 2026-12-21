#include "ui/MarqueeLabel.h"

#include <QEnterEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPalette>
#include <QResizeEvent>
#include <QShowEvent>
#include <algorithm>
#include <cmath>

namespace music {

MarqueeLabel::MarqueeLabel(QWidget *parent)
    : QWidget(parent)
    , m_timer(new QTimer(this)) {
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_timer->setInterval(kTickIntervalMs);
    connect(m_timer, &QTimer::timeout, this, &MarqueeLabel::onTick);
}

MarqueeLabel::MarqueeLabel(const QString &text, QWidget *parent)
    : MarqueeLabel(parent) {
    setText(text);
}

void MarqueeLabel::setText(const QString &text) {
    if (m_text == text) {
        return;
    }
    m_text = text;
    setToolTip(m_text);
    updateGeometry();
    updateAnimationState(true);
    update();
}

void MarqueeLabel::clear() {
    setText(QString());
}

void MarqueeLabel::setAlignment(Qt::Alignment alignment) {
    if (m_alignment == alignment) {
        return;
    }
    m_alignment = alignment;
    update();
}

int MarqueeLabel::textWidthPx() const {
    if (m_text.isEmpty()) {
        return 0;
    }
    return fontMetrics().horizontalAdvance(m_text);
}

QSize MarqueeLabel::sizeHint() const {
    const QFontMetrics fm(font());
    const int w = std::max(0, fm.horizontalAdvance(m_text));
    return QSize(w, fm.height() + 4);
}

QSize MarqueeLabel::minimumSizeHint() const {
    const QFontMetrics fm(font());
    return QSize(0, fm.height() + 4);
}

void MarqueeLabel::updateAnimationState(bool resetOffset) {
    if (resetOffset) {
        m_offset = 0.0;
        m_pauseRemaining = kPauseTicks;
    }

    const int availW = width();
    const int textW = textWidthPx();
    const bool needsScroll = isVisible() && !m_text.isEmpty() && availW > 0 && textW > availW;

    if (needsScroll) {
        if (!m_timer->isActive()) {
            m_timer->start();
        }
    } else {
        if (m_timer->isActive()) {
            m_timer->stop();
        }
        m_offset = 0.0;
        m_pauseRemaining = kPauseTicks;
    }
}

void MarqueeLabel::onTick() {
    if (m_hovered) {
        return;
    }

    const int availW = width();
    const int textW = textWidthPx();
    if (availW <= 0 || textW <= availW) {
        m_timer->stop();
        m_offset = 0.0;
        update();
        return;
    }

    if (m_pauseRemaining > 0) {
        --m_pauseRemaining;
        return;
    }

    const double cycle = static_cast<double>(textW + kGapPx);
    const double step = kSpeedPxPerSec * (static_cast<double>(kTickIntervalMs) / 1000.0);
    m_offset += step;
    if (m_offset >= cycle) {
        m_offset = 0.0;
        m_pauseRemaining = kPauseTicks;
    }
    update();
}

void MarqueeLabel::paintEvent(QPaintEvent *) {
    if (m_text.isEmpty() || width() <= 0 || height() <= 0) {
        return;
    }

    const QRect r = rect();
    const int availW = r.width();
    const int textW = textWidthPx();
    const QColor textColor = palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled,
                                             foregroundRole());

    if (textW <= availW) {
        QPainter p(this);
        p.setFont(font());
        p.setPen(textColor);
        p.drawText(r, static_cast<int>(m_alignment | Qt::TextSingleLine), m_text);
        return;
    }

    // Render scrolling text into a HiDPI offscreen image so we can apply clean,
    // theme-agnostic soft edge fades without assuming any background color.
    const qreal dpr = devicePixelRatioF();
    const int imgW = std::max(1, static_cast<int>(std::ceil(r.width() * dpr)));
    const int imgH = std::max(1, static_cast<int>(std::ceil(r.height() * dpr)));

    QImage img(imgW, imgH, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(Qt::transparent);

    {
        QPainter ip(&img);
        ip.setRenderHint(QPainter::TextAntialiasing, true);
        ip.setFont(font());
        ip.setPen(textColor);

        const QFontMetrics fm = ip.fontMetrics();
        const int baselineY = (r.height() + fm.ascent() - fm.descent()) / 2;
        const int cycle = textW + kGapPx;
        const double x1 = -m_offset;
        const double x2 = x1 + cycle;

        ip.drawText(QPointF(x1, static_cast<double>(baselineY)), m_text);
        if (x2 < availW) {
            ip.drawText(QPointF(x2, static_cast<double>(baselineY)), m_text);
        }

        // Smooth gradual alpha fade at edges:
        // Left-edge fade smoothly eases in as scrolling starts and eases back out to fully opaque
        // as the looped text approaches x = 0, avoiding any abrupt jump when the cycle completes.
        const double fadeFrac = std::clamp(static_cast<double>(kFadePx) / static_cast<double>(availW), 0.0, 0.25);
        if (fadeFrac > 0.0) {
            const double rampPx = std::max(static_cast<double>(kFadePx) * 1.5, 20.0);
            const double distFromOrigin = std::min(m_offset, std::max(0.0, static_cast<double>(cycle) - m_offset));
            const double t = std::clamp(distFromOrigin / rampPx, 0.0, 1.0);
            const double eased = t * t * (3.0 - 2.0 * t); // smoothstep
            const int leftEdgeAlpha = static_cast<int>(std::lround(255.0 * (1.0 - eased)));

            QLinearGradient mask(0.0, 0.0, static_cast<double>(availW), 0.0);
            mask.setColorAt(0.0, QColor(0, 0, 0, leftEdgeAlpha));
            if (leftEdgeAlpha < 255) {
                mask.setColorAt(fadeFrac, QColor(0, 0, 0, 255));
            }
            mask.setColorAt(1.0 - fadeFrac, QColor(0, 0, 0, 255));
            mask.setColorAt(1.0, QColor(0, 0, 0, 0));

            ip.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            ip.fillRect(r, mask);
        }
    }

    QPainter p(this);
    p.drawImage(0, 0, img);
}

void MarqueeLabel::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    updateAnimationState(false);
}

void MarqueeLabel::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    updateAnimationState(false);
}

void MarqueeLabel::hideEvent(QHideEvent *event) {
    QWidget::hideEvent(event);
    if (m_timer->isActive()) {
        m_timer->stop();
    }
}

void MarqueeLabel::enterEvent(QEnterEvent *event) {
    QWidget::enterEvent(event);
    m_hovered = true;
}

void MarqueeLabel::leaveEvent(QEvent *event) {
    QWidget::leaveEvent(event);
    m_hovered = false;
}

void MarqueeLabel::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        updateGeometry();
        updateAnimationState(false);
        update();
    }
}

} // namespace music
