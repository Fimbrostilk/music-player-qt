#pragma once

#include "core/LibraryDatabase.h"
#include "core/LibraryScanner.h"
#ifdef HAVE_MPRIS
#include "core/MprisAdaptor.h"
#endif
#ifdef HAVE_WINDOWS_SMTC
#include "core/WindowsSmtcAdaptor.h"
#endif
#include "core/PlayerController.h"
#include "models/Track.h"

#include <QAudioDevice>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QMainWindow>
#include <QShowEvent>
#include <QSystemTrayIcon>
#include <cstdint>

class QAction;
class QActionGroup;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QProgressBar;
class QPushButton;
class QSlider;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QTableWidget;
class QToolButton;

namespace music {

class FolderBrowserWidget;
class LyricsWidget;
class MarqueeLabel;
class VisualizerWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void openPaths(const QStringList &paths);

protected:
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    // Navigation & library
    void onNavSelectionChanged();
    void onPlaylistSelectionChanged();
    void onGroupFilterSelectionChanged();
    void onAlbumsTableSelectionChanged();
    void showGroupListContextMenu(const QPoint &pos);
    void showAlbumsTableContextMenu(const QPoint &pos);
    void setAlbumViewMode(int mode);
    void setFolderViewMode(int mode);
    void setLanguagePreference(const QString &langCode);
    void showAppearanceDialog();
    void refreshCurrentView();
    void refreshPlaylistsSidebar();

    // Library actions
    void addMusicFolder();
    void manageLibraryFolders();
    void rescanLibrary();
    void openAudioFiles();
    void createNewPlaylist();
    void importM3UPlaylist();
    void exportCurrentM3U();
    void showPlaylistContextMenu(const QPoint &pos);

    // Track table actions
    void onTrackDoubleClicked(int row, int col);
    void onTrackCellClicked(int row, int col);
    void showTrackContextMenu(const QPoint &pos);
    void playAllVisible(bool shuffled);
    void editTracksMetadata(const QList<music::Track> &tracks);
    void onFolderPathRenamed(const QString &oldPath, const QString &newPath);

    // Scanner slots
    void onScanStarted();
    void onScanProgress(int current, int total, const QString &currentFile);
    void onScanBatchReady(const QList<music::Track> &batch);
    void onScanFinished(const QStringList &folders,
                        const QSet<QString> &foundPaths,
                        int updatedCount,
                        bool cancelled);

    // Player slots
    void onCurrentTrackChanged(const std::optional<music::Track> &track, int queueIndex);
    void onPlaybackStateChanged(QMediaPlayer::PlaybackState state);
    void onPositionChanged(qint64 posMs);
    void onDurationChanged(qint64 durMs);
    void onVolumeChanged(float volume);
    void onMutedChanged(bool muted);
    void onShuffleChanged(bool enabled);
    void onRepeatModeChanged(music::RepeatMode mode);
    void onQueueChanged();
    void onTrackStartedPlaying(const music::Track &track);

    // Queue panel actions
    void playSelectedQueueItem();
    void moveQueueItemUp();
    void moveQueueItemDown();
    void removeSelectedQueueItem();
    void saveQueueAsPlaylist();

    // Now playing / lyrics / view / audio device actions
    void toggleCurrentTrackFavorite();
    void loadCustomLrcFile();
    void setScrollBarsHidden(bool hidden);
    void updateAudioDeviceInfo();
    void showAudioDeviceDialog();
    void showAboutDialog();

private:
    enum class ViewMode {
        AllTracks,
        Artists,
        Albums,
        Favorites,
        Folders,
        Playlist
    };

    enum class AlbumViewMode {
        Icons = 0,
        Compact = 1,
        Details = 2
    };

    void setupMenus();
    void setupUi();
    void setupTrayIcon();
    QWidget *createLeftSidebar();
    QWidget *createCenterPane();
    QWidget *createRightPanel();
    QWidget *createBottomPlayerBar();

    void populateTracksTable(const QList<Track> &tracks);
    void updateCoverLabels(const QString &coverPath);
    void refreshSidebarIcons();
    void refreshAllThemeIcons();
    void promptRestartForLanguage();
    QList<Track> selectedTableTracks() const;
    QList<int> selectedTableRows() const;
    void saveSettings();
    void loadSettings();

