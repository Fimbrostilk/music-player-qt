#include "ui/AppearanceManager.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFontDatabase>
#include <QLocale>
#include <QSettings>
#include <QStyle>
#include <QStyleFactory>
#include <QTranslator>
#include <QWidget>
#include <algorithm>
#include <cmath>

namespace music {

namespace {

bool g_captured = false;
QString g_nativeStyleName;
QPalette g_nativePalette;
QFont g_nativeFont;
bool g_styleOverridden = false;
bool g_paletteOverridden = false;
bool g_fontOverridden = false;
QTranslator *g_appTranslator = nullptr;

void applyAccentToPalette(QPalette &pal, const QColor &accent) {
    if (!accent.isValid()) {
        return;
    }
    const QColor onAccent = AppearanceManager::contrastingTextColor(accent);
    const QColor linkColor = (pal.color(QPalette::Window).lightness() < 128)
                                 ? accent.lighter(125)
                                 : accent.darker(115);

    pal.setColor(QPalette::Active, QPalette::Highlight, accent);
    pal.setColor(QPalette::Inactive, QPalette::Highlight, accent.darker(115));
    pal.setColor(QPalette::Disabled, QPalette::Highlight, accent.darker(150));

    pal.setColor(QPalette::Active, QPalette::HighlightedText, onAccent);
    pal.setColor(QPalette::Inactive, QPalette::HighlightedText, onAccent);
    pal.setColor(QPalette::Disabled, QPalette::HighlightedText, onAccent.darker(120));

    pal.setColor(QPalette::Link, linkColor);
    pal.setColor(QPalette::LinkVisited, linkColor.darker(120));

#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    pal.setColor(QPalette::Active, QPalette::Accent, accent);
    pal.setColor(QPalette::Inactive, QPalette::Accent, accent.darker(110));
    pal.setColor(QPalette::Disabled, QPalette::Accent, accent.darker(145));
#endif
}

struct ThemePaletteSpec {
    QColor window;
    QColor base;
    QColor altBase;
    QColor button;
    QColor text;
    QColor disabledText;
    QColor mid;
    QColor tooltipBase;
    QColor defaultAccent;
    bool isDark = true;
};

QPalette makePaletteFromSpec(const ThemePaletteSpec &s) {
    QPalette pal;
    pal.setColor(QPalette::Window, s.window);
    pal.setColor(QPalette::WindowText, s.text);
    pal.setColor(QPalette::Base, s.base);
    pal.setColor(QPalette::AlternateBase, s.altBase);
    pal.setColor(QPalette::ToolTipBase, s.tooltipBase);
    pal.setColor(QPalette::ToolTipText, s.text);
    pal.setColor(QPalette::Text, s.text);
    pal.setColor(QPalette::Button, s.button);
    pal.setColor(QPalette::ButtonText, s.text);
    pal.setColor(QPalette::BrightText, Qt::white);
    pal.setColor(QPalette::Light, s.isDark ? s.button.lighter(130) : QColor(255, 255, 255));
    pal.setColor(QPalette::Midlight, s.isDark ? s.button.lighter(115) : s.window.darker(106));
    pal.setColor(QPalette::Mid, s.mid);
    pal.setColor(QPalette::Dark, s.isDark ? s.base.darker(125) : s.mid.darker(125));
    pal.setColor(QPalette::Shadow, s.isDark ? QColor(10, 10, 14) : QColor(110, 115, 128));
    pal.setColor(QPalette::PlaceholderText, s.disabledText);

    pal.setColor(QPalette::Disabled, QPalette::WindowText, s.disabledText);
    pal.setColor(QPalette::Disabled, QPalette::Text, s.disabledText);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, s.disabledText);

