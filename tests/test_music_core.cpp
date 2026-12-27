#include "test_music_core.h"

#include "audio/AudioConfig.h"
#include "audio/AudioDsp.h"
#include "audio/LinuxHardwareProbe.h"
#include "audio/WindowsHardwareProbe.h"
#ifdef HAVE_NATIVE_AUDIO_ENGINE
#include "audio/FfmpegDecoder.h"
#endif
#include "core/LibraryDatabase.h"
#include "core/LibraryScanner.h"
#include "core/LyricsParser.h"
#include "core/MetadataReader.h"
#include "core/PlayerController.h"
#include "models/Track.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTranslator>
#include <QtTest/QtTest>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace music;

void TestMusicCore::testLrcParserSyncedAndOffset() {
    const QString lrc = QStringLiteral(
        "[ti:Test Song]\n"
        "[offset:500]\n"
        "[00:05.00]First line\n"
        "[00:10.50][00:30.250]Chorus line\n"
        "[00:20.00]Second verse\n");

    const LyricsData data = LyricsParser::parseLrcText(lrc);
    QVERIFY(data.isSynced);
    QCOMPARE(data.lines.size(), 4);

    // Offset +500ms shifts timestamps earlier by 500ms
    QCOMPARE(data.lines[0].timeMs, 4500);
    QCOMPARE(data.lines[0].text, QStringLiteral("First line"));
    QCOMPARE(data.lines[1].timeMs, 10000);
    QCOMPARE(data.lines[1].text, QStringLiteral("Chorus line"));
    QCOMPARE(data.lines[2].timeMs, 19500);
    QCOMPARE(data.lines[2].text, QStringLiteral("Second verse"));
    QCOMPARE(data.lines[3].timeMs, 29750);
    QCOMPARE(data.lines[3].text, QStringLiteral("Chorus line"));

    QCOMPARE(LyricsParser::activeLineIndex(data.lines, 1000), -1);
    QCOMPARE(LyricsParser::activeLineIndex(data.lines, 4500), 0);
    QCOMPARE(LyricsParser::activeLineIndex(data.lines, 15000), 1);
    QCOMPARE(LyricsParser::activeLineIndex(data.lines, 25000), 2);
    QCOMPARE(LyricsParser::activeLineIndex(data.lines, 50000), 3);
}

void TestMusicCore::testLrcParserPlainText() {
    const LyricsData data = LyricsParser::parseLrcText(QStringLiteral("Line one\nLine two\n"));
    QVERIFY(!data.isSynced);
    QVERIFY(!data.isEmpty());
    QCOMPARE(data.plainText, QStringLiteral("Line one\nLine two"));
}

void TestMusicCore::testLibraryDatabaseCrudAndQueries() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    LibraryDatabase db;
    QVERIFY(db.open(tempDir.filePath(QStringLiteral("test.db"))));

    Track t1;
    t1.filePath = QStringLiteral("/music/a/track1.flac");
    t1.title = QStringLiteral("Aurora");
    t1.artist = QStringLiteral("Soda Stereo");
    t1.album = QStringLiteral("Signos");
    t1.year = 1986;
    t1.trackNumber = 1;
    t1.durationMs = 215000;
    t1.bitrate = 950;

    Track t2;
    t2.filePath = QStringLiteral("/music/a/track2.mp3");
    t2.title = QStringLiteral("Persiana Americana");
    t2.artist = QStringLiteral("Soda Stereo");
    t2.album = QStringLiteral("Signos");
    t2.year = 1986;
    t2.trackNumber = 2;
    t2.durationMs = 290000;
    t2.bitrate = 320;

    Track t3;
    t3.filePath = QStringLiteral("/music/b/track3.opus");
    t3.title = QStringLiteral("Nights");
    t3.artist = QStringLiteral("Frank Ocean");
    t3.album = QStringLiteral("Blonde");
    t3.year = 2016;
    t3.trackNumber = 9;
    t3.durationMs = 307000;

    QVERIFY(db.upsertTracks({t1, t2, t3}));
    QCOMPARE(db.queryTracks().size(), 3);
    QCOMPARE(db.queryTracks(QStringLiteral("persiana")).size(), 1);
    QCOMPARE(db.artists().size(), 2);
    QCOMPARE(db.albums().size(), 2);

    const auto loaded = db.trackByPath(t2.filePath);
    QVERIFY(loaded.has_value());
    QVERIFY(db.setFavorite(loaded->id, true));

    const auto favs = db.queryTracks(QString(), QString(), QString(), true);
    QCOMPARE(favs.size(), 1);
    QCOMPARE(favs.first().title, QStringLiteral("Persiana Americana"));
}

