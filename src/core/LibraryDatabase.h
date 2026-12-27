#pragma once

#include "models/Track.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace music {

class LibraryDatabase : public QObject {
    Q_OBJECT

public:
    explicit LibraryDatabase(QObject *parent = nullptr);
    ~LibraryDatabase() override;

    bool open(const QString &dbFilePath = QString());
    void close();
    bool isOpen() const;

    // Library folders
    QStringList libraryFolders() const;
    bool addLibraryFolder(const QString &folderPath);
    bool removeLibraryFolder(const QString &folderPath);

    // Portable per-folder library database (.music-player-qt.db inside each library directory)
    static QString portableDatabaseFileName();
    static QString portableDatabasePath(const QString &folderPath);
    static bool isPathUnderFolder(const QString &filePath, const QString &folderPath);
    static bool pathsEqual(const QString &pathA, const QString &pathB);
    bool isFolderAccessible(const QString &folderPath) const;
    QStringList accessibleLibraryFolders() const;
    QStringList offlineLibraryFolders() const;
    int importPortableDatabase(const QString &folderPath, const QString &coverCacheDir = QString());
    bool savePortableDatabase(const QString &folderPath, const QString &coverCacheDir = QString());
    int syncFolderWithPortableDatabase(const QString &folderPath, const QString &coverCacheDir = QString());
    void saveAllAccessiblePortableDatabases(const QString &coverCacheDir = QString());
    void setAsyncPortableSync(bool enabled);
    void flushPendingPortableSync();

    // Track indexing & queries
    QHash<QString, qint64> indexedTrackTimestamps() const;
    bool upsertTracks(const QList<Track> &tracks);
    qint64 upsertTrack(const Track &track);
    int removeTracksNotInSet(const QStringList &folders, const QSet<QString> &existingPaths);
    int renameTrackPaths(const QString &oldPath, const QString &newPath);

    QList<Track> queryTracks(const QString &search = QString(),
                             const QString &artist = QString(),
                             const QString &album = QString(),
                             bool favoritesOnly = false) const;
    std::optional<Track> trackById(qint64 id) const;
    std::optional<Track> trackByPath(const QString &filePath) const;

    QList<ArtistSummary> artists(const QString &search = QString()) const;
    QList<AlbumSummary> albums(const QString &artistFilter = QString(),
                               const QString &search = QString()) const;

    bool setFavorite(qint64 trackId, bool favorite);
    bool incrementPlayCount(qint64 trackId);

    // Playlists
    QList<Playlist> playlists() const;
    qint64 createPlaylist(const QString &name);
    bool renamePlaylist(qint64 playlistId, const QString &newName);
    bool deletePlaylist(qint64 playlistId);
    bool addTracksToPlaylist(qint64 playlistId, const QList<qint64> &trackIds);
    bool removeTrackFromPlaylist(qint64 playlistId, int position);
    QList<Track> playlistTracks(qint64 playlistId, const QString &search = QString()) const;

    // M3U / M3U8 support
    static bool exportM3U(const QString &m3uFilePath, const QList<Track> &tracks);
    QList<Track> importM3U(const QString &m3uFilePath, const QString &coverCacheDir = QString());

signals:
    void libraryChanged();
    void playlistsChanged();

private:
    bool createTables();
    static Track trackFromQuery(const class QSqlQuery &q);
    static QString normalizeFolderPath(const QString &folderPath);
    QString owningLibraryFolder(const QString &filePath) const;
    int trackCountInFolder(const QString &folderPath) const;
    qint64 folderPortableMtime(const QString &folderPath) const;
    void setFolderPortableMtime(const QString &folderPath, qint64 mtimeSecs);
    void updatePortableTrackFlag(const QString &filePath, const QString &column, const QVariant &value);
    void syncPlaylistsToAccessiblePortableDatabases();
    void enqueuePortableTask(std::function<void()> task);
    void stopPortableWorker();

    QString m_connectionName;
    QString m_dbPath;

    bool m_asyncPortableSync = false;
    std::mutex m_portableMutex;
    std::condition_variable m_portableCv;
    std::deque<std::function<void()>> m_portableQueue;
    bool m_portableBusy = false;
    bool m_portableStop = false;
    std::thread m_portableWorker;
};

} // namespace music