    applyAccentToPalette(pal, s.defaultAccent);
    return pal;
}

ThemePaletteSpec specForTheme(ThemeMode mode) {
    switch (mode) {
        case ThemeMode::BreezeDark:
            return {
                QColor(QStringLiteral("#232629")), // Window
                QColor(QStringLiteral("#1b1e20")), // Base (View)
                QColor(QStringLiteral("#292d31")), // AltBase
                QColor(QStringLiteral("#31363b")), // Button
                QColor(QStringLiteral("#eff0f1")), // Text
                QColor(QStringLiteral("#616569")), // Disabled
                QColor(QStringLiteral("#4d5257")), // Mid
                QColor(QStringLiteral("#2a2e32")), // Tooltip
                QColor(QStringLiteral("#3daee9")), // KDE Breeze Blue
                true
            };
        case ThemeMode::BreezeLight:
            return {
                QColor(QStringLiteral("#eff0f1")), // Window
                QColor(QStringLiteral("#ffffff")), // Base (View)
                QColor(QStringLiteral("#f7f7f7")), // AltBase
                QColor(QStringLiteral("#fcfcfc")), // Button
                QColor(QStringLiteral("#232629")), // Text
                QColor(QStringLiteral("#7f8c8d")), // Disabled
                QColor(QStringLiteral("#bdc3c7")), // Mid
                QColor(QStringLiteral("#ffffff")), // Tooltip
                QColor(QStringLiteral("#3daee9")), // KDE Breeze Blue
                false
            };
        case ThemeMode::CatppuccinMocha:
            return {
                QColor(QStringLiteral("#1e1e2e")), // Base
                QColor(QStringLiteral("#181825")), // Mantle
                QColor(QStringLiteral("#242437")), // AltBase
                QColor(QStringLiteral("#313244")), // Surface0
                QColor(QStringLiteral("#cdd6f4")), // Text
                QColor(QStringLiteral("#6c7086")), // Overlay0
                QColor(QStringLiteral("#45475a")), // Surface1
                QColor(QStringLiteral("#1e1e2e")), // Tooltip
                QColor(QStringLiteral("#cba6f7")), // Mauve
                true
            };
        case ThemeMode::CatppuccinLatte:
            return {
                QColor(QStringLiteral("#eff1f5")), // Base
                QColor(QStringLiteral("#ffffff")), // View
                QColor(QStringLiteral("#e6e9ef")), // Mantle
                QColor(QStringLiteral("#dce0e8")), // Crust/Button
                QColor(QStringLiteral("#4c4f69")), // Text
                QColor(QStringLiteral("#8c8fa1")), // Overlay1
                QColor(QStringLiteral("#bcc0cc")), // Surface1
                QColor(QStringLiteral("#ffffff")), // Tooltip
                QColor(QStringLiteral("#8839ef")), // Mauve
                false
            };
        case ThemeMode::Nordic:
            return {
                QColor(QStringLiteral("#2e3440")), // Polar Night 0
                QColor(QStringLiteral("#242933")), // Deep View
                QColor(QStringLiteral("#333a47")), // AltBase
                QColor(QStringLiteral("#3b4252")), // Polar Night 1
                QColor(QStringLiteral("#eceff4")), // Snow Storm
                QColor(QStringLiteral("#7b88a1")), // Muted
                QColor(QStringLiteral("#4c566a")), // Polar Night 3
                QColor(QStringLiteral("#2e3440")), // Tooltip
                QColor(QStringLiteral("#88c0d0")), // Frost
                true
            };
        case ThemeMode::Dracula:
            return {
                QColor(QStringLiteral("#282a36")), // Background
                QColor(QStringLiteral("#21222c")), // Darker View
                QColor(QStringLiteral("#303341")), // AltBase
                QColor(QStringLiteral("#44475a")), // Current Line / Button
                QColor(QStringLiteral("#f8f8f2")), // Foreground
                QColor(QStringLiteral("#6272a4")), // Comment
                QColor(QStringLiteral("#565a70")), // Mid
                QColor(QStringLiteral("#282a36")), // Tooltip
                QColor(QStringLiteral("#bd93f9")), // Purple
                true
            };
        case ThemeMode::Sweet:
            return {
                QColor(QStringLiteral("#161925")), // Sweet Window
                QColor(QStringLiteral("#12141e")), // Sweet View
                QColor(QStringLiteral("#1b1f2e")), // AltBase
                QColor(QStringLiteral("#23283d")), // Button
                QColor(QStringLiteral("#e6e8f2")), // Text
                QColor(QStringLiteral("#6c7393")), // Disabled
                QColor(QStringLiteral("#343b57")), // Mid
                QColor(QStringLiteral("#1b1f2e")), // Tooltip
                QColor(QStringLiteral("#c50ed2")), // Sweet Magenta
                true
            };
        case ThemeMode::GruvboxDark:
            return {
                QColor(QStringLiteral("#282828")), // bg0
                QColor(QStringLiteral("#1d2021")), // bg0_h
                QColor(QStringLiteral("#32302f")), // bg0_s
                QColor(QStringLiteral("#3c3836")), // bg1
                QColor(QStringLiteral("#ebdbb2")), // fg1
                QColor(QStringLiteral("#928374")), // gray
                QColor(QStringLiteral("#504945")), // bg2
                QColor(QStringLiteral("#32302f")), // Tooltip
                QColor(QStringLiteral("#d79921")), // Gruvbox Yellow/Amber
                true
            };
        case ThemeMode::TokyoNight:
            return {
                QColor(QStringLiteral("#1a1b26")), // bg
                QColor(QStringLiteral("#16161e")), // bg_dark
                QColor(QStringLiteral("#1f2335")), // bg_highlight
                QColor(QStringLiteral("#24283b")), // surface
                QColor(QStringLiteral("#c0caf5")), // fg
                QColor(QStringLiteral("#565f89")), // comment
                QColor(QStringLiteral("#3b4261")), // border
                QColor(QStringLiteral("#1f2335")), // Tooltip
                QColor(QStringLiteral("#7aa2f7")), // Tokyo Blue
                true
            };
        case ThemeMode::Light:
            return {
                QColor(245, 246, 250),
                QColor(255, 255, 255),
                QColor(238, 240, 246),
                QColor(236, 238, 244),
                QColor(26, 28, 36),
                QColor(130, 135, 148),
                QColor(196, 200, 212),
                QColor(255, 255, 255),
                QColor(114, 68, 209),
                false
            };
        case ThemeMode::Dark:
        default:
            return {
                QColor(30, 31, 38),
                QColor(23, 24, 30),
                QColor(34, 35, 44),
                QColor(42, 44, 54),
                QColor(235, 237, 245),
                QColor(135, 138, 152),
                QColor(62, 65, 79),
                QColor(38, 40, 50),
                QColor(142, 92, 230),
                true
            };
    }
}

} // namespace