void TestMusicCore::testPortableLibraryDatabaseAcrossComputers() {
    // Simulate Computer A scanning a library mounted at mountA/music
    QTemporaryDir pcA;
    QTemporaryDir pcB;
    QVERIFY(pcA.isValid() && pcB.isValid());

    const QString libA = pcA.filePath(QStringLiteral("mountA/music"));
    QVERIFY(QDir().mkpath(libA + QStringLiteral("/ArtistOne/AlbumOne")));
    QVERIFY(QDir().mkpath(libA + QStringLiteral("/ArtistTwo/AlbumTwo")));

    const QString track1A = libA + QStringLiteral("/ArtistOne/AlbumOne/01.flac");
    const QString track2A = libA + QStringLiteral("/ArtistTwo/AlbumTwo/02.mp3");
    const QString folderCoverA = libA + QStringLiteral("/ArtistOne/AlbumOne/cover.jpg");
    const QString cacheDirA = pcA.filePath(QStringLiteral("cacheA/covers"));
    QVERIFY(QDir().mkpath(cacheDirA));
    const QString cachedCoverA = cacheDirA + QStringLiteral("/embedded_abc123.jpg");

    auto writeFile = [](const QString &path, const QByteArray &data) {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        f.write(data);
        return true;
    };
    QVERIFY(writeFile(track1A, "fake-flac-data"));
    QVERIFY(writeFile(track2A, "fake-mp3-data"));
    QVERIFY(writeFile(folderCoverA, "fake-folder-cover-bytes"));
    QVERIFY(writeFile(cachedCoverA, "fake-embedded-jpeg-bytes"));

    const qint64 mtime1 = QFileInfo(track1A).lastModified().toSecsSinceEpoch();
    const qint64 mtime2 = QFileInfo(track2A).lastModified().toSecsSinceEpoch();

    LibraryDatabase dbA;
    QVERIFY(dbA.open(pcA.filePath(QStringLiteral("localA.db"))));
    QVERIFY(dbA.addLibraryFolder(libA));

    Track t1;
    t1.filePath = track1A;
    t1.title = QStringLiteral("Track One");
    t1.artist = QStringLiteral("Artist One");
    t1.album = QStringLiteral("Album One");
    t1.albumArtist = QStringLiteral("Artist One");
    t1.year = 2024;
    t1.trackNumber = 1;
    t1.durationMs = 200000;
    t1.bitrate = 1000;
    t1.sampleRate = 96000;
    t1.lastModified = mtime1;
    t1.coverPath = folderCoverA;

    Track t2;
    t2.filePath = track2A;
    t2.title = QStringLiteral("Track Two");
    t2.artist = QStringLiteral("Artist Two");
    t2.album = QStringLiteral("Album Two");
    t2.albumArtist = QStringLiteral("Artist Two");
    t2.year = 2025;
    t2.trackNumber = 2;
    t2.durationMs = 180000;
    t2.bitrate = 320;
    t2.sampleRate = 44100;
    t2.lastModified = mtime2;
    t2.coverPath = cachedCoverA;

    QVERIFY(dbA.upsertTracks({t1, t2}));
    const auto loaded1A = dbA.trackByPath(track1A);
    const auto loaded2A = dbA.trackByPath(track2A);
    QVERIFY(loaded1A.has_value() && loaded2A.has_value());

    // Save portable DB inside libA, then modify favorite, play_count, and playlists
    QVERIFY(dbA.savePortableDatabase(libA, cacheDirA));
    const QString portableFileA = LibraryDatabase::portableDatabasePath(libA);
    QVERIFY(QFileInfo::exists(portableFileA));

    QVERIFY(dbA.setFavorite(loaded1A->id, true));
    QVERIFY(dbA.incrementPlayCount(loaded2A->id));
    QVERIFY(dbA.incrementPlayCount(loaded2A->id));

    const qint64 plId = dbA.createPlaylist(QStringLiteral("Viaje"));
    QVERIFY(plId > 0);
    QVERIFY(dbA.addTracksToPlaylist(plId, {loaded1A->id, loaded2A->id}));

    // Now simulate moving the exact library directory to Computer B at a DIFFERENT mount path!
    const QString libB = pcB.filePath(QStringLiteral("different_drive/MyMusic"));
    QVERIFY(QDir().mkpath(libB + QStringLiteral("/ArtistOne/AlbumOne")));
    QVERIFY(QDir().mkpath(libB + QStringLiteral("/ArtistTwo/AlbumTwo")));
    const QString track1B = libB + QStringLiteral("/ArtistOne/AlbumOne/01.flac");
    const QString track2B = libB + QStringLiteral("/ArtistTwo/AlbumTwo/02.mp3");
    const QString folderCoverB = libB + QStringLiteral("/ArtistOne/AlbumOne/cover.jpg");
    QVERIFY(QFile::copy(track1A, track1B));
    QVERIFY(QFile::copy(track2A, track2B));
    QVERIFY(QFile::copy(folderCoverA, folderCoverB));
    QVERIFY(QFile::copy(portableFileA, LibraryDatabase::portableDatabasePath(libB)));

    // Computer B has a brand new local DB and empty cover cache
    const QString cacheDirB = pcB.filePath(QStringLiteral("cacheB/covers"));
    LibraryDatabase dbB;
    QVERIFY(dbB.open(pcB.filePath(QStringLiteral("localB.db"))));
    QVERIFY(dbB.addLibraryFolder(libB));

    const int imported = dbB.syncFolderWithPortableDatabase(libB, cacheDirB);
    QCOMPARE(imported, 2);

    // Verify metadata, resolved paths, folder cover, extracted embedded cover, favorites, play count & playlist!
    const auto loaded1B = dbB.trackByPath(track1B);
    const auto loaded2B = dbB.trackByPath(track2B);
    QVERIFY(loaded1B.has_value());
    QVERIFY(loaded2B.has_value());

    QCOMPARE(loaded1B->title, QStringLiteral("Track One"));
    QCOMPARE(loaded1B->sampleRate, 96000);
    QVERIFY(loaded1B->favorite);
    QCOMPARE(loaded1B->coverPath, QDir::cleanPath(folderCoverB));

    QCOMPARE(loaded2B->title, QStringLiteral("Track Two"));
    QCOMPARE(loaded2B->playCount, 2);
    QCOMPARE(loaded2B->coverPath, QDir::cleanPath(QDir(cacheDirB).filePath(QStringLiteral("embedded_abc123.jpg"))));
    QVERIFY(QFileInfo::exists(loaded2B->coverPath));

    const auto plsB = dbB.playlists();
    QCOMPARE(plsB.size(), 1);
    QCOMPARE(plsB.first().name, QStringLiteral("Viaje"));
    const auto plTracksB = dbB.playlistTracks(plsB.first().id);
    QCOMPARE(plTracksB.size(), 2);
    QCOMPARE(plTracksB[0].filePath, QDir::cleanPath(track1B));
    QCOMPARE(plTracksB[1].filePath, QDir::cleanPath(track2B));

    // Running LibraryScanner on Computer B must skip unchanged files (0 rescanned!)
    LibraryScanner scanner;
    QSignalSpy finishedSpy(&scanner, &LibraryScanner::scanFinished);
    scanner.startScan({libB}, dbB.indexedTrackTimestamps(), cacheDirB);
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(finishedSpy.count(), 1);
    const int updatedCount = finishedSpy.first().at(2).toInt();
    const bool cancelled = finishedSpy.first().at(3).toBool();
    QCOMPARE(updatedCount, 0);
    QVERIFY(!cancelled);
}

