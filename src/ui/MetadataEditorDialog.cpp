#include "ui/MetadataEditorDialog.h"

#include "core/MetadataReader.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>
#include <optional>

namespace music {

namespace {

template <typename Getter>
std::optional<QString> commonStringValue(const QList<Track> &tracks, Getter getter) {
    if (tracks.isEmpty()) return std::nullopt;
    const QString first = getter(tracks.first());
    for (int i = 1; i < tracks.size(); ++i) {
        if (getter(tracks[i]) != first) {
            return std::nullopt;
        }
    }
    return first;
}

template <typename Getter>
std::optional<int> commonIntValue(const QList<Track> &tracks, Getter getter) {
    if (tracks.isEmpty()) return std::nullopt;
    const int first = getter(tracks.first());
    for (int i = 1; i < tracks.size(); ++i) {
        if (getter(tracks[i]) != first) {
            return std::nullopt;
        }
    }
    return first;
}

} // namespace

MetadataEditorDialog::MetadataEditorDialog(const QList<Track> &tracks,
                                           bool hideScrollBars,
                                           QWidget *parent)
    : QDialog(parent)
    , m_tracks(tracks)
    , m_batchMode(tracks.size() > 1) {
    setWindowTitle(m_batchMode
                       ? QStringLiteral("Editar metadatos (%1 pistas)").arg(tracks.size())
                       : QStringLiteral("Editar metadatos"));
    setMinimumWidth(620);

    // Find initial cover to preview
    for (const auto &t : m_tracks) {
        if (!t.coverPath.isEmpty() && QFileInfo::exists(t.coverPath)) {
            m_initialCoverPath = t.coverPath;
            break;
        }
    }

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setSpacing(8);

    // Scrollable main content so the dialog always fits on compact screens
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(hideScrollBars ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);

    auto *content = new QWidget(scroll);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(2, 2, 6, 2);
    contentLayout->setSpacing(10);

    // Header: file summary or batch file list
    if (!m_batchMode && !m_tracks.isEmpty()) {
        const Track &t = m_tracks.first();
        auto *infoLbl = new QLabel(
            QStringLiteral("<b>%1</b><br><span style='font-size:small;'>%2 • %3</span>")
                .arg(QFileInfo(t.filePath).fileName().toHtmlEscaped(),
                     t.filePath.toHtmlEscaped(),
                     t.formatBadge().toHtmlEscaped()),
            content);
        infoLbl->setWordWrap(true);
        infoLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
        contentLayout->addWidget(infoLbl);
    } else if (m_batchMode) {
        auto *batchLbl = new QLabel(
            QStringLiteral("<b>Edición por lotes (%1 pistas)</b> — Marca únicamente los campos que desees modificar. "
                           "Los campos sin marcar conservarán el valor individual de cada archivo.")
                .arg(m_tracks.size()),
            content);
        batchLbl->setWordWrap(true);
        contentLayout->addWidget(batchLbl);

        auto *fileList = new QListWidget(content);
        fileList->setMaximumHeight(96);
        fileList->setSelectionMode(QAbstractItemView::NoSelection);
        if (hideScrollBars) {
            fileList->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            fileList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        }
        for (int i = 0; i < m_tracks.size(); ++i) {
            const Track &t = m_tracks[i];
            const QString fname = QFileInfo(t.filePath).fileName();
            auto *item = new QListWidgetItem(
                QStringLiteral("%1. %2  —  %3").arg(i + 1).arg(fname, t.displayTitle()),
                fileList);
            item->setToolTip(t.filePath);
        }
        contentLayout->addWidget(fileList);
    }

    // Cover art & metadata form side-by-side
    auto *bodyRow = new QHBoxLayout();
    bodyRow->setSpacing(12);

    // Left column: cover art preview & actions
    auto *coverGroup = new QGroupBox(QStringLiteral("Carátula"), content);
    auto *coverLayout = new QVBoxLayout(coverGroup);
    coverLayout->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    coverLayout->setSpacing(6);

    m_coverPreview = new QLabel(coverGroup);
    m_coverPreview->setFixedSize(136, 136);
    m_coverPreview->setAlignment(Qt::AlignCenter);
    m_coverPreview->setFrameShape(QFrame::StyledPanel);
    coverLayout->addWidget(m_coverPreview, 0, Qt::AlignHCenter);

    m_coverStatusLbl = new QLabel(QStringLiteral("Sin cambios"), coverGroup);
    m_coverStatusLbl->setAlignment(Qt::AlignCenter);
    m_coverStatusLbl->setWordWrap(true);
    {
        QFont f = m_coverStatusLbl->font();
        f.setPointSize(std::max(8, f.pointSize() - 1));
        m_coverStatusLbl->setFont(f);
    }
    coverLayout->addWidget(m_coverStatusLbl);

    auto *changeCoverBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("insert-image")),
                                           QStringLiteral("Cambiar carátula..."), coverGroup);
    auto *removeCoverBtn = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")),
                                           QStringLiteral("Quitar incrustada"), coverGroup);
    changeCoverBtn->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
    removeCoverBtn->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
    connect(changeCoverBtn, &QPushButton::clicked, this, &MetadataEditorDialog::chooseCoverImage);
    connect(removeCoverBtn, &QPushButton::clicked, this, &MetadataEditorDialog::clearEmbeddedCover);
    coverLayout->addWidget(changeCoverBtn);
    coverLayout->addWidget(removeCoverBtn);
    coverLayout->addStretch();
    coverGroup->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    coverGroup->setMinimumWidth(180);

    // Right column: tag fields
    auto *tagsGroup = new QGroupBox(QStringLiteral("Etiquetas"), content);
    auto *form = new QFormLayout(tagsGroup);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setVerticalSpacing(8);

    auto makeFieldRow = [&](const QString &label, QWidget *editor, QCheckBox **outCheck) {
        if (m_batchMode) {
            auto *chk = new QCheckBox(label, tagsGroup);
            *outCheck = chk;
            form->addRow(chk, editor);
        } else {
            form->addRow(label + QLatin1Char(':'), editor);
        }
    };

    const QString multiPlaceholder = QStringLiteral("<Varios valores>");

    m_titleEdit = new QLineEdit(tagsGroup);
    m_artistEdit = new QLineEdit(tagsGroup);
    m_albumEdit = new QLineEdit(tagsGroup);
    m_albumArtistEdit = new QLineEdit(tagsGroup);
    m_genreEdit = new QLineEdit(tagsGroup);

    m_yearSpin = new QSpinBox(tagsGroup);
    m_yearSpin->setRange(0, 9999);
    m_yearSpin->setSpecialValueText(QStringLiteral("Sin año"));

    m_trackNumSpin = new QSpinBox(tagsGroup);
    m_trackNumSpin->setRange(0, 9999);
    m_trackNumSpin->setSpecialValueText(QStringLiteral("Sin número"));

    makeFieldRow(QStringLiteral("Título"), m_titleEdit, &m_chkTitle);
    makeFieldRow(QStringLiteral("Artista"), m_artistEdit, &m_chkArtist);
    makeFieldRow(QStringLiteral("Álbum"), m_albumEdit, &m_chkAlbum);
    makeFieldRow(QStringLiteral("Artista del álbum"), m_albumArtistEdit, &m_chkAlbumArtist);
    makeFieldRow(QStringLiteral("Género"), m_genreEdit, &m_chkGenre);
    makeFieldRow(QStringLiteral("Año"), m_yearSpin, &m_chkYear);
    makeFieldRow(QStringLiteral("N.º de pista"), m_trackNumSpin, &m_chkTrackNum);

    if (m_batchMode) {
        m_chkAutoNumber = new QCheckBox(
            QStringLiteral("Autonumerar pistas secuencialmente (1..%1)").arg(m_tracks.size()), tagsGroup);
        form->addRow(QString(), m_chkAutoNumber);

        auto initStringField = [&](QLineEdit *edit, QCheckBox *chk, const std::optional<QString> &common) {
            if (common.has_value()) {
                edit->setText(*common);
            } else {
                edit->setPlaceholderText(multiPlaceholder);
            }
            connect(edit, &QLineEdit::textEdited, this, [chk](const QString &) {
                if (chk) chk->setChecked(true);
            });
        };

        initStringField(m_titleEdit, m_chkTitle, commonStringValue(m_tracks, [](const Track &t) { return t.title; }));
        initStringField(m_artistEdit, m_chkArtist, commonStringValue(m_tracks, [](const Track &t) { return t.artist; }));
        initStringField(m_albumEdit, m_chkAlbum, commonStringValue(m_tracks, [](const Track &t) { return t.album; }));
        initStringField(m_albumArtistEdit, m_chkAlbumArtist, commonStringValue(m_tracks, [](const Track &t) { return t.albumArtist; }));
        initStringField(m_genreEdit, m_chkGenre, commonStringValue(m_tracks, [](const Track &t) { return t.genre; }));

        if (const auto commonYear = commonIntValue(m_tracks, [](const Track &t) { return t.year; })) {
            m_yearSpin->setValue(*commonYear);
        }
        connect(m_yearSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
            if (m_chkYear) m_chkYear->setChecked(true);
        });

        if (const auto commonNum = commonIntValue(m_tracks, [](const Track &t) { return t.trackNumber; })) {
            m_trackNumSpin->setValue(*commonNum);
        }
        connect(m_trackNumSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
            if (m_chkTrackNum && (!m_chkAutoNumber || !m_chkAutoNumber->isChecked())) {
                m_chkTrackNum->setChecked(true);
            }
        });

        connect(m_chkAutoNumber, &QCheckBox::toggled, this, [this](bool checked) {
            m_trackNumSpin->setEnabled(!checked);
            if (m_chkTrackNum) {
                m_chkTrackNum->setEnabled(!checked);
                if (checked) m_chkTrackNum->setChecked(false);
            }
        });
    } else if (!m_tracks.isEmpty()) {
        const Track &t = m_tracks.first();
        m_titleEdit->setText(t.title);
        m_artistEdit->setText(t.artist);
        m_albumEdit->setText(t.album);
        m_albumArtistEdit->setText(t.albumArtist);
        m_genreEdit->setText(t.genre);
        m_yearSpin->setValue(std::max(0, t.year));
        m_trackNumSpin->setValue(std::max(0, t.trackNumber));
    }

    bodyRow->addWidget(coverGroup);
    bodyRow->addWidget(tagsGroup, 1);
    contentLayout->addLayout(bodyRow);
    contentLayout->addStretch();

    scroll->setWidget(content);
    rootLayout->addWidget(scroll, 1);

    auto *btns = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    if (auto *saveBtn = btns->button(QDialogButtonBox::Save)) {
        saveBtn->setText(QStringLiteral("Guardar cambios"));
    }
    if (auto *cancelBtn = btns->button(QDialogButtonBox::Cancel)) {
        cancelBtn->setText(QStringLiteral("Cancelar"));
    }
    connect(btns, &QDialogButtonBox::accepted, this, &MetadataEditorDialog::saveAndAccept);
    connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
    rootLayout->addWidget(btns);

    updateCoverPreview(m_initialCoverPath);

    // Cap vertical height cleanly to available screen height while respecting wide monospace fonts
    const QScreen *scr = parent ? parent->screen() : QGuiApplication::primaryScreen();
    const int availW = scr ? scr->availableGeometry().width() : 1024;
    const int availH = scr ? scr->availableGeometry().height() : 720;
    const int targetW = std::min(std::max(680, sizeHint().width() + 24), std::max(620, availW - 80));
    const int targetH = m_batchMode ? 520 : 420;
    resize(targetW, std::min(targetH, std::max(340, availH - 80)));
    setMaximumHeight(std::max(360, availH - 40));
}