AppearanceSettings AppearanceSettings::defaults() {
    AppearanceSettings cfg;
    cfg.themeMode = ThemeMode::System;
    cfg.accentColor = QColor();
#ifdef Q_OS_WIN
    cfg.fontFamily = QStringLiteral("0xProto Nerd Font");
    cfg.fontPointSize = 9.5;
#else
    cfg.fontFamily.clear();
    cfg.fontPointSize = 0.0;
#endif
    cfg.language = QStringLiteral("auto");
    return cfg;
}

AppearanceSettings AppearanceSettings::load() {
    QSettings s;
    AppearanceSettings cfg = defaults();

    const int rawTheme = s.value(QStringLiteral("appearance/themeMode"),
                                 static_cast<int>(cfg.themeMode)).toInt();
    cfg.themeMode = static_cast<ThemeMode>(std::clamp(rawTheme, 0, static_cast<int>(ThemeMode::TokyoNight)));

    const QString accentStr = s.value(QStringLiteral("appearance/accentColor")).toString().trimmed();
    if (!accentStr.isEmpty()) {
        QColor c(accentStr);
        if (c.isValid()) {
            cfg.accentColor = c;
        }
    }

    if (s.contains(QStringLiteral("appearance/fontFamily"))) {
        cfg.fontFamily = s.value(QStringLiteral("appearance/fontFamily")).toString().trimmed();
    } else if (s.contains(QStringLiteral("ui/windowsFontFamily"))) {
        // Migrate legacy Windows font key cleanly
        cfg.fontFamily = s.value(QStringLiteral("ui/windowsFontFamily")).toString().trimmed();
    }
    if (cfg.fontFamily == QStringLiteral("__system__")) {
        cfg.fontFamily.clear();
    } else if (cfg.fontFamily == QStringLiteral("0xProto")) {
        cfg.fontFamily = QStringLiteral("0xProto Nerd Font");
    }

    if (s.contains(QStringLiteral("appearance/fontPointSize"))) {
        cfg.fontPointSize = s.value(QStringLiteral("appearance/fontPointSize"), cfg.fontPointSize).toDouble();
    }

    const QString lang = s.value(QStringLiteral("appearance/language"), QStringLiteral("auto"))
                             .toString()
                             .trimmed()
                             .toLower();
    if (lang == QStringLiteral("es") || lang == QStringLiteral("en") || lang == QStringLiteral("auto")) {
        cfg.language = lang;
    }

    return cfg;
}

