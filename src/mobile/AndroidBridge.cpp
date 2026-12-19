#include "mobile/AndroidBridge.h"

#include <QMetaObject>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <jni.h>
#endif

namespace music {

AndroidBridge *AndroidBridge::s_instance = nullptr;

#ifdef Q_OS_ANDROID
namespace {

constexpr const char *kServiceClass = "org/fimbrostilk/musicplayerqt/PlaybackService";

QJniObject androidContext() {
    return QJniObject(QNativeInterface::QAndroidApplication::context());
}

void JNICALL jniOnMediaAction(JNIEnv *, jclass, jint action, jlong posMs) {
    if (auto *inst = AndroidBridge::instance()) {
        QMetaObject::invokeMethod(inst, [inst, action, posMs]() {
            inst->handleMediaActionFromJava(static_cast<int>(action), static_cast<qint64>(posMs));
        }, Qt::QueuedConnection);
    }
}

void JNICALL jniOnWaveformData(JNIEnv *env, jclass, jbyteArray waveform, jint sampleRate) {
    if (!waveform) return;
    auto *inst = AndroidBridge::instance();
    if (!inst) return;

    const jsize len = env->GetArrayLength(waveform);
    if (len <= 0) return;

    QVector<float> samples(len);
    jbyte *bytes = env->GetByteArrayElements(waveform, nullptr);
    if (!bytes) return;

    for (jsize i = 0; i < len; ++i) {
        const int unsignedVal = static_cast<unsigned char>(bytes[i]);
        samples[i] = (static_cast<float>(unsignedVal) - 128.0f) / 128.0f;
    }
    env->ReleaseByteArrayElements(waveform, bytes, JNI_ABORT);

    const int sr = sampleRate > 0 ? static_cast<int>(sampleRate) : 44100;
    QMetaObject::invokeMethod(inst, [inst, samples, sr]() {
        inst->handleWaveformFromJava(samples, sr);
    }, Qt::QueuedConnection);
}

void registerJniNatives() {
    static bool registered = false;
    if (registered) return;

    QJniEnvironment env;
    jclass cls = env.findClass(kServiceClass);
    if (!cls) {
        return;
    }

    static const JNINativeMethod methods[] = {
        {"nativeOnMediaAction", "(IJ)V", reinterpret_cast<void *>(jniOnMediaAction)},
        {"nativeOnWaveformData", "([BI)V", reinterpret_cast<void *>(jniOnWaveformData)}
    };

    if (env->RegisterNatives(cls, methods, 2) == JNI_OK) {
        registered = true;
    }
}

} // namespace
#endif

AndroidBridge::AndroidBridge(PlayerController *player, QObject *parent)
    : QObject(parent)
    , m_player(player) {
    s_instance = this;

#ifdef Q_OS_ANDROID
    registerJniNatives();
#endif

    connect(m_player, &PlayerController::currentTrackChanged, this, &AndroidBridge::syncNotification);
    connect(m_player, &PlayerController::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState state) {
        syncNotification();
        if (state == QMediaPlayer::PlayingState) {
            startVisualizer();
        } else {
            stopVisualizer();
        }
    });
    connect(m_player, &PlayerController::seeked, this, [this](qint64) { syncNotification(); });
}

AndroidBridge::~AndroidBridge() {
    stopVisualizer();
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

AndroidBridge *AndroidBridge::instance() {
    return s_instance;
}

bool AndroidBridge::hasStoragePermission() const {
#ifdef Q_OS_ANDROID
    QJniObject ctx = androidContext();
    if (!ctx.isValid()) return false;
    return QJniObject::callStaticMethod<jboolean>(
               kServiceClass,
               "hasStoragePermission",
               "(Landroid/content/Context;)Z",
               ctx.object()) != JNI_FALSE;
#else
    return true;
#endif
}

void AndroidBridge::requestStoragePermission() {
#ifdef Q_OS_ANDROID
    QJniObject act = androidContext();
    if (!act.isValid()) return;
    QJniObject::callStaticMethod<void>(
        kServiceClass,
        "requestStoragePermission",
        "(Landroid/app/Activity;)V",
        act.object());
#endif
}

bool AndroidBridge::hasRecordAudioPermission() const {
#ifdef Q_OS_ANDROID
    QJniObject ctx = androidContext();
    if (!ctx.isValid()) return false;
    return QJniObject::callStaticMethod<jboolean>(
               kServiceClass,
               "hasRecordAudioPermission",
               "(Landroid/content/Context;)Z",
               ctx.object()) != JNI_FALSE;
#else
    return true;
#endif
}

void AndroidBridge::requestRecordAudioPermission() {
#ifdef Q_OS_ANDROID
    QJniObject act = androidContext();
    if (!act.isValid()) return;
    QJniObject::callStaticMethod<void>(
        kServiceClass,
        "requestRecordAudioPermission",
        "(Landroid/app/Activity;)V",
        act.object());
#endif
}

bool AndroidBridge::startVisualizer() {
#ifdef Q_OS_ANDROID
    QJniObject ctx = androidContext();
    if (!ctx.isValid()) return false;
    return QJniObject::callStaticMethod<jboolean>(
               kServiceClass,
               "startAudioVisualizer",
               "(Landroid/content/Context;)Z",
               ctx.object()) != JNI_FALSE;
#else
    return false;
#endif
}

void AndroidBridge::stopVisualizer() {
#ifdef Q_OS_ANDROID
    QJniObject::callStaticMethod<void>(kServiceClass, "stopAudioVisualizer", "()V");
#endif
}

void AndroidBridge::handleMediaActionFromJava(int action, qint64 positionMs) {
    if (!m_player) return;
    switch (action) {
        case 1: m_player->play(); break;
        case 2: m_player->pause(); break;
        case 3: m_player->togglePlayPause(); break;
        case 4: m_player->next(); break;
        case 5: m_player->previous(); break;
        case 6: m_player->seek(positionMs); break;
        case 7: m_player->stop(); break;
        default: break;
    }
}

void AndroidBridge::handleWaveformFromJava(const QVector<float> &samples, int sampleRate) {
    emit waveformSamplesReceived(samples, sampleRate);
}

void AndroidBridge::syncNotification() {
#ifdef Q_OS_ANDROID
    if (!m_player) return;
    const auto track = m_player->currentTrack();
    if (!track.has_value()) {
        return;
    }

    QJniObject ctx = androidContext();
    if (!ctx.isValid()) return;

    QJniObject jTitle = QJniObject::fromString(track->displayTitle());
    QJniObject jArtist = QJniObject::fromString(track->displayArtist());
    QJniObject jAlbum = QJniObject::fromString(track->displayAlbum());
    QJniObject jCover = QJniObject::fromString(track->coverPath);

    QJniObject::callStaticMethod<void>(
        kServiceClass,
        "updateNotification",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;ZJJ)V",
        ctx.object(),
        jTitle.object<jstring>(),
        jArtist.object<jstring>(),
        jAlbum.object<jstring>(),
        jCover.object<jstring>(),
        static_cast<jboolean>(m_player->isPlaying() ? JNI_TRUE : JNI_FALSE),
        static_cast<jlong>(m_player->durationMs()),
        static_cast<jlong>(m_player->positionMs()));
#endif
}

} // namespace music
