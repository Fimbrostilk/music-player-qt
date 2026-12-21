#include "mobile/MobileBackend.h"

#include "core/LyricsParser.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace music {

namespace {

constexpr double kPi = 3.14159265358979323846;

QString fileUrlOrEmpty(const QString &path) {
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        return QString();
    }
    return QUrl::fromLocalFile(path).toString();
}

void fftRadix2(std::vector<std::complex<double>> &a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * kPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                const auto u = a[i + j];
                const auto v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

} // namespace

// --- TrackListModel ---

TrackListModel::TrackListModel(QObject *parent)
    : QAbstractListModel(parent) {}

int TrackListModel::rowCount(const QModelIndex &parent) const {
    if (parent.isValid()) return 0;
    return static_cast<int>(m_tracks.size());
}

QVariant TrackListModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_tracks.size()) {
        return {};
    }
    const Track &t = m_tracks[index.row()];
    switch (role) {
        case TrackIdRole: return t.id;
        case TitleRole: return t.displayTitle();
        case ArtistRole: return t.displayArtist();
        case AlbumRole: return t.displayAlbum();
        case DurationRole: return t.formattedDuration();
        case FormatBadgeRole: return t.formatBadge();
        case FavoriteRole: return t.favorite;
        case CoverUrlRole: return fileUrlOrEmpty(t.coverPath);
        case FilePathRole: return t.filePath;
        case TrackNumberRole: return t.trackNumber;
        case IsCurrentRole: return (!m_currentPath.isEmpty() && t.filePath == m_currentPath);
        default: return {};
    }
}

QHash<int, QByteArray> TrackListModel::roleNames() const {
    return {
        {TrackIdRole, "trackId"},
        {TitleRole, "title"},
        {ArtistRole, "artist"},
        {AlbumRole, "album"},
        {DurationRole, "duration"},
        {FormatBadgeRole, "formatBadge"},
        {FavoriteRole, "favorite"},
        {CoverUrlRole, "coverUrl"},
        {FilePathRole, "filePath"},
        {TrackNumberRole, "trackNumber"},
        {IsCurrentRole, "isCurrent"}
    };
}

void TrackListModel::setTracks(const QList<Track> &tracks, const QString &currentFilePath) {
    beginResetModel();
    m_tracks = tracks;
    m_currentPath = currentFilePath;
    endResetModel();
}

void TrackListModel::setCurrentFilePath(const QString &filePath) {
    if (m_currentPath == filePath) return;
    m_currentPath = filePath;
    if (!m_tracks.isEmpty()) {
        emit dataChanged(index(0), index(static_cast<int>(m_tracks.size()) - 1), {IsCurrentRole});
    }
}

void TrackListModel::updateFavoriteAt(int row, bool fav) {
    if (row < 0 || row >= m_tracks.size()) return;
    m_tracks[row].favorite = fav;
    emit dataChanged(index(row), index(row), {FavoriteRole});
}

// --- MobileBackend ---

