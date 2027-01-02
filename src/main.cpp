#include "models/Track.h"

#ifdef Q_OS_ANDROID
#include "mobile/MobileBackend.h"

#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#else
#include "ui/AppearanceManager.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QIcon>
#endif

int main(int argc, char *argv[]) {
#ifdef Q_OS_ANDROID
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("music-player-qt"));
    app.setApplicationDisplayName(QStringLiteral("Music Player Qt"));
    app.setApplicationVersion(QStringLiteral("2.0.0"));
    app.setOrganizationName(QStringLiteral("music-player-qt"));
    app.setWindowIcon(QIcon(QStringLiteral(":/app_icon.svg")));

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    qRegisterMetaType<music::Track>("music::Track");
    qRegisterMetaType<QList<music::Track>>("QList<music::Track>");
    qRegisterMetaType<music::RepeatMode>("music::RepeatMode");
    qmlRegisterUncreatableType<music::TrackListModel>(
        "MusicPlayer", 1, 0, "TrackListModel", QStringLiteral("Owned by MobileBackend"));

    music::MobileBackend backend;

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("backend"), &backend);
    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return -1;
    }

    return app.exec();
#else
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("music-player-qt"));
    app.setApplicationDisplayName(QStringLiteral("Music Player Qt"));
    app.setApplicationVersion(QStringLiteral("2.0.0"));
    app.setOrganizationName(QStringLiteral("music-player-qt"));
    app.setWindowIcon(QIcon(QStringLiteral(":/app_icon.svg")));

    // Capture true native Qt style, palette & font BEFORE applying any user overrides
    music::AppearanceManager::captureSystemDefaults();

    const music::AppearanceSettings appearance = music::AppearanceSettings::load();
    music::AppearanceManager::installTranslator(app, appearance.language);
    music::AppearanceManager::apply(appearance);

    qRegisterMetaType<music::Track>("music::Track");
    qRegisterMetaType<QList<music::Track>>("QList<music::Track>");
    qRegisterMetaType<music::RepeatMode>("music::RepeatMode");

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QCoreApplication::translate("main", "Reproductor de música nativo en Qt6"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(
        QStringLiteral("files"),
        QCoreApplication::translate("main", "Archivos de audio, carpetas o playlists M3U opcionales."),
        QStringLiteral("[files...]"));
    parser.process(app);

    music::MainWindow window;
    window.show();

    const QStringList args = parser.positionalArguments();
    if (!args.isEmpty()) {
        window.openPaths(args);
    }

    return app.exec();
#endif
}
