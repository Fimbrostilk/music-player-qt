#pragma once

#include "models/Track.h"

#include <QDialog>
#include <QList>
#include <QString>
#include <functional>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QSpinBox;

namespace music {

// Native Qt6 metadata editor supporting both single-file editing and multi-file / album batch editing.
class MetadataEditorDialog : public QDialog {
    Q_OBJECT

public:
    explicit MetadataEditorDialog(const QList<Track> &tracks,
                                  bool hideScrollBars = false,
                                  QWidget *parent = nullptr);

    const QList<Track> &updatedTracks() const { return m_updatedTracks; }
    void setBeforeSaveCallback(std::function<void()> cb) { m_beforeSaveCb = std::move(cb); }
    void setAfterSaveCallback(std::function<void()> cb) { m_afterSaveCb = std::move(cb); }

private slots:
    void chooseCoverImage();
    void clearEmbeddedCover();
    void saveAndAccept();

private:
    void updateCoverPreview(const QString &imagePath);

    QList<Track> m_tracks;
    QList<Track> m_updatedTracks;
    bool m_batchMode = false;
    std::function<void()> m_beforeSaveCb;
    std::function<void()> m_afterSaveCb;

    // Cover state
    QString m_initialCoverPath;
    QString m_replaceCoverPath;
    bool m_removeCover = false;
    QLabel *m_coverPreview = nullptr;
    QLabel *m_coverStatusLbl = nullptr;

    // Editable fields
    QLineEdit *m_titleEdit = nullptr;
    QLineEdit *m_artistEdit = nullptr;
    QLineEdit *m_albumEdit = nullptr;
    QLineEdit *m_albumArtistEdit = nullptr;
    QLineEdit *m_genreEdit = nullptr;
    QSpinBox *m_yearSpin = nullptr;
    QSpinBox *m_trackNumSpin = nullptr;

    // Batch-mode apply checkboxes
    QCheckBox *m_chkTitle = nullptr;
    QCheckBox *m_chkArtist = nullptr;
    QCheckBox *m_chkAlbum = nullptr;
    QCheckBox *m_chkAlbumArtist = nullptr;
    QCheckBox *m_chkGenre = nullptr;
    QCheckBox *m_chkYear = nullptr;
    QCheckBox *m_chkTrackNum = nullptr;
    QCheckBox *m_chkAutoNumber = nullptr;
};

} // namespace music
