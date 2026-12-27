#include "audio/NativeAudioEngine.h"

#ifdef HAVE_LINUX_AUDIO_ENGINE
#include "audio/LinuxAudioOutputs.h"
#include "audio/LinuxHardwareProbe.h"
#endif
#ifdef HAVE_WINDOWS_AUDIO_ENGINE
#include "audio/WindowsHardwareProbe.h"
#include "audio/WindowsWasapiOutput.h"
#endif

#include <QMetaObject>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace music {

NativeAudioEngine::NativeAudioEngine(QObject *parent)
    : QObject(parent)
#ifdef HAVE_LINUX_AUDIO_ENGINE
    , m_alsaReservation(std::make_unique<AlsaCardReservation>())
#endif
{
    m_publicSettings = AudioEngineSettings::load();
    m_workerSettings = m_publicSettings;
    m_workerThread = std::thread(&NativeAudioEngine::workerLoop, this);
}

NativeAudioEngine::~NativeAudioEngine() {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Shutdown;
    enqueueCommand(std::move(cmd));
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
}

void NativeAudioEngine::enqueueCommand(Command cmd) {
    {
        std::lock_guard<std::mutex> lock(m_cmdMutex);
        if (cmd.type == Command::Type::LoadAndPlay || cmd.type == Command::Type::Play) {
            m_filesReleased = false;
        }
        m_commands.push_back(std::move(cmd));
    }
    m_cmdCv.notify_one();
}

void NativeAudioEngine::setSettings(const AudioEngineSettings &settings) {
    {
        QMutexLocker lock(&m_stateMutex);
        m_publicSettings = settings;
    }
    {
        std::lock_guard<std::mutex> lock(m_liveDspMutex);
        m_liveDspDirty = true;
    }
    Command cmd;
    cmd.type = Command::Type::UpdateSettings;
    cmd.settings = settings;
    enqueueCommand(std::move(cmd));
}

AudioEngineSettings NativeAudioEngine::settings() const {
    QMutexLocker lock(&m_stateMutex);
    return m_publicSettings;
}

void NativeAudioEngine::setVolume(float linear01) {
    m_volume.store(std::clamp(linear01, 0.0f, 1.0f), std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_liveDspMutex);
    m_liveDspDirty = true;
}

void NativeAudioEngine::setMuted(bool muted) {
    m_muted.store(muted, std::memory_order_release);
    std::lock_guard<std::mutex> lock(m_liveDspMutex);
    m_liveDspDirty = true;
}

void NativeAudioEngine::loadAndPlay(const QString &filePath, qint64 startMs) {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::LoadAndPlay;
    cmd.filePath = filePath;
    cmd.seekMs = std::max<qint64>(0, startMs);
    enqueueCommand(std::move(cmd));
}

void NativeAudioEngine::setNextTrackFile(const QString &filePath) {
    Command cmd;
    cmd.type = Command::Type::SetNextTrack;
    cmd.filePath = filePath;
    enqueueCommand(std::move(cmd));
}

void NativeAudioEngine::play() {
    Command cmd;
    cmd.type = Command::Type::Play;
    enqueueCommand(std::move(cmd));
}

void NativeAudioEngine::pause() {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Pause;
    enqueueCommand(std::move(cmd));
}

void NativeAudioEngine::stop() {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Stop;
    enqueueCommand(std::move(cmd));
}

void NativeAudioEngine::stopAndWaitForFileRelease() {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Stop;
    enqueueCommand(std::move(cmd));

    std::unique_lock<std::mutex> lock(m_cmdMutex);
    m_syncCv.wait_for(lock, std::chrono::seconds(3), [this]() {
        return m_filesReleased && m_commands.empty();
    });
}

void NativeAudioEngine::seek(qint64 positionMs) {
    m_abortWait.store(true, std::memory_order_release);
    Command cmd;
    cmd.type = Command::Type::Seek;
    cmd.seekMs = std::max<qint64>(0, positionMs);
    enqueueCommand(std::move(cmd));
}

void NativeAudioEngine::refreshLiveHardwareInfo() {
    Command cmd;
    cmd.type = Command::Type::RefreshHardware;
    enqueueCommand(std::move(cmd));
}

QMediaPlayer::PlaybackState NativeAudioEngine::playbackState() const {
    return static_cast<QMediaPlayer::PlaybackState>(m_playbackState.load(std::memory_order_acquire));
}

qint64 NativeAudioEngine::position() const {
    return m_positionMs.load(std::memory_order_acquire);
}

