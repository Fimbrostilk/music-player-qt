#pragma once

#include "models/Track.h"

#include <QImage>
#include <QString>

namespace music {

class MetadataReader {
public:
    static Track readTrack(const QString &filePath, const QString &coverCacheDir = QString());
    static QString readEmbeddedLyrics(const QString &filePath);
    static QString findFolderCover(const QString &audioFilePath);
    static QString defaultCoverCacheDir();
};

} // namespace music
