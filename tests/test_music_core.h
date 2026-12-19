#pragma once

#include <QObject>

class TestMusicCore : public QObject {
    Q_OBJECT

private slots:
    void testLrcParserSyncedAndOffset();
    void testLrcParserPlainText();
    void testLibraryDatabaseCrudAndQueries();
    void testAlbumGroupingWithCollaborations();
    void testPlaylistsAndM3U();
    void testPlayerQueueShuffleAndRepeat();
    void testAudioDspBitPerfectAndEqualizer();
    void testLinuxHardwareProbeParsers();
    void testFfmpegDecoderAndSoXrResampling();
};
