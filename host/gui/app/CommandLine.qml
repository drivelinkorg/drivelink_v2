import QtQuick
import DriveLink.Style

// A command for the user's own shell, with a button that copies it.
Row {
    id: line
    required property var backend
    property string command

    width: parent ? parent.width : 400
    visible: command.length > 0
    spacing: Theme.space8
    Rectangle {
        width: Math.min(text.implicitWidth + 2 * Theme.space12, line.width - copy.width - line.spacing)
        height: text.implicitHeight + 2 * Theme.space8
        radius: Theme.radiusMd
        color: Theme.bgSecondary
        Text {
            id: text
            objectName: "commandText"
            x: Theme.space12; y: Theme.space8
            width: parent.width - 2 * Theme.space12
            wrapMode: Text.WrapAnywhere
            textFormat: Text.PlainText
            text: line.command
            font: Theme.fontMonoDefault; color: Theme.textPrimary
        }
    }
    DLButton {
        id: copy
        objectName: "commandCopy"
        text: qsTr("Copy"); iconName: "copy"
        onClicked: line.backend.copyToClipboard(line.command)
    }
}
