#include "ui/MainWindow.h"

#include "audio/AudioDsp.h"
#include "audio/LinuxHardwareProbe.h"
#include "core/LyricsParser.h"
#include "core/MetadataReader.h"
#include "ui/FolderBrowserWidget.h"
#include "ui/LyricsWidget.h"
#include "ui/MarqueeLabel.h"
#include "ui/MetadataEditorDialog.h"
#include "ui/VisualizerWidget.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QAudioFormat>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace music {

namespace {

constexpr int kColFav = 0;
constexpr int kColTrackNum = 1;
constexpr int kColTitle = 2;
constexpr int kColArtist = 3;
constexpr int kColAlbum = 4;
constexpr int kColDuration = 5;
constexpr int kColFormat = 6;

constexpr int kColAlbTitle = 0;
constexpr int kColAlbArtist = 1;
constexpr int kColAlbYear = 2;
constexpr int kColAlbTracks = 3;
constexpr int kColAlbDuration = 4;

class SortKeyTableItem : public QTableWidgetItem {
public:
    SortKeyTableItem(const QString &text, qint64 sortValue)
        : QTableWidgetItem(text)
        , m_sortValue(sortValue) {}

    bool operator<(const QTableWidgetItem &other) const override {
        if (const auto *o = dynamic_cast<const SortKeyTableItem *>(&other)) {
            return m_sortValue < o->m_sortValue;
        }
        return QTableWidgetItem::operator<(other);
    }

private:
    qint64 m_sortValue = 0;
};

QIcon themeIcon(const QString &name, QStyle::StandardPixmap fallback = QStyle::SP_CustomBase) {
    QIcon icon = QIcon::fromTheme(name);
    if (icon.isNull() && fallback != QStyle::SP_CustomBase) {
        icon = QApplication::style()->standardIcon(fallback);
    }
    return icon;
}

QPixmap tintPixmap(const QPixmap &src, const QColor &color) {
    if (src.isNull()) return src;
    QPixmap dst(src.size());
    dst.setDevicePixelRatio(src.devicePixelRatio());
    dst.fill(Qt::transparent);
    QPainter p(&dst);
    p.drawPixmap(0, 0, src);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(dst.rect(), color);
    p.end();
    return dst;
}

// Builds a dual-mode QIcon so monochrome/symbolic sidebar icons automatically contrast
// against both normal backgrounds (QPalette::Text) and selected highlights (QPalette::HighlightedText).
QIcon adaptiveSidebarIcon(const QString &themeName,
                          const QPalette &pal,
                          QStyle::StandardPixmap fallback = QStyle::SP_CustomBase) {
    QIcon base = QIcon::fromTheme(themeName + QStringLiteral("-symbolic"));
    if (base.isNull()) {
        base = themeIcon(themeName, fallback);
    }
    if (base.isNull()) {
        return base;
    }

    const QColor normalColor = pal.color(QPalette::Active, QPalette::Text);
    const QColor selectedColor = pal.color(QPalette::Active, QPalette::HighlightedText);

    QIcon adapted;
    for (int sz : {16, 22, 32}) {
        const QPixmap pm = base.pixmap(QSize(sz, sz));
        if (pm.isNull()) continue;
        adapted.addPixmap(tintPixmap(pm, normalColor), QIcon::Normal, QIcon::Off);
        adapted.addPixmap(tintPixmap(pm, normalColor), QIcon::Active, QIcon::Off);
        adapted.addPixmap(tintPixmap(pm, selectedColor), QIcon::Selected, QIcon::Off);
        adapted.addPixmap(tintPixmap(pm, selectedColor), QIcon::Selected, QIcon::On);
    }
    return adapted.isNull() ? base : adapted;
}

QString formatSampleRateKHz(int hz) {
    if (hz <= 0) return QStringLiteral("-");
    return QStringLiteral("%1 kHz").arg(QString::number(hz / 1000.0, 'f', (hz % 1000 == 0) ? 0 : 1));
}

QString formatChannelsLabel(int channels) {
    if (channels <= 0) return QStringLiteral("-");
    if (channels == 1) return QStringLiteral("1 canal (Mono)");
    if (channels == 2) return QStringLiteral("2 canales (Estéreo)");
    return QStringLiteral("%1 canales").arg(channels);
}

QPixmap loadCoverPixmap(const QString &path, const QSize &size) {
    QPixmap pix;
    if (!path.isEmpty() && QFileInfo::exists(path)) {
        pix.load(path);
    }
    if (pix.isNull()) {
        pix = QIcon(QStringLiteral(":/app_icon.svg")).pixmap(size);
    }
    return pix.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_db(new LibraryDatabase(this))
    , m_scanner(new LibraryScanner(this))
    , m_player(new PlayerController(this))
#ifdef HAVE_MPRIS
    , m_mpris(new MprisService(m_player, this))
#endif
{
    setWindowTitle(QStringLiteral("Music Player Qt"));
    setWindowIcon(QIcon(QStringLiteral(":/app_icon.svg")));
    setAcceptDrops(true);
    resize(1220, 780);

    m_db->open();

    setupMenus();
    setupUi();
    setupTrayIcon();

    // Connect DB & scanner
    connect(m_db, &LibraryDatabase::libraryChanged, this, &MainWindow::refreshCurrentView);
    connect(m_db, &LibraryDatabase::playlistsChanged, this, &MainWindow::refreshPlaylistsSidebar);

    connect(m_scanner, &LibraryScanner::scanStarted, this, &MainWindow::onScanStarted);
    connect(m_scanner, &LibraryScanner::scanProgress, this, &MainWindow::onScanProgress);
    connect(m_scanner, &LibraryScanner::tracksBatchReady, this, &MainWindow::onScanBatchReady);
    connect(m_scanner, &LibraryScanner::scanFinished, this, &MainWindow::onScanFinished);

    // Connect player
    connect(m_player, &PlayerController::currentTrackChanged, this, &MainWindow::onCurrentTrackChanged);
    connect(m_player, &PlayerController::playbackStateChanged, this, &MainWindow::onPlaybackStateChanged);
    connect(m_player, &PlayerController::positionChanged, this, &MainWindow::onPositionChanged);
    connect(m_player, &PlayerController::durationChanged, this, &MainWindow::onDurationChanged);
    connect(m_player, &PlayerController::volumeChanged, this, &MainWindow::onVolumeChanged);
    connect(m_player, &PlayerController::mutedChanged, this, &MainWindow::onMutedChanged);
    connect(m_player, &PlayerController::shuffleChanged, this, &MainWindow::onShuffleChanged);
    connect(m_player, &PlayerController::repeatModeChanged, this, &MainWindow::onRepeatModeChanged);
    connect(m_player, &PlayerController::queueChanged, this, &MainWindow::onQueueChanged);
    connect(m_player, &PlayerController::trackStartedPlaying, this, &MainWindow::onTrackStartedPlaying);
    connect(m_player, &PlayerController::audioSamplesReady, m_visualizer, &VisualizerWidget::pushAudioSamples);
    connect(m_player, &PlayerController::audioDeviceChanged, this, [this](const QAudioDevice &) {
        updateAudioDeviceInfo();
    });
    connect(m_player, &PlayerController::audioDevicesChanged, this, &MainWindow::updateAudioDeviceInfo);
    connect(m_player, &PlayerController::audioEngineSettingsChanged,
            this, [this](const AudioEngineSettings &) { updateAudioDeviceInfo(); });
    connect(m_player, &PlayerController::signalPathChanged,
            this, [this](const SignalPathInfo &) { updateAudioDeviceInfo(); });
    connect(m_player, &PlayerController::playbackError, this, [this](const QString &err) {
        statusBar()->showMessage(QStringLiteral("Error de reproducción: %1").arg(err), 5000);
    });

#ifdef HAVE_MPRIS
    // Connect MPRIS2 KDE actions
    connect(m_mpris, &MprisService::raiseRequested, this, [this]() {
        showNormal();
        raise();
        activateWindow();
    });
    connect(m_mpris, &MprisService::quitRequested, this, &QWidget::close);
#endif

    // Keyboard shortcuts
    auto *spaceSc = new QShortcut(QKeySequence(Qt::Key_Space), this);
    connect(spaceSc, &QShortcut::activated, this, [this]() {
        if (!qobject_cast<QLineEdit *>(focusWidget())) {
            m_player->togglePlayPause();
        }
    });
    auto *searchSc = new QShortcut(QKeySequence::Find, this);
    connect(searchSc, &QShortcut::activated, this, [this]() {
        m_searchEdit->setFocus();
        m_searchEdit->selectAll();
    });
    auto *volUpSc = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Up")), this);
    connect(volUpSc, &QShortcut::activated, this, [this]() {
        m_player->setVolume(m_player->volume() + 0.05f);
    });
    auto *volDownSc = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Down")), this);
    connect(volDownSc, &QShortcut::activated, this, [this]() {
        m_player->setVolume(m_player->volume() - 0.05f);
    });
    auto *muteSc = new QShortcut(QKeySequence(QStringLiteral("Ctrl+M")), this);
    connect(muteSc, &QShortcut::activated, this, [this]() {
        m_player->setMuted(!m_player->isMuted());
    });

    loadSettings();
    refreshSidebarIcons();
    refreshPlaylistsSidebar();
    refreshCurrentView();
    updateCoverLabels(QString());
    updateAudioDeviceInfo();

    // On very first run, auto-register user's Music directory if it exists
    QSettings s;
    if (!s.value(QStringLiteral("library/initialized"), false).toBool()) {
        s.setValue(QStringLiteral("library/initialized"), true);
        const QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        if (!musicDir.isEmpty() && QDir(musicDir).exists() && m_db->libraryFolders().isEmpty()) {
            m_db->addLibraryFolder(musicDir);
            rescanLibrary();
        }
    } else if (!m_db->libraryFolders().isEmpty()) {
        rescanLibrary();
    }
}

MainWindow::~MainWindow() {
    m_scanner->cancel();
}

void MainWindow::closeEvent(QCloseEvent *event) {
    saveSettings();
    m_scanner->cancel();
    m_player->stop();
    if (m_trayIcon) {
        m_trayIcon->hide();
    }
    event->accept();
}

void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
        refreshSidebarIcons();
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void MainWindow::dropEvent(QDropEvent *event) {
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        }
    }
    if (!paths.isEmpty()) {
        openPaths(paths);
        event->acceptProposedAction();
    }
}

void MainWindow::openPaths(const QStringList &paths) {
    QList<Track> tracks;
    for (const QString &p : paths) {
        QFileInfo fi(p);
        if (!fi.exists()) continue;

        if (fi.isDir()) {
            QDirIterator it(p, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString fp = QFileInfo(it.next()).absoluteFilePath();
                if (isSupportedAudioFile(fp)) {
                    if (auto existing = m_db->trackByPath(fp)) {
                        tracks.append(*existing);
                    } else {
                        tracks.append(MetadataReader::readTrack(fp));
                    }
                }
            }
        } else if (fi.suffix().compare(QStringLiteral("m3u"), Qt::CaseInsensitive) == 0 ||
                   fi.suffix().compare(QStringLiteral("m3u8"), Qt::CaseInsensitive) == 0) {
            tracks.append(m_db->importM3U(fi.absoluteFilePath()));
        } else if (isSupportedAudioFile(fi.absoluteFilePath())) {
            if (auto existing = m_db->trackByPath(fi.absoluteFilePath())) {
                tracks.append(*existing);
            } else {
                tracks.append(MetadataReader::readTrack(fi.absoluteFilePath()));
            }
        }
    }

    if (!tracks.isEmpty()) {
        m_player->setQueueAndPlay(tracks, 0);
        statusBar()->showMessage(QStringLiteral("Reproduciendo %1 pista(s).").arg(tracks.size()), 3500);
    }
}

void MainWindow::setupMenus() {
    auto *fileMenu = menuBar()->addMenu(QStringLiteral("&Archivo"));
    fileMenu->addAction(themeIcon(QStringLiteral("document-open"), QStyle::SP_DialogOpenButton),
                        QStringLiteral("Abrir archivos de audio..."), QKeySequence::Open,
                        this, &MainWindow::openAudioFiles);
    fileMenu->addAction(themeIcon(QStringLiteral("folder-new"), QStyle::SP_DirOpenIcon),
                        QStringLiteral("Añadir carpeta a la biblioteca..."),
                        QKeySequence(QStringLiteral("Ctrl+Shift+O")),
                        this, &MainWindow::addMusicFolder);
    fileMenu->addAction(themeIcon(QStringLiteral("configure")),
                        QStringLiteral("Carpetas de biblioteca..."),
                        this, &MainWindow::manageLibraryFolders);
    fileMenu->addAction(themeIcon(QStringLiteral("view-refresh"), QStyle::SP_BrowserReload),
                        QStringLiteral("Reescanear biblioteca"), QKeySequence(Qt::Key_F5),
                        this, &MainWindow::rescanLibrary);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("Importar playlist M3U..."), this, &MainWindow::importM3UPlaylist);
    fileMenu->addAction(QStringLiteral("Exportar vista/playlist actual a M3U..."), this, &MainWindow::exportCurrentM3U);
    fileMenu->addSeparator();
    fileMenu->addAction(themeIcon(QStringLiteral("application-exit"), QStyle::SP_DialogCloseButton),
                        QStringLiteral("&Salir"), QKeySequence::Quit, this, &QWidget::close);

    auto *playMenu = menuBar()->addMenu(QStringLiteral("&Reproducción"));
    playMenu->addAction(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                        QStringLiteral("Reproducir / Pausar"), this, [this]() { m_player->togglePlayPause(); });
    playMenu->addAction(themeIcon(QStringLiteral("media-skip-backward"), QStyle::SP_MediaSkipBackward),
                        QStringLiteral("Anterior"), QKeySequence(QStringLiteral("Ctrl+Left")),
                        m_player, &PlayerController::previous);
    playMenu->addAction(themeIcon(QStringLiteral("media-skip-forward"), QStyle::SP_MediaSkipForward),
                        QStringLiteral("Siguiente"), QKeySequence(QStringLiteral("Ctrl+Right")),
                        m_player, &PlayerController::next);
    playMenu->addAction(themeIcon(QStringLiteral("media-playback-stop"), QStyle::SP_MediaStop),
                        QStringLiteral("Detener"), m_player, &PlayerController::stop);
    playMenu->addSeparator();
    playMenu->addAction(QStringLiteral("Alternar aleatorio"), this, [this]() {
        m_player->setShuffle(!m_player->isShuffle());
    });
    playMenu->addAction(QStringLiteral("Cambiar modo repetición"), m_player, &PlayerController::cycleRepeatMode);
    playMenu->addSeparator();
    playMenu->addAction(themeIcon(QStringLiteral("audio-card"), QStyle::SP_MediaVolume),
                        QStringLiteral("Motor de audio, DAC y Ecualizador..."),
                        this, &MainWindow::showAudioDeviceDialog);

    auto *viewMenu = menuBar()->addMenu(QStringLiteral("&Ver"));
    auto *albumViewMenu = viewMenu->addMenu(QStringLiteral("Vista de álbumes"));
    m_albumViewActionGroup = new QActionGroup(this);
    m_albumViewActionGroup->setExclusive(true);

    auto addAlbumViewAct = [&](const QString &label, const QString &iconName, AlbumViewMode mode) {
        auto *act = albumViewMenu->addAction(themeIcon(iconName), label);
        act->setCheckable(true);
        act->setData(static_cast<int>(mode));
        m_albumViewActionGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, mode]() {
            setAlbumViewMode(static_cast<int>(mode));
        });
    };
    addAlbumViewAct(QStringLiteral("Iconos"), QStringLiteral("view-list-icons"), AlbumViewMode::Icons);
    addAlbumViewAct(QStringLiteral("Compacta"), QStringLiteral("view-list-text"), AlbumViewMode::Compact);
    addAlbumViewAct(QStringLiteral("Detallada"), QStringLiteral("view-list-details"), AlbumViewMode::Details);
    m_albumViewActionGroup->actions().first()->setChecked(true);

    auto *folderViewMenu = viewMenu->addMenu(QStringLiteral("Vista de carpetas"));
    m_folderViewActionGroup = new QActionGroup(this);
    m_folderViewActionGroup->setExclusive(true);

    auto addFolderViewAct = [&](const QString &label, const QString &iconName, FolderBrowserWidget::ViewMode mode) {
        auto *act = folderViewMenu->addAction(themeIcon(iconName), label);
        act->setCheckable(true);
        act->setData(static_cast<int>(mode));
        m_folderViewActionGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, mode]() {
            setFolderViewMode(static_cast<int>(mode));
        });
    };
    addFolderViewAct(QStringLiteral("Iconos"), QStringLiteral("view-list-icons"), FolderBrowserWidget::ViewMode::Icons);
    addFolderViewAct(QStringLiteral("Compacta"), QStringLiteral("view-list-text"), FolderBrowserWidget::ViewMode::Compact);
    addFolderViewAct(QStringLiteral("Detallada"), QStringLiteral("view-list-details"), FolderBrowserWidget::ViewMode::Details);
    m_folderViewActionGroup->actions().first()->setChecked(true);

    viewMenu->addSeparator();
    m_hideScrollBarsAction = viewMenu->addAction(QStringLiteral("Ocultar barras de desplazamiento"));
    m_hideScrollBarsAction->setCheckable(true);
    connect(m_hideScrollBarsAction, &QAction::toggled, this, &MainWindow::setScrollBarsHidden);

    auto *helpMenu = menuBar()->addMenu(QStringLiteral("A&yuda"));
    helpMenu->addAction(themeIcon(QStringLiteral("help-about"), QStyle::SP_MessageBoxInformation),
                        QStringLiteral("Acerca de Music Player Qt"), this, &MainWindow::showAboutDialog);
}

