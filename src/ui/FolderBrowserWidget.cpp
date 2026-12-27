#include "ui/FolderBrowserWidget.h"

#include "core/LibraryDatabase.h"
#include "core/MetadataReader.h"
#include "ui/ThemeIcons.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QButtonGroup>
#include <QCollator>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStyle>
#include <QTableWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace music {

namespace {

constexpr int kColName = 0;
constexpr int kColType = 1;
constexpr int kColArtist = 2;
constexpr int kColAlbum = 3;
constexpr int kColDuration = 4;
constexpr int kColSize = 5;

class FolderSortItem : public QTableWidgetItem {
public:
    FolderSortItem(const QString &text, bool isDir, qint64 numKey = -1)
        : QTableWidgetItem(text)
        , m_isDir(isDir)
        , m_numKey(numKey) {}

    bool operator<(const QTableWidgetItem &other) const override {
        if (const auto *o = dynamic_cast<const FolderSortItem *>(&other)) {
            if (m_isDir != o->m_isDir) {
                return m_isDir; // Keep folders grouped before files
            }
            if (m_numKey >= 0 && o->m_numKey >= 0) {
                return m_numKey < o->m_numKey;
            }
        }
        return QTableWidgetItem::operator<(other);
    }

private:
    bool m_isDir = false;
    qint64 m_numKey = -1;
};

QString formatFileSize(qint64 bytes) {
    if (bytes < 0) return QStringLiteral("-");
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg(QString::number(bytes / 1024.0, 'f', 1));
    if (bytes < 1024LL * 1024 * 1024) {
        return QStringLiteral("%1 MB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
    }
    return QStringLiteral("%1 GB").arg(QString::number(bytes / (1024.0 * 1024.0 * 1024.0), 'f', 2));
}

// Creates a Dolphin-style folder preview icon with album artwork composited cleanly inside/over it
QIcon makeEntryIcon(const QString &coverPath, bool isDir, bool isOffline, const QSize &size) {
    if (isOffline) {
        return themeIcon(QStringLiteral("dialog-warning"), QStyle::SP_MessageBoxWarning);
    }

    if (!coverPath.isEmpty() && QFileInfo::exists(coverPath)) {
        QPixmap cover(coverPath);
        if (!cover.isNull()) {
            if (!isDir) {
                return QIcon(cover.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            }
            // Dolphin-style folder preview: base folder icon + album cover badge
            QPixmap canvas(size);
            canvas.fill(Qt::transparent);
            QPainter p(&canvas);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            const QPixmap folderPm = themeIcon(QStringLiteral("folder"), QStyle::SP_DirIcon).pixmap(size);
            p.drawPixmap(0, 0, folderPm);

            const int padX = std::max(3, size.width() / 8);
            const int topY = std::max(5, size.height() / 4);
            const int availW = std::max(8, size.width() - padX * 2);
            const int availH = std::max(8, size.height() - topY - std::max(3, size.height() / 10));
            const QPixmap scaled = cover.scaled(availW, availH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            const int x = (size.width() - scaled.width()) / 2;
            const int y = topY + (availH - scaled.height()) / 2;
            p.drawPixmap(x, y, scaled);
            p.end();
            return QIcon(canvas);
        }
    }

    if (isDir) {
        return themeIcon(QStringLiteral("folder"), QStyle::SP_DirIcon);
    }
    return themeIcon(QStringLiteral("audio-x-generic"), QStyle::SP_FileIcon);
}

} // namespace

FolderBrowserWidget::FolderBrowserWidget(LibraryDatabase *db, QWidget *parent)
    : QWidget(parent)
    , m_db(db) {
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(5);

    // -------------------------------------------------------------------------
    // Row 1: Dolphin-style navigation, URL breadcrumbs & view/action buttons
    // -------------------------------------------------------------------------
    auto *toolRow = new QHBoxLayout();
    toolRow->setContentsMargins(0, 0, 0, 0);
    toolRow->setSpacing(3);

    auto makeToolBtn = [this](const QString &iconName,
                              const QString &tip,
                              QStyle::StandardPixmap fallback = QStyle::SP_CustomBase) {
        auto *btn = new QToolButton(this);
        btn->setIcon(themeIcon(iconName, fallback));
        btn->setToolTip(tip);
        btn->setAutoRaise(true);
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(28, 28);
        return btn;
    };

    m_backBtn = makeToolBtn(QStringLiteral("go-previous"), tr("Atrás (Alt+Izquierda)"), QStyle::SP_ArrowBack);
    m_forwardBtn = makeToolBtn(QStringLiteral("go-next"), tr("Adelante (Alt+Derecha)"), QStyle::SP_ArrowForward);
    m_upBtn = makeToolBtn(QStringLiteral("go-up"), tr("Subir una carpeta (Retroceso)"), QStyle::SP_ArrowUp);
    m_homeBtn = makeToolBtn(QStringLiteral("go-home"), tr("Todas las bibliotecas"), QStyle::SP_DirHomeIcon);

    connect(m_backBtn, &QToolButton::clicked, this, &FolderBrowserWidget::goBack);
    connect(m_forwardBtn, &QToolButton::clicked, this, &FolderBrowserWidget::goForward);
    connect(m_upBtn, &QToolButton::clicked, this, &FolderBrowserWidget::goUp);
    connect(m_homeBtn, &QToolButton::clicked, this, &FolderBrowserWidget::goHome);

    // Breadcrumb URL bar (Dolphin-style clickable path segments)
    m_breadcrumbScroll = new QScrollArea(this);
    m_breadcrumbScroll->setWidgetResizable(true);
    m_breadcrumbScroll->setFrameShape(QFrame::StyledPanel);
    m_breadcrumbScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_breadcrumbScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_breadcrumbContainer = new QWidget(m_breadcrumbScroll);
    m_breadcrumbLayout = new QHBoxLayout(m_breadcrumbContainer);
    m_breadcrumbLayout->setContentsMargins(4, 2, 4, 2);
    m_breadcrumbLayout->setSpacing(2);
    m_breadcrumbScroll->setWidget(m_breadcrumbContainer);

    // Dolphin view mode switcher (Icons / Compact / Details)
    auto makeModeBtn = [this](const QString &iconName, const QString &tip, ViewMode mode) {
        auto *btn = new QToolButton(this);
        btn->setIcon(themeIcon(iconName, QStyle::SP_FileDialogListView));
        btn->setToolTip(tip);
        btn->setCheckable(true);
        btn->setAutoRaise(true);
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(28, 28);
        connect(btn, &QToolButton::clicked, this, [this, mode]() {
            setViewMode(mode);
        });
        return btn;
    };

    m_iconsBtn = makeModeBtn(QStringLiteral("view-list-icons"), tr("Vista de iconos"), ViewMode::Icons);
    m_compactBtn = makeModeBtn(QStringLiteral("view-list-text"), tr("Vista compacta"), ViewMode::Compact);
    m_detailsBtn = makeModeBtn(QStringLiteral("view-list-details"), tr("Vista detallada"), ViewMode::Details);
    m_iconsBtn->setChecked(true);

    auto *modeGroup = new QButtonGroup(this);
    modeGroup->setExclusive(true);
    modeGroup->addButton(m_iconsBtn);
    modeGroup->addButton(m_compactBtn);
    modeGroup->addButton(m_detailsBtn);

    // Action buttons (Play, Edit Metadata, Refresh, Open in file manager)
    m_playBtn = makeToolBtn(QStringLiteral("media-playback-start"),
                            tr("Reproducir selección o carpeta actual"),
                            QStyle::SP_MediaPlay);
    m_editTagsBtn = makeToolBtn(QStringLiteral("document-edit"),
                                tr("Editar metadatos de la selección o carpeta actual"),
                                QStyle::SP_FileDialogDetailedView);
    m_refreshBtn = makeToolBtn(QStringLiteral("view-refresh"),
                               tr("Actualizar carpeta (F5)"),
                               QStyle::SP_BrowserReload);
    m_openExternalBtn = makeToolBtn(QStringLiteral("system-file-manager"),
#ifdef Q_OS_WIN
                                    tr("Abrir en el Explorador de archivos"),
#else
                                    tr("Abrir en el gestor de archivos del sistema (Dolphin)"),
#endif
                                    QStyle::SP_DirOpenIcon);

    connect(m_playBtn, &QToolButton::clicked, this, &FolderBrowserWidget::playCurrentOrSelection);
    connect(m_editTagsBtn, &QToolButton::clicked, this, &FolderBrowserWidget::editMetadataCurrentOrSelection);
    connect(m_refreshBtn, &QToolButton::clicked, this, &FolderBrowserWidget::refresh);
    connect(m_openExternalBtn, &QToolButton::clicked, this, &FolderBrowserWidget::openCurrentInSystemFileManager);

    auto makeSep = [this]() {
        auto *line = new QFrame(this);
        line->setFrameShape(QFrame::VLine);
        line->setFrameShadow(QFrame::Sunken);
        line->setFixedHeight(20);
        return line;
    };

    toolRow->addWidget(m_backBtn);
    toolRow->addWidget(m_forwardBtn);
    toolRow->addWidget(m_upBtn);
    toolRow->addWidget(m_homeBtn);
    toolRow->addWidget(m_breadcrumbScroll, 1);
    toolRow->addWidget(makeSep());
    toolRow->addWidget(m_iconsBtn);
    toolRow->addWidget(m_compactBtn);
    toolRow->addWidget(m_detailsBtn);
    toolRow->addWidget(makeSep());
    toolRow->addWidget(m_playBtn);
    toolRow->addWidget(m_editTagsBtn);
    toolRow->addWidget(m_refreshBtn);
    toolRow->addWidget(m_openExternalBtn);
    rootLayout->addLayout(toolRow);

    // -------------------------------------------------------------------------
    // Row 2: Stacked Icon/Compact list view & Details table view
    // -------------------------------------------------------------------------
    m_viewStack = new QStackedWidget(this);

    m_listView = new QListWidget(m_viewStack);
    m_listView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_listView->setWrapping(true);
    m_listView->setResizeMode(QListView::Adjust);
    m_listView->setMovement(QListView::Static);
    m_listView->setContextMenuPolicy(Qt::CustomContextMenu);
    m_listView->setWordWrap(true);
    connect(m_listView, &QListWidget::itemActivated, this, &FolderBrowserWidget::onListItemActivated);
    connect(m_listView, &QListWidget::itemSelectionChanged, this, &FolderBrowserWidget::onSelectionChanged);
    connect(m_listView, &QListWidget::customContextMenuRequested, this, &FolderBrowserWidget::showContextMenu);

    m_tableView = new QTableWidget(0, 6, m_viewStack);
    m_tableView->setHorizontalHeaderLabels({
        tr("Nombre"), tr("Tipo"), tr("Artista"),
        tr("Álbum"), tr("Duración"), tr("Tamaño")
    });
    m_tableView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tableView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tableView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tableView->setAlternatingRowColors(true);
    m_tableView->setShowGrid(false);
    m_tableView->setIconSize(QSize(24, 24));
    m_tableView->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tableView->verticalHeader()->setVisible(false);
    m_tableView->horizontalHeader()->setSectionResizeMode(kColName, QHeaderView::Stretch);
    m_tableView->setColumnWidth(kColType, 96);
    m_tableView->setColumnWidth(kColArtist, 145);
    m_tableView->setColumnWidth(kColAlbum, 145);
    m_tableView->setColumnWidth(kColDuration, 68);
    m_tableView->setColumnWidth(kColSize, 74);

    connect(m_tableView, &QTableWidget::cellDoubleClicked, this, &FolderBrowserWidget::onTableCellActivated);
    connect(m_tableView, &QTableWidget::itemSelectionChanged, this, &FolderBrowserWidget::onSelectionChanged);
    connect(m_tableView, &QTableWidget::customContextMenuRequested, this, &FolderBrowserWidget::showContextMenu);

    m_viewStack->addWidget(m_listView);
    m_viewStack->addWidget(m_tableView);
    rootLayout->addWidget(m_viewStack, 1);

    // -------------------------------------------------------------------------
    // Row 3: Dolphin-style status footer
    // -------------------------------------------------------------------------
    m_statusLabel = new QLabel(this);
    {
        QFont f = m_statusLabel->font();
        f.setPointSize(std::max(8, f.pointSize() - 1));
        m_statusLabel->setFont(f);
    }
    rootLayout->addWidget(m_statusLabel);

    updateMetricsFromFont();
    updateNavButtons();
}

void FolderBrowserWidget::updateMetricsFromFont() {
    const QFontMetrics fm(font());
    const int fontH = fm.height();
    const int btnSize = std::max(28, fontH + 12);

    const QList<QToolButton *> toolBtns = {
        m_backBtn, m_forwardBtn, m_upBtn, m_homeBtn,
        m_iconsBtn, m_compactBtn, m_detailsBtn,
        m_playBtn, m_editTagsBtn, m_refreshBtn, m_openExternalBtn
    };
    for (QToolButton *b : toolBtns) {
        if (b) b->setFixedSize(btnSize, btnSize);
    }

    if (m_breadcrumbScroll) {
        // Adapt breadcrumb bar height to bold button font height + frame borders (Dolphin-style)
        QFont boldF = font();
        boldF.setBold(true);
        const int boldH = QFontMetrics(boldF).height();
        const int frameExtra = m_breadcrumbScroll->frameWidth() * 2;
        const int barH = std::max(btnSize + 4, boldH + 16 + frameExtra);
        m_breadcrumbScroll->setFixedHeight(barH);
    }

    if (m_tableView) {
        const int rowH = std::max(30, fontH + 14);
        m_tableView->verticalHeader()->setDefaultSectionSize(rowH);
    }
}

void FolderBrowserWidget::setViewMode(ViewMode mode) {
    m_viewMode = mode;
    m_iconsBtn->setChecked(mode == ViewMode::Icons);
    m_compactBtn->setChecked(mode == ViewMode::Compact);
    m_detailsBtn->setChecked(mode == ViewMode::Details);
    populateView();
    emit viewModeChanged(static_cast<int>(mode));
}

void FolderBrowserWidget::setFilterText(const QString &filter) {
    const QString trimmed = filter.trimmed();
    if (m_filterText == trimmed) return;
    m_filterText = trimmed;
    populateView();
}

void FolderBrowserWidget::setScrollBarsHidden(bool hidden) {
    m_hideScrollBars = hidden;
    const auto policy = hidden ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded;
    m_listView->setVerticalScrollBarPolicy(policy);
    m_listView->setHorizontalScrollBarPolicy(policy);
    m_tableView->setVerticalScrollBarPolicy(policy);
    m_tableView->setHorizontalScrollBarPolicy(policy);
}

void FolderBrowserWidget::openInitialView() {
    if (!m_initialized) {
        m_initialized = true;
        const QStringList roots = m_db ? m_db->libraryFolders() : QStringList{};
        if (roots.size() == 1 && m_db->isFolderAccessible(roots.first())) {
            navigateTo(roots.first(), false);
            return;
        }
    }
    refresh();
}

QString FolderBrowserWidget::owningLibraryRoot(const QString &path) const {
    if (!m_db || path.isEmpty()) return QString();
    const QString clean = QDir::cleanPath(path);
    QString best;
    for (const QString &root : m_db->libraryFolders()) {
        const QString cleanRoot = QDir::cleanPath(root);
        if (LibraryDatabase::isPathUnderFolder(clean, cleanRoot)) {
            if (cleanRoot.size() > best.size()) {
                best = cleanRoot;
            }
        }
    }
    return best;
}

void FolderBrowserWidget::navigateTo(const QString &path, bool recordHistory) {
    const QString target = path.isEmpty() ? QString() : QDir::cleanPath(QDir(path).absolutePath());
    if (target == m_currentPath && m_initialized) {
        refresh();
        return;
    }

    if (recordHistory && m_initialized) {
        m_backHistory.append(m_currentPath);
        m_forwardHistory.clear();
    }

    m_initialized = true;
    m_currentPath = target;
    refresh();
}

void FolderBrowserWidget::goBack() {
    if (m_backHistory.isEmpty()) return;
    m_forwardHistory.append(m_currentPath);
    m_currentPath = m_backHistory.takeLast();
    refresh();
}

void FolderBrowserWidget::goForward() {
    if (m_forwardHistory.isEmpty()) return;
    m_backHistory.append(m_currentPath);
    m_currentPath = m_forwardHistory.takeLast();
    refresh();
}

void FolderBrowserWidget::goUp() {
    if (m_currentPath.isEmpty()) return;

    const QString root = owningLibraryRoot(m_currentPath);
    if (!root.isEmpty() && LibraryDatabase::pathsEqual(m_currentPath, root)) {
        navigateTo(QString(), true);
        return;
    }

    QDir d(m_currentPath);
    if (d.cdUp()) {
        navigateTo(d.absolutePath(), true);
    } else {
        navigateTo(QString(), true);
    }
}

void FolderBrowserWidget::goHome() {
    navigateTo(QString(), true);
}

QString FolderBrowserWidget::findFolderThumbnail(const QString &dirPath,
                                                 const QHash<QString, QString> &dirCoverIndex) const {
    const QString clean = QDir::cleanPath(dirPath);
    if (const QString indexed = dirCoverIndex.value(clean); !indexed.isEmpty() && QFileInfo::exists(indexed)) {
        return indexed;
    }

    const QDir dir(clean);
    static const QStringList candidates = {
        QStringLiteral("cover.jpg"),  QStringLiteral("cover.png"),  QStringLiteral("cover.jpeg"),
        QStringLiteral("folder.jpg"), QStringLiteral("folder.png"), QStringLiteral("front.jpg"),
        QStringLiteral("front.png"),  QStringLiteral("album.jpg"),  QStringLiteral("Cover.jpg"),
        QStringLiteral("Folder.jpg")
    };
    for (const QString &name : candidates) {
        const QString p = dir.filePath(name);
        if (QFileInfo::exists(p)) {
            return p;
        }
    }
    return QString();
}

void FolderBrowserWidget::refresh() {
    m_entries.clear();

    // Build fast lookup tables from indexed library tracks (avoiding slow TagLib reads during folder listing!)
    QHash<QString, Track> trackByPathMap;
    QHash<QString, QString> dirCoverMap;
    if (m_db && m_db->isOpen()) {
        const auto allTracks = m_db->queryTracks();
        trackByPathMap.reserve(allTracks.size());
        for (const auto &t : allTracks) {
            const QString cleanFp = QDir::cleanPath(t.filePath);
            trackByPathMap.insert(cleanFp, t);
            if (!t.coverPath.isEmpty() && QFileInfo::exists(t.coverPath)) {
                const QString parentDir = QDir::cleanPath(QFileInfo(cleanFp).absolutePath());
                if (!dirCoverMap.contains(parentDir)) {
                    dirCoverMap.insert(parentDir, t.coverPath);
                }
            }
        }
    }

    if (m_currentPath.isEmpty()) {
        // Root overview: show all registered library folders
        const QStringList roots = m_db ? m_db->libraryFolders() : QStringList{};
        for (const QString &root : roots) {
            Entry e;
            e.path = QDir::cleanPath(root);
            e.name = QFileInfo(e.path).fileName();
            if (e.name.isEmpty()) e.name = e.path;
            e.isDir = true;
            e.isLibraryRoot = true;
            e.isOffline = m_db ? !m_db->isFolderAccessible(e.path) : !QDir(e.path).exists();
            e.hasPortableDb = !e.isOffline && QFileInfo::exists(LibraryDatabase::portableDatabasePath(e.path));
            if (!e.isOffline) {
                e.folderCoverPath = findFolderThumbnail(e.path, dirCoverMap);
            }
            m_entries.append(e);
        }
    } else {
        const QDir dir(m_currentPath);
        if (!dir.exists()) {
            // Current folder became unavailable (e.g. drive unmounted): return to root overview
            m_currentPath.clear();
            refresh();
            return;
        }

        const QFileInfoList dirs = dir.entryInfoList(
            QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::NoSort);
        QList<Entry> dirEntries;
        for (const QFileInfo &fi : dirs) {
            if (fi.fileName().startsWith(QLatin1Char('.'))) continue;
            Entry e;
            e.name = fi.fileName();
            e.path = QDir::cleanPath(fi.absoluteFilePath());
            e.isDir = true;
            e.folderCoverPath = findFolderThumbnail(e.path, dirCoverMap);
            dirEntries.append(e);
        }

        QCollator collator;
        collator.setNumericMode(true);
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::sort(dirEntries.begin(), dirEntries.end(), [&](const Entry &a, const Entry &b) {
            return collator.compare(a.name, b.name) < 0;
        });

        const QFileInfoList files = dir.entryInfoList(
            QDir::Files | QDir::Readable, QDir::NoSort);
        QList<Entry> fileEntries;
        for (const QFileInfo &fi : files) {
            const QString fp = QDir::cleanPath(fi.absoluteFilePath());
            if (!isSupportedAudioFile(fp)) continue;

            Entry e;
            e.name = fi.fileName();
            e.path = fp;
            e.isDir = false;
            e.sizeBytes = fi.size();
            if (auto it = trackByPathMap.constFind(fp); it != trackByPathMap.constEnd()) {
                e.track = it.value();
            } else {
                e.track.filePath = fp;
                e.track.title = fi.completeBaseName();
            }
            fileEntries.append(e);
        }

        std::sort(fileEntries.begin(), fileEntries.end(), [&](const Entry &a, const Entry &b) {
            if (a.track.trackNumber > 0 && b.track.trackNumber > 0 &&
                a.track.trackNumber != b.track.trackNumber) {
                return a.track.trackNumber < b.track.trackNumber;
            }
            return collator.compare(a.name, b.name) < 0;
        });

        m_entries.append(dirEntries);
        m_entries.append(fileEntries);
    }

    rebuildBreadcrumbs();
    populateView();
    updateNavButtons();
}

void FolderBrowserWidget::rebuildBreadcrumbs() {
    while (QLayoutItem *item = m_breadcrumbLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }

    auto addSegment = [&](const QString &label, const QString &targetPath, bool isCurrent) {
        auto *btn = new QToolButton(m_breadcrumbContainer);
        btn->setText(label);
        btn->setAutoRaise(true);
        btn->setToolTip(targetPath.isEmpty() ? tr("Todas las bibliotecas") : targetPath);
        if (isCurrent) {
            QFont f = btn->font();
            f.setBold(true);
            btn->setFont(f);
        }
        connect(btn, &QToolButton::clicked, this, [this, targetPath]() {
            navigateTo(targetPath, true);
        });
        m_breadcrumbLayout->addWidget(btn);
    };

    auto addArrow = [&]() {
        auto *sep = new QLabel(QStringLiteral("▸"), m_breadcrumbContainer);
        sep->setContentsMargins(1, 0, 1, 0);
        m_breadcrumbLayout->addWidget(sep);
    };

    addSegment(tr("Bibliotecas"), QString(), m_currentPath.isEmpty());

    if (!m_currentPath.isEmpty()) {
        const QString root = owningLibraryRoot(m_currentPath);
        if (!root.isEmpty()) {
            QString rootLabel = QFileInfo(root).fileName();
            if (rootLabel.isEmpty()) rootLabel = root;

            const QString rel = QDir(root).relativeFilePath(m_currentPath);
            const QStringList parts = (rel == QStringLiteral("."))
                                          ? QStringList{}
                                          : rel.split(QLatin1Char('/'), Qt::SkipEmptyParts);

            addArrow();
            addSegment(rootLabel, root, parts.isEmpty());

            QString accum = root;
            for (int i = 0; i < parts.size(); ++i) {
                accum = QDir::cleanPath(QDir(accum).filePath(parts[i]));
                addArrow();
                addSegment(parts[i], accum, i + 1 == parts.size());
            }
        } else {
            addArrow();
            addSegment(m_currentPath, m_currentPath, true);
        }
    }

    m_breadcrumbLayout->addStretch(1);

    // Ensure the breadcrumb bar adapts to the actual styled QToolButton height + frame borders (Dolphin-style)
    int maxBtnH = 0;
    for (int i = 0; i < m_breadcrumbLayout->count(); ++i) {
        if (QWidget *w = m_breadcrumbLayout->itemAt(i)->widget()) {
            maxBtnH = std::max(maxBtnH, w->sizeHint().height());
        }
    }
    if (maxBtnH > 0) {
        const int neededH = maxBtnH + m_breadcrumbScroll->frameWidth() * 2 + 6;
        if (m_breadcrumbScroll->height() < neededH) {
            m_breadcrumbScroll->setFixedHeight(neededH);
        }
    }

    // Auto-scroll breadcrumb bar to the rightmost active folder
    if (auto *hbar = m_breadcrumbScroll->horizontalScrollBar()) {
        hbar->setValue(hbar->maximum());
    }
}

void FolderBrowserWidget::populateView() {
    QList<int> visibleIndices;
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry &e = m_entries[i];
        if (!m_filterText.isEmpty()) {
            const bool matchName = e.name.contains(m_filterText, Qt::CaseInsensitive);
            const bool matchTitle = !e.isDir && e.track.title.contains(m_filterText, Qt::CaseInsensitive);
            const bool matchArtist = !e.isDir && e.track.artist.contains(m_filterText, Qt::CaseInsensitive);
            const bool matchAlbum = !e.isDir && e.track.album.contains(m_filterText, Qt::CaseInsensitive);
            if (!matchName && !matchTitle && !matchArtist && !matchAlbum) {
                continue;
            }
        }
        visibleIndices.append(i);
    }

    if (m_viewMode == ViewMode::Details) {
        m_tableView->blockSignals(true);
        m_tableView->setSortingEnabled(false);
        m_tableView->setRowCount(static_cast<int>(visibleIndices.size()));

        for (int r = 0; r < visibleIndices.size(); ++r) {
            const int entryIdx = visibleIndices[r];
            const Entry &e = m_entries[entryIdx];

            const QString cover = e.isDir ? e.folderCoverPath : e.track.coverPath;
            const QIcon icon = makeEntryIcon(cover, e.isDir, e.isOffline, QSize(24, 24));

            QString displayName = e.name;
            if (e.isLibraryRoot && e.isOffline) {
                displayName += tr("  [Sin acceso]");
            } else if (e.isLibraryRoot && e.hasPortableDb) {
                displayName += tr("  [BD portable]");
            }

            auto *nameItem = new FolderSortItem(displayName, e.isDir);
            nameItem->setIcon(icon);
            nameItem->setData(Qt::UserRole, entryIdx);
            nameItem->setToolTip(e.path);

            const QString typeStr = e.isDir
                                        ? (e.isLibraryRoot ? tr("Biblioteca") : tr("Carpeta"))
                                        : e.track.formatBadge();
            auto *typeItem = new FolderSortItem(typeStr, e.isDir);
            typeItem->setToolTip(typeStr);

            const QString artistStr = e.isDir ? QString() : e.track.displayArtist();
            auto *artistItem = new FolderSortItem(artistStr, e.isDir);
            artistItem->setToolTip(artistStr);

            const QString albumStr = e.isDir ? QString() : e.track.displayAlbum();
            auto *albumItem = new FolderSortItem(albumStr, e.isDir);
            albumItem->setToolTip(albumStr);

            const QString durStr = e.isDir ? QString() : e.track.formattedDuration();
            auto *durItem = new FolderSortItem(durStr, e.isDir, e.isDir ? 0 : e.track.durationMs);
            durItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            durItem->setToolTip(durStr);

            const QString sizeStr = e.isDir ? QString() : formatFileSize(e.sizeBytes);
            auto *sizeItem = new FolderSortItem(sizeStr, e.isDir, e.isDir ? 0 : e.sizeBytes);
            sizeItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            sizeItem->setToolTip(sizeStr);

            m_tableView->setItem(r, kColName, nameItem);
            m_tableView->setItem(r, kColType, typeItem);
            m_tableView->setItem(r, kColArtist, artistItem);
            m_tableView->setItem(r, kColAlbum, albumItem);
            m_tableView->setItem(r, kColDuration, durItem);
            m_tableView->setItem(r, kColSize, sizeItem);
        }

        m_tableView->setSortingEnabled(true);
        m_tableView->blockSignals(false);
        m_viewStack->setCurrentWidget(m_tableView);
    } else {
        const bool isCompact = (m_viewMode == ViewMode::Compact);
        m_listView->blockSignals(true);
        m_listView->clear();

        if (isCompact) {
            const QFontMetrics fm(m_listView->font());
            const int cellH = std::max(38, std::max(28, fm.height()) + 14);
            const int cellW = std::max(260, fm.averageCharWidth() * 28 + 44);
            m_listView->setViewMode(QListView::ListMode);
            m_listView->setFlow(QListView::TopToBottom);
            m_listView->setWrapping(true);
            m_listView->setSpacing(4);
            m_listView->setIconSize(QSize(28, 28));
            m_listView->setGridSize(QSize(cellW, cellH));
        } else {
            const QFontMetrics fm(m_listView->font());
            const int cellW = std::max(122, fm.averageCharWidth() * 14 + 16);
            const int cellH = 64 + fm.lineSpacing() * 2 + 24;
            m_listView->setViewMode(QListView::IconMode);
            m_listView->setFlow(QListView::LeftToRight);
            m_listView->setWrapping(true);
            m_listView->setSpacing(6);
            m_listView->setIconSize(QSize(64, 64));
            m_listView->setGridSize(QSize(cellW, cellH));
        }

        const QSize iconSz = isCompact ? QSize(28, 28) : QSize(64, 64);
        for (int entryIdx : visibleIndices) {
            const Entry &e = m_entries[entryIdx];
            const QString cover = e.isDir ? e.folderCoverPath : e.track.coverPath;
            const QIcon icon = makeEntryIcon(cover, e.isDir, e.isOffline, iconSz);

            QString label = e.name;
            QString tip = e.path;
            if (e.isLibraryRoot) {
                if (e.isOffline) {
                    label += isCompact ? tr("  [Sin acceso]") : tr("\n[Sin acceso]");
                    tip += tr("\nSin acceso temporalmente (datos conservados)");
                } else if (e.hasPortableDb) {
                    tip += tr("\nBase de datos portable activa");
                }
            } else if (!e.isDir) {
                tip = QStringLiteral("%1\n%2 — %3\n%4 • %5")
                          .arg(e.name, e.track.displayArtist(), e.track.displayAlbum(),
                               e.track.formattedDuration(), formatFileSize(e.sizeBytes));
            }

            auto *item = new QListWidgetItem(icon, label, m_listView);
            item->setData(Qt::UserRole, entryIdx);
            item->setToolTip(tip);
        }

        m_listView->blockSignals(false);
        m_viewStack->setCurrentWidget(m_listView);
    }

    updateStatusLabel();
}

void FolderBrowserWidget::updateNavButtons() {
    m_backBtn->setEnabled(!m_backHistory.isEmpty());
    m_forwardBtn->setEnabled(!m_forwardHistory.isEmpty());
    m_upBtn->setEnabled(!m_currentPath.isEmpty());
    m_openExternalBtn->setEnabled(!m_currentPath.isEmpty());
}

void FolderBrowserWidget::updateStatusLabel() {
    int dirCount = 0;
    int fileCount = 0;
    for (const auto &e : m_entries) {
        if (e.isDir) ++dirCount;
        else ++fileCount;
    }

    const int selCount = static_cast<int>(selectedEntries().size());
    QString text;
    if (m_currentPath.isEmpty()) {
        text = tr("%1 carpeta(s) de biblioteca registradas").arg(dirCount);
    } else {
        text = tr("%1 carpeta(s), %2 archivo(s) de audio").arg(dirCount).arg(fileCount);
    }
    if (selCount > 0) {
        text += tr(" • %1 seleccionado(s)").arg(selCount);
    }
    m_statusLabel->setText(text);
}

QList<FolderBrowserWidget::Entry> FolderBrowserWidget::selectedEntries() const {
    QList<Entry> out;
    if (m_viewMode == ViewMode::Details) {
        const auto rows = m_tableView->selectionModel()->selectedRows();
        for (const QModelIndex &idx : rows) {
            if (auto *it = m_tableView->item(idx.row(), kColName)) {
                const int eIdx = it->data(Qt::UserRole).toInt();
                if (eIdx >= 0 && eIdx < m_entries.size()) {
                    out.append(m_entries[eIdx]);
                }
            }
        }
    } else {
        for (QListWidgetItem *it : m_listView->selectedItems()) {
            const int eIdx = it->data(Qt::UserRole).toInt();
            if (eIdx >= 0 && eIdx < m_entries.size()) {
                out.append(m_entries[eIdx]);
            }
        }
    }
    return out;
}

Track FolderBrowserWidget::resolveTrack(const QString &filePath) const {
    const QString clean = QDir::cleanPath(filePath);
    if (m_db && m_db->isOpen()) {
        if (auto existing = m_db->trackByPath(clean)) {
            return *existing;
        }
    }
    return MetadataReader::readTrack(clean);
}

QList<Track> FolderBrowserWidget::collectTracksFromPaths(const QStringList &paths, bool recursive) const {
    QStringList audioFiles;
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);

    for (const QString &p : paths) {
        const QFileInfo fi(p);
        if (!fi.exists()) continue;
        if (fi.isDir()) {
            QStringList dirAudio;
            QDirIterator it(fi.absoluteFilePath(),
                            QDir::Files | QDir::Readable,
                            recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
            while (it.hasNext()) {
                const QString fp = QDir::cleanPath(QFileInfo(it.next()).absoluteFilePath());
                if (isSupportedAudioFile(fp)) {
                    dirAudio.append(fp);
                }
            }
            std::sort(dirAudio.begin(), dirAudio.end(), [&](const QString &a, const QString &b) {
                return collator.compare(a, b) < 0;
            });
            audioFiles.append(dirAudio);
        } else if (isSupportedAudioFile(fi.absoluteFilePath())) {
            audioFiles.append(QDir::cleanPath(fi.absoluteFilePath()));
        }
    }

    QList<Track> out;
    out.reserve(audioFiles.size());
    for (const QString &fp : audioFiles) {
        out.append(resolveTrack(fp));
    }
    return out;
}

QList<Track> FolderBrowserWidget::collectTracksInCurrentFolder() const {
    if (m_currentPath.isEmpty()) {
        return {};
    }
    QList<Track> direct;
    for (const auto &e : m_entries) {
        if (!e.isDir) {
            direct.append(resolveTrack(e.path));
        }
    }
    if (!direct.isEmpty()) {
        return direct;
    }
    return collectTracksFromPaths({m_currentPath}, true);
}

void FolderBrowserWidget::onListItemActivated(QListWidgetItem *item) {
    if (!item) return;
    const int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= m_entries.size()) return;
    const Entry &e = m_entries[idx];

    if (e.isDir) {
        if (e.isOffline) {
            emit statusMessageRequested(tr("Carpeta sin acceso temporalmente: %1").arg(e.path));
            return;
        }
        navigateTo(e.path, true);
    } else {
        QList<Track> folderTracks;
        int startIdx = 0;
        for (const auto &ent : m_entries) {
            if (!ent.isDir) {
                if (ent.path == e.path) {
                    startIdx = static_cast<int>(folderTracks.size());
                }
                folderTracks.append(resolveTrack(ent.path));
            }
        }
        if (!folderTracks.isEmpty()) {
            emit playTracksRequested(folderTracks, startIdx);
        }
    }
}

void FolderBrowserWidget::onTableCellActivated(int row, int) {
    auto *item = m_tableView->item(row, kColName);
    if (!item) return;
    const int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= m_entries.size()) return;
    const Entry &e = m_entries[idx];

