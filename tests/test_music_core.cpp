#include "test_music_core.h"

#include "core/LibraryDatabase.h"
#include "core/LyricsParser.h"
#include "core/PlayerController.h"
#include "models/Track.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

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

QTEST_MAIN(TestMusicCore)