void MainWindow::setupTrayIcon() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;

    m_trayIcon = new QSystemTrayIcon(QIcon(QStringLiteral(":/app_icon.svg")), this);
    m_trayIcon->setToolTip(QStringLiteral("Music Player Qt"));

    auto *trayMenu = new QMenu(this);
    trayMenu->addAction(QStringLiteral("Mostrar ventana"), this, [this]() {
        showNormal();
        raise();
        activateWindow();
    });
    trayMenu->addSeparator();
    trayMenu->addAction(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                        QStringLiteral("Reproducir / Pausar"), m_player, &PlayerController::togglePlayPause);
    trayMenu->addAction(themeIcon(QStringLiteral("media-skip-backward"), QStyle::SP_MediaSkipBackward),
                        QStringLiteral("Anterior"), m_player, &PlayerController::previous);
    trayMenu->addAction(themeIcon(QStringLiteral("media-skip-forward"), QStyle::SP_MediaSkipForward),
                        QStringLiteral("Siguiente"), m_player, &PlayerController::next);
    trayMenu->addSeparator();
    trayMenu->addAction(themeIcon(QStringLiteral("audio-volume-high"), QStyle::SP_MediaVolume),
                        QStringLiteral("Subir volumen (+5%)"), this, [this]() {
        m_player->setVolume(m_player->volume() + 0.05f);
    });
    trayMenu->addAction(themeIcon(QStringLiteral("audio-volume-low"), QStyle::SP_MediaVolume),
                        QStringLiteral("Bajar volumen (-5%)"), this, [this]() {
        m_player->setVolume(m_player->volume() - 0.05f);
    });
    trayMenu->addAction(themeIcon(QStringLiteral("audio-volume-muted"), QStyle::SP_MediaVolumeMuted),
                        QStringLiteral("Silenciar / Activar sonido"), this, [this]() {
        m_player->setMuted(!m_player->isMuted());
    });
    trayMenu->addSeparator();
    trayMenu->addAction(QStringLiteral("Salir"), this, &QWidget::close);

    m_trayIcon->setContextMenu(trayMenu);
    connect(m_trayIcon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) {
            if (isVisible()) {
                hide();
            } else {
                showNormal();
                raise();
                activateWindow();
            }
        }
    });
    m_trayIcon->show();
}

void MainWindow::setupUi() {
    auto *central = new QWidget(this);
    auto *rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(6, 6, 6, 4);
    rootLayout->setSpacing(6);

    auto *mainSplitter = new QSplitter(Qt::Horizontal, central);
    mainSplitter->addWidget(createLeftSidebar());
    mainSplitter->addWidget(createCenterPane());
    mainSplitter->addWidget(createRightPanel());
    mainSplitter->setSizes({215, 670, 320});
    mainSplitter->setStretchFactor(0, 0);
    mainSplitter->setStretchFactor(1, 3);
    mainSplitter->setStretchFactor(2, 1);

    rootLayout->addWidget(mainSplitter, 1);
    rootLayout->addWidget(createBottomPlayerBar());

    setCentralWidget(central);

    m_audioDeviceBtn = new QPushButton(themeIcon(QStringLiteral("audio-card"), QStyle::SP_MediaVolume),
                                       QStringLiteral("Audio: ..."), this);
    m_audioDeviceBtn->setFlat(true);
    m_audioDeviceBtn->setCursor(Qt::PointingHandCursor);
    connect(m_audioDeviceBtn, &QPushButton::clicked, this, &MainWindow::showAudioDeviceDialog);
    statusBar()->addPermanentWidget(m_audioDeviceBtn);

#ifdef HAVE_MPRIS
    statusBar()->showMessage(
        m_mpris->isRegistered()
            ? QStringLiteral("Listo • MPRIS2 activo (integrado con KDE)")
            : QStringLiteral("Listo"),
        4000);
#else
    statusBar()->showMessage(QStringLiteral("Listo"), 4000);
#endif
}

QWidget *MainWindow::createLeftSidebar() {
    auto *panel = new QWidget(this);
    panel->setMinimumWidth(190);
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(6);

    auto *libTitle = new QLabel(QStringLiteral("BIBLIOTECA"), panel);
    {
        QFont f = libTitle->font();
        f.setBold(true);
        f.setPointSize(std::max(8, f.pointSize() - 1));
        libTitle->setFont(f);
    }
    layout->addWidget(libTitle);

    m_navList = new QListWidget(panel);
    m_navList->setMaximumHeight(176);
    m_navList->setFrameShape(QFrame::StyledPanel);

    auto addNav = [this](const QString &label, const QString &iconName, ViewMode mode) {
        auto *item = new QListWidgetItem(adaptiveSidebarIcon(iconName, palette()), label, m_navList);
        item->setData(Qt::UserRole, static_cast<int>(mode));
        item->setData(Qt::UserRole + 2, iconName);
    };
    addNav(QStringLiteral("Todas las canciones"), QStringLiteral("folder-music"), ViewMode::AllTracks);
    addNav(QStringLiteral("Artistas"), QStringLiteral("view-media-artist"), ViewMode::Artists);
    addNav(QStringLiteral("Álbumes"), QStringLiteral("media-optical-audio"), ViewMode::Albums);
    addNav(QStringLiteral("Favoritos"), QStringLiteral("emblem-favorite"), ViewMode::Favorites);
    addNav(QStringLiteral("Carpetas"), QStringLiteral("folder"), ViewMode::Folders);
    m_navList->setCurrentRow(0);
    connect(m_navList, &QListWidget::currentRowChanged, this, &MainWindow::onNavSelectionChanged);
    layout->addWidget(m_navList);

    // Playlists header + add button
    auto *plHeader = new QHBoxLayout();
    auto *plTitle = new QLabel(QStringLiteral("PLAYLISTS"), panel);
    {
        QFont f = plTitle->font();
        f.setBold(true);
        f.setPointSize(std::max(8, f.pointSize() - 1));
        plTitle->setFont(f);
    }
    auto *newPlBtn = new QPushButton(themeIcon(QStringLiteral("list-add")), QString(), panel);
    newPlBtn->setToolTip(QStringLiteral("Nueva playlist"));
    newPlBtn->setFixedSize(26, 26);
    connect(newPlBtn, &QPushButton::clicked, this, &MainWindow::createNewPlaylist);
    plHeader->addWidget(plTitle, 1);
    plHeader->addWidget(newPlBtn);
    layout->addLayout(plHeader);

    m_playlistList = new QListWidget(panel);
    m_playlistList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_playlistList, &QListWidget::itemClicked, this, &MainWindow::onPlaylistSelectionChanged);
    connect(m_playlistList, &QListWidget::customContextMenuRequested, this, &MainWindow::showPlaylistContextMenu);
    layout->addWidget(m_playlistList, 1);

    // Folder actions
    auto *addFolderBtn = new QPushButton(themeIcon(QStringLiteral("folder-new"), QStyle::SP_DirOpenIcon),
                                         QStringLiteral("Añadir carpeta..."), panel);
    auto *rescanBtn = new QPushButton(themeIcon(QStringLiteral("view-refresh"), QStyle::SP_BrowserReload),
                                      QStringLiteral("Reescanear"), panel);
    connect(addFolderBtn, &QPushButton::clicked, this, &MainWindow::addMusicFolder);
    connect(rescanBtn, &QPushButton::clicked, this, &MainWindow::rescanLibrary);
    layout->addWidget(addFolderBtn);
    layout->addWidget(rescanBtn);

    m_scanLabel = new QLabel(panel);
    m_scanLabel->setWordWrap(true);
    m_scanLabel->hide();
    m_scanProgress = new QProgressBar(panel);
    m_scanProgress->setMaximumHeight(8);
    m_scanProgress->setTextVisible(false);
    m_scanProgress->hide();
    layout->addWidget(m_scanLabel);
    layout->addWidget(m_scanProgress);

    return panel;
}

QWidget *MainWindow::createCenterPane() {
    auto *pane = new QWidget(this);
    auto *layout = new QVBoxLayout(pane);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(6);

    // Header + search + quick play actions
    auto *topRow = new QHBoxLayout();
    m_viewHeaderLabel = new QLabel(QStringLiteral("Todas las canciones"), pane);
    {
        QFont f = m_viewHeaderLabel->font();
        f.setPointSize(f.pointSize() + 3);
        f.setBold(true);
        m_viewHeaderLabel->setFont(f);
    }

    // Dolphin-style view mode switcher (visible on Albums view)
    m_albumViewBar = new QWidget(pane);
    auto *albModeRow = new QHBoxLayout(m_albumViewBar);
    albModeRow->setContentsMargins(0, 0, 0, 0);
    albModeRow->setSpacing(2);

    auto makeModeBtn = [&](const QString &iconName, const QString &tip, AlbumViewMode mode) {
        auto *btn = new QToolButton(m_albumViewBar);
        btn->setIcon(themeIcon(iconName, QStyle::SP_FileDialogListView));
        btn->setToolTip(tip);
        btn->setCheckable(true);
        btn->setAutoRaise(true);
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(30, 28);
        connect(btn, &QToolButton::clicked, this, [this, mode]() {
            setAlbumViewMode(static_cast<int>(mode));
        });
        return btn;
    };

    m_albumIconsBtn = makeModeBtn(QStringLiteral("view-list-icons"), QStringLiteral("Vista de iconos (cuadrícula)"), AlbumViewMode::Icons);
    m_albumCompactBtn = makeModeBtn(QStringLiteral("view-list-text"), QStringLiteral("Vista compacta"), AlbumViewMode::Compact);
    m_albumDetailsBtn = makeModeBtn(QStringLiteral("view-list-details"), QStringLiteral("Vista detallada (una línea por álbum)"), AlbumViewMode::Details);
    m_albumIconsBtn->setChecked(true);

    auto *albModeGroup = new QButtonGroup(m_albumViewBar);
    albModeGroup->setExclusive(true);
    albModeGroup->addButton(m_albumIconsBtn);
    albModeGroup->addButton(m_albumCompactBtn);
    albModeGroup->addButton(m_albumDetailsBtn);

    albModeRow->addWidget(m_albumIconsBtn);
    albModeRow->addWidget(m_albumCompactBtn);
    albModeRow->addWidget(m_albumDetailsBtn);
    m_albumViewBar->hide();

    m_searchEdit = new QLineEdit(pane);
    m_searchEdit->setPlaceholderText(QStringLiteral("Buscar canción, artista o álbum... (Ctrl+F)"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setMaximumWidth(320);

    auto *playAllBtn = new QPushButton(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                                       QStringLiteral("Reproducir"), pane);
    auto *shuffleAllBtn = new QPushButton(themeIcon(QStringLiteral("media-playlist-shuffle")),
                                          QStringLiteral("Aleatorio"), pane);

    connect(m_searchEdit, &QLineEdit::textChanged, this, &MainWindow::refreshCurrentView);
    connect(playAllBtn, &QPushButton::clicked, this, [this]() { playAllVisible(false); });
    connect(shuffleAllBtn, &QPushButton::clicked, this, [this]() { playAllVisible(true); });

    topRow->addWidget(m_viewHeaderLabel, 1);
    topRow->addWidget(m_albumViewBar);
    topRow->addWidget(m_searchEdit);
    topRow->addWidget(playAllBtn);
    topRow->addWidget(shuffleAllBtn);
    layout->addLayout(topRow);

    // Splitter with optional Artist/Album browser on top and Tracks table below
    m_centerSplitter = new QSplitter(Qt::Vertical, pane);

    m_groupStack = new QStackedWidget(m_centerSplitter);
    m_groupStack->hide();

    m_groupList = new QListWidget(m_groupStack);
    m_groupList->setWrapping(true);
    m_groupList->setResizeMode(QListView::Adjust);
    m_groupList->setMovement(QListView::Static);
    m_groupList->setSpacing(6);
    m_groupList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_groupList, &QListWidget::itemSelectionChanged, this, &MainWindow::onGroupFilterSelectionChanged);
    connect(m_groupList, &QListWidget::customContextMenuRequested, this, &MainWindow::showGroupListContextMenu);
    connect(m_groupList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        if (!m_visibleTracks.isEmpty()) {
            m_player->setQueueAndPlay(m_visibleTracks, 0);
        }
    });

    m_albumsTable = new QTableWidget(0, 5, m_groupStack);
    m_albumsTable->setHorizontalHeaderLabels({
        QStringLiteral("Álbum"), QStringLiteral("Artista"), QStringLiteral("Año"),
        QStringLiteral("Pistas"), QStringLiteral("Duración")
    });
    m_albumsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_albumsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_albumsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_albumsTable->setAlternatingRowColors(true);
    m_albumsTable->setShowGrid(false);
    m_albumsTable->setIconSize(QSize(28, 28));
    m_albumsTable->setContextMenuPolicy(Qt::CustomContextMenu);
    m_albumsTable->verticalHeader()->setVisible(false);
    m_albumsTable->verticalHeader()->setDefaultSectionSize(34);
    m_albumsTable->horizontalHeader()->setSectionResizeMode(kColAlbTitle, QHeaderView::Stretch);
    m_albumsTable->setColumnWidth(kColAlbArtist, 190);
    m_albumsTable->setColumnWidth(kColAlbYear, 64);
    m_albumsTable->setColumnWidth(kColAlbTracks, 66);
    m_albumsTable->setColumnWidth(kColAlbDuration, 80);
    connect(m_albumsTable, &QTableWidget::itemSelectionChanged, this, &MainWindow::onAlbumsTableSelectionChanged);
    connect(m_albumsTable, &QTableWidget::customContextMenuRequested, this, &MainWindow::showAlbumsTableContextMenu);
    connect(m_albumsTable, &QTableWidget::cellDoubleClicked, this, [this](int, int) {
        if (!m_visibleTracks.isEmpty()) {
            m_player->setQueueAndPlay(m_visibleTracks, 0);
        }
    });

    m_groupStack->addWidget(m_groupList);
    m_groupStack->addWidget(m_albumsTable);

    m_tracksTable = new QTableWidget(0, 7, m_centerSplitter);
    m_tracksTable->setHorizontalHeaderLabels({
        QStringLiteral("♥"), QStringLiteral("#"), QStringLiteral("Título"),
        QStringLiteral("Artista"), QStringLiteral("Álbum"), QStringLiteral("Duración"), QStringLiteral("Formato")
    });
    m_tracksTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tracksTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tracksTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tracksTable->setAlternatingRowColors(true);
    m_tracksTable->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tracksTable->verticalHeader()->setVisible(false);
    m_tracksTable->setColumnWidth(kColFav, 32);
    m_tracksTable->setColumnWidth(kColTrackNum, 36);
    m_tracksTable->horizontalHeader()->setSectionResizeMode(kColTitle, QHeaderView::Stretch);
    m_tracksTable->setColumnWidth(kColArtist, 160);
    m_tracksTable->setColumnWidth(kColAlbum, 160);
    m_tracksTable->setColumnWidth(kColDuration, 68);
    m_tracksTable->setColumnWidth(kColFormat, 108);

    connect(m_tracksTable, &QTableWidget::cellDoubleClicked, this, &MainWindow::onTrackDoubleClicked);
    connect(m_tracksTable, &QTableWidget::cellClicked, this, &MainWindow::onTrackCellClicked);
    connect(m_tracksTable, &QTableWidget::customContextMenuRequested, this, &MainWindow::showTrackContextMenu);

    m_centerSplitter->addWidget(m_groupStack);
    m_centerSplitter->addWidget(m_tracksTable);
    m_centerSplitter->setStretchFactor(0, 1);
    m_centerSplitter->setStretchFactor(1, 2);

    m_folderBrowser = new FolderBrowserWidget(m_db, pane);
    connect(m_folderBrowser, &FolderBrowserWidget::playTracksRequested,
            this, [this](const QList<Track> &tracks, int startIndex) {
        m_player->setQueueAndPlay(tracks, startIndex);
    });
    connect(m_folderBrowser, &FolderBrowserWidget::enqueueTracksRequested,
            this, [this](const QList<Track> &tracks) {
        m_player->enqueueTracks(tracks);
        statusBar()->showMessage(QStringLiteral("Añadidas %1 pista(s) a la cola.").arg(tracks.size()), 3000);
    });
    connect(m_folderBrowser, &FolderBrowserWidget::enqueueNextRequested,
            this, [this](const Track &track) {
        m_player->enqueueNext(track);
        statusBar()->showMessage(QStringLiteral("Se reproducirá a continuación: %1").arg(track.displayTitle()), 3000);
    });
    connect(m_folderBrowser, &FolderBrowserWidget::editMetadataRequested,
            this, &MainWindow::editTracksMetadata);
    connect(m_folderBrowser, &FolderBrowserWidget::pathRenamed,
            this, &MainWindow::onFolderPathRenamed);
    connect(m_folderBrowser, &FolderBrowserWidget::viewModeChanged,
            this, [this](int mode) {
        if (!m_folderViewActionGroup) return;
        for (auto *act : m_folderViewActionGroup->actions()) {
            if (act->data().toInt() == mode) {
                act->setChecked(true);
                break;
            }
        }
    });
    connect(m_folderBrowser, &FolderBrowserWidget::statusMessageRequested,
            this, [this](const QString &msg) { statusBar()->showMessage(msg, 4500); });

    m_centerStack = new QStackedWidget(pane);
    m_centerStack->addWidget(m_centerSplitter);
    m_centerStack->addWidget(m_folderBrowser);

    layout->addWidget(m_centerStack, 1);
    return pane;
}

