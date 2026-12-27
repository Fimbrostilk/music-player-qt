#include "core/MetadataReader.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QStandardPaths>

#include <taglib/audioproperties.h>
#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/taglib.h>
#include <taglib/tbytevector.h>
#include <taglib/tfile.h>
#include <taglib/tpropertymap.h>
#if TAGLIB_MAJOR_VERSION >= 2
#include <taglib/tvariant.h>
#endif

namespace music {

namespace {

QString tagStringToQString(const TagLib::String &s) {
    if (s.isEmpty()) return QString();
    return QString::fromUtf8(s.toCString(true)).trimmed();
}

QString extractAndCachePicture(TagLib::File *file, const QString &cacheDir) {
    if (!file || cacheDir.isEmpty()) {
        return QString();
    }

#if TAGLIB_MAJOR_VERSION >= 2
    const auto pics = file->complexProperties("PICTURE");
    if (pics.isEmpty()) {
        return QString();
    }

    // Prefer Front Cover if multiple pictures exist
    TagLib::ByteVector chosenData;
    for (const auto &map : pics) {
        if (!map.contains("data")) continue;
        const auto data = map["data"].toByteVector();
        if (data.isEmpty()) continue;

        if (chosenData.isEmpty()) {
            chosenData = data;
        }
        if (map.contains("pictureType")) {
            const QString picType = tagStringToQString(map["pictureType"].toString());
            if (picType.contains(QStringLiteral("Front"), Qt::CaseInsensitive)) {
                chosenData = data;
                break;
            }
        }
    }

    if (chosenData.isEmpty()) {
        return QString();
    }

    const QByteArray rawBytes(chosenData.data(), static_cast<qsizetype>(chosenData.size()));
    const QByteArray hash = QCryptographicHash::hash(rawBytes, QCryptographicHash::Sha1).toHex();
    QDir().mkpath(cacheDir);
    const QString outPath = QDir(cacheDir).filePath(QString::fromLatin1(hash) + QStringLiteral(".jpg"));

    if (QFileInfo::exists(outPath)) {
        return outPath;
    }

    QImage img;
    if (!img.loadFromData(rawBytes)) {
        return QString();
    }

    // Scale down very large covers so loading in UI & MPRIS is instant and light on RAM
    if (img.width() > 600 || img.height() > 600) {
        img = img.scaled(600, 600, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

    if (img.save(outPath, "JPEG", 90)) {
        return outPath;
    }
#else
    Q_UNUSED(file);
    Q_UNUSED(cacheDir);
#endif
    return QString();
}

} // namespace

QString MetadataReader::defaultCoverCacheDir() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("covers"));
}

QString MetadataReader::findFolderCover(const QString &audioFilePath) {
    const QDir dir = QFileInfo(audioFilePath).absoluteDir();
    static const QStringList candidates = {
        QStringLiteral("cover.jpg"),  QStringLiteral("cover.png"),  QStringLiteral("cover.jpeg"),
        QStringLiteral("folder.jpg"), QStringLiteral("folder.png"), QStringLiteral("front.jpg"),
        QStringLiteral("front.png"),  QStringLiteral("album.jpg"),  QStringLiteral("album.png"),
        QStringLiteral("Cover.jpg"),  QStringLiteral("Folder.jpg")
    };
    for (const auto &name : candidates) {
        const QString p = dir.filePath(name);
        if (QFileInfo::exists(p)) {
            return p;
        }
    }
    return QString();
}

Track MetadataReader::readTrack(const QString &filePath, const QString &coverCacheDir) {
    Track track;
    QFileInfo fi(filePath);
    track.filePath = fi.absoluteFilePath();
    track.lastModified = fi.lastModified().toSecsSinceEpoch();
    track.title = fi.completeBaseName();

    const QString cacheDir = coverCacheDir.isEmpty() ? defaultCoverCacheDir() : coverCacheDir;

#ifdef Q_OS_WIN
    TagLib::FileRef ref(TagLib::FileName(reinterpret_cast<const wchar_t *>(track.filePath.utf16())),
                        true, TagLib::AudioProperties::Average);
#else
    const QByteArray encodedPath = QFile::encodeName(track.filePath);
    TagLib::FileRef ref(encodedPath.constData(), true, TagLib::AudioProperties::Average);
#endif

    if (!ref.isNull()) {
        if (auto *tag = ref.tag()) {
            const QString t = tagStringToQString(tag->title());
            if (!t.isEmpty()) track.title = t;
            track.artist = tagStringToQString(tag->artist());
            track.album = tagStringToQString(tag->album());
            track.genre = tagStringToQString(tag->genre());
            track.year = static_cast<int>(tag->year());
            track.trackNumber = static_cast<int>(tag->track());
        }

        if (auto *file = ref.file()) {
            const auto props = file->properties();
            static const QList<const char *> albumArtistKeys = {
                "ALBUMARTIST", "ALBUM_ARTIST", "ALBUM ARTIST", "BAND"
            };
            for (const char *key : albumArtistKeys) {
                if (props.contains(key) && !props[key].isEmpty()) {
                    const QString val = tagStringToQString(props[key].front());
                    if (!val.isEmpty()) {
                        track.albumArtist = val;
                        break;
                    }
                }
            }
            track.coverPath = extractAndCachePicture(file, cacheDir);
        }

        if (auto *ap = ref.audioProperties()) {
            track.durationMs = static_cast<qint64>(ap->lengthInMilliseconds());
            track.bitrate = ap->bitrate();
            track.sampleRate = ap->sampleRate();
        }
    }

    if (track.albumArtist.isEmpty()) {
        track.albumArtist = track.artist;
    }

    if (track.coverPath.isEmpty()) {
        track.coverPath = findFolderCover(track.filePath);
    }

    return track;
}

bool MetadataReader::writeTrackMetadata(const QString &filePath,
                                        const MetadataEdit &edit,
                                        QString *errorOut) {
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile()) {
        if (errorOut) *errorOut = QCoreApplication::translate("MetadataReader", "El archivo no existe: %1").arg(filePath);
        return false;
    }
    if (!fi.isWritable()) {
        if (errorOut) *errorOut = QCoreApplication::translate("MetadataReader", "Sin permisos de escritura: %1").arg(filePath);
        return false;
    }

