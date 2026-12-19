#pragma once

#include "core/LibraryDatabase.h"
#include "core/LibraryScanner.h"
#include "core/PlayerController.h"
#include "mobile/AndroidBridge.h"
#include "models/Track.h"

#include <QAbstractListModel>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVector>

namespace music {

class TrackListModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles {
        TrackIdRole = Qt::UserRole + 1,
        TitleRole,
        ArtistRole,
        AlbumRole,
        DurationRole,
        FormatBadgeRole,
        FavoriteRole,
        CoverUrlRole,
        FilePathRole,
        TrackNumberRole,
        IsCurrentRole
    };

    explicit TrackListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setTracks(const QList<Track> &tracks, const QString &currentFilePath);
    void setCurrentFilePath(const QString &filePath);
    void updateFavoriteAt(int row, bool fav);

    const QList<Track> &tracks() const { return m_tracks; }

private:
    QList<Track> m_tracks;
    QString m_currentPath;
};

class MobileBackend : public QObject {
    Q_OBJECT

    Q_PROPERTY(TrackListModel *tracksModel READ tracksModel CONSTANT)
    Q_PROPERTY(int trackCount READ trackCount NOTIFY tracksChanged)
    Q_PROPERTY(QString viewTitle READ viewTitle NOTIFY viewChanged)
    Q_PROPERTY(QString filterMode READ filterMode NOTIFY viewChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY searchQueryChanged)

    // Current track & playback
    Q_PROPERTY(bool hasCurrentTrack READ hasCurrentTrack NOTIFY currentTrackChanged)
    Q_PROPERTY(QString currentTitle READ currentTitle NOTIFY currentTrackChanged)
    Q_PROPERTY(QString currentArtist READ currentArtist NOTIFY currentTrackChanged)
    Q_PROPERTY(QString currentAlbum READ currentAlbum NOTIFY currentTrackChanged)
    Q_PROPERTY(QString currentTech READ currentTech NOTIFY currentTrackChanged)
    Q_PROPERTY(QString currentCoverUrl READ currentCoverUrl NOTIFY currentTrackChanged)
    Q_PROPERTY(bool currentFavorite READ currentFavorite NOTIFY currentTrackChanged)

    Q_PROPERTY(bool playing READ isPlaying NOTIFY playbackStateChanged)
    Q_PROPERTY(qint64 positionMs READ positionMs NOTIFY positionChanged)
    Q_PROPERTY(qint64 durationMs READ durationMs NOTIFY durationChanged)
    Q_PROPERTY(QString formattedPosition READ formattedPosition NOTIFY positionChanged)
    Q_PROPERTY(QString formattedDuration READ formattedDuration NOTIFY durationChanged)
    Q_PROPERTY(bool shuffle READ isShuffle NOTIFY shuffleChanged)
    Q_PROPERTY(int repeatMode READ repeatModeInt NOTIFY repeatModeChanged)

    // Collections for QML views
    Q_PROPERTY(QVariantList artists READ artists NOTIFY collectionsChanged)
    Q_PROPERTY(QVariantList albums READ albums NOTIFY collectionsChanged)
    Q_PROPERTY(QVariantList playlists READ playlists NOTIFY playlistsChanged)
    Q_PROPERTY(QVariantList queueItems READ queueItems NOTIFY queueChanged)
    Q_PROPERTY(int currentQueueIndex READ currentQueueIndex NOTIFY queueChanged)

    // Lyrics
    Q_PROPERTY(bool hasLyrics READ hasLyrics NOTIFY lyricsChanged)
    Q_PROPERTY(bool isLyricsSynced READ isLyricsSynced NOTIFY lyricsChanged)
    Q_PROPERTY(QVariantList lyricsLines READ lyricsLines NOTIFY lyricsChanged)
    Q_PROPERTY(QString plainLyrics READ plainLyrics NOTIFY lyricsChanged)
    Q_PROPERTY(int activeLyricIndex READ activeLyricIndex NOTIFY activeLyricChanged)

