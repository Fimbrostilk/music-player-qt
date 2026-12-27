#include "ui/ThemeIcons.h"

#include <QApplication>
#include <QFont>
#include <QHash>
#include <QPainter>
#include <QPixmap>
#include <algorithm>
#include <cmath>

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

#ifdef Q_OS_WIN
char32_t nerdFontCodepointForThemeIcon(const QString &name) {
    static const QHash<QString, char32_t> kGlyphs = {
        // Sidebar navigation & library
        {QStringLiteral("folder-music"), 0xF075A},           // nf-md-music
        {QStringLiteral("view-media-artist"), 0xF0803},      // nf-md-account_music
        {QStringLiteral("media-optical-audio"), 0xF0025},    // nf-md-album
        {QStringLiteral("emblem-favorite"), 0xF004},         // nf-fa-heart
        {QStringLiteral("folder"), 0xF07B},                  // nf-fa-folder
        {QStringLiteral("folder-open"), 0xF07C},             // nf-fa-folder_open
        {QStringLiteral("folder-new"), 0xF0257},             // nf-md-folder_plus
        {QStringLiteral("view-media-playlist"), 0xF0CB8},    // nf-md-playlist_music
        {QStringLiteral("audio-x-generic"), 0xF1C7},         // nf-fa-file_audio_o

        // View modes (Dolphin-style)
        {QStringLiteral("view-list-icons"), 0xF009},         // nf-fa-th_large
        {QStringLiteral("view-list-text"), 0xF00B},          // nf-fa-th_list
        {QStringLiteral("view-list-details"), 0xF03A},       // nf-fa-list

        // Transport & playback controls
        {QStringLiteral("media-playback-start"), 0xF04B},    // nf-fa-play
        {QStringLiteral("media-playback-pause"), 0xF04C},    // nf-fa-pause
        {QStringLiteral("media-playback-stop"), 0xF04D},     // nf-fa-stop
        {QStringLiteral("media-skip-backward"), 0xF048},     // nf-fa-step_backward
        {QStringLiteral("media-skip-forward"), 0xF051},      // nf-fa-step_forward
        {QStringLiteral("media-playlist-shuffle"), 0xF074},  // nf-fa-random
        {QStringLiteral("media-playlist-repeat"), 0xF0456},  // nf-md-repeat
        {QStringLiteral("media-playlist-repeat-song"), 0xF0458}, // nf-md-repeat_once

        // Audio / volume / DAC / EQ
        {QStringLiteral("audio-volume-high"), 0xF028},       // nf-fa-volume_up
        {QStringLiteral("audio-volume-low"), 0xF027},        // nf-fa-volume_down
        {QStringLiteral("audio-volume-muted"), 0xF075F},     // nf-md-volume_mute
        {QStringLiteral("audio-card"), 0xF025},              // nf-fa-headphones
        {QStringLiteral("view-media-equalizer"), 0xF1DE},    // nf-fa-sliders

        // Navigation & file actions
        {QStringLiteral("go-previous"), 0xF060},             // nf-fa-arrow_left
        {QStringLiteral("go-next"), 0xF061},                 // nf-fa-arrow_right
        {QStringLiteral("go-up"), 0xF062},                   // nf-fa-arrow_up
        {QStringLiteral("go-down"), 0xF063},                 // nf-fa-arrow_down
        {QStringLiteral("go-home"), 0xF015},                 // nf-fa-home
        {QStringLiteral("view-refresh"), 0xF021},            // nf-fa-refresh
        {QStringLiteral("document-open"), 0xF115},           // nf-fa-folder_open_o
        {QStringLiteral("document-edit"), 0xF040},           // nf-fa-pencil
        {QStringLiteral("edit-rename"), 0xF040},             // nf-fa-pencil
        {QStringLiteral("system-file-manager"), 0xF07B},     // nf-fa-folder
        {QStringLiteral("list-add"), 0xF067},                // nf-fa-plus
        {QStringLiteral("list-remove"), 0xF1F8},             // nf-fa-trash
        {QStringLiteral("edit-delete"), 0xF1F8},             // nf-fa-trash
        {QStringLiteral("insert-image"), 0xF03E},            // nf-fa-image
        {QStringLiteral("configure"), 0xF013},               // nf-fa-cog
        {QStringLiteral("application-exit"), 0xF08B},        // nf-fa-sign_out
        {QStringLiteral("help-about"), 0xF05A},              // nf-fa-info_circle
        {QStringLiteral("dialog-warning"), 0xF071}           // nf-fa-warning
    };
    return kGlyphs.value(name, 0);
}