    if (e.isDir) {
        if (e.isOffline) {
            emit statusMessageRequested(tr("Carpeta sin acceso temporalmente: %1").arg(e.path));
            return;
        }
        navigateTo(e.path, true);
    } else {
        QList<Track> folderTracks;
        int startIdx = 0;
        for (int r = 0; r < m_tableView->rowCount(); ++r) {
            if (auto *it = m_tableView->item(r, kColName)) {
                const int eIdx = it->data(Qt::UserRole).toInt();
                if (eIdx >= 0 && eIdx < m_entries.size() && !m_entries[eIdx].isDir) {
                    if (m_entries[eIdx].path == e.path) {
                        startIdx = static_cast<int>(folderTracks.size());
                    }
                    folderTracks.append(resolveTrack(m_entries[eIdx].path));
                }
            }
        }
        if (!folderTracks.isEmpty()) {
            emit playTracksRequested(folderTracks, startIdx);
        }
    }
}

void FolderBrowserWidget::onSelectionChanged() {
    updateStatusLabel();
}

void FolderBrowserWidget::playCurrentOrSelection() {
    const auto sel = selectedEntries();
    if (!sel.isEmpty()) {
        QStringList paths;
        for (const auto &e : sel) {
            if (!e.isOffline) paths.append(e.path);
        }
        const auto tracks = collectTracksFromPaths(paths, true);
        if (!tracks.isEmpty()) {
            emit playTracksRequested(tracks, 0);
            return;
        }
    }

    const auto tracks = collectTracksInCurrentFolder();
    if (!tracks.isEmpty()) {
        emit playTracksRequested(tracks, 0);
    } else {
        emit statusMessageRequested(tr("No hay archivos de audio en esta carpeta."));
    }
}

