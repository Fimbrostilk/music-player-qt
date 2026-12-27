#pragma once

#include <QObject>

class TestMusicCore : public QObject {
    Q_OBJECT

private slots:
    void testLrcParserSyncedAndOffset();
    void testLrcParserPlainText();
    void testLibraryDatabaseCrudAndQueries();
    void testPortableLibraryDatabaseAcrossComputers();
    void testOfflineLibraryFolderPreservesData();
    void testMetadataWriteAndDatabasePathRename();
    void testAsyncPortableSyncAndPathHelpers();
    void testEnglishTranslationCatalog();
    void testAlbumGroupingWithCollaborations();
    void testPlaylistsAndM3U();
    void testPlayerQueueShuffleAndRepeat();
    void testAudioDspBitPerfectAndEqualizer();
    void testLinuxHardwareProbeParsers();
    void testWindowsWasapiHelpers();
    void testFfmpegDecoderAndSoXrResampling();
};
