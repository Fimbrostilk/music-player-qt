#include "ui/LyricsWidget.h"

#include "core/LyricsParser.h"
#include "ui/MarqueeLabel.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace music {

LyricsWidget::LyricsWidget(QWidget *parent)
    : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(6);

    auto *topRow = new QHBoxLayout();
    m_headerLabel = new MarqueeLabel(QStringLiteral("Letras"), this);
    {
        QFont f = m_headerLabel->font();
        f.setBold(true);
        m_headerLabel->setFont(f);
    }
    m_loadBtn = new QPushButton(QStringLiteral("Cargar .lrc..."), this);
    connect(m_loadBtn, &QPushButton::clicked, this, &LyricsWidget::loadCustomLrcRequested);
    topRow->addWidget(m_headerLabel, 1);
    topRow->addWidget(m_loadBtn);
    layout->addLayout(topRow);

    m_stack = new QStackedWidget(this);

    // Page 0: Empty state
    m_emptyLabel = new QLabel(
        QStringLiteral("No se encontraron letras para esta canción.\n\n"
                       "Coloca un archivo .lrc o .txt con el mismo nombre\n"
                       "junto al archivo de audio, o pulsa «Cargar .lrc...»."),
        m_stack);
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setWordWrap(true);
    m_stack->addWidget(m_emptyLabel);

    // Page 1: Synced LRC list
    m_syncedList = new QListWidget(m_stack);
    m_syncedList->setWordWrap(true);
    m_syncedList->setFrameShape(QFrame::NoFrame);
    m_syncedList->setSelectionMode(QAbstractItemView::NoSelection);
    m_syncedList->setFocusPolicy(Qt::NoFocus);
    m_syncedList->setSpacing(4);
    connect(m_syncedList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (!item) return;
        const qint64 ts = item->data(Qt::UserRole).toLongLong();
        emit seekRequested(ts);
    });
    m_stack->addWidget(m_syncedList);

    // Page 2: Unsynced plain text
    m_plainView = new QPlainTextEdit(m_stack);
    m_plainView->setReadOnly(true);
    m_plainView->setFrameShape(QFrame::NoFrame);
    m_stack->addWidget(m_plainView);

    layout->addWidget(m_stack, 1);
    m_stack->setCurrentIndex(0);
}

void LyricsWidget::setLyrics(const LyricsData &data, const QString &trackTitle) {
    m_data = data;
    m_activeIndex = -1;
    m_syncedList->clear();
    m_plainView->clear();

    if (!trackTitle.isEmpty()) {
        m_headerLabel->setText(QStringLiteral("Letras — %1").arg(trackTitle));
    } else {
        m_headerLabel->setText(QStringLiteral("Letras"));
    }

    if (data.isEmpty()) {
        m_stack->setCurrentIndex(0);
        return;
    }

    if (data.isSynced) {
        for (const auto &line : data.lines) {
            auto *item = new QListWidgetItem(
                line.text.isEmpty() ? QStringLiteral("♪") : line.text, m_syncedList);
            item->setTextAlignment(Qt::AlignCenter);
            item->setData(Qt::UserRole, line.timeMs);
            item->setToolTip(QStringLiteral("Saltar a %1").arg(formatDurationMs(line.timeMs)));
        }
        m_stack->setCurrentIndex(1);
    } else {
        m_plainView->setPlainText(data.plainText);
        m_stack->setCurrentIndex(2);
    }
}

void LyricsWidget::updatePosition(qint64 positionMs) {
    if (!m_data.isSynced || m_data.lines.isEmpty()) {
        return;
    }

    const int newIdx = LyricsParser::activeLineIndex(m_data.lines, positionMs);
    if (newIdx == m_activeIndex) {
        return;
    }

    const QColor normalColor = palette().color(QPalette::Text);
    const QColor activeColor = palette().color(QPalette::Highlight);
    QFont normalFont = font();
    QFont activeFont = font();
    activeFont.setBold(true);
    activeFont.setPointSize(activeFont.pointSize() + 2);

    if (m_activeIndex >= 0 && m_activeIndex < m_syncedList->count()) {
        auto *prev = m_syncedList->item(m_activeIndex);
        prev->setFont(normalFont);
        prev->setForeground(normalColor);
    }

    m_activeIndex = newIdx;

    if (m_activeIndex >= 0 && m_activeIndex < m_syncedList->count()) {
        auto *cur = m_syncedList->item(m_activeIndex);
        cur->setFont(activeFont);
        cur->setForeground(activeColor);
        m_syncedList->scrollToItem(cur, QAbstractItemView::PositionAtCenter);
    }
}

void LyricsWidget::setScrollBarsHidden(bool hidden) {
    const auto policy = hidden ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded;
    m_syncedList->setVerticalScrollBarPolicy(policy);
    m_syncedList->setHorizontalScrollBarPolicy(policy);
    m_plainView->setVerticalScrollBarPolicy(policy);
    m_plainView->setHorizontalScrollBarPolicy(policy);
}

void LyricsWidget::clear() {
    m_data = {};
    m_activeIndex = -1;
    m_syncedList->clear();
    m_plainView->clear();
    m_headerLabel->setText(QStringLiteral("Letras"));
    m_stack->setCurrentIndex(0);
}

} // namespace music
