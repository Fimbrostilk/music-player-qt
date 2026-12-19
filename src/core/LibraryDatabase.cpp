#include "core/LibraryDatabase.h"

#include "core/MetadataReader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTextStream>
#include <QUuid>
#include <QVariant>

namespace music {

namespace {
inline QString nonNull(const QString &s) {
    return s.isNull() ? QStringLiteral("") : s;
}
} // namespace

LibraryDatabase::LibraryDatabase(QObject *parent)
    : QObject(parent)
    , m_connectionName(QStringLiteral("music_db_") + QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

LibraryDatabase::~LibraryDatabase() {
    close();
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
                path TEXT NOT NULL UNIQUE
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
    const QString clean = QDir(folderPath).absolutePath();
    if (clean.isEmpty()) return false;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR IGNORE INTO library_folders(path) VALUES(?)"));
    q.addBindValue(clean);
    return q.exec();
}

bool LibraryDatabase::removeLibraryFolder(const QString &folderPath) {
    const QString clean = QDir(folderPath).absolutePath();
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM library_folders WHERE path = ?"));
    q.addBindValue(clean);
    if (!q.exec()) return false;

    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM tracks WHERE file_path LIKE ?"));
    del.addBindValue(clean + QStringLiteral("/%"));
    del.exec();

    emit libraryChanged();
    return true;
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
            if (path.startsWith(folder + QLatin1Char('/')) || path == folder) {
                underManagedFolder = true;
                break;
            }
        }
        if (underManagedFolder && !existingPaths.contains(path)) {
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
    q.addBindValue(favorite ? 1 : 0);
    q.addBindValue(trackId);
    if (!q.exec()) return false;
    emit libraryChanged();
    return true;
}

bool LibraryDatabase::incrementPlayCount(qint64 trackId) {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE tracks SET play_count = play_count + 1 WHERE id = ?"));
    q.addBindValue(trackId);
    return q.exec();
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
    q.addBindValue(clean);
    q.addBindValue(playlistId);
    if (!q.exec()) return false;
    emit playlistsChanged();
    return true;
}

bool LibraryDatabase::deletePlaylist(qint64 playlistId) {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM playlists WHERE id = ?"));
    q.addBindValue(playlistId);
    if (!q.exec()) return false;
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
        maxQ.addBindValue(playlistId);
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
    if (ok) emit playlistsChanged();
    return ok;
}

bool LibraryDatabase::removeTrackFromPlaylist(qint64 playlistId, int position) {
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    db.transaction();

    QSqlQuery del(db);
    del.prepare(QStringLiteral("DELETE FROM playlist_tracks WHERE playlist_id = ? AND position = ?"));
    del.addBindValue(playlistId);
    del.addBindValue(position);
    if (!del.exec()) {
        db.rollback();
        return false;
    }

    QSqlQuery shift(db);
    shift.prepare(QStringLiteral("UPDATE playlist_tracks SET position = position - 1 WHERE playlist_id = ? AND position > ?"));
    shift.addBindValue(playlistId);
    shift.addBindValue(position);
    shift.exec();

    const bool ok = db.commit();
    if (ok) emit playlistsChanged();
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