MobileBackend::MobileBackend(QObject *parent)
    : QObject(parent)
    , m_db(new LibraryDatabase(this))
    , m_scanner(new LibraryScanner(this))
    , m_player(new PlayerController(this))
    , m_android(new AndroidBridge(m_player, this))
    , m_tracksModel(new TrackListModel(this))
    , m_ringBuffer(kFftSize, 0.0f)
    , m_bars(kBandCount, 0.0f)
    , m_targetBars(kBandCount, 0.0f)
    , m_waveform(72, 0.0f)
    , m_visTimer(new QTimer(this)) {
    m_db->open();

    QSettings s;
    m_player->setShuffle(s.value(QStringLiteral("player/shuffle"), false).toBool());
    m_player->setRepeatMode(static_cast<RepeatMode>(s.value(QStringLiteral("player/repeat"), 0).toInt()));
    m_visualizerMode = s.value(QStringLiteral("ui/visualizerMode"), 0).toInt();

    connect(m_db, &LibraryDatabase::libraryChanged, this, [this]() {
        refreshTracks();
        refreshCollections();
    });
    connect(m_db, &LibraryDatabase::playlistsChanged, this, &MobileBackend::refreshPlaylists);

    // Scanner signals
    connect(m_scanner, &LibraryScanner::scanStarted, this, [this]() {
        m_scanning = true;
        m_scanProgress = 0.0;
        m_scanStatus = QStringLiteral("Escaneando carpetas...");
        emit scanStateChanged();
    });
    connect(m_scanner, &LibraryScanner::scanProgress, this, [this](int cur, int total, const QString &file) {
        m_scanProgress = total > 0 ? static_cast<double>(cur) / total : 0.0;
        m_scanStatus = QStringLiteral("%1 / %2 • %3").arg(cur).arg(total).arg(QFileInfo(file).fileName());
        emit scanStateChanged();
    });
    connect(m_scanner, &LibraryScanner::tracksBatchReady, this, [this](const QList<Track> &batch) {
        m_db->upsertTracks(batch);
    });
    connect(m_scanner, &LibraryScanner::scanFinished,
            this, [this](const QStringList &folders, const QSet<QString> &found, int updated, bool cancelled) {
        m_scanning = false;
        m_scanProgress = 1.0;
        m_scanStatus.clear();
        emit scanStateChanged();

        if (!cancelled) {
            const int removed = m_db->removeTracksNotInSet(folders, found);
            for (const QString &folder : folders) {
                if (updated > 0 || removed > 0 ||
                    !QFileInfo::exists(LibraryDatabase::portableDatabasePath(folder))) {
                    m_db->savePortableDatabase(folder);
                }
            }
            emit toastMessage(QStringLiteral("Biblioteca lista (%1 pistas nuevas/actualizadas)").arg(updated));
        }
        refreshTracks();
        refreshCollections();
    });

    // Player signals
    connect(m_player, &PlayerController::currentTrackChanged,
            this, [this](const std::optional<Track> &track, int) {
        m_tracksModel->setCurrentFilePath(track.has_value() ? track->filePath : QString());

        m_lyrics = track.has_value() ? LyricsParser::findForTrack(track->filePath) : LyricsData{};
        m_lyricsLines.clear();
        m_activeLyricIndex = -1;
        for (const auto &l : m_lyrics.lines) {
            QVariantMap m;
            m[QStringLiteral("timeMs")] = l.timeMs;
            m[QStringLiteral("text")] = l.text.isEmpty() ? QStringLiteral("♪") : l.text;
            m_lyricsLines.append(m);
        }
        emit currentTrackChanged();
        emit durationChanged();
        emit lyricsChanged();
        emit activeLyricChanged();
        refreshQueue();
    });

    connect(m_player, &PlayerController::playbackStateChanged, this, [this]() {
        emit playbackStateChanged();
    });
    connect(m_player, &PlayerController::positionChanged, this, [this](qint64 pos) {
        emit positionChanged();
        if (m_lyrics.isSynced && !m_lyrics.lines.isEmpty()) {
            const int idx = LyricsParser::activeLineIndex(m_lyrics.lines, pos);
            if (idx != m_activeLyricIndex) {
                m_activeLyricIndex = idx;
                emit activeLyricChanged();
            }
        }
    });
    connect(m_player, &PlayerController::durationChanged, this, &MobileBackend::durationChanged);
    connect(m_player, &PlayerController::shuffleChanged, this, [this](bool sh) {
        QSettings().setValue(QStringLiteral("player/shuffle"), sh);
        emit shuffleChanged();
    });
    connect(m_player, &PlayerController::repeatModeChanged, this, [this](RepeatMode rm) {
        QSettings().setValue(QStringLiteral("player/repeat"), static_cast<int>(rm));
        emit repeatModeChanged();
    });
    connect(m_player, &PlayerController::queueChanged, this, &MobileBackend::refreshQueue);
    connect(m_player, &PlayerController::trackStartedPlaying, this, [this](const Track &t) {
        if (t.id > 0) m_db->incrementPlayCount(t.id);
    });
    connect(m_player, &PlayerController::playbackError, this, [this](const QString &err) {
        emit toastMessage(QStringLiteral("Error: %1").arg(err));
    });

    connect(m_player, &PlayerController::audioSamplesReady, this, &MobileBackend::onAudioSamples);
    connect(m_android, &AndroidBridge::waveformSamplesReceived, this, &MobileBackend::onAudioSamples);

    m_visTimer->setInterval(36);
    connect(m_visTimer, &QTimer::timeout, this, &MobileBackend::onVisualizerTick);
    m_visTimer->start();

    // Re-check permissions automatically whenever the user returns from an Android permission dialog
    if (auto *app = qobject_cast<QGuiApplication *>(QGuiApplication::instance())) {
        connect(app, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState st) {
            if (st == Qt::ApplicationActive) {
                checkPermissions();
            }
        });
    }

    m_hasStoragePerm = m_android->hasStoragePermission();
    m_hasVisualizerPerm = m_android->hasRecordAudioPermission();

    refreshPlaylists();
    refreshCollections();
    refreshTracks();

    if (!m_hasStoragePerm) {
        QTimer::singleShot(400, this, &MobileBackend::requestStoragePermission);
    } else {
        if (m_db->libraryFolders().isEmpty()) {
#ifdef Q_OS_ANDROID
            const QString defaultMusic = QStringLiteral("/storage/emulated/0/Music");
#else
            const QString defaultMusic = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
#endif
            if (QDir(defaultMusic).exists()) {
                m_db->addLibraryFolder(defaultMusic);
                emit foldersChanged();
            }
        }
        rescanLibrary();
    }
}