void AppearanceSettings::save() const {
    QSettings s;
    s.setValue(QStringLiteral("appearance/themeMode"), static_cast<int>(themeMode));
    s.setValue(QStringLiteral("appearance/accentColor"),
               accentColor.isValid() ? accentColor.name(QColor::HexRgb) : QString());
    s.setValue(QStringLiteral("appearance/fontFamily"), fontFamily);
    s.setValue(QStringLiteral("appearance/fontPointSize"), fontPointSize);
    s.setValue(QStringLiteral("appearance/language"), language);
}

void AppearanceManager::captureSystemDefaults() {
    if (g_captured) {
        return;
    }
    if (auto *app = qobject_cast<QApplication *>(QCoreApplication::instance())) {
        if (app->style()) {
            g_nativeStyleName = app->style()->objectName();
        }
        g_nativePalette = app->palette();
        g_nativeFont = app->font();
        g_captured = true;
    }
}

QString AppearanceManager::nativeStyleName() {
    return g_nativeStyleName;
}

QPalette AppearanceManager::nativePalette() {
    return g_captured ? g_nativePalette : QApplication::palette();
}

QFont AppearanceManager::nativeFont() {
    return g_captured ? g_nativeFont : QApplication::font();
}

QColor AppearanceManager::contrastingTextColor(const QColor &background) {
    if (!background.isValid()) {
        return Qt::white;
    }
    auto linearize = [](double c) {
        return (c <= 0.03928) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
    };
    const double lum = 0.2126 * linearize(background.redF()) +
                       0.7152 * linearize(background.greenF()) +
                       0.0722 * linearize(background.blueF());
    return (lum > 0.36) ? QColor(18, 20, 26) : QColor(250, 250, 252);
}

QPalette AppearanceManager::buildPalette(ThemeMode mode,
                                         const QColor &accentColor,
                                         const QPalette &nativePal) {
    QPalette pal = (mode == ThemeMode::System)
                       ? nativePal
                       : makePaletteFromSpec(specForTheme(mode));

    if (accentColor.isValid()) {
        applyAccentToPalette(pal, accentColor);
    }
    return pal;
}

void AppearanceManager::apply(const AppearanceSettings &cfg) {
    auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
    if (!app) {
        return;
    }
    captureSystemDefaults();

    // 1. Style: keep native Qt style (e.g., KDE Breeze on Linux, Windows11/Vista on Windows)
    // unless the user explicitly selects the built-in Dark or Light Fusion theme.
    if (cfg.themeMode == ThemeMode::System) {
        if (g_styleOverridden && !g_nativeStyleName.isEmpty()) {
            if (QStyle *nativeStyle = QStyleFactory::create(g_nativeStyleName)) {
                app->setStyle(nativeStyle);
            }
            g_styleOverridden = false;
        }
    } else {
        if (QStyle *fusion = QStyleFactory::create(QStringLiteral("Fusion"))) {
            app->setStyle(fusion);
            g_styleOverridden = true;
        }
    }

    // 2. Palette & accent color: on System theme without custom accent, leave Qt's native palette untouched!
    if (cfg.themeMode == ThemeMode::System && !cfg.accentColor.isValid()) {
        if (g_paletteOverridden) {
            app->setPalette(QPalette());
            g_paletteOverridden = false;
        }
    } else {
        const QPalette baseNative = (cfg.themeMode == ThemeMode::System) ? g_nativePalette : QPalette();
        const QPalette pal = buildPalette(cfg.themeMode, cfg.accentColor, baseNative);
        app->setPalette(pal);
        g_paletteOverridden = true;
    }

    // 3. Font: untouched on Linux unless user chooses a custom font; 0xProto Nerd Font by default on Windows.
    if (cfg.fontFamily.isEmpty()) {
        if (g_fontOverridden) {
            app->setFont(g_nativeFont);
            g_fontOverridden = false;
        }
    } else {
        QFont f(cfg.fontFamily);
        const double pt = (cfg.fontPointSize > 0.0)
                              ? std::clamp(cfg.fontPointSize, 7.5, 20.0)
                              : (g_nativeFont.pointSizeF() > 0.0 ? g_nativeFont.pointSizeF() : 9.5);
        f.setPointSizeF(pt);
        app->setFont(f);
        g_fontOverridden = true;
    }

    // Refresh widgets cleanly
    for (QWidget *w : QApplication::allWidgets()) {
        w->updateGeometry();
        w->update();
    }
}