void TestMusicCore::testOfflineLibraryFolderPreservesData() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString onlineDir = tempDir.filePath(QStringLiteral("local_music"));
    const QString removableDir = tempDir.filePath(QStringLiteral("usb_drive/music"));
    const QString emptyMountPoint = tempDir.filePath(QStringLiteral("mnt_unmounted"));
    QVERIFY(QDir().mkpath(onlineDir));
    QVERIFY(QDir().mkpath(removableDir));
    QVERIFY(QDir().mkpath(emptyMountPoint));

    const QString localTrack = onlineDir + QStringLiteral("/song.flac");
    QFile f(localTrack);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("dummy");
    f.close();

    LibraryDatabase db;
    QVERIFY(db.open(tempDir.filePath(QStringLiteral("offline_test.db"))));
    QVERIFY(db.addLibraryFolder(onlineDir));
    QVERIFY(db.addLibraryFolder(removableDir));
    QVERIFY(db.addLibraryFolder(emptyMountPoint));

    Track tLocal;
    tLocal.filePath = localTrack;
    tLocal.title = QStringLiteral("Local Song");
    tLocal.lastModified = QFileInfo(localTrack).lastModified().toSecsSinceEpoch();

    Track tUsb;
    tUsb.filePath = removableDir + QStringLiteral("/Album/usb_song.flac");
    tUsb.title = QStringLiteral("USB Song");
    tUsb.lastModified = 1700000000;

    Track tMnt;
    tMnt.filePath = emptyMountPoint + QStringLiteral("/mnt_song.flac");
    tMnt.title = QStringLiteral("Mountpoint Song");
    tMnt.lastModified = 1700000000;

    QVERIFY(db.upsertTracks({tLocal, tUsb, tMnt}));
    const auto usbLoaded = db.trackByPath(tUsb.filePath);
    QVERIFY(usbLoaded.has_value());
    QVERIFY(db.setFavorite(usbLoaded->id, true));

    // Simulate unplugging the USB drive (directory disappears) AND unmounted empty mountpoint
    QVERIFY(QDir(removableDir).removeRecursively());

    QVERIFY(db.isFolderAccessible(onlineDir));
    QVERIFY(!db.isFolderAccessible(removableDir));
    QVERIFY(!db.isFolderAccessible(emptyMountPoint));

    const QStringList accessible = db.accessibleLibraryFolders();
    const QStringList offline = db.offlineLibraryFolders();
    QCOMPARE(accessible, QStringList{QDir::cleanPath(onlineDir)});
    QCOMPARE(offline.size(), 2);

    // Rescanning ONLY accessible folders must NEVER remove tracks from offline folders!
    const int removed = db.removeTracksNotInSet(accessible, {QDir::cleanPath(localTrack)});
    QCOMPARE(removed, 0);
    QCOMPARE(db.queryTracks().size(), 3);
    const auto usbStillThere = db.trackByPath(tUsb.filePath);
    QVERIFY(usbStillThere.has_value());
    QVERIFY(usbStillThere->favorite);
}