MobileBackend::~MobileBackend() {
    m_scanner->cancel();
}

void MobileBackend::setSearchQuery(const QString &q) {
    if (m_searchQuery == q) return;
    m_searchQuery = q;
    emit searchQueryChanged();
    refreshTracks();
    refreshCollections();
}

bool MobileBackend::hasCurrentTrack() const {
    return m_player->currentTrack().has_value();
}

QString MobileBackend::currentTitle() const {
    const auto t = m_player->currentTrack();
    return t.has_value() ? t->displayTitle() : QStringLiteral("Sin reproducción");
}

QString MobileBackend::currentArtist() const {
    const auto t = m_player->currentTrack();
    return t.has_value() ? t->displayArtist() : QStringLiteral("Selecciona una canción");
}

QString MobileBackend::currentAlbum() const {
    const auto t = m_player->currentTrack();
    return t.has_value() ? t->displayAlbum() : QString();
}

QString MobileBackend::currentTech() const {
    const auto t = m_player->currentTrack();
    if (!t.has_value()) return QString();
    QString s = t->formatBadge();
    if (t->sampleRate > 0) {
        s += QStringLiteral(" • %1 kHz").arg(QString::number(t->sampleRate / 1000.0, 'f', 1));
    }
    return s;
}

QString MobileBackend::currentCoverUrl() const {
    const auto t = m_player->currentTrack();
    return t.has_value() ? fileUrlOrEmpty(t->coverPath) : QString();
}

bool MobileBackend::currentFavorite() const {
    const auto t = m_player->currentTrack();
    return t.has_value() && t->favorite;
}

bool MobileBackend::isPlaying() const {
    return m_player->isPlaying();
}

qint64 MobileBackend::positionMs() const {
    return m_player->positionMs();
}

qint64 MobileBackend::durationMs() const {
    return m_player->durationMs();
}

QString MobileBackend::formattedPosition() const {
    return formatDurationMs(m_player->positionMs());
}

QString MobileBackend::formattedDuration() const {
    return formatDurationMs(m_player->durationMs());
}

bool MobileBackend::isShuffle() const {
    return m_player->isShuffle();
}

int MobileBackend::repeatModeInt() const {
    return static_cast<int>(m_player->repeatMode());
}

QVariantList MobileBackend::spectrumBars() const {
    QVariantList list;
    list.reserve(m_bars.size());
    for (float v : m_bars) {
        list.append(static_cast<double>(v));
    }
    return list;
}

QVariantList MobileBackend::waveformPoints() const {
    QVariantList list;
    list.reserve(m_waveform.size());
    for (float v : m_waveform) {
        list.append(static_cast<double>(v));
    }
    return list;
}

void MobileBackend::setVisualizerMode(int mode) {
    const int clamped = std::clamp(mode, 0, 2);
    if (m_visualizerMode == clamped) return;
    m_visualizerMode = clamped;
    QSettings().setValue(QStringLiteral("ui/visualizerMode"), m_visualizerMode);
    emit visualizerModeChanged();
}