qint64 NativeAudioEngine::duration() const {
    return m_durationMs.load(std::memory_order_acquire);
}

int NativeAudioEngine::activeAlsaCardIndex() const {
    return m_activeAlsaCardIndex.load(std::memory_order_acquire);
}

SignalPathInfo NativeAudioEngine::signalPath() const {
    QMutexLocker lock(&m_stateMutex);
    return m_signalPath;
}

bool NativeAudioEngine::isExclusiveBackend(AudioBackendType backend) const {
    return backend == AudioBackendType::AlsaDirect || backend == AudioBackendType::WasapiExclusive;
}

void NativeAudioEngine::setState(QMediaPlayer::PlaybackState newState) {
    const int oldVal = m_playbackState.exchange(static_cast<int>(newState), std::memory_order_acq_rel);
    if (oldVal != static_cast<int>(newState)) {
        QMetaObject::invokeMethod(this, [this, newState]() {
            emit playbackStateChanged(newState);
        }, Qt::QueuedConnection);
    }
}

void NativeAudioEngine::updateDspParameters(const FfmpegDecoder *decoder) {
    const bool allowBitPerfect = (m_workerSettings.backend != AudioBackendType::WasapiShared);
    const bool effectiveBitPerfect = allowBitPerfect && m_workerSettings.bitPerfectMode;

    m_dsp.setBypassAll(effectiveBitPerfect);
    m_dsp.setEqualizer(m_workerSettings.eq);

    double rgDb = 0.0;
    if (decoder && !effectiveBitPerfect) {
        rgDb = decoder->computeReplayGainDb(m_workerSettings.replayGainMode, m_workerSettings.replayGainPreampDb);
    }
    m_currentReplayGainDb = rgDb;
    m_dsp.setReplayGainDb(rgDb);

    // When hardware/endpoint mixer is selected, keep digital DSP volume at 1.0 (bit-transparent!)
    const bool useHardwareVol = (m_workerSettings.volumeControlMode == VolumeControlMode::HardwareAlsa);
    if (useHardwareVol) {
        m_dsp.setSoftwareVolume(1.0);
    } else {
        const double vol = m_muted.load(std::memory_order_acquire)
                               ? 0.0
                               : static_cast<double>(m_volume.load(std::memory_order_acquire));
        m_dsp.setSoftwareVolume(vol);
    }
}

void NativeAudioEngine::closeOutput(bool releaseExclusiveReservation) {
    if (m_output) {
        m_output->close();
        m_output.reset();
    }
#ifdef HAVE_LINUX_AUDIO_ENGINE
    if (releaseExclusiveReservation && m_alsaReservation) {
        m_alsaReservation->release();
    }
#else
    Q_UNUSED(releaseExclusiveReservation);
#endif
    m_activeSampleRate = 0;
    m_activeOutputFormatLabel.clear();
    m_activeOutputDeviceLabel.clear();
    m_activeAlsaCardIndex.store(-1, std::memory_order_release);
    m_activeAlsaDeviceIndex = 0;
}

