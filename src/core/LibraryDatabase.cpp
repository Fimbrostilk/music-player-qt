#include "core/LibraryDatabase.h"

#include "core/MetadataReader.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>
#include <QUuid>
#include <QVariant>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace music {

namespace {
inline QString nonNull(const QString &s) {
    return s.isNull() ? QStringLiteral("") : s;
}

void markFileHiddenOnWindows(const QString &filePath) {
#ifdef Q_OS_WIN
    const QString nativePath = QDir::toNativeSeparators(filePath);
    const wchar_t *wpath = reinterpret_cast<const wchar_t *>(nativePath.utf16());
    const DWORD attrs = GetFileAttributesW(wpath);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_HIDDEN) == 0) {
        SetFileAttributesW(wpath, attrs | FILE_ATTRIBUTE_HIDDEN);
    }
#else
    Q_UNUSED(filePath);
#endif
}
} // namespace

LibraryDatabase::LibraryDatabase(QObject *parent)
    : QObject(parent)
    , m_connectionName(QStringLiteral("music_db_") + QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

LibraryDatabase::~LibraryDatabase() {
    close();
    stopPortableWorker();
}

bool LibraryDatabase::open(const QString &dbFilePath) {
    close();

    if (dbFilePath.isEmpty()) {
        const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QDir().mkpath(dataDir);
        m_dbPath = QDir(dataDir).filePath(QStringLiteral("library.db"));
    } else {
        QFileInfo fi(dbFilePath);
        QDir().mkpath(fi.absolutePath());
        m_dbPath = dbFilePath;
    }

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    db.setDatabaseName(m_dbPath);
    if (!db.open()) {
        return false;
    }

    QSqlQuery pragma(db);
    pragma.exec(QStringLiteral("PRAGMA foreign_keys = ON;"));
    pragma.exec(QStringLiteral("PRAGMA journal_mode = WAL;"));

    return createTables();
}

void LibraryDatabase::close() {
    flushPendingPortableSync();
    if (QSqlDatabase::contains(m_connectionName)) {
        {
            QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
            if (db.isOpen()) {
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

bool LibraryDatabase::isOpen() const {
    return QSqlDatabase::contains(m_connectionName) &&
           QSqlDatabase::database(m_connectionName, false).isOpen();
}

bool LibraryDatabase::createTables() {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);

    const QStringList stmts = {
        QStringLiteral(R"sql(
            CREATE TABLE IF NOT EXISTS library_folders (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                path TEXT NOT NULL UNIQUE,
                portable_mtime INTEGER NOT NULL DEFAULT 0
            )
        )sql"),
        QStringLiteral(R"sql(
            CREATE TABLE IF NOT EXISTS tracks (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                file_path TEXT NOT NULL UNIQUE,
                title TEXT NOT NULL,
                artist TEXT NOT NULL DEFAULT '',
                album TEXT NOT NULL DEFAULT '',
                album_artist TEXT NOT NULL DEFAULT '',
                genre TEXT NOT NULL DEFAULT '',
                year INTEGER NOT NULL DEFAULT 0,
                track_number INTEGER NOT NULL DEFAULT 0,
                duration_ms INTEGER NOT NULL DEFAULT 0,
                bitrate INTEGER NOT NULL DEFAULT 0,
                sample_rate INTEGER NOT NULL DEFAULT 0,
                favorite INTEGER NOT NULL DEFAULT 0,
                play_count INTEGER NOT NULL DEFAULT 0,
                last_modified INTEGER NOT NULL DEFAULT 0,
                cover_path TEXT NOT NULL DEFAULT ''
            )
        )sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_tracks_artist ON tracks(artist)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_tracks_album_artist ON tracks(album_artist)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_tracks_album ON tracks(album)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_tracks_fav ON tracks(favorite)"),
        QStringLiteral(R"sql(
            CREATE TABLE IF NOT EXISTS playlists (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                name TEXT NOT NULL UNIQUE
            )
        )sql"),
        QStringLiteral(R"sql(
            CREATE TABLE IF NOT EXISTS playlist_tracks (
                playlist_id INTEGER NOT NULL,
                track_id INTEGER NOT NULL,
                position INTEGER NOT NULL,
                FOREIGN KEY(playlist_id) REFERENCES playlists(id) ON DELETE CASCADE,
                FOREIGN KEY(track_id) REFERENCES tracks(id) ON DELETE CASCADE
            )
        )sql"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_pt_playlist ON playlist_tracks(playlist_id, position)")
    };

    for (const auto &sql : stmts) {
        if (!q.exec(sql)) {
            return false;
        }
    }

    // Schema migration v2: re-read ALBUM_ARTIST tags on previously scanned tracks
    int userVersion = 0;
    if (q.exec(QStringLiteral("PRAGMA user_version")) && q.next()) {
        userVersion = q.value(0).toInt();
    }
    if (userVersion < 2) {
        q.exec(QStringLiteral("UPDATE tracks SET last_modified = 0"));
        q.exec(QStringLiteral("PRAGMA user_version = 2"));
    }

    // Schema migration v3: add portable_mtime tracking column to library_folders
    if (userVersion < 3) {
        bool hasPortableMtime = false;
        if (q.exec(QStringLiteral("PRAGMA table_info(library_folders)"))) {
            while (q.next()) {
                if (q.value(1).toString() == QStringLiteral("portable_mtime")) {
                    hasPortableMtime = true;
                    break;
                }
            }
        }
        if (!hasPortableMtime) {
            q.exec(QStringLiteral("ALTER TABLE library_folders ADD COLUMN portable_mtime INTEGER NOT NULL DEFAULT 0"));
        }
        q.exec(QStringLiteral("PRAGMA user_version = 3"));
    }

    return true;
}

Track LibraryDatabase::trackFromQuery(const QSqlQuery &q) {
    Track t;
    t.id = q.value(0).toLongLong();
    t.filePath = q.value(1).toString();
    t.title = q.value(2).toString();
    t.artist = q.value(3).toString();
    t.album = q.value(4).toString();
    t.albumArtist = q.value(5).toString();
    t.genre = q.value(6).toString();
    t.year = q.value(7).toInt();
    t.trackNumber = q.value(8).toInt();
    t.durationMs = q.value(9).toLongLong();
    t.bitrate = q.value(10).toInt();
    t.sampleRate = q.value(11).toInt();
    t.favorite = q.value(12).toInt() != 0;
    t.playCount = q.value(13).toInt();
    t.lastModified = q.value(14).toLongLong();
    t.coverPath = q.value(15).toString();
    return t;
}

QString LibraryDatabase::normalizeFolderPath(const QString &folderPath) {
    if (folderPath.trimmed().isEmpty()) {
        return QString();
    }
    return QDir::cleanPath(QDir(folderPath).absolutePath());
}

bool LibraryDatabase::pathsEqual(const QString &pathA, const QString &pathB) {
    const QString cleanA = QDir::cleanPath(pathA);
    const QString cleanB = QDir::cleanPath(pathB);
#ifdef Q_OS_WIN
    return cleanA.compare(cleanB, Qt::CaseInsensitive) == 0;
#else
    return cleanA == cleanB;
#endif
}

bool LibraryDatabase::isPathUnderFolder(const QString &filePath, const QString &folderPath) {
    const QString cleanFile = QDir::cleanPath(filePath);
    const QString cleanFolder = normalizeFolderPath(folderPath);
    if (cleanFile.isEmpty() || cleanFolder.isEmpty()) {
        return false;
    }
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    if (cleanFile.compare(cleanFolder, cs) == 0) {
        return true;
    }
    const QString prefix = cleanFolder.endsWith(QLatin1Char('/'))
                               ? cleanFolder
                               : (cleanFolder + QLatin1Char('/'));
    return cleanFile.startsWith(prefix, cs);
}

QString LibraryDatabase::portableDatabaseFileName() {
    return QStringLiteral(".music-player-qt.db");
}

QString LibraryDatabase::portableDatabasePath(const QString &folderPath) {
    const QString clean = normalizeFolderPath(folderPath);
    if (clean.isEmpty()) return QString();
    return QDir(clean).filePath(portableDatabaseFileName());
}

QString LibraryDatabase::owningLibraryFolder(const QString &filePath) const {
    QString bestMatch;
    for (const QString &folder : libraryFolders()) {
        if (isPathUnderFolder(filePath, folder) && folder.size() > bestMatch.size()) {
            bestMatch = folder;
        }
    }
    return bestMatch;
}

int LibraryDatabase::trackCountInFolder(const QString &folderPath) const {
    const QString clean = normalizeFolderPath(folderPath);
    if (clean.isEmpty()) return 0;

    int count = 0;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT file_path FROM tracks"))) {
        while (q.next()) {
            if (isPathUnderFolder(q.value(0).toString(), clean)) {
                ++count;
            }
        }
    }
    return count;
}

qint64 LibraryDatabase::folderPortableMtime(const QString &folderPath) const {
    const QString clean = normalizeFolderPath(folderPath);
    if (clean.isEmpty()) return 0;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT portable_mtime FROM library_folders WHERE path = ?"));
    q.bindValue(0, clean);
    if (q.exec() && q.next()) {
        return q.value(0).toLongLong();
    }
    return 0;
}

void LibraryDatabase::setFolderPortableMtime(const QString &folderPath, qint64 mtimeSecs) {
    const QString clean = normalizeFolderPath(folderPath);
    if (clean.isEmpty()) return;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE library_folders SET portable_mtime = ? WHERE path = ?"));
    q.bindValue(0, mtimeSecs);
    q.bindValue(1, clean);
    q.exec();
}

bool LibraryDatabase::isFolderAccessible(const QString &folderPath) const {
    const QString clean = normalizeFolderPath(folderPath);
    if (clean.isEmpty()) return false;

    const QFileInfo fi(clean);
    if (!fi.exists() || !fi.isDir() || !fi.isReadable()) {
        return false;
    }

    // If our portable database file is present inside the folder, the volume is definitely mounted.
    if (QFileInfo::exists(portableDatabasePath(clean))) {
        return true;
    }

    // Guard against unmounted mountpoints that remain on disk as empty directories:
    // if the directory is completely empty and we previously indexed tracks under it, treat as offline.
    const QDir dir(clean);
    const bool completelyEmpty =
        dir.entryList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden).isEmpty();
    if (completelyEmpty && trackCountInFolder(clean) > 0) {
        return false;
    }

    return true;
}

QStringList LibraryDatabase::accessibleLibraryFolders() const {
    QStringList out;
    for (const QString &folder : libraryFolders()) {
        if (isFolderAccessible(folder)) {
            out.append(folder);
        }
    }
    return out;
}

QStringList LibraryDatabase::offlineLibraryFolders() const {
    QStringList out;
    for (const QString &folder : libraryFolders()) {
        if (!isFolderAccessible(folder)) {
            out.append(folder);
        }
    }
    return out;
}

QStringList LibraryDatabase::libraryFolders() const {
    QStringList list;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT path FROM library_folders ORDER BY path"))) {
        while (q.next()) {
            list.append(q.value(0).toString());
        }
    }
    return list;
}