QPixmap renderGlyphPixmap(const QString &glyph, int logicalSize, const QColor &color) {
    constexpr qreal dpr = 2.0;
    const int px = static_cast<int>(std::lround(logicalSize * dpr));
    QPixmap pm(px, px);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QFont f(QStringLiteral("0xProto Nerd Font"));
    f.setPixelSize(std::max(10, static_cast<int>(std::lround(logicalSize * 0.78))));
    f.setStyleStrategy(QFont::PreferAntialias);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setFont(f);
    p.setPen(color);
    p.drawText(QRect(0, 0, logicalSize, logicalSize), Qt::AlignCenter, glyph);
    p.end();
    return pm;
}

QIcon renderNerdFontIcon(char32_t codepoint, const QPalette &pal) {
    if (codepoint == 0) {
        return QIcon();
    }
    const QString glyph = QString::fromUcs4(&codepoint, 1);
    const QColor normalColor = pal.color(QPalette::Active, QPalette::Text);
    const QColor selectedColor = pal.color(QPalette::Active, QPalette::HighlightedText);
    const QColor disabledColor = pal.color(QPalette::Disabled, QPalette::Text);

    QIcon icon;
    for (int sz : {16, 22, 32, 64}) {
        const QPixmap normalPm = renderGlyphPixmap(glyph, sz, normalColor);
        const QPixmap selectedPm = renderGlyphPixmap(glyph, sz, selectedColor);
        const QPixmap disabledPm = renderGlyphPixmap(glyph, sz, disabledColor);
        icon.addPixmap(normalPm, QIcon::Normal, QIcon::Off);
        icon.addPixmap(normalPm, QIcon::Normal, QIcon::On);
        icon.addPixmap(normalPm, QIcon::Active, QIcon::Off);
        icon.addPixmap(normalPm, QIcon::Active, QIcon::On);
        icon.addPixmap(selectedPm, QIcon::Selected, QIcon::Off);
        icon.addPixmap(selectedPm, QIcon::Selected, QIcon::On);
        icon.addPixmap(disabledPm, QIcon::Disabled, QIcon::Off);
        icon.addPixmap(disabledPm, QIcon::Disabled, QIcon::On);
    }
    return icon;
}
#endif

} // namespace

QIcon themeIcon(const QString &name, QStyle::StandardPixmap fallback, const QPalette *paletteOverride) {
    QIcon icon = QIcon::fromTheme(name);
#ifdef Q_OS_WIN
    if (icon.isNull()) {
        const char32_t cp = nerdFontCodepointForThemeIcon(name);
        if (cp != 0) {
            const QPalette pal = paletteOverride ? *paletteOverride : QApplication::palette();
            icon = renderNerdFontIcon(cp, pal);
        }
    }
#else
    Q_UNUSED(paletteOverride);
#endif
    if (icon.isNull() && fallback != QStyle::SP_CustomBase && QApplication::style()) {
        icon = QApplication::style()->standardIcon(fallback);
    }
    return icon;
}

QIcon adaptiveSidebarIcon(const QString &themeName,
                          const QPalette &pal,
                          QStyle::StandardPixmap fallback) {
#ifdef Q_OS_WIN
    if (const char32_t cp = nerdFontCodepointForThemeIcon(themeName); cp != 0) {
        return renderNerdFontIcon(cp, pal);
    }
#endif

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