void FolderBrowserWidget::editMetadataCurrentOrSelection() {
    const auto sel = selectedEntries();
    QList<Track> tracks;

    if (!sel.isEmpty()) {
        QStringList paths;
        for (const auto &e : sel) {
            if (!e.isOffline) paths.append(e.path);
        }
        tracks = collectTracksFromPaths(paths, true);
    } else {
        tracks = collectTracksInCurrentFolder();
    }

    if (tracks.isEmpty()) {
        emit statusMessageRequested(tr("No se encontraron archivos de audio para editar metadatos."));
        return;
    }

    emit editMetadataRequested(tracks);
}

void FolderBrowserWidget::createNewSubfolder() {
    if (m_currentPath.isEmpty()) return;
    bool ok = false;
    const QString name = QInputDialog::getText(
        this,
        tr("Nueva carpeta"),
        tr("Nombre de la nueva carpeta:"),
        QLineEdit::Normal,
        QString(),
        &ok).trimmed();
    if (!ok || name.isEmpty()) return;

    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))) {
        QMessageBox::warning(this, tr("Nombre no válido"),
                             tr("El nombre de la carpeta no puede contener barras."));
        return;
    }

    QDir dir(m_currentPath);
    if (!dir.mkdir(name)) {
        QMessageBox::warning(this, tr("Error"),
                             tr("No se pudo crear la carpeta «%1».").arg(name));
        return;
    }
    refresh();
}