bool LibraryDatabase::addLibraryFolder(const QString &folderPath) {
    const QString clean = normalizeFolderPath(folderPath);
    if (clean.isEmpty()) return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR IGNORE INTO library_folders(path) VALUES(?)"));
    q.bindValue(0, clean);
    return q.exec();
}

bool LibraryDatabase::removeLibraryFolder(const QString &folderPath) {
    const QString clean = normalizeFolderPath(folderPath);
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM library_folders WHERE path = ?"));
    q.bindValue(0, clean);
    if (!q.exec()) return false;

    QList<qint64> toDelete;
    {
        QSqlQuery sel(db);
        if (sel.exec(QStringLiteral("SELECT id, file_path FROM tracks"))) {
            while (sel.next()) {
                if (isPathUnderFolder(sel.value(1).toString(), clean)) {
                    toDelete.append(sel.value(0).toLongLong());
                }
            }
        }
    }
    if (!toDelete.isEmpty()) {
        db.transaction();
        QSqlQuery del(db);
        del.prepare(QStringLiteral("DELETE FROM tracks WHERE id = ?"));
        for (qint64 id : toDelete) {
            del.bindValue(0, id);
            del.exec();
        }
        db.commit();
    }

    emit libraryChanged();
    return true;
}

int LibraryDatabase::importPortableDatabase(const QString &folderPath, const QString &coverCacheDir) {
    const QString cleanFolder = normalizeFolderPath(folderPath);
    if (cleanFolder.isEmpty() || !isOpen()) return 0;

    const QString portablePath = portableDatabasePath(cleanFolder);
    const QFileInfo portableFi(portablePath);
    if (!portableFi.exists() || !portableFi.isFile() || !portableFi.isReadable()) {
        return 0;
    }

    const QString cacheDir = coverCacheDir.isEmpty() ? MetadataReader::defaultCoverCacheDir() : coverCacheDir;
    const qint64 portableMtime = portableFi.lastModified().toSecsSinceEpoch();
    const qint64 lastSyncedMtime = folderPortableMtime(cleanFolder);
    const bool portableIsNewer = (lastSyncedMtime == 0 || portableMtime > lastSyncedMtime);

    struct PortablePlaylist {
        QString name;
        QStringList trackAbsPaths;
    };

    QList<Track> importedTracks;
    QList<PortablePlaylist> importedPlaylists;

    const QString pConnName = QStringLiteral("music_portable_in_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool openedOk = false;
    {
        QSqlDatabase pdb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), pConnName);
        pdb.setDatabaseName(portablePath);
        if (pdb.open()) {
            openedOk = true;
            QSqlQuery pq(pdb);

            // Prepare cover extraction lookup
            QSqlQuery coverQ(pdb);
            coverQ.prepare(QStringLiteral("SELECT data FROM covers WHERE name = ?"));

            const QDir folderDir(cleanFolder);
            if (pq.exec(QStringLiteral(
                    "SELECT rel_path, title, artist, album, album_artist, genre, year, "
                    "track_number, duration_ms, bitrate, sample_rate, favorite, play_count, "
                    "last_modified, cover_ref FROM tracks"))) {
                while (pq.next()) {
                    const QString relPath = pq.value(0).toString();
                    if (relPath.isEmpty()) continue;

                    Track t;
                    t.filePath = QDir::cleanPath(folderDir.filePath(relPath));
                    t.title = pq.value(1).toString();
                    t.artist = pq.value(2).toString();
                    t.album = pq.value(3).toString();
                    t.albumArtist = pq.value(4).toString();
                    t.genre = pq.value(5).toString();
                    t.year = pq.value(6).toInt();
                    t.trackNumber = pq.value(7).toInt();
                    t.durationMs = pq.value(8).toLongLong();
                    t.bitrate = pq.value(9).toInt();
                    t.sampleRate = pq.value(10).toInt();
                    t.favorite = pq.value(11).toInt() != 0;
                    t.playCount = pq.value(12).toInt();
                    t.lastModified = pq.value(13).toLongLong();

                    const QString coverRef = pq.value(14).toString();
                    if (coverRef.startsWith(QStringLiteral("rel:"))) {
                        t.coverPath = QDir::cleanPath(folderDir.filePath(coverRef.mid(4)));
                    } else if (coverRef.startsWith(QStringLiteral("cache:"))) {
                        const QString coverName = coverRef.mid(6);
                        if (!coverName.isEmpty() && !coverName.contains(QLatin1Char('/')) &&
                            !coverName.contains(QLatin1Char('\\'))) {
                            const QString localCover = QDir(cacheDir).filePath(coverName);
                            if (!QFileInfo::exists(localCover)) {
                                coverQ.bindValue(0, coverName);
                                if (coverQ.exec() && coverQ.next()) {
                                    const QByteArray blob = coverQ.value(0).toByteArray();
                                    if (!blob.isEmpty()) {
                                        QDir().mkpath(cacheDir);
                                        QFile cf(localCover);
                                        if (cf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                                            cf.write(blob);
                                        }
                                    }
                                }
                                coverQ.finish();
                            }
                            if (QFileInfo::exists(localCover)) {
                                t.coverPath = localCover;
                            }
                        }
                    } else if (!coverRef.isEmpty()) {
                        t.coverPath = coverRef;
                    }

                    importedTracks.append(t);
                }
            }

            // Read portable playlists
            QSqlQuery plQ(pdb);
            if (plQ.exec(QStringLiteral("SELECT id, name FROM playlists ORDER BY id"))) {
                QSqlQuery ptQ(pdb);
                ptQ.prepare(QStringLiteral(
                    "SELECT track_rel_path FROM playlist_tracks WHERE playlist_id = ? ORDER BY position ASC"));
                while (plQ.next()) {
                    PortablePlaylist ppl;
                    const qint64 pid = plQ.value(0).toLongLong();
                    ppl.name = plQ.value(1).toString().trimmed();
                    if (ppl.name.isEmpty()) continue;

                    ptQ.bindValue(0, pid);
                    if (ptQ.exec()) {
                        while (ptQ.next()) {
                            const QString rel = ptQ.value(0).toString();
                            if (!rel.isEmpty()) {
                                ppl.trackAbsPaths.append(QDir::cleanPath(folderDir.filePath(rel)));
                            }
                        }
                    }
                    ptQ.finish();
                    importedPlaylists.append(ppl);
                }
            }

            pdb.close();
        }
    }
    QSqlDatabase::removeDatabase(pConnName);

    if (!openedOk) {
        return 0;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.transaction()) {
        return 0;
    }

    QSqlQuery upsertQ(db);
    const QString favConflictExpr = portableIsNewer
                                        ? QStringLiteral("excluded.favorite")
                                        : QStringLiteral("tracks.favorite");
    upsertQ.prepare(QStringLiteral(R"sql(
        INSERT INTO tracks (
            file_path, title, artist, album, album_artist, genre, year,
            track_number, duration_ms, bitrate, sample_rate, favorite, play_count,
            last_modified, cover_path
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(file_path) DO UPDATE SET
            title = excluded.title,
            artist = excluded.artist,
            album = excluded.album,
            album_artist = excluded.album_artist,
            genre = excluded.genre,
            year = excluded.year,
            track_number = excluded.track_number,
            duration_ms = excluded.duration_ms,
            bitrate = excluded.bitrate,
            sample_rate = excluded.sample_rate,
            favorite = %1,
            play_count = MAX(tracks.play_count, excluded.play_count),
            last_modified = excluded.last_modified,
            cover_path = CASE WHEN excluded.cover_path != '' THEN excluded.cover_path ELSE tracks.cover_path END
    )sql").arg(favConflictExpr));

    for (const auto &t : importedTracks) {
        upsertQ.bindValue(0, nonNull(t.filePath));
        upsertQ.bindValue(1, nonNull(t.title));
        upsertQ.bindValue(2, nonNull(t.artist));
        upsertQ.bindValue(3, nonNull(t.album));
        upsertQ.bindValue(4, nonNull(t.albumArtist));
        upsertQ.bindValue(5, nonNull(t.genre));
        upsertQ.bindValue(6, t.year);
        upsertQ.bindValue(7, t.trackNumber);
        upsertQ.bindValue(8, t.durationMs);
        upsertQ.bindValue(9, t.bitrate);
        upsertQ.bindValue(10, t.sampleRate);
        upsertQ.bindValue(11, t.favorite ? 1 : 0);
        upsertQ.bindValue(12, t.playCount);
        upsertQ.bindValue(13, t.lastModified);
        upsertQ.bindValue(14, nonNull(t.coverPath));
        if (!upsertQ.exec()) {
            db.rollback();
            return 0;
        }
    }

    // Merge portable playlists cleanly
    bool playlistsModified = false;
    if (!importedPlaylists.isEmpty()) {
        QHash<QString, qint64> pathToId;
        {
            QSqlQuery idQ(db);
            if (idQ.exec(QStringLiteral("SELECT id, file_path FROM tracks"))) {
                while (idQ.next()) {
                    pathToId.insert(idQ.value(1).toString(), idQ.value(0).toLongLong());
                }
            }
        }

        for (const auto &ppl : importedPlaylists) {
            QList<qint64> desiredIds;
            for (const QString &absPath : ppl.trackAbsPaths) {
                const qint64 tid = pathToId.value(absPath, -1);
                if (tid > 0) {
                    desiredIds.append(tid);
                }
            }

            qint64 localPlId = -1;
            {
                QSqlQuery findPl(db);
                findPl.prepare(QStringLiteral("SELECT id FROM playlists WHERE name = ?"));
                findPl.bindValue(0, nonNull(ppl.name));
                if (findPl.exec() && findPl.next()) {
                    localPlId = findPl.value(0).toLongLong();
                }
            }

            if (localPlId <= 0) {
                QSqlQuery insPl(db);
                insPl.prepare(QStringLiteral("INSERT INTO playlists(name) VALUES(?)"));
                insPl.bindValue(0, nonNull(ppl.name));
                if (insPl.exec()) {
                    localPlId = insPl.lastInsertId().toLongLong();
                    playlistsModified = true;
                }
                if (localPlId > 0 && !desiredIds.isEmpty()) {
                    QSqlQuery insPt(db);
                    insPt.prepare(QStringLiteral(
                        "INSERT INTO playlist_tracks(playlist_id, track_id, position) VALUES(?, ?, ?)"));
                    for (int pos = 0; pos < desiredIds.size(); ++pos) {
                        insPt.bindValue(0, localPlId);
                        insPt.bindValue(1, desiredIds[pos]);
                        insPt.bindValue(2, pos);
                        insPt.exec();
                    }
                }
            } else if (portableIsNewer && !desiredIds.isEmpty()) {
                // Inspect existing tracks in this local playlist
                QList<qint64> existingIds;
                bool hasExternalTracks = false;
                {
                    QSqlQuery curPt(db);
                    curPt.prepare(QStringLiteral(
                        "SELECT pt.track_id, t.file_path FROM playlist_tracks pt "
                        "INNER JOIN tracks t ON t.id = pt.track_id "
                        "WHERE pt.playlist_id = ? ORDER BY pt.position ASC"));
                    curPt.bindValue(0, localPlId);
                    if (curPt.exec()) {
                        while (curPt.next()) {
                            existingIds.append(curPt.value(0).toLongLong());
                            if (!isPathUnderFolder(curPt.value(1).toString(), cleanFolder)) {
                                hasExternalTracks = true;
                            }
                        }
                    }
                }

                if (!hasExternalTracks) {
                    if (existingIds != desiredIds) {
                        QSqlQuery delPt(db);
                        delPt.prepare(QStringLiteral("DELETE FROM playlist_tracks WHERE playlist_id = ?"));
                        delPt.bindValue(0, localPlId);
                        delPt.exec();

                        QSqlQuery insPt(db);
                        insPt.prepare(QStringLiteral(
                            "INSERT INTO playlist_tracks(playlist_id, track_id, position) VALUES(?, ?, ?)"));
                        for (int pos = 0; pos < desiredIds.size(); ++pos) {
                            insPt.bindValue(0, localPlId);
                            insPt.bindValue(1, desiredIds[pos]);
                            insPt.bindValue(2, pos);
                            insPt.exec();
                        }
                        playlistsModified = true;
                    }
                } else {
                    // Preserve tracks from other folders while appending any missing tracks from this folder
                    QSet<qint64> existingSet(existingIds.cbegin(), existingIds.cend());
                    int nextPos = static_cast<int>(existingIds.size());
                    QSqlQuery insPt(db);
                    insPt.prepare(QStringLiteral(
                        "INSERT INTO playlist_tracks(playlist_id, track_id, position) VALUES(?, ?, ?)"));
                    for (qint64 tid : desiredIds) {
                        if (!existingSet.contains(tid)) {
                            insPt.bindValue(0, localPlId);
                            insPt.bindValue(1, tid);
                            insPt.bindValue(2, nextPos++);
                            insPt.exec();
                            existingSet.insert(tid);
                            playlistsModified = true;
                        }
                    }
                }
            }
        }
    }

    {
        QSqlQuery updFolder(db);
        updFolder.prepare(QStringLiteral("UPDATE library_folders SET portable_mtime = ? WHERE path = ?"));
        updFolder.bindValue(0, portableMtime);
        updFolder.bindValue(1, cleanFolder);
        updFolder.exec();
    }

    if (!db.commit()) {
        return 0;
    }

    if (!importedTracks.isEmpty()) {
        emit libraryChanged();
    }
    if (playlistsModified) {
        emit playlistsChanged();
    }
    return static_cast<int>(importedTracks.size());
}

bool LibraryDatabase::savePortableDatabase(const QString &folderPath, const QString &coverCacheDir) {
    Q_UNUSED(coverCacheDir);
    flushPendingPortableSync();
    const QString cleanFolder = normalizeFolderPath(folderPath);
    if (cleanFolder.isEmpty() || !isOpen()) return false;

    const QFileInfo dirFi(cleanFolder);
    if (!dirFi.exists() || !dirFi.isDir() || !dirFi.isWritable()) {
        return false;
    }

    // Collect all tracks belonging to this folder from local DB
    QList<Track> folderTracks;
    {
        QSqlDatabase db = QSqlDatabase::database(m_connectionName);
        QSqlQuery q(db);
        if (q.exec(QStringLiteral(
                "SELECT id, file_path, title, artist, album, album_artist, genre, year, "
                "track_number, duration_ms, bitrate, sample_rate, favorite, play_count, "
                "last_modified, cover_path FROM tracks"))) {
            while (q.next()) {
                Track t = trackFromQuery(q);
                if (isPathUnderFolder(t.filePath, cleanFolder)) {
                    folderTracks.append(t);
                }
            }
        }
    }

    // Collect playlists that contain at least one track from this folder
    struct PortablePlaylistOut {
        QString name;
        QStringList relPaths;
    };
    QList<PortablePlaylistOut> folderPlaylists;
    const QDir folderDir(cleanFolder);
    for (const auto &pl : playlists()) {
        const auto pts = playlistTracks(pl.id);
        PortablePlaylistOut out;
        out.name = pl.name;
        for (const auto &t : pts) {
            if (isPathUnderFolder(t.filePath, cleanFolder)) {
                out.relPaths.append(QDir::cleanPath(folderDir.relativeFilePath(t.filePath)));
            }
        }
        if (!out.relPaths.isEmpty()) {
            folderPlaylists.append(out);
        }
    }

    const QString portablePath = portableDatabasePath(cleanFolder);
    const QString pConnName = QStringLiteral("music_portable_out_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool savedOk = false;

    {
        QSqlDatabase pdb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), pConnName);
        pdb.setDatabaseName(portablePath);
        if (pdb.open()) {
            QSqlQuery pq(pdb);
            // DELETE journal mode guarantees a single clean file on FAT32/exFAT/NTFS/SMB/Android SD
            pq.exec(QStringLiteral("PRAGMA journal_mode = DELETE;"));
            pq.exec(QStringLiteral("PRAGMA synchronous = NORMAL;"));
            pq.exec(QStringLiteral("PRAGMA foreign_keys = ON;"));

            const QStringList ddl = {
                QStringLiteral(R"sql(
                    CREATE TABLE IF NOT EXISTS meta (
                        key TEXT PRIMARY KEY,
                        value TEXT NOT NULL
                    )
                )sql"),
                QStringLiteral(R"sql(
                    CREATE TABLE IF NOT EXISTS tracks (
                        rel_path TEXT PRIMARY KEY,
                        title TEXT NOT NULL,
                        artist TEXT NOT NULL DEFAULT '',
                        album TEXT NOT NULL DEFAULT '',
                        album_artist TEXT NOT NULL DEFAULT '',
                        genre TEXT NOT NULL DEFAULT '',
                        year INTEGER NOT NULL DEFAULT 0,
                        track_number INTEGER NOT NULL DEFAULT 0,
                        duration_ms INTEGER NOT NULL DEFAULT 0,
                        bitrate INTEGER NOT NULL DEFAULT 0,
                        sample_rate INTEGER NOT NULL DEFAULT 0,
                        favorite INTEGER NOT NULL DEFAULT 0,
                        play_count INTEGER NOT NULL DEFAULT 0,
                        last_modified INTEGER NOT NULL DEFAULT 0,
                        cover_ref TEXT NOT NULL DEFAULT ''
                    )
                )sql"),
                QStringLiteral(R"sql(
                    CREATE TABLE IF NOT EXISTS covers (
                        name TEXT PRIMARY KEY,
                        data BLOB NOT NULL
                    )
                )sql"),
                QStringLiteral(R"sql(
                    CREATE TABLE IF NOT EXISTS playlists (
                        id INTEGER PRIMARY KEY AUTOINCREMENT,
                        name TEXT NOT NULL UNIQUE
                    )
                )sql"),
                QStringLiteral(R"sql(
                    CREATE TABLE IF NOT EXISTS playlist_tracks (
                        playlist_id INTEGER NOT NULL,
                        track_rel_path TEXT NOT NULL,
                        position INTEGER NOT NULL,
                        FOREIGN KEY(playlist_id) REFERENCES playlists(id) ON DELETE CASCADE
                    )
                )sql")
            };

            bool schemaOk = true;
            for (const auto &sql : ddl) {
                if (!pq.exec(sql)) {
                    schemaOk = false;
                    break;
                }
            }

            if (schemaOk && pdb.transaction()) {
                bool txOk = true;

                // Update metadata
                QSqlQuery metaQ(pdb);
                metaQ.prepare(QStringLiteral("INSERT OR REPLACE INTO meta(key, value) VALUES(?, ?)"));
                const QList<QPair<QString, QString>> metaEntries = {
                    {QStringLiteral("app"), QStringLiteral("music-player-qt")},
                    {QStringLiteral("schema_version"), QStringLiteral("1")},
                    {QStringLiteral("updated_at"), QString::number(QDateTime::currentSecsSinceEpoch())}
                };
                for (const auto &kv : metaEntries) {
                    metaQ.bindValue(0, kv.first);
                    metaQ.bindValue(1, kv.second);
                    if (!metaQ.exec()) {
                        txOk = false;
                        break;
                    }
                }

                // Track existing cached cover keys so we don't re-read/rewrite blobs already in DB
                QSet<QString> existingCovers;
                if (txOk) {
                    QSqlQuery covListQ(pdb);
                    if (covListQ.exec(QStringLiteral("SELECT name FROM covers"))) {
                        while (covListQ.next()) {
                            existingCovers.insert(covListQ.value(0).toString());
                        }
                    }
                }

                // Rewrite tracks snapshot
                if (txOk) {
                    txOk = pq.exec(QStringLiteral("DELETE FROM tracks"));
                }

                QSet<QString> usedCovers;
                QSqlQuery insTrack(pdb);
                insTrack.prepare(QStringLiteral(R"sql(
                    INSERT OR REPLACE INTO tracks (
                        rel_path, title, artist, album, album_artist, genre, year,
                        track_number, duration_ms, bitrate, sample_rate, favorite, play_count,
                        last_modified, cover_ref
                    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                )sql"));

                QSqlQuery insCover(pdb);
                insCover.prepare(QStringLiteral("INSERT OR IGNORE INTO covers(name, data) VALUES(?, ?)"));

                for (const auto &t : folderTracks) {
                    if (!txOk) break;
                    const QString relPath = QDir::cleanPath(folderDir.relativeFilePath(t.filePath));
                    if (relPath.isEmpty() || relPath.startsWith(QStringLiteral("../"))) {
                        continue;
                    }

                    QString coverRef;
                    if (!t.coverPath.isEmpty()) {
                        if (isPathUnderFolder(t.coverPath, cleanFolder)) {
                            coverRef = QStringLiteral("rel:") +
                                       QDir::cleanPath(folderDir.relativeFilePath(t.coverPath));
                        } else if (QFileInfo::exists(t.coverPath)) {
                            const QString cname = QFileInfo(t.coverPath).fileName();
                            if (!cname.isEmpty()) {
                                coverRef = QStringLiteral("cache:") + cname;
                                usedCovers.insert(cname);
                                if (!existingCovers.contains(cname)) {
                                    QFile cf(t.coverPath);
                                    if (cf.open(QIODevice::ReadOnly)) {
                                        const QByteArray data = cf.readAll();
                                        if (!data.isEmpty()) {
                                            insCover.bindValue(0, cname);
                                            insCover.bindValue(1, data);
                                            insCover.exec();
                                            existingCovers.insert(cname);
                                        }
                                    }
                                }
                            }
                        }
                    }

                    insTrack.bindValue(0, nonNull(relPath));
                    insTrack.bindValue(1, nonNull(t.title));
                    insTrack.bindValue(2, nonNull(t.artist));
                    insTrack.bindValue(3, nonNull(t.album));
                    insTrack.bindValue(4, nonNull(t.albumArtist));
                    insTrack.bindValue(5, nonNull(t.genre));
                    insTrack.bindValue(6, t.year);
                    insTrack.bindValue(7, t.trackNumber);
                    insTrack.bindValue(8, t.durationMs);
                    insTrack.bindValue(9, t.bitrate);
                    insTrack.bindValue(10, t.sampleRate);
                    insTrack.bindValue(11, t.favorite ? 1 : 0);
                    insTrack.bindValue(12, t.playCount);
                    insTrack.bindValue(13, t.lastModified);
                    insTrack.bindValue(14, nonNull(coverRef));
                    if (!insTrack.exec()) {
                        txOk = false;
                        break;
                    }
                }

                // Prune unreferenced cover blobs
                if (txOk) {
                    QSqlQuery delCov(pdb);
                    delCov.prepare(QStringLiteral("DELETE FROM covers WHERE name = ?"));
                    for (const QString &oldName : existingCovers) {
                        if (!usedCovers.contains(oldName)) {
                            delCov.bindValue(0, oldName);
                            delCov.exec();
                        }
                    }
                }

                // Rewrite playlists snapshot
                if (txOk) {
                    txOk = pq.exec(QStringLiteral("DELETE FROM playlist_tracks")) &&
                           pq.exec(QStringLiteral("DELETE FROM playlists"));
                }

                if (txOk && !folderPlaylists.isEmpty()) {
                    QSqlQuery insPl(pdb);
                    insPl.prepare(QStringLiteral("INSERT INTO playlists(name) VALUES(?)"));
                    QSqlQuery insPt(pdb);
                    insPt.prepare(QStringLiteral(
                        "INSERT INTO playlist_tracks(playlist_id, track_rel_path, position) VALUES(?, ?, ?)"));

                    for (const auto &pl : folderPlaylists) {
                        insPl.bindValue(0, nonNull(pl.name));
                        if (!insPl.exec()) {
                            txOk = false;
                            break;
                        }
                        const qint64 pid = insPl.lastInsertId().toLongLong();
                        for (int pos = 0; pos < pl.relPaths.size(); ++pos) {
                            insPt.bindValue(0, pid);
                            insPt.bindValue(1, nonNull(pl.relPaths[pos]));
                            insPt.bindValue(2, pos);
                            if (!insPt.exec()) {
                                txOk = false;
                                break;
                            }
                        }
                        if (!txOk) break;
                    }
                }

                if (txOk) {
                    savedOk = pdb.commit();
                } else {
                    pdb.rollback();
                }
            }

            pdb.close();
        }
    }
    QSqlDatabase::removeDatabase(pConnName);

    if (savedOk) {
        markFileHiddenOnWindows(portablePath);
        const qint64 newMtime = QFileInfo(portablePath).lastModified().toSecsSinceEpoch();
        setFolderPortableMtime(cleanFolder, newMtime);
    }
    return savedOk;
}

int LibraryDatabase::syncFolderWithPortableDatabase(const QString &folderPath, const QString &coverCacheDir) {
    const QString clean = normalizeFolderPath(folderPath);
    if (clean.isEmpty() || !isFolderAccessible(clean)) {
        return 0;
    }

    const QString portablePath = portableDatabasePath(clean);
    if (QFileInfo::exists(portablePath)) {
        const qint64 diskMtime = QFileInfo(portablePath).lastModified().toSecsSinceEpoch();
        const qint64 syncedMtime = folderPortableMtime(clean);
        if (syncedMtime == 0 || diskMtime > syncedMtime || trackCountInFolder(clean) == 0) {
            return importPortableDatabase(clean, coverCacheDir);
        }
        return 0;
    }

    // Migration path: local DB already has tracks for this folder, create portable DB right away
    if (trackCountInFolder(clean) > 0) {
        savePortableDatabase(clean, coverCacheDir);
    }
    return 0;
}

void LibraryDatabase::saveAllAccessiblePortableDatabases(const QString &coverCacheDir) {
    for (const QString &folder : accessibleLibraryFolders()) {
        savePortableDatabase(folder, coverCacheDir);
    }
}

void LibraryDatabase::setAsyncPortableSync(bool enabled) {
    m_asyncPortableSync = enabled;
}

void LibraryDatabase::flushPendingPortableSync() {
    std::unique_lock<std::mutex> lock(m_portableMutex);
    m_portableCv.wait(lock, [this]() {
        return m_portableQueue.empty() && !m_portableBusy;
    });
}

void LibraryDatabase::stopPortableWorker() {
    {
        std::lock_guard<std::mutex> lock(m_portableMutex);
        m_portableStop = true;
    }
    m_portableCv.notify_all();
    if (m_portableWorker.joinable()) {
        m_portableWorker.join();
    }
}

void LibraryDatabase::enqueuePortableTask(std::function<void()> task) {
    if (!m_asyncPortableSync) {
        task();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_portableMutex);
        if (!m_portableWorker.joinable()) {
            m_portableStop = false;
            m_portableWorker = std::thread([this]() {
                while (true) {
                    std::function<void()> job;
                    {
                        std::unique_lock<std::mutex> lk(m_portableMutex);
                        m_portableCv.wait(lk, [this]() {
                            return m_portableStop || !m_portableQueue.empty();
                        });
                        if (m_portableQueue.empty()) {
                            if (m_portableStop) break;
                            continue;
                        }
                        job = std::move(m_portableQueue.front());
                        m_portableQueue.pop_front();
                        m_portableBusy = true;
                    }
                    if (job) {
                        job();
                    }
                    {
                        std::lock_guard<std::mutex> lk(m_portableMutex);
                        m_portableBusy = false;
                    }
                    m_portableCv.notify_all();
                }
            });
        }
        m_portableQueue.push_back(std::move(task));
    }
    m_portableCv.notify_one();
}

void LibraryDatabase::updatePortableTrackFlag(const QString &filePath, const QString &column, const QVariant &value) {
    const QString owner = owningLibraryFolder(filePath);
    if (owner.isEmpty()) {
        return;
    }

    const QString portablePath = portableDatabasePath(owner);
    const QString relPath = QDir::cleanPath(QDir(owner).relativeFilePath(filePath));

    auto runUpdate = [this, owner, portablePath, relPath, column, value]() {
        const QFileInfo portableFi(portablePath);
        if (!portableFi.exists() || !portableFi.isFile() || !portableFi.isWritable()) {
            return;
        }

        const QString pConnName = QStringLiteral("music_portable_upd_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool updated = false;
        {
            QSqlDatabase pdb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), pConnName);
            pdb.setDatabaseName(portablePath);
            if (pdb.open()) {
                QSqlQuery pq(pdb);
                pq.exec(QStringLiteral("PRAGMA journal_mode = DELETE;"));
                if (column == QStringLiteral("play_count_inc")) {
                    pq.prepare(QStringLiteral("UPDATE tracks SET play_count = play_count + 1 WHERE rel_path = ?"));
                    pq.bindValue(0, nonNull(relPath));
                } else if (column == QStringLiteral("favorite")) {
                    pq.prepare(QStringLiteral("UPDATE tracks SET favorite = ? WHERE rel_path = ?"));
                    pq.bindValue(0, value.toInt());
                    pq.bindValue(1, nonNull(relPath));
                }
                updated = pq.exec() && pq.numRowsAffected() > 0;
                pdb.close();
            }
        }
        QSqlDatabase::removeDatabase(pConnName);

        if (updated) {
            const qint64 newMtime = QFileInfo(portablePath).lastModified().toSecsSinceEpoch();
            if (QThread::currentThread() == thread()) {
                setFolderPortableMtime(owner, newMtime);
            } else {
                QMetaObject::invokeMethod(this, [this, owner, newMtime]() {
                    if (isOpen()) {
                        setFolderPortableMtime(owner, newMtime);
                    }
                }, Qt::QueuedConnection);
            }
        }
    };

    if (!m_asyncPortableSync) {
        if (!isFolderAccessible(owner)) {
            return;
        }
        if (!QFileInfo::exists(portablePath)) {
            savePortableDatabase(owner);
            return;
        }
        runUpdate();
        return;
    }

    enqueuePortableTask(std::move(runUpdate));
}