void TestMusicCore::testMetadataWriteAndDatabasePathRename() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString libRoot = tempDir.filePath(QStringLiteral("lib"));
    const QString albumDir = libRoot + QStringLiteral("/OldAlbum");
    QVERIFY(QDir().mkpath(albumDir));

    // Create a valid tiny 44.1 kHz WAV file so TagLib can read/write ID3v2/RIFF tags + cover art
    const QString wavPath = albumDir + QStringLiteral("/01.wav");
    {
        constexpr uint32_t sr = 44100;
        constexpr uint16_t ch = 2;
        constexpr uint16_t bits = 16;
        constexpr uint32_t numFrames = 441;
        constexpr uint32_t dataSize = numFrames * ch * (bits / 8);

        QFile wav(wavPath);
        QVERIFY(wav.open(QIODevice::WriteOnly));
        QDataStream ds(&wav);
        ds.setByteOrder(QDataStream::LittleEndian);
        wav.write("RIFF", 4);
        ds << static_cast<uint32_t>(36 + dataSize);
        wav.write("WAVE", 4);
        wav.write("fmt ", 4);
        ds << static_cast<uint32_t>(16);
        ds << static_cast<uint16_t>(1);
        ds << ch;
        ds << sr;
        ds << static_cast<uint32_t>(sr * ch * (bits / 8));
        ds << static_cast<uint16_t>(ch * (bits / 8));
        ds << bits;
        wav.write("data", 4);
        ds << dataSize;
        for (uint32_t i = 0; i < numFrames * ch; ++i) {
            ds << static_cast<int16_t>(0);
        }
    }

    // Create a real tiny JPEG cover image
    const QString coverSrc = tempDir.filePath(QStringLiteral("new_cover.jpg"));
    {
        QImage img(64, 64, QImage::Format_RGB32);
        img.fill(Qt::darkMagenta);
        QVERIFY(img.save(coverSrc, "JPEG", 90));
    }

    // Write full metadata + embedded cover via TagLib 2
    MetadataEdit edit;
    edit.title = QStringLiteral("Canción Editada");
    edit.artist = QStringLiteral("Artista Invitado");
    edit.album = QStringLiteral("Álbum Nuevo");
    edit.albumArtist = QStringLiteral("Artista Principal");
    edit.genre = QStringLiteral("Rock Alternativo");
    edit.year = 2026;
    edit.trackNumber = 3;
    edit.replaceCoverPath = coverSrc;

    QString err;
    QVERIFY2(MetadataReader::writeTrackMetadata(wavPath, edit, &err), qPrintable(err));

    const QString cacheDir = tempDir.filePath(QStringLiteral("covers_cache"));
    const Track readBack = MetadataReader::readTrack(wavPath, cacheDir);
    QCOMPARE(readBack.title, QStringLiteral("Canción Editada"));
    QCOMPARE(readBack.artist, QStringLiteral("Artista Invitado"));
    QCOMPARE(readBack.album, QStringLiteral("Álbum Nuevo"));
    QCOMPARE(readBack.albumArtist, QStringLiteral("Artista Principal"));
    QCOMPARE(readBack.genre, QStringLiteral("Rock Alternativo"));
    QCOMPARE(readBack.year, 2026);
    QCOMPARE(readBack.trackNumber, 3);
    QVERIFY(!readBack.coverPath.isEmpty());
    QVERIFY(QFileInfo::exists(readBack.coverPath));

    // Verify partial edit preserves untouched fields
    MetadataEdit partial;
    partial.year = 2027;
    QVERIFY2(MetadataReader::writeTrackMetadata(wavPath, partial, &err), qPrintable(err));
    const Track afterPartial = MetadataReader::readTrack(wavPath, cacheDir);
    QCOMPARE(afterPartial.title, QStringLiteral("Canción Editada"));
    QCOMPARE(afterPartial.albumArtist, QStringLiteral("Artista Principal"));
    QCOMPARE(afterPartial.year, 2027);

    // Verify LibraryDatabase::renameTrackPaths updates folder & file paths while preserving favorites & playlists
    LibraryDatabase db;
    QVERIFY(db.open(tempDir.filePath(QStringLiteral("rename_test.db"))));
    QVERIFY(db.addLibraryFolder(libRoot));
    const qint64 tid = db.upsertTrack(afterPartial);
    QVERIFY(tid > 0);
    QVERIFY(db.setFavorite(tid, true));
    const qint64 plId = db.createPlaylist(QStringLiteral("Mis Favoritas"));
    QVERIFY(plId > 0);
    QVERIFY(db.addTracksToPlaylist(plId, {tid}));

    const QString newAlbumDir = libRoot + QStringLiteral("/RenamedAlbum");
    QVERIFY(QDir().rename(albumDir, newAlbumDir));
    const int updated = db.renameTrackPaths(albumDir, newAlbumDir);
    QCOMPARE(updated, 1);

    const QString expectedNewFile = QDir::cleanPath(newAlbumDir + QStringLiteral("/01.wav"));
    const auto renamedTrack = db.trackByPath(expectedNewFile);
    QVERIFY(renamedTrack.has_value());
    QCOMPARE(renamedTrack->id, tid);
    QVERIFY(renamedTrack->favorite);
    const auto plTracks = db.playlistTracks(plId);
    QCOMPARE(plTracks.size(), 1);
    QCOMPARE(plTracks.first().filePath, expectedNewFile);
}

void TestMusicCore::testAlbumGroupingWithCollaborations() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    LibraryDatabase db;
    QVERIFY(db.open(tempDir.filePath(QStringLiteral("collab.db"))));

    // Album with 5 different track artists sharing one albumArtist ("Adieu...")
    QList<Track> tracks;
    const QStringList featured = {
        QStringLiteral("okogeeechann"), QStringLiteral("KOKOMI"),
        QStringLiteral("泰"), QStringLiteral("力石好乃"), QStringLiteral("みそらみみ")
    };
    for (int i = 0; i < featured.size(); ++i) {
        Track t;
        t.filePath = QStringLiteral("/music/lyrical/adieu/%1.flac").arg(i + 1);
        t.title = QStringLiteral("Track %1").arg(i + 1);
        t.artist = featured[i];
        t.albumArtist = QStringLiteral("Lyrical:code");
        t.album = QStringLiteral("Adieu...");
        t.trackNumber = i + 1;
        tracks.append(t);
    }

    // Second album with differing casing on albumArtist ("Lyrical:Code")
    Track rem;
    rem.filePath = QStringLiteral("/music/lyrical/rem/1.flac");
    rem.title = QStringLiteral("BLAU");
    rem.artist = QStringLiteral("Lyrical:Code");
    rem.albumArtist = QStringLiteral("Lyrical:Code");
    rem.album = QStringLiteral("Reminiscence");
    rem.trackNumber = 1;
    tracks.append(rem);

    // Coldplay album with Rihanna collaboration
    Track cp1;
    cp1.filePath = QStringLiteral("/music/coldplay/mylo/01.flac");
    cp1.title = QStringLiteral("Paradise");
    cp1.artist = QStringLiteral("Coldplay");
    cp1.albumArtist = QStringLiteral("Coldplay");
    cp1.album = QStringLiteral("Mylo Xyloto");
    cp1.trackNumber = 3;
    tracks.append(cp1);

    Track cp2;
    cp2.filePath = QStringLiteral("/music/coldplay/mylo/10.flac");
    cp2.title = QStringLiteral("Princess Of China");
    cp2.artist = QStringLiteral("Coldplay & Rihanna");
    cp2.albumArtist = QStringLiteral("Coldplay");
    cp2.album = QStringLiteral("Mylo Xyloto");
    cp2.trackNumber = 10;
    tracks.append(cp2);

    QVERIFY(db.upsertTracks(tracks));

    // Must be exactly 3 albums (Adieu..., Mylo Xyloto, Reminiscence), NOT 8!
    const auto albs = db.albums();
    QCOMPARE(albs.size(), 3);
    QCOMPARE(albs[0].album, QStringLiteral("Adieu..."));
    QCOMPARE(albs[0].trackCount, 5);
    QCOMPARE(albs[1].album, QStringLiteral("Mylo Xyloto"));
    QCOMPARE(albs[1].trackCount, 2);
    QCOMPARE(albs[2].album, QStringLiteral("Reminiscence"));
    QCOMPARE(albs[2].trackCount, 1);

    // Must be 2 unified artists (Coldplay and Lyrical:code/Code)
    const auto arts = db.artists();
    QCOMPARE(arts.size(), 2);

    // Clicking "Adieu..." or "Mylo Xyloto" must return ALL tracks including collaborations
    QCOMPARE(db.queryTracks(QString(), QStringLiteral("Lyrical:code"), QStringLiteral("Adieu...")).size(), 5);
    QCOMPARE(db.queryTracks(QString(), QStringLiteral("Coldplay"), QStringLiteral("Mylo Xyloto")).size(), 2);
}

