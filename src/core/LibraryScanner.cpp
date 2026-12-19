#include "core/LibraryScanner.h"

#include "core/MetadataReader.h"

#include <QDirIterator>
#include <QFileInfo>
#include <QtConcurrent/QtConcurrentRun>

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
        QStringList allFiles;
        QSet<QString> foundSet;

        for (const auto &folder : folders) {
            if (m_cancel.load()) break;
            QDirIterator it(folder, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
            while (it.hasNext() && !m_cancel.load()) {
                const QString path = QFileInfo(it.next()).absoluteFilePath();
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

            if (existingTimestamps.contains(path) && existingTimestamps.value(path) == mtime) {
                if ((i % 25) == 0 || i + 1 == total) {
                    emit scanProgress(i + 1, total, path);
                }
                continue;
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

        m_scanning.store(false);
        emit scanFinished(folders, foundSet, updatedCount);
    });
}

} // namespace music