QWidget *MainWindow::createRightPanel() {
    m_rightTabs = new QTabWidget(this);
    m_rightTabs->setMinimumWidth(270);

    // Tab 1: Now Playing + Visualizer
    auto *npPage = new QWidget(m_rightTabs);
    auto *npLayout = new QVBoxLayout(npPage);
    npLayout->setContentsMargins(10, 10, 10, 10);
    npLayout->setSpacing(6);

    m_bigCoverLabel = new QLabel(npPage);
    m_bigCoverLabel->setFixedSize(220, 220);
    m_bigCoverLabel->setAlignment(Qt::AlignCenter);
    m_bigCoverLabel->setFrameShape(QFrame::StyledPanel);
    npLayout->addWidget(m_bigCoverLabel, 0, Qt::AlignHCenter);

    m_npTitleLabel = new MarqueeLabel(QStringLiteral("Nada reproduciéndose"), npPage);
    m_npTitleLabel->setAlignment(Qt::AlignCenter);
    {
        QFont f = m_npTitleLabel->font();
        f.setPointSize(f.pointSize() + 2);
        f.setBold(true);
        m_npTitleLabel->setFont(f);
    }

    m_npArtistLabel = new MarqueeLabel(npPage);
    m_npArtistLabel->setAlignment(Qt::AlignCenter);

    m_npAlbumLabel = new MarqueeLabel(npPage);
    m_npAlbumLabel->setAlignment(Qt::AlignCenter);

    m_npTechLabel = new QLabel(npPage);
    m_npTechLabel->setAlignment(Qt::AlignCenter);

    m_npFavBtn = new QPushButton(QStringLiteral("♡"), npPage);
    m_npFavBtn->setFixedWidth(36);
    m_npFavBtn->setEnabled(false);
    connect(m_npFavBtn, &QPushButton::clicked, this, &MainWindow::toggleCurrentTrackFavorite);

    m_npAudioOutBtn = new QPushButton(themeIcon(QStringLiteral("audio-card"), QStyle::SP_MediaVolume),
                                      QStringLiteral("Salida"), npPage);
    m_npAudioOutBtn->setCursor(Qt::PointingHandCursor);
    m_npAudioOutBtn->setToolTip(QStringLiteral("Abrir Motor de audio, DAC y Ecualizador"));
    connect(m_npAudioOutBtn, &QPushButton::clicked, this, &MainWindow::showAudioDeviceDialog);

    auto *npActionRow = new QHBoxLayout();
    npActionRow->setSpacing(6);
    npActionRow->addStretch();
    npActionRow->addWidget(m_npFavBtn);
    npActionRow->addWidget(m_npAudioOutBtn);
    npActionRow->addStretch();

    m_visualizer = new VisualizerWidget(npPage);

    npLayout->addWidget(m_npTitleLabel);
    npLayout->addWidget(m_npArtistLabel);
    npLayout->addWidget(m_npAlbumLabel);
    npLayout->addWidget(m_npTechLabel);
    npLayout->addLayout(npActionRow);
    npLayout->addStretch();
    npLayout->addWidget(m_visualizer);

    m_rightTabs->addTab(npPage, QStringLiteral("Ahora suena"));

    // Tab 2: Playback Queue
    auto *queuePage = new QWidget(m_rightTabs);
    auto *qLayout = new QVBoxLayout(queuePage);
    qLayout->setContentsMargins(6, 6, 6, 6);
    qLayout->setSpacing(6);

    auto *qBtnRow = new QHBoxLayout();
    auto *upBtn = new QPushButton(themeIcon(QStringLiteral("go-up"), QStyle::SP_ArrowUp), QString(), queuePage);
    upBtn->setToolTip(QStringLiteral("Subir en la cola"));
    auto *downBtn = new QPushButton(themeIcon(QStringLiteral("go-down"), QStyle::SP_ArrowDown), QString(), queuePage);
    downBtn->setToolTip(QStringLiteral("Bajar en la cola"));
    auto *rmBtn = new QPushButton(themeIcon(QStringLiteral("list-remove"), QStyle::SP_TrashIcon), QString(), queuePage);
    rmBtn->setToolTip(QStringLiteral("Quitar de la cola"));
    auto *saveBtn = new QPushButton(QStringLiteral("Guardar"), queuePage);
    saveBtn->setToolTip(QStringLiteral("Guardar cola como playlist"));
    auto *clearBtn = new QPushButton(QStringLiteral("Limpiar"), queuePage);

    qBtnRow->addWidget(upBtn);
    qBtnRow->addWidget(downBtn);
    qBtnRow->addWidget(rmBtn);
    qBtnRow->addStretch();
    qBtnRow->addWidget(saveBtn);
    qBtnRow->addWidget(clearBtn);
    qLayout->addLayout(qBtnRow);

    m_queueList = new QListWidget(queuePage);
    m_queueList->setAlternatingRowColors(true);
    connect(m_queueList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
        playSelectedQueueItem();
    });
    qLayout->addWidget(m_queueList, 1);

    connect(upBtn, &QPushButton::clicked, this, &MainWindow::moveQueueItemUp);
    connect(downBtn, &QPushButton::clicked, this, &MainWindow::moveQueueItemDown);
    connect(rmBtn, &QPushButton::clicked, this, &MainWindow::removeSelectedQueueItem);
    connect(saveBtn, &QPushButton::clicked, this, &MainWindow::saveQueueAsPlaylist);
    connect(clearBtn, &QPushButton::clicked, m_player, &PlayerController::clearQueue);

    m_rightTabs->addTab(queuePage, QStringLiteral("Cola (0)"));

    // Tab 3: Lyrics
    m_lyricsWidget = new LyricsWidget(m_rightTabs);
    connect(m_lyricsWidget, &LyricsWidget::seekRequested, m_player, &PlayerController::seek);
    connect(m_lyricsWidget, &LyricsWidget::loadCustomLrcRequested, this, &MainWindow::loadCustomLrcFile);
    m_rightTabs->addTab(m_lyricsWidget, QStringLiteral("Letras"));

    return m_rightTabs;
}

QWidget *MainWindow::createBottomPlayerBar() {
    auto *bar = new QFrame(this);
    bar->setFrameShape(QFrame::StyledPanel);
    bar->setFixedHeight(84);

    auto *mainRow = new QHBoxLayout(bar);
    mainRow->setContentsMargins(10, 6, 10, 6);
    mainRow->setSpacing(14);

    // Left: mini cover + title/artist
    auto *leftBox = new QHBoxLayout();
    leftBox->setSpacing(10);
    m_miniCoverLabel = new QLabel(bar);
    m_miniCoverLabel->setFixedSize(56, 56);
    m_miniCoverLabel->setFrameShape(QFrame::StyledPanel);
    m_miniCoverLabel->setAlignment(Qt::AlignCenter);

    auto *metaCol = new QVBoxLayout();
    metaCol->setSpacing(2);
    m_miniTitleLabel = new MarqueeLabel(QStringLiteral("Sin reproducción"), bar);
    m_miniTitleLabel->setFixedWidth(210);
    {
        QFont f = m_miniTitleLabel->font();
        f.setBold(true);
        m_miniTitleLabel->setFont(f);
    }
    m_miniArtistLabel = new MarqueeLabel(bar);
    m_miniArtistLabel->setFixedWidth(210);
    metaCol->addStretch();
    metaCol->addWidget(m_miniTitleLabel);
    metaCol->addWidget(m_miniArtistLabel);
    metaCol->addStretch();

    leftBox->addWidget(m_miniCoverLabel);
    leftBox->addLayout(metaCol);
    mainRow->addLayout(leftBox);

    // Center: transport buttons + seek slider
    auto *centerCol = new QVBoxLayout();
    centerCol->setSpacing(4);

    auto *ctrlRow = new QHBoxLayout();
    ctrlRow->setSpacing(8);
    ctrlRow->addStretch();

    m_shuffleBtn = new QPushButton(themeIcon(QStringLiteral("media-playlist-shuffle")), QStringLiteral("🔀"), bar);
    if (!QIcon::fromTheme(QStringLiteral("media-playlist-shuffle")).isNull()) m_shuffleBtn->setText(QString());
    m_shuffleBtn->setCheckable(true);
    m_shuffleBtn->setFixedSize(32, 32);
    m_shuffleBtn->setToolTip(QStringLiteral("Aleatorio"));

    m_prevBtn = new QPushButton(themeIcon(QStringLiteral("media-skip-backward"), QStyle::SP_MediaSkipBackward), QString(), bar);
    m_prevBtn->setFixedSize(34, 34);
    m_prevBtn->setToolTip(QStringLiteral("Anterior"));

    m_playPauseBtn = new QPushButton(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay), QString(), bar);
    m_playPauseBtn->setFixedSize(42, 36);
    m_playPauseBtn->setToolTip(QStringLiteral("Reproducir / Pausar (Espacio)"));

    m_nextBtn = new QPushButton(themeIcon(QStringLiteral("media-skip-forward"), QStyle::SP_MediaSkipForward), QString(), bar);
    m_nextBtn->setFixedSize(34, 34);
    m_nextBtn->setToolTip(QStringLiteral("Siguiente"));

    m_repeatBtn = new QPushButton(themeIcon(QStringLiteral("media-playlist-repeat")), QStringLiteral("🔁"), bar);
    if (!QIcon::fromTheme(QStringLiteral("media-playlist-repeat")).isNull()) m_repeatBtn->setText(QString());
    m_repeatBtn->setCheckable(true);
    m_repeatBtn->setFixedSize(32, 32);
    m_repeatBtn->setToolTip(QStringLiteral("Repetición: Desactivada"));

    ctrlRow->addWidget(m_shuffleBtn);
    ctrlRow->addWidget(m_prevBtn);
    ctrlRow->addWidget(m_playPauseBtn);
    ctrlRow->addWidget(m_nextBtn);
    ctrlRow->addWidget(m_repeatBtn);
    ctrlRow->addStretch();

    auto *seekRow = new QHBoxLayout();
    seekRow->setSpacing(8);
    m_elapsedLabel = new QLabel(QStringLiteral("0:00"), bar);
    m_elapsedLabel->setMinimumWidth(42);
    m_elapsedLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    m_seekSlider = new QSlider(Qt::Horizontal, bar);
    m_seekSlider->setRange(0, 0);

    m_durationLabel = new QLabel(QStringLiteral("0:00"), bar);
    m_durationLabel->setMinimumWidth(42);

    seekRow->addWidget(m_elapsedLabel);
    seekRow->addWidget(m_seekSlider, 1);
    seekRow->addWidget(m_durationLabel);

    centerCol->addLayout(ctrlRow);
    centerCol->addLayout(seekRow);
    mainRow->addLayout(centerCol, 1);

    // Right: favorite + mute + volume
    auto *rightBox = new QHBoxLayout();
    rightBox->setSpacing(6);

    m_barFavBtn = new QPushButton(QStringLiteral("♡"), bar);
    m_barFavBtn->setFixedSize(32, 32);
    m_barFavBtn->setEnabled(false);
    m_barFavBtn->setToolTip(QStringLiteral("Marcar como favorito"));

    m_muteBtn = new QPushButton(themeIcon(QStringLiteral("audio-volume-high"), QStyle::SP_MediaVolume), QString(), bar);
    m_muteBtn->setFixedSize(32, 32);
    m_muteBtn->setToolTip(QStringLiteral("Silenciar"));

    m_volumeSlider = new QSlider(Qt::Horizontal, bar);
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(80);
    m_volumeSlider->setFixedWidth(105);
    m_volumeSlider->setToolTip(QStringLiteral("Volumen"));

    rightBox->addWidget(m_barFavBtn);
    rightBox->addWidget(m_muteBtn);
    rightBox->addWidget(m_volumeSlider);
    mainRow->addLayout(rightBox);

    connect(m_shuffleBtn, &QPushButton::clicked, this, [this](bool checked) { m_player->setShuffle(checked); });
    connect(m_prevBtn, &QPushButton::clicked, m_player, &PlayerController::previous);
    connect(m_playPauseBtn, &QPushButton::clicked, m_player, &PlayerController::togglePlayPause);
    connect(m_nextBtn, &QPushButton::clicked, m_player, &PlayerController::next);
    connect(m_repeatBtn, &QPushButton::clicked, m_player, &PlayerController::cycleRepeatMode);
    connect(m_barFavBtn, &QPushButton::clicked, this, &MainWindow::toggleCurrentTrackFavorite);
    connect(m_muteBtn, &QPushButton::clicked, this, [this]() { m_player->setMuted(!m_player->isMuted()); });

    connect(m_seekSlider, &QSlider::sliderPressed, this, [this]() { m_seeking = true; });
    connect(m_seekSlider, &QSlider::sliderMoved, this, [this](int val) {
        m_elapsedLabel->setText(formatDurationMs(static_cast<qint64>(val)));
    });
    connect(m_seekSlider, &QSlider::sliderReleased, this, [this]() {
        m_seeking = false;
        m_player->seek(static_cast<qint64>(m_seekSlider->value()));
    });

    connect(m_volumeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_player->setVolume(static_cast<float>(val) / 100.0f);
    });

    return bar;
}

// --- Navigation & Views ---

void MainWindow::onNavSelectionChanged() {
    auto *item = m_navList->currentItem();
    if (!item) return;

    m_playlistList->clearSelection();
    m_activePlaylistId = -1;
    m_selectedArtist.clear();
    m_selectedAlbum.clear();
    m_viewMode = static_cast<ViewMode>(item->data(Qt::UserRole).toInt());
    refreshCurrentView();
}

void MainWindow::onPlaylistSelectionChanged() {
    auto *item = m_playlistList->currentItem();
    if (!item) return;

    m_navList->blockSignals(true);
    m_navList->clearSelection();
    m_navList->setCurrentRow(-1);
    m_navList->blockSignals(false);

    m_viewMode = ViewMode::Playlist;
    m_activePlaylistId = item->data(Qt::UserRole).toLongLong();
    m_selectedArtist.clear();
    m_selectedAlbum.clear();
    refreshCurrentView();
}

void MainWindow::onGroupFilterSelectionChanged() {
    auto *item = m_groupList->currentItem();
    if (!item) {
        m_selectedArtist.clear();
        m_selectedAlbum.clear();
    } else if (m_viewMode == ViewMode::Artists) {
        m_selectedArtist = item->data(Qt::UserRole).toString();
        m_selectedAlbum.clear();
    } else if (m_viewMode == ViewMode::Albums) {
        m_selectedAlbum = item->data(Qt::UserRole).toString();
        m_selectedArtist = item->data(Qt::UserRole + 1).toString();
    }

    const QString q = m_searchEdit->text().trimmed();
    m_visibleTracks = m_db->queryTracks(q, m_selectedArtist, m_selectedAlbum, false);
    populateTracksTable(m_visibleTracks);
}

void MainWindow::onAlbumsTableSelectionChanged() {
    if (m_viewMode != ViewMode::Albums) return;

    const int row = m_albumsTable->currentRow();
    if (row < 0) {
        m_selectedAlbum.clear();
        m_selectedArtist.clear();
    } else if (auto *item = m_albumsTable->item(row, kColAlbTitle)) {
        m_selectedAlbum = item->data(Qt::UserRole).toString();
        m_selectedArtist = item->data(Qt::UserRole + 1).toString();
    }

    const QString q = m_searchEdit->text().trimmed();
    m_visibleTracks = m_db->queryTracks(q, m_selectedArtist, m_selectedAlbum, false);
    populateTracksTable(m_visibleTracks);
}

void MainWindow::setAlbumViewMode(int mode) {
    const int clamped = std::clamp(mode, 0, 2);
    m_albumViewMode = static_cast<AlbumViewMode>(clamped);

    if (m_albumIconsBtn && m_albumCompactBtn && m_albumDetailsBtn) {
        m_albumIconsBtn->setChecked(m_albumViewMode == AlbumViewMode::Icons);
        m_albumCompactBtn->setChecked(m_albumViewMode == AlbumViewMode::Compact);
        m_albumDetailsBtn->setChecked(m_albumViewMode == AlbumViewMode::Details);
    }

    if (m_albumViewActionGroup) {
        for (auto *act : m_albumViewActionGroup->actions()) {
            if (act->data().toInt() == clamped) {
                act->setChecked(true);
                break;
            }
        }
    }

    if (m_viewMode == ViewMode::Albums) {
        refreshCurrentView();
    }
}

void MainWindow::setFolderViewMode(int mode) {
    const int clamped = std::clamp(mode, 0, 2);
    if (m_folderViewActionGroup) {
        for (auto *act : m_folderViewActionGroup->actions()) {
            if (act->data().toInt() == clamped) {
                act->setChecked(true);
                break;
            }
        }
    }
    if (m_folderBrowser) {
        m_folderBrowser->setViewMode(static_cast<FolderBrowserWidget::ViewMode>(clamped));
    }
}

