#include "audio/LinuxHardwareProbe.h"

#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

#ifdef HAVE_LINUX_AUDIO_ENGINE
#include <alsa/asoundlib.h>
#endif

namespace music {

void LinuxHardwareProbe::parseProcStream0(const QString &text, QStringList &formatsOut, QList<int> &ratesOut) {
    formatsOut.clear();
    ratesOut.clear();

    bool inPlayback = false;
    const QStringList lines = text.split(QLatin1Char('\n'));
    static const QRegularExpression fmtRe(QStringLiteral(R"re(^\s*Format:\s*(\S+))re"));
    static const QRegularExpression ratesRe(QStringLiteral(R"re(^\s*Rates:\s*(.+)$)re"));
    static const QRegularExpression numRe(QStringLiteral(R"re(\d+)re"));

    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed == QStringLiteral("Playback:")) {
            inPlayback = true;
            continue;
        }
        if (trimmed == QStringLiteral("Capture:")) {
            inPlayback = false;
            continue;
        }
        if (!inPlayback) continue;

        if (const auto m = fmtRe.match(line); m.hasMatch()) {
            const QString fmt = m.captured(1);
            if (!formatsOut.contains(fmt)) {
                formatsOut.append(fmt);
            }
        } else if (const auto m = ratesRe.match(line); m.hasMatch()) {
            auto it = numRe.globalMatch(m.captured(1));
            while (it.hasNext()) {
                const int r = it.next().captured(0).toInt();
                if (r >= 8000 && r <= 768000 && !ratesOut.contains(r)) {
                    ratesOut.append(r);
                }
            }
        }
    }
    std::sort(ratesOut.begin(), ratesOut.end());
}

void LinuxHardwareProbe::parseProcHwParams(const QString &text, AlsaCardInfo &infoOut) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty() || trimmed == QStringLiteral("closed")) {
        infoOut.isRunning = false;
        infoOut.activeFormat.clear();
        infoOut.activeRate = 0;
        infoOut.activeChannels = 0;
        infoOut.activePeriodSize = 0;
        infoOut.activeBufferSize = 0;
        return;
    }

    infoOut.isRunning = true;
    const QStringList lines = trimmed.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon < 0) continue;
        const QString key = line.left(colon).trimmed();
        const QString val = line.mid(colon + 1).trimmed();

        if (key == QStringLiteral("format")) {
            infoOut.activeFormat = val;
        } else if (key == QStringLiteral("channels")) {
            infoOut.activeChannels = val.toInt();
        } else if (key == QStringLiteral("rate")) {
            infoOut.activeRate = val.section(QLatin1Char(' '), 0, 0).toInt();
        } else if (key == QStringLiteral("period_size")) {
            infoOut.activePeriodSize = val.toInt();
        } else if (key == QStringLiteral("buffer_size")) {
            infoOut.activeBufferSize = val.toInt();
        }
    }
}

QList<int> LinuxHardwareProbe::parsePipeWireAllowedRatesOutput(const QString &text) {
    QList<int> rates;
    static const QRegularExpression lineRe(QStringLiteral(R"re(key:'clock\.allowed-rates'\s+value:'\[([^\]]+)\]')re"));
    const auto m = lineRe.match(text);
    if (!m.hasMatch()) return rates;

    static const QRegularExpression numRe(QStringLiteral(R"re(\d+)re"));
    auto it = numRe.globalMatch(m.captured(1));
    while (it.hasNext()) {
        const int r = it.next().captured(0).toInt();
        if (r >= 8000 && !rates.contains(r)) {
            rates.append(r);
        }
    }
    std::sort(rates.begin(), rates.end());
    return rates;
}

#ifdef HAVE_LINUX_AUDIO_ENGINE

namespace {

QString readTextFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return QString();
    }
    return QString::fromUtf8(f.readAll());
}

snd_mixer_elem_t *findMixerElem(snd_mixer_t *mixer, const QString &preferredName) {
    if (!preferredName.isEmpty()) {
        snd_mixer_selem_id_t *sid = nullptr;
        snd_mixer_selem_id_alloca(&sid);
        snd_mixer_selem_id_set_index(sid, 0);
        snd_mixer_selem_id_set_name(sid, preferredName.toUtf8().constData());
        if (auto *elem = snd_mixer_find_selem(mixer, sid)) {
            if (snd_mixer_selem_has_playback_volume(elem)) {
                return elem;
            }
        }
    }

    static const QStringList preferredNames = {
        QStringLiteral("PCM"),
        QStringLiteral("DAC"),
        QStringLiteral("Speaker"),
        QStringLiteral("Headphone"),
        QStringLiteral("Master"),
        QStringLiteral("Digital")
    };

    for (const auto &name : preferredNames) {
        snd_mixer_selem_id_t *sid = nullptr;
        snd_mixer_selem_id_alloca(&sid);
        snd_mixer_selem_id_set_index(sid, 0);
        snd_mixer_selem_id_set_name(sid, name.toUtf8().constData());
        if (auto *elem = snd_mixer_find_selem(mixer, sid)) {
            if (snd_mixer_selem_has_playback_volume(elem)) {
                return elem;
            }
        }
    }

    for (snd_mixer_elem_t *elem = snd_mixer_first_elem(mixer); elem; elem = snd_mixer_elem_next(elem)) {
        if (snd_mixer_selem_is_active(elem) && snd_mixer_selem_has_playback_volume(elem)) {
            return elem;
        }
    }
    return nullptr;
}

} // namespace