void LibraryDatabase::syncPlaylistsToAccessiblePortableDatabases() {
    if (!m_asyncPortableSync) {
        for (const QString &folder : accessibleLibraryFolders()) {
            if (trackCountInFolder(folder) > 0 || QFileInfo::exists(portableDatabasePath(folder))) {
                savePortableDatabase(folder);
            }
        }
        return;
    }

    // Snapshot playlists on calling thread (fast local SQLite) and write portable DBs in background
    struct PlaylistSnapshot {
        QString name;
        QStringList trackPaths;
    };
    QList<PlaylistSnapshot> snaps;
    for (const auto &pl : playlists()) {
        PlaylistSnapshot ps;
        ps.name = pl.name;
        for (const auto &t : playlistTracks(pl.id)) {
            ps.trackPaths.append(t.filePath);
        }
        snaps.append(std::move(ps));
    }
    const QStringList folders = libraryFolders();

    enqueuePortableTask([this, folders, snaps = std::move(snaps)]() {
        for (const QString &folder : folders) {
            const QString portablePath = portableDatabasePath(folder);
            const QFileInfo pfi(portablePath);
            if (!pfi.exists() || !pfi.isFile() || !pfi.isWritable()) {
                continue;
            }
            const QDir folderDir(folder);
            const QString pConnName = QStringLiteral("music_portable_pl_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
            bool savedOk = false;
            {
                QSqlDatabase pdb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), pConnName);
                pdb.setDatabaseName(portablePath);
                if (pdb.open()) {
                    QSqlQuery pq(pdb);
                    pq.exec(QStringLiteral("PRAGMA journal_mode = DELETE;"));
                    pq.exec(QStringLiteral("PRAGMA foreign_keys = ON;"));
                    if (pdb.transaction()) {
                        bool txOk = pq.exec(QStringLiteral("DELETE FROM playlist_tracks")) &&
                                    pq.exec(QStringLiteral("DELETE FROM playlists"));
                        if (txOk) {
                            QSqlQuery insPl(pdb);
                            insPl.prepare(QStringLiteral("INSERT INTO playlists(name) VALUES(?)"));
                            QSqlQuery insPt(pdb);
                            insPt.prepare(QStringLiteral(
                                "INSERT INTO playlist_tracks(playlist_id, track_rel_path, position) VALUES(?, ?, ?)"));
                            for (const auto &pl : snaps) {
                                QStringList rels;
                                for (const QString &fp : pl.trackPaths) {
                                    if (isPathUnderFolder(fp, folder)) {
                                        rels.append(QDir::cleanPath(folderDir.relativeFilePath(fp)));
                                    }
                                }
                                if (rels.isEmpty()) continue;
                                insPl.bindValue(0, nonNull(pl.name));
                                if (!insPl.exec()) {
                                    txOk = false;
                                    break;
                                }
                                const qint64 pid = insPl.lastInsertId().toLongLong();
                                for (int pos = 0; pos < rels.size(); ++pos) {
                                    insPt.bindValue(0, pid);
                                    insPt.bindValue(1, nonNull(rels[pos]));
                                    insPt.bindValue(2, pos);
                                    if (!insPt.exec()) {
                                        txOk = false;
                                        break;
                                    }
                                }
                                if (!txOk) break;
                            }
                        }
                        if (txOk) {
                            savedOk = pdb.commit();
                        } else {
                            pdb.rollback();
                        }
                    }
                    pdb.close();
                }
            }
            QSqlDatabase::removeDatabase(pConnName);
            if (savedOk) {
                const qint64 newMtime = QFileInfo(portablePath).lastModified().toSecsSinceEpoch();
                QMetaObject::invokeMethod(this, [this, folder, newMtime]() {
                    if (isOpen()) {
                        setFolderPortableMtime(folder, newMtime);
                    }
                }, Qt::QueuedConnection);
            }
        }
    });
}

