#include "core/LyricsParser.h"

#include "core/MetadataReader.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <algorithm>

namespace music {

LyricsData LyricsParser::parseLrcText(const QString &content, const QString &sourcePath) {
    LyricsData data;
    data.sourcePath = sourcePath;

    if (content.trimmed().isEmpty()) {
        return data;
    }

    // Check for optional [offset:+/-ms] tag
    qint64 offsetMs = 0;
    static const QRegularExpression offsetRe(QStringLiteral(R"re(\[offset\s*:\s*([+-]?\d+)\])re"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (const auto m = offsetRe.match(content); m.hasMatch()) {
        offsetMs = m.captured(1).toLongLong();
    }

    static const QRegularExpression timeTagRe(QStringLiteral(R"re(\[(\d{1,3}):(\d{2})(?:[.:](\d{1,3}))?\])re"));

    const QStringList rawLines = content.split(QLatin1Char('\n'));
    for (QString rawLine : rawLines) {
        rawLine = rawLine.trimmed();
        if (rawLine.isEmpty()) continue;

        QList<qint64> timestamps;
        auto it = timeTagRe.globalMatch(rawLine);
        while (it.hasNext()) {
            const auto match = it.next();
            const qint64 mins = match.captured(1).toLongLong();
            const qint64 secs = match.captured(2).toLongLong();
            qint64 fracMs = 0;
            const QString frac = match.captured(3);
            if (frac.length() == 1) {
                fracMs = frac.toLongLong() * 100;
            } else if (frac.length() == 2) {
                fracMs = frac.toLongLong() * 10;
            } else if (frac.length() == 3) {
                fracMs = frac.toLongLong();
            }
            const qint64 t = std::max<qint64>(0, mins * 60000 + secs * 1000 + fracMs - offsetMs);
            timestamps.append(t);
        }

        if (!timestamps.isEmpty()) {
            QString lyricText = rawLine;
            lyricText.remove(timeTagRe);
            lyricText = lyricText.trimmed();
            for (qint64 ts : timestamps) {
                data.lines.append(LrcLine{ts, lyricText});
            }
        }
    }

    if (!data.lines.isEmpty()) {
        std::stable_sort(data.lines.begin(), data.lines.end(),
                         [](const LrcLine &a, const LrcLine &b) { return a.timeMs < b.timeMs; });
        data.isSynced = true;
    } else {
        data.isSynced = false;
        data.plainText = content.trimmed();
    }

    return data;
}

LyricsData LyricsParser::loadFromFile(const QString &filePath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    const QString text = QString::fromUtf8(f.readAll());
    return parseLrcText(text, filePath);
}

LyricsData LyricsParser::findForTrack(const QString &audioFilePath) {
    const QFileInfo fi(audioFilePath);
    const QString base = fi.absoluteDir().filePath(fi.completeBaseName());

    // 1. Companion .lrc file
    const QString lrcPath = base + QStringLiteral(".lrc");
    if (QFileInfo::exists(lrcPath)) {
        auto parsed = loadFromFile(lrcPath);
        if (!parsed.isEmpty()) return parsed;
    }

    // 2. Companion .txt file
    const QString txtPath = base + QStringLiteral(".txt");
    if (QFileInfo::exists(txtPath)) {
        auto parsed = loadFromFile(txtPath);
        if (!parsed.isEmpty()) return parsed;
    }

    // 3. Embedded lyrics in audio tags (might even be LRC formatted!)
    const QString embedded = MetadataReader::readEmbeddedLyrics(audioFilePath);
    if (!embedded.isEmpty()) {
        return parseLrcText(embedded, QCoreApplication::translate("LyricsParser", "Metadatos incrustados"));
    }

    return {};
}

int LyricsParser::activeLineIndex(const QList<LrcLine> &lines, qint64 positionMs) {
    if (lines.isEmpty() || positionMs < lines.first().timeMs) {
        return -1;
    }
    auto it = std::upper_bound(
        lines.cbegin(), lines.cend(), positionMs,
        [](qint64 pos, const LrcLine &line) { return pos < line.timeMs; });
    const int idx = static_cast<int>(std::distance(lines.cbegin(), it)) - 1;
    return std::clamp(idx, 0, static_cast<int>(lines.size()) - 1);
}

} // namespace music
