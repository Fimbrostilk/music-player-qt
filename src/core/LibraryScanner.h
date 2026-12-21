#pragma once

#include "models/Track.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <atomic>

namespace music {

class LibraryScanner : public QObject {
    Q_OBJECT

public:
    explicit LibraryScanner(QObject *parent = nullptr);
    ~LibraryScanner() override;

    bool isScanning() const { return m_scanning.load(); }

    void startScan(const QStringList &folders,
                   const QHash<QString, qint64> &existingTimestamps,
                   const QString &coverCacheDir = QString());
    void cancel();

signals:
    void scanStarted();
    void scanProgress(int current, int total, const QString &currentFile);
    void tracksBatchReady(const QList<music::Track> &batch);
    void scanFinished(const QStringList &scannedFolders,
                      const QSet<QString> &allFoundPaths,
                      int updatedCount,
                      bool cancelled = false);

private:
    std::atomic<bool> m_scanning{false};
    std::atomic<bool> m_cancel{false};
};

} // namespace music