QHash<QString, qint64> LibraryDatabase::indexedTrackTimestamps() const {
    QHash<QString, qint64> map;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    if (q.exec(QStringLiteral("SELECT file_path, last_modified FROM tracks"))) {
        while (q.next()) {
            map.insert(q.value(0).toString(), q.value(1).toLongLong());
        }
    }
    return map;
}

bool LibraryDatabase::upsertTracks(const QList<Track> &tracks) {
    if (tracks.isEmpty()) return true;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    if (!db.transaction()) return false;

    QSqlQuery q(db);
    q.prepare(QStringLiteral(R"sql(
        INSERT INTO tracks (
            file_path, title, artist, album, album_artist, genre, year,
            track_number, duration_ms, bitrate, sample_rate, last_modified, cover_path
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(file_path) DO UPDATE SET
            title = excluded.title,
            artist = excluded.artist,
            album = excluded.album,
            album_artist = excluded.album_artist,
            genre = excluded.genre,
            year = excluded.year,
            track_number = excluded.track_number,
            duration_ms = excluded.duration_ms,
            bitrate = excluded.bitrate,
            sample_rate = excluded.sample_rate,
            last_modified = excluded.last_modified,
            cover_path = excluded.cover_path
    )sql"));

    for (const auto &t : tracks) {
        q.bindValue(0, nonNull(t.filePath));
        q.bindValue(1, nonNull(t.title));
        q.bindValue(2, nonNull(t.artist));
        q.bindValue(3, nonNull(t.album));
        q.bindValue(4, nonNull(t.albumArtist));
        q.bindValue(5, nonNull(t.genre));
        q.bindValue(6, t.year);
        q.bindValue(7, t.trackNumber);
        q.bindValue(8, t.durationMs);
        q.bindValue(9, t.bitrate);
        q.bindValue(10, t.sampleRate);
        q.bindValue(11, t.lastModified);
        q.bindValue(12, nonNull(t.coverPath));
        if (!q.exec()) {
            db.rollback();
            return false;
        }
    }

    const bool ok = db.commit();
    if (ok) {
        emit libraryChanged();
    }
    return ok;
}

qint64 LibraryDatabase::upsertTrack(const Track &track) {
    if (!upsertTracks({track})) {
        return -1;
    }
    const auto found = trackByPath(track.filePath);
    return found.has_value() ? found->id : -1;
}

int LibraryDatabase::removeTracksNotInSet(const QStringList &folders, const QSet<QString> &existingPaths) {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT id, file_path FROM tracks"))) {
        return 0;
    }

    QList<qint64> toDelete;
    while (q.next()) {
        const qint64 id = q.value(0).toLongLong();
        const QString path = q.value(1).toString();

        bool underManagedFolder = false;
        for (const auto &folder : folders) {
            if (isPathUnderFolder(path, folder)) {
                underManagedFolder = true;
                break;
            }
        }
        if (underManagedFolder && !existingPaths.contains(QDir::cleanPath(path))) {
            toDelete.append(id);
        }
    }

    if (toDelete.isEmpty()) {
        return 0;
    }

    db.transaction();
    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM tracks WHERE id = ?"));
    for (qint64 id : toDelete) {
        del.bindValue(0, id);
        del.exec();
    }
    db.commit();
    emit libraryChanged();
    return static_cast<int>(toDelete.size());
}

int LibraryDatabase::renameTrackPaths(const QString &oldPath, const QString &newPath) {
    const QString cleanOld = QDir::cleanPath(oldPath);
    const QString cleanNew = QDir::cleanPath(newPath);
    if (cleanOld.isEmpty() || cleanNew.isEmpty() || cleanOld == cleanNew || !isOpen()) {
        return 0;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QList<QPair<qint64, QPair<QString, QString>>> updates; // id -> (newFilePath, newCoverPath)
    {
        QSqlQuery q(db);
        if (!q.exec(QStringLiteral("SELECT id, file_path, cover_path FROM tracks"))) {
            return 0;
        }
        while (q.next()) {
            const qint64 id = q.value(0).toLongLong();
            const QString fp = QDir::cleanPath(q.value(1).toString());
            const QString cp = QDir::cleanPath(q.value(2).toString());

            QString updatedFp = fp;
            QString updatedCp = cp;
            bool changed = false;

            if (pathsEqual(fp, cleanOld)) {
                updatedFp = cleanNew;
                changed = true;
            } else if (isPathUnderFolder(fp, cleanOld)) {
                updatedFp = cleanNew + fp.mid(cleanOld.size());
                changed = true;
            }

            if (!cp.isEmpty()) {
                if (pathsEqual(cp, cleanOld)) {
                    updatedCp = cleanNew;
                    changed = true;
                } else if (isPathUnderFolder(cp, cleanOld)) {
                    updatedCp = cleanNew + cp.mid(cleanOld.size());
                    changed = true;
                }
            }

            if (changed) {
                updates.append({id, {updatedFp, updatedCp}});
            }
        }
    }

    if (updates.isEmpty()) {
        return 0;
    }

    if (!db.transaction()) {
        return 0;
    }

    QSqlQuery upd(db);
    upd.prepare(QStringLiteral("UPDATE tracks SET file_path = ?, cover_path = ? WHERE id = ?"));
    for (const auto &u : updates) {
        upd.bindValue(0, nonNull(u.second.first));
        upd.bindValue(1, nonNull(u.second.second));
        upd.bindValue(2, u.first);
        if (!upd.exec()) {
            db.rollback();
            return 0;
        }
    }

    if (!db.commit()) {
        return 0;
    }

    const QString owner = owningLibraryFolder(cleanNew);
    if (!owner.isEmpty() && isFolderAccessible(owner)) {
        savePortableDatabase(owner);
    }

    emit libraryChanged();
    return static_cast<int>(updates.size());
}

QList<Track> LibraryDatabase::queryTracks(const QString &search,
                                          const QString &artist,
                                          const QString &album,
                                          bool favoritesOnly) const {
    QList<Track> out;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);

    QString sql = QStringLiteral(
        "SELECT id, file_path, title, artist, album, album_artist, genre, year, "
        "track_number, duration_ms, bitrate, sample_rate, favorite, play_count, "
        "last_modified, cover_path FROM tracks WHERE 1=1");
    QVariantList binds;

    const QString effArtistExpr = QStringLiteral(
        "CASE WHEN TRIM(album_artist) != '' THEN TRIM(album_artist) "
        "WHEN TRIM(artist) != '' THEN TRIM(artist) "
        "ELSE 'Artista desconocido' END");
    const QString effAlbumExpr = QStringLiteral(
        "CASE WHEN TRIM(album) != '' THEN TRIM(album) ELSE 'Álbum desconocido' END");

    if (favoritesOnly) {
        sql += QStringLiteral(" AND favorite = 1");
    }
    if (!artist.isEmpty()) {
        if (!album.isEmpty()) {
            sql += QStringLiteral(" AND LOWER(%1) = LOWER(?)").arg(effArtistExpr);
            binds << artist.trimmed();
        } else {
            sql += QStringLiteral(" AND (LOWER(%1) = LOWER(?) OR LOWER(TRIM(artist)) = LOWER(?))").arg(effArtistExpr);
            binds << artist.trimmed() << artist.trimmed();
        }
    }
    if (!album.isEmpty()) {
        sql += QStringLiteral(" AND LOWER(%1) = LOWER(?)").arg(effAlbumExpr);
        binds << album.trimmed();
    }
    if (!search.trimmed().isEmpty()) {
        const QString pat = QLatin1Char('%') + search.trimmed() + QLatin1Char('%');
        sql += QStringLiteral(" AND (title LIKE ? OR artist LIKE ? OR album_artist LIKE ? OR album LIKE ? OR genre LIKE ?)");
        binds << pat << pat << pat << pat << pat;
    }

    sql += QStringLiteral(" ORDER BY LOWER(%1), LOWER(%2), track_number, LOWER(title)")
               .arg(effArtistExpr, effAlbumExpr);

    QSqlQuery q(db);
    q.prepare(sql);
    for (const auto &b : binds) {
        q.addBindValue(b);
    }
    if (q.exec()) {
        while (q.next()) {
            out.append(trackFromQuery(q));
        }
    }
    return out;
}

std::optional<Track> LibraryDatabase::trackById(qint64 id) const {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "SELECT id, file_path, title, artist, album, album_artist, genre, year, "
        "track_number, duration_ms, bitrate, sample_rate, favorite, play_count, "
        "last_modified, cover_path FROM tracks WHERE id = ?"));
    q.addBindValue(id);
    if (q.exec() && q.next()) {
        return trackFromQuery(q);
    }
    return std::nullopt;
}