QString AppearanceManager::resolveEffectiveLanguage(const QString &languageSetting) {
    const QString norm = languageSetting.trimmed().toLower();
    if (norm == QStringLiteral("es") || norm == QStringLiteral("en")) {
        return norm;
    }
    const QLocale sys = QLocale::system();
    if (sys.language() == QLocale::Spanish) {
        return QStringLiteral("es");
    }
    return QStringLiteral("en");
}

bool AppearanceManager::installTranslator(QCoreApplication &app, const QString &languageSetting) {
    if (g_appTranslator) {
        app.removeTranslator(g_appTranslator);
        delete g_appTranslator;
        g_appTranslator = nullptr;
    }

    const QString lang = resolveEffectiveLanguage(languageSetting);
    if (lang == QStringLiteral("es")) {
        // Source language is Spanish; no translator needed
        return true;
    }

    auto *translator = new QTranslator(&app);
    if (translator->load(QStringLiteral(":/i18n/music-player-qt_%1.qm").arg(lang))) {
        app.installTranslator(translator);
        g_appTranslator = translator;
        return true;
    }
    delete translator;
    return false;
}

QList<ThemePreset> AppearanceManager::themePresets() {
    auto entry = [](ThemeMode mode, const QString &name) -> ThemePreset {
        if (mode == ThemeMode::System) {
            const QPalette nat = nativePalette();
            return {mode, name, nat.color(QPalette::Window), nat.color(QPalette::Highlight)};
        }
        const ThemePaletteSpec spec = specForTheme(mode);
        return {mode, name, spec.window, spec.defaultAccent};
    };

    return {
        entry(ThemeMode::System,          QCoreApplication::translate("AppearanceManager", "Sistema (nativo — recomendado en Linux/KDE)")),
        entry(ThemeMode::BreezeDark,      QStringLiteral("Breeze Dark (KDE Plasma)")),
        entry(ThemeMode::BreezeLight,     QStringLiteral("Breeze Light (KDE Plasma)")),
        entry(ThemeMode::CatppuccinMocha, QStringLiteral("Catppuccin Mocha")),
        entry(ThemeMode::CatppuccinLatte, QStringLiteral("Catppuccin Latte")),
        entry(ThemeMode::Nordic,          QStringLiteral("Nordic (Nord)")),
        entry(ThemeMode::Dracula,         QStringLiteral("Dracula")),
        entry(ThemeMode::Sweet,           QStringLiteral("Sweet (KDE Plasma)")),
        entry(ThemeMode::GruvboxDark,     QStringLiteral("Gruvbox Dark")),
        entry(ThemeMode::TokyoNight,      QStringLiteral("Tokyo Night")),
        entry(ThemeMode::Dark,            QCoreApplication::translate("AppearanceManager", "Oscuro (Fusion)")),
        entry(ThemeMode::Light,           QCoreApplication::translate("AppearanceManager", "Claro (Fusion)"))
    };
}

QList<AccentPreset> AppearanceManager::accentPresets() {
    return {
        {QCoreApplication::translate("AppearanceManager", "Púrpura"),   QColor(QStringLiteral("#8e5ce6"))},
        {QCoreApplication::translate("AppearanceManager", "Azul"),      QColor(QStringLiteral("#3daee9"))},
        {QCoreApplication::translate("AppearanceManager", "Esmeralda"), QColor(QStringLiteral("#27ae60"))},
        {QCoreApplication::translate("AppearanceManager", "Turquesa"),  QColor(QStringLiteral("#00b894"))},
        {QCoreApplication::translate("AppearanceManager", "Ámbar"),     QColor(QStringLiteral("#e67e22"))},
        {QCoreApplication::translate("AppearanceManager", "Rosa"),      QColor(QStringLiteral("#e84393"))},
        {QCoreApplication::translate("AppearanceManager", "Carmesí"),   QColor(QStringLiteral("#e74c3c"))}
    };
}

} // namespace music
