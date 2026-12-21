#include "core/LibraryScanner.h"

#include "core/MetadataReader.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QtConcurrent/QtConcurrentRun>
#include <cstdlib>

namespace music {

LibraryScanner::LibraryScanner(QObject *parent)
    : QObject(parent) {}

LibraryScanner::~LibraryScanner() {
    cancel();
}

void LibraryScanner::cancel() {
    m_cancel.store(true);
}

void LibraryScanner::startScan(const QStringList &folders,
                               const QHash<QString, qint64> &existingTimestamps,
                               const QString &coverCacheDir) {
    if (m_scanning.exchange(true)) {
        return;
    }
    m_cancel.store(false);
    emit scanStarted();

    const QString cacheDir = coverCacheDir.isEmpty() ? MetadataReader::defaultCoverCacheDir() : coverCacheDir;

    (void)QtConcurrent::run([this, folders, existingTimestamps, cacheDir]() {
        QStringList scannedFolders;
        QStringList allFiles;
        QSet<QString> foundSet;

        for (const auto &folder : folders) {
            if (m_cancel.load()) break;
            const QString cleanFolder = QDir::cleanPath(QDir(folder).absolutePath());
            const QFileInfo dirFi(cleanFolder);
            if (!dirFi.exists() || !dirFi.isDir() || !dirFi.isReadable()) {
                continue;
            }
            scannedFolders.append(cleanFolder);

            QDirIterator it(cleanFolder, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
            while (it.hasNext() && !m_cancel.load()) {
                const QString path = QDir::cleanPath(QFileInfo(it.next()).absoluteFilePath());
                if (isSupportedAudioFile(path)) {
                    allFiles.append(path);
                    foundSet.insert(path);
                }
            }
        }

        const int total = static_cast<int>(allFiles.size());
        int updatedCount = 0;
        QList<Track> batch;
        batch.reserve(40);

        for (int i = 0; i < total && !m_cancel.load(); ++i) {
            const QString &path = allFiles[i];
            const qint64 mtime = QFileInfo(path).lastModified().toSecsSinceEpoch();

            // Allow up to 2s tolerance for FAT32/exFAT cross-platform mtime granularity
            if (existingTimestamps.contains(path)) {
                const qint64 prevMtime = existingTimestamps.value(path);
                if (prevMtime > 0 && std::llabs(prevMtime - mtime) <= 2) {
                    if ((i % 25) == 0 || i + 1 == total) {
                        emit scanProgress(i + 1, total, path);
                    }
                    continue;
                }
            }

            Track t = MetadataReader::readTrack(path, cacheDir);
            batch.append(t);
            ++updatedCount;

            if (batch.size() >= 30) {
                emit tracksBatchReady(batch);
                batch.clear();
            }

            if ((i % 10) == 0 || i + 1 == total) {
                emit scanProgress(i + 1, total, path);
            }
        }

        if (!batch.isEmpty()) {
            emit tracksBatchReady(batch);
        }

        const bool cancelled = m_cancel.load();
        m_scanning.store(false);
        emit scanFinished(scannedFolders, foundSet, updatedCount, cancelled);
    });
}

} // namespace music
