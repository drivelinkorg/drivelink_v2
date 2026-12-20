import QtQuick
import DriveLink.Style

// A Shell popover (ARM refused, pending changes): a raised card with a title,
// a Close button and the given content in a column below them. It is an item
// of the page, not a Qt popup, so DISARM stays reachable.
Rectangle {
    id: root
    property string title
    property color titleColor: Theme.textPrimary
    property alias spacing: column.spacing
    // The content's width (the card's, less its padding).
    readonly property alias contentWidth: column.width
    default property alias content: column.data
    signal closeRequested()
    height: column.implicitHeight + 2 * Theme.space16
    color: Theme.bgRaised
    radius: Theme.radiusLg
    border.width: Theme.borderWidth
    DLShadow { radius: parent.radius }
    Column {
        id: column
        x: Theme.space16; y: Theme.space16
        width: parent.width - 2 * Theme.space16
        Item {
            width: parent.width; height: Theme.sizeControlSm
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: root.title
                font: Theme.fontBodyStrong; color: root.titleColor
            }
            DLIconButton {
                anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                size: DLIconButton.Sm; iconName: "x"; toolTipText: qsTr("Close")
                onClicked: root.closeRequested()
            }
        }
    }
}
