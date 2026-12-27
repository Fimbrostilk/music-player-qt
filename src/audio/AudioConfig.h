#pragma once

#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <array>

namespace music {

enum class AudioBackendType {
    PipeWireNative = 0,
    AlsaDirect = 1,
    QtMultimedia = 2,
    WasapiShared = 3,
    WasapiExclusive = 4
};

enum class ResamplerQuality {
    Fast = 0,
    High = 1,
    SoXrVhq = 2
};

enum class ReplayGainMode {
    Off = 0,
    Track = 1,
    Album = 2
};

enum class VolumeControlMode {
    Software = 0,
    HardwareAlsa = 1
};

struct EqualizerSettings {
    bool enabled = false;
    double preampDb = 0.0;
    std::array<double, 10> bandGainsDb = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};

    static constexpr std::array<double, 10> kBandFrequencies = {
        31.0, 62.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0
    };
};

struct AudioEngineSettings {
    AudioBackendType backend = AudioBackendType::PipeWireNative;
    QString pipewireTarget; // Empty = default sink, or exact PipeWire node name
    QString alsaDevice;     // e.g. "hw:0,0"
    int alsaCardIndex = 0;
    QString wasapiDeviceId; // Empty = default Windows render endpoint, or IMMDevice ID

    bool bitPerfectMode = false;
    bool gaplessPlayback = true;
    ResamplerQuality resamplerQuality = ResamplerQuality::SoXrVhq;
    ReplayGainMode replayGainMode = ReplayGainMode::Off;
    double replayGainPreampDb = 0.0;
    VolumeControlMode volumeControlMode = VolumeControlMode::Software;
    EqualizerSettings eq;

    static AudioEngineSettings load();
    void save() const;
};

struct AlsaCardInfo {
    int cardIndex = -1;
    int deviceIndex = 0;
    QString hwId;           // e.g. "hw:0,0"
    QString cardId;         // e.g. "AUDIO"
    QString cardName;       // e.g. "CX31993 384Khz HIFI AUDIO"
    QString deviceName;     // e.g. "USB Audio"
    QString pipewireSink;   // Matching PipeWire sink name if available
    QString mixerControl;   // e.g. "PCM" or "Speaker"
    QStringList supportedFormats;
    QList<int> supportedRates;

    // Live hardware state from /proc/asound/cardX/pcmYp/sub0/hw_params
    bool isRunning = false;
    QString activeFormat;
    int activeRate = 0;
    int activeChannels = 0;
    int activePeriodSize = 0;
    int activeBufferSize = 0;

    QString displayName() const;
};

struct PipeWireSinkInfo {
    int nodeId = -1;
    int alsaCardIndex = -1;
    QString name;        // node.name (used as PW_KEY_TARGET_OBJECT)
    QString description; // human-readable description
    QString sampleSpec;  // e.g. "s32le 2ch 48000Hz"
    QString state;       // RUNNING / IDLE / SUSPENDED
    bool isDefault = false;
};

struct WasapiDeviceInfo {
    QString id;              // IMMDevice endpoint ID string
    QString friendlyName;    // e.g. "Speakers (CX31993 384Khz HIFI AUDIO)"
    bool isDefault = false;
    int mixSampleRate = 0;
    int mixChannels = 0;
    int mixBitDepth = 0;
    QString mixFormatLabel;  // e.g. "Float32"
    QStringList supportedExclusiveFormats;
    QList<int> supportedExclusiveRates;
    bool hasHardwareVolume = false;

    QString displayName() const;
};

struct SignalPathInfo {
    // Source
    QString sourceCodec;
    int sourceSampleRate = 0;
    int sourceBitDepth = 0;
    int sourceChannels = 0;
    int sourceBitrateKbps = 0;
    double appliedReplayGainDb = 0.0;

    // Processing
    bool bitPerfectRequested = false;
    bool isBitPerfect = false;
    bool eqActive = false;
    bool replayGainActive = false;
    bool resamplingActive = false;
    QString resamplerLabel;
    bool softwareVolumeActive = false;
    bool hardwareMixerActive = false;
    bool gaplessArmed = false;

    // Output & Live Kernel Hardware
    QString backendName;
    QString outputDeviceName;
    int outputSampleRate = 0;
    QString outputFormat;

    bool hardwareDetected = false;
    bool hardwareRunning = false;
    int hardwareRate = 0;
    QString hardwareFormat;
    int hardwarePeriodSize = 0;
    int hardwareBufferSize = 0;

    QString summaryBadge() const;
};

} // namespace music

Q_DECLARE_METATYPE(music::AudioEngineSettings)
Q_DECLARE_METATYPE(music::SignalPathInfo)