QList<AlsaCardInfo> LinuxHardwareProbe::enumerateAlsaCards() {
    QList<AlsaCardInfo> cards;
    const auto pwSinks = enumeratePipeWireSinks();

    int cardIdx = -1;
    while (snd_card_next(&cardIdx) == 0 && cardIdx >= 0) {
        char ctlName[32];
        std::snprintf(ctlName, sizeof(ctlName), "hw:%d", cardIdx);

        snd_ctl_t *ctl = nullptr;
        if (snd_ctl_open(&ctl, ctlName, 0) < 0) {
            continue;
        }

        snd_ctl_card_info_t *cardInfo = nullptr;
        snd_ctl_card_info_alloca(&cardInfo);
        snd_ctl_card_info(ctl, cardInfo);

        const QString cId = QString::fromUtf8(snd_ctl_card_info_get_id(cardInfo));
        const QString cName = QString::fromUtf8(snd_ctl_card_info_get_name(cardInfo));
        const QString mixerName = findPlaybackMixerControl(cardIdx);

        QStringList usbFormats;
        QList<int> usbRates;
        const QString stream0 = readTextFile(QStringLiteral("/proc/asound/card%1/stream0").arg(cardIdx));
        if (!stream0.isEmpty()) {
            parseProcStream0(stream0, usbFormats, usbRates);
        }

        int devIdx = -1;
        while (snd_ctl_pcm_next_device(ctl, &devIdx) == 0 && devIdx >= 0) {
            snd_pcm_info_t *pcmInfo = nullptr;
            snd_pcm_info_alloca(&pcmInfo);
            snd_pcm_info_set_device(pcmInfo, static_cast<unsigned int>(devIdx));
            snd_pcm_info_set_subdevice(pcmInfo, 0);
            snd_pcm_info_set_stream(pcmInfo, SND_PCM_STREAM_PLAYBACK);

            if (snd_ctl_pcm_info(ctl, pcmInfo) < 0) {
                continue;
            }

            AlsaCardInfo info;
            info.cardIndex = cardIdx;
            info.deviceIndex = devIdx;
            info.hwId = QStringLiteral("hw:%1,%2").arg(cardIdx).arg(devIdx);
            info.cardId = cId;
            info.cardName = cName;
            info.deviceName = QString::fromUtf8(snd_pcm_info_get_name(pcmInfo));
            info.mixerControl = mixerName;
            info.supportedFormats = usbFormats;
            info.supportedRates = usbRates;

            // Match PipeWire sink by exact ALSA card index first, then fall back to card name
            for (const auto &s : pwSinks) {
                if (s.alsaCardIndex == cardIdx) {
                    info.pipewireSink = s.name;
                    break;
                }
            }
            if (info.pipewireSink.isEmpty()) {
                for (const auto &s : pwSinks) {
                    if (s.description.contains(cName, Qt::CaseInsensitive) ||
                        cName.contains(s.description.section(QStringLiteral(" Analog"), 0, 0), Qt::CaseInsensitive)) {
                        info.pipewireSink = s.name;
                        break;
                    }
                }
            }

            const QString hwParams = readTextFile(
                QStringLiteral("/proc/asound/card%1/pcm%2p/sub0/hw_params").arg(cardIdx).arg(devIdx));
            parseProcHwParams(hwParams, info);

            cards.append(info);
        }

        snd_ctl_close(ctl);
    }

    return cards;
}

std::optional<AlsaCardInfo> LinuxHardwareProbe::queryLiveAlsaHardware(int cardIndex, int deviceIndex) {
    if (cardIndex < 0 || deviceIndex < 0) return std::nullopt;
    const QString hwParamsPath = QStringLiteral("/proc/asound/card%1/pcm%2p/sub0/hw_params")
                                     .arg(cardIndex)
                                     .arg(deviceIndex);
    if (!QFile::exists(hwParamsPath)) {
        return std::nullopt;
    }

    AlsaCardInfo info;
    info.cardIndex = cardIndex;
    info.deviceIndex = deviceIndex;
    info.hwId = QStringLiteral("hw:%1,%2").arg(cardIndex).arg(deviceIndex);
    parseProcHwParams(readTextFile(hwParamsPath), info);
    return info;
}