std::optional<Track> LibraryDatabase::trackByPath(const QString &filePath) const {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "SELECT id, file_path, title, artist, album, album_artist, genre, year, "
        "track_number, duration_ms, bitrate, sample_rate, favorite, play_count, "
        "last_modified, cover_path FROM tracks WHERE file_path = ?"));
    q.addBindValue(filePath);
    if (q.exec() && q.next()) {
        return trackFromQuery(q);
    }
    return std::nullopt;
}

QList<ArtistSummary> LibraryDatabase::artists(const QString &search) const {
    QList<ArtistSummary> out;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QString sql = QStringLiteral(R"sql(
        SELECT
            MIN(CASE WHEN TRIM(album_artist) != '' THEN TRIM(album_artist)
                     WHEN TRIM(artist) != '' THEN TRIM(artist)
                     ELSE 'Artista desconocido' END) AS a_name,
            COUNT(*) AS track_cnt,
            COUNT(DISTINCT LOWER(CASE WHEN TRIM(album) = '' THEN 'Álbum desconocido' ELSE TRIM(album) END)) AS album_cnt
        FROM tracks
    )sql");

    QVariantList binds;
    if (!search.trimmed().isEmpty()) {
        sql += QStringLiteral(" WHERE artist LIKE ? OR album_artist LIKE ? OR album LIKE ? OR title LIKE ?");
        const QString pat = QLatin1Char('%') + search.trimmed() + QLatin1Char('%');
        binds << pat << pat << pat << pat;
    }
    sql += QStringLiteral(
        " GROUP BY LOWER(CASE WHEN TRIM(album_artist) != '' THEN TRIM(album_artist) "
        "WHEN TRIM(artist) != '' THEN TRIM(artist) ELSE 'Artista desconocido' END) "
        "ORDER BY LOWER(a_name)");

    QSqlQuery q(db);
    q.prepare(sql);
    for (const auto &b : binds) q.addBindValue(b);
    if (q.exec()) {
        while (q.next()) {
            ArtistSummary s;
            s.artist = q.value(0).toString();
            s.trackCount = q.value(1).toInt();
            s.albumCount = q.value(2).toInt();
            out.append(s);
        }
    }
    return out;
}