void MainWindow::showGroupListContextMenu(const QPoint &pos) {
    auto *item = m_groupList->itemAt(pos);
    if (!item) return;

    if (m_viewMode == ViewMode::Albums) {
        const QString album = item->data(Qt::UserRole).toString();
        const QString artist = item->data(Qt::UserRole + 1).toString();
        const QList<Track> albumTracks = m_db->queryTracks(QString(), artist, album, false);
        if (albumTracks.isEmpty()) return;

        QMenu menu(this);
        menu.addAction(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                       QStringLiteral("Reproducir álbum"), this, [this, albumTracks]() {
            m_player->setQueueAndPlay(albumTracks, 0);
        });
        menu.addAction(QStringLiteral("Añadir álbum a la cola"), this, [this, albumTracks]() {
            m_player->enqueueTracks(albumTracks);
        });
        menu.addSeparator();
        menu.addAction(themeIcon(QStringLiteral("document-edit")),
                       QStringLiteral("Editar metadatos del álbum (%1 pistas)...").arg(albumTracks.size()),
                       this, [this, albumTracks]() {
            editTracksMetadata(albumTracks);
        });
        const QString albumDir = QFileInfo(albumTracks.first().filePath).absolutePath();
        menu.addAction(themeIcon(QStringLiteral("folder"), QStyle::SP_DirIcon),
                       QStringLiteral("Ver en Carpetas"), this, [this, albumDir]() {
            for (int i = 0; i < m_navList->count(); ++i) {
                if (static_cast<ViewMode>(m_navList->item(i)->data(Qt::UserRole).toInt()) == ViewMode::Folders) {
                    m_navList->setCurrentRow(i);
                    break;
                }
            }
            if (m_folderBrowser && QDir(albumDir).exists()) {
                m_folderBrowser->navigateTo(albumDir, true);
            }
        });
        menu.addAction(themeIcon(QStringLiteral("folder-open"), QStyle::SP_DirOpenIcon),
                       QStringLiteral("Abrir carpeta del álbum"), this, [albumDir]() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(albumDir));
        });
        menu.exec(m_groupList->viewport()->mapToGlobal(pos));
    } else if (m_viewMode == ViewMode::Artists) {
        const QString artist = item->data(Qt::UserRole).toString();
        if (artist.isEmpty()) return;
        const QList<Track> artistTracks = m_db->queryTracks(QString(), artist, QString(), false);
        if (artistTracks.isEmpty()) return;

        QMenu menu(this);
        menu.addAction(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                       QStringLiteral("Reproducir artista"), this, [this, artistTracks]() {
            m_player->setQueueAndPlay(artistTracks, 0);
        });
        menu.addAction(QStringLiteral("Añadir a la cola"), this, [this, artistTracks]() {
            m_player->enqueueTracks(artistTracks);
        });
        menu.addSeparator();
        menu.addAction(themeIcon(QStringLiteral("document-edit")),
                       QStringLiteral("Editar metadatos (%1 pistas)...").arg(artistTracks.size()),
                       this, [this, artistTracks]() {
            editTracksMetadata(artistTracks);
        });
        menu.exec(m_groupList->viewport()->mapToGlobal(pos));
    }
}

void MainWindow::showAlbumsTableContextMenu(const QPoint &pos) {
    if (m_viewMode != ViewMode::Albums) return;
    const QModelIndex idx = m_albumsTable->indexAt(pos);
    if (!idx.isValid()) return;

    auto *titleItem = m_albumsTable->item(idx.row(), kColAlbTitle);
    if (!titleItem) return;

    const QString album = titleItem->data(Qt::UserRole).toString();
    const QString artist = titleItem->data(Qt::UserRole + 1).toString();
    const QList<Track> albumTracks = m_db->queryTracks(QString(), artist, album, false);
    if (albumTracks.isEmpty()) return;

    QMenu menu(this);
    menu.addAction(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                   QStringLiteral("Reproducir álbum"), this, [this, albumTracks]() {
        m_player->setQueueAndPlay(albumTracks, 0);
    });
    menu.addAction(QStringLiteral("Añadir álbum a la cola"), this, [this, albumTracks]() {
        m_player->enqueueTracks(albumTracks);
    });
    menu.addSeparator();
    menu.addAction(themeIcon(QStringLiteral("document-edit")),
                   QStringLiteral("Editar metadatos del álbum (%1 pistas)...").arg(albumTracks.size()),
                   this, [this, albumTracks]() {
        editTracksMetadata(albumTracks);
    });
    const QString albumDir = QFileInfo(albumTracks.first().filePath).absolutePath();
    menu.addAction(themeIcon(QStringLiteral("folder"), QStyle::SP_DirIcon),
                   QStringLiteral("Ver en Carpetas"), this, [this, albumDir]() {
        for (int i = 0; i < m_navList->count(); ++i) {
            if (static_cast<ViewMode>(m_navList->item(i)->data(Qt::UserRole).toInt()) == ViewMode::Folders) {
                m_navList->setCurrentRow(i);
                break;
            }
        }
        if (m_folderBrowser && QDir(albumDir).exists()) {
            m_folderBrowser->navigateTo(albumDir, true);
        }
    });
    menu.addAction(themeIcon(QStringLiteral("folder-open"), QStyle::SP_DirOpenIcon),
                   QStringLiteral("Abrir carpeta del álbum"), this, [albumDir]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(albumDir));
    });
    menu.exec(m_albumsTable->viewport()->mapToGlobal(pos));
}

void MainWindow::refreshPlaylistsSidebar() {
    const qint64 prevId = m_activePlaylistId;
    m_playlistList->clear();
    const QIcon plIcon = adaptiveSidebarIcon(
        QStringLiteral("view-media-playlist"), palette(), QStyle::SP_FileDialogListView);
    for (const auto &pl : m_db->playlists()) {
        auto *item = new QListWidgetItem(
            plIcon,
            QStringLiteral("%1 (%2)").arg(pl.name).arg(pl.trackCount),
            m_playlistList);
        item->setData(Qt::UserRole, pl.id);
        item->setData(Qt::UserRole + 1, pl.name);
        if (m_viewMode == ViewMode::Playlist && pl.id == prevId) {
            item->setSelected(true);
            m_playlistList->setCurrentItem(item);
        }
    }
}

void MainWindow::refreshSidebarIcons() {
    if (m_navList) {
        const QPalette pal = m_navList->palette();
        for (int i = 0; i < m_navList->count(); ++i) {
            auto *item = m_navList->item(i);
            const QString iconName = item->data(Qt::UserRole + 2).toString();
            if (!iconName.isEmpty()) {
                item->setIcon(adaptiveSidebarIcon(iconName, pal));
            }
        }
    }
    if (m_playlistList) {
        const QIcon plIcon = adaptiveSidebarIcon(
            QStringLiteral("view-media-playlist"), m_playlistList->palette(), QStyle::SP_FileDialogListView);
        for (int i = 0; i < m_playlistList->count(); ++i) {
            m_playlistList->item(i)->setIcon(plIcon);
        }
    }
}

void MainWindow::refreshCurrentView() {
    const QString query = m_searchEdit->text().trimmed();
    if (m_albumViewBar) {
        m_albumViewBar->setVisible(m_viewMode == ViewMode::Albums);
    }

    if (m_viewMode == ViewMode::Folders) {
        m_viewHeaderLabel->setText(QStringLiteral("Carpetas de la biblioteca"));
        m_viewHeaderLabel->setToolTip(m_viewHeaderLabel->text());
        if (m_centerStack && m_folderBrowser) {
            m_centerStack->setCurrentWidget(m_folderBrowser);
            m_folderBrowser->setFilterText(query);
            m_folderBrowser->openInitialView();
        }
        return;
    }

    if (m_centerStack && m_centerSplitter) {
        m_centerStack->setCurrentWidget(m_centerSplitter);
    }

    if (m_viewMode == ViewMode::Artists) {
        m_viewHeaderLabel->setText(QStringLiteral("Artistas"));
        m_groupList->setViewMode(QListView::ListMode);
        m_groupList->setFlow(QListView::TopToBottom);
        m_groupList->setWrapping(false);
        m_groupList->setSpacing(2);
        m_groupList->setIconSize(QSize(24, 24));
        m_groupList->setGridSize(QSize());
        m_groupList->blockSignals(true);
        m_groupList->clear();

        auto *allItem = new QListWidgetItem(QStringLiteral("Todos los artistas"), m_groupList);
        allItem->setData(Qt::UserRole, QString());
        for (const auto &a : m_db->artists(query)) {
            const QString label = QStringLiteral("%1  (%2 canciones • %3 álbumes)")
                                      .arg(a.artist)
                                      .arg(a.trackCount)
                                      .arg(a.albumCount);
            auto *it = new QListWidgetItem(label, m_groupList);
            it->setData(Qt::UserRole, a.artist);
            it->setToolTip(label);
            if (a.artist == m_selectedArtist) {
                m_groupList->setCurrentItem(it);
            }
        }
        m_groupList->blockSignals(false);
        m_groupStack->setCurrentWidget(m_groupList);
        m_groupStack->show();

        m_visibleTracks = m_db->queryTracks(query, m_selectedArtist, QString(), false);
    } else if (m_viewMode == ViewMode::Albums) {
        m_viewHeaderLabel->setText(QStringLiteral("Álbumes"));
        const auto albumList = m_db->albums(QString(), query);

        if (m_albumViewMode == AlbumViewMode::Details) {
            m_albumsTable->blockSignals(true);
            m_albumsTable->setSortingEnabled(false);
            m_albumsTable->setRowCount(static_cast<int>(albumList.size()));

            int selectedRow = -1;
            for (int r = 0; r < albumList.size(); ++r) {
                const auto &alb = albumList[r];
                auto *titleItem = new QTableWidgetItem(
                    QIcon(loadCoverPixmap(alb.coverPath, QSize(28, 28))), alb.album);
                titleItem->setData(Qt::UserRole, alb.album);
                titleItem->setData(Qt::UserRole + 1, alb.artist);
                titleItem->setToolTip(alb.album);

                auto *artistItem = new QTableWidgetItem(alb.artist);
                artistItem->setToolTip(alb.artist);
                auto *yearItem = new SortKeyTableItem(
                    alb.year > 0 ? QString::number(alb.year) : QStringLiteral("-"), alb.year);
                yearItem->setTextAlignment(Qt::AlignCenter);
                if (alb.year > 0) {
                    yearItem->setToolTip(QString::number(alb.year));
                }

                auto *tracksItem = new SortKeyTableItem(QString::number(alb.trackCount), alb.trackCount);
                tracksItem->setTextAlignment(Qt::AlignCenter);
                tracksItem->setToolTip(QStringLiteral("%1 pista(s)").arg(alb.trackCount));

                const QString durText = formatDurationMs(alb.totalDurationMs);
                auto *durItem = new SortKeyTableItem(durText, alb.totalDurationMs);
                durItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                durItem->setToolTip(durText);

                m_albumsTable->setItem(r, kColAlbTitle, titleItem);
                m_albumsTable->setItem(r, kColAlbArtist, artistItem);
                m_albumsTable->setItem(r, kColAlbYear, yearItem);
                m_albumsTable->setItem(r, kColAlbTracks, tracksItem);
                m_albumsTable->setItem(r, kColAlbDuration, durItem);

                if (alb.album == m_selectedAlbum && alb.artist == m_selectedArtist) {
                    selectedRow = r;
                }
            }
            m_albumsTable->setSortingEnabled(true);
            if (selectedRow >= 0) {
                m_albumsTable->selectRow(selectedRow);
            }
            m_albumsTable->blockSignals(false);
            m_groupStack->setCurrentWidget(m_albumsTable);
            m_groupStack->show();
        } else {
            const bool isCompact = (m_albumViewMode == AlbumViewMode::Compact);
            m_groupList->blockSignals(true);
            m_groupList->clear();

            if (isCompact) {
                m_groupList->setViewMode(QListView::ListMode);
                m_groupList->setFlow(QListView::TopToBottom);
                m_groupList->setWrapping(true);
                m_groupList->setSpacing(4);
                m_groupList->setIconSize(QSize(32, 32));
                m_groupList->setGridSize(QSize(250, 42));
            } else {
                m_groupList->setViewMode(QListView::IconMode);
                m_groupList->setFlow(QListView::LeftToRight);
                m_groupList->setWrapping(true);
                m_groupList->setSpacing(6);
                m_groupList->setIconSize(QSize(84, 84));
                m_groupList->setGridSize(QSize(130, 128));
            }

            const QSize coverSz = isCompact ? QSize(32, 32) : QSize(84, 84);
            for (const auto &alb : albumList) {
                const QString label = isCompact
                                          ? QStringLiteral("%1 — %2").arg(alb.album, alb.artist)
                                          : QStringLiteral("%1\n%2").arg(alb.album, alb.artist);
                auto *it = new QListWidgetItem(
                    QIcon(loadCoverPixmap(alb.coverPath, coverSz)),
                    label, m_groupList);
                it->setData(Qt::UserRole, alb.album);
                it->setData(Qt::UserRole + 1, alb.artist);
                it->setToolTip(QStringLiteral("%1 — %2 (%3 pistas • %4)")
                                   .arg(alb.album, alb.artist)
                                   .arg(alb.trackCount)
                                   .arg(formatDurationMs(alb.totalDurationMs)));
                if (alb.album == m_selectedAlbum && alb.artist == m_selectedArtist) {
                    m_groupList->setCurrentItem(it);
                }
            }
            m_groupList->blockSignals(false);
            m_groupStack->setCurrentWidget(m_groupList);
            m_groupStack->show();
        }

        m_visibleTracks = m_db->queryTracks(query, m_selectedArtist, m_selectedAlbum, false);
    } else if (m_viewMode == ViewMode::Favorites) {
        m_viewHeaderLabel->setText(QStringLiteral("Favoritos"));
        m_groupStack->hide();
        m_visibleTracks = m_db->queryTracks(query, QString(), QString(), true);
    } else if (m_viewMode == ViewMode::Playlist && m_activePlaylistId > 0) {
        QString plName = QStringLiteral("Playlist");
        for (const auto &pl : m_db->playlists()) {
            if (pl.id == m_activePlaylistId) {
                plName = pl.name;
                break;
            }
        }
        m_viewHeaderLabel->setText(plName);
        m_groupStack->hide();
        m_visibleTracks = m_db->playlistTracks(m_activePlaylistId, query);
    } else {
        m_viewHeaderLabel->setText(QStringLiteral("Todas las canciones"));
        m_groupStack->hide();
        m_visibleTracks = m_db->queryTracks(query, QString(), QString(), false);
    }

    m_viewHeaderLabel->setToolTip(m_viewHeaderLabel->text());
    populateTracksTable(m_visibleTracks);
}

void MainWindow::populateTracksTable(const QList<Track> &tracks) {
    m_tracksTable->setRowCount(static_cast<int>(tracks.size()));

    const auto cur = m_player->currentTrack();
    for (int r = 0; r < tracks.size(); ++r) {
        const Track &t = tracks[r];
        const bool isCurrent = cur.has_value() && cur->filePath == t.filePath;

        auto *favItem = new QTableWidgetItem(t.favorite ? QStringLiteral("♥") : QStringLiteral("♡"));
        favItem->setTextAlignment(Qt::AlignCenter);
        favItem->setData(Qt::UserRole, t.id);
        favItem->setToolTip(t.favorite ? QStringLiteral("Quitar de favoritos") : QStringLiteral("Añadir a favoritos"));

        const QString numText = t.trackNumber > 0 ? QString::number(t.trackNumber) : QStringLiteral("-");
        auto *numItem = new QTableWidgetItem(numText);
        numItem->setTextAlignment(Qt::AlignCenter);
        if (t.trackNumber > 0) {
            numItem->setToolTip(QStringLiteral("Pista #%1").arg(t.trackNumber));
        }

        const QString fullTitle = t.displayTitle();
        const QString fullArtist = t.displayArtist();
        const QString fullAlbum = t.displayAlbum();
        const QString durText = t.formattedDuration();
        const QString fmtText = t.formatBadge();

        auto *titleItem = new QTableWidgetItem(isCurrent ? (QStringLiteral("▶ ") + fullTitle) : fullTitle);
        titleItem->setToolTip(fullTitle);

        auto *artistItem = new QTableWidgetItem(fullArtist);
        artistItem->setToolTip(fullArtist);

        auto *albumItem = new QTableWidgetItem(fullAlbum);
        albumItem->setToolTip(t.year > 0 ? QStringLiteral("%1 (%2)").arg(fullAlbum).arg(t.year) : fullAlbum);

        auto *durItem = new QTableWidgetItem(durText);
        durItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        durItem->setToolTip(durText);

        auto *fmtItem = new QTableWidgetItem(fmtText);
        fmtItem->setToolTip(t.sampleRate > 0
                                ? QStringLiteral("%1 • %2 kHz").arg(fmtText, QString::number(t.sampleRate / 1000.0, 'f', 1))
                                : fmtText);

        if (isCurrent) {
            QFont boldF = font();
            boldF.setBold(true);
            titleItem->setFont(boldF);
            artistItem->setFont(boldF);
        }

        m_tracksTable->setItem(r, kColFav, favItem);
        m_tracksTable->setItem(r, kColTrackNum, numItem);
        m_tracksTable->setItem(r, kColTitle, titleItem);
        m_tracksTable->setItem(r, kColArtist, artistItem);
        m_tracksTable->setItem(r, kColAlbum, albumItem);
        m_tracksTable->setItem(r, kColDuration, durItem);
        m_tracksTable->setItem(r, kColFormat, fmtItem);
    }
}

// --- Library & Playlist Actions ---

void MainWindow::addMusicFolder() {
    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Seleccionar carpeta de música"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation));
    if (dir.isEmpty()) return;

    m_db->addLibraryFolder(dir);
    const int imported = m_db->syncFolderWithPortableDatabase(dir);
    if (imported > 0) {
        statusBar()->showMessage(
            QStringLiteral("Biblioteca cargada al instante desde %1 (%2 pistas). Verificando cambios...")
                .arg(LibraryDatabase::portableDatabaseFileName())
                .arg(imported),
            5000);
    }
    rescanLibrary();
}

