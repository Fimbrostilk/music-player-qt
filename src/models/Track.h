#pragma once

#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>

namespace music {

enum class RepeatMode {
    Off = 0,
    RepeatAll = 1,
    RepeatOne = 2
};

struct Track {
    qint64 id = -1;
    QString filePath;
    QString title;
    QString artist;
    QString album;
    QString albumArtist;
    QString genre;
    int year = 0;
    int trackNumber = 0;
    qint64 durationMs = 0;
    int bitrate = 0;    // kbps
    int sampleRate = 0; // Hz
    bool favorite = false;
    int playCount = 0;
    qint64 lastModified = 0; // epoch secs
    QString coverPath;       // local cached or folder image path

    QString displayTitle() const;
    QString displayArtist() const;
    QString displayAlbum() const;
    QString formattedDuration() const;
    QString formatBadge() const;
};

struct Playlist {
    qint64 id = -1;
    QString name;
    int trackCount = 0;
};

struct AlbumSummary {
    QString album;
    QString artist;
    int year = 0;
    int trackCount = 0;
    qint64 totalDurationMs = 0;
    QString coverPath;
};

struct ArtistSummary {
    QString artist;
    int trackCount = 0;
    int albumCount = 0;
};

struct LrcLine {
    qint64 timeMs = 0;
    QString text;
};

struct LyricsData {
    bool isSynced = false;
    QList<LrcLine> lines;
    QString plainText;
    QString sourcePath;

    bool isEmpty() const {
        return lines.isEmpty() && plainText.trimmed().isEmpty();
    }
};

QString formatDurationMs(qint64 ms);
bool isSupportedAudioFile(const QString &filePath);
QStringList supportedAudioExtensions();

} // namespace music

Q_DECLARE_METATYPE(music::Track)
Q_DECLARE_METATYPE(QList<music::Track>)
Q_DECLARE_METATYPE(music::RepeatMode)