void MobileBackend::cycleVisualizerMode() {
    setVisualizerMode((m_visualizerMode + 1) % 3);
}

void MobileBackend::playTrackAt(int row) {
    const auto &tracks = m_tracksModel->tracks();
    if (row < 0 || row >= tracks.size()) return;
    m_player->setQueueAndPlay(tracks, row);
}

void MobileBackend::playAll(bool shuffled) {
    const auto &tracks = m_tracksModel->tracks();
    if (tracks.isEmpty()) return;
    m_player->setShuffle(shuffled);
    m_player->setQueueAndPlay(tracks, 0);
}

void MobileBackend::togglePlayPause() {
    m_player->togglePlayPause();
}

void MobileBackend::next() {
    m_player->next();
}

void MobileBackend::previous() {
    m_player->previous();
}

void MobileBackend::seek(qint64 ms) {
    m_player->seek(ms);
}

void MobileBackend::toggleShuffle() {
    m_player->setShuffle(!m_player->isShuffle());
}

void MobileBackend::cycleRepeatMode() {
    m_player->cycleRepeatMode();
}

void MobileBackend::toggleCurrentFavorite() {
    auto cur = m_player->currentTrack();
    if (!cur.has_value() || cur->id <= 0) return;
    cur->favorite = !cur->favorite;
    m_db->setFavorite(cur->id, cur->favorite);
    m_player->updateTrackMetadata(*cur);
    emit currentTrackChanged();
}

void MobileBackend::toggleTrackFavorite(int row) {
    const auto &tracks = m_tracksModel->tracks();
    if (row < 0 || row >= tracks.size()) return;
    Track t = tracks[row];
    if (t.id <= 0) return;
    t.favorite = !t.favorite;
    m_tracksModel->updateFavoriteAt(row, t.favorite);
    m_db->setFavorite(t.id, t.favorite);
    m_player->updateTrackMetadata(t);
    emit currentTrackChanged();
}

void MobileBackend::enqueueTrackNext(int row) {
    const auto &tracks = m_tracksModel->tracks();
    if (row < 0 || row >= tracks.size()) return;
    m_player->enqueueNext(tracks[row]);
    emit toastMessage(QStringLiteral("Se reproducirá a continuación: %1").arg(tracks[row].displayTitle()));
}

void MobileBackend::enqueueTrackLast(int row) {
    const auto &tracks = m_tracksModel->tracks();
    if (row < 0 || row >= tracks.size()) return;
    m_player->enqueueTracks({tracks[row]});
    emit toastMessage(QStringLiteral("Añadida a la cola: %1").arg(tracks[row].displayTitle()));
}

void MobileBackend::showAllTracks() {
    m_filterMode = QStringLiteral("all");
    m_viewTitle = QStringLiteral("Canciones");
    m_filterArtist.clear();
    m_filterAlbum.clear();
    m_filterPlaylistId = -1;
    emit viewChanged();
    refreshTracks();
}

void MobileBackend::showFavorites() {
    m_filterMode = QStringLiteral("favorites");
    m_viewTitle = QStringLiteral("Favoritos");
    m_filterArtist.clear();
    m_filterAlbum.clear();
    m_filterPlaylistId = -1;
    emit viewChanged();
    refreshTracks();
}

void MobileBackend::showArtistTracks(const QString &artist) {
    m_filterMode = QStringLiteral("artist");
    m_viewTitle = artist;
    m_filterArtist = artist;
    m_filterAlbum.clear();
    m_filterPlaylistId = -1;
    emit viewChanged();
    refreshTracks();
}

void MobileBackend::showAlbumTracks(const QString &album, const QString &artist) {
    m_filterMode = QStringLiteral("album");
    m_viewTitle = album;
    m_filterAlbum = album;
    m_filterArtist = artist;
    m_filterPlaylistId = -1;
    emit viewChanged();
    refreshTracks();
}

void MobileBackend::showPlaylistTracks(qint64 playlistId, const QString &name) {
    m_filterMode = QStringLiteral("playlist");
    m_viewTitle = name;
    m_filterPlaylistId = playlistId;
    m_filterArtist.clear();
    m_filterAlbum.clear();
    emit viewChanged();
    refreshTracks();
}