    // Visualizer
    Q_PROPERTY(QVariantList spectrumBars READ spectrumBars NOTIFY visualizerUpdated)
    Q_PROPERTY(QVariantList waveformPoints READ waveformPoints NOTIFY visualizerUpdated)
    Q_PROPERTY(int visualizerMode READ visualizerMode WRITE setVisualizerMode NOTIFY visualizerModeChanged)
    Q_PROPERTY(bool hasVisualizerPermission READ hasVisualizerPermission NOTIFY permissionsChanged)

    // Permissions & Scanner
    Q_PROPERTY(bool hasStoragePermission READ hasStoragePermission NOTIFY permissionsChanged)
    Q_PROPERTY(bool scanning READ isScanning NOTIFY scanStateChanged)
    Q_PROPERTY(QString scanStatus READ scanStatus NOTIFY scanStateChanged)
    Q_PROPERTY(double scanProgress READ scanProgress NOTIFY scanStateChanged)
    Q_PROPERTY(QStringList libraryFolders READ libraryFolders NOTIFY foldersChanged)

public:
    explicit MobileBackend(QObject *parent = nullptr);
    ~MobileBackend() override;

    TrackListModel *tracksModel() const { return m_tracksModel; }
    int trackCount() const { return m_tracksModel->rowCount(); }
    QString viewTitle() const { return m_viewTitle; }
    QString filterMode() const { return m_filterMode; }
    QString searchQuery() const { return m_searchQuery; }
    void setSearchQuery(const QString &q);

    bool hasCurrentTrack() const;
    QString currentTitle() const;
    QString currentArtist() const;
    QString currentAlbum() const;
    QString currentTech() const;
    QString currentCoverUrl() const;
    bool currentFavorite() const;

    bool isPlaying() const;
    qint64 positionMs() const;
    qint64 durationMs() const;
    QString formattedPosition() const;
    QString formattedDuration() const;
    bool isShuffle() const;
    int repeatModeInt() const;

    QVariantList artists() const { return m_artists; }
    QVariantList albums() const { return m_albums; }
    QVariantList playlists() const { return m_playlists; }
    QVariantList queueItems() const { return m_queueItems; }
    int currentQueueIndex() const { return m_player->currentIndex(); }

    bool hasLyrics() const { return !m_lyrics.isEmpty(); }
    bool isLyricsSynced() const { return m_lyrics.isSynced; }
    QVariantList lyricsLines() const { return m_lyricsLines; }
    QString plainLyrics() const { return m_lyrics.plainText; }
    int activeLyricIndex() const { return m_activeLyricIndex; }

    QVariantList spectrumBars() const;
    QVariantList waveformPoints() const;
    int visualizerMode() const { return m_visualizerMode; }
    void setVisualizerMode(int mode);
    bool hasVisualizerPermission() const { return m_hasVisualizerPerm; }

    bool hasStoragePermission() const { return m_hasStoragePerm; }
    bool isScanning() const { return m_scanning; }
    QString scanStatus() const { return m_scanStatus; }
    double scanProgress() const { return m_scanProgress; }
    QStringList libraryFolders() const { return m_db->libraryFolders(); }

    // QML actions
    Q_INVOKABLE void playTrackAt(int row);
    Q_INVOKABLE void playAll(bool shuffled);
    Q_INVOKABLE void togglePlayPause();
    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    Q_INVOKABLE void seek(qint64 ms);
    Q_INVOKABLE void toggleShuffle();
    Q_INVOKABLE void cycleRepeatMode();
    Q_INVOKABLE void toggleCurrentFavorite();
    Q_INVOKABLE void toggleTrackFavorite(int row);

    Q_INVOKABLE void enqueueTrackNext(int row);
    Q_INVOKABLE void enqueueTrackLast(int row);