void TestMusicCore::testPlaylistsAndM3U() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    // Create two real dummy audio files so importM3U finds them on disk
    const QString f1 = tempDir.filePath(QStringLiteral("one.mp3"));
    const QString f2 = tempDir.filePath(QStringLiteral("two.flac"));
    for (const QString &fp : {f1, f2}) {
        QFile f(fp);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("dummy");
    }

    LibraryDatabase db;
    QVERIFY(db.open(tempDir.filePath(QStringLiteral("pl.db"))));

    Track t1;
    t1.filePath = f1;
    t1.title = QStringLiteral("One");
    t1.artist = QStringLiteral("Artist A");
    t1.durationMs = 120000;

    Track t2;
    t2.filePath = f2;
    t2.title = QStringLiteral("Two");
    t2.artist = QStringLiteral("Artist B");
    t2.durationMs = 180000;

    const qint64 id1 = db.upsertTrack(t1);
    const qint64 id2 = db.upsertTrack(t2);
    QVERIFY(id1 > 0 && id2 > 0);

    const qint64 plId = db.createPlaylist(QStringLiteral("Favoritas"));
    QVERIFY(plId > 0);
    QVERIFY(db.addTracksToPlaylist(plId, {id1, id2}));

    const auto plTracks = db.playlistTracks(plId);
    QCOMPARE(plTracks.size(), 2);
    QCOMPARE(plTracks[0].title, QStringLiteral("One"));
    QCOMPARE(plTracks[1].title, QStringLiteral("Two"));

    const QString m3uPath = tempDir.filePath(QStringLiteral("out.m3u8"));
    QVERIFY(LibraryDatabase::exportM3U(m3uPath, plTracks));

    const auto imported = db.importM3U(m3uPath, tempDir.filePath(QStringLiteral("covers")));
    QCOMPARE(imported.size(), 2);
    QCOMPARE(imported[0].filePath, f1);
    QCOMPARE(imported[1].filePath, f2);

    QVERIFY(db.removeTrackFromPlaylist(plId, 0));
    QCOMPARE(db.playlistTracks(plId).size(), 1);
    QCOMPARE(db.playlistTracks(plId).first().title, QStringLiteral("Two"));
}

void TestMusicCore::testPlayerQueueShuffleAndRepeat() {
    PlayerController ctrl;

    Track a; a.filePath = QStringLiteral("/tmp/a.mp3"); a.title = QStringLiteral("A");
    Track b; b.filePath = QStringLiteral("/tmp/b.mp3"); b.title = QStringLiteral("B");
    Track c; c.filePath = QStringLiteral("/tmp/c.mp3"); c.title = QStringLiteral("C");

    ctrl.setQueue({a, b, c}, 0);
    QCOMPARE(ctrl.queue().size(), 3);
    QCOMPARE(ctrl.currentIndex(), 0);
    QVERIFY(ctrl.canGoNext());
    QVERIFY(!ctrl.canGoPrevious());

    ctrl.setRepeatMode(RepeatMode::RepeatAll);
    QVERIFY(ctrl.canGoPrevious());

    ctrl.moveQueueItem(0, 2);
    QCOMPARE(ctrl.currentIndex(), 2);
    QCOMPARE(ctrl.queue()[2].title, QStringLiteral("A"));

    ctrl.enqueueNext(Track{.filePath = QStringLiteral("/tmp/d.mp3"), .title = QStringLiteral("D")});
    QCOMPARE(ctrl.queue().size(), 4);
    QCOMPARE(ctrl.queue()[3].title, QStringLiteral("D"));

    ctrl.setShuffle(true);
    QVERIFY(ctrl.isShuffle());
    ctrl.removeQueueItem(2);
    QCOMPARE(ctrl.queue().size(), 3);
}

