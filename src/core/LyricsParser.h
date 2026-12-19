#pragma once

#include "models/Track.h"

#include <QString>

namespace music {

class LyricsParser {
public:
    static LyricsData parseLrcText(const QString &content, const QString &sourcePath = QString());
    static LyricsData loadFromFile(const QString &filePath);
    static LyricsData findForTrack(const QString &audioFilePath);
    static int activeLineIndex(const QList<LrcLine> &lines, qint64 positionMs);
};

} // namespace music