    // Core services
    LibraryDatabase *m_db = nullptr;
    LibraryScanner *m_scanner = nullptr;
    PlayerController *m_player = nullptr;
#ifdef HAVE_MPRIS
    MprisService *m_mpris = nullptr;
#endif
#ifdef HAVE_WINDOWS_SMTC
    WindowsSmtcService *m_smtc = nullptr;
#endif
    QSystemTrayIcon *m_trayIcon = nullptr;

    // View state
    ViewMode m_viewMode = ViewMode::AllTracks;
    AlbumViewMode m_albumViewMode = AlbumViewMode::Icons;
    qint64 m_activePlaylistId = -1;
    QString m_selectedArtist;
    QString m_selectedAlbum;
    QList<Track> m_visibleTracks;
    bool m_seeking = false;
    bool m_hideScrollBars = false;
    QAction *m_hideScrollBarsAction = nullptr;
    QActionGroup *m_albumViewActionGroup = nullptr;
    QActionGroup *m_folderViewActionGroup = nullptr;
    QActionGroup *m_languageActionGroup = nullptr;
    QPushButton *m_audioDeviceBtn = nullptr;
    QPushButton *m_newPlBtn = nullptr;
    QPushButton *m_addFolderBtn = nullptr;
    QPushButton *m_rescanBtn = nullptr;
    QPushButton *m_playAllBtn = nullptr;
    QPushButton *m_shuffleAllBtn = nullptr;
    QPushButton *m_queueUpBtn = nullptr;
    QPushButton *m_queueDownBtn = nullptr;
    QPushButton *m_queueRmBtn = nullptr;
    uint64_t m_lyricsRequestId = 0;
    uint64_t m_coverRequestId = 0;
    PlayerController::SuspendedMediaState m_pendingRenameMediaState;

    // Left sidebar
    QListWidget *m_navList = nullptr;
    QListWidget *m_playlistList = nullptr;
    QProgressBar *m_scanProgress = nullptr;
    QLabel *m_scanLabel = nullptr;

    // Center pane
    QLabel *m_viewHeaderLabel = nullptr;
    QWidget *m_albumViewBar = nullptr;
    QToolButton *m_albumIconsBtn = nullptr;
    QToolButton *m_albumCompactBtn = nullptr;
    QToolButton *m_albumDetailsBtn = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QStackedWidget *m_centerStack = nullptr;
    QSplitter *m_centerSplitter = nullptr;
    FolderBrowserWidget *m_folderBrowser = nullptr;
    QStackedWidget *m_groupStack = nullptr;
    QListWidget *m_groupList = nullptr;
    QTableWidget *m_albumsTable = nullptr;
    QTableWidget *m_tracksTable = nullptr;

    // Right panel
    QTabWidget *m_rightTabs = nullptr;
    QLabel *m_bigCoverLabel = nullptr;
    MarqueeLabel *m_npTitleLabel = nullptr;
    MarqueeLabel *m_npArtistLabel = nullptr;
    MarqueeLabel *m_npAlbumLabel = nullptr;
    QLabel *m_npTechLabel = nullptr;
    QPushButton *m_npAudioOutBtn = nullptr;
    QPushButton *m_npFavBtn = nullptr;
    VisualizerWidget *m_visualizer = nullptr;
    QListWidget *m_queueList = nullptr;
    LyricsWidget *m_lyricsWidget = nullptr;

    // Bottom player bar
    QLabel *m_miniCoverLabel = nullptr;
    MarqueeLabel *m_miniTitleLabel = nullptr;
    MarqueeLabel *m_miniArtistLabel = nullptr;
    QPushButton *m_shuffleBtn = nullptr;
    QPushButton *m_prevBtn = nullptr;
    QPushButton *m_playPauseBtn = nullptr;
    QPushButton *m_nextBtn = nullptr;
    QPushButton *m_repeatBtn = nullptr;
    QLabel *m_elapsedLabel = nullptr;
    QSlider *m_seekSlider = nullptr;
    QLabel *m_durationLabel = nullptr;
    QPushButton *m_barFavBtn = nullptr;
    QPushButton *m_muteBtn = nullptr;
    QSlider *m_volumeSlider = nullptr;
};

} // namespace music