void TestMusicCore::testAudioDspBitPerfectAndEqualizer() {
    constexpr int sr = 48000;
    constexpr int ch = 2;
    constexpr size_t frames = 4096;
    constexpr double pi = 3.14159265358979323846;

    // Generate 1 kHz stereo sine wave at 0.25 amplitude
    std::vector<float> orig(frames * ch);
    for (size_t i = 0; i < frames; ++i) {
        const float s = static_cast<float>(0.25 * std::sin(2.0 * pi * 1000.0 * static_cast<double>(i) / sr));
        orig[i * 2] = s;
        orig[i * 2 + 1] = s;
    }

    auto rms = [](const std::vector<float> &buf, size_t startFrame) {
        double sumSq = 0.0;
        const size_t totalSamples = buf.size();
        const size_t startSample = startFrame * 2;
        for (size_t i = startSample; i < totalSamples; ++i) {
            sumSq += static_cast<double>(buf[i]) * static_cast<double>(buf[i]);
        }
        return std::sqrt(sumSq / static_cast<double>(totalSamples - startSample));
    };

    const double baseRms = rms(orig, 512);

    // 1. Bit-Perfect bypass MUST keep samples bit-for-bit identical even with EQ + RG + soft vol
    AudioDsp dsp;
    dsp.configure(sr, ch);
    EqualizerSettings eq;
    eq.enabled = true;
    eq.preampDb = 6.0;
    eq.bandGainsDb[5] = 9.0; // 1 kHz band
    dsp.setEqualizer(eq);
    dsp.setReplayGainDb(-5.0);
    dsp.setSoftwareVolume(0.3);
    dsp.setBypassAll(true);
    QVERIFY(!dsp.isProcessingActive());

    std::vector<float> bypassed = orig;
    dsp.processInterleavedFloat(bypassed.data(), frames);
    QCOMPARE(bypassed, orig);

    // 2. EQ boost at 1 kHz (+6 dB) should roughly double RMS (~2.0x)
    dsp.setBypassAll(false);
    dsp.setReplayGainDb(0.0);
    dsp.setSoftwareVolume(1.0);
    eq.preampDb = 0.0;
    eq.bandGainsDb.fill(0.0);
    eq.bandGainsDb[5] = 6.0; // 1 kHz
    dsp.setEqualizer(eq);
    QVERIFY(dsp.isProcessingActive());
    QVERIFY(dsp.isEqActive());

    std::vector<float> boosted = orig;
    dsp.processInterleavedFloat(boosted.data(), frames);
    const double boostedRms = rms(boosted, 512);
    QVERIFY(boostedRms > baseRms * 1.8 && boostedRms < baseRms * 2.2);

    // 3. EQ cut at 1 kHz (-6 dB) should roughly halve RMS (~0.5x)
    eq.bandGainsDb[5] = -6.0;
    dsp.setEqualizer(eq);
    dsp.resetState();
    std::vector<float> cut = orig;
    dsp.processInterleavedFloat(cut.data(), frames);
    const double cutRms = rms(cut, 512);
    QVERIFY(cutRms > baseRms * 0.42 && cutRms < baseRms * 0.58);

    // 4. Soft limiter keeps extreme boost strictly within [-1.0, 1.0]
    eq.preampDb = 12.0;
    eq.bandGainsDb[5] = 12.0;
    dsp.setEqualizer(eq);
    dsp.resetState();
    std::vector<float> hot = orig;
    dsp.processInterleavedFloat(hot.data(), frames);
    for (float v : hot) {
        QVERIFY(v >= -1.0f && v <= 1.0f);
    }

    // 5. Presets map contains standard presets
    const auto presets = AudioDsp::eqPresets();
    QVERIFY(presets.contains(QStringLiteral("Plano (Flat)")));
    QVERIFY(presets.contains(QStringLiteral("Rock")));
    QVERIFY(presets.contains(QStringLiteral("Clásica")));
}

void TestMusicCore::testLinuxHardwareProbeParsers() {
    // Real /proc/asound/card0/stream0 format from CX31993 384Khz HIFI AUDIO
    const QString cxStream0 = QStringLiteral(
        "TTGK Technology Co.,Ltd CX31993 384Khz HIFI AUDIO at usb-0000:00:14.0-2, high speed : USB Audio\n"
        "\n"
        "Playback:\n"
        "  Status: Running\n"
        "    Interface = 1\n"
        "    Altset = 1\n"
        "  Interface 1\n"
        "    Altset 1\n"
        "    Format: S16_LE\n"
        "    Channels: 2\n"
        "    Rates: 8000, 16000, 32000, 44100, 48000, 96000, 192000, 384000\n"
        "  Interface 1\n"
        "    Altset 2\n"
        "    Format: S24_3LE\n"
        "    Channels: 2\n"
        "    Rates: 8000, 16000, 32000, 44100, 48000, 96000, 192000, 384000\n"
        "  Interface 1\n"
        "    Altset 3\n"
        "    Format: S32_LE\n"
        "    Channels: 2\n"
        "    Rates: 8000, 16000, 32000, 44100, 48000, 96000, 192000, 384000\n"
        "\n"
        "Capture:\n"
        "  Interface 2\n"
        "    Format: S16_LE\n"
        "    Rates: 48000\n");

    QStringList formats;
    QList<int> rates;
    LinuxHardwareProbe::parseProcStream0(cxStream0, formats, rates);
    QCOMPARE(formats, (QStringList{QStringLiteral("S16_LE"), QStringLiteral("S24_3LE"), QStringLiteral("S32_LE")}));
    QVERIFY(rates.contains(44100));
    QVERIFY(rates.contains(192000));
    QVERIFY(rates.contains(384000));

    // Real /proc/asound/card0/pcm0p/sub0/hw_params
    const QString hwParamsRunning = QStringLiteral(
        "access: MMAP_INTERLEAVED\n"
        "format: S32_LE\n"
        "subformat: STD\n"
        "channels: 2\n"
        "rate: 44100 (44100/1)\n"
        "period_size: 1024\n"
        "buffer_size: 8192\n");

    AlsaCardInfo card;
    LinuxHardwareProbe::parseProcHwParams(hwParamsRunning, card);
    QVERIFY(card.isRunning);
    QCOMPARE(card.activeFormat, QStringLiteral("S32_LE"));
    QCOMPARE(card.activeChannels, 2);
    QCOMPARE(card.activeRate, 44100);
    QCOMPARE(card.activePeriodSize, 1024);
    QCOMPARE(card.activeBufferSize, 8192);

    LinuxHardwareProbe::parseProcHwParams(QStringLiteral("closed\n"), card);
    QVERIFY(!card.isRunning);
    QCOMPARE(card.activeRate, 0);

    // Real pw-metadata -n settings 0 clock.allowed-rates output
    const QString pwOut = QStringLiteral(
        "Found \"settings\" metadata 31\n"
        "update: id:0 key:'clock.allowed-rates' value:'[ 44100, 48000, 88200, 96000, 176400, 192000 ]' type:'Spa:String:JSON'\n");
    const QList<int> pwRates = LinuxHardwareProbe::parsePipeWireAllowedRatesOutput(pwOut);
    QCOMPARE(pwRates, (QList<int>{44100, 48000, 88200, 96000, 176400, 192000}));
}

