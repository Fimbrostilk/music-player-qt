import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: root
    visible: true
    width: 412
    height: 732
    title: "Music Player Qt"
    color: "#0b0e14"

    readonly property color bgDark: "#0b0e14"
    readonly property color cardColor: "#151a24"
    readonly property color cardElevated: "#1e2534"
    readonly property color borderSubtle: "#283246"
    readonly property color accentPrimary: "#8b5cf6"
    readonly property color accentSecondary: "#38bdf8"
    readonly property color textPrimary: "#f1f5f9"
    readonly property color textSecondary: "#94a3b8"
    readonly property color dangerColor: "#ef4444"

    property int currentTab: 0
    property int exploreSubMode: 0 // 0 = Albums, 1 = Artists
    property int playerSubMode: 0  // 0 = Cover+Visualizer, 1 = Lyrics, 2 = Queue
    property bool searchVisible: false
    property int contextTrackRow: -1
    property string contextTrackTitle: ""
    property string browsePath: "/storage/emulated/0"
    property bool playlistDialogForQueue: false
    property string toastText: ""

    Connections {
        target: backend
        function onToastMessage(msg) {
            root.toastText = msg
            toastTimer.restart()
        }
        function onVisualizerUpdated() {
            if (root.currentTab === 3 && root.playerSubMode === 0) {
                visCanvas.requestPaint()
            }
        }
        function onActiveLyricChanged() {
            if (backend.activeLyricIndex >= 0 && lyricsListView.count > backend.activeLyricIndex) {
                lyricsListView.positionViewAtIndex(backend.activeLyricIndex, ListView.Center)
            }
        }
    }

    Timer {
        id: toastTimer
        interval: 3000
        onTriggered: root.toastText = ""
    }

    // ==================== HEADER ====================
    header: Rectangle {
        height: headerCol.implicitHeight
        color: root.cardColor

        ColumnLayout {
            id: headerCol
            width: parent.width
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: 56
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                spacing: 8

                // Back button when filtered by artist/album/playlist on Songs tab
                Rectangle {
                    visible: root.currentTab === 0 && backend.filterMode !== "all"
                    Layout.preferredWidth: 38
                    Layout.preferredHeight: 38
                    radius: 19
                    color: backArea.pressed ? root.cardElevated : "transparent"

                    Text {
                        anchors.centerIn: parent
                        text: "←"
                        color: root.textPrimary
                        font.pixelSize: 22
                        font.bold: true
                    }
                    MouseArea {
                        id: backArea
                        anchors.fill: parent
                        onClicked: backend.showAllTracks()
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1

                    Text {
                        Layout.fillWidth: true
                        text: root.currentTab === 0 ? backend.viewTitle
                            : root.currentTab === 1 ? "Explorar biblioteca"
                            : root.currentTab === 2 ? "Playlists"
                            : "Ahora suena"
                        color: root.textPrimary
                        font.pixelSize: 19
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: root.currentTab === 0
                        text: backend.trackCount + " pista(s)"
                        color: root.textSecondary
                        font.pixelSize: 12
                    }
                }

                // Search button
                Rectangle {
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 40
                    radius: 20
                    color: root.searchVisible ? root.accentPrimary : (searchBtnArea.pressed ? root.cardElevated : "transparent")

                    Text {
                        anchors.centerIn: parent
                        text: "🔍"
                        font.pixelSize: 17
                    }
                    MouseArea {
                        id: searchBtnArea
                        anchors.fill: parent
                        onClicked: {
                            root.searchVisible = !root.searchVisible
                            if (!root.searchVisible) {
                                searchInput.text = ""
                                backend.searchQuery = ""
                            } else {
                                searchInput.forceActiveFocus()
                            }
                        }
                    }
                }

                // Folders button
                Rectangle {
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 40
                    radius: 20
                    color: folderBtnArea.pressed ? root.cardElevated : "transparent"

                    Text {
                        anchors.centerIn: parent
                        text: "📁"
                        font.pixelSize: 18
                    }
                    MouseArea {
                        id: folderBtnArea
                        anchors.fill: parent
                        onClicked: folderPopup.open()
                    }
                }

                // Rescan button
                Rectangle {
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 40
                    radius: 20
                    color: rescanBtnArea.pressed ? root.cardElevated : "transparent"

                    Text {
                        anchors.centerIn: parent
                        text: "↻"
                        color: backend.scanning ? root.accentSecondary : root.textPrimary
                        font.pixelSize: 21
                        font.bold: true
                    }
                    MouseArea {
                        id: rescanBtnArea
                        anchors.fill: parent
                        onClicked: backend.rescanLibrary()
                    }
                }
            }

            // Expandable Search Input
            Rectangle {
                visible: root.searchVisible
                Layout.fillWidth: true
                Layout.preferredHeight: 48
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                Layout.bottomMargin: 8
                radius: 12
                color: root.cardElevated
                border.color: root.borderSubtle
                border.width: 1

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 10
                    spacing: 8

                    TextField {
                        id: searchInput
                        Layout.fillWidth: true
                        placeholderText: "Buscar título, artista o álbum..."
                        placeholderTextColor: root.textSecondary
                        color: root.textPrimary
                        font.pixelSize: 15
                        background: Item {}
                        onTextChanged: backend.searchQuery = text
                    }

                    Text {
                        visible: searchInput.text.length > 0
                        text: "✕"
                        color: root.textSecondary
                        font.pixelSize: 16
                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -8
                            onClicked: {
                                searchInput.text = ""
                                backend.searchQuery = ""
                            }
                        }
                    }
                }
            }

            // Scan progress bar
            Rectangle {
                visible: backend.scanning
                Layout.fillWidth: true
                Layout.preferredHeight: 30
                color: "#141d2e"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    spacing: 10

                    Text {
                        Layout.fillWidth: true
                        text: backend.scanStatus
                        color: root.accentSecondary
                        font.pixelSize: 12
                        elide: Text.ElideMiddle
                    }
                    Text {
                        text: Math.round(backend.scanProgress * 100) + "%"
                        color: root.textPrimary
                        font.pixelSize: 12
                        font.bold: true
                    }
                }

                Rectangle {
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    height: 2
                    width: parent.width * Math.max(0.05, backend.scanProgress)
                    color: root.accentSecondary
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: root.borderSubtle
            }
        }
    }

    // ==================== MAIN BODY ====================
    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Permission banner if storage access not granted yet
        Rectangle {
            visible: !backend.hasStoragePermission
            Layout.fillWidth: true
            Layout.margins: 12
            Layout.preferredHeight: 86
            radius: 14
            color: "#221a3a"
            border.color: root.accentPrimary
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.margins: 14
                spacing: 12

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 3
                    Text {
                        text: "Permiso de música requerido"
                        color: root.textPrimary
                        font.pixelSize: 15
                        font.bold: true
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "Permite leer el almacenamiento para escanear tus canciones."
                        color: root.textSecondary
                        font.pixelSize: 12
                        wrapMode: Text.WordWrap
                    }
                }

                Rectangle {
                    Layout.preferredWidth: 98
                    Layout.preferredHeight: 40
                    radius: 10
                    color: root.accentPrimary

                    Text {
                        anchors.centerIn: parent
                        text: "Permitir"
                        color: "#ffffff"
                        font.pixelSize: 14
                        font.bold: true
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: backend.requestStoragePermission()
                    }
                }
            }
        }

        // Pages Container (anchor-based instead of StackLayout to avoid Qt 6.4 QQuickStackLayout + dynamic Repeater crash)
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // ---------------- TAB 0: TRACKS ----------------
            ColumnLayout {
                anchors.fill: parent
                visible: root.currentTab === 0
                spacing: 0

                // Play All / Shuffle row
                RowLayout {
                    visible: backend.trackCount > 0
                    Layout.fillWidth: true
                    Layout.topMargin: 10
                    Layout.bottomMargin: 6
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    spacing: 10

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 42
                        radius: 12
                        color: playAllArea.pressed ? Qt.darker(root.accentPrimary, 1.2) : root.accentPrimary

                        Text {
                            anchors.centerIn: parent
                            text: "Reproducir todo"
                            color: "#ffffff"
                            font.pixelSize: 14
                            font.bold: true
                        }
                        MouseArea {
                            id: playAllArea
                            anchors.fill: parent
                            onClicked: backend.playAll(false)
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 42
                        radius: 12
                        color: shufAllArea.pressed ? root.borderSubtle : root.cardElevated
                        border.color: root.borderSubtle
                        border.width: 1

                        Text {
                            anchors.centerIn: parent
                            text: "Aleatorio"
                            color: root.textPrimary
                            font.pixelSize: 14
                            font.bold: true
                        }
                        MouseArea {
                            id: shufAllArea
                            anchors.fill: parent
                            onClicked: backend.playAll(true)
                        }
                    }
                }

                // Empty state
                Item {
                    visible: backend.trackCount === 0
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ColumnLayout {
                        anchors.centerIn: parent
                        width: parent.width * 0.82
                        spacing: 12

                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: "🎵"
                            font.pixelSize: 46
                        }
                        Text {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            text: "Aún no hay canciones en esta vista"
                            color: root.textPrimary
                            font.pixelSize: 17
                            font.bold: true
                            wrapMode: Text.WordWrap
                        }
                        Text {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            text: "Toca el botón 📁 arriba para elegir tus carpetas de música (ej. Music o Download) y escanearlas."
                            color: root.textSecondary
                            font.pixelSize: 13
                            wrapMode: Text.WordWrap
                        }
                        Rectangle {
                            Layout.alignment: Qt.AlignHCenter
                            Layout.preferredWidth: 190
                            Layout.preferredHeight: 44
                            radius: 12
                            color: root.accentPrimary

                            Text {
                                anchors.centerIn: parent
                                text: "📁  Elegir carpetas"
                                color: "#ffffff"
                                font.pixelSize: 14
                                font.bold: true
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: folderPopup.open()
                            }
                        }
                    }
                }

                // Tracks ListView
                ListView {
                    id: tracksListView
                    visible: backend.trackCount > 0
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.tracksModel

                    delegate: Rectangle {
                        width: tracksListView.width
                        height: 68
                        color: trackTap.pressed ? root.cardElevated : (model.isCurrent ? "#1a1730" : "transparent")

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 8
                            spacing: 12

                            // Thumbnail
                            Rectangle {
                                Layout.preferredWidth: 48
                                Layout.preferredHeight: 48
                                radius: 10
                                color: root.cardElevated
                                clip: true

                                Image {
                                    anchors.fill: parent
                                    visible: model.coverUrl !== ""
                                    source: model.coverUrl
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                }
                                Text {
                                    anchors.centerIn: parent
                                    visible: model.coverUrl === ""
                                    text: model.isCurrent ? "▶" : "♪"
                                    color: model.isCurrent ? root.accentSecondary : root.textSecondary
                                    font.pixelSize: 20
                                    font.bold: true
                                }
                            }

                            // Title & Artist
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 3

                                Text {
                                    Layout.fillWidth: true
                                    text: (model.isCurrent ? "▶ " : "") + model.title
                                    color: model.isCurrent ? root.accentSecondary : root.textPrimary
                                    font.pixelSize: 15
                                    font.bold: model.isCurrent
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: model.artist + " • " + model.album
                                    color: root.textSecondary
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                            }

                            Text {
                                text: model.duration
                                color: root.textSecondary
                                font.pixelSize: 12
                            }

                            // Favorite heart button
                            Item {
                                Layout.preferredWidth: 36
                                Layout.preferredHeight: 48
                                z: 2

                                Text {
                                    anchors.centerIn: parent
                                    text: model.favorite ? "♥" : "♡"
                                    color: model.favorite ? "#f43f5e" : root.textSecondary
                                    font.pixelSize: 20
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.toggleTrackFavorite(index)
                                }
                            }

                            // Track menu button (3 crisp vector dots — no missing font glyph on Android 7)
                            Item {
                                Layout.preferredWidth: 36
                                Layout.preferredHeight: 48
                                z: 2

                                Column {
                                    anchors.centerIn: parent
                                    spacing: 4
                                    Repeater {
                                        model: 3
                                        Rectangle {
                                            width: 4
                                            height: 4
                                            radius: 2
                                            color: root.textSecondary
                                        }
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: {
                                        root.contextTrackRow = index
                                        root.contextTrackTitle = model.title
                                        trackMenuPopup.open()
                                    }
                                }
                            }
                        }

                        MouseArea {
                            id: trackTap
                            anchors.fill: parent
                            anchors.rightMargin: 76
                            onClicked: backend.playTrackAt(index)
                        }

                        Rectangle {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.leftMargin: 72
                            height: 1
                            color: "#161d2b"
                        }
                    }
                }
            }

            // ---------------- TAB 1: EXPLORE (ALBUMS / ARTISTS) ----------------
            ColumnLayout {
                anchors.fill: parent
                visible: root.currentTab === 1
                spacing: 8

                // Segmented switcher (static items — never destroyed on count updates)
                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 10
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    spacing: 8

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 40
                        radius: 10
                        color: root.exploreSubMode === 0 ? root.accentPrimary : root.cardElevated

                        Text {
                            anchors.centerIn: parent
                            text: "Álbumes (" + backend.albums.length + ")"
                            color: root.exploreSubMode === 0 ? "#ffffff" : root.textSecondary
                            font.pixelSize: 14
                            font.bold: true
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.exploreSubMode = 0
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 40
                        radius: 10
                        color: root.exploreSubMode === 1 ? root.accentPrimary : root.cardElevated

                        Text {
                            anchors.centerIn: parent
                            text: "Artistas (" + backend.artists.length + ")"
                            color: root.exploreSubMode === 1 ? "#ffffff" : root.textSecondary
                            font.pixelSize: 14
                            font.bold: true
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.exploreSubMode = 1
                        }
                    }
                }

                // Albums Grid
                GridView {
                    id: albumsGrid
                    visible: root.exploreSubMode === 0
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: 10
                    Layout.rightMargin: 10
                    clip: true
                    cellWidth: Math.floor((width - 4) / 2)
                    cellHeight: cellWidth + 54
                    model: backend.albums

                    delegate: Item {
                        width: albumsGrid.cellWidth
                        height: albumsGrid.cellHeight

                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: 5
                            radius: 14
                            color: albArea.pressed ? root.cardElevated : root.cardColor
                            border.color: root.borderSubtle
                            border.width: 1

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 8
                                spacing: 6

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    radius: 10
                                    color: root.cardElevated
                                    clip: true

                                    Image {
                                        anchors.fill: parent
                                        visible: modelData.coverUrl !== ""
                                        source: modelData.coverUrl
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                    }
                                    Text {
                                        anchors.centerIn: parent
                                        visible: modelData.coverUrl === ""
                                        text: "💿"
                                        font.pixelSize: 38
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.album
                                    color: root.textPrimary
                                    font.pixelSize: 14
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.artist + " • " + modelData.trackCount + " pistas"
                                    color: root.textSecondary
                                    font.pixelSize: 11
                                    elide: Text.ElideRight
                                }
                            }

                            MouseArea {
                                id: albArea
                                anchors.fill: parent
                                onClicked: {
                                    backend.showAlbumTracks(modelData.album, modelData.artist)
                                    root.currentTab = 0
                                }
                            }
                        }
                    }
                }

                // Artists List
                ListView {
                    visible: root.exploreSubMode === 1
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.artists

                    delegate: Rectangle {
                        width: ListView.view.width
                        height: 64
                        color: artArea.pressed ? root.cardElevated : "transparent"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            spacing: 12

                            Rectangle {
                                Layout.preferredWidth: 44
                                Layout.preferredHeight: 44
                                radius: 22
                                color: root.cardElevated

                                Text {
                                    anchors.centerIn: parent
                                    text: modelData.artist.length > 0 ? modelData.artist.charAt(0).toUpperCase() : "?"
                                    color: root.accentSecondary
                                    font.pixelSize: 18
                                    font.bold: true
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.artist
                                    color: root.textPrimary
                                    font.pixelSize: 15
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Text {
                                    text: modelData.trackCount + " canciones • " + modelData.albumCount + " álbum(es)"
                                    color: root.textSecondary
                                    font.pixelSize: 12
                                }
                            }

                            Text {
                                text: "›"
                                color: root.textSecondary
                                font.pixelSize: 22
                            }
                        }

                        MouseArea {
                            id: artArea
                            anchors.fill: parent
                            onClicked: {
                                backend.showArtistTracks(modelData.artist)
                                root.currentTab = 0
                            }
                        }
                    }
                }
            }

            // ---------------- TAB 2: PLAYLISTS ----------------
            ColumnLayout {
                anchors.fill: parent
                visible: root.currentTab === 2
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 12
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    spacing: 10

                    // Favorites shortcut card
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 50
                        radius: 12
                        color: "#2a1626"
                        border.color: "#f43f5e"
                        border.width: 1

                        Text {
                            anchors.centerIn: parent
                            text: "♥  Mis Favoritos"
                            color: "#fda4af"
                            font.pixelSize: 15
                            font.bold: true
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                backend.showFavorites()
                                root.currentTab = 0
                            }
                        }
                    }

                    // Create new playlist
                    Rectangle {
                        Layout.preferredWidth: 145
                        Layout.preferredHeight: 50
                        radius: 12
                        color: root.accentPrimary

                        Text {
                            anchors.centerIn: parent
                            text: "+ Nueva playlist"
                            color: "#ffffff"
                            font.pixelSize: 14
                            font.bold: true
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                root.playlistDialogForQueue = false
                                newPlaylistInput.text = ""
                                newPlaylistPopup.open()
                            }
                        }
                    }
                }

                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.playlists

                    delegate: Rectangle {
                        width: ListView.view.width
                        height: 64
                        color: plTap.pressed ? root.cardElevated : "transparent"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 12
                            spacing: 12

                            Rectangle {
                                Layout.preferredWidth: 44
                                Layout.preferredHeight: 44
                                radius: 10
                                color: root.cardElevated

                                Text {
                                    anchors.centerIn: parent
                                    text: "☰"
                                    color: root.accentPrimary
                                    font.pixelSize: 18
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.name
                                    color: root.textPrimary
                                    font.pixelSize: 15
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Text {
                                    text: modelData.trackCount + " pista(s)"
                                    color: root.textSecondary
                                    font.pixelSize: 12
                                }
                            }

                            Rectangle {
                                Layout.preferredWidth: 38
                                Layout.preferredHeight: 38
                                radius: 19
                                color: root.cardElevated
                                z: 2

                                Text {
                                    anchors.centerIn: parent
                                    text: "▶"
                                    color: root.accentSecondary
                                    font.pixelSize: 14
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.playPlaylist(modelData.id)
                                }
                            }

                            Rectangle {
                                Layout.preferredWidth: 38
                                Layout.preferredHeight: 38
                                radius: 19
                                color: "transparent"
                                z: 2

                                Text {
                                    anchors.centerIn: parent
                                    text: "✕"
                                    color: root.dangerColor
                                    font.pixelSize: 16
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.deletePlaylist(modelData.id)
                                }
                            }
                        }

                        MouseArea {
                            id: plTap
                            anchors.fill: parent
                            anchors.rightMargin: 96
                            onClicked: {
                                backend.showPlaylistTracks(modelData.id, modelData.name)
                                root.currentTab = 0
                            }
                        }
                    }
                }
            }

            // ---------------- TAB 3: NOW PLAYING (COVER / LYRICS / QUEUE) ----------------
            ColumnLayout {
                anchors.fill: parent
                visible: root.currentTab === 3
                spacing: 8

                // Sub-mode switcher: Carátula | Letras | Cola (static items — never destroyed when queue length changes!)
                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 10
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    spacing: 8

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 36
                        radius: 18
                        color: root.playerSubMode === 0 ? root.accentPrimary : root.cardElevated

                        Text {
                            anchors.centerIn: parent
                            text: "Carátula"
                            color: root.playerSubMode === 0 ? "#ffffff" : root.textSecondary
                            font.pixelSize: 13
                            font.bold: true
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.playerSubMode = 0
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 36
                        radius: 18
                        color: root.playerSubMode === 1 ? root.accentPrimary : root.cardElevated

                        Text {
                            anchors.centerIn: parent
                            text: "Letras"
                            color: root.playerSubMode === 1 ? "#ffffff" : root.textSecondary
                            font.pixelSize: 13
                            font.bold: true
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.playerSubMode = 1
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 36
                        radius: 18
                        color: root.playerSubMode === 2 ? root.accentPrimary : root.cardElevated

                        Text {
                            anchors.centerIn: parent
                            text: "Cola (" + backend.queueItems.length + ")"
                            color: root.playerSubMode === 2 ? "#ffffff" : root.textSecondary
                            font.pixelSize: 13
                            font.bold: true
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.playerSubMode = 2
                        }
                    }
                }

                // Middle area container (anchor-based instead of StackLayout)
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    // Sub-page 0: Cover + Visualizer + Metadata
                    ColumnLayout {
                        anchors.fill: parent
                        visible: root.playerSubMode === 0
                        spacing: 6

                        // Responsive Cover Art container (auto-fits remaining vertical space)
                        Item {
                            id: coverHolder
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: 110

                            readonly property real boxSize: Math.max(100, Math.min(width * 0.68, height - 8))

                            Rectangle {
                                anchors.centerIn: parent
                                width: coverHolder.boxSize
                                height: coverHolder.boxSize
                                radius: 18
                                color: root.cardColor
                                border.color: root.borderSubtle
                                border.width: 1
                                clip: true

                                Image {
                                    anchors.fill: parent
                                    visible: backend.currentCoverUrl !== ""
                                    source: backend.currentCoverUrl
                                    fillMode: Image.PreserveAspectCrop
                                }
                                Text {
                                    anchors.centerIn: parent
                                    visible: backend.currentCoverUrl === ""
                                    text: "♪"
                                    color: root.accentPrimary
                                    font.pixelSize: 58
                                    font.bold: true
                                }
                            }
                        }

                        // Live Visualizer Canvas
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.leftMargin: 18
                            Layout.rightMargin: 18
                            Layout.preferredHeight: 68
                            radius: 12
                            color: root.cardColor
                            border.color: root.borderSubtle
                            border.width: 1

                            Canvas {
                                id: visCanvas
                                anchors.fill: parent
                                anchors.margins: 8

                                onPaint: {
                                    var ctx = getContext("2d")
                                    ctx.clearRect(0, 0, width, height)
                                    var mode = backend.visualizerMode

                                    if (mode === 0 || mode === 2) {
                                        var bars = backend.spectrumBars
                                        var n = bars.length
                                        if (n > 0) {
                                            var gap = 3
                                            var bw = Math.max(2, (width - gap * (n - 1)) / n)
                                            var grad = ctx.createLinearGradient(0, height, 0, 0)
                                            grad.addColorStop(0, "#7c3aed")
                                            grad.addColorStop(1, "#38bdf8")
                                            ctx.fillStyle = grad
                                            for (var i = 0; i < n; ++i) {
                                                var bh = Math.max(3, bars[i] * height)
                                                ctx.fillRect(i * (bw + gap), height - bh, bw, bh)
                                            }
                                        }
                                    }

                                    if (mode === 1 || mode === 2) {
                                        var wf = backend.waveformPoints
                                        if (wf.length > 1) {
                                            ctx.strokeStyle = mode === 2 ? "#e2e8f0" : "#38bdf8"
                                            ctx.lineWidth = 2
                                            ctx.beginPath()
                                            var mid = height * 0.5
                                            for (var j = 0; j < wf.length; ++j) {
                                                var x = (width * j) / (wf.length - 1)
                                                var y = mid - wf[j] * (height * 0.44)
                                                if (j === 0) ctx.moveTo(x, y)
                                                else ctx.lineTo(x, y)
                                            }
                                            ctx.stroke()
                                        }
                                    }
                                }
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                anchors.margins: 6
                                text: backend.visualizerMode === 0 ? "Espectro"
                                    : backend.visualizerMode === 1 ? "Onda" : "Espectro + Onda"
                                color: root.textSecondary
                                font.pixelSize: 10
                            }

                            MouseArea {
                                anchors.fill: parent
                                onClicked: backend.cycleVisualizerMode()
                            }

                            // Optional permission pill if RECORD_AUDIO not granted yet
                            Rectangle {
                                visible: !backend.hasVisualizerPermission
                                anchors.centerIn: parent
                                width: 205
                                height: 32
                                radius: 16
                                color: "#cc1e2534"
                                border.color: root.accentSecondary
                                border.width: 1

                                Text {
                                    anchors.centerIn: parent
                                    text: "Activar espectro en vivo"
                                    color: root.accentSecondary
                                    font.pixelSize: 12
                                    font.bold: true
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.requestVisualizerPermission()
                                }
                            }
                        }

                        // Track Info + Favorite Heart
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 10

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 3

                                Text {
                                    Layout.fillWidth: true
                                    text: backend.currentTitle
                                    color: root.textPrimary
                                    font.pixelSize: 20
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: backend.currentArtist + (backend.currentAlbum !== "" ? " • " + backend.currentAlbum : "")
                                    color: root.accentSecondary
                                    font.pixelSize: 14
                                    elide: Text.ElideRight
                                }
                                Text {
                                    visible: backend.currentTech !== ""
                                    text: backend.currentTech
                                    color: root.textSecondary
                                    font.pixelSize: 11
                                }
                            }

                            Rectangle {
                                Layout.preferredWidth: 44
                                Layout.preferredHeight: 44
                                radius: 22
                                color: root.cardElevated

                                Text {
                                    anchors.centerIn: parent
                                    text: backend.currentFavorite ? "♥" : "♡"
                                    color: backend.currentFavorite ? "#f43f5e" : root.textSecondary
                                    font.pixelSize: 22
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.toggleCurrentFavorite()
                                }
                            }
                        }
                    }

                    // Sub-page 1: Synced Lyrics
                    Item {
                        anchors.fill: parent
                        visible: root.playerSubMode === 1

                        ListView {
                            id: lyricsListView
                            visible: backend.hasLyrics && backend.isLyricsSynced
                            anchors.fill: parent
                            anchors.margins: 14
                            clip: true
                            spacing: 12
                            model: backend.lyricsLines

                            delegate: Rectangle {
                                width: lyricsListView.width
                                height: lyricLbl.implicitHeight + 12
                                radius: 10
                                color: index === backend.activeLyricIndex ? "#228b5cf6" : "transparent"

                                Text {
                                    id: lyricLbl
                                    anchors.centerIn: parent
                                    width: parent.width - 20
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WordWrap
                                    text: modelData.text
                                    color: index === backend.activeLyricIndex ? "#ffffff" : root.textSecondary
                                    font.pixelSize: index === backend.activeLyricIndex ? 18 : 15
                                    font.bold: index === backend.activeLyricIndex
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.seek(modelData.timeMs)
                                }
                            }
                        }

                        Flickable {
                            visible: backend.hasLyrics && !backend.isLyricsSynced
                            anchors.fill: parent
                            anchors.margins: 16
                            contentHeight: plainLyricText.implicitHeight
                            clip: true

                            Text {
                                id: plainLyricText
                                width: parent.width
                                text: backend.plainLyrics
                                color: root.textPrimary
                                font.pixelSize: 15
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.WordWrap
                            }
                        }

                        Text {
                            visible: !backend.hasLyrics
                            anchors.centerIn: parent
                            width: parent.width * 0.78
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.WordWrap
                            text: "No se encontraron letras (.lrc / .txt o etiquetas incrustadas) para esta pista."
                            color: root.textSecondary
                            font.pixelSize: 14
                        }
                    }

                    // Sub-page 2: Playback Queue
                    ColumnLayout {
                        anchors.fill: parent
                        visible: root.playerSubMode === 2
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
                            spacing: 8

                            Rectangle {
                                Layout.preferredWidth: 155
                                Layout.preferredHeight: 36
                                radius: 10
                                color: root.cardElevated

                                Text {
                                    anchors.centerIn: parent
                                    text: "Guardar en playlist"
                                    color: root.textPrimary
                                    font.pixelSize: 12
                                    font.bold: true
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: {
                                        root.playlistDialogForQueue = true
                                        newPlaylistInput.text = ""
                                        newPlaylistPopup.open()
                                    }
                                }
                            }

                            Item { Layout.fillWidth: true }

                            Rectangle {
                                Layout.preferredWidth: 90
                                Layout.preferredHeight: 36
                                radius: 10
                                color: "#2d161e"

                                Text {
                                    anchors.centerIn: parent
                                    text: "Limpiar"
                                    color: "#fca5a5"
                                    font.pixelSize: 12
                                    font.bold: true
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.clearQueue()
                                }
                            }
                        }

                        ListView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: backend.queueItems

                            delegate: Rectangle {
                                width: ListView.view.width
                                height: 56
                                color: modelData.isCurrent ? "#1e1a36" : "transparent"

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 14
                                    anchors.rightMargin: 10
                                    spacing: 8

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2
                                        Text {
                                            Layout.fillWidth: true
                                            text: (modelData.isCurrent ? "▶ " : (index + 1) + ". ") + modelData.title
                                            color: modelData.isCurrent ? root.accentSecondary : root.textPrimary
                                            font.pixelSize: 14
                                            font.bold: modelData.isCurrent
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: modelData.artist + " • " + modelData.duration
                                            color: root.textSecondary
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }

                                    Text {
                                        text: "↑"
                                        color: root.textSecondary
                                        font.pixelSize: 18
                                        z: 2
                                        MouseArea {
                                            anchors.fill: parent
                                            anchors.margins: -8
                                            onClicked: if (index > 0) backend.moveQueueItem(index, index - 1)
                                        }
                                    }
                                    Text {
                                        text: "↓"
                                        color: root.textSecondary
                                        font.pixelSize: 18
                                        z: 2
                                        MouseArea {
                                            anchors.fill: parent
                                            anchors.margins: -8
                                            onClicked: if (index + 1 < backend.queueItems.length) backend.moveQueueItem(index, index + 1)
                                        }
                                    }
                                    Text {
                                        text: "✕"
                                        color: root.dangerColor
                                        font.pixelSize: 16
                                        z: 2
                                        MouseArea {
                                            anchors.fill: parent
                                            anchors.margins: -8
                                            onClicked: backend.removeQueueIndex(index)
                                        }
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    anchors.rightMargin: 95
                                    onClicked: backend.playQueueIndex(index)
                                }
                            }
                        }
                    }
                }

                // Transport Bar (Seek + Vector Transport Buttons)
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 18
                    Layout.rightMargin: 18
                    Layout.bottomMargin: 8
                    spacing: 2

                    Slider {
                        id: seekSlider
                        Layout.fillWidth: true
                        Layout.preferredHeight: 32
                        from: 0
                        to: Math.max(1, backend.durationMs)
                        value: pressed ? value : backend.positionMs
                        onMoved: {
                            if (!pressed) backend.seek(value)
                        }
                        onPressedChanged: {
                            if (!pressed) backend.seek(value)
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: backend.formattedPosition
                            color: root.textSecondary
                            font.pixelSize: 12
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: backend.formattedDuration
                            color: root.textSecondary
                            font.pixelSize: 12
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 2
                        spacing: 14

                        Item { Layout.fillWidth: true }

                        // Shuffle pill
                        Rectangle {
                            Layout.preferredWidth: 42
                            Layout.preferredHeight: 36
                            radius: 18
                            color: backend.shuffle ? "#2d2356" : "transparent"
                            border.color: backend.shuffle ? root.accentPrimary : "transparent"
                            border.width: 1

                            Text {
                                anchors.centerIn: parent
                                text: "ALEA"
                                color: backend.shuffle ? root.accentSecondary : root.textSecondary
                                font.pixelSize: 10
                                font.bold: true
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: backend.toggleShuffle()
                            }
                        }

                        // Previous (crisp vector bar + triangle)
                        Rectangle {
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            radius: 24
                            color: prevArea.pressed ? root.cardElevated : root.cardColor

                            Canvas {
                                anchors.centerIn: parent
                                width: 20
                                height: 20
                                onPaint: {
                                    var ctx = getContext("2d")
                                    ctx.clearRect(0, 0, width, height)
                                    ctx.fillStyle = "#f1f5f9"
                                    ctx.fillRect(2, 3, 3, 14)
                                    ctx.beginPath()
                                    ctx.moveTo(17, 3)
                                    ctx.lineTo(6, 10)
                                    ctx.lineTo(17, 17)
                                    ctx.closePath()
                                    ctx.fill()
                                }
                            }
                            MouseArea {
                                id: prevArea
                                anchors.fill: parent
                                onClicked: backend.previous()
                            }
                        }

                        // Play / Pause main circular button (crisp vector icon)
                        Rectangle {
                            Layout.preferredWidth: 62
                            Layout.preferredHeight: 62
                            radius: 31
                            color: playArea.pressed ? Qt.darker(root.accentPrimary, 1.2) : root.accentPrimary

                            Item {
                                anchors.centerIn: parent
                                width: 24
                                height: 24

                                // Pause bars
                                Row {
                                    visible: backend.playing
                                    anchors.centerIn: parent
                                    spacing: 6
                                    Rectangle { width: 5; height: 20; radius: 2; color: "#ffffff" }
                                    Rectangle { width: 5; height: 20; radius: 2; color: "#ffffff" }
                                }

                                // Play triangle
                                Canvas {
                                    visible: !backend.playing
                                    anchors.fill: parent
                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.clearRect(0, 0, width, height)
                                        ctx.fillStyle = "#ffffff"
                                        ctx.beginPath()
                                        ctx.moveTo(5, 2)
                                        ctx.lineTo(22, 12)
                                        ctx.lineTo(5, 22)
                                        ctx.closePath()
                                        ctx.fill()
                                    }
                                }
                            }
                            MouseArea {
                                id: playArea
                                anchors.fill: parent
                                onClicked: backend.togglePlayPause()
                            }
                        }

                        // Next (crisp vector triangle + bar)
                        Rectangle {
                            Layout.preferredWidth: 48
                            Layout.preferredHeight: 48
                            radius: 24
                            color: nextArea.pressed ? root.cardElevated : root.cardColor

                            Canvas {
                                anchors.centerIn: parent
                                width: 20
                                height: 20
                                onPaint: {
                                    var ctx = getContext("2d")
                                    ctx.clearRect(0, 0, width, height)
                                    ctx.fillStyle = "#f1f5f9"
                                    ctx.beginPath()
                                    ctx.moveTo(3, 3)
                                    ctx.lineTo(14, 10)
                                    ctx.lineTo(3, 17)
                                    ctx.closePath()
                                    ctx.fill()
                                    ctx.fillRect(15, 3, 3, 14)
                                }
                            }
                            MouseArea {
                                id: nextArea
                                anchors.fill: parent
                                onClicked: backend.next()
                            }
                        }

                        // Repeat pill
                        Rectangle {
                            Layout.preferredWidth: 42
                            Layout.preferredHeight: 36
                            radius: 18
                            color: backend.repeatMode !== 0 ? "#2d2356" : "transparent"
                            border.color: backend.repeatMode !== 0 ? root.accentPrimary : "transparent"
                            border.width: 1

                            Text {
                                anchors.centerIn: parent
                                text: backend.repeatMode === 2 ? "REP1" : "REP"
                                color: backend.repeatMode !== 0 ? root.accentSecondary : root.textSecondary
                                font.pixelSize: 10
                                font.bold: true
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: backend.cycleRepeatMode()
                            }
                        }

                        Item { Layout.fillWidth: true }
                    }
                }
            }
        }
    }

    // ==================== FOOTER (MINI PLAYER + BOTTOM NAV) ====================
    // Wrapped in plain Item + Column (not ColumnLayout) to avoid Qt 6.4 QQuickApplicationWindowPrivate::relayout crash
    footer: Item {
        height: footerCol.height

        Column {
            id: footerCol
            width: parent.width
            spacing: 0

            // Floating Mini Player when not on Tab 3
            Rectangle {
                visible: root.currentTab !== 3 && backend.hasCurrentTrack
                width: parent.width
                height: 62
                color: "#181f2e"

            // Thin progress bar on top
            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                height: 2
                width: backend.durationMs > 0 ? parent.width * (backend.positionMs / backend.durationMs) : 0
                color: root.accentSecondary
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 10
                spacing: 10

                Rectangle {
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    radius: 8
                    color: root.cardElevated
                    clip: true

                    Image {
                        anchors.fill: parent
                        visible: backend.currentCoverUrl !== ""
                        source: backend.currentCoverUrl
                        fillMode: Image.PreserveAspectCrop
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: backend.currentCoverUrl === ""
                        text: "🎵"
                        font.pixelSize: 20
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        Layout.fillWidth: true
                        text: backend.currentTitle
                        color: root.textPrimary
                        font.pixelSize: 14
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: backend.currentArtist
                        color: root.textSecondary
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }

                Rectangle {
                    Layout.preferredWidth: 42
                    Layout.preferredHeight: 42
                    radius: 21
                    color: root.accentPrimary
                    z: 2

                    Row {
                        visible: backend.playing
                        anchors.centerIn: parent
                        spacing: 4
                        Rectangle { width: 4; height: 14; radius: 1.5; color: "#ffffff" }
                        Rectangle { width: 4; height: 14; radius: 1.5; color: "#ffffff" }
                    }
                    Canvas {
                        visible: !backend.playing
                        anchors.centerIn: parent
                        width: 16
                        height: 16
                        onPaint: {
                            var ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            ctx.fillStyle = "#ffffff"
                            ctx.beginPath()
                            ctx.moveTo(3, 2)
                            ctx.lineTo(14, 8)
                            ctx.lineTo(3, 14)
                            ctx.closePath()
                            ctx.fill()
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: backend.togglePlayPause()
                    }
                }

                Rectangle {
                    Layout.preferredWidth: 38
                    Layout.preferredHeight: 38
                    radius: 19
                    color: "transparent"
                    z: 2

                    Canvas {
                        anchors.centerIn: parent
                        width: 16
                        height: 16
                        onPaint: {
                            var ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            ctx.fillStyle = "#f1f5f9"
                            ctx.beginPath()
                            ctx.moveTo(2, 2)
                            ctx.lineTo(11, 8)
                            ctx.lineTo(2, 14)
                            ctx.closePath()
                            ctx.fill()
                            ctx.fillRect(12, 2, 2.5, 12)
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: backend.next()
                    }
                }
            }

            MouseArea {
                anchors.fill: parent
                anchors.rightMargin: 96
                onClicked: root.currentTab = 3
            }
        }

        // Bottom Navigation Bar
        Rectangle {
            width: parent.width
            height: 58
            color: root.cardColor

            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: root.borderSubtle
            }

            RowLayout {
                anchors.fill: parent
                spacing: 0

                Repeater {
                    model: [
                        { icon: "♪", label: "Canciones" },
                        { icon: "◉", label: "Explorar" },
                        { icon: "☰", label: "Playlists" },
                        { icon: "♫", label: "Sonando" }
                    ]
                    delegate: Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 2

                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: modelData.icon
                                color: root.currentTab === index ? root.accentSecondary : root.textSecondary
                                font.pixelSize: 18
                                font.bold: root.currentTab === index
                            }
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: modelData.label
                                color: root.currentTab === index ? root.textPrimary : root.textSecondary
                                font.pixelSize: 11
                                font.bold: root.currentTab === index
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: root.currentTab = index
                        }
                    }
                }
            }
        }
        }
    }

    // ==================== TOAST OVERLAY ====================
    Rectangle {
        visible: root.toastText !== ""
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 10
        width: Math.min(parent.width - 32, toastLbl.implicitWidth + 28)
        height: 40
        radius: 20
        color: "#ee1e293b"
        border.color: root.accentSecondary
        border.width: 1
        z: 100

        Text {
            id: toastLbl
            anchors.centerIn: parent
            text: root.toastText
            color: "#ffffff"
            font.pixelSize: 13
            elide: Text.ElideRight
        }
    }

    // ==================== POPUPS ====================

    // Track Context Action Sheet
    Popup {
        id: trackMenuPopup
        modal: true
        x: 16
        y: (root.height - height) / 2
        width: root.width - 32
        padding: 16
        background: Rectangle {
            color: root.cardColor
            radius: 16
            border.color: root.borderSubtle
            border.width: 1
        }

        ColumnLayout {
            width: parent.width
            spacing: 8

            Text {
                Layout.fillWidth: true
                text: root.contextTrackTitle
                color: root.textPrimary
                font.pixelSize: 16
                font.bold: true
                elide: Text.ElideRight
            }

            Repeater {
                model: [
                    { label: "▶  Reproducir a continuación", action: "next" },
                    { label: "➕  Añadir al final de la cola", action: "queue" },
                    { label: "☰  Añadir a una playlist...", action: "playlist" }
                ]
                delegate: Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 44
                    radius: 10
                    color: root.cardElevated

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: 14
                        text: modelData.label
                        color: root.textPrimary
                        font.pixelSize: 14
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            trackMenuPopup.close()
                            if (modelData.action === "next") backend.enqueueTrackNext(root.contextTrackRow)
                            else if (modelData.action === "queue") backend.enqueueTrackLast(root.contextTrackRow)
                            else if (modelData.action === "playlist") pickPlaylistPopup.open()
                        }
                    }
                }
            }

            Rectangle {
                visible: backend.filterMode === "playlist"
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                radius: 10
                color: "#2d161e"

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: 14
                    text: "✕  Quitar de esta playlist"
                    color: "#fca5a5"
                    font.pixelSize: 14
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        trackMenuPopup.close()
                        backend.removeTrackFromCurrentPlaylist(root.contextTrackRow)
                    }
                }
            }
        }
    }

    // Pick Playlist Popup
    Popup {
        id: pickPlaylistPopup
        modal: true
        x: 20
        y: (root.height - height) / 2
        width: root.width - 40
        padding: 16
        background: Rectangle {
            color: root.cardColor
            radius: 16
            border.color: root.borderSubtle
            border.width: 1
        }

        ColumnLayout {
            width: parent.width
            spacing: 8

            Text {
                text: "Elegir playlist"
                color: root.textPrimary
                font.pixelSize: 16
                font.bold: true
            }

            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(220, contentHeight)
                clip: true
                spacing: 6
                model: backend.playlists

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 44
                    radius: 10
                    color: root.cardElevated

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        text: modelData.name + " (" + modelData.trackCount + ")"
                        color: root.textPrimary
                        font.pixelSize: 14
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            backend.addTrackToPlaylist(root.contextTrackRow, modelData.id)
                            pickPlaylistPopup.close()
                        }
                    }
                }
            }
        }
    }

    // New Playlist Popup
    Popup {
        id: newPlaylistPopup
        modal: true
        x: 24
        y: (root.height - height) / 2
        width: root.width - 48
        padding: 16
        background: Rectangle {
            color: root.cardColor
            radius: 16
            border.color: root.borderSubtle
            border.width: 1
        }

        ColumnLayout {
            width: parent.width
            spacing: 12

            Text {
                text: root.playlistDialogForQueue ? "Guardar cola como playlist" : "Nueva playlist"
                color: root.textPrimary
                font.pixelSize: 16
                font.bold: true
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                radius: 10
                color: root.cardElevated

                TextField {
                    id: newPlaylistInput
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    placeholderText: "Nombre de la playlist..."
                    placeholderTextColor: root.textSecondary
                    color: root.textPrimary
                    font.pixelSize: 15
                    background: Item {}
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 42
                    radius: 10
                    color: root.cardElevated
                    Text {
                        anchors.centerIn: parent
                        text: "Cancelar"
                        color: root.textSecondary
                        font.pixelSize: 14
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: newPlaylistPopup.close()
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 42
                    radius: 10
                    color: root.accentPrimary
                    Text {
                        anchors.centerIn: parent
                        text: "Guardar"
                        color: "#ffffff"
                        font.pixelSize: 14
                        font.bold: true
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            var n = newPlaylistInput.text.trim()
                            if (n.length > 0) {
                                if (root.playlistDialogForQueue) backend.saveQueueAsPlaylist(n)
                                else backend.createPlaylist(n)
                                newPlaylistPopup.close()
                            }
                        }
                    }
                }
            }
        }
    }

    // Folder Manager & Built-in Storage Browser Popup
    Popup {
        id: folderPopup
        modal: true
        x: 12
        y: 36
        width: root.width - 24
        height: root.height - 72
        padding: 14
        background: Rectangle {
            color: root.cardColor
            radius: 18
            border.color: root.borderSubtle
            border.width: 1
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    text: "Carpetas de música"
                    color: root.textPrimary
                    font.pixelSize: 17
                    font.bold: true
                }
                Text {
                    text: "✕"
                    color: root.textSecondary
                    font.pixelSize: 20
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -8
                        onClicked: folderPopup.close()
                    }
                }
            }

            // Quick add buttons for standard Android folders
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 38
                    radius: 10
                    color: root.cardElevated
                    Text {
                        anchors.centerIn: parent
                        text: "+ /sdcard/Music"
                        color: root.accentSecondary
                        font.pixelSize: 12
                        font.bold: true
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: backend.addMusicFolder("/storage/emulated/0/Music")
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 38
                    radius: 10
                    color: root.cardElevated
                    Text {
                        anchors.centerIn: parent
                        text: "+ /sdcard/Download"
                        color: root.accentSecondary
                        font.pixelSize: 12
                        font.bold: true
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: backend.addMusicFolder("/storage/emulated/0/Download")
                    }
                }
            }

            Text {
                text: "Carpetas registradas:"
                color: root.textSecondary
                font.pixelSize: 12
            }

            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(110, Math.max(40, contentHeight))
                clip: true
                spacing: 4
                model: backend.libraryFolders

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 36
                    radius: 8
                    color: root.cardElevated

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        Text {
                            Layout.fillWidth: true
                            text: modelData
                            color: root.textPrimary
                            font.pixelSize: 12
                            elide: Text.ElideMiddle
                        }
                        Text {
                            text: "Quitar"
                            color: root.dangerColor
                            font.pixelSize: 12
                            font.bold: true
                            MouseArea {
                                anchors.fill: parent
                                onClicked: backend.removeMusicFolder(modelData)
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: root.borderSubtle
            }

            // Built-in folder navigator
            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Rectangle {
                    Layout.preferredWidth: 36
                    Layout.preferredHeight: 34
                    radius: 8
                    color: root.cardElevated
                    Text {
                        anchors.centerIn: parent
                        text: "↑"
                        color: root.textPrimary
                        font.pixelSize: 16
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: root.browsePath = backend.parentFolder(root.browsePath)
                    }
                }

                Text {
                    Layout.fillWidth: true
                    text: root.browsePath
                    color: root.textSecondary
                    font.pixelSize: 11
                    elide: Text.ElideLeft
                }

                Rectangle {
                    Layout.preferredWidth: 116
                    Layout.preferredHeight: 34
                    radius: 8
                    color: root.accentPrimary
                    Text {
                        anchors.centerIn: parent
                        text: "+ Añadir actual"
                        color: "#ffffff"
                        font.pixelSize: 12
                        font.bold: true
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: backend.addMusicFolder(root.browsePath)
                    }
                }
            }

            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 4
                model: backend.listSubfolders(root.browsePath)

                delegate: Rectangle {
                    width: ListView.view.width
                    height: 42
                    radius: 8
                    color: subArea.pressed ? root.borderSubtle : root.cardElevated

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 8
                        Text {
                            text: "📁"
                            font.pixelSize: 16
                        }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.name
                            color: root.textPrimary
                            font.pixelSize: 14
                            elide: Text.ElideRight
                        }
                        Text {
                            text: "+ Añadir"
                            color: root.accentSecondary
                            font.pixelSize: 12
                            font.bold: true
                            z: 2
                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -6
                                onClicked: backend.addMusicFolder(modelData.path)
                            }
                        }
                    }

                    MouseArea {
                        id: subArea
                        anchors.fill: parent
                        anchors.rightMargin: 70
                        onClicked: root.browsePath = modelData.path
                    }
                }
            }
        }
    }
}