    // Filter switching
    Q_INVOKABLE void showAllTracks();
    Q_INVOKABLE void showFavorites();
    Q_INVOKABLE void showArtistTracks(const QString &artist);
    Q_INVOKABLE void showAlbumTracks(const QString &album, const QString &artist);
    Q_INVOKABLE void showPlaylistTracks(qint64 playlistId, const QString &name);

    // Playlists
    Q_INVOKABLE bool createPlaylist(const QString &name);
    Q_INVOKABLE bool deletePlaylist(qint64 playlistId);
    Q_INVOKABLE bool addTrackToPlaylist(int row, qint64 playlistId);
    Q_INVOKABLE bool removeTrackFromCurrentPlaylist(int row);
    Q_INVOKABLE bool saveQueueAsPlaylist(const QString &name);
    Q_INVOKABLE void playPlaylist(qint64 playlistId);

    // Queue management
    Q_INVOKABLE void playQueueIndex(int index);
    Q_INVOKABLE void removeQueueIndex(int index);
    Q_INVOKABLE void moveQueueItem(int fromIndex, int toIndex);
    Q_INVOKABLE void clearQueue();

    // Folders & permissions
    Q_INVOKABLE void requestStoragePermission();
    Q_INVOKABLE void requestVisualizerPermission();
    Q_INVOKABLE void checkPermissions();
    Q_INVOKABLE void addMusicFolder(const QString &path);
    Q_INVOKABLE void removeMusicFolder(const QString &path);
    Q_INVOKABLE void rescanLibrary();
    Q_INVOKABLE QVariantList listSubfolders(const QString &dirPath) const;
    Q_INVOKABLE QString parentFolder(const QString &dirPath) const;
    Q_INVOKABLE void cycleVisualizerMode();

signals:
    void tracksChanged();
    void viewChanged();
    void searchQueryChanged();
    void currentTrackChanged();
    void playbackStateChanged();
    void positionChanged();
    void durationChanged();
    void shuffleChanged();
    void repeatModeChanged();
    void collectionsChanged();
    void playlistsChanged();
    void queueChanged();
    void lyricsChanged();
    void activeLyricChanged();
    void visualizerUpdated();
    void visualizerModeChanged();
    void permissionsChanged();
    void scanStateChanged();
    void foldersChanged();
    void toastMessage(const QString &message);

private slots:
    void refreshTracks();
    void refreshCollections();
    void refreshPlaylists();
    void refreshQueue();
    void onAudioSamples(const QVector<float> &samples, int sampleRate);
    void onVisualizerTick();

private:
    static constexpr int kFftSize = 512;
    static constexpr int kBandCount = 28;

    LibraryDatabase *m_db = nullptr;
    LibraryScanner *m_scanner = nullptr;
    PlayerController *m_player = nullptr;
    AndroidBridge *m_android = nullptr;
    TrackListModel *m_tracksModel = nullptr;

    QString m_filterMode = QStringLiteral("all");
    QString m_viewTitle = QStringLiteral("Canciones");
    QString m_filterArtist;
    QString m_filterAlbum;
    qint64 m_filterPlaylistId = -1;
    QString m_searchQuery;

    QVariantList m_artists;
    QVariantList m_albums;
    QVariantList m_playlists;
    QVariantList m_queueItems;

    LyricsData m_lyrics;
    QVariantList m_lyricsLines;
    int m_activeLyricIndex = -1;

    bool m_hasStoragePerm = false;
    bool m_hasVisualizerPerm = false;
    bool m_scanning = false;
    QString m_scanStatus;
    double m_scanProgress = 0.0;

    // FFT visualizer state
    int m_visualizerMode = 0;
    int m_sampleRate = 44100;
    QVector<float> m_ringBuffer;
    int m_writePos = 0;
    QVector<float> m_bars;
    QVector<float> m_targetBars;
    QVector<float> m_waveform;
    QTimer *m_visTimer = nullptr;
};

} // namespace music