std::optional<AlsaCardInfo> LinuxHardwareProbe::findActiveHardwareCard(const QString &hintName) {
    const auto cards = enumerateAlsaCards();
    if (!hintName.isEmpty()) {
        for (const auto &c : cards) {
            if (c.hwId == hintName || c.pipewireSink == hintName ||
                hintName.contains(c.cardName, Qt::CaseInsensitive) ||
                c.cardName.contains(hintName.section(QStringLiteral(" Analog"), 0, 0), Qt::CaseInsensitive)) {
                return c;
            }
        }
    }
    for (const auto &c : cards) {
        if (c.isRunning) {
            return c;
        }
    }
    if (!cards.isEmpty()) {
        return cards.first();
    }
    return std::nullopt;
}

QList<PipeWireSinkInfo> LinuxHardwareProbe::enumeratePipeWireSinks() {
    QList<PipeWireSinkInfo> sinks;

    QString defaultSinkName;
    {
        QProcess p;
        p.start(QStringLiteral("pactl"), {QStringLiteral("get-default-sink")});
        if (p.waitForFinished(1500) && p.exitCode() == 0) {
            defaultSinkName = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
        }
    }

    QProcess proc;
    proc.start(QStringLiteral("pactl"), {QStringLiteral("list"), QStringLiteral("sinks")});
    if (!proc.waitForFinished(2000) || proc.exitCode() != 0) {
        return sinks;
    }

    const QString out = QString::fromUtf8(proc.readAllStandardOutput());
    const QStringList blocks = out.split(QStringLiteral("Sink #"), Qt::SkipEmptyParts);
    for (const QString &block : blocks) {
        PipeWireSinkInfo info;
        const QStringList lines = block.split(QLatin1Char('\n'));
        if (!lines.isEmpty()) {
            info.nodeId = lines.first().trimmed().toInt();
        }
        for (const QString &line : lines) {
            const QString t = line.trimmed();
            if (t.startsWith(QStringLiteral("State:"))) {
                info.state = t.mid(6).trimmed();
            } else if (t.startsWith(QStringLiteral("Name:"))) {
                info.name = t.mid(5).trimmed();
            } else if (t.startsWith(QStringLiteral("Description:"))) {
                info.description = t.mid(12).trimmed();
            } else if (t.startsWith(QStringLiteral("Sample Specification:"))) {
                info.sampleSpec = t.mid(21).trimmed();
            } else if (t.startsWith(QStringLiteral("alsa.card = ")) ||
                       t.startsWith(QStringLiteral("api.alsa.card = "))) {
                const QString val = t.section(QLatin1Char('='), 1).trimmed().remove(QLatin1Char('"'));
                bool ok = false;
                const int idx = val.toInt(&ok);
                if (ok && idx >= 0) {
                    info.alsaCardIndex = idx;
                }
            }
        }
        if (!info.name.isEmpty()) {
            info.isDefault = (info.name == defaultSinkName);
            if (info.description.isEmpty()) info.description = info.name;
            sinks.append(info);
        }
    }
    return sinks;
}

QList<int> LinuxHardwareProbe::queryPipeWireAllowedRates() {
    QProcess proc;
    proc.start(QStringLiteral("pw-metadata"), {QStringLiteral("-n"), QStringLiteral("settings")});
    if (!proc.waitForFinished(1500) || proc.exitCode() != 0) {
        return {};
    }
    return parsePipeWireAllowedRatesOutput(QString::fromUtf8(proc.readAllStandardOutput()));
}

bool LinuxHardwareProbe::suspendPipeWireSink(const QString &sinkName, bool suspend) {
    if (sinkName.isEmpty()) return false;
    QProcess proc;
    proc.start(QStringLiteral("pactl"),
               {QStringLiteral("suspend-sink"), sinkName, suspend ? QStringLiteral("1") : QStringLiteral("0")});
    return proc.waitForFinished(2000) && proc.exitCode() == 0;
}

QString LinuxHardwareProbe::findPlaybackMixerControl(int cardIndex) {
    if (cardIndex < 0) return QString();
    snd_mixer_t *mixer = nullptr;
    if (snd_mixer_open(&mixer, 0) < 0) return QString();

    char cardStr[32];
    std::snprintf(cardStr, sizeof(cardStr), "hw:%d", cardIndex);
    QString found;
    if (snd_mixer_attach(mixer, cardStr) >= 0 &&
        snd_mixer_selem_register(mixer, nullptr, nullptr) >= 0 &&
        snd_mixer_load(mixer) >= 0) {
        if (auto *elem = findMixerElem(mixer, QString())) {
            found = QString::fromUtf8(snd_mixer_selem_get_name(elem));
        }
    }
    snd_mixer_close(mixer);
    return found;
}

