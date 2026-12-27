#pragma once

#include "models/Track.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <functional>

class QHBoxLayout;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QTableWidget;
class QToolButton;

namespace music {

class LibraryDatabase;

// Dolphin-inspired folder browser for navigating registered library directories,
// playing folders/tracks, renaming files/folders, and launching single or album-level metadata editing.
class FolderBrowserWidget : public QWidget {
    Q_OBJECT

public:
    enum class ViewMode {
        Icons = 0,
        Compact = 1,
        Details = 2
    };

    explicit FolderBrowserWidget(LibraryDatabase *db, QWidget *parent = nullptr);

    ViewMode viewMode() const { return m_viewMode; }
    void setViewMode(ViewMode mode);
    QString currentPath() const { return m_currentPath; }

    void setFilterText(const QString &filter);
    void setScrollBarsHidden(bool hidden);
    void openInitialView();
    void navigateTo(const QString &path, bool recordHistory = true);
    void refresh();

    void setBeforePathRenameCallback(std::function<void(const QString &)> cb) { m_beforeRenameCb = std::move(cb); }
    void setAfterPathRenameCallback(std::function<void(const QString &, const QString &, bool)> cb) { m_afterRenameCb = std::move(cb); }

    QList<Track> collectTracksInCurrentFolder() const;

signals:
    void playTracksRequested(const QList<music::Track> &tracks, int startIndex);
    void enqueueTracksRequested(const QList<music::Track> &tracks);
    void enqueueNextRequested(const music::Track &track);
    void editMetadataRequested(const QList<music::Track> &tracks);
    void pathRenamed(const QString &oldPath, const QString &newPath);
    void viewModeChanged(int mode);
    void statusMessageRequested(const QString &message);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;

private slots:
    void goBack();
    void goForward();
    void goUp();
    void goHome();
    void onListItemActivated(QListWidgetItem *item);
    void onTableCellActivated(int row, int col);
    void showContextMenu(const QPoint &pos);
    void onSelectionChanged();
    void playCurrentOrSelection();
    void editMetadataCurrentOrSelection();
    void createNewSubfolder();
    void renameSelectedItem();
    void openCurrentInSystemFileManager();

private:
    struct Entry {
        QString name;
        QString path;
        bool isDir = false;
        bool isLibraryRoot = false;
        bool isOffline = false;
        bool hasPortableDb = false;
        qint64 sizeBytes = 0;
        Track track; // Populated for audio files
        QString folderCoverPath;
    };

    void rebuildBreadcrumbs();
    void populateView();
    void updateMetricsFromFont();
    void refreshThemeIcons();
    void updateNavButtons();
    void updateStatusLabel();
    QList<Entry> selectedEntries() const;
    QList<Track> collectTracksFromPaths(const QStringList &paths, bool recursive) const;
    Track resolveTrack(const QString &filePath) const;
    QString findFolderThumbnail(const QString &dirPath, const QHash<QString, QString> &dirCoverIndex) const;
    QString owningLibraryRoot(const QString &path) const;

    LibraryDatabase *m_db = nullptr;
    std::function<void(const QString &)> m_beforeRenameCb;
    std::function<void(const QString &, const QString &, bool)> m_afterRenameCb;

    ViewMode m_viewMode = ViewMode::Icons;
    QString m_currentPath; // Empty string = "Bibliotecas" root overview
    QString m_filterText;
    bool m_initialized = false;
    bool m_hideScrollBars = false;

    QStringList m_backHistory;
    QStringList m_forwardHistory;
    QList<Entry> m_entries;

    // Toolbar & breadcrumbs
    QToolButton *m_backBtn = nullptr;
    QToolButton *m_forwardBtn = nullptr;
    QToolButton *m_upBtn = nullptr;
    QToolButton *m_homeBtn = nullptr;
    QScrollArea *m_breadcrumbScroll = nullptr;
    QWidget *m_breadcrumbContainer = nullptr;
    QHBoxLayout *m_breadcrumbLayout = nullptr;

    QToolButton *m_iconsBtn = nullptr;
    QToolButton *m_compactBtn = nullptr;
    QToolButton *m_detailsBtn = nullptr;
    QToolButton *m_playBtn = nullptr;
    QToolButton *m_editTagsBtn = nullptr;
    QToolButton *m_refreshBtn = nullptr;
    QToolButton *m_openExternalBtn = nullptr;

    // Content views & status footer
    QStackedWidget *m_viewStack = nullptr;
    QListWidget *m_listView = nullptr;
    QTableWidget *m_tableView = nullptr;
    QLabel *m_statusLabel = nullptr;
};

} // namespace music
