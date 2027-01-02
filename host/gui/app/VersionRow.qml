import QtQuick
import QtQuick.Templates as T
import DriveLink.Style

// One version in the list of the Firmware page (FirmwareUpdater.versions).
T.AbstractButton {
    id: row
    required property var modelData
    property bool selected: false
    property int badgeTone: DLBadge.Neutral

    objectName: "version-" + modelData.version
    height: texts.implicitHeight + 2 * Theme.space8
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: [modelData.version, modelData.label].filter(t => t.length > 0).join(", ")
    Accessible.selected: selected
    Keys.onReturnPressed: row.click()
    Keys.onEnterPressed: row.click()
    HoverHandler { cursorShape: Qt.PointingHandCursor }

    background: Rectangle {
        radius: Theme.radiusMd
        color: row.selected ? Theme.bgSelected : row.hovered ? Theme.bgHover : "transparent"
        DLFocusRing { visible: row.visualFocus }
    }
    contentItem: Item {
        Column {
            id: texts
            x: Theme.space12; y: Theme.space8
            width: parent.width - badge.width - 3 * Theme.space12
            Text {
                width: parent.width
                text: row.modelData.version
                textFormat: Text.PlainText
                elide: Text.ElideRight
                font: Theme.fontMonoDefault; color: Theme.textPrimary
            }
            Text {
                text: [row.modelData.published, row.modelData.downloaded ? qsTr("downloaded") : ""].filter(t => t.length > 0).join(" · ")
                textFormat: Text.PlainText
                font: Theme.fontCaption; color: Theme.textSecondary
            }
        }
        DLBadge {
            id: badge
            anchors.right: parent.right; anchors.rightMargin: Theme.space12
            anchors.verticalCenter: parent.verticalCenter
            visible: text.length > 0
            size: DLBadge.Sm
            text: row.modelData.label
            tone: row.badgeTone
        }
    }
}