bool NativeAudioEngine::openOutputForDecoder(FfmpegDecoder &decoder) {
    const int srcRate = decoder.info().sampleRate > 0 ? decoder.info().sampleRate : 44100;
    const int srcChannels = std::clamp(decoder.info().channels > 0 ? decoder.info().channels : 2, 1, 2);

    updateDspParameters(&decoder);

    QString err;
#ifdef HAVE_LINUX_AUDIO_ENGINE
    if (m_workerSettings.backend == AudioBackendType::AlsaDirect) {
        m_useBitExactInt32 = m_workerSettings.bitPerfectMode;
        QString hwId = m_workerSettings.alsaDevice;
        QString matchingSink;
        int cardIdx = m_workerSettings.alsaCardIndex;
        int devIdx = 0;

        const auto cards = LinuxHardwareProbe::enumerateAlsaCards();
        QString resolvedLabel;
        for (const auto &c : cards) {
            if (!hwId.isEmpty() && c.hwId == hwId) {
                matchingSink = c.pipewireSink;
                cardIdx = c.cardIndex;
                devIdx = c.deviceIndex;
                resolvedLabel = c.cardName + QStringLiteral(" (") + c.hwId + QLatin1Char(')');
                break;
            }
        }
        if (hwId.isEmpty() && !cards.isEmpty()) {
            hwId = cards.first().hwId;
            matchingSink = cards.first().pipewireSink;
            cardIdx = cards.first().cardIndex;
            devIdx = cards.first().deviceIndex;
            resolvedLabel = cards.first().cardName + QStringLiteral(" (") + hwId + QLatin1Char(')');
        }
        if (resolvedLabel.isEmpty()) {
            resolvedLabel = hwId;
        }

        const bool keepReservation = m_alsaReservation && m_alsaReservation->isActiveFor(cardIdx);
        closeOutput(!keepReservation);

        if (m_alsaReservation) {
            m_alsaReservation->acquire(cardIdx, matchingSink);
        }

        auto alsaOut = std::make_unique<AlsaDirectOutput>();
        if (!alsaOut->open(hwId, m_alsaReservation.get(), srcRate, srcChannels, &err)) {
            if (m_alsaReservation) {
                m_alsaReservation->release();
            }
            QMetaObject::invokeMethod(this, [this, err]() {
                emit errorOccurred(err);
            }, Qt::QueuedConnection);
            return false;
        }

        m_activeOutputDeviceLabel = resolvedLabel;
        m_activeSampleRate = alsaOut->negotiatedSampleRate();
        m_activeChannels = alsaOut->negotiatedChannels();
        m_activeOutputFormatLabel = alsaOut->formatLabel();
        m_activeAlsaCardIndex.store(cardIdx, std::memory_order_release);
        m_activeAlsaDeviceIndex = devIdx;
        m_output = std::move(alsaOut);
    } else if (m_workerSettings.backend == AudioBackendType::PipeWireNative) {
        m_useBitExactInt32 = m_workerSettings.bitPerfectMode;
        closeOutput(true);

        auto pwOut = std::make_unique<PipeWireOutput>();
        if (!pwOut->open(srcRate, srcChannels, m_useBitExactInt32, m_workerSettings.pipewireTarget, &err)) {
            QMetaObject::invokeMethod(this, [this, err]() {
                emit errorOccurred(err);
            }, Qt::QueuedConnection);
            return false;
        }

        m_activeSampleRate = pwOut->negotiatedSampleRate();
        m_activeChannels = pwOut->negotiatedChannels();
        m_activeOutputFormatLabel = pwOut->formatLabel();
        m_activeOutputDeviceLabel = pwOut->deviceLabel();
        m_activeAlsaCardIndex.store(-1, std::memory_order_release);
        m_activeAlsaDeviceIndex = 0;
        m_output = std::move(pwOut);
    }
#endif

#ifdef HAVE_WINDOWS_AUDIO_ENGINE
    if (m_workerSettings.backend == AudioBackendType::WasapiShared ||
        m_workerSettings.backend == AudioBackendType::WasapiExclusive) {
        const bool exclusive = (m_workerSettings.backend == AudioBackendType::WasapiExclusive);
        m_useBitExactInt32 = exclusive && m_workerSettings.bitPerfectMode;
        closeOutput(true);

        auto wasapiOut = std::make_unique<WasapiOutput>();
        if (!wasapiOut->open(m_workerSettings.wasapiDeviceId, exclusive, srcRate, srcChannels, &err)) {
            QMetaObject::invokeMethod(this, [this, err]() {
                emit errorOccurred(err);
            }, Qt::QueuedConnection);
            return false;
        }

        m_activeSampleRate = wasapiOut->negotiatedSampleRate();
        m_activeChannels = wasapiOut->negotiatedChannels();
        m_activeOutputFormatLabel = wasapiOut->formatLabel();
        m_activeOutputDeviceLabel = wasapiOut->deviceLabel();
        m_output = std::move(wasapiOut);
    }
#endif

    if (!m_output) {
        QMetaObject::invokeMethod(this, [this]() {
            emit errorOccurred(tr("Backend de audio nativo no disponible en esta plataforma."));
        }, Qt::QueuedConnection);
        return false;
    }

    const FfmpegDecoder::OutputFormat decFmt =
        m_useBitExactInt32 ? FfmpegDecoder::OutputFormat::Int32 : FfmpegDecoder::OutputFormat::Float32;

    if (!decoder.configureOutput(m_activeSampleRate, m_activeChannels, decFmt, m_workerSettings.resamplerQuality, &err)) {
        closeOutput();
        QMetaObject::invokeMethod(this, [this, err]() {
            emit errorOccurred(err);
        }, Qt::QueuedConnection);
        return false;
    }

    m_dsp.configure(m_activeSampleRate, m_activeChannels);
    updateDspParameters(&decoder);
    return true;
}

