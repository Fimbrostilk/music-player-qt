#pragma once

#include <QColor>
#include <QFont>
#include <QList>
#include <QPair>
#include <QPalette>
#include <QString>

class QApplication;
class QCoreApplication;

namespace music {

enum class ThemeMode {
    System = 0,          // Native Qt / KDE Plasma / Windows theme (default)
    Dark = 1,            // Built-in Fusion dark palette
    Light = 2,           // Built-in Fusion light palette
    BreezeDark = 3,      // KDE Plasma Breeze Dark
    BreezeLight = 4,     // KDE Plasma Breeze Light
    CatppuccinMocha = 5, // Catppuccin Mocha (Dark)
    CatppuccinLatte = 6, // Catppuccin Latte (Light)
    Nordic = 7,          // Nordic / Nord (KDE Plasma)
    Dracula = 8,         // Dracula (KDE Plasma)
    Sweet = 9,           // Sweet Dark (KDE Plasma)
    GruvboxDark = 10,    // Gruvbox Dark
    TokyoNight = 11      // Tokyo Night
};

struct ThemePreset {
    ThemeMode mode;
    QString name;
    QColor previewBg;
    QColor previewAccent;
};

struct AppearanceSettings {
    ThemeMode themeMode = ThemeMode::System;
    QColor accentColor;            // Invalid = keep native system accent color
    QString fontFamily;            // Empty = native system font on Linux; "0xProto Nerd Font" on Windows
    double fontPointSize = 0.0;    // <= 0 = default size (native on Linux, 9.5pt on Windows)
    QString language = QStringLiteral("auto"); // "auto", "es", "en"

    static AppearanceSettings defaults();
    static AppearanceSettings load();
    void save() const;
};

struct AccentPreset {
    QString name;
    QColor color;
};

class AppearanceManager {
public:
    // Must be called once right after QApplication is constructed, before applying overrides.
    static void captureSystemDefaults();

    // Applies theme, accent color, and UI font while keeping native Qt defaults untouched
    // whenever settings match the platform defaults (especially important on Linux/KDE).
    static void apply(const AppearanceSettings &cfg);

    // Language resolution ("es" or "en") and QTranslator installation.
    static QString resolveEffectiveLanguage(const QString &languageSetting);
    static bool installTranslator(QCoreApplication &app, const QString &languageSetting);

    // Palette helpers (also unit-tested).
    static QColor contrastingTextColor(const QColor &background);
    static QPalette buildPalette(ThemeMode mode, const QColor &accentColor, const QPalette &nativePalette);
    static QList<ThemePreset> themePresets();
    static QList<AccentPreset> accentPresets();

    static QString nativeStyleName();
    static QPalette nativePalette();
    static QFont nativeFont();
};

} // namespace music
