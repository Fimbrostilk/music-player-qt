#pragma once

#include "models/Track.h"

#include <QWidget>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;

namespace music {

class MarqueeLabel;

class LyricsWidget : public QWidget {
    Q_OBJECT

public:
    explicit LyricsWidget(QWidget *parent = nullptr);

    void setLyrics(const LyricsData &data, const QString &trackTitle = QString());
    void updatePosition(qint64 positionMs);
    void setScrollBarsHidden(bool hidden);
    void clear();

signals:
    void seekRequested(qint64 positionMs);
    void loadCustomLrcRequested();

private:
    LyricsData m_data;
    int m_activeIndex = -1;

    MarqueeLabel *m_headerLabel = nullptr;
    QPushButton *m_loadBtn = nullptr;
    QStackedWidget *m_stack = nullptr;
    QListWidget *m_syncedList = nullptr;
    QPlainTextEdit *m_plainView = nullptr;
    QLabel *m_emptyLabel = nullptr;
};

} // namespace music