bool MobileBackend::createPlaylist(const QString &name) {
    const qint64 id = m_db->createPlaylist(name);
    if (id > 0) {
        emit toastMessage(QStringLiteral("Playlist «%1» creada").arg(name.trimmed()));
        return true;
    }
    emit toastMessage(QStringLiteral("No se pudo crear la playlist"));
    return false;
}

bool MobileBackend::deletePlaylist(qint64 playlistId) {
    if (m_filterMode == QStringLiteral("playlist") && m_filterPlaylistId == playlistId) {
        showAllTracks();
    }
    return m_db->deletePlaylist(playlistId);
}

bool MobileBackend::addTrackToPlaylist(int row, qint64 playlistId) {
    const auto &tracks = m_tracksModel->tracks();
    if (row < 0 || row >= tracks.size() || tracks[row].id <= 0) return false;
    const bool ok = m_db->addTracksToPlaylist(playlistId, {tracks[row].id});
    if (ok) {
        emit toastMessage(QStringLiteral("Añadida a la playlist"));
    }
    return ok;
}

bool MobileBackend::removeTrackFromCurrentPlaylist(int row) {
    if (m_filterMode != QStringLiteral("playlist") || m_filterPlaylistId <= 0) return false;
    const bool ok = m_db->removeTrackFromPlaylist(m_filterPlaylistId, row);
    if (ok) refreshTracks();
    return ok;
}

bool MobileBackend::saveQueueAsPlaylist(const QString &name) {
    const auto &q = m_player->queue();
    if (q.isEmpty()) return false;
    const qint64 plId = m_db->createPlaylist(name);
    if (plId <= 0) {
        emit toastMessage(QStringLiteral("Ya existe una playlist con ese nombre"));
        return false;
    }
    QList<qint64> ids;
    for (const auto &t : q) {
        if (t.id > 0) ids.append(t.id);
    }
    m_db->addTracksToPlaylist(plId, ids);
    emit toastMessage(QStringLiteral("Cola guardada como «%1»").arg(name.trimmed()));
    return true;
}

void MobileBackend::playPlaylist(qint64 playlistId) {
    const auto tracks = m_db->playlistTracks(playlistId);
    if (!tracks.isEmpty()) {
        m_player->setQueueAndPlay(tracks, 0);
    }
}

void MobileBackend::playQueueIndex(int index) {
    m_player->playQueueIndex(index);
}

void MobileBackend::removeQueueIndex(int index) {
    m_player->removeQueueItem(index);
}

void MobileBackend::moveQueueItem(int fromIndex, int toIndex) {
    m_player->moveQueueItem(fromIndex, toIndex);
}

void MobileBackend::clearQueue() {
    m_player->clearQueue();
}

void MobileBackend::requestStoragePermission() {
    m_android->requestStoragePermission();
}

void MobileBackend::requestVisualizerPermission() {
    m_android->requestRecordAudioPermission();
}

void MobileBackend::checkPermissions() {
    const bool prevStorage = m_hasStoragePerm;
    const bool prevVis = m_hasVisualizerPerm;
    m_hasStoragePerm = m_android->hasStoragePermission();
    m_hasVisualizerPerm = m_android->hasRecordAudioPermission();

    if (prevStorage != m_hasStoragePerm || prevVis != m_hasVisualizerPerm) {
        emit permissionsChanged();
    }

    if (!prevStorage && m_hasStoragePerm) {
        if (m_db->libraryFolders().isEmpty()) {
            const QString defaultMusic = QStringLiteral("/storage/emulated/0/Music");
            if (QDir(defaultMusic).exists()) {
                m_db->addLibraryFolder(defaultMusic);
                emit foldersChanged();
            }
        }
        rescanLibrary();
    }

    if (!prevVis && m_hasVisualizerPerm && m_player->isPlaying()) {
        m_android->startVisualizer();
    }
}

void MobileBackend::addMusicFolder(const QString &path) {
    if (path.trimmed().isEmpty()) return;
    if (m_db->addLibraryFolder(path.trimmed())) {
        const int imported = m_db->syncFolderWithPortableDatabase(path.trimmed());
        emit foldersChanged();
        if (imported > 0) {
            emit toastMessage(QStringLiteral("Cargadas %1 pistas desde BD portable").arg(imported));
        }
        rescanLibrary();
    }
}

