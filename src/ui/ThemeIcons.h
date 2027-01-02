#pragma once

#include <QIcon>
#include <QPalette>
#include <QString>
#include <QStyle>

namespace music {

// Resolves a named desktop theme icon (e.g., KDE Breeze) with QStyle fallback.
QIcon themeIcon(const QString &name,
                QStyle::StandardPixmap fallback = QStyle::SP_CustomBase,
                const QPalette *paletteOverride = nullptr);

// Builds a dual-mode QIcon so monochrome/symbolic sidebar icons automatically contrast
// against both normal backgrounds (QPalette::Text) and selected highlights (QPalette::HighlightedText).
QIcon adaptiveSidebarIcon(const QString &themeName,
                          const QPalette &pal,
                          QStyle::StandardPixmap fallback = QStyle::SP_CustomBase);

} // namespace music