    const QString absPath = fi.absoluteFilePath();

#ifdef Q_OS_WIN
    TagLib::FileRef ref(TagLib::FileName(reinterpret_cast<const wchar_t *>(absPath.utf16())), false);
#else
    const QByteArray encodedPath = QFile::encodeName(absPath);
    TagLib::FileRef ref(encodedPath.constData(), false);
#endif

    if (ref.isNull() || !ref.file() || !ref.tag()) {
        if (errorOut) *errorOut = QCoreApplication::translate("MetadataReader", "Formato no compatible para edición de etiquetas: %1").arg(fi.fileName());
        return false;
    }

    auto toTagStr = [](const QString &s) {
        const QByteArray utf8 = s.toUtf8();
        return TagLib::String(utf8.constData(), TagLib::String::UTF8);
    };

    TagLib::Tag *tag = ref.tag();
    if (edit.title.has_value()) {
        tag->setTitle(toTagStr(*edit.title));
    }
    if (edit.artist.has_value()) {
        tag->setArtist(toTagStr(*edit.artist));
    }
    if (edit.album.has_value()) {
        tag->setAlbum(toTagStr(*edit.album));
    }
    if (edit.genre.has_value()) {
        tag->setGenre(toTagStr(*edit.genre));
    }
    if (edit.year.has_value()) {
        tag->setYear(static_cast<unsigned int>(std::max(0, *edit.year)));
    }
    if (edit.trackNumber.has_value()) {
        tag->setTrack(static_cast<unsigned int>(std::max(0, *edit.trackNumber)));
    }