void MobileBackend::removeMusicFolder(const QString &path) {
    if (m_db->removeLibraryFolder(path)) {
        emit foldersChanged();
        refreshTracks();
        refreshCollections();
    }
}

void MobileBackend::rescanLibrary() {
    if (!m_hasStoragePerm) {
        requestStoragePermission();
        return;
    }
    const QStringList folders = m_db->libraryFolders();
    if (folders.isEmpty()) {
        emit toastMessage(QStringLiteral("Añade una carpeta de música primero"));
        return;
    }
    const QStringList accessible = m_db->accessibleLibraryFolders();
    for (const QString &folder : accessible) {
        m_db->syncFolderWithPortableDatabase(folder);
    }
    if (accessible.isEmpty()) {
        emit toastMessage(QStringLiteral("Carpetas sin acceso temporalmente (datos conservados)"));
        return;
    }
    m_scanner->startScan(accessible, m_db->indexedTrackTimestamps());
}

QVariantList MobileBackend::listSubfolders(const QString &dirPath) const {
    QString target = dirPath.trimmed();
    if (target.isEmpty()) {
#ifdef Q_OS_ANDROID
        target = QStringLiteral("/storage/emulated/0");
#else
        target = QDir::homePath();
#endif
    }

    QVariantList out;
    QDir dir(target);
    if (!dir.exists()) return out;

    const QFileInfoList entries = dir.entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name | QDir::IgnoreCase);
    for (const auto &fi : entries) {
        if (fi.fileName().startsWith(QLatin1Char('.'))) continue;
        QVariantMap m;
        m[QStringLiteral("name")] = fi.fileName();
        m[QStringLiteral("path")] = fi.absoluteFilePath();
        out.append(m);
    }
    return out;
}

QString MobileBackend::parentFolder(const QString &dirPath) const {
    QDir dir(dirPath);
    if (dir.cdUp()) {
        return dir.absolutePath();
    }
    return dirPath;
}

void MobileBackend::refreshTracks() {
    QList<Track> list;
    if (m_filterMode == QStringLiteral("favorites")) {
        list = m_db->queryTracks(m_searchQuery, QString(), QString(), true);
    } else if (m_filterMode == QStringLiteral("artist")) {
        list = m_db->queryTracks(m_searchQuery, m_filterArtist, QString(), false);
    } else if (m_filterMode == QStringLiteral("album")) {
        list = m_db->queryTracks(m_searchQuery, m_filterArtist, m_filterAlbum, false);
    } else if (m_filterMode == QStringLiteral("playlist") && m_filterPlaylistId > 0) {
        list = m_db->playlistTracks(m_filterPlaylistId, m_searchQuery);
    } else {
        list = m_db->queryTracks(m_searchQuery, QString(), QString(), false);
    }

    const auto cur = m_player->currentTrack();
    m_tracksModel->setTracks(list, cur.has_value() ? cur->filePath : QString());
    emit tracksChanged();
}

void MobileBackend::refreshCollections() {
    m_artists.clear();
    for (const auto &a : m_db->artists(m_searchQuery)) {
        QVariantMap m;
        m[QStringLiteral("artist")] = a.artist;
        m[QStringLiteral("trackCount")] = a.trackCount;
        m[QStringLiteral("albumCount")] = a.albumCount;
        m_artists.append(m);
    }

    m_albums.clear();
    for (const auto &alb : m_db->albums(QString(), m_searchQuery)) {
        QVariantMap m;
        m[QStringLiteral("album")] = alb.album;
        m[QStringLiteral("artist")] = alb.artist;
        m[QStringLiteral("year")] = alb.year;
        m[QStringLiteral("trackCount")] = alb.trackCount;
        m[QStringLiteral("coverUrl")] = fileUrlOrEmpty(alb.coverPath);
        m_albums.append(m);
    }

    emit collectionsChanged();
}