void MainWindow::manageLibraryFolders() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Carpetas de la biblioteca"));
    dlg.resize(580, 360);

    auto *layout = new QVBoxLayout(&dlg);
    auto *infoLbl = new QLabel(
        QStringLiteral("Cada carpeta de biblioteca guarda automáticamente una base de datos portable (%1) "
                       "para evitar reescaneos al cambiar de equipo y conservar tus datos si la unidad está desconectada.")
            .arg(LibraryDatabase::portableDatabaseFileName()),
        &dlg);
    infoLbl->setWordWrap(true);
    layout->addWidget(infoLbl);

    auto *list = new QListWidget(&dlg);
    if (m_hideScrollBars) {
        list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    }
    auto populateList = [&]() {
        list->clear();
        for (const QString &folder : m_db->libraryFolders()) {
            const bool online = m_db->isFolderAccessible(folder);
            const bool hasPortable = online && QFileInfo::exists(LibraryDatabase::portableDatabasePath(folder));
            QString label;
            if (!online) {
                label = QStringLiteral("⚠ %1  [Sin acceso — datos conservados]").arg(folder);
            } else if (hasPortable) {
                label = QStringLiteral("✓ %1  [BD portable activa]").arg(folder);
            } else {
                label = QStringLiteral("✓ %1  [En línea]").arg(folder);
            }
            auto *item = new QListWidgetItem(label, list);
            item->setData(Qt::UserRole, folder);
            item->setToolTip(folder);
        }
    };
    populateList();
    layout->addWidget(list, 1);

    auto *btnRow = new QHBoxLayout();
    auto *addBtn = new QPushButton(QStringLiteral("Añadir carpeta..."), &dlg);
    auto *rmBtn = new QPushButton(QStringLiteral("Quitar seleccionada"), &dlg);
    btnRow->addWidget(addBtn);
    btnRow->addWidget(rmBtn);
    btnRow->addStretch();
    layout->addLayout(btnRow);

    auto *closeBtns = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(closeBtns, &QDialogButtonBox::rejected, &dlg, &QDialog::accept);
    layout->addWidget(closeBtns);

    bool changed = false;
    connect(addBtn, &QPushButton::clicked, &dlg, [&]() {
        const QString dir = QFileDialog::getExistingDirectory(
            &dlg, QStringLiteral("Añadir carpeta de música"),
            QStandardPaths::writableLocation(QStandardPaths::MusicLocation));
        if (!dir.isEmpty() && m_db->addLibraryFolder(dir)) {
            m_db->syncFolderWithPortableDatabase(dir);
            populateList();
            changed = true;
        }
    });

    connect(rmBtn, &QPushButton::clicked, &dlg, [&]() {
        auto *item = list->currentItem();
        if (!item) return;
        const QString folderPath = item->data(Qt::UserRole).toString();
        m_db->removeLibraryFolder(folderPath);
        populateList();
        changed = true;
    });

    dlg.exec();
    if (changed) {
        rescanLibrary();
    }
}

void MainWindow::rescanLibrary() {
    const QStringList folders = m_db->libraryFolders();
    if (folders.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Añade al menos una carpeta de música primero."), 4000);
        return;
    }

    const QStringList accessible = m_db->accessibleLibraryFolders();
    const QStringList offline = m_db->offlineLibraryFolders();

    int importedTotal = 0;
    for (const QString &folder : accessible) {
        importedTotal += m_db->syncFolderWithPortableDatabase(folder);
    }

    if (accessible.isEmpty()) {
        statusBar()->showMessage(
            QStringLiteral("Sin acceso a las carpetas de la biblioteca (%1). Se conservan todos los datos guardados.")
                .arg(offline.join(QStringLiteral(", "))),
            7000);
        return;
    }

    if (importedTotal > 0) {
        statusBar()->showMessage(
            QStringLiteral("Sincronizadas %1 pistas desde BD portable. Buscando cambios...").arg(importedTotal),
            5000);
    } else if (!offline.isEmpty()) {
        statusBar()->showMessage(
            QStringLiteral("Carpeta(s) sin acceso omitida(s) sin perder datos: %1")
                .arg(offline.join(QStringLiteral(", "))),
            6000);
    }

    m_scanner->startScan(accessible, m_db->indexedTrackTimestamps());
}

void MainWindow::openAudioFiles() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this,
        QStringLiteral("Abrir archivos de audio"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
        QStringLiteral("Audio (*.mp3 *.flac *.opus *.ogg *.oga *.m4a *.aac *.wav *.wv *.wma *.aiff);;Playlists (*.m3u *.m3u8);;Todos (*)"));
    if (!files.isEmpty()) {
        openPaths(files);
    }
}

void MainWindow::createNewPlaylist() {
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Nueva playlist"),
        QStringLiteral("Nombre de la playlist:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty()) return;

    if (m_db->createPlaylist(name) < 0) {
        QMessageBox::warning(this, QStringLiteral("Error"),
                             QStringLiteral("Ya existe una playlist con ese nombre."));
    }
}

void MainWindow::importM3UPlaylist() {
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Importar playlist M3U"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
        QStringLiteral("Playlists M3U (*.m3u *.m3u8)"));
    if (file.isEmpty()) return;

    const QList<Track> tracks = m_db->importM3U(file);
    if (tracks.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Importar M3U"),
                                 QStringLiteral("No se encontraron archivos válidos en la playlist."));
        return;
    }

    QString plName = QFileInfo(file).completeBaseName();
    qint64 plId = m_db->createPlaylist(plName);
    if (plId < 0) {
        plId = m_db->createPlaylist(plName + QStringLiteral(" (importada)"));
    }
    if (plId > 0) {
        QList<qint64> ids;
        for (const auto &t : tracks) {
            if (t.id > 0) ids.append(t.id);
        }
        m_db->addTracksToPlaylist(plId, ids);
    }
    statusBar()->showMessage(QStringLiteral("Importadas %1 pistas desde M3U.").arg(tracks.size()), 4000);
}

void MainWindow::exportCurrentM3U() {
    if (m_visibleTracks.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("No hay pistas en la vista actual para exportar."), 3000);
        return;
    }
    const QString file = QFileDialog::getSaveFileName(
        this, QStringLiteral("Exportar playlist M3U8"),
        QDir(QStandardPaths::writableLocation(QStandardPaths::MusicLocation))
            .filePath(m_viewHeaderLabel->text() + QStringLiteral(".m3u8")),
        QStringLiteral("Playlist M3U8 (*.m3u8);;Playlist M3U (*.m3u)"));
    if (file.isEmpty()) return;

    if (LibraryDatabase::exportM3U(file, m_visibleTracks)) {
        statusBar()->showMessage(QStringLiteral("Playlist exportada a %1").arg(file), 4000);
    } else {
        QMessageBox::warning(this, QStringLiteral("Error"), QStringLiteral("No se pudo guardar el archivo M3U."));
    }
}

void MainWindow::showPlaylistContextMenu(const QPoint &pos) {
    auto *item = m_playlistList->itemAt(pos);
    if (!item) return;

    const qint64 plId = item->data(Qt::UserRole).toLongLong();
    const QString plName = item->data(Qt::UserRole + 1).toString();

    QMenu menu(this);
    menu.addAction(QStringLiteral("Reproducir playlist"), this, [this, plId]() {
        const auto tracks = m_db->playlistTracks(plId);
        if (!tracks.isEmpty()) m_player->setQueueAndPlay(tracks, 0);
    });
    menu.addAction(QStringLiteral("Renombrar..."), this, [this, plId, plName]() {
        bool ok = false;
        const QString newName = QInputDialog::getText(
            this, QStringLiteral("Renombrar playlist"),
            QStringLiteral("Nuevo nombre:"), QLineEdit::Normal, plName, &ok).trimmed();
        if (ok && !newName.isEmpty()) {
            m_db->renamePlaylist(plId, newName);
            if (m_activePlaylistId == plId) m_viewHeaderLabel->setText(newName);
        }
    });
    menu.addAction(QStringLiteral("Exportar a M3U8..."), this, [this, plId, plName]() {
        const auto tracks = m_db->playlistTracks(plId);
        const QString file = QFileDialog::getSaveFileName(
            this, QStringLiteral("Exportar playlist"),
            QDir(QStandardPaths::writableLocation(QStandardPaths::MusicLocation))
                .filePath(plName + QStringLiteral(".m3u8")),
            QStringLiteral("Playlist M3U8 (*.m3u8)"));
        if (!file.isEmpty()) LibraryDatabase::exportM3U(file, tracks);
    });
    menu.addSeparator();
    menu.addAction(QStringLiteral("Eliminar playlist"), this, [this, plId, plName]() {
        if (QMessageBox::question(this, QStringLiteral("Eliminar playlist"),
                                  QStringLiteral("¿Eliminar la playlist «%1»?").arg(plName)) == QMessageBox::Yes) {
            if (m_activePlaylistId == plId) {
                m_activePlaylistId = -1;
                m_viewMode = ViewMode::AllTracks;
                m_navList->setCurrentRow(0);
            }
            m_db->deletePlaylist(plId);
        }
    });
    menu.exec(m_playlistList->viewport()->mapToGlobal(pos));
}

// --- Track Table Actions ---

QList<int> MainWindow::selectedTableRows() const {
    QList<int> rows;
    const auto ranges = m_tracksTable->selectionModel()->selectedRows();
    for (const auto &idx : ranges) {
        rows.append(idx.row());
    }
    std::sort(rows.begin(), rows.end());
    return rows;
}

QList<Track> MainWindow::selectedTableTracks() const {
    QList<Track> out;
    for (int r : selectedTableRows()) {
        if (r >= 0 && r < m_visibleTracks.size()) {
            out.append(m_visibleTracks[r]);
        }
    }
    return out;
}

void MainWindow::onTrackDoubleClicked(int row, int col) {
    if (col == kColFav) return;
    if (row >= 0 && row < m_visibleTracks.size()) {
        m_player->setQueueAndPlay(m_visibleTracks, row);
    }
}

void MainWindow::onTrackCellClicked(int row, int col) {
    if (col != kColFav || row < 0 || row >= m_visibleTracks.size()) {
        return;
    }
    Track t = m_visibleTracks[row];
    if (t.id > 0) {
        t.favorite = !t.favorite;
        m_db->setFavorite(t.id, t.favorite);
        m_player->updateTrackMetadata(t);
    }
}

void MainWindow::showTrackContextMenu(const QPoint &pos) {
    const QList<Track> selected = selectedTableTracks();
    if (selected.isEmpty()) return;

    const QList<int> rows = selectedTableRows();

    QMenu menu(this);
    menu.addAction(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                   QStringLiteral("Reproducir ahora"), this, [this, rows]() {
        if (!rows.isEmpty()) m_player->setQueueAndPlay(m_visibleTracks, rows.first());
    });
    menu.addAction(QStringLiteral("Reproducir a continuación"), this, [this, selected]() {
        for (int i = static_cast<int>(selected.size()) - 1; i >= 0; --i) {
            m_player->enqueueNext(selected[i]);
        }
    });
    menu.addAction(QStringLiteral("Añadir a la cola"), this, [this, selected]() {
        m_player->enqueueTracks(selected);
    });

    // Add to playlist submenu
    auto *plMenu = menu.addMenu(QStringLiteral("Añadir a playlist"));
    for (const auto &pl : m_db->playlists()) {
        plMenu->addAction(pl.name, this, [this, plId = pl.id, selected]() {
            QList<qint64> ids;
            for (const auto &t : selected) {
                if (t.id > 0) ids.append(t.id);
            }
            m_db->addTracksToPlaylist(plId, ids);
        });
    }
    plMenu->addSeparator();
    plMenu->addAction(QStringLiteral("Nueva playlist..."), this, [this, selected]() {
        bool ok = false;
        const QString name = QInputDialog::getText(
            this, QStringLiteral("Nueva playlist"),
            QStringLiteral("Nombre:"), QLineEdit::Normal, QString(), &ok).trimmed();
        if (ok && !name.isEmpty()) {
            const qint64 plId = m_db->createPlaylist(name);
            if (plId > 0) {
                QList<qint64> ids;
                for (const auto &t : selected) {
                    if (t.id > 0) ids.append(t.id);
                }
                m_db->addTracksToPlaylist(plId, ids);
            }
        }
    });

    if (m_viewMode == ViewMode::Playlist && m_activePlaylistId > 0 && rows.size() == 1) {
        menu.addAction(QStringLiteral("Quitar de esta playlist"), this, [this, row = rows.first()]() {
            m_db->removeTrackFromPlaylist(m_activePlaylistId, row);
            refreshCurrentView();
        });
    }

    menu.addSeparator();
    const bool allFav = std::all_of(selected.cbegin(), selected.cend(), [](const Track &t) { return t.favorite; });
    menu.addAction(allFav ? QStringLiteral("Quitar de favoritos") : QStringLiteral("Añadir a favoritos"),
                   this, [this, selected, target = !allFav]() {
        for (Track t : selected) {
            if (t.id > 0) {
                t.favorite = target;
                m_db->setFavorite(t.id, target);
                m_player->updateTrackMetadata(t);
            }
        }
    });

    menu.addAction(themeIcon(QStringLiteral("document-edit")),
                   selected.size() == 1
                       ? QStringLiteral("Editar metadatos...")
                       : QStringLiteral("Editar metadatos (%1 pistas)...").arg(selected.size()),
                   this, [this, selected]() {
        editTracksMetadata(selected);
    });

    menu.addAction(themeIcon(QStringLiteral("folder-open"), QStyle::SP_DirOpenIcon),
                   QStringLiteral("Abrir carpeta del archivo"), this, [first = selected.first()]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(first.filePath).absolutePath()));
    });

    menu.exec(m_tracksTable->viewport()->mapToGlobal(pos));
}

void MainWindow::playAllVisible(bool shuffled) {
    QList<Track> tracks = (m_viewMode == ViewMode::Folders && m_folderBrowser)
                              ? m_folderBrowser->collectTracksInCurrentFolder()
                              : m_visibleTracks;
    if (tracks.isEmpty()) return;
    m_player->setShuffle(shuffled);
    m_player->setQueueAndPlay(tracks, 0);
}

void MainWindow::editTracksMetadata(const QList<Track> &tracks) {
    if (tracks.isEmpty()) return;

    MetadataEditorDialog dlg(tracks, m_hideScrollBars, this);
    if (dlg.exec() != QDialog::Accepted) return;

    const QList<Track> &updated = dlg.updatedTracks();
    if (updated.isEmpty()) return;

    m_db->upsertTracks(updated);

    // Refresh any live playback / queue entries and persist portable folder DBs
    QSet<QString> foldersToSave;
    const QStringList accessibleFolders = m_db->accessibleLibraryFolders();
    for (const Track &t : updated) {
        m_player->updateTrackMetadata(t);
        const QString cleanPath = QDir::cleanPath(t.filePath);
        for (const QString &folder : accessibleFolders) {
            const QString cleanFolder = QDir::cleanPath(folder);
            if (cleanPath == cleanFolder || cleanPath.startsWith(cleanFolder + QLatin1Char('/'))) {
                foldersToSave.insert(cleanFolder);
            }
        }
    }
    for (const QString &folder : foldersToSave) {
        m_db->savePortableDatabase(folder);
    }

    if (m_viewMode == ViewMode::Folders && m_folderBrowser) {
        m_folderBrowser->refresh();
    }
    statusBar()->showMessage(
        QStringLiteral("Metadatos actualizados en %1 archivo(s).").arg(updated.size()),
        4500);
}

void MainWindow::onFolderPathRenamed(const QString &oldPath, const QString &newPath) {
    const int updatedRows = m_db->renameTrackPaths(oldPath, newPath);
    statusBar()->showMessage(
        QStringLiteral("Renombrado a «%1» (%2 pista(s) actualizadas en la biblioteca).")
            .arg(QFileInfo(newPath).fileName())
            .arg(updatedRows),
        4500);
}

// --- Scanner Slots ---

void MainWindow::onScanStarted() {
    m_scanLabel->setText(QStringLiteral("Escaneando biblioteca..."));
    m_scanLabel->show();
    m_scanProgress->setRange(0, 0);
    m_scanProgress->show();
}

void MainWindow::onScanProgress(int current, int total, const QString &currentFile) {
    m_scanProgress->setRange(0, std::max(1, total));
    m_scanProgress->setValue(current);
    m_scanLabel->setText(QStringLiteral("Escaneando %1 / %2: %3")
                             .arg(current)
                             .arg(total)
                             .arg(QFileInfo(currentFile).fileName()));
}

void MainWindow::onScanBatchReady(const QList<Track> &batch) {
    m_db->upsertTracks(batch);
}

void MainWindow::onScanFinished(const QStringList &folders,
                                const QSet<QString> &foundPaths,
                                int updatedCount,
                                bool cancelled) {
    m_scanProgress->hide();
    m_scanLabel->hide();

    if (cancelled) {
        refreshCurrentView();
        statusBar()->showMessage(QStringLiteral("Escaneo cancelado."), 3500);
        return;
    }

    const int removed = m_db->removeTracksNotInSet(folders, foundPaths);
    for (const QString &folder : folders) {
        if (updatedCount > 0 || removed > 0 ||
            !QFileInfo::exists(LibraryDatabase::portableDatabasePath(folder))) {
            m_db->savePortableDatabase(folder);
        }
    }

    refreshCurrentView();
    const QStringList offline = m_db->offlineLibraryFolders();
    QString msg = QStringLiteral("Biblioteca actualizada (%1 pistas nuevas/actualizadas, %2 eliminadas).")
                      .arg(updatedCount)
                      .arg(removed);
    if (!offline.isEmpty()) {
        msg += QStringLiteral(" • %1 carpeta(s) sin acceso conservada(s).").arg(offline.size());
    }
    statusBar()->showMessage(msg, 5500);
}

