#pragma once

#include "models/Track.h"

#include <QImage>
#include <QString>
#include <optional>

namespace music {

struct MetadataEdit {
    std::optional<QString> title;
    std::optional<QString> artist;
    std::optional<QString> album;
    std::optional<QString> albumArtist;
    std::optional<QString> genre;
    std::optional<int> year;
    std::optional<int> trackNumber;
    QString replaceCoverPath; // Non-empty: embed this image file as Front Cover
    bool removeCover = false; // True: remove embedded pictures
};

class MetadataReader {
public:
    static Track readTrack(const QString &filePath, const QString &coverCacheDir = QString());
    static bool writeTrackMetadata(const QString &filePath,
                                   const MetadataEdit &edit,
                                   QString *errorOut = nullptr);
    static QString readEmbeddedLyrics(const QString &filePath);
    static QString findFolderCover(const QString &audioFilePath);
    static QString defaultCoverCacheDir();
};

} // namespace music
