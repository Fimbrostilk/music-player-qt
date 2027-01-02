cmake_minimum_required(VERSION 3.20)
project(music-player-qt VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if(ANDROID)
    find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Quick QuickControls2 Qml Multimedia Sql Concurrent)
else()
    find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Multimedia Sql Concurrent)
endif()

set(ENABLE_MPRIS OFF)
set(ENABLE_LINUX_AUDIO_ENGINE OFF)
set(ENABLE_NATIVE_AUDIO_ENGINE OFF)
set(HAVE_MUSIC_ENGINE_AUDIO_FLAG OFF)

if(NOT ANDROID)
    set(MUSIC_ENGINE_DIR "" CACHE PATH "Path to local music-engine checkout")
    set(MUSIC_ENGINE_AUDIO_ONLY ON CACHE BOOL "" FORCE)
    set(MUSIC_ENGINE_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(MUSIC_ENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(MUSIC_ENGINE_ENABLE_WINDOWS_AUDIO OFF CACHE BOOL "" FORCE)

    if(MUSIC_ENGINE_DIR AND EXISTS "${MUSIC_ENGINE_DIR}/CMakeLists.txt")
        add_subdirectory("${MUSIC_ENGINE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/music-engine-build")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../music-engine/CMakeLists.txt")
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../music-engine" "${CMAKE_CURRENT_BINARY_DIR}/music-engine-build")
    else()
        include(FetchContent)
        FetchContent_Declare(
            music_engine
            GIT_REPOSITORY https://github.com/Fimbrostilk/music-engine.git
            GIT_TAG v1.0.0
        )
        FetchContent_MakeAvailable(music_engine)
    endif()
    set(HAVE_MUSIC_ENGINE_AUDIO_FLAG ON)
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(Qt6 6.2 COMPONENTS DBus)
    if(Qt6DBus_FOUND)
        set(ENABLE_MPRIS ON)
    endif()
    if(ENABLE_LINUX_AUDIO_ENGINE)
        set(ENABLE_NATIVE_AUDIO_ENGINE ON)
        message(STATUS "Native Linux audiophile engine enabled via music-engine (PipeWire + ALSA Direct + FFmpeg/SoXR)")
    else()
        # Check target compile definitions propagated by music_engine_audio
        get_target_property(_me_defs music_engine_audio INTERFACE_COMPILE_DEFINITIONS)
        if(_me_defs AND "HAVE_LINUX_AUDIO_ENGINE=1" IN_LIST _me_defs)
            set(ENABLE_LINUX_AUDIO_ENGINE ON)
            set(ENABLE_NATIVE_AUDIO_ENGINE ON)
            message(STATUS "Native Linux audiophile engine enabled via music-engine (PipeWire + ALSA Direct + FFmpeg/SoXR)")
        else()
            message(STATUS "Native Linux audiophile engine disabled (missing alsa/libpipewire-0.3 dev packages)")
        endif()
    endif()
endif()

find_package(ZLIB QUIET)
find_package(taglib CONFIG QUIET)
if(TARGET TagLib::tag)
    set(TAGLIB_TARGET TagLib::tag)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)
    set(TAGLIB_TARGET PkgConfig::TAGLIB)
endif()

set(MUSIC_CORE_SOURCES
    src/models/Track.h
    src/models/Track.cpp
    src/audio/AudioConfig.h
    src/audio/AudioConfig.cpp
    src/audio/EngineAudioBridge.h
    src/audio/EngineAudioBridge.cpp
    src/core/MetadataReader.h
    src/core/MetadataReader.cpp
    src/core/LyricsParser.h
    src/core/LyricsParser.cpp
    src/core/LibraryDatabase.h
    src/core/LibraryDatabase.cpp
    src/core/LibraryScanner.h
    src/core/LibraryScanner.cpp
    src/core/PlayerController.h
    src/core/PlayerController.cpp
)

if(ENABLE_MPRIS)
    list(APPEND MUSIC_CORE_SOURCES
        src/core/MprisAdaptor.h
        src/core/MprisAdaptor.cpp
    )
endif()

# Core library (shared between Desktop GUI, Android QML GUI, and unit tests)
add_library(music_core STATIC ${MUSIC_CORE_SOURCES})

target_include_directories(music_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(music_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Multimedia
    Qt6::Sql
    Qt6::Concurrent
    ${TAGLIB_TARGET}
)

if(HAVE_MUSIC_ENGINE_AUDIO_FLAG)
    target_link_libraries(music_core PUBLIC music_engine_audio)
    target_compile_definitions(music_core PUBLIC HAVE_MUSIC_ENGINE_AUDIO=1)
endif()

if(ENABLE_MPRIS)
    target_link_libraries(music_core PUBLIC Qt6::DBus)
    target_compile_definitions(music_core PUBLIC HAVE_MPRIS=1)
endif()

if(ENABLE_NATIVE_AUDIO_ENGINE)
    target_compile_definitions(music_core PUBLIC HAVE_NATIVE_AUDIO_ENGINE=1)
endif()

if(ENABLE_LINUX_AUDIO_ENGINE)
    target_compile_definitions(music_core PUBLIC HAVE_LINUX_AUDIO_ENGINE=1)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(music_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(ANDROID)
    qt_add_executable(music-player-qt
        src/main.cpp
        src/mobile/AndroidBridge.h
        src/mobile/AndroidBridge.cpp
        src/mobile/MobileBackend.h
        src/mobile/MobileBackend.cpp
        src/mobile/mobile_qml.qrc
        resources/resources.qrc
    )

    target_link_libraries(music-player-qt PRIVATE
        music_core
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Qml
        Qt6::Multimedia
    )

    set_target_properties(music-player-qt PROPERTIES
        QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android"
        QT_ANDROID_MIN_SDK_VERSION 24
        QT_ANDROID_TARGET_SDK_VERSION 31
        QT_ANDROID_VERSION_CODE 7
        QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}"
        QT_QML_ROOT_PATH "${CMAKE_CURRENT_SOURCE_DIR}/src/mobile/qml"
    )
else()
    # Compile English translation (.ts -> .qm) when Qt6::lrelease is available,
    # otherwise fall back to the precompiled .qm bundled in resources/translations.
    find_package(Qt6 6.2 COMPONENTS LinguistTools QUIET)
    set(I18N_QRC_FILE "${CMAKE_CURRENT_SOURCE_DIR}/resources/translations/translations.qrc")
    if(TARGET Qt6::lrelease)
        set(QM_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/i18n/music-player-qt_en.qm")
        set(I18N_QRC_FILE "${CMAKE_CURRENT_BINARY_DIR}/i18n/translations.qrc")
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/i18n")
        file(WRITE "${I18N_QRC_FILE}"
            "<RCC>\n    <qresource prefix=\"/i18n\">\n        <file alias=\"music-player-qt_en.qm\">music-player-qt_en.qm</file>\n    </qresource>\n</RCC>\n")
        add_custom_command(
            OUTPUT "${QM_OUTPUT}"
            COMMAND Qt6::lrelease "${CMAKE_CURRENT_SOURCE_DIR}/resources/translations/music-player-qt_en.ts" -qm "${QM_OUTPUT}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/translations/music-player-qt_en.ts"
            COMMENT "Compiling English translation (music-player-qt_en.qm)"
        )
        add_custom_target(compile_translations DEPENDS "${QM_OUTPUT}")
        set_source_files_properties("${I18N_QRC_FILE}" PROPERTIES OBJECT_DEPENDS "${QM_OUTPUT}")
    endif()

    # Desktop GUI application (Linux / KDE Plasma)
    add_executable(music-player-qt
        src/main.cpp
        src/ui/AppearanceManager.h
        src/ui/AppearanceManager.cpp
        src/ui/ThemeIcons.h
        src/ui/ThemeIcons.cpp
        src/ui/FolderBrowserWidget.h
        src/ui/FolderBrowserWidget.cpp
        src/ui/MarqueeLabel.h
        src/ui/MarqueeLabel.cpp
        src/ui/MetadataEditorDialog.h
        src/ui/MetadataEditorDialog.cpp
        src/ui/VisualizerWidget.h
        src/ui/VisualizerWidget.cpp
        src/ui/LyricsWidget.h
        src/ui/LyricsWidget.cpp
        src/ui/MainWindow.h
        src/ui/MainWindow.cpp
        resources/resources.qrc
        ${I18N_QRC_FILE}
    )

    target_link_libraries(music-player-qt PRIVATE
        music_core
        Qt6::Widgets
        Qt6::Gui
        Qt6::Multimedia
    )

    if(TARGET compile_translations)
        add_dependencies(music-player-qt compile_translations)
    endif()

    if(ENABLE_MPRIS)
        target_link_libraries(music-player-qt PRIVATE Qt6::DBus)
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(music-player-qt PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    # Install targets
    include(GNUInstallDirs)
    install(TARGETS music-player-qt
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
    if(UNIX AND NOT APPLE)
        install(FILES resources/music-player-qt.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
        )
        install(FILES resources/app_icon.svg
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
            RENAME music-player-qt.svg
        )
    endif()

    # Unit tests
    option(BUILD_TESTING "Build unit tests" ON)
    if(BUILD_TESTING)
        enable_testing()
        find_package(Qt6 6.2 COMPONENTS Test)
        if(Qt6Test_FOUND)
            add_executable(music_tests
                tests/test_music_core.h
                tests/test_music_core.cpp
                ${I18N_QRC_FILE}
            )
            if(TARGET compile_translations)
                add_dependencies(music_tests compile_translations)
            endif()
            target_link_libraries(music_tests PRIVATE
                music_core
                Qt6::Test
            )
            add_test(NAME music_core_tests COMMAND music_tests)
        endif()
    endif()
endif()