QList<AlbumSummary> LibraryDatabase::albums(const QString &artistFilter, const QString &search) const {
    QList<AlbumSummary> out;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QString sql = QStringLiteral(R"sql(
        SELECT
            MIN(CASE WHEN TRIM(album) = '' THEN 'Álbum desconocido' ELSE TRIM(album) END) AS alb_name,
            MIN(CASE WHEN TRIM(album_artist) != '' THEN TRIM(album_artist)
                     WHEN TRIM(artist) != '' THEN TRIM(artist)
                     ELSE 'Artista desconocido' END) AS art_name,
            MAX(year),
            COUNT(*),
            COALESCE(SUM(duration_ms), 0),
            MAX(cover_path)
        FROM tracks
        WHERE 1=1
    )sql");

    QVariantList binds;
    if (!artistFilter.isEmpty()) {
        sql += QStringLiteral(
            " AND LOWER(CASE WHEN TRIM(album_artist) != '' THEN TRIM(album_artist) "
            "WHEN TRIM(artist) != '' THEN TRIM(artist) ELSE 'Artista desconocido' END) = LOWER(?)");
        binds << artistFilter.trimmed();
    }
    if (!search.trimmed().isEmpty()) {
        const QString pat = QLatin1Char('%') + search.trimmed() + QLatin1Char('%');
        sql += QStringLiteral(" AND (album LIKE ? OR artist LIKE ? OR album_artist LIKE ? OR title LIKE ?)");
        binds << pat << pat << pat << pat;
    }
    sql += QStringLiteral(
        " GROUP BY LOWER(CASE WHEN TRIM(album) = '' THEN 'Álbum desconocido' ELSE TRIM(album) END), "
        "LOWER(CASE WHEN TRIM(album_artist) != '' THEN TRIM(album_artist) "
        "WHEN TRIM(artist) != '' THEN TRIM(artist) ELSE 'Artista desconocido' END) "
        "ORDER BY LOWER(alb_name)");

    QSqlQuery q(db);
    q.prepare(sql);
    for (const auto &b : binds) q.addBindValue(b);
    if (q.exec()) {
        while (q.next()) {
            AlbumSummary a;
            a.album = q.value(0).toString();
            a.artist = q.value(1).toString();
            a.year = q.value(2).toInt();
            a.trackCount = q.value(3).toInt();
            a.totalDurationMs = q.value(4).toLongLong();
            a.coverPath = q.value(5).toString();
            out.append(a);
        }
    }
    return out;
}

