#pragma once

#include "core/PlayerController.h"

#include <QObject>
#include <QString>
#include <QtGlobal>
#include <atomic>
#include <memory>

namespace music {

// Windows 10/11 System Media Transport Controls (SMTC) integration.
// Publishes Now Playing metadata, album artwork, timeline/seek, shuffle/repeat,
// and playback controls to the Windows 11 Quick Settings Control Center,
// Lock Screen, and hardware media keys.
class WindowsSmtcService : public QObject {
    Q_OBJECT

public:
    explicit WindowsSmtcService(PlayerController *controller, QObject *parent = nullptr);
    ~WindowsSmtcService() override;

    bool attachToWindow(quintptr nativeWinId);
    void detach();
    bool isRegistered() const;

private:
    void updateMetadataAndThumbnail();
    void updatePlaybackStatus();
    void updateNavigationAndModes();
    void updateTimeline(bool force = false);
    void applyThumbnailBytes(const QByteArray &jpegBytes);

    PlayerController *m_controller = nullptr;
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::atomic<quint64> m_coverRequestGen{0};
    qint64 m_lastTimelinePushMs = -1;
    qint64 m_lastTimelineDurationMs = -1;
    QString m_lastCoverPath;
};

} // namespace music
