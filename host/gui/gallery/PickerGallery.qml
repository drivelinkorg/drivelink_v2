import QtQuick
import DriveLink.Style
import DriveLink.Shell

Window {
    id: window
    required property url demoFolder
    width: 1920
    height: 1080
    minimumWidth: 540
    minimumHeight: 460
    visible: true
    color: Theme.bgApp
    title: qsTr("DriveLink file picker gallery")
    readonly property bool pickerReady: picker.active && !picker.loading
    property int disarms: 0
    property url selected

    function showPicker(mode, launcher) {
        picker.begin({
            mode: mode,
            title: mode === FilePicker.OpenFile ? qsTr("Open session")
                 : mode === FilePicker.SaveFile ? qsTr("Save session")
                 : qsTr("Select a folder"),
            initialFolder: demoFolder,
            filters: [{label: qsTr("Tune sessions"), patterns: ["*.tune.json"]}],
            suggestedName: mode === FilePicker.SaveFile ? "example" : "",
            defaultSuffix: ".tune.json",
            acceptedSuffixes: [".json"]
        }, window, launcher)
    }

    Component.onCompleted: {
        gallerySafetyKeys.setPickerScope(surface)
        showPicker(FilePicker.OpenFile, openButton)
    }
    Connections {
        target: gallerySafetyKeys
        function onPickerEscapeRequested() { surface.requestEscape() }
        function onEscapeRequested() { window.disarms++ }
    }
    FilePicker {
        id: picker
        onFinished: function(requestId, url, launcher) {
            window.selected = url
            if (launcher && launcher.visible && launcher.enabled) launcher.forceActiveFocus()
        }
    }
    DLStatusBar {
        id: bar
        width: parent.width
        z: 1
        mode: DLStatusBar.Armed
        deviceName: qsTr("Gallery sample")
        disarmEscapeHint: !surface.activeFocus
        onDisarmRequested: window.disarms++
    }
    Item {
        anchors.fill: parent
        anchors.topMargin: bar.height
        Column {
            anchors.centerIn: parent
            spacing: Theme.space8
            enabled: !picker.active

            DLButton {
                id: openButton
                text: qsTr("Open file")
                onClicked: window.showPicker(FilePicker.OpenFile, this)
            }
            DLButton {
                text: qsTr("Save file")
                onClicked: window.showPicker(FilePicker.SaveFile, this)
            }
            DLButton {
                text: qsTr("Select folder")
                onClicked: window.showPicker(FilePicker.SelectDirectory, this)
            }
            DLCheckBox { text: qsTr("Dark theme"); checked: Theme.dark; onToggled: Theme.dark = checked }
            Text { text: qsTr("DISARM requests: %1").arg(window.disarms); color: Theme.textSecondary; font: Theme.fontCaption }
            Text { text: window.selected; textFormat: Text.PlainText; color: Theme.textSecondary; font: Theme.fontCaption }
        }
        Rectangle {
            anchors.fill: parent
            visible: picker.active
            color: Theme.bgScrim
            MouseArea { anchors.fill: parent }
        }
        FilePickerSurface {
            id: surface
            anchors.centerIn: parent
            picker: picker
        }
    }
}
