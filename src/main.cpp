#include "models/Track.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("music-player-qt"));
    app.setApplicationDisplayName(QStringLiteral("Music Player Qt"));
    app.setApplicationVersion(QStringLiteral("1.0.0"));
    app.setOrganizationName(QStringLiteral("music-player-qt"));
    app.setWindowIcon(QIcon(QStringLiteral(":/app_icon.svg")));

    qRegisterMetaType<music::Track>("music::Track");
    qRegisterMetaType<QList<music::Track>>("QList<music::Track>");
    qRegisterMetaType<music::RepeatMode>("music::RepeatMode");

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Reproductor de música nativo en Qt6"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("files"),
                                 QStringLiteral("Archivos de audio, carpetas o playlists M3U opcionales."),
                                 QStringLiteral("[files...]"));
    parser.process(app);

    music::MainWindow window;
    window.show();

    const QStringList args = parser.positionalArguments();
    if (!args.isEmpty()) {
        window.openPaths(args);
    }

    return app.exec();
}