    if (edit.albumArtist.has_value()) {
        TagLib::PropertyMap props = ref.file()->properties();
        const QString val = edit.albumArtist->trimmed();
        props.erase("ALBUM_ARTIST");
        props.erase("ALBUM ARTIST");
        if (val.isEmpty()) {
            props.erase("ALBUMARTIST");
        } else {
            props.replace("ALBUMARTIST", TagLib::StringList(toTagStr(val)));
        }
        ref.file()->setProperties(props);
    }

#if TAGLIB_MAJOR_VERSION >= 2
    if (edit.removeCover) {
        ref.file()->setComplexProperties("PICTURE", {});
    } else if (!edit.replaceCoverPath.isEmpty()) {
        QFile imgFile(edit.replaceCoverPath);
        if (!imgFile.open(QIODevice::ReadOnly)) {
            if (errorOut) *errorOut = QCoreApplication::translate("MetadataReader", "No se pudo abrir la imagen de carátula: %1").arg(edit.replaceCoverPath);
            return false;
        }
        QByteArray rawBytes = imgFile.readAll();
        imgFile.close();

        const QString suffix = QFileInfo(edit.replaceCoverPath).suffix().toLower();
        QByteArray mime = "image/jpeg";
        if (suffix == QStringLiteral("png")) {
            mime = "image/png";
        } else if (suffix != QStringLiteral("jpg") && suffix != QStringLiteral("jpeg")) {
            // Convert WebP/BMP/etc. into high-quality JPEG for broad audio tag compatibility
            QImage img;
            if (!img.loadFromData(rawBytes)) {
                if (errorOut) *errorOut = QCoreApplication::translate("MetadataReader", "Imagen de carátula no válida: %1").arg(edit.replaceCoverPath);
                return false;
            }
            QByteArray jpegBytes;
            QBuffer buf(&jpegBytes);
            buf.open(QIODevice::WriteOnly);
            if (!img.save(&buf, "JPEG", 92)) {
                if (errorOut) *errorOut = QCoreApplication::translate("MetadataReader", "No se pudo codificar la carátula a JPEG.");
                return false;
            }
            rawBytes = jpegBytes;
            mime = "image/jpeg";
        }

        if (rawBytes.isEmpty()) {
            if (errorOut) *errorOut = QCoreApplication::translate("MetadataReader", "El archivo de carátula está vacío.");
            return false;
        }

        TagLib::VariantMap pic;
        pic["data"] = TagLib::ByteVector(rawBytes.constData(), static_cast<unsigned int>(rawBytes.size()));
        pic["pictureType"] = TagLib::String("Front Cover");
        pic["mimeType"] = TagLib::String(mime.constData());
        pic["description"] = TagLib::String("");
        ref.file()->setComplexProperties("PICTURE", {pic});
    }
#endif

    if (!ref.save()) {
        if (errorOut) *errorOut = QCoreApplication::translate("MetadataReader", "No se pudieron guardar los metadatos en: %1").arg(fi.fileName());
        return false;
    }

    return true;
}

QString MetadataReader::readEmbeddedLyrics(const QString &filePath) {
#ifdef Q_OS_WIN
    TagLib::FileRef ref(TagLib::FileName(reinterpret_cast<const wchar_t *>(filePath.utf16())), false);
#else
    const QByteArray encodedPath = QFile::encodeName(filePath);
    TagLib::FileRef ref(encodedPath.constData(), false);
#endif
    if (ref.isNull() || !ref.file()) {
        return QString();
    }

    const auto props = ref.file()->properties();
    const QList<const char *> keys = {"LYRICS", "UNSYNCEDLYRICS", "SYLT", "USLT"};
    for (const char *key : keys) {
        if (props.contains(key) && !props[key].isEmpty()) {
            return tagStringToQString(props[key].front());
        }
    }
    return QString();
}

} // namespace music