void TestMusicCore::testWindowsWasapiHelpers() {
    // Pure cross-platform sample rate negotiation & PCM label helpers
    const QList<int> dacRates = {44100, 48000, 96000, 192000, 384000};
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(44100, dacRates), 44100);
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(96000, dacRates), 96000);
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(88200, dacRates), 96000);
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(22050, dacRates), 44100);
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(32000, dacRates), 96000); // exact 3x integer multiple
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(40000, dacRates), 44100); // nearest higher non-multiple
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(768000, dacRates), 384000);

    const QList<int> ratesWith88k = {44100, 48000, 88200, 96000, 176400, 192000};
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(44100, ratesWith88k), 44100);
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(88200, ratesWith88k), 88200);
    QCOMPARE(WindowsHardwareProbe::chooseBestSampleRate(22050, ratesWith88k), 44100);

    QCOMPARE(WindowsHardwareProbe::formatPcmSpecLabel(32, 32, true), QStringLiteral("F32_LE"));
    QCOMPARE(WindowsHardwareProbe::formatPcmSpecLabel(32, 32, false), QStringLiteral("S32_LE"));
    QCOMPARE(WindowsHardwareProbe::formatPcmSpecLabel(32, 24, false), QStringLiteral("S24_IN_32"));
    QCOMPARE(WindowsHardwareProbe::formatPcmSpecLabel(24, 24, false), QStringLiteral("S24_3LE"));
    QCOMPARE(WindowsHardwareProbe::formatPcmSpecLabel(16, 16, false), QStringLiteral("S16_LE"));

#ifdef HAVE_WINDOWS_AUDIO_ENGINE
    // Live WASAPI enumeration smoke test on Windows (should never crash even without hardware audio)
    const auto devs = WindowsHardwareProbe::enumerateDevices(false);
    for (const auto &d : devs) {
        QVERIFY(!d.id.isEmpty());
        QVERIFY(!d.friendlyName.isEmpty());
    }
#endif
}

void TestMusicCore::testFfmpegDecoderAndSoXrResampling() {
#ifndef HAVE_NATIVE_AUDIO_ENGINE
    QSKIP("Native FFmpeg/SoXR audio engine not enabled on this platform");
#else
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString wavPath = tempDir.filePath(QStringLiteral("tone_44k.wav"));

    // Write a valid 0.25-second 44.1 kHz 16-bit stereo PCM WAV file
    constexpr uint32_t sr = 44100;
    constexpr uint16_t ch = 2;
    constexpr uint16_t bits = 16;
    constexpr uint32_t numFrames = sr / 4; // 11025 frames
    constexpr uint32_t dataSize = numFrames * ch * (bits / 8);

    QFile wav(wavPath);
    QVERIFY(wav.open(QIODevice::WriteOnly));
    QDataStream ds(&wav);
    ds.setByteOrder(QDataStream::LittleEndian);
    wav.write("RIFF", 4);
    ds << static_cast<uint32_t>(36 + dataSize);
    wav.write("WAVE", 4);
    wav.write("fmt ", 4);
    ds << static_cast<uint32_t>(16);
    ds << static_cast<uint16_t>(1); // PCM
    ds << ch;
    ds << sr;
    ds << static_cast<uint32_t>(sr * ch * (bits / 8));
    ds << static_cast<uint16_t>(ch * (bits / 8));
    ds << bits;
    wav.write("data", 4);
    ds << dataSize;
    for (uint32_t i = 0; i < numFrames; ++i) {
        const int16_t s = static_cast<int16_t>(std::sin(2.0 * 3.14159265358979323846 * 440.0 * i / sr) * 16000.0);
        ds << s << s;
    }
    wav.close();

    FfmpegDecoder dec;
    QString err;
    QVERIFY2(dec.open(wavPath, &err), qPrintable(err));
    QCOMPARE(dec.info().sampleRate, 44100);
    QCOMPARE(dec.info().channels, 2);
    QCOMPARE(dec.info().bitDepth, 16);

    // Native S32 bit-exact decoding (no resampling)
    QVERIFY(dec.configureOutput(44100, 2, FfmpegDecoder::OutputFormat::Int32, ResamplerQuality::SoXrVhq, &err));
    QVERIFY(!dec.isResampling());

    std::vector<int32_t> s32Buf(2048 * 2);
    size_t totalFrames = 0;
    while (!dec.isEof()) {
        const size_t n = dec.readFramesS32(s32Buf.data(), 2048);
        totalFrames += n;
        if (n == 0) break;
    }
    QCOMPARE(totalFrames, static_cast<size_t>(numFrames));

    // Seek + SoXR VHQ resampling 44.1 kHz -> 96 kHz
    QVERIFY(dec.configureOutput(96000, 2, FfmpegDecoder::OutputFormat::Float32, ResamplerQuality::SoXrVhq, &err));
    QVERIFY(dec.isResampling());
    QVERIFY(dec.seekMs(0));

    std::vector<float> fltBuf(2048 * 2);
    size_t resampledFrames = 0;
    while (!dec.isEof()) {
        const size_t n = dec.readFramesFloat(fltBuf.data(), 2048);
        resampledFrames += n;
        if (n == 0) break;
    }
    // 0.25s at 96 kHz ~= 24000 frames
    QVERIFY(resampledFrames > 23500 && resampledFrames < 24500);
#endif
}