void FolderBrowserWidget::renameSelectedItem() {
    const auto sel = selectedEntries();
    if (sel.size() != 1) return;

    const Entry &e = sel.first();
    if (e.isLibraryRoot) {
        emit statusMessageRequested(tr("No se puede renombrar la carpeta raíz de la biblioteca desde aquí."));
        return;
    }
    if (e.isOffline) return;

    bool ok = false;
    const QString newName = QInputDialog::getText(
        this,
        e.isDir ? tr("Renombrar carpeta") : tr("Renombrar archivo"),
        tr("Nuevo nombre:"),
        QLineEdit::Normal,
        e.name,
        &ok).trimmed();
    if (!ok || newName.isEmpty() || newName == e.name) return;

    if (newName.contains(QLatin1Char('/')) || newName.contains(QLatin1Char('\\'))) {
        QMessageBox::warning(this, tr("Nombre no válido"),
                             tr("El nombre no puede contener barras."));
        return;
    }

    const QDir parentDir = QFileInfo(e.path).absoluteDir();
    const QString newPath = QDir::cleanPath(parentDir.filePath(newName));
    if (QFileInfo::exists(newPath)) {
        QMessageBox::warning(this, tr("Error"),
                             tr("Ya existe un elemento llamado «%1».").arg(newName));
        return;
    }

    if (m_beforeRenameCb) {
        m_beforeRenameCb(e.path);
    }

    bool renamed = false;
    if (e.isDir) {
        renamed = QDir().rename(e.path, newPath);
    } else {
        renamed = QFile::rename(e.path, newPath);
    }

    if (m_afterRenameCb) {
        m_afterRenameCb(e.path, newPath, renamed);
    }

    if (!renamed) {
        QMessageBox::warning(this, tr("Error al renombrar"),
                             tr("No se pudo renombrar «%1».").arg(e.name));
        return;
    }

    emit pathRenamed(e.path, newPath);
    refresh();
}

