import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Dialogs

ApplicationWindow {
    id: win
    width: 960
    height: 680
    minimumWidth: 640
    minimumHeight: 460
    visible: true
    title: "MusicRip"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool busy: backend.status === "scanning" || backend.status === "ripping" || backend.status === "burning" || backend.status === "updating"

    readonly property bool textFocused: deviceField.activeFocus || albumNameField.activeFocus || burnDeviceField.activeFocus

    Shortcut {
        sequence: "Space"
        enabled: !win.busy && !win.textFocused
        onActivated: primaryAction()
    }
    Shortcut {
        sequence: "?"
        enabled: !win.textFocused
        onActivated: help.opened ? help.close() : help.open()
    }
    Shortcut {
        sequence: "Q"
        enabled: !win.textFocused
        onActivated: Qt.quit()
    }
    Shortcut {
        sequence: "1"
        enabled: !win.busy && !win.textFocused
        onActivated: backend.setMode("rip")
    }
    Shortcut {
        sequence: "2"
        enabled: !win.busy && !win.textFocused
        onActivated: {
            backend.setMode("burn");
            backend.refreshAlbums();
        }
    }
    Shortcut {
        sequence: "3"
        enabled: !win.textFocused
        onActivated: backend.setMode("player")
    }

    function primaryAction() {
        if (backend.mode === "burn") {
            backend.startBurn();
        } else if (backend.mode === "player") {
            backend.togglePlayPause();
        } else if (backend.hasTracks()) {
            backend.startRip();
        } else {
            backend.scan();
        }
    }

    function formatTime(seconds) {
        var total = Math.floor(seconds);
        var m = Math.floor(total / 60);
        var s = total % 60;
        return m + ":" + (s < 10 ? "0" : "") + s;
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Label {
            id: versionNote
            objectName: "versionNote"
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.topMargin: 26
            anchors.rightMargin: 26
            text: qsTr("Version %1").arg(backend.currentVersion)
            color: theme.colors.muted
            font.pixelSize: 11
        }

        RowLayout {
            id: tabRow
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: 20
            spacing: 10

            Button {
                objectName: "tabRip"
                text: qsTr("Rip")
                highlighted: backend.mode === "rip"
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                onClicked: backend.setMode("rip")
            }
            Button {
                objectName: "tabBurn"
                text: qsTr("Burn")
                highlighted: backend.mode === "burn"
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                onClicked: {
                    backend.setMode("burn");
                    backend.refreshAlbums();
                }
            }
            Button {
                objectName: "tabPlayer"
                text: qsTr("Player")
                highlighted: backend.mode === "player"
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                onClicked: {
                    backend.setMode("player");
                    backend.refreshAlbums();
                }
            }
        }

        Item {
            id: panelsArea
            anchors.top: tabRow.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: progressArea.top
            anchors.topMargin: 14
            anchors.leftMargin: 20
            anchors.rightMargin: 20
            anchors.bottomMargin: 10

            Item {
                id: ripPanel
                objectName: "ripPanel"
                anchors.fill: parent
                visible: backend.mode === "rip"

                Item {
                    id: deviceRow
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Device")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        TextField {
                            id: deviceField
                            objectName: "device"
                            Layout.fillWidth: true
                            text: backend.device
                            placeholderText: "/dev/sr0"
                            onTextChanged: backend.setDevice(text)
                            Material.roundedScale: theme.radius
                        }
                        Button {
                            objectName: "refreshButton"
                            text: qsTr("Refresh")
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: backend.refreshDevices()
                        }
                    }
                }

                Item {
                    id: albumRow
                    anchors.top: deviceRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.topMargin: 14
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Album")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        TextField {
                            id: albumNameField
                            objectName: "albumName"
                            Layout.fillWidth: true
                            text: backend.albumName
                            placeholderText: qsTr("Album title")
                            onTextChanged: backend.setAlbumName(text)
                            Material.roundedScale: theme.radius
                        }
                    }
                }

                Item {
                    id: outputFolderRow
                    anchors.top: albumRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.topMargin: 14
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Where to rip to")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        TextField {
                            id: outputFolderField
                            objectName: "outputFolder"
                            Layout.fillWidth: true
                            text: backend.outputFolder
                            onTextChanged: backend.setOutputFolder(text)
                            Material.roundedScale: theme.radius
                        }
                        Button {
                            objectName: "browseButton"
                            text: qsTr("Browse")
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: outputFolderDialog.open()
                        }
                    }
                }

                Item {
                    id: formatRow
                    anchors.top: outputFolderRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.topMargin: 14
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Format")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        Button {
                            objectName: "formatFlac"
                            text: "FLAC"
                            highlighted: backend.format === "flac"
                            Material.roundedScale: theme.radius
                            font.pixelSize: 14
                            onClicked: backend.setFormat("flac")
                        }
                        Button {
                            objectName: "formatMp3"
                            text: "MP3"
                            highlighted: backend.format === "mp3"
                            Material.roundedScale: theme.radius
                            font.pixelSize: 14
                            onClicked: backend.setFormat("mp3")
                        }
                        Item { Layout.fillWidth: true }
                        Button {
                            objectName: "scanButton"
                            text: qsTr("Scan")
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: backend.scan()
                        }
                        Button {
                            objectName: "ripButton"
                            text: qsTr("Rip")
                            highlighted: true
                            enabled: backend.tracks.length > 0 && !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: backend.startRip()
                        }
                    }
                }

                Item {
                    id: mp3QualityRow
                    objectName: "mp3QualityRow"
                    anchors.top: formatRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.topMargin: 14
                    height: backend.format === "mp3" ? 48 : 0
                    clip: true
                    visible: height > 0
                    property var qualityLabels: [qsTr("High"), qsTr("Standard"), qsTr("Low")]
                    property var qualityValues: ["high", "standard", "low"]
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("MP3 quality")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        ComboBox {
                            id: mp3QualitySelector
                            objectName: "mp3Quality"
                            Layout.fillWidth: true
                            model: mp3QualityRow.qualityLabels
                            currentIndex: mp3QualityRow.qualityValues.indexOf(backend.mp3Quality)
                            enabled: !win.busy
                            onActivated: function(index) {
                                if (index >= 0 && index < mp3QualityRow.qualityValues.length)
                                    backend.setMp3Quality(mp3QualityRow.qualityValues[index]);
                            }
                            Material.roundedScale: theme.radius
                        }
                    }
                }

                Item {
                    id: metadataPanel
                    objectName: "metadataPanel"
                    anchors.top: mp3QualityRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.topMargin: 12
                    height: backend.mode === "rip" && backend.tracks.length > 0 && backend.metadataState !== "dismissed" ? 46 : 0
                    clip: true
                    visible: height > 0

                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            id: metadataInfo
                            objectName: "metadataInfo"
                            Layout.fillWidth: true
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                            wrapMode: Text.WordWrap
                            visible: backend.metadataState === "searching" || backend.metadataState === "found" || backend.metadataState === "none" || backend.metadataState === "applied"
                            text: backend.metadataState === "searching"
                                  ? qsTr("Looking up MusicBrainz…")
                                : backend.metadataState === "found"
                                  ? qsTr("Detected: ") + backend.metadataArtist + " — " + backend.metadataAlbum
                                : backend.metadataState === "none"
                                  ? qsTr("No match found — enter the album name manually")
                                : qsTr("Applied") + ": " + backend.metadataArtist + " — " + backend.metadataAlbum
                        }
                        Button {
                            objectName: "metadataButton"
                            text: qsTr("Find release info")
                            visible: backend.metadataState === "idle"
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: backend.detectMetadata()
                        }
                        Button {
                            objectName: "useMetadataButton"
                            text: qsTr("Use")
                            highlighted: true
                            visible: backend.metadataState === "found"
                            Material.roundedScale: theme.radius
                            onClicked: backend.useMetadata()
                        }
                        Button {
                            objectName: "skipMetadataButton"
                            text: qsTr("Skip")
                            visible: backend.metadataState === "found"
                            Material.roundedScale: theme.radius
                            onClicked: backend.skipMetadata()
                        }
                    }
                }

                FolderDialog {
                    id: outputFolderDialog
                    objectName: "outputFolderDialog"
                    title: qsTr("Choose where to rip to")
                    currentFolder: Qt.resolvedUrl("file://" + backend.outputFolder)
                    onAccepted: backend.setOutputFolder(String(selectedFolder).replace("file://", ""))
                }

                ListView {
                    objectName: "trackList"
                    anchors.top: metadataPanel.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.topMargin: 12
                    visible: backend.tracks.length > 0
                    clip: true
                    model: backend.tracks
                    delegate: Label {
                        text: {
                            var title = backend.trackTitles[modelData.number - 1];
                            return title && title.length > 0
                                   ? modelData.number + ".  " + title + "  (" + win.formatTime(modelData.seconds) + ")"
                                   : modelData.number + ".  " + win.formatTime(modelData.seconds);
                        }
                        width: ListView.view ? ListView.view.width : 600
                        height: 22
                        verticalAlignment: Text.AlignVCenter
                        horizontalAlignment: Text.AlignLeft
                        color: theme.foreground
                        font.pixelSize: 13
                        font.family: "monospace"
                    }
                }
            }

            Item {
                id: burnPanel
                objectName: "burnPanel"
                anchors.fill: parent
                visible: backend.mode === "burn"

                Item {
                    id: burnDeviceRow
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Device")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        TextField {
                            id: burnDeviceField
                            objectName: "burnDevice"
                            Layout.fillWidth: true
                            text: backend.device
                            placeholderText: "/dev/sr0"
                            onTextChanged: backend.setDevice(text)
                            Material.roundedScale: theme.radius
                        }
                        Button {
                            objectName: "refreshBurnButton"
                            text: qsTr("Refresh")
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: backend.refreshDevices()
                        }
                    }
                }

                Item {
                    id: burnAlbumRow
                    anchors.top: burnDeviceRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.topMargin: 14
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Album")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        ComboBox {
                            id: albumsSelector
                            objectName: "albumsSelector"
                            Layout.fillWidth: true
                            model: backend.albums
                            onActivated: function(index) {
                                if (index >= 0 && index < backend.albumDetails.length)
                                    backend.setAlbumFolder(backend.albumDetails[index].path);
                                else
                                    backend.setAlbumFolder("");
                            }
                            Material.roundedScale: theme.radius
                        }
                        Button {
                            objectName: "refreshAlbumsButton"
                            text: qsTr("Refresh")
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: backend.refreshAlbums()
                        }
                    }
                }

                Item {
                    id: burnSpeedRow
                    anchors.top: burnAlbumRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.topMargin: 14
                    height: 48
                    property var speedLabels: [qsTr("Auto"), "4x", "8x", "16x", "32x"]
                    property var speedValues: ["auto", "4x", "8x", "16x", "32x"]
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Speed")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        ComboBox {
                            id: burnSpeedSelector
                            objectName: "burnSpeed"
                            Layout.fillWidth: true
                            model: burnSpeedRow.speedLabels
                            currentIndex: burnSpeedRow.speedValues.indexOf(backend.burnSpeed)
                            enabled: !win.busy
                            onActivated: function(index) {
                                if (index >= 0 && index < burnSpeedRow.speedValues.length)
                                    backend.setBurnSpeed(burnSpeedRow.speedValues[index]);
                            }
                            Material.roundedScale: theme.radius
                        }
                    }
                }

                Item {
                    id: burnActionRow
                    anchors.top: burnSpeedRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.topMargin: 14
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            objectName: "albumInfo"
                            Layout.preferredWidth: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                            text: albumsSelector.currentIndex >= 0 && albumsSelector.currentIndex < backend.albumDetails.length
                                  ? qsTr("%Ln tracks", "", backend.albumDetails[albumsSelector.currentIndex].trackCount)
                                  : ""
                        }
                        Label {
                            objectName: "albumFit"
                            Layout.fillWidth: true
                            verticalAlignment: Text.AlignVCenter
                            font.pixelSize: 13
                            color: (albumsSelector.currentIndex >= 0 && albumsSelector.currentIndex < backend.albumDetails.length && backend.albumFolder !== "")
                                   ? backend.albumDuration < 0 ? theme.colors.muted
                                   : backend.albumFit === "fits" ? theme.colors.green
                                   : theme.colors.red
                                   : theme.colors.muted
                            text: (albumsSelector.currentIndex >= 0 && albumsSelector.currentIndex < backend.albumDetails.length && backend.albumFolder !== "")
                                  ? backend.albumDuration < 0 ? qsTr("Checking the disk…")
                                  : win.formatTime(backend.albumDuration) + " — " + (backend.albumFit === "fits" ? qsTr("fits on a CD") : qsTr("too big for one CD"))
                                  : ""
                        }
                        Button {
                            objectName: "burnButton"
                            text: qsTr("Burn")
                            highlighted: true
                            enabled: backend.albumFolder !== "" && !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: backend.startBurn()
                        }
                    }
                }

                Item {
                    id: burnTracksArea
                    objectName: "burnTracks"
                    anchors.top: burnActionRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.topMargin: 10

                    Label {
                        id: burnTracksHeading
                        objectName: "burnTracksHeading"
                        text: qsTr("Tracks to burn")
                        color: theme.colors.muted
                        font.pixelSize: 12
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                    }

                    Label {
                        objectName: "burnTracksEmpty"
                        visible: backend.burnOrder.length === 0
                        anchors.top: burnTracksHeading.bottom
                        anchors.topMargin: 8
                        anchors.left: parent.left
                        anchors.right: parent.right
                        text: backend.albumFolder === ""
                              ? qsTr("No album selected")
                              : qsTr("No audio tracks found in the album")
                        color: theme.colors.muted
                        font.pixelSize: 13
                    }

                    ListView {
                        objectName: "burnTrackList"
                        visible: backend.burnOrder.length > 0
                        anchors.top: burnTracksHeading.bottom
                        anchors.topMargin: 24
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        clip: true
                        model: backend.burnOrder
                        delegate: RowLayout {
                            width: ListView.view ? ListView.view.width : 600
                            height: 34
                            spacing: 8
                            Label {
                                text: (index + 1).toString()
                                width: 24
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                                color: theme.colors.muted
                                font.pixelSize: 12
                                font.family: "monospace"
                            }
                            Label {
                                Layout.fillWidth: true
                                text: {
                                    var parts = modelData.split("/");
                                    var name = parts[parts.length - 1];
                                    var dur = backend.durationFor(modelData);
                                    return dur >= 0 ? name + "  (" + win.formatTime(dur) + ")" : name;
                                }
                                color: theme.foreground
                                font.pixelSize: 13
                                font.family: "monospace"
                                elide: Text.ElideRight
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                            }
                            Button {
                                objectName: "burnTrackUp"
                                text: "▲"
                                width: 34
                                height: 26
                                enabled: index >= 0 && index > 0 && !win.busy
                                Material.roundedScale: theme.radius
                                onClicked: backend.moveBurnTrack(index, index - 1)
                            }
                            Button {
                                objectName: "burnTrackDown"
                                text: "▼"
                                width: 34
                                height: 26
                                enabled: index >= 0 && index < backend.burnOrder.length - 1 && !win.busy
                                Material.roundedScale: theme.radius
                                onClicked: backend.moveBurnTrack(index, index + 1)
                            }
                        }
                    }
                }
            }

            Item {
                id: playerPanel
                objectName: "playerPanel"
                anchors.fill: parent
                visible: backend.mode === "player"

                Item {
                    id: playerAlbumRow
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Album")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 13
                        }
                        ComboBox {
                            id: playerAlbumsSelector
                            objectName: "playerAlbumsSelector"
                            Layout.fillWidth: true
                            model: backend.albums
                            onActivated: function(index) {
                                if (index >= 0 && index < backend.albumDetails.length)
                                    backend.setAlbumFolder(backend.albumDetails[index].path);
                                else
                                    backend.setAlbumFolder("");
                            }
                            Material.roundedScale: theme.radius
                        }
                        Button {
                            objectName: "playerRefreshButton"
                            text: qsTr("Refresh")
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: backend.refreshAlbums()
                        }
                    }
                }

                Item {
                    id: playerControlsRow
                    anchors.top: playerAlbumRow.bottom
                    anchors.topMargin: 12
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 56
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Item { Layout.fillWidth: true }
                        Button {
                            objectName: "playerShuffleButton"
                            text: backend.playerShuffle ? qsTr("Shuffle on") : qsTr("Shuffle off")
                            highlighted: backend.playerShuffle
                            enabled: backend.playerTracks.length > 1
                            Material.roundedScale: theme.radius
                            onClicked: backend.togglePlayerShuffle()
                        }
                        Button {
                            objectName: "playerPreviousButton"
                            text: qsTr("Previous")
                            enabled: backend.playerTracks.length > 0 && backend.playerState !== "stopped"
                            Material.roundedScale: theme.radius
                            onClicked: backend.previousTrack()
                        }
                        Button {
                            objectName: "playerPlayPauseButton"
                            text: backend.playerState === "playing" ? qsTr("Pause") : qsTr("Play")
                            highlighted: true
                            enabled: backend.playerTracks.length > 0
                            Material.roundedScale: theme.radius
                            onClicked: backend.togglePlayPause()
                        }
                        Button {
                            objectName: "playerStopButton"
                            text: qsTr("Stop")
                            enabled: backend.playerState !== "stopped"
                            Material.roundedScale: theme.radius
                            onClicked: backend.stop()
                        }
                        Button {
                            objectName: "playerNextButton"
                            text: qsTr("Next")
                            enabled: backend.playerTracks.length > 0 && backend.playerState !== "stopped"
                            Material.roundedScale: theme.radius
                            onClicked: backend.nextTrack()
                        }
                        Button {
                            objectName: "playerRepeatButton"
                            text: backend.playerRepeat === "all" ? qsTr("Repeat: all")
                                  : backend.playerRepeat === "one" ? qsTr("Repeat: one")
                                  : qsTr("Repeat: off")
                            highlighted: backend.playerRepeat !== "off"
                            enabled: backend.playerTracks.length > 0
                            Material.roundedScale: theme.radius
                            onClicked: backend.cyclePlayerRepeat()
                        }
                        Item { Layout.fillWidth: true }
                    }
                }

                Item {
                    id: playerSeekRow
                    anchors.top: playerControlsRow.bottom
                    anchors.topMargin: 12
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 36
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: win.formatTime(backend.playerPosition)
                            color: theme.colors.muted
                            font.pixelSize: 13
                            font.family: "monospace"
                        }
                        Slider {
                            id: playerSeekSlider
                            objectName: "playerSeek"
                            Layout.fillWidth: true
                            from: 0
                            to: Math.max(backend.playerDuration, 1)
                            stepSize: 0.01
                            value: backend.playerPosition
                            enabled: backend.playerDuration > 0 && backend.playerState !== "stopped"
                            onMoved: backend.setPlayerPosition(value)
                        }
                        Label {
                            text: win.formatTime(backend.playerDuration)
                            color: theme.colors.muted
                            font.pixelSize: 13
                            font.family: "monospace"
                        }
                    }
                }

                Item {
                    id: playerVolumeRow
                    anchors.top: playerSeekRow.bottom
                    anchors.topMargin: 10
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 36
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Volume")
                            color: theme.colors.muted
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            font.pixelSize: 13
                        }
                        Slider {
                            id: playerVolumeSlider
                            objectName: "playerVolume"
                            Layout.fillWidth: true
                            from: 0
                            to: 1
                            stepSize: 0.01
                            value: backend.playerVolume
                            onMoved: backend.setPlayerVolume(value)
                        }
                        Button {
                            objectName: "playerMuteButton"
                            text: backend.playerMuted ? qsTr("Unmute") : qsTr("Mute")
                            highlighted: backend.playerMuted
                            Material.roundedScale: theme.radius
                            onClicked: backend.togglePlayerMute()
                        }
                    }
                }

                Item {
                    id: playerTracksArea
                    anchors.top: playerVolumeRow.bottom
                    anchors.topMargin: 10
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: backend.playerError !== "" ? playerErrorLabel.top : parent.bottom

                    Label {
                        id: playerTracksHeading
                        text: qsTr("Tracks")
                        color: theme.colors.muted
                        font.pixelSize: 12
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                    }

                    Label {
                        objectName: "playerTracksEmpty"
                        visible: backend.playerTracks.length === 0
                        anchors.top: playerTracksHeading.bottom
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        verticalAlignment: Text.AlignVCenter
                        horizontalAlignment: Text.AlignHCenter
                        text: backend.albumFolder === ""
                              ? qsTr("No album selected")
                              : qsTr("No audio tracks found in the album")
                        color: theme.colors.muted
                        font.pixelSize: 13
                    }

                    ListView {
                        objectName: "playerTrackList"
                        visible: backend.playerTracks.length > 0
                        anchors.top: playerTracksHeading.bottom
                        anchors.topMargin: 24
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        clip: true
                        model: backend.playerTracks
                        delegate: RowLayout {
                            width: ListView.view ? ListView.view.width : 600
                            height: 32
                            spacing: 8
                            Label {
                                text: (index + 1).toString()
                                width: 24
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                                color: theme.colors.muted
                                font.pixelSize: 12
                                font.family: "monospace"
                            }
                            Label {
                                Layout.fillWidth: true
                                text: {
                                    var parts = modelData.split("/");
                                    var name = parts[parts.length - 1];
                                    var dur = backend.durationFor(modelData);
                                    return dur >= 0 ? name + "  (" + win.formatTime(dur) + ")" : name;
                                }
                                color: index === backend.playerIndex
                                      ? theme.colors.accent
                                      : theme.foreground
                                font.pixelSize: 13
                                font.family: "monospace"
                                elide: Text.ElideRight
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                            }
                            Button {
                                objectName: "playerTrackButton"
                                text: index === backend.playerIndex && backend.playerState === "playing"
                                      ? qsTr("Playing")
                                      : qsTr("Play")
                                highlighted: index === backend.playerIndex
                                Material.roundedScale: theme.radius
                                onClicked: backend.goToTrack(index)
                            }
                        }
                    }
                }

                Label {
                    id: playerErrorLabel
                    objectName: "playerErrorLabel"
                    visible: backend.playerError !== ""
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    text: backend.playerError
                    color: theme.colors.red
                    font.pixelSize: 12
                    wrapMode: Text.WordWrap
                }
            }
        }

        Item {
            id: progressArea
            objectName: "progressArea"
            anchors.bottom: statusRow.top
            anchors.bottomMargin: 10
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 20
            anchors.rightMargin: 20
            height: 12
            visible: win.busy

            ProgressBar {
                id: progressBar
                objectName: "progressBar"
                anchors.fill: parent
                indeterminate: backend.status === "scanning"
                value: backend.progress
                Material.roundedScale: theme.radius
            }
        }

        RowLayout {
            id: statusRow
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottomMargin: 20
            anchors.leftMargin: 20
            anchors.rightMargin: 20
            anchors.topMargin: 0
            spacing: 12
            height: 44

            Label {
                id: statusLabel
                objectName: "status"
                Layout.fillWidth: true
                verticalAlignment: Text.AlignVCenter
                horizontalAlignment: Text.AlignHCenter
                text: backend.statusText
                color: backend.status === "error" ? theme.colors.red : theme.colors.muted
                font.pixelSize: 13
                wrapMode: Text.WordWrap
            }
            Button {
                objectName: "updateButton"
                text: qsTr("Update to %1").arg(backend.updateVersion)
                visible: backend.updateState === "available" && !win.busy
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                onClicked: backend.startUpdate()
            }
            Button {
                objectName: "cancelButton"
                text: qsTr("Cancel")
                visible: win.busy
                focusPolicy: Qt.NoFocus
                Material.roundedScale: theme.radius
                onClicked: backend.cancelJob()
            }
        }

        Popup {
            id: help
            objectName: "help"
            Shortcut {
                sequence: "Escape"
                onActivated: help.close()
            }
            y: parent.height - height - 10
            width: parent.width - 40
            height: hintsRow.height + 16
            z: 10
            background: Rectangle {
                color: theme.colors.selection
                radius: theme.radius
                border.color: theme.colors.muted
                border.width: 1
            }
            RowLayout {
                id: hintsRow
                anchors.centerIn: parent
                spacing: 18
                readonly property var hints: [
                    { keys: "Space", text: qsTr("Scan, rip or burn") },
                    { keys: "?", text: qsTr("Show or hide the shortcuts") },
                    { keys: "1", text: qsTr("Rip mode") },
                    { keys: "2", text: qsTr("Burn mode") },
                    { keys: "3", text: qsTr("Player mode") },
                    { keys: "Q", text: qsTr("Quit") }
                ]
                Repeater {
                    model: hintsRow.hints
                    RowLayout {
                        spacing: 6
                        Label {
                            text: modelData.keys
                            color: theme.foreground
                            font.pixelSize: 12
                            font.bold: true
                        }
                        Label {
                            text: modelData.text
                            color: theme.colors.muted
                            font.pixelSize: 12
                        }
                    }
                }
            }
        }
    }
}