void MobileBackend::refreshPlaylists() {
    m_playlists.clear();
    for (const auto &pl : m_db->playlists()) {
        QVariantMap m;
        m[QStringLiteral("id")] = pl.id;
        m[QStringLiteral("name")] = pl.name;
        m[QStringLiteral("trackCount")] = pl.trackCount;
        m_playlists.append(m);
    }
    emit playlistsChanged();
}

void MobileBackend::refreshQueue() {
    m_queueItems.clear();
    const auto &q = m_player->queue();
    const int curIdx = m_player->currentIndex();
    for (int i = 0; i < q.size(); ++i) {
        const auto &t = q[i];
        QVariantMap m;
        m[QStringLiteral("index")] = i;
        m[QStringLiteral("title")] = t.displayTitle();
        m[QStringLiteral("artist")] = t.displayArtist();
        m[QStringLiteral("duration")] = t.formattedDuration();
        m[QStringLiteral("isCurrent")] = (i == curIdx);
        m_queueItems.append(m);
    }
    emit queueChanged();
}

void MobileBackend::onAudioSamples(const QVector<float> &samples, int sampleRate) {
    if (samples.isEmpty()) return;
    m_sampleRate = sampleRate > 0 ? sampleRate : 44100;

    const int n = static_cast<int>(samples.size());
    const int start = std::max(0, n - kFftSize);
    for (int i = start; i < n; ++i) {
        m_ringBuffer[m_writePos] = samples[i];
        m_writePos = (m_writePos + 1) % kFftSize;
    }

    const int wfLen = static_cast<int>(m_waveform.size());
    for (int i = 0; i < wfLen; ++i) {
        const int idx = (m_writePos + (i * kFftSize) / wfLen) % kFftSize;
        m_waveform[i] = std::clamp(m_ringBuffer[idx], -1.0f, 1.0f);
    }

    std::vector<std::complex<double>> fft(kFftSize);
    for (int i = 0; i < kFftSize; ++i) {
        const int idx = (m_writePos + i) % kFftSize;
        const double w = 0.5 * (1.0 - std::cos(2.0 * kPi * i / (kFftSize - 1)));
        fft[i] = std::complex<double>(static_cast<double>(m_ringBuffer[idx]) * w, 0.0);
    }
    fftRadix2(fft);

    const int half = kFftSize / 2;
    const double minFreq = 40.0;
    const double maxFreq = std::min(15000.0, m_sampleRate * 0.48);
    const double binHz = static_cast<double>(m_sampleRate) / kFftSize;

    for (int b = 0; b < kBandCount; ++b) {
        const double f0 = minFreq * std::pow(maxFreq / minFreq, static_cast<double>(b) / kBandCount);
        const double f1 = minFreq * std::pow(maxFreq / minFreq, static_cast<double>(b + 1) / kBandCount);
        int i0 = std::clamp(static_cast<int>(std::floor(f0 / binHz)), 1, half - 1);
        int i1 = std::clamp(static_cast<int>(std::ceil(f1 / binHz)), i0 + 1, half);
        double peak = 0.0;
        for (int i = i0; i < i1; ++i) {
            const double mag = std::abs(fft[i]) / (kFftSize * 0.25);
            if (mag > peak) peak = mag;
        }
        const double db = 20.0 * std::log10(peak + 1e-6);
        m_targetBars[b] = static_cast<float>(std::clamp((db + 54.0) / 48.0, 0.0, 1.0));
    }
}

void MobileBackend::onVisualizerTick() {
    const bool playing = m_player->isPlaying();
    bool changed = false;

    for (int i = 0; i < kBandCount; ++i) {
        const float target = playing ? m_targetBars[i] : 0.0f;
        if (target > m_bars[i]) {
            m_bars[i] += (target - m_bars[i]) * 0.55f;
            changed = true;
        } else if (m_bars[i] > 0.003f) {
            m_bars[i] = std::max(0.0f, m_bars[i] - 0.045f);
            changed = true;
        } else {
            m_bars[i] = 0.0f;
        }
    }

    if (!playing) {
        for (float &w : m_waveform) {
            if (std::abs(w) > 0.003f) {
                w *= 0.8f;
                changed = true;
            } else {
                w = 0.0f;
            }
        }
    } else if (m_hasVisualizerPerm) {
        changed = true;
    }

    if (changed) {
        emit visualizerUpdated();
    }
}

} // namespace music