void FolderBrowserWidget::openCurrentInSystemFileManager() {
    if (m_currentPath.isEmpty()) return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_currentPath));
}

void FolderBrowserWidget::showContextMenu(const QPoint &pos) {
    QWidget *vp = (m_viewMode == ViewMode::Details) ? m_tableView->viewport() : m_listView->viewport();
    const auto sel = selectedEntries();

    QMenu menu(this);

    if (sel.isEmpty()) {
        if (!m_currentPath.isEmpty()) {
            menu.addAction(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                           tr("Reproducir toda esta carpeta"),
                           this, &FolderBrowserWidget::playCurrentOrSelection);
            menu.addAction(themeIcon(QStringLiteral("document-edit")),
                           tr("Editar metadatos de esta carpeta (álbum)..."),
                           this, &FolderBrowserWidget::editMetadataCurrentOrSelection);
            menu.addSeparator();
            menu.addAction(themeIcon(QStringLiteral("folder-new"), QStyle::SP_DirOpenIcon),
                           tr("Nueva carpeta..."),
                           this, &FolderBrowserWidget::createNewSubfolder);
            menu.addAction(themeIcon(QStringLiteral("system-file-manager"), QStyle::SP_DirOpenIcon),
                           tr("Abrir en el gestor de archivos del sistema"),
                           this, &FolderBrowserWidget::openCurrentInSystemFileManager);
            menu.addSeparator();
        }
        menu.addAction(themeIcon(QStringLiteral("view-refresh"), QStyle::SP_BrowserReload),
                       tr("Actualizar"), this, &FolderBrowserWidget::refresh);
        menu.exec(vp->mapToGlobal(pos));
        return;
    }

    const bool single = (sel.size() == 1);
    const bool allDirs = std::all_of(sel.cbegin(), sel.cend(), [](const Entry &e) { return e.isDir; });
    const bool allFiles = std::all_of(sel.cbegin(), sel.cend(), [](const Entry &e) { return !e.isDir; });

    if (single && sel.first().isDir && !sel.first().isOffline) {
        menu.addAction(themeIcon(QStringLiteral("folder-open"), QStyle::SP_DirOpenIcon),
                       tr("Abrir carpeta"), this, [this, p = sel.first().path]() {
            navigateTo(p, true);
        });
    }

    menu.addAction(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay),
                   allDirs ? tr("Reproducir carpeta") : tr("Reproducir ahora"),
                   this, &FolderBrowserWidget::playCurrentOrSelection);

    if (allFiles) {
        menu.addAction(tr("Reproducir a continuación"), this, [this, sel]() {
            for (int i = static_cast<int>(sel.size()) - 1; i >= 0; --i) {
                emit enqueueNextRequested(resolveTrack(sel[i].path));
            }
        });
    }

    menu.addAction(tr("Añadir a la cola"), this, [this, sel]() {
        QStringList paths;
        for (const auto &e : sel) {
            if (!e.isOffline) paths.append(e.path);
        }
        const auto tracks = collectTracksFromPaths(paths, true);
        if (!tracks.isEmpty()) {
            emit enqueueTracksRequested(tracks);
        }
    });

    menu.addSeparator();

    const QString editLabel = allDirs
                                  ? tr("Editar metadatos del álbum / carpeta...")
                                  : (single ? tr("Editar metadatos...")
                                            : tr("Editar metadatos (%1 seleccionados)...").arg(sel.size()));
    menu.addAction(themeIcon(QStringLiteral("document-edit")), editLabel,
                   this, &FolderBrowserWidget::editMetadataCurrentOrSelection);

    if (single && !sel.first().isLibraryRoot && !sel.first().isOffline) {
        menu.addAction(themeIcon(QStringLiteral("edit-rename")),
                       tr("Renombrar... (F2)"),
                       this, &FolderBrowserWidget::renameSelectedItem);
    }

    menu.addSeparator();

    if (!sel.first().isOffline) {
        const QString targetDir = sel.first().isDir ? sel.first().path : QFileInfo(sel.first().path).absolutePath();
        menu.addAction(themeIcon(QStringLiteral("system-file-manager"), QStyle::SP_DirOpenIcon),
                       tr("Abrir en el gestor de archivos del sistema"), this, [targetDir]() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(targetDir));
        });
    }

    menu.exec(vp->mapToGlobal(pos));
}