bool NativeAudioEngine::openTrackInternal(const QString &filePath, qint64 startMs) {
    m_nextDecoder.reset();
    m_nextPreloadAttempted = false;

    QMetaObject::invokeMethod(this, [this]() {
        emit mediaLoadingChanged(true);
    }, Qt::QueuedConnection);

    auto dec = std::make_unique<FfmpegDecoder>();
    QString err;
    if (!dec->open(filePath, &err)) {
        QMetaObject::invokeMethod(this, [this, err]() {
            emit mediaLoadingChanged(false);
            emit errorOccurred(err);
        }, Qt::QueuedConnection);
        return false;
    }

    if (!openOutputForDecoder(*dec)) {
        QMetaObject::invokeMethod(this, [this]() {
            emit mediaLoadingChanged(false);
        }, Qt::QueuedConnection);
        return false;
    }

    if (startMs > 0) {
        dec->seekMs(startMs);
    }

    m_decoder = std::move(dec);
    m_currentFilePath = filePath;

    const qint64 dur = m_decoder->info().durationMs;
    m_durationMs.store(dur, std::memory_order_release);
    m_positionMs.store(startMs, std::memory_order_release);

    QMetaObject::invokeMethod(this, [this, dur, startMs]() {
        emit mediaLoadingChanged(false);
        emit durationChanged(dur);
        emit positionChanged(startMs);
    }, Qt::QueuedConnection);

    setState(QMediaPlayer::PlayingState);
    publishSignalPath(true);
    return true;
}

void NativeAudioEngine::tryPreloadNextTrack() {
    if (!m_workerSettings.gaplessPlayback || m_nextPreloadAttempted || m_nextTrackFilePath.isEmpty()) {
        return;
    }
    m_nextPreloadAttempted = true;

    auto nextDec = std::make_unique<FfmpegDecoder>();
    if (!nextDec->open(m_nextTrackFilePath)) {
        return;
    }

    const FfmpegDecoder::OutputFormat decFmt =
        m_useBitExactInt32 ? FfmpegDecoder::OutputFormat::Int32 : FfmpegDecoder::OutputFormat::Float32;

    // In WASAPI Shared mode, the output sample rate is fixed to the Windows mix format,
    // so ANY next track can be pre-configured for sample-accurate zero-gap swap!
    const bool fixedOutputRate = (m_workerSettings.backend == AudioBackendType::WasapiShared);
    const int targetRate = (fixedOutputRate || nextDec->info().sampleRate == m_activeSampleRate)
                               ? m_activeSampleRate
                               : nextDec->info().sampleRate;
    const int targetCh = fixedOutputRate
                             ? m_activeChannels
                             : std::clamp(nextDec->info().channels > 0 ? nextDec->info().channels : 2, 1, 2);

    if (nextDec->configureOutput(targetRate, targetCh, decFmt, m_workerSettings.resamplerQuality)) {
        m_nextDecoder = std::move(nextDec);
        publishSignalPath(false);
    }
}

bool NativeAudioEngine::performGaplessSwap() {
    if (!m_workerSettings.gaplessPlayback) return false;
    if (!m_nextDecoder && !m_nextTrackFilePath.isEmpty()) {
        tryPreloadNextTrack();
    }
    if (!m_nextDecoder) return false;

    const QString newPath = m_nextDecoder->info().filePath;
    const bool sameFormat = (m_nextDecoder->outputSampleRate() == m_activeSampleRate &&
                             m_nextDecoder->outputChannels() == m_activeChannels);

    m_decoder = std::move(m_nextDecoder);
    m_currentFilePath = newPath;
    m_nextTrackFilePath.clear();
    m_nextPreloadAttempted = false;

    if (!sameFormat) {
        if (!openOutputForDecoder(*m_decoder)) {
            return false;
        }
    } else {
        updateDspParameters(m_decoder.get());
    }

    const qint64 dur = m_decoder->info().durationMs;
    m_durationMs.store(dur, std::memory_order_release);
    m_positionMs.store(0, std::memory_order_release);

    QMetaObject::invokeMethod(this, [this, newPath, dur]() {
        emit durationChanged(dur);
        emit positionChanged(0);
        emit gaplessTransitioned(newPath);
    }, Qt::QueuedConnection);

    publishSignalPath(true);
    return true;
}