void TestMusicCore::testAsyncPortableSyncAndPathHelpers() {
    // Verify drive-root / POSIX-root & cross-platform path helpers
#ifdef Q_OS_WIN
    QVERIFY(LibraryDatabase::isPathUnderFolder(QStringLiteral("M:/Artist/Song.flac"), QStringLiteral("M:/")));
    QVERIFY(LibraryDatabase::isPathUnderFolder(QStringLiteral("m:/Artist/Song.flac"), QStringLiteral("M:/")));
    QVERIFY(!LibraryDatabase::isPathUnderFolder(QStringLiteral("N:/Artist/Song.flac"), QStringLiteral("M:/")));
    QVERIFY(LibraryDatabase::pathsEqual(QStringLiteral("C:/Music/A.flac"), QStringLiteral("c:/music/a.flac")));
#else
    QVERIFY(LibraryDatabase::isPathUnderFolder(QStringLiteral("/Artist/Song.flac"), QStringLiteral("/")));
    QVERIFY(LibraryDatabase::isPathUnderFolder(QStringLiteral("/mnt/usb/a.flac"), QStringLiteral("/mnt/usb")));
    QVERIFY(!LibraryDatabase::isPathUnderFolder(QStringLiteral("/mnt/usb2/a.flac"), QStringLiteral("/mnt/usb")));
#endif

    // Verify async portable DB sync flushes cleanly without blocking
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString libDir = tempDir.filePath(QStringLiteral("music"));
    QVERIFY(QDir().mkpath(libDir));
    const QString trackFile = libDir + QStringLiteral("/song.mp3");
    {
        QFile f(trackFile);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("dummy");
    }

    LibraryDatabase db;
    QVERIFY(db.open(tempDir.filePath(QStringLiteral("async_test.db"))));
    db.setAsyncPortableSync(true);
    QVERIFY(db.addLibraryFolder(libDir));

    Track t;
    t.filePath = trackFile;
    t.title = QStringLiteral("Async Track");
    t.lastModified = QFileInfo(trackFile).lastModified().toSecsSinceEpoch();
    const qint64 tid = db.upsertTrack(t);
    QVERIFY(tid > 0);
    QVERIFY(db.savePortableDatabase(libDir));

    QVERIFY(db.setFavorite(tid, true));
    QVERIFY(db.incrementPlayCount(tid));
    db.flushPendingPortableSync();

    // Import into a second DB to confirm async portable writes landed on disk
    LibraryDatabase db2;
    QVERIFY(db2.open(tempDir.filePath(QStringLiteral("verify_test.db"))));
    QVERIFY(db2.addLibraryFolder(libDir));
    QCOMPARE(db2.importPortableDatabase(libDir), 1);
    const auto imported = db2.trackByPath(trackFile);
    QVERIFY(imported.has_value());
    QVERIFY(imported->favorite);
    QCOMPARE(imported->playCount, 1);

    // Verify PlayerController path rename & media suspension helper
    PlayerController ctrl;
    Track qTrack = *imported;
    ctrl.setQueue({qTrack}, 0);
    const auto suspended = ctrl.suspendMediaForFileOperation({libDir});
    QVERIFY(suspended.wasActive);
    const QString renamedFile = libDir + QStringLiteral("/song_renamed.mp3");
    ctrl.updateRenamedPaths(trackFile, renamedFile);
    QVERIFY(ctrl.currentTrack().has_value());
    QCOMPARE(ctrl.currentTrack()->filePath, QDir::cleanPath(renamedFile));
}

void TestMusicCore::testEnglishTranslationCatalog() {
    QTranslator translator;
    QVERIFY(translator.load(QStringLiteral(":/i18n/music-player-qt_en.qm")));
    QVERIFY(QCoreApplication::installTranslator(&translator));

    Track emptyTrack;
    emptyTrack.filePath = QStringLiteral("/music/test.flac");
    QCOMPARE(emptyTrack.displayArtist(), QStringLiteral("Unknown Artist"));
    QCOMPARE(emptyTrack.displayAlbum(), QStringLiteral("Unknown Album"));
    QCOMPARE(PlayerController::sampleFormatName(QAudioFormat::Unknown), QStringLiteral("Unknown"));
    QCOMPARE(QCoreApplication::translate("music::MainWindow", "Todas las canciones"), QStringLiteral("All Songs"));
    QCOMPARE(QCoreApplication::translate("music::MainWindow", "Apariencia..."), QStringLiteral("Appearance..."));
    QCOMPARE(QCoreApplication::translate("music::MainWindow", "Color de acento:"), QStringLiteral("Accent color:"));
    QCOMPARE(QCoreApplication::translate("music::FolderBrowserWidget", "Bibliotecas"), QStringLiteral("Libraries"));
    QCOMPARE(QCoreApplication::translate("AppearanceManager", "Púrpura"), QStringLiteral("Purple"));

    QCoreApplication::removeTranslator(&translator);
}

QTEST_MAIN(TestMusicCore)
