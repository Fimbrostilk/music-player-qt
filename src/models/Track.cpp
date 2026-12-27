#include "models/Track.h"

#include <QCoreApplication>
#include <QFileInfo>

namespace music {

QString formatDurationMs(qint64 ms) {
    if (ms <= 0) {
        return QStringLiteral("0:00");
    }
    const qint64 totalSec = ms / 1000;
    const qint64 hours = totalSec / 3600;
    const qint64 mins = (totalSec % 3600) / 60;
    const qint64 secs = totalSec % 60;

    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hours)
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(mins)
        .arg(secs, 2, 10, QLatin1Char('0'));
}

QStringList supportedAudioExtensions() {
    static const QStringList exts = {
        QStringLiteral("mp3"),
        QStringLiteral("flac"),
        QStringLiteral("opus"),
        QStringLiteral("ogg"),
        QStringLiteral("oga"),
        QStringLiteral("m4a"),
        QStringLiteral("aac"),
        QStringLiteral("wav"),
        QStringLiteral("wv"),
        QStringLiteral("wma"),
        QStringLiteral("ape"),
        QStringLiteral("aiff"),
        QStringLiteral("aif")
    };
    return exts;
}

bool isSupportedAudioFile(const QString &filePath) {
    const QString ext = QFileInfo(filePath).suffix().toLower();
    return supportedAudioExtensions().contains(ext);
}

QString Track::displayTitle() const {
    if (!title.trimmed().isEmpty()) {
        return title.trimmed();
    }
    return QFileInfo(filePath).completeBaseName();
}

QString Track::displayArtist() const {
    if (!artist.trimmed().isEmpty()) {
        return artist.trimmed();
    }
    return QCoreApplication::translate("music::Track", "Artista desconocido");
}

QString Track::displayAlbum() const {
    if (!album.trimmed().isEmpty()) {
        return album.trimmed();
    }
    return QCoreApplication::translate("music::Track", "Álbum desconocido");
}

QString Track::formattedDuration() const {
    return formatDurationMs(durationMs);
}

QString Track::formatBadge() const {
    const QString ext = QFileInfo(filePath).suffix().toUpper();
    if (bitrate > 0) {
        return QStringLiteral("%1 • %2 kbps").arg(ext).arg(bitrate);
    }
    return ext;
}

} // namespace music
