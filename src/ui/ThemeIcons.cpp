#include "ui/ThemeIcons.h"

#include <QApplication>
#include <QPainter>
#include <QPixmap>

namespace music {

namespace {

QPixmap tintPixmap(const QPixmap &src, const QColor &color) {
    if (src.isNull()) return src;
    QPixmap dst(src.size());
    dst.setDevicePixelRatio(src.devicePixelRatio());
    dst.fill(Qt::transparent);
    QPainter p(&dst);
    p.drawPixmap(0, 0, src);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(dst.rect(), color);
    p.end();
    return dst;
}

} // namespace

QIcon themeIcon(const QString &name, QStyle::StandardPixmap fallback, const QPalette *paletteOverride) {
    Q_UNUSED(paletteOverride);
    QIcon icon = QIcon::fromTheme(name);
    if (icon.isNull() && fallback != QStyle::SP_CustomBase && QApplication::style()) {
        icon = QApplication::style()->standardIcon(fallback);
    }
    return icon;
}

QIcon adaptiveSidebarIcon(const QString &themeName,
                          const QPalette &pal,
                          QStyle::StandardPixmap fallback) {
    QIcon base = QIcon::fromTheme(themeName + QStringLiteral("-symbolic"));
    if (base.isNull()) {
        base = themeIcon(themeName, fallback, &pal);
    }
    if (base.isNull()) {
        return base;
    }

    const QColor normalColor = pal.color(QPalette::Active, QPalette::Text);
    const QColor selectedColor = pal.color(QPalette::Active, QPalette::HighlightedText);

    QIcon adapted;
    for (int sz : {16, 22, 32}) {
        const QPixmap pm = base.pixmap(QSize(sz, sz));
        if (pm.isNull()) continue;
        adapted.addPixmap(tintPixmap(pm, normalColor), QIcon::Normal, QIcon::Off);
        adapted.addPixmap(tintPixmap(pm, normalColor), QIcon::Active, QIcon::Off);
        adapted.addPixmap(tintPixmap(pm, selectedColor), QIcon::Selected, QIcon::Off);
        adapted.addPixmap(tintPixmap(pm, selectedColor), QIcon::Selected, QIcon::On);
    }
    return adapted.isNull() ? base : adapted;
}

} // namespace music