void NativeAudioEngine::publishSignalPath(bool queryHardware) {
    SignalPathInfo info;

    if (m_decoder && m_decoder->isOpen()) {
        const auto &ti = m_decoder->info();
        info.sourceCodec = ti.codecName;
        info.sourceSampleRate = ti.sampleRate;
        info.sourceBitDepth = ti.bitDepth;
        info.sourceChannels = ti.channels;
        info.sourceBitrateKbps = ti.bitrateKbps;
        info.appliedReplayGainDb = m_currentReplayGainDb;
        info.resamplingActive = m_decoder->isResampling();
        info.resamplerLabel = m_decoder->resamplerLabel();
    }

    const bool allowBitPerfect = (m_workerSettings.backend != AudioBackendType::WasapiShared);
    info.bitPerfectRequested = allowBitPerfect && m_workerSettings.bitPerfectMode;
    info.eqActive = m_dsp.isEqActive();
    info.replayGainActive = (!info.bitPerfectRequested && std::abs(m_currentReplayGainDb) > 0.05);
    info.softwareVolumeActive = m_dsp.isSoftwareVolumeActive();
    info.hardwareMixerActive = (m_workerSettings.volumeControlMode == VolumeControlMode::HardwareAlsa);
    info.gaplessArmed = (m_workerSettings.gaplessPlayback && m_nextDecoder != nullptr);

    switch (m_workerSettings.backend) {
    case AudioBackendType::PipeWireNative:
        info.backendName = QStringLiteral("PipeWire Nativo");
        break;
    case AudioBackendType::AlsaDirect:
        info.backendName = QStringLiteral("ALSA Directo Exclusivo");
        break;
    case AudioBackendType::WasapiShared:
        info.backendName = QStringLiteral("WASAPI Compartido");
        break;
    case AudioBackendType::WasapiExclusive:
        info.backendName = QStringLiteral("WASAPI Exclusivo");
        break;
    case AudioBackendType::QtMultimedia:
        info.backendName = QStringLiteral("Qt Multimedia");
        break;
    }

    info.outputDeviceName = m_activeOutputDeviceLabel;
    info.outputSampleRate = m_activeSampleRate;
    info.outputFormat = m_activeOutputFormatLabel;

#ifdef HAVE_LINUX_AUDIO_ENGINE
    if (queryHardware) {
        std::optional<AlsaCardInfo> hw;
        const int activeCard = m_activeAlsaCardIndex.load(std::memory_order_acquire);
        if (m_workerSettings.backend == AudioBackendType::AlsaDirect && activeCard >= 0) {
            hw = LinuxHardwareProbe::queryLiveAlsaHardware(activeCard, m_activeAlsaDeviceIndex);
        } else {
            hw = LinuxHardwareProbe::findActiveHardwareCard(m_workerSettings.pipewireTarget);
        }
        if (hw) {
            info.hardwareDetected = true;
            info.hardwareRunning = hw->isRunning;
            info.hardwareRate = hw->activeRate;
            info.hardwareFormat = hw->activeFormat;
            info.hardwarePeriodSize = hw->activePeriodSize;
            info.hardwareBufferSize = hw->activeBufferSize;
            if (info.outputDeviceName.isEmpty() || info.outputDeviceName.startsWith(QLatin1String("PipeWire"))) {
                info.outputDeviceName = hw->cardName;
            }
        }
    } else {
        QMutexLocker lock(&m_stateMutex);
        info.hardwareDetected = m_signalPath.hardwareDetected;
        info.hardwareRunning = m_signalPath.hardwareRunning;
        info.hardwareRate = m_signalPath.hardwareRate;
        info.hardwareFormat = m_signalPath.hardwareFormat;
        info.hardwarePeriodSize = m_signalPath.hardwarePeriodSize;
        info.hardwareBufferSize = m_signalPath.hardwareBufferSize;
    }
#elif defined(HAVE_WINDOWS_AUDIO_ENGINE)
    Q_UNUSED(queryHardware);
    if (m_output) {
        info.hardwareDetected = true;
        info.hardwareRunning = (playbackState() == QMediaPlayer::PlayingState);
        info.hardwareRate = m_output->negotiatedSampleRate();
        info.hardwareFormat = m_output->formatLabel();
        info.hardwarePeriodSize = m_output->periodFrames();
        info.hardwareBufferSize = m_output->bufferFrames();
    }
#else
    Q_UNUSED(queryHardware);
#endif

    const bool noDsp = !m_dsp.isProcessingActive();
    const bool noResample = !info.resamplingActive && info.sourceSampleRate > 0 &&
                            info.outputSampleRate == info.sourceSampleRate;
    const bool hwMatches = (!info.hardwareRunning || info.hardwareRate <= 0 ||
                            info.hardwareRate == info.sourceSampleRate);

    info.isBitPerfect = info.bitPerfectRequested && noDsp && noResample && hwMatches;

    {
        QMutexLocker lock(&m_stateMutex);
        m_signalPath = info;
    }

    QMetaObject::invokeMethod(this, [this, info]() {
        emit signalPathChanged(info);
    }, Qt::QueuedConnection);
}

