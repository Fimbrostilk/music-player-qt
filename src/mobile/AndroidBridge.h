#pragma once

#include "core/PlayerController.h"

#include <QObject>
#include <QString>
#include <QVector>

namespace music {

class AndroidBridge : public QObject {
    Q_OBJECT

public:
    explicit AndroidBridge(PlayerController *player, QObject *parent = nullptr);
    ~AndroidBridge() override;

    static AndroidBridge *instance();

    bool hasStoragePermission() const;
    void requestStoragePermission();

    bool hasRecordAudioPermission() const;
    void requestRecordAudioPermission();

    bool startVisualizer();
    void stopVisualizer();

    void handleMediaActionFromJava(int action, qint64 positionMs);
    void handleWaveformFromJava(const QVector<float> &samples, int sampleRate);

signals:
    void waveformSamplesReceived(const QVector<float> &samples, int sampleRate);

private slots:
    void syncNotification();

private:
    PlayerController *m_player = nullptr;
    static AndroidBridge *s_instance;
};

} // namespace music