void FolderBrowserWidget::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::BackButton) {
        goBack();
        event->accept();
        return;
    }
    if (event->button() == Qt::ForwardButton) {
        goForward();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void FolderBrowserWidget::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Backspace ||
        (event->key() == Qt::Key_Up && (event->modifiers() & Qt::AltModifier))) {
        goUp();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Left && (event->modifiers() & Qt::AltModifier)) {
        goBack();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Right && (event->modifiers() & Qt::AltModifier)) {
        goForward();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F2) {
        renameSelectedItem();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F5) {
        refresh();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void FolderBrowserWidget::refreshThemeIcons() {
    const QPalette pal = palette();
    if (m_backBtn) m_backBtn->setIcon(themeIcon(QStringLiteral("go-previous"), QStyle::SP_ArrowBack, &pal));
    if (m_forwardBtn) m_forwardBtn->setIcon(themeIcon(QStringLiteral("go-next"), QStyle::SP_ArrowForward, &pal));
    if (m_upBtn) m_upBtn->setIcon(themeIcon(QStringLiteral("go-up"), QStyle::SP_ArrowUp, &pal));
    if (m_homeBtn) m_homeBtn->setIcon(themeIcon(QStringLiteral("go-home"), QStyle::SP_DirHomeIcon, &pal));
    if (m_iconsBtn) m_iconsBtn->setIcon(themeIcon(QStringLiteral("view-list-icons"), QStyle::SP_FileDialogListView, &pal));
    if (m_compactBtn) m_compactBtn->setIcon(themeIcon(QStringLiteral("view-list-text"), QStyle::SP_FileDialogListView, &pal));
    if (m_detailsBtn) m_detailsBtn->setIcon(themeIcon(QStringLiteral("view-list-details"), QStyle::SP_FileDialogListView, &pal));
    if (m_playBtn) m_playBtn->setIcon(themeIcon(QStringLiteral("media-playback-start"), QStyle::SP_MediaPlay, &pal));
    if (m_editTagsBtn) m_editTagsBtn->setIcon(themeIcon(QStringLiteral("document-edit"), QStyle::SP_FileDialogDetailedView, &pal));
    if (m_refreshBtn) m_refreshBtn->setIcon(themeIcon(QStringLiteral("view-refresh"), QStyle::SP_BrowserReload, &pal));
    if (m_openExternalBtn) m_openExternalBtn->setIcon(themeIcon(QStringLiteral("system-file-manager"), QStyle::SP_DirOpenIcon, &pal));
}

void FolderBrowserWidget::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange ||
        event->type() == QEvent::StyleChange ||
        event->type() == QEvent::PaletteChange) {
        updateMetricsFromFont();
        refreshThemeIcons();
        populateView();
    }
}

} // namespace music