void MetadataEditorDialog::updateCoverPreview(const QString &imagePath) {
    QPixmap pix;
    if (!imagePath.isEmpty() && QFileInfo::exists(imagePath)) {
        pix.load(imagePath);
    }
    if (pix.isNull()) {
        pix = QIcon(QStringLiteral(":/app_icon.svg")).pixmap(QSize(128, 128));
    }
    m_coverPreview->setPixmap(pix.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

void MetadataEditorDialog::chooseCoverImage() {
    QString startDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (!m_tracks.isEmpty()) {
        startDir = QFileInfo(m_tracks.first().filePath).absolutePath();
    }
    const QString file = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Seleccionar imagen de carátula"),
        startDir,
        QStringLiteral("Imágenes (*.jpg *.jpeg *.png *.webp *.bmp);;Todos (*)"));
    if (file.isEmpty()) return;

    m_replaceCoverPath = file;
    m_removeCover = false;
    m_coverStatusLbl->setText(QStringLiteral("Nueva: %1").arg(QFileInfo(file).fileName()));
    updateCoverPreview(file);
}

void MetadataEditorDialog::clearEmbeddedCover() {
    m_replaceCoverPath.clear();
    m_removeCover = true;
    m_coverStatusLbl->setText(QStringLiteral("Se quitará la carátula incrustada"));
    updateCoverPreview(QString());
}

void MetadataEditorDialog::saveAndAccept() {
    if (m_tracks.isEmpty()) {
        reject();
        return;
    }

    MetadataEdit baseEdit;
    if (!m_batchMode || (m_chkTitle && m_chkTitle->isChecked())) {
        baseEdit.title = m_titleEdit->text().trimmed();
    }
    if (!m_batchMode || (m_chkArtist && m_chkArtist->isChecked())) {
        baseEdit.artist = m_artistEdit->text().trimmed();
    }
    if (!m_batchMode || (m_chkAlbum && m_chkAlbum->isChecked())) {
        baseEdit.album = m_albumEdit->text().trimmed();
    }
    if (!m_batchMode || (m_chkAlbumArtist && m_chkAlbumArtist->isChecked())) {
        baseEdit.albumArtist = m_albumArtistEdit->text().trimmed();
    }
    if (!m_batchMode || (m_chkGenre && m_chkGenre->isChecked())) {
        baseEdit.genre = m_genreEdit->text().trimmed();
    }
    if (!m_batchMode || (m_chkYear && m_chkYear->isChecked())) {
        baseEdit.year = m_yearSpin->value();
    }
    const bool autoNumber = m_batchMode && m_chkAutoNumber && m_chkAutoNumber->isChecked();
    if (!autoNumber && (!m_batchMode || (m_chkTrackNum && m_chkTrackNum->isChecked()))) {
        baseEdit.trackNumber = m_trackNumSpin->value();
    }
    baseEdit.replaceCoverPath = m_replaceCoverPath;
    baseEdit.removeCover = m_removeCover;

    const bool anyChange =
        baseEdit.title.has_value() || baseEdit.artist.has_value() || baseEdit.album.has_value() ||
        baseEdit.albumArtist.has_value() || baseEdit.genre.has_value() || baseEdit.year.has_value() ||
        baseEdit.trackNumber.has_value() || autoNumber || !baseEdit.replaceCoverPath.isEmpty() ||
        baseEdit.removeCover;

    if (!anyChange) {
        reject();
        return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    m_updatedTracks.clear();
    QStringList errors;

    for (int i = 0; i < m_tracks.size(); ++i) {
        const Track &orig = m_tracks[i];
        MetadataEdit edit = baseEdit;
        if (autoNumber) {
            edit.trackNumber = i + 1;
        }

        QString err;
        if (MetadataReader::writeTrackMetadata(orig.filePath, edit, &err)) {
            Track refreshed = MetadataReader::readTrack(orig.filePath);
            refreshed.id = orig.id;
            refreshed.favorite = orig.favorite;
            refreshed.playCount = orig.playCount;
            m_updatedTracks.append(refreshed);
        } else {
            errors.append(err.isEmpty() ? orig.filePath : err);
        }
    }

    QApplication::restoreOverrideCursor();

    if (!errors.isEmpty()) {
        const QString preview = errors.mid(0, 6).join(QLatin1Char('\n')) +
                                (errors.size() > 6
                                     ? QStringLiteral("\n... y %1 error(es) más.").arg(errors.size() - 6)
                                     : QString());
        QMessageBox::warning(
            this,
            QStringLiteral("Errores al guardar metadatos"),
            QStringLiteral("Se actualizaron %1 de %2 archivo(s).\n\nNo se pudieron guardar:\n%3")
                .arg(m_updatedTracks.size())
                .arg(m_tracks.size())
                .arg(preview));
    }

    if (!m_updatedTracks.isEmpty()) {
        accept();
    }
}

} // namespace music
