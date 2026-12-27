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
    readonly property bool busy: backend.status === "scanning" || backend.status === "searching" || backend.status === "downloading" || backend.status === "ripping" || backend.status === "burning" || backend.status === "updating"

    readonly property bool textFocused: deviceField.activeFocus || albumNameField.activeFocus || outputFolderField.activeFocus || burnDeviceField.activeFocus || downloadSearchField.activeFocus || downloadOutputFolderField.activeFocus

    // soft tints used throughout the card UI (built once, not per frame)
    readonly property color cardFill: Qt.rgba(theme.foreground.red, theme.foreground.green, theme.foreground.blue, 0.045)
    readonly property color cardBorder: Qt.rgba(theme.foreground.red, theme.foreground.green, theme.foreground.blue, 0.10)
    readonly property color pillFill: Qt.rgba(theme.foreground.red, theme.foreground.green, theme.foreground.blue, 0.06)
    readonly property color hoverFill: Qt.rgba(theme.foreground.red, theme.foreground.green, theme.foreground.blue, 0.09)
    readonly property color trackFill: Qt.rgba(theme.foreground.red, theme.foreground.green, theme.foreground.blue, 0.05)
    readonly property color lineColor: Qt.rgba(theme.foreground.red, theme.foreground.green, theme.foreground.blue, 0.09)
    readonly property color activeTrackFill: Qt.alpha(theme.accent, 0.12)
    readonly property color accentSoftBorder: Qt.alpha(theme.accent, 0.38)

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
        onActivated: {
            backend.setMode("player");
            backend.refreshAlbums();
        }
    }
    Shortcut {
        sequence: "2"
        enabled: !win.busy && !win.textFocused
        onActivated: backend.setMode("rip")
    }
    Shortcut {
        sequence: "3"
        enabled: !win.textFocused
        onActivated: {
            backend.setMode("burn");
            backend.refreshAlbums();
        }
    }
    Shortcut {
        sequence: "4"
        enabled: !win.busy && !win.textFocused
        onActivated: backend.setMode("download")
    }

    function primaryAction() {
        if (backend.mode === "burn") {
            backend.startBurn();
        } else if (backend.mode === "player") {
            backend.togglePlayPause();
        } else if (backend.mode === "download") {
            backend.searchYoutube(downloadSearchField.text);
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

    // soft ambient backdrop wash behind everything
    Rectangle {
        anchors.fill: parent
        z: -1
        gradient: Gradient {
            orientation: Qt.Vertical
            GradientStop { position: 0.0; color: Qt.alpha(theme.accent, 0.20) }
            GradientStop { position: 0.22; color: Qt.alpha(theme.accent, 0.07) }
            GradientStop { position: 0.55; color: Qt.rgba(theme.foreground.red, theme.foreground.green, theme.foreground.blue, 0.03) }
            GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0) }
        }
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        // header
        RowLayout {
            id: headerRow
            anchors.top: parent.top
            anchors.topMargin: 18
            anchors.left: parent.left
            anchors.leftMargin: 26
            anchors.right: parent.right
            anchors.rightMargin: 26
            height: 48
            spacing: 14

            Rectangle {
                id: logoTile
                width: 48
                height: 48
                radius: 13
                color: win.cardFill
                border.width: 1
                border.color: win.accentSoftBorder
                Image {
                    anchors.centerIn: parent
                    width: 27
                    height: 27
                    source: "qrc:/musicrip.svg"
                }
            }

            Label {
                id: appTitle
                Layout.alignment: Qt.AlignVCenter
                text: "MusicRip"
                color: theme.foreground
                font.pixelSize: 20
                font.bold: true
            }

            Item { Layout.fillWidth: true }

            Rectangle {
                id: versionPill
                width: 116
                height: 28
                radius: 14
                color: win.pillFill
                border.width: 1
                border.color: win.cardBorder
                Label {
                    id: versionNote
                    objectName: "versionNote"
                    anchors.centerIn: parent
                    text: qsTr("Version %1").arg(backend.currentVersion)
                    color: theme.colors.muted
                    font.pixelSize: 11
                }
            }
        }

        Rectangle {
            id: hairline
            anchors.top: headerRow.bottom
            anchors.topMargin: 12
            anchors.left: headerRow.left
            anchors.right: headerRow.right
            height: 2
            color: Qt.alpha(theme.accent, 0.70)
            opacity: 0.85
        }

        // tab row — pill container with three pills
        Item {
            id: tabRow
            objectName: "tabRow"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: hairline.bottom
            anchors.topMargin: 12
            width: Math.min(parent.width - 72, 520)
            height: 42

            Rectangle {
                anchors.fill: parent
                radius: 21
                color: win.pillFill
                border.width: 1
                border.color: win.cardBorder
            }

            RowLayout {
                anchors.fill: parent
                anchors.topMargin: 3
                anchors.bottomMargin: 3
                anchors.leftMargin: 3
                anchors.rightMargin: 3
                spacing: 3

                Item {
                    id: tabPlayer
                    objectName: "tabPlayer"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    property bool hovered: false
                    property bool active: backend.mode === "player"
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -8
                        radius: 20
                        color: Qt.alpha(theme.accent, tabPlayer.active ? 0.26 : 0.0)
                        Behavior on color { ColorAnimation { duration: 200 } }
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: 15
                        color: tabPlayer.active ? theme.accent : (tabPlayer.hovered ? win.hoverFill : Qt.rgba(0, 0, 0, 0))
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    Label {
                        anchors.centerIn: parent
                        text: qsTr("Home")
                        font.bold: true
                        font.pixelSize: 13
                        color: tabPlayer.active ? theme.accentForeground : (tabPlayer.hovered ? theme.foreground : theme.colors.muted)
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    MouseArea {
                        anchors.fill: parent
                                                hoverEnabled: true
                        onClicked: {
                            backend.setMode("player");
                            backend.refreshAlbums();
                        }
                        onEntered: tabPlayer.hovered = true
                        onExited: tabPlayer.hovered = false
                    }
                }
Item {
                    id: tabRip
                    objectName: "tabRip"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    property bool hovered: false
                    property bool active: backend.mode === "rip"
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -8
                        radius: 20
                        color: Qt.alpha(theme.accent, tabRip.active ? 0.26 : 0.0)
                        Behavior on color { ColorAnimation { duration: 200 } }
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: 15
                        color: tabRip.active ? theme.accent : (tabRip.hovered ? win.hoverFill : Qt.rgba(0, 0, 0, 0))
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    Label {
                        anchors.centerIn: parent
                        text: qsTr("Rip")
                        font.bold: true
                        font.pixelSize: 13
                        color: tabRip.active ? theme.accentForeground : (tabRip.hovered ? theme.foreground : theme.colors.muted)
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    MouseArea {
                        anchors.fill: parent
                                                hoverEnabled: true
                        onClicked: backend.setMode("rip")
                        onEntered: tabRip.hovered = true
                        onExited: tabRip.hovered = false
                    }
                }

                Item {
                    id: tabBurn
                    objectName: "tabBurn"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    property bool hovered: false
                    property bool active: backend.mode === "burn"
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -8
                        radius: 20
                        color: Qt.alpha(theme.accent, tabBurn.active ? 0.26 : 0.0)
                        Behavior on color { ColorAnimation { duration: 200 } }
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: 15
                        color: tabBurn.active ? theme.accent : (tabBurn.hovered ? win.hoverFill : Qt.rgba(0, 0, 0, 0))
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    Label {
                        anchors.centerIn: parent
                        text: qsTr("Burn")
                        font.bold: true
                        font.pixelSize: 13
                        color: tabBurn.active ? theme.accentForeground : (tabBurn.hovered ? theme.foreground : theme.colors.muted)
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    MouseArea {
                        anchors.fill: parent
                                                hoverEnabled: true
                        onClicked: {
                            backend.setMode("burn");
                            backend.refreshAlbums();
                        }
                        onEntered: tabBurn.hovered = true
                        onExited: tabBurn.hovered = false
                    }
                }

                Item {
                    id: tabDownload
                    objectName: "tabDownload"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    property bool hovered: false
                    property bool active: backend.mode === "download"
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -8
                        radius: 20
                        color: Qt.alpha(theme.accent, tabDownload.active ? 0.26 : 0.0)
                        Behavior on color { ColorAnimation { duration: 200 } }
                    }
                    Rectangle {
                        anchors.fill: parent
                        radius: 15
                        color: tabDownload.active ? theme.accent : (tabDownload.hovered ? win.hoverFill : Qt.rgba(0, 0, 0, 0))
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    Label {
                        anchors.centerIn: parent
                        text: qsTr("Download")
                        font.bold: true
                        font.pixelSize: 13
                        color: tabDownload.active ? theme.accentForeground : (tabDownload.hovered ? theme.foreground : theme.colors.muted)
                        Behavior on color { ColorAnimation { duration: 150 } }
                    }
                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: backend.setMode("download")
                        onEntered: tabDownload.hovered = true
                        onExited: tabDownload.hovered = false
                    }
                }
            }
        }

        Item {
            id: panelsArea
            objectName: "panelsArea"
            anchors.top: tabRow.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: progressArea.top
            anchors.topMargin: 10
            anchors.leftMargin: 26
            anchors.rightMargin: 26
            anchors.bottomMargin: 10

            Rectangle {
                id: card
                anchors.fill: parent
                radius: theme.radius + 8
                color: win.cardFill
                border.width: 1
                border.color: win.cardBorder
            }
            Rectangle {
                id: cardTopGlow
                anchors.top: card.top
                anchors.topMargin: 1
                anchors.left: card.left
                anchors.right: card.right
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                height: 2
                color: Qt.alpha(theme.accent, 0.45)
            }

            Item {
                id: ripPanel
                objectName: "ripPanel"
                anchors.fill: parent
                anchors.topMargin: 16
                anchors.leftMargin: 18
                anchors.rightMargin: 18
                anchors.bottomMargin: 16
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
                            font.pixelSize: 12
                            font.bold: true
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
                    anchors.topMargin: 12
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Album")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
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
                    anchors.topMargin: 12
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Where to rip to")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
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
                    anchors.topMargin: 12
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Format")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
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
                    anchors.topMargin: 12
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
                            font.pixelSize: 12
                            font.bold: true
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
                    property color metaFill: Qt.alpha(theme.accent, 0.06)
                    property color metaBorder: Qt.alpha(theme.accent, 0.28)

                    Rectangle {
                        anchors.fill: parent
                        radius: 8
                        color: parent.metaFill
                        border.width: 1
                        border.color: parent.metaBorder
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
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

                Item {
                    id: trackArea
                    anchors.top: metadataPanel.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.topMargin: 12

                    Label {
                        id: ripTrackEmpty
                        visible: backend.tracks.length === 0
                        anchors.centerIn: parent
                        text: qsTr("Scan the CD first")
                        color: theme.colors.muted
                        font.pixelSize: 15
                    }

                    ListView {
                        objectName: "trackList"
                        visible: backend.tracks.length > 0
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        clip: true
                        model: backend.tracks
                        delegate: RowLayout {
                            id: trackRowDelegate
                            width: ListView.view ? ListView.view.width : 600
                            height: 34
                            spacing: 10
                            Rectangle {
                                width: 34
                                height: 22
                                radius: 6
                                color: win.pillFill
                                border.width: 1
                                border.color: win.cardBorder
                                Label {
                                    anchors.centerIn: parent
                                    text: modelData.number
                                    color: theme.colors.muted
                                    font.pixelSize: 12
                                    font.family: "monospace"
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                text: {
                                    var title = backend.trackTitles[modelData.number - 1];
                                    return (title && title.length > 0)
                                           ? title
                                           : "Track " + modelData.number;
                                }
                                color: theme.foreground
                                font.pixelSize: 13
                                elide: Text.ElideRight
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                            }
                            Rectangle {
                                width: 62
                                height: 22
                                radius: 6
                                color: win.trackFill
                                border.width: 1
                                border.color: win.cardBorder
                                Label {
                                    anchors.centerIn: parent
                                    text: win.formatTime(modelData.seconds)
                                    color: theme.colors.muted
                                    font.pixelSize: 11
                                    font.family: "monospace"
                                }
                            }
                        }
                    }
                }
            }

            Item {
                id: burnPanel
                objectName: "burnPanel"
                anchors.fill: parent
                anchors.topMargin: 16
                anchors.leftMargin: 18
                anchors.rightMargin: 18
                anchors.bottomMargin: 16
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
                            font.pixelSize: 12
                            font.bold: true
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
                    anchors.topMargin: 12
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Album")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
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
                    anchors.topMargin: 12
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
                            font.pixelSize: 12
                            font.bold: true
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
                    anchors.topMargin: 12
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            objectName: "albumInfo"
                            Layout.preferredWidth: 96
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
                            text: albumsSelector.currentIndex >= 0 && albumsSelector.currentIndex < backend.albumDetails.length
                                  ? qsTr("%1 tracks").arg(backend.albumDetails[albumsSelector.currentIndex].trackCount)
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
                        font.bold: true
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
                        anchors.topMargin: 26
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        clip: true
                        model: backend.burnOrder
                        delegate: RowLayout {
                            id: burnTrackRowDelegate
                            width: ListView.view ? ListView.view.width : 600
                            height: 36
                            spacing: 10
                            Rectangle {
                                width: 34
                                height: 24
                                radius: 6
                                color: win.pillFill
                                border.width: 1
                                border.color: win.cardBorder
                                Label {
                                    anchors.centerIn: parent
                                    text: (index + 1).toString()
                                    color: theme.colors.muted
                                    font.pixelSize: 11
                                    font.family: "monospace"
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                text: {
                                    var parts = modelData.split("/");
                                    var name = parts[parts.length - 1];
                                    var dur = backend.durationFor(modelData);
                                    return (dur >= 0) ? name : name;
                                }
                                color: theme.foreground
                                font.pixelSize: 13
                                elide: Text.ElideMiddle
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                            }
                            Rectangle {
                                width: 62
                                height: 22
                                radius: 6
                                color: win.trackFill
                                border.width: 1
                                border.color: win.cardBorder
                                Label {
                                    anchors.centerIn: parent
                                    text: {
                                        var dur2 = backend.durationFor(modelData);
                                        return dur2 >= 0 ? win.formatTime(dur2) : "—";
                                    }
                                    color: theme.colors.muted
                                    font.pixelSize: 11
                                    font.family: "monospace"
                                }
                            }
                            Button {
                                objectName: "burnTrackUp"
                                text: "▲"
                                width: 34
                                height: 26
                                Material.roundedScale: theme.radius
                                enabled: index >= 0 && index > 0 && !win.busy
                                onClicked: backend.moveBurnTrack(index, index - 1)
                            }
                            Button {
                                objectName: "burnTrackDown"
                                text: "▼"
                                width: 34
                                height: 26
                                Material.roundedScale: theme.radius
                                enabled: index >= 0 && index < backend.burnOrder.length - 1 && !win.busy
                                onClicked: backend.moveBurnTrack(index, index + 1)
                            }
                        }
                    }
                }
            }

            Item {
                id: downloadPanel
                objectName: "downloadPanel"
                anchors.fill: parent
                anchors.topMargin: 16
                anchors.leftMargin: 18
                anchors.rightMargin: 18
                anchors.bottomMargin: 16
                visible: backend.mode === "download"

                Item {
                    id: downloadSearchRow
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Search")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
                        }
                        TextField {
                            id: downloadSearchField
                            objectName: "downloadSearch"
                            Layout.fillWidth: true
                            placeholderText: qsTr("Song or artist")
                            enabled: !win.busy
                            onAccepted: backend.searchYoutube(text)
                            Material.roundedScale: theme.radius
                        }
                        Button {
                            objectName: "downloadSearchButton"
                            text: qsTr("Search")
                            enabled: !win.busy && downloadSearchField.text.trim().length > 0
                            Material.roundedScale: theme.radius
                            onClicked: backend.searchYoutube(downloadSearchField.text)
                        }
                    }
                }

                Item {
                    id: downloadOutputRow
                    anchors.top: downloadSearchRow.bottom
                    anchors.topMargin: 12
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Where to save")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
                        }
                        TextField {
                            id: downloadOutputFolderField
                            objectName: "downloadOutputFolder"
                            Layout.fillWidth: true
                            text: backend.outputFolder
                            onTextChanged: backend.setOutputFolder(text)
                            Material.roundedScale: theme.radius
                        }
                        Button {
                            objectName: "downloadBrowseButton"
                            text: qsTr("Browse")
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: downloadFolderDialog.open()
                        }
                    }
                }

                Item {
                    id: downloadBitrateRow
                    anchors.top: downloadOutputRow.bottom
                    anchors.topMargin: 12
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 48
                    property var bitrateLabels: ["128 kbps", "192 kbps", "256 kbps", "320 kbps"]
                    property var bitrateValues: ["128", "192", "256", "320"]
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("MP3 bitrate")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
                        }
                        ComboBox {
                            id: downloadBitrateSelector
                            objectName: "downloadBitrate"
                            Layout.fillWidth: true
                            model: downloadBitrateRow.bitrateLabels
                            currentIndex: downloadBitrateRow.bitrateValues.indexOf(backend.downloadBitrate)
                            enabled: !win.busy
                            onActivated: function(index) {
                                if (index >= 0 && index < downloadBitrateRow.bitrateValues.length)
                                    backend.setDownloadBitrate(downloadBitrateRow.bitrateValues[index]);
                            }
                            Material.roundedScale: theme.radius
                        }
                    }
                }

                Item {
                    id: downloadFileRow
                    objectName: "downloadFileRow"
                    anchors.top: downloadBitrateRow.bottom
                    anchors.topMargin: 12
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 48
                    RowLayout {
                        anchors.fill: parent
                        spacing: 10
                        Label {
                            text: qsTr("Text file")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("One song per line — saved in a folder named after the file in your Music folder")
                            color: theme.colors.muted
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                        Button {
                            objectName: "downloadSongFileButton"
                            text: qsTr("Choose file…")
                            enabled: !win.busy
                            Material.roundedScale: theme.radius
                            onClicked: songListDialog.open()
                        }
                    }
                }

                FileDialog {
                    id: songListDialog
                    objectName: "songListDialog"
                    title: qsTr("Choose a text file of songs")
                    nameFilters: [qsTr("Text files (*.txt)"), qsTr("All files (*)")]
                    onAccepted: backend.downloadSongList(decodeURIComponent(String(selectedFile).replace("file://", "")))
                }

                FolderDialog {
                    id: downloadFolderDialog
                    objectName: "downloadFolderDialog"
                    title: qsTr("Choose where to save downloads")
                    currentFolder: Qt.resolvedUrl("file://" + backend.outputFolder)
                    onAccepted: backend.setOutputFolder(String(selectedFolder).replace("file://", ""))
                }

                Item {
                    id: downloadResultsArea
                    anchors.top: downloadFileRow.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: downloadNote.top
                    anchors.topMargin: 12
                    anchors.bottomMargin: 6

                    Label {
                        id: downloadEmpty
                        visible: backend.searchResults.length === 0
                        anchors.centerIn: parent
                        text: qsTr("Search for music to download")
                        color: theme.colors.muted
                        font.pixelSize: 15
                    }

                    ListView {
                        objectName: "downloadResultList"
                        visible: backend.searchResults.length > 0
                        anchors.fill: parent
                        clip: true
                        model: backend.searchResults
                        delegate: RowLayout {
                            id: downloadResultDelegate
                            width: ListView.view ? ListView.view.width : 600
                            height: 46
                            spacing: 10
                            Rectangle {
                                width: 34
                                height: 22
                                radius: 6
                                color: win.pillFill
                                border.width: 1
                                border.color: win.cardBorder
                                Label {
                                    anchors.centerIn: parent
                                    text: (index + 1).toString()
                                    color: theme.colors.muted
                                    font.pixelSize: 12
                                    font.family: "monospace"
                                }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.title
                                    color: theme.foreground
                                    font.pixelSize: 13
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.channel
                                    color: theme.colors.muted
                                    font.pixelSize: 11
                                    elide: Text.ElideRight
                                }
                            }
                            Rectangle {
                                width: 62
                                height: 22
                                radius: 6
                                color: win.trackFill
                                border.width: 1
                                border.color: win.cardBorder
                                Label {
                                    anchors.centerIn: parent
                                    text: modelData.duration > 0 ? win.formatTime(modelData.duration) : "—"
                                    color: theme.colors.muted
                                    font.pixelSize: 11
                                    font.family: "monospace"
                                }
                            }
                            Button {
                                objectName: "downloadResultButton"
                                text: qsTr("Download")
                                enabled: !win.busy
                                Material.roundedScale: theme.radius
                                onClicked: backend.downloadSearchResult(index)
                            }
                        }
                    }
                }

                Label {
                    id: downloadNote
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    anchors.right: parent.right
                    text: qsTr("Only download videos you have the right to use.")
                    color: theme.colors.muted
                    font.pixelSize: 11
                }
            }

            Item {
                id: playerPanel
                objectName: "playerPanel"
                anchors.fill: parent
                anchors.topMargin: 16
                anchors.leftMargin: 18
                anchors.rightMargin: 18
                anchors.bottomMargin: 16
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
                        Item {
                            id: playerArtworkTile
                            objectName: "playerArtworkTile"
                            Layout.alignment: Qt.AlignVCenter
                            width: 48
                            height: 48
                            Rectangle {
                                anchors.fill: parent
                                radius: Material.roundedScale
                                color: win.cardFill
                                border.width: 1
                                border.color: win.cardBorder
                                clip: true
                                Image {
                                    id: playerArtworkImage
                                    objectName: "playerArtworkImage"
                                    anchors.centerIn: parent
                                    width: 48
                                    height: 48
                                    source: backend.playerArtwork
                                    fillMode: Image.PreserveAspectFit
                                    visible: backend.playerArtwork !== ""
                                }
                                Image {
                                    id: playerArtworkFallback
                                    objectName: "playerArtworkFallback"
                                    anchors.centerIn: parent
                                    width: 22
                                    height: 22
                                    source: "qrc:/musicrip.svg"
                                    opacity: 0.45
                                    visible: backend.playerArtwork === ""
                                }
                            }
                        }
                        Label {
                            text: qsTr("Album")
                            width: 80
                            verticalAlignment: Text.AlignVCenter
                            color: theme.colors.muted
                            font.pixelSize: 12
                            font.bold: true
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
                        Button {
                            objectName: "playerFetchCoverButton"
                            text: backend.playerCoverState === "searching"
                                  ? qsTr("Fetching cover…")
                                  : qsTr("Fetch cover")
                            enabled: !win.busy
                                     && backend.albumFolder !== ""
                                     && backend.playerTracks.length > 0
                                     && backend.playerCoverState !== "searching"
                            Material.roundedScale: theme.radius
                            onClicked: backend.fetchPlayerCover()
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
                        Label {
                            id: playerRemaining
                            objectName: "playerRemaining"
                            text: backend.playerDuration > 0 ? "-" + win.formatTime(backend.playerDuration - backend.playerPosition)
                                  : "—"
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
                            font.pixelSize: 12
                            font.bold: true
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
                        objectName: "playerTracksHeading"
                        text: qsTr("Tracks")
                        color: theme.colors.muted
                        font.pixelSize: 12
                        font.bold: true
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
                        anchors.topMargin: 26
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        clip: true
                        model: backend.playerTracks
                        delegate: RowLayout {
                            id: playerTrackRowDelegate
                            width: ListView.view ? ListView.view.width : 600
                            height: 36
                            spacing: 10
                            Rectangle {
                                width: 34
                                height: 24
                                radius: 6
                                color: index === backend.playerIndex ? win.accentSoftBorder : win.pillFill
                                border.width: 1
                                border.color: index === backend.playerIndex ? theme.accent : win.cardBorder
                                Label {
                                    anchors.centerIn: parent
                                    text: (index + 1).toString()
                                    color: index === backend.playerIndex ? theme.accent : theme.colors.muted
                                    font.pixelSize: 11
                                    font.family: "monospace"
                                    font.bold: index === backend.playerIndex
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                text: {
                                    var title = backend.playerTrackTitles[index];
                                    if (title && title.length > 0)
                                        return title;
                                    if (index < backend.playerLookupTitles.length) {
                                        var fetched = backend.playerLookupTitles[index];
                                        if (fetched && fetched.length > 0)
                                            return fetched;
                                    }
                                    var parts = modelData.split("/");
                                    var name = parts[parts.length - 1];
                                    return name;
                                }
                                color: index === backend.playerIndex
                                      ? theme.accent
                                      : theme.foreground
                                font.pixelSize: 13
                                elide: Text.ElideMiddle
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                                font.bold: index === backend.playerIndex
                            }
                            Rectangle {
                                width: 62
                                height: 22
                                radius: 6
                                color: win.trackFill
                                border.width: 1
                                border.color: win.cardBorder
                                Label {
                                    anchors.centerIn: parent
                                    text: {
                                        var dur = backend.durationFor(modelData);
                                        return dur >= 0 ? win.formatTime(dur) : "—";
                                    }
                                    color: theme.colors.muted
                                    font.pixelSize: 11
                                    font.family: "monospace"
                                }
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
            anchors.leftMargin: 26
            anchors.rightMargin: 26
            height: 10
            visible: win.busy

            Rectangle {
                id: progressTrack
                anchors.fill: parent
                radius: 5
                color: win.pillFill
                border.width: 1
                border.color: win.lineColor

                Item {
                    id: progressFill
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.leftMargin: 2
                    anchors.rightMargin: 2
                    width: Math.max(0, (parent.width - 4) * (backend.status === "scanning" || backend.status === "searching" ? 0.55 : backend.progress))
                    clip: true
                    Rectangle {
                        anchors.fill: parent
                        radius: 3
                        gradient: Gradient {
                            orientation: Qt.Horizontal
                            GradientStop { position: 0.0; color: Qt.alpha(theme.accent, 0.60) }
                            GradientStop { position: 1.0; color: Qt.alpha(theme.accent, 1.0) }
                        }
                        opacity: 0.95
                    }
                }

                Item {
                    anchors.fill: parent
                    clip: true
                    visible: backend.status === "scanning" || backend.status === "searching"
                    Rectangle {
                        id: progressShimmer
                        width: parent.width * 0.38
                        height: parent.height
                        gradient: Gradient {
                            orientation: Qt.Horizontal
                            GradientStop { position: 0.0; color: Qt.alpha(theme.accent, 0.0) }
                            GradientStop { position: 0.5; color: Qt.alpha(theme.accent, 0.45) }
                            GradientStop { position: 1.0; color: Qt.alpha(theme.accent, 0.0) }
                        }
                        NumberAnimation {
                            id: progressShimmerSlide
                            target: progressShimmer
                            property: "x"
                            from: -progressTrack.width * 0.4
                            to: progressTrack.width * 1.05
                            duration: 1100
                            loops: Animation.Infinite
                            running: backend.status === "scanning" || backend.status === "searching"
                        }
                    }
                }
            }
        }

        RowLayout {
            id: statusRow
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottomMargin: 18
            anchors.leftMargin: 26
            anchors.rightMargin: 26
            spacing: 12
            height: 42

            Rectangle {
                id: statusDot
                Layout.alignment: Qt.AlignVCenter
                width: 9
                height: 9
                radius: 4.5
                color: backend.status === "error" ? theme.colors.red
                       : (win.busy ? theme.accent
                          : (backend.status === "done" ? theme.colors.green : theme.colors.muted))
                Behavior on color { ColorAnimation { duration: 200 } }
            }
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
            y: parent.height - height - 64
            width: parent.width - 80
            height: hintsRow.height + 22
            z: 10
            background: Rectangle {
                color: theme.colors.selection
                radius: theme.radius + 4
                border.color: theme.colors.muted
                border.width: 1
            }
            contentItem: RowLayout {
                id: hintsRow
                anchors.centerIn: parent
                spacing: 20
                readonly property var hints: [
                    { keys: "Space", text: qsTr("Scan, rip, burn or search") },
                    { keys: "?", text: qsTr("Show or hide the shortcuts") },
                    { keys: "1", text: qsTr("Home mode") },
                    { keys: "2", text: qsTr("Rip mode") },
                    { keys: "3", text: qsTr("Burn mode") },
                    { keys: "4", text: qsTr("Download mode") },
                    { keys: "Q", text: qsTr("Quit") }
                ]
                Repeater {
                    model: hintsRow.hints
                    RowLayout {
                        spacing: 6
                        Rectangle {
                            width: hintKeyLabel.implicitWidth + 12
                            height: 20
                            radius: 5
                            color: win.pillFill
                            border.width: 1
                            border.color: win.lineColor
                            Label {
                                id: hintKeyLabel
                                objectName: "hintKey"
                                anchors.centerIn: parent
                                text: modelData.keys
                                color: theme.foreground
                                font.pixelSize: 10
                                font.family: "monospace"
                            }
                        }
                        Label {
                            text: modelData.text
                            color: theme.colors.muted
                            font.pixelSize: 11
                            wrapMode: Text.NoWrap
                        }
                    }
                }
            }
        }
    }
}