bool LibraryDatabase::setFavorite(qint64 trackId, bool favorite) {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE tracks SET favorite = ? WHERE id = ?"));
    q.bindValue(0, favorite ? 1 : 0);
    q.bindValue(1, trackId);
    if (!q.exec()) return false;
    if (const auto t = trackById(trackId)) {
        updatePortableTrackFlag(t->filePath, QStringLiteral("favorite"), favorite ? 1 : 0);
    }
    emit libraryChanged();
    return true;
}

bool LibraryDatabase::incrementPlayCount(qint64 trackId) {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE tracks SET play_count = play_count + 1 WHERE id = ?"));
    q.bindValue(0, trackId);
    if (!q.exec()) return false;
    if (const auto t = trackById(trackId)) {
        updatePortableTrackFlag(t->filePath, QStringLiteral("play_count_inc"), 1);
    }
    return true;
}

QList<Playlist> LibraryDatabase::playlists() const {
    QList<Playlist> out;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    const QString sql = QStringLiteral(R"sql(
        SELECT p.id, p.name, COUNT(pt.track_id)
        FROM playlists p
        LEFT JOIN playlist_tracks pt ON pt.playlist_id = p.id
        GROUP BY p.id, p.name
        ORDER BY LOWER(p.name)
    )sql");
    if (q.exec(sql)) {
        while (q.next()) {
            Playlist pl;
            pl.id = q.value(0).toLongLong();
            pl.name = q.value(1).toString();
            pl.trackCount = q.value(2).toInt();
            out.append(pl);
        }
    }
    return out;
}