// --- Player Slots ---

void MainWindow::onCurrentTrackChanged(const std::optional<Track> &track, int) {
    if (!track.has_value()) {
        setWindowTitle(QStringLiteral("Music Player Qt"));
        m_npTitleLabel->setText(QStringLiteral("Nada reproduciéndose"));
        m_npArtistLabel->clear();
        m_npAlbumLabel->clear();
        m_npTechLabel->clear();
        m_npFavBtn->setEnabled(false);
        m_npFavBtn->setText(QStringLiteral("♡"));
        m_barFavBtn->setEnabled(false);
        m_barFavBtn->setText(QStringLiteral("♡"));
        m_miniTitleLabel->setText(QStringLiteral("Sin reproducción"));
        m_miniArtistLabel->clear();
        m_durationLabel->setText(QStringLiteral("0:00"));
        m_elapsedLabel->setText(QStringLiteral("0:00"));
        m_seekSlider->setRange(0, 0);
        updateCoverLabels(QString());
        m_lyricsWidget->clear();
        m_visualizer->clear();
        onQueueChanged();
        populateTracksTable(m_visibleTracks);
        return;
    }

    setWindowTitle(QStringLiteral("%1 — %2 • Music Player Qt")
                       .arg(track->displayTitle(), track->displayArtist()));

    m_npTitleLabel->setText(track->displayTitle());
    m_npArtistLabel->setText(track->displayArtist());
    m_npAlbumLabel->setText(track->year > 0
                                ? QStringLiteral("%1 (%2)").arg(track->displayAlbum()).arg(track->year)
                                : track->displayAlbum());

    QString tech = track->formatBadge();
    if (track->sampleRate > 0) {
        tech += QStringLiteral(" • %1 kHz").arg(QString::number(track->sampleRate / 1000.0, 'f', 1));
    }
    m_npTechLabel->setText(tech);

    const bool canFav = track->id > 0;
    m_npFavBtn->setEnabled(canFav);
    m_barFavBtn->setEnabled(canFav);
    m_npFavBtn->setText(track->favorite ? QStringLiteral("♥") : QStringLiteral("♡"));
    m_npFavBtn->setToolTip(track->favorite ? QStringLiteral("Quitar de favoritos") : QStringLiteral("Añadir a favoritos"));
    m_barFavBtn->setText(track->favorite ? QStringLiteral("♥") : QStringLiteral("♡"));

    m_miniTitleLabel->setText(track->displayTitle());
    m_miniArtistLabel->setText(track->displayArtist());

    if (track->durationMs > 0) {
        m_seekSlider->setRange(0, static_cast<int>(track->durationMs));
        m_durationLabel->setText(formatDurationMs(track->durationMs));
    }

    updateCoverLabels(track->coverPath);
    m_lyricsWidget->setLyrics(LyricsParser::findForTrack(track->filePath), track->displayTitle());

    onQueueChanged();
    populateTracksTable(m_visibleTracks);
}

void MainWindow::onPlaybackStateChanged(QMediaPlayer::PlaybackState state) {
    const bool playing = (state == QMediaPlayer::PlayingState);
    m_visualizer->setPlaying(playing);
    m_playPauseBtn->setIcon(playing
                                ? themeIcon(QStringLiteral("media-playback-pause"), QStyle::SP_MediaPause)
                                : themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay));
}

void MainWindow::onPositionChanged(qint64 posMs) {
    if (!m_seeking) {
        m_seekSlider->setValue(static_cast<int>(posMs));
        m_elapsedLabel->setText(formatDurationMs(posMs));
    }
    m_lyricsWidget->updatePosition(posMs);
}

void MainWindow::onDurationChanged(qint64 durMs) {
    if (durMs > 0) {
        m_seekSlider->setRange(0, static_cast<int>(durMs));
        m_durationLabel->setText(formatDurationMs(durMs));
    }
}

void MainWindow::onVolumeChanged(float volume) {
    const int pct = qRound(volume * 100.0f);
    if (m_volumeSlider->value() != pct) {
        m_volumeSlider->blockSignals(true);
        m_volumeSlider->setValue(pct);
        m_volumeSlider->blockSignals(false);
    }
}

void MainWindow::onMutedChanged(bool muted) {
    m_muteBtn->setIcon(muted
                           ? themeIcon(QStringLiteral("audio-volume-muted"), QStyle::SP_MediaVolumeMuted)
                           : themeIcon(QStringLiteral("audio-volume-high"), QStyle::SP_MediaVolume));
}

void MainWindow::onShuffleChanged(bool enabled) {
    m_shuffleBtn->setChecked(enabled);
}

void MainWindow::onRepeatModeChanged(RepeatMode mode) {
    switch (mode) {
        case RepeatMode::Off:
            m_repeatBtn->setChecked(false);
            m_repeatBtn->setIcon(themeIcon(QStringLiteral("media-playlist-repeat")));
            m_repeatBtn->setToolTip(QStringLiteral("Repetición: Desactivada"));
            break;
        case RepeatMode::RepeatAll:
            m_repeatBtn->setChecked(true);
            m_repeatBtn->setIcon(themeIcon(QStringLiteral("media-playlist-repeat")));
            m_repeatBtn->setToolTip(QStringLiteral("Repetición: Toda la cola"));
            break;
        case RepeatMode::RepeatOne:
            m_repeatBtn->setChecked(true);
            m_repeatBtn->setIcon(themeIcon(QStringLiteral("media-playlist-repeat-song"),
                                           QStyle::SP_BrowserReload));
            m_repeatBtn->setToolTip(QStringLiteral("Repetición: Una canción"));
            break;
    }
}

void MainWindow::onQueueChanged() {
    const auto &q = m_player->queue();
    const int curIdx = m_player->currentIndex();
    m_rightTabs->setTabText(1, QStringLiteral("Cola (%1)").arg(q.size()));

    m_queueList->clear();
    for (int i = 0; i < q.size(); ++i) {
        const auto &t = q[i];
        const QString prefix = (i == curIdx) ? QStringLiteral("▶ ") : QStringLiteral("%1. ").arg(i + 1);
        const QString itemText = QStringLiteral("%1%2 — %3 (%4)")
                                     .arg(prefix, t.displayTitle(), t.displayArtist(), t.formattedDuration());
        auto *item = new QListWidgetItem(itemText, m_queueList);
        item->setToolTip(QStringLiteral("%1 — %2\n%3 (%4)")
                             .arg(t.displayTitle(), t.displayArtist(), t.displayAlbum(), t.formattedDuration()));
        if (i == curIdx) {
            QFont f = font();
            f.setBold(true);
            item->setFont(f);
            item->setForeground(palette().color(QPalette::Highlight));
        }
    }
}

void MainWindow::onTrackStartedPlaying(const Track &track) {
    if (track.id > 0) {
        m_db->incrementPlayCount(track.id);
    }
}

void MainWindow::updateCoverLabels(const QString &coverPath) {
    m_bigCoverLabel->setPixmap(loadCoverPixmap(coverPath, QSize(216, 216)));
    m_miniCoverLabel->setPixmap(loadCoverPixmap(coverPath, QSize(52, 52)));
}

// --- Queue Panel Actions ---

void MainWindow::playSelectedQueueItem() {
    const int row = m_queueList->currentRow();
    if (row >= 0) {
        m_player->playQueueIndex(row);
    }
}

void MainWindow::moveQueueItemUp() {
    const int row = m_queueList->currentRow();
    if (row > 0) {
        m_player->moveQueueItem(row, row - 1);
        m_queueList->setCurrentRow(row - 1);
    }
}

void MainWindow::moveQueueItemDown() {
    const int row = m_queueList->currentRow();
    if (row >= 0 && row + 1 < m_player->queue().size()) {
        m_player->moveQueueItem(row, row + 1);
        m_queueList->setCurrentRow(row + 1);
    }
}

void MainWindow::removeSelectedQueueItem() {
    const int row = m_queueList->currentRow();
    if (row >= 0) {
        m_player->removeQueueItem(row);
    }
}