void NativeAudioEngine::workerLoop() {
    constexpr size_t kChunkFrames = 1024;
    std::vector<float> floatBuf;
    std::vector<int32_t> s32Buf;

    auto lastPosEmit = std::chrono::steady_clock::now();
    auto lastVisEmit = std::chrono::steady_clock::now();
    auto lastHwRefresh = std::chrono::steady_clock::now();
    bool pendingPostStartHwCheck = false;
    auto playStartTime = std::chrono::steady_clock::now();

    auto handleOutputWriteFailure = [&]() {
        if (m_abortWait.load(std::memory_order_acquire)) {
            return;
        }
        const bool invalidated = m_output && m_output->wasDeviceInvalidated();
        const qint64 curPos = m_decoder ? m_decoder->currentPositionMs() : m_positionMs.load();
        m_positionMs.store(curPos, std::memory_order_release);
        closeOutput(true);

#ifdef HAVE_WINDOWS_AUDIO_ENGINE
        // If user selected "Default Windows Device" and the endpoint changed/hotplugged,
        // automatically migrate seamlessly to the new default endpoint!
        if (invalidated && m_workerSettings.wasapiDeviceId.isEmpty() && !m_currentFilePath.isEmpty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            if (openTrackInternal(m_currentFilePath, curPos)) {
                playStartTime = std::chrono::steady_clock::now();
                pendingPostStartHwCheck = true;
                return;
            }
        }
#else
        Q_UNUSED(invalidated);
#endif

        setState(QMediaPlayer::PausedState);
        publishSignalPath(true);
        QMetaObject::invokeMethod(this, [this]() {
            emit errorOccurred(tr("Se perdió la salida de audio del DAC. Presiona Play para reconectar."));
        }, Qt::QueuedConnection);
    };

    while (m_running.load(std::memory_order_acquire)) {
        // 1. Drain pending commands
        while (true) {
            Command cmd;
            {
                std::unique_lock<std::mutex> lock(m_cmdMutex);
                if (m_commands.empty()) {
                    if (!m_decoder && !m_nextDecoder && !m_filesReleased) {
                        m_filesReleased = true;
                        m_syncCv.notify_all();
                    }
                    const auto st = playbackState();
                    if (st != QMediaPlayer::PlayingState || !m_decoder || !m_output) {
                        m_cmdCv.wait(lock, [this]() { return !m_commands.empty(); });
                    } else {
                        break;
                    }
                }
                cmd = std::move(m_commands.front());
                m_commands.pop_front();
            }

            m_abortWait.store(false, std::memory_order_release);

            switch (cmd.type) {
            case Command::Type::Shutdown:
                closeOutput();
                m_decoder.reset();
                m_nextDecoder.reset();
                {
                    std::lock_guard<std::mutex> lock(m_cmdMutex);
                    m_filesReleased = true;
                }
                m_syncCv.notify_all();
                m_running.store(false, std::memory_order_release);
                return;

            case Command::Type::LoadAndPlay:
                if (openTrackInternal(cmd.filePath, cmd.seekMs)) {
                    playStartTime = std::chrono::steady_clock::now();
                    pendingPostStartHwCheck = true;
                } else {
                    setState(QMediaPlayer::StoppedState);
                }
                break;

            case Command::Type::Play:
                if (m_decoder && m_output) {
                    if (playbackState() == QMediaPlayer::PausedState) {
                        m_output->setPaused(false);
                        setState(QMediaPlayer::PlayingState);
                        playStartTime = std::chrono::steady_clock::now();
                        pendingPostStartHwCheck = true;
                    }
                } else if (!m_currentFilePath.isEmpty()) {
                    if (openTrackInternal(m_currentFilePath, m_positionMs.load())) {
                        playStartTime = std::chrono::steady_clock::now();
                        pendingPostStartHwCheck = true;
                    }
                }
                break;

            case Command::Type::Pause:
                if (m_output && playbackState() == QMediaPlayer::PlayingState) {
                    if (m_decoder) {
                        m_positionMs.store(m_decoder->currentPositionMs(), std::memory_order_release);
                    }
                    if (isExclusiveBackend(m_workerSettings.backend)) {
                        // Release exclusive DAC hardware on pause so browsers/Discord/system regain audio
                        closeOutput(true);
                    } else {
                        m_output->setPaused(true);
                    }
                    setState(QMediaPlayer::PausedState);
                    publishSignalPath(true);
                }
                break;

            case Command::Type::Stop:
                closeOutput(true);
                m_decoder.reset();
                m_nextDecoder.reset();
                m_nextPreloadAttempted = false;
                m_positionMs.store(0, std::memory_order_release);
                setState(QMediaPlayer::StoppedState);
                {
                    std::lock_guard<std::mutex> lock(m_cmdMutex);
                    m_filesReleased = true;
                }
                m_syncCv.notify_all();
                publishSignalPath(true);
                break;

            case Command::Type::Seek:
                if (m_decoder) {
                    if (m_output) {
                        m_output->flush();
                    }
                    if (m_decoder->seekMs(cmd.seekMs)) {
                        m_dsp.resetState();
                        m_positionMs.store(cmd.seekMs, std::memory_order_release);
                        QMetaObject::invokeMethod(this, [this, pos = cmd.seekMs]() {
                            emit positionChanged(pos);
                        }, Qt::QueuedConnection);
                    }
                }
                break;

            case Command::Type::SetNextTrack:
                if (m_nextTrackFilePath != cmd.filePath) {
                    m_nextTrackFilePath = cmd.filePath;
                    m_nextDecoder.reset();
                    m_nextPreloadAttempted = false;
                }
                break;

            case Command::Type::RefreshHardware:
                publishSignalPath(true);
                break;

            case Command::Type::UpdateSettings: {
                const bool needReopen =
                    (cmd.settings.backend != m_workerSettings.backend) ||
                    (cmd.settings.pipewireTarget != m_workerSettings.pipewireTarget) ||
                    (cmd.settings.alsaDevice != m_workerSettings.alsaDevice) ||
                    (cmd.settings.wasapiDeviceId != m_workerSettings.wasapiDeviceId) ||
                    (cmd.settings.bitPerfectMode != m_workerSettings.bitPerfectMode) ||
                    (cmd.settings.resamplerQuality != m_workerSettings.resamplerQuality);

                m_workerSettings = cmd.settings;
                {
                    std::lock_guard<std::mutex> lock(m_liveDspMutex);
                    m_liveDspDirty = false;
                }

                if (needReopen && m_decoder && !m_currentFilePath.isEmpty()) {
                    const bool wasPlaying = (playbackState() == QMediaPlayer::PlayingState);
                    const qint64 curPos = m_positionMs.load(std::memory_order_acquire);
                    if (wasPlaying) {
                        if (openTrackInternal(m_currentFilePath, curPos)) {
                            playStartTime = std::chrono::steady_clock::now();
                            pendingPostStartHwCheck = true;
                        }
                    } else {
                        closeOutput(true);
                        publishSignalPath(true);
                    }
                } else {
                    updateDspParameters(m_decoder.get());
                    publishSignalPath(false);
                }
                break;
            }
            }
        }

        if (playbackState() != QMediaPlayer::PlayingState || !m_decoder || !m_output) {
            continue;
        }

        // 2. Apply live DSP/volume updates without restarting output
        {
            std::lock_guard<std::mutex> lock(m_liveDspMutex);
            if (m_liveDspDirty) {
                m_liveDspDirty = false;
                updateDspParameters(m_decoder.get());
                publishSignalPath(false);
            }
        }

        // 3. Preload next track for gapless when within 5 seconds of the end
        const qint64 durMs = m_durationMs.load(std::memory_order_acquire);
        const qint64 curPosMs = m_decoder->currentPositionMs();
        if (durMs > 0 && (durMs - curPosMs) < 5000 && !m_nextPreloadAttempted && !m_nextTrackFilePath.isEmpty()) {
            tryPreloadNextTrack();
        }

        // 4. Decode and output one chunk
        const int ch = m_activeChannels;
        size_t framesRead = 0;

        if (m_useBitExactInt32) {
            s32Buf.resize(kChunkFrames * static_cast<size_t>(ch));
            framesRead = m_decoder->readFramesS32(s32Buf.data(), kChunkFrames);

            if (framesRead < kChunkFrames && m_decoder->isEof() && m_nextDecoder &&
                m_nextDecoder->outputSampleRate() == m_activeSampleRate &&
                m_nextDecoder->outputChannels() == m_activeChannels) {
                if (performGaplessSwap()) {
                    const size_t extra = m_decoder->readFramesS32(
                        s32Buf.data() + framesRead * static_cast<size_t>(ch),
                        kChunkFrames - framesRead);
                    framesRead += extra;
                }
            }

            if (framesRead > 0) {
                if (!m_output->writeS32(s32Buf.data(), framesRead, m_abortWait)) {
                    handleOutputWriteFailure();
                    continue;
                }

                const auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastVisEmit).count() >= 33) {
                    lastVisEmit = now;
                    QVector<float> mono;
                    mono.reserve(static_cast<int>(framesRead));
                    constexpr float kInvS32 = 1.0f / 2147483648.0f;
                    for (size_t i = 0; i < framesRead; ++i) {
                        float sum = 0.0f;
                        for (int c = 0; c < ch; ++c) {
                            sum += static_cast<float>(s32Buf[i * static_cast<size_t>(ch) + static_cast<size_t>(c)]) * kInvS32;
                        }
                        mono.append(sum / static_cast<float>(ch));
                    }
                    const int sr = m_activeSampleRate;
                    QMetaObject::invokeMethod(this, [this, mono, sr]() {
                        emit audioSamplesReady(mono, sr);
                    }, Qt::QueuedConnection);
                }
            }
        } else {
            floatBuf.resize(kChunkFrames * static_cast<size_t>(ch));
            framesRead = m_decoder->readFramesFloat(floatBuf.data(), kChunkFrames);

            if (framesRead < kChunkFrames && m_decoder->isEof() && m_nextDecoder &&
                m_nextDecoder->outputSampleRate() == m_activeSampleRate &&
                m_nextDecoder->outputChannels() == m_activeChannels) {
                if (performGaplessSwap()) {
                    const size_t extra = m_decoder->readFramesFloat(
                        floatBuf.data() + framesRead * static_cast<size_t>(ch),
                        kChunkFrames - framesRead);
                    framesRead += extra;
                }
            }

            if (framesRead > 0) {
                m_dsp.processInterleavedFloat(floatBuf.data(), framesRead);

                if (!m_output->writeFloat(floatBuf.data(), framesRead, m_abortWait)) {
                    handleOutputWriteFailure();
                    continue;
                }

                const auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastVisEmit).count() >= 33) {
                    lastVisEmit = now;
                    QVector<float> mono;
                    mono.reserve(static_cast<int>(framesRead));
                    for (size_t i = 0; i < framesRead; ++i) {
                        float sum = 0.0f;
                        for (int c = 0; c < ch; ++c) {
                            sum += floatBuf[i * static_cast<size_t>(ch) + static_cast<size_t>(c)];
                        }
                        mono.append(sum / static_cast<float>(ch));
                    }
                    const int sr = m_activeSampleRate;
                    QMetaObject::invokeMethod(this, [this, mono, sr]() {
                        emit audioSamplesReady(mono, sr);
                    }, Qt::QueuedConnection);
                }
            }
        }

        // 5. Handle End-of-Track
        if (framesRead == 0 && m_decoder->isEof()) {
            if (performGaplessSwap()) {
                playStartTime = std::chrono::steady_clock::now();
                pendingPostStartHwCheck = true;
                continue;
            }
            if (m_output) {
                m_output->drain(m_abortWait);
            }
            closeOutput(true);
            m_decoder.reset();
            setState(QMediaPlayer::StoppedState);
            QMetaObject::invokeMethod(this, [this]() {
                emit endOfMedia();
            }, Qt::QueuedConnection);
            continue;
        }

        // 6. Throttled position & post-start hardware verification updates
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPosEmit).count() >= 120) {
            lastPosEmit = now;
            const qint64 pos = m_decoder->currentPositionMs();
            m_positionMs.store(pos, std::memory_order_release);
            QMetaObject::invokeMethod(this, [this, pos]() {
                emit positionChanged(pos);
            }, Qt::QueuedConnection);
        }

        if (pendingPostStartHwCheck &&
            std::chrono::duration_cast<std::chrono::milliseconds>(now - playStartTime).count() >= 350) {
            pendingPostStartHwCheck = false;
            lastHwRefresh = now;
            publishSignalPath(true);
        } else if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastHwRefresh).count() >= 2500) {
            lastHwRefresh = now;
            publishSignalPath(true);
        }
    }
}

} // namespace music