qint64 LibraryDatabase::createPlaylist(const QString &name) {
    const QString clean = name.trimmed();
    if (clean.isEmpty()) return -1;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT INTO playlists(name) VALUES(?)"));
    q.addBindValue(clean);
    if (!q.exec()) {
        return -1;
    }
    const qint64 id = q.lastInsertId().toLongLong();
    emit playlistsChanged();
    return id;
}

bool LibraryDatabase::renamePlaylist(qint64 playlistId, const QString &newName) {
    const QString clean = newName.trimmed();
    if (clean.isEmpty()) return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE playlists SET name = ? WHERE id = ?"));
    q.bindValue(0, clean);
    q.bindValue(1, playlistId);
    if (!q.exec()) return false;
    syncPlaylistsToAccessiblePortableDatabases();
    emit playlistsChanged();
    return true;
}

bool LibraryDatabase::deletePlaylist(qint64 playlistId) {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM playlists WHERE id = ?"));
    q.bindValue(0, playlistId);
    if (!q.exec()) return false;
    syncPlaylistsToAccessiblePortableDatabases();
    emit playlistsChanged();
    return true;
}

bool LibraryDatabase::addTracksToPlaylist(qint64 playlistId, const QList<qint64> &trackIds) {
    if (playlistId <= 0 || trackIds.isEmpty()) return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    int nextPos = 0;
    {
        QSqlQuery maxQ(db);
        maxQ.prepare(QStringLiteral("SELECT COALESCE(MAX(position), -1) + 1 FROM playlist_tracks WHERE playlist_id = ?"));
        maxQ.bindValue(0, playlistId);
        if (maxQ.exec() && maxQ.next()) {
            nextPos = maxQ.value(0).toInt();
        }
    }

    db.transaction();
    QSqlQuery ins(db);
    ins.prepare(QStringLiteral("INSERT INTO playlist_tracks(playlist_id, track_id, position) VALUES(?, ?, ?)"));
    for (qint64 tid : trackIds) {
        ins.bindValue(0, playlistId);
        ins.bindValue(1, tid);
        ins.bindValue(2, nextPos++);
        if (!ins.exec()) {
            db.rollback();
            return false;
        }
    }
    const bool ok = db.commit();
    if (ok) {
        syncPlaylistsToAccessiblePortableDatabases();
        emit playlistsChanged();
    }
    return ok;
}

bool LibraryDatabase::removeTrackFromPlaylist(qint64 playlistId, int position) {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    db.transaction();

    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM playlist_tracks WHERE playlist_id = ? AND position = ?"));
    del.bindValue(0, playlistId);
    del.bindValue(1, position);
    if (!del.exec()) {
        db.rollback();
        return false;
    }

    QSqlQuery shift(db);
    shift.prepare(QStringLiteral("UPDATE playlist_tracks SET position = position - 1 WHERE playlist_id = ? AND position > ?"));
    shift.bindValue(0, playlistId);
    shift.bindValue(1, position);
    shift.exec();

    const bool ok = db.commit();
    if (ok) {
        syncPlaylistsToAccessiblePortableDatabases();
        emit playlistsChanged();
    }
    return ok;
}

QList<Track> LibraryDatabase::playlistTracks(qint64 playlistId, const QString &search) const {
    QList<Track> out;
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QString sql = QStringLiteral(R"sql(
        SELECT t.id, t.file_path, t.title, t.artist, t.album, t.album_artist, t.genre, t.year,
               t.track_number, t.duration_ms, t.bitrate, t.sample_rate, t.favorite, t.play_count,
               t.last_modified, t.cover_path
        FROM playlist_tracks pt
        INNER JOIN tracks t ON t.id = pt.track_id
        WHERE pt.playlist_id = ?
    )sql");

    QVariantList binds;
    binds << playlistId;
    if (!search.trimmed().isEmpty()) {
        const QString pat = QLatin1Char('%') + search.trimmed() + QLatin1Char('%');
        sql += QStringLiteral(" AND (t.title LIKE ? OR t.artist LIKE ? OR t.album LIKE ?)");
        binds << pat << pat << pat;
    }
    sql += QStringLiteral(" ORDER BY pt.position ASC");

    QSqlQuery q(db);
    q.prepare(sql);
    for (const auto &b : binds) q.addBindValue(b);
    if (q.exec()) {
        while (q.next()) {
            out.append(trackFromQuery(q));
        }
    }
    return out;
}

bool LibraryDatabase::exportM3U(const QString &m3uFilePath, const QList<Track> &tracks) {
    QFile f(m3uFilePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return false;
    }

    QTextStream ts(&f);
    ts << "#EXTM3U\n";
    for (const auto &t : tracks) {
        const qint64 secs = t.durationMs / 1000;
        ts << "#EXTINF:" << secs << "," << t.displayArtist() << " - " << t.displayTitle() << "\n";
        ts << t.filePath << "\n";
    }
    return true;
}

QList<Track> LibraryDatabase::importM3U(const QString &m3uFilePath, const QString &coverCacheDir) {
    QList<Track> tracks;
    QFile f(m3uFilePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return tracks;
    }

    const QDir baseDir = QFileInfo(m3uFilePath).absoluteDir();
    QTextStream ts(&f);
    while (!ts.atEnd()) {
        const QString line = ts.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        QFileInfo fi(line);
        const QString resolved = fi.isAbsolute() ? fi.absoluteFilePath() : baseDir.absoluteFilePath(line);
        if (!QFileInfo::exists(resolved)) {
            continue;
        }
        if (const auto existing = trackByPath(resolved)) {
            tracks.append(*existing);
        } else {
            Track t = MetadataReader::readTrack(resolved, coverCacheDir);
            t.id = upsertTrack(t);
            tracks.append(t);
        }
    }
    return tracks;
}

} // namespace music