void MainWindow::saveQueueAsPlaylist() {
    const auto &q = m_player->queue();
    if (q.isEmpty()) return;

    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Guardar cola como playlist"),
        QStringLiteral("Nombre de la playlist:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty()) return;

    const qint64 plId = m_db->createPlaylist(name);
    if (plId < 0) {
        QMessageBox::warning(this, QStringLiteral("Error"),
                             QStringLiteral("No se pudo crear la playlist (¿nombre duplicado?)."));
        return;
    }

    QList<qint64> ids;
    for (const auto &t : q) {
        qint64 tid = t.id;
        if (tid <= 0) {
            tid = m_db->upsertTrack(t);
        }
        if (tid > 0) ids.append(tid);
    }
    m_db->addTracksToPlaylist(plId, ids);
    statusBar()->showMessage(QStringLiteral("Cola guardada en la playlist «%1».").arg(name), 3500);
}

void MainWindow::toggleCurrentTrackFavorite() {
    auto track = m_player->currentTrack();
    if (!track.has_value() || track->id <= 0) return;

    track->favorite = !track->favorite;
    m_db->setFavorite(track->id, track->favorite);
    m_player->updateTrackMetadata(*track);
}

void MainWindow::loadCustomLrcFile() {
    const QString file = QFileDialog::getOpenFileName(
        this, QStringLiteral("Seleccionar archivo de letras"),
        QStandardPaths::writableLocation(QStandardPaths::MusicLocation),
        QStringLiteral("Letras (*.lrc *.txt);;Todos (*)"));
    if (file.isEmpty()) return;

    const auto cur = m_player->currentTrack();
    m_lyricsWidget->setLyrics(LyricsParser::loadFromFile(file),
                              cur.has_value() ? cur->displayTitle() : QFileInfo(file).completeBaseName());
}

void MainWindow::setScrollBarsHidden(bool hidden) {
    m_hideScrollBars = hidden;
    const auto policy = hidden ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded;

    auto applyTo = [policy](QAbstractScrollArea *area) {
        if (!area) return;
        area->setVerticalScrollBarPolicy(policy);
        area->setHorizontalScrollBarPolicy(policy);
    };

    applyTo(m_navList);
    applyTo(m_playlistList);
    applyTo(m_groupList);
    applyTo(m_albumsTable);
    applyTo(m_tracksTable);
    applyTo(m_queueList);
    if (m_lyricsWidget) {
        m_lyricsWidget->setScrollBarsHidden(hidden);
    }
    if (m_folderBrowser) {
        m_folderBrowser->setScrollBarsHidden(hidden);
    }

    if (m_hideScrollBarsAction && m_hideScrollBarsAction->isChecked() != hidden) {
        m_hideScrollBarsAction->blockSignals(true);
        m_hideScrollBarsAction->setChecked(hidden);
        m_hideScrollBarsAction->blockSignals(false);
    }
}

void MainWindow::updateAudioDeviceInfo() {
    if (m_player->isUsingLinuxAudioEngine()) {
        const SignalPathInfo sp = m_player->signalPath();
        const AudioEngineSettings cfg = m_player->audioEngineSettings();

        QString badge = sp.summaryBadge();
        if (badge.isEmpty()) {
            const QString bName = (cfg.backend == AudioBackendType::AlsaDirect)
                                      ? QStringLiteral("ALSA Directo (%1)").arg(cfg.alsaDevice.isEmpty() ? QStringLiteral("auto") : cfg.alsaDevice)
                                      : QStringLiteral("PipeWire Nativo%1")
                                            .arg(cfg.pipewireTarget.isEmpty() ? QString() : QStringLiteral(" • ") + cfg.pipewireTarget);
            badge = cfg.bitPerfectMode ? (QStringLiteral("Bit-Perfect • ") + bName) : bName;
        }

        const QString srcStr = (sp.sourceSampleRate > 0)
                                   ? QStringLiteral("%1 • %2-bit • %3 • %4 ch")
                                         .arg(sp.sourceCodec.isEmpty() ? QStringLiteral("PCM") : sp.sourceCodec)
                                         .arg(sp.sourceBitDepth)
                                         .arg(formatSampleRateKHz(sp.sourceSampleRate))
                                         .arg(sp.sourceChannels)
                                   : QStringLiteral("En espera");
        const QString hwStr = (sp.hardwareDetected && sp.hardwareRunning)
                                  ? QStringLiteral("%1 • %2 (period %3 / buffer %4)")
                                        .arg(sp.hardwareFormat,
                                             formatSampleRateKHz(sp.hardwareRate))
                                        .arg(sp.hardwarePeriodSize)
                                        .arg(sp.hardwareBufferSize)
                                  : QStringLiteral("En reposo / no detectado");

        const QString statusLine = sp.isBitPerfect
                                       ? QStringLiteral("<b>✓ Bit-Perfect verificado</b>")
                                       : (cfg.bitPerfectMode
                                              ? QStringLiteral("<b>Bit-Perfect solicitado</b>")
                                              : QStringLiteral("Motor nativo Linux (%1)").arg(sp.backendName));

        const QString tip = QStringLiteral(
            "%1<br>"
            "Backend: %2<br>"
            "Salida: %3<br>"
            "Fuente: %4<br>"
            "Hardware DAC (/proc/asound): %5<br>"
            "EQ: %6 • Gapless: %7 • Volumen: %8<br>"
            "<i>Haz clic para abrir Motor de audio, DAC, Signal Path y EQ</i>")
                                .arg(statusLine,
                                     sp.backendName.toHtmlEscaped(),
                                     sp.outputDeviceName.isEmpty() ? QStringLiteral("Predeterminado") : sp.outputDeviceName.toHtmlEscaped(),
                                     srcStr.toHtmlEscaped(),
                                     hwStr.toHtmlEscaped(),
                                     sp.eqActive ? QStringLiteral("Activo") : QStringLiteral("Desactivado/Bypass"),
                                     cfg.gaplessPlayback ? QStringLiteral("Activo") : QStringLiteral("Desactivado"),
                                     cfg.volumeControlMode == VolumeControlMode::HardwareAlsa
                                         ? QStringLiteral("Hardware DAC (ALSA)")
                                         : QStringLiteral("Software 64-bit"));

        if (m_audioDeviceBtn) {
            m_audioDeviceBtn->setText(badge);
            m_audioDeviceBtn->setToolTip(tip);
        }

        if (m_npAudioOutBtn) {
            m_npAudioOutBtn->setText(sp.isBitPerfect ? QStringLiteral("Salida • Bit-Perfect")
                                                     : QStringLiteral("Salida"));
            m_npAudioOutBtn->setToolTip(tip);
        }
        return;
    }

    const QAudioDevice dev = m_player->audioDevice();
    if (dev.isNull()) {
        if (m_audioDeviceBtn) {
            m_audioDeviceBtn->setText(QStringLiteral("Sin dispositivo de audio"));
            m_audioDeviceBtn->setToolTip(QString());
        }
        if (m_npAudioOutBtn) {
            m_npAudioOutBtn->setText(QStringLiteral("Salida"));
            m_npAudioOutBtn->setToolTip(QStringLiteral("Sin dispositivo de audio • Haz clic para configurar"));
        }
        return;
    }

    const QAudioFormat pref = dev.preferredFormat();
    const QString rateStr = formatSampleRateKHz(pref.sampleRate());
    const QString fmtStr = PlayerController::sampleFormatName(pref.sampleFormat());
    const QString desc = dev.description();

    QStringList supportedFmts;
    for (const auto f : dev.supportedSampleFormats()) {
        supportedFmts << PlayerController::sampleFormatName(f);
    }
    const QString tip = QStringLiteral(
        "<b>Tarjeta de audio activa (Qt Multimedia)</b><br>"
        "Dispositivo: %1%2<br>"
        "ID: <code>%3</code><br>"
        "Formato preferido: %4 • %5 • %6<br>"
        "Rango de frecuencias: %7 – %8<br>"
        "Canales soportados: %9 – %10<br>"
        "Formatos soportados: %11<br>"
        "<i>Haz clic para configurar motor de audio, DAC o ecualizador</i>")
                            .arg(desc.toHtmlEscaped(),
                                 dev.isDefault() ? QStringLiteral(" (Predeterminado)") : QString(),
                                 QString::fromUtf8(dev.id()).toHtmlEscaped(),
                                 rateStr,
                                 fmtStr,
                                 formatChannelsLabel(pref.channelCount()),
                                 formatSampleRateKHz(dev.minimumSampleRate()),
                                 formatSampleRateKHz(dev.maximumSampleRate()))
                            .arg(dev.minimumChannelCount())
                            .arg(dev.maximumChannelCount())
                            .arg(supportedFmts.join(QStringLiteral(", ")));

    if (m_audioDeviceBtn) {
        m_audioDeviceBtn->setText(QStringLiteral("%1 • %2 / %3").arg(desc, rateStr, fmtStr));
        m_audioDeviceBtn->setToolTip(tip);
    }

    if (m_npAudioOutBtn) {
        m_npAudioOutBtn->setText(QStringLiteral("Salida"));
        m_npAudioOutBtn->setToolTip(tip);
    }
}

void MainWindow::showAudioDeviceDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Motor de audio, DAC y Ecualizador"));
    dlg.setMinimumWidth(680);

    auto *rootLayout = new QVBoxLayout(&dlg);
    auto *tabs = new QTabWidget(&dlg);
    rootLayout->addWidget(tabs);

    AudioEngineSettings cfg = m_player->audioEngineSettings();
    const bool linuxAvailable = PlayerController::isLinuxAudioEngineAvailable();
    const QList<AlsaCardInfo> alsaCards = linuxAvailable ? LinuxHardwareProbe::enumerateAlsaCards() : QList<AlsaCardInfo>{};
    const QList<PipeWireSinkInfo> pwSinks = linuxAvailable ? LinuxHardwareProbe::enumeratePipeWireSinks() : QList<PipeWireSinkInfo>{};
    const QList<int> pwAllowedRates = linuxAvailable ? LinuxHardwareProbe::queryPipeWireAllowedRates() : QList<int>{};
    const auto qtDevices = m_player->availableAudioDevices();

    // =========================================================================
    // TAB 1: Salida, DAC y Ruta de Señal (Signal Path)
    // =========================================================================
    auto *outTab = new QWidget(tabs);
    auto *outLayout = new QVBoxLayout(outTab);

    auto *engineGroup = new QGroupBox(QStringLiteral("Motor de salida y DAC"), outTab);
    auto *engineForm = new QFormLayout(engineGroup);
    engineForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    engineForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    auto *backendCombo = new QComboBox(engineGroup);
    if (linuxAvailable) {
        backendCombo->addItem(QStringLiteral("PipeWire Nativo (frecuencia nativa dinámica)"),
                              static_cast<int>(AudioBackendType::PipeWireNative));
        backendCombo->addItem(QStringLiteral("ALSA Directo Exclusivo (hw:X,Y — acceso directo al DAC)"),
                              static_cast<int>(AudioBackendType::AlsaDirect));
    }
    backendCombo->addItem(QStringLiteral("Qt Multimedia (compatibilidad estándar)"),
                          static_cast<int>(AudioBackendType::QtMultimedia));
    const int curBackendIdx = backendCombo->findData(static_cast<int>(cfg.backend));
    backendCombo->setCurrentIndex(curBackendIdx >= 0 ? curBackendIdx : 0);

    auto *deviceCombo = new QComboBox(engineGroup);
    deviceCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    auto *bitPerfectCheck = new QCheckBox(
        QStringLiteral("Modo Bit-Perfect (PCM entero bit-exacto, bypass automático de EQ/ReplayGain)"), engineGroup);
    bitPerfectCheck->setChecked(cfg.bitPerfectMode);

    auto *gaplessCheck = new QCheckBox(
        QStringLiteral("Reproducción Gapless (sin pausas entre pistas consecutivas)"), engineGroup);
    gaplessCheck->setChecked(cfg.gaplessPlayback);

    auto *volModeCombo = new QComboBox(engineGroup);
    volModeCombo->addItem(QStringLiteral("Software (DSP 64-bit)"), static_cast<int>(VolumeControlMode::Software));
    volModeCombo->addItem(QStringLiteral("Hardware del DAC (ALSA Mixer)"), static_cast<int>(VolumeControlMode::HardwareAlsa));
    volModeCombo->setCurrentIndex(volModeCombo->findData(static_cast<int>(cfg.volumeControlMode)));

    auto *resamplerCombo = new QComboBox(engineGroup);
    resamplerCombo->addItem(QStringLiteral("SoXR Muy Alta Calidad (28-bit)"), static_cast<int>(ResamplerQuality::SoXrVhq));
    resamplerCombo->addItem(QStringLiteral("FFmpeg SWR Alta calidad"), static_cast<int>(ResamplerQuality::High));
    resamplerCombo->addItem(QStringLiteral("FFmpeg SWR Rápida"), static_cast<int>(ResamplerQuality::Fast));
    resamplerCombo->setCurrentIndex(resamplerCombo->findData(static_cast<int>(cfg.resamplerQuality)));

    engineForm->addRow(QStringLiteral("Motor de audio:"), backendCombo);
    engineForm->addRow(QStringLiteral("Dispositivo / DAC:"), deviceCombo);
    engineForm->addRow(QStringLiteral("Fidelidad:"), bitPerfectCheck);
    engineForm->addRow(QStringLiteral("Continuidad:"), gaplessCheck);
    engineForm->addRow(QStringLiteral("Control de volumen:"), volModeCombo);
    engineForm->addRow(QStringLiteral("Resampling:"), resamplerCombo);
    outLayout->addWidget(engineGroup);

    // Group 2: Live Signal Path & Kernel DAC specifications (scrollable so dialog always fits on screen)
    auto *spGroup = new QGroupBox(QStringLiteral("Ruta de señal y hardware en vivo (Signal Path)"), outTab);
    auto *spGroupLayout = new QVBoxLayout(spGroup);
    spGroupLayout->setContentsMargins(6, 6, 6, 6);

    auto *spScroll = new QScrollArea(spGroup);
    spScroll->setWidgetResizable(true);
    spScroll->setFrameShape(QFrame::NoFrame);
    spScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    spScroll->setVerticalScrollBarPolicy(m_hideScrollBars ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    spScroll->setMinimumHeight(130);

    auto *spContent = new QWidget(spScroll);
    auto *spForm = new QFormLayout(spContent);
    spForm->setContentsMargins(2, 2, 6, 2);
    spForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    spForm->setRowWrapPolicy(QFormLayout::DontWrapRows);
    spForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
    spForm->setVerticalSpacing(7);

    auto makeValLbl = [&](bool selectable = false) {
        auto *lbl = new QLabel(spContent);
        lbl->setWordWrap(true);
        lbl->setMinimumWidth(380);
        lbl->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        lbl->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        if (selectable) {
            lbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
        }
        return lbl;
    };

    auto *spStatusLbl = makeValLbl();
    QFont boldFont = spStatusLbl->font();
    boldFont.setBold(true);
    spStatusLbl->setFont(boldFont);
    auto *spSourceLbl = makeValLbl();
    auto *spDspLbl = makeValLbl();
    auto *spEngineOutLbl = makeValLbl();
    auto *spKernelHwLbl = makeValLbl();
    auto *spCapsLbl = makeValLbl(true);
    auto *spPwRatesLbl = makeValLbl();

    spForm->addRow(QStringLiteral("Estado:"), spStatusLbl);
    spForm->addRow(QStringLiteral("Fuente (archivo):"), spSourceLbl);
    spForm->addRow(QStringLiteral("Procesamiento DSP:"), spDspLbl);
    spForm->addRow(QStringLiteral("Salida del motor:"), spEngineOutLbl);
    spForm->addRow(QStringLiteral("DAC en kernel:"), spKernelHwLbl);
    spForm->addRow(QStringLiteral("Capacidades del DAC:"), spCapsLbl);
    if (linuxAvailable) {
        spForm->addRow(QStringLiteral("PipeWire allowed-rates:"), spPwRatesLbl);
    } else {
        spPwRatesLbl->hide();
    }

    spScroll->setWidget(spContent);
    spGroupLayout->addWidget(spScroll);
    outLayout->addWidget(spGroup, 1);

    tabs->addTab(outTab, themeIcon(QStringLiteral("audio-card"), QStyle::SP_MediaVolume),
                 QStringLiteral("Salida y Signal Path"));

    // =========================================================================
    // TAB 2: Ecualizador gráfico (10 bandas) y ReplayGain (scrollable on compact screens)
    // =========================================================================
    auto *eqScroll = new QScrollArea(tabs);
    eqScroll->setWidgetResizable(true);
    eqScroll->setFrameShape(QFrame::NoFrame);
    eqScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    eqScroll->setVerticalScrollBarPolicy(m_hideScrollBars ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
    auto *eqTab = new QWidget(eqScroll);
    auto *eqLayout = new QVBoxLayout(eqTab);

    auto *bpNoticeLbl = new QLabel(
        QStringLiteral("ℹ El modo Bit-Perfect está activado: el ecualizador y ReplayGain quedan en bypass automático para preservar la señal intacta."),
        eqTab);
    bpNoticeLbl->setWordWrap(true);
    bpNoticeLbl->setFrameShape(QFrame::StyledPanel);
    bpNoticeLbl->setMargin(8);
    eqLayout->addWidget(bpNoticeLbl);

    auto *eqGroup = new QGroupBox(QStringLiteral("Ecualizador gráfico de 10 bandas (64-bit biquad)"), eqTab);
    auto *eqGroupLayout = new QVBoxLayout(eqGroup);

    auto *eqTopBar = new QHBoxLayout();
    auto *eqEnableCheck = new QCheckBox(QStringLiteral("Activar ecualizador"), eqGroup);
    eqEnableCheck->setChecked(cfg.eq.enabled);
    auto *presetCombo = new QComboBox(eqGroup);
    presetCombo->addItem(QStringLiteral("Personalizado"));
    const auto presets = AudioDsp::eqPresets();
    for (auto it = presets.constBegin(); it != presets.constEnd(); ++it) {
        presetCombo->addItem(it.key());
    }
    auto *eqResetBtn = new QPushButton(QStringLiteral("Restablecer plano"), eqGroup);
    eqTopBar->addWidget(eqEnableCheck);
    eqTopBar->addStretch();
    eqTopBar->addWidget(new QLabel(QStringLiteral("Preajuste:"), eqGroup));
    eqTopBar->addWidget(presetCombo);
    eqTopBar->addWidget(eqResetBtn);
    eqGroupLayout->addLayout(eqTopBar);

    auto *slidersGrid = new QGridLayout();
    slidersGrid->setHorizontalSpacing(8);
    slidersGrid->setVerticalSpacing(4);

    auto formatDb = [](double db) {
        return QStringLiteral("%1%2 dB")
            .arg(db > 0.05 ? QStringLiteral("+") : QString())
            .arg(QString::number(db, 'f', 1));
    };

    // Column 0 = Preamp, Columns 1..10 = 10 ISO bands
    auto *preampValLbl = new QLabel(formatDb(cfg.eq.preampDb), eqGroup);
    preampValLbl->setAlignment(Qt::AlignCenter);
    auto *preampSlider = new QSlider(Qt::Vertical, eqGroup);
    preampSlider->setRange(-120, 120);
    preampSlider->setSingleStep(5);
    preampSlider->setPageStep(10);
    preampSlider->setTickPosition(QSlider::TicksBothSides);
    preampSlider->setTickInterval(60);
    preampSlider->setMinimumHeight(150);
    preampSlider->setValue(qRound(cfg.eq.preampDb * 10.0));
    auto *preampNameLbl = new QLabel(QStringLiteral("Preamp"), eqGroup);
    preampNameLbl->setAlignment(Qt::AlignCenter);
    QFont preFont = preampNameLbl->font();
    preFont.setBold(true);
    preampNameLbl->setFont(preFont);

    slidersGrid->addWidget(preampValLbl, 0, 0, Qt::AlignCenter);
    slidersGrid->addWidget(preampSlider, 1, 0, Qt::AlignCenter);
    slidersGrid->addWidget(preampNameLbl, 2, 0, Qt::AlignCenter);

    std::array<QSlider *, 10> bandSliders{};
    std::array<QLabel *, 10> bandValLabels{};
    const QStringList bandLabels = {
        QStringLiteral("31 Hz"), QStringLiteral("62 Hz"), QStringLiteral("125 Hz"),
        QStringLiteral("250 Hz"), QStringLiteral("500 Hz"), QStringLiteral("1 kHz"),
        QStringLiteral("2 kHz"), QStringLiteral("4 kHz"), QStringLiteral("8 kHz"),
        QStringLiteral("16 kHz")
    };

    for (int i = 0; i < 10; ++i) {
        auto *valLbl = new QLabel(formatDb(cfg.eq.bandGainsDb[i]), eqGroup);
        valLbl->setAlignment(Qt::AlignCenter);
        auto *slider = new QSlider(Qt::Vertical, eqGroup);
        slider->setRange(-120, 120);
        slider->setSingleStep(5);
        slider->setPageStep(10);
        slider->setTickPosition(QSlider::TicksRight);
        slider->setTickInterval(60);
        slider->setMinimumHeight(150);
        slider->setValue(qRound(cfg.eq.bandGainsDb[i] * 10.0));
        auto *freqLbl = new QLabel(bandLabels[i], eqGroup);
        freqLbl->setAlignment(Qt::AlignCenter);

        slidersGrid->addWidget(valLbl, 0, i + 1, Qt::AlignCenter);
        slidersGrid->addWidget(slider, 1, i + 1, Qt::AlignCenter);
        slidersGrid->addWidget(freqLbl, 2, i + 1, Qt::AlignCenter);
        bandSliders[i] = slider;
        bandValLabels[i] = valLbl;
    }

    eqGroupLayout->addLayout(slidersGrid);
    eqLayout->addWidget(eqGroup);

    // ReplayGain group
    auto *rgGroup = new QGroupBox(QStringLiteral("ReplayGain (normalización de sonoridad sin compresión)"), eqTab);
    auto *rgForm = new QFormLayout(rgGroup);
    rgForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto *rgModeCombo = new QComboBox(rgGroup);
    rgModeCombo->addItem(QStringLiteral("Desactivado"), static_cast<int>(ReplayGainMode::Off));
    rgModeCombo->addItem(QStringLiteral("Por pista (Track Gain)"), static_cast<int>(ReplayGainMode::Track));
    rgModeCombo->addItem(QStringLiteral("Por álbum (Album Gain — preserva dinámica del álbum)"), static_cast<int>(ReplayGainMode::Album));
    rgModeCombo->setCurrentIndex(rgModeCombo->findData(static_cast<int>(cfg.replayGainMode)));

    auto *rgPreRow = new QHBoxLayout();
    auto *rgPreSlider = new QSlider(Qt::Horizontal, rgGroup);
    rgPreSlider->setRange(-120, 120);
    rgPreSlider->setValue(qRound(cfg.replayGainPreampDb * 10.0));
    auto *rgPreValLbl = new QLabel(formatDb(cfg.replayGainPreampDb), rgGroup);
    rgPreValLbl->setMinimumWidth(68);
    rgPreRow->addWidget(rgPreSlider, 1);
    rgPreRow->addWidget(rgPreValLbl);

    rgForm->addRow(QStringLiteral("Modo ReplayGain:"), rgModeCombo);
    rgForm->addRow(QStringLiteral("Preamplificación:"), rgPreRow);
    eqLayout->addWidget(rgGroup);
    eqLayout->addStretch();
    eqScroll->setWidget(eqTab);

    tabs->addTab(eqScroll, themeIcon(QStringLiteral("view-media-equalizer"), QStyle::SP_MediaVolume),
                 QStringLiteral("Ecualizador y ReplayGain"));

    // =========================================================================
    // Helper lambdas for populating devices, syncing settings, & live refresh
    // =========================================================================
    bool updatingUi = false;

    auto populateDeviceCombo = [&](AudioBackendType backend) {
        updatingUi = true;
        deviceCombo->clear();

        if (backend == AudioBackendType::PipeWireNative) {
            deviceCombo->addItem(QStringLiteral("Predeterminado del sistema (PipeWire)"), QString());
            int selectIdx = 0;
            for (const auto &s : pwSinks) {
                QString label = s.description.isEmpty() ? s.name : s.description;
                if (s.isDefault) label += QStringLiteral(" (Predeterminado)");
                if (!s.sampleSpec.isEmpty()) label += QStringLiteral("  [%1]").arg(s.sampleSpec);
                deviceCombo->addItem(label, s.name);
                if (!cfg.pipewireTarget.isEmpty() && s.name == cfg.pipewireTarget) {
                    selectIdx = deviceCombo->count() - 1;
                }
            }
            deviceCombo->setCurrentIndex(selectIdx);
        } else if (backend == AudioBackendType::AlsaDirect) {
            int selectIdx = 0;
            for (int i = 0; i < alsaCards.size(); ++i) {
                const auto &c = alsaCards[i];
                deviceCombo->addItem(c.displayName(), c.hwId);
                if (!cfg.alsaDevice.isEmpty() && c.hwId == cfg.alsaDevice) {
                    selectIdx = i;
                }
            }
            if (alsaCards.isEmpty()) {
                deviceCombo->addItem(QStringLiteral("No se detectaron dispositivos ALSA hw:X,Y"), QString());
            } else {
                deviceCombo->setCurrentIndex(selectIdx);
            }
        } else {
            const QByteArray activeId = m_player->audioDevice().id();
            int selectIdx = 0;
            for (int i = 0; i < qtDevices.size(); ++i) {
                const auto &d = qtDevices[i];
                const QString label = d.isDefault()
                                          ? QStringLiteral("%1 (Predeterminado)").arg(d.description())
                                          : d.description();
                deviceCombo->addItem(label, d.id());
                if (d.id() == activeId) selectIdx = i;
            }
            deviceCombo->setCurrentIndex(selectIdx);
        }

        const bool isLinux = (backend != AudioBackendType::QtMultimedia);
        bitPerfectCheck->setEnabled(isLinux);
        gaplessCheck->setEnabled(isLinux);
        volModeCombo->setEnabled(isLinux);
        resamplerCombo->setEnabled(isLinux);
        eqGroup->setEnabled(isLinux);
        rgGroup->setEnabled(isLinux);
        updatingUi = false;
    };

    auto refreshSignalPathUi = [&]() {
        const auto backend = static_cast<AudioBackendType>(backendCombo->currentData().toInt());
        bpNoticeLbl->setVisible(backend != AudioBackendType::QtMultimedia && bitPerfectCheck->isChecked());

        if (linuxAvailable && !pwAllowedRates.isEmpty()) {
            QStringList rStrs;
            for (int r : pwAllowedRates) rStrs << formatSampleRateKHz(r);
            spPwRatesLbl->setText(rStrs.join(QStringLiteral(", ")));
        } else if (linuxAvailable) {
            spPwRatesLbl->setText(QStringLiteral("No disponible (pw-metadata)"));
        }

        const SignalPathInfo sp = m_player->signalPath();

        if (backend == AudioBackendType::QtMultimedia) {
            spStatusLbl->setText(QStringLiteral("Modo Qt Multimedia (compatibilidad general)"));
            const int idx = deviceCombo->currentIndex();
            if (idx >= 0 && idx < qtDevices.size()) {
                const auto &d = qtDevices[idx];
                const auto pf = d.preferredFormat();
                QStringList fmts;
                for (const auto f : d.supportedSampleFormats()) {
                    fmts << PlayerController::sampleFormatName(f);
                }
                spEngineOutLbl->setText(QStringLiteral("%1 • %2 • %3 • %4")
                                            .arg(d.description(),
                                                 formatSampleRateKHz(pf.sampleRate()),
                                                 PlayerController::sampleFormatName(pf.sampleFormat()),
                                                 formatChannelsLabel(pf.channelCount())));
                spCapsLbl->setText(QStringLiteral("Frecuencias: %1 – %2 • Formatos: %3")
                                       .arg(formatSampleRateKHz(d.minimumSampleRate()),
                                            formatSampleRateKHz(d.maximumSampleRate()),
                                            fmts.join(QStringLiteral(", "))));
            }
            spDspLbl->setText(QStringLiteral("Desactivado (usar PipeWire Nativo o ALSA Directo para EQ/Bit-Perfect)"));
            spKernelHwLbl->setText(QStringLiteral("Gestionado por el sistema operativo"));
        } else {
            if (sp.isBitPerfect) {
                spStatusLbl->setText(QStringLiteral("✓ BIT-PERFECT VERIFICADO — Señal íntegra sin alteración hasta el DAC"));
            } else if (m_player->isPlaying()) {
                QStringList reasons;
                if (!sp.bitPerfectRequested) reasons << QStringLiteral("Modo Bit-Perfect desactivado");
                if (sp.eqActive) reasons << QStringLiteral("EQ activo");
                if (sp.replayGainActive) reasons << QStringLiteral("ReplayGain activo");
                if (sp.resamplingActive) reasons << QStringLiteral("Resampling (%1)").arg(sp.resamplerLabel);
                if (sp.softwareVolumeActive) reasons << QStringLiteral("Volumen por software");
                if (sp.hardwareRunning && sp.hardwareRate > 0 && sp.sourceSampleRate > 0 &&
                    sp.hardwareRate != sp.sourceSampleRate) {
                    reasons << QStringLiteral("DAC operando a %1").arg(formatSampleRateKHz(sp.hardwareRate));
                }
                spStatusLbl->setText(QStringLiteral("● Reproducción activa (%1)")
                                         .arg(reasons.isEmpty() ? sp.backendName : reasons.join(QStringLiteral(" • "))));
            } else {
                spStatusLbl->setText(QStringLiteral("○ En espera — %1%2")
                                         .arg(sp.backendName,
                                              bitPerfectCheck->isChecked() ? QStringLiteral(" (Bit-Perfect listo)") : QString()));
            }

            QStringList dspParts;
            if (bitPerfectCheck->isChecked()) {
                dspParts << QStringLiteral("Bypass total (PCM S32 entero bit-exacto)");
            } else {
                dspParts << (sp.eqActive ? QStringLiteral("EQ 10 bandas activo") : QStringLiteral("EQ desactivado"));
                if (sp.replayGainActive) {
                    dspParts << QStringLiteral("ReplayGain (%1)").arg(formatDb(sp.appliedReplayGainDb));
                }
                dspParts << (sp.hardwareMixerActive ? QStringLiteral("Volumen Hardware DAC")
                                                    : QStringLiteral("Volumen Software 64-bit"));
            }
            if (sp.resamplingActive) {
                dspParts << QStringLiteral("Resampling: %1").arg(sp.resamplerLabel);
            } else if (!sp.resamplerLabel.isEmpty()) {
                dspParts << sp.resamplerLabel;
            }
            if (sp.gaplessArmed) {
                dspParts << QStringLiteral("Gapless precargado");
            }
            spDspLbl->setText(dspParts.join(QStringLiteral(" • ")));

            spEngineOutLbl->setText(
                sp.outputSampleRate > 0
                    ? QStringLiteral("%1 • %2 • %3 • %4")
                          .arg(sp.backendName,
                               sp.outputDeviceName.isEmpty() ? QStringLiteral("Predeterminado") : sp.outputDeviceName,
                               formatSampleRateKHz(sp.outputSampleRate),
                               sp.outputFormat)
                    : QStringLiteral("%1 • %2 (en espera)")
                          .arg(sp.backendName,
                               deviceCombo->currentText()));

            if (sp.hardwareDetected && sp.hardwareRunning) {
                spKernelHwLbl->setText(
                    QStringLiteral("ACTIVO • %1 • %2 • period %3 frames / buffer %4 frames")
                        .arg(sp.hardwareFormat,
                             formatSampleRateKHz(sp.hardwareRate))
                        .arg(sp.hardwarePeriodSize)
                        .arg(sp.hardwareBufferSize));
            } else if (sp.hardwareDetected) {
                spKernelHwLbl->setText(QStringLiteral("DAC detectado (en reposo / cerrado)"));
            } else {
                spKernelHwLbl->setText(QStringLiteral("Sin stream PCM abierto en /proc/asound"));
            }

            // Show selected DAC hardware capabilities
            QString capsText = QStringLiteral("Sin datos de hardware USB/ALSA para esta salida.");
            const AlsaCardInfo *matchedCard = nullptr;
            if (backend == AudioBackendType::AlsaDirect) {
                const QString hw = deviceCombo->currentData().toString();
                for (const auto &c : alsaCards) {
                    if (c.hwId == hw) {
                        matchedCard = &c;
                        break;
                    }
                }
            } else {
                const QString sinkName = deviceCombo->currentData().toString();
                for (const auto &c : alsaCards) {
                    if (!sinkName.isEmpty() && c.pipewireSink == sinkName) {
                        matchedCard = &c;
                        break;
                    }
                }
                if (!matchedCard && !alsaCards.isEmpty()) {
                    // Fallback to currently active card if default sink
                    if (auto active = LinuxHardwareProbe::findActiveHardwareCard(sinkName)) {
                        for (const auto &c : alsaCards) {
                            if (c.cardIndex == active->cardIndex && c.deviceIndex == active->deviceIndex) {
                                matchedCard = &c;
                                break;
                            }
                        }
                    }
                }
            }
            if (matchedCard) {
                QStringList rList;
                for (int r : matchedCard->supportedRates) rList << formatSampleRateKHz(r);
                capsText = QStringLiteral("%1 (%2)\nFormatos PCM: %3\nFrecuencias nativas: %4\nMezclador hardware: %5")
                               .arg(matchedCard->cardName,
                                    matchedCard->hwId,
                                    matchedCard->supportedFormats.isEmpty() ? QStringLiteral("Estándar ALSA") : matchedCard->supportedFormats.join(QStringLiteral(", ")),
                                    rList.isEmpty() ? QStringLiteral("Estándar ALSA") : rList.join(QStringLiteral(", ")),
                                    matchedCard->mixerControl.isEmpty() ? QStringLiteral("No detectado") : matchedCard->mixerControl);
            }
            spCapsLbl->setText(capsText);
        }

        if (sp.sourceSampleRate > 0) {
            QString sText = QStringLiteral("%1 • %2-bit • %3 • %4")
                                .arg(sp.sourceCodec.isEmpty() ? QStringLiteral("PCM") : sp.sourceCodec)
                                .arg(sp.sourceBitDepth > 0 ? sp.sourceBitDepth : 16)
                                .arg(formatSampleRateKHz(sp.sourceSampleRate),
                                     formatChannelsLabel(sp.sourceChannels > 0 ? sp.sourceChannels : 2));
            if (sp.sourceBitrateKbps > 0) {
                sText += QStringLiteral(" • %1 kbps").arg(sp.sourceBitrateKbps);
            }
            spSourceLbl->setText(sText);
        } else if (const auto cur = m_player->currentTrack()) {
            spSourceLbl->setText(QStringLiteral("%1 • %2")
                                     .arg(cur->formatBadge(),
                                          cur->sampleRate > 0 ? formatSampleRateKHz(cur->sampleRate) : QStringLiteral("-")));
        } else {
            spSourceLbl->setText(QStringLiteral("Ninguna pista reproduciéndose"));
        }

        spGroup->updateGeometry();
    };

    auto applySettingsFromUi = [&]() {
        if (updatingUi) return;
        cfg.backend = static_cast<AudioBackendType>(backendCombo->currentData().toInt());
        if (cfg.backend == AudioBackendType::PipeWireNative) {
            cfg.pipewireTarget = deviceCombo->currentData().toString();
        } else if (cfg.backend == AudioBackendType::AlsaDirect) {
            cfg.alsaDevice = deviceCombo->currentData().toString();
            for (const auto &c : alsaCards) {
                if (c.hwId == cfg.alsaDevice) {
                    cfg.alsaCardIndex = c.cardIndex;
                    break;
                }
            }
        } else {
            const int idx = deviceCombo->currentIndex();
            if (idx >= 0 && idx < qtDevices.size()) {
                m_player->setAudioDevice(qtDevices[idx]);
                QSettings().setValue(QStringLiteral("audio/deviceId"), qtDevices[idx].id());
            }
        }

        cfg.bitPerfectMode = bitPerfectCheck->isChecked();
        cfg.gaplessPlayback = gaplessCheck->isChecked();
        cfg.volumeControlMode = static_cast<VolumeControlMode>(volModeCombo->currentData().toInt());
        cfg.resamplerQuality = static_cast<ResamplerQuality>(resamplerCombo->currentData().toInt());

        cfg.eq.enabled = eqEnableCheck->isChecked();
        cfg.eq.preampDb = preampSlider->value() / 10.0;
        for (int i = 0; i < 10; ++i) {
            cfg.eq.bandGainsDb[i] = bandSliders[i]->value() / 10.0;
        }
        cfg.replayGainMode = static_cast<ReplayGainMode>(rgModeCombo->currentData().toInt());
        cfg.replayGainPreampDb = rgPreSlider->value() / 10.0;

        m_player->setAudioEngineSettings(cfg);
        updateAudioDeviceInfo();
        refreshSignalPathUi();
    };

    populateDeviceCombo(cfg.backend);
    refreshSignalPathUi();

    // Wire Tab 1 controls
    connect(backendCombo, &QComboBox::currentIndexChanged, &dlg, [&](int) {
        const auto b = static_cast<AudioBackendType>(backendCombo->currentData().toInt());
        populateDeviceCombo(b);
        applySettingsFromUi();
    });
    connect(deviceCombo, &QComboBox::currentIndexChanged, &dlg, [&](int) { applySettingsFromUi(); });
    connect(bitPerfectCheck, &QCheckBox::toggled, &dlg, [&](bool) { applySettingsFromUi(); });
    connect(gaplessCheck, &QCheckBox::toggled, &dlg, [&](bool) { applySettingsFromUi(); });
    connect(volModeCombo, &QComboBox::currentIndexChanged, &dlg, [&](int) { applySettingsFromUi(); });
    connect(resamplerCombo, &QComboBox::currentIndexChanged, &dlg, [&](int) { applySettingsFromUi(); });

    // Wire Tab 2 controls (live real-time EQ & ReplayGain)
    connect(eqEnableCheck, &QCheckBox::toggled, &dlg, [&](bool) { applySettingsFromUi(); });
    connect(preampSlider, &QSlider::valueChanged, &dlg, [&](int val) {
        preampValLbl->setText(formatDb(val / 10.0));
        applySettingsFromUi();
    });
    for (int i = 0; i < 10; ++i) {
        connect(bandSliders[i], &QSlider::valueChanged, &dlg, [&, i](int val) {
            bandValLabels[i]->setText(formatDb(val / 10.0));
            if (!updatingUi) {
                updatingUi = true;
                presetCombo->setCurrentIndex(0);
                updatingUi = false;
                applySettingsFromUi();
            }
        });
    }
    connect(presetCombo, &QComboBox::currentTextChanged, &dlg, [&](const QString &presetName) {
        if (updatingUi || !presets.contains(presetName)) return;
        const auto gains = presets.value(presetName);
        updatingUi = true;
        for (int i = 0; i < 10; ++i) {
            bandSliders[i]->setValue(qRound(gains[i] * 10.0));
            bandValLabels[i]->setText(formatDb(gains[i]));
        }
        eqEnableCheck->setChecked(true);
        updatingUi = false;
        applySettingsFromUi();
    });
    connect(eqResetBtn, &QPushButton::clicked, &dlg, [&]() {
        updatingUi = true;
        preampSlider->setValue(0);
        preampValLbl->setText(formatDb(0.0));
        for (int i = 0; i < 10; ++i) {
            bandSliders[i]->setValue(0);
            bandValLabels[i]->setText(formatDb(0.0));
        }
        presetCombo->setCurrentText(QStringLiteral("Plano (Flat)"));
        updatingUi = false;
        applySettingsFromUi();
    });
    connect(rgModeCombo, &QComboBox::currentIndexChanged, &dlg, [&](int) { applySettingsFromUi(); });
    connect(rgPreSlider, &QSlider::valueChanged, &dlg, [&](int val) {
        rgPreValLbl->setText(formatDb(val / 10.0));
        applySettingsFromUi();
    });

    // Live 1-second refresh of /proc/asound hardware DAC status while dialog is open
    auto *liveTimer = new QTimer(&dlg);
    liveTimer->setInterval(1000);
    connect(liveTimer, &QTimer::timeout, &dlg, [&]() {
        m_player->refreshSignalPath();
        refreshSignalPathUi();
    });
    connect(m_player, &PlayerController::signalPathChanged, &dlg, [&](const SignalPathInfo &) {
        refreshSignalPathUi();
    });
    liveTimer->start();

    auto *btns = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::accept);
    rootLayout->addWidget(btns);

    // Cap vertical height cleanly to screen available geometry so the dialog never overflows
    const QScreen *scr = screen();
    const int availH = scr ? scr->availableGeometry().height() : 720;
    const int maxH = std::max(420, availH - 60);
    dlg.setMaximumHeight(maxH);
    dlg.resize(700, std::min(580, maxH));
    dlg.exec();
}

void MainWindow::showAboutDialog() {
    QMessageBox::about(
        this,
        QStringLiteral("Acerca de Music Player Qt"),
        QStringLiteral(
            "<h3>Music Player Qt 1.5</h3>"
            "<p>Reproductor de música nativo en C++20 y Qt 6 Widgets integrado con KDE Plasma.</p>"
            "<p>En Linux incluye motor audiófilo nativo con <b>PipeWire</b> (frecuencia dinámica nativa), "
            "<b>ALSA Directo Exclusivo (hw:X,Y)</b>, modo <b>Bit-Perfect</b>, reproducción <b>Gapless</b>, "
            "resampling <b>SoXR VHQ 28-bit</b>, ecualizador gráfico de 10 bandas (64-bit), ReplayGain, "
            "control de volumen por hardware del DAC y monitor de ruta de señal en vivo.</p>"
            "<p>Incluye además biblioteca SQLite con escaneo en segundo plano, TagLib, playlists M3U, "
            "MPRIS2, letras sincronizadas (.lrc) y visualizador FFT.</p>"));
}

void MainWindow::saveSettings() {
    QSettings s;
    s.setValue(QStringLiteral("window/geometry"), saveGeometry());
    s.setValue(QStringLiteral("player/volume"), static_cast<double>(m_player->volume()));
    s.setValue(QStringLiteral("player/shuffle"), m_player->isShuffle());
    s.setValue(QStringLiteral("player/repeat"), static_cast<int>(m_player->repeatMode()));
    s.setValue(QStringLiteral("ui/visualizerMode"), static_cast<int>(m_visualizer->mode()));
    s.setValue(QStringLiteral("ui/hideScrollBars"), m_hideScrollBars);
    s.setValue(QStringLiteral("ui/albumViewMode"), static_cast<int>(m_albumViewMode));
    if (m_folderBrowser) {
        s.setValue(QStringLiteral("ui/folderViewMode"), static_cast<int>(m_folderBrowser->viewMode()));
    }
}

void MainWindow::loadSettings() {
    QSettings s;
    if (s.contains(QStringLiteral("window/geometry"))) {
        restoreGeometry(s.value(QStringLiteral("window/geometry")).toByteArray());
    }
    const float vol = static_cast<float>(s.value(QStringLiteral("player/volume"), 0.8).toDouble());
    if (!m_player->syncVolumeFromHardware()) {
        m_player->setVolume(vol);
    }
    m_volumeSlider->blockSignals(true);
    m_volumeSlider->setValue(qRound(m_player->volume() * 100.0f));
    m_volumeSlider->blockSignals(false);
    m_player->setShuffle(s.value(QStringLiteral("player/shuffle"), false).toBool());
    m_player->setRepeatMode(static_cast<RepeatMode>(s.value(QStringLiteral("player/repeat"), 0).toInt()));
    m_visualizer->setMode(static_cast<VisualizerWidget::Mode>(s.value(QStringLiteral("ui/visualizerMode"), 0).toInt()));
    setScrollBarsHidden(s.value(QStringLiteral("ui/hideScrollBars"), false).toBool());
    setAlbumViewMode(s.value(QStringLiteral("ui/albumViewMode"), 0).toInt());
    setFolderViewMode(s.value(QStringLiteral("ui/folderViewMode"), 0).toInt());

    const QByteArray savedDevId = s.value(QStringLiteral("audio/deviceId")).toByteArray();
    if (!savedDevId.isEmpty()) {
        m_player->setAudioDeviceById(savedDevId);
    }
}

} // namespace music