std::optional<float> LinuxHardwareProbe::readAlsaMixerVolume(int cardIndex, const QString &controlName) {
    if (cardIndex < 0) return std::nullopt;
    snd_mixer_t *mixer = nullptr;
    if (snd_mixer_open(&mixer, 0) < 0) return std::nullopt;

    char cardStr[32];
    std::snprintf(cardStr, sizeof(cardStr), "hw:%d", cardIndex);
    std::optional<float> result;

    if (snd_mixer_attach(mixer, cardStr) >= 0 &&
        snd_mixer_selem_register(mixer, nullptr, nullptr) >= 0 &&
        snd_mixer_load(mixer) >= 0) {
        if (auto *elem = findMixerElem(mixer, controlName)) {
            long minV = 0, maxV = 0, curV = 0;
            if (snd_mixer_selem_get_playback_volume_range(elem, &minV, &maxV) == 0 && maxV > minV &&
                snd_mixer_selem_get_playback_volume(elem, SND_MIXER_SCHN_FRONT_LEFT, &curV) == 0) {
                result = static_cast<float>(curV - minV) / static_cast<float>(maxV - minV);
            }
        }
    }
    snd_mixer_close(mixer);
    return result;
}

bool LinuxHardwareProbe::setAlsaMixerVolume(int cardIndex, float linear01, const QString &controlName) {
    if (cardIndex < 0) return false;
    snd_mixer_t *mixer = nullptr;
    if (snd_mixer_open(&mixer, 0) < 0) return false;

    char cardStr[32];
    std::snprintf(cardStr, sizeof(cardStr), "hw:%d", cardIndex);
    bool ok = false;

    if (snd_mixer_attach(mixer, cardStr) >= 0 &&
        snd_mixer_selem_register(mixer, nullptr, nullptr) >= 0 &&
        snd_mixer_load(mixer) >= 0) {
        if (auto *elem = findMixerElem(mixer, controlName)) {
            long minV = 0, maxV = 0;
            if (snd_mixer_selem_get_playback_volume_range(elem, &minV, &maxV) == 0 && maxV > minV) {
                const float clamped = std::clamp(linear01, 0.0f, 1.0f);
                const long target = minV + std::lround(clamped * static_cast<float>(maxV - minV));
                ok = (snd_mixer_selem_set_playback_volume_all(elem, target) == 0);
            }
        }
    }
    snd_mixer_close(mixer);
    return ok;
}

bool LinuxHardwareProbe::setAlsaMixerMute(int cardIndex, bool muted, const QString &controlName) {
    if (cardIndex < 0) return false;
    snd_mixer_t *mixer = nullptr;
    if (snd_mixer_open(&mixer, 0) < 0) return false;

    char cardStr[32];
    std::snprintf(cardStr, sizeof(cardStr), "hw:%d", cardIndex);
    bool ok = false;

    if (snd_mixer_attach(mixer, cardStr) >= 0 &&
        snd_mixer_selem_register(mixer, nullptr, nullptr) >= 0 &&
        snd_mixer_load(mixer) >= 0) {
        if (auto *elem = findMixerElem(mixer, controlName)) {
            if (snd_mixer_selem_has_playback_switch(elem)) {
                ok = (snd_mixer_selem_set_playback_switch_all(elem, muted ? 0 : 1) == 0);
            }
        }
    }
    snd_mixer_close(mixer);
    return ok;
}

#else

QList<AlsaCardInfo> LinuxHardwareProbe::enumerateAlsaCards() { return {}; }
std::optional<AlsaCardInfo> LinuxHardwareProbe::queryLiveAlsaHardware(int, int) { return std::nullopt; }
std::optional<AlsaCardInfo> LinuxHardwareProbe::findActiveHardwareCard(const QString &) { return std::nullopt; }
QList<PipeWireSinkInfo> LinuxHardwareProbe::enumeratePipeWireSinks() { return {}; }
QList<int> LinuxHardwareProbe::queryPipeWireAllowedRates() { return {}; }
bool LinuxHardwareProbe::suspendPipeWireSink(const QString &, bool) { return false; }
QString LinuxHardwareProbe::findPlaybackMixerControl(int) { return {}; }
std::optional<float> LinuxHardwareProbe::readAlsaMixerVolume(int, const QString &) { return std::nullopt; }
bool LinuxHardwareProbe::setAlsaMixerVolume(int, float, const QString &) { return false; }
bool LinuxHardwareProbe::setAlsaMixerMute(int, bool, const QString &) { return false; }

#endif

} // namespace music
