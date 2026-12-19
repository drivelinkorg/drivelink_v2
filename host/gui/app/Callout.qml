import QtQuick
import DriveLink.Style

// A callout banner (settings notes, the link trial and its outcome, the
// move-the-wires note): a tinted card with a 3 px stripe on the left, an
// optional icon and the given content in a column beside it. Items in
// `extras` sit over the whole card (a Dismiss button in a corner).
Rectangle {
    id: root
    property color tone: Theme.accentDefault
    property string iconName
    property color iconColor: tone
    // Space between the content and the right edge.
    property real trailing: Theme.space12
    property alias spacing: column.spacing
    default property alias content: column.data
    property alias extras: overlay.data
    width: parent.width
    height: column.implicitHeight + 2 * Theme.space12
    radius: Theme.radiusMd
    Rectangle { width: 3; height: parent.height; color: root.tone }
    DLIcon {
        visible: root.iconName.length > 0
        x: Theme.space12 + 3; y: Theme.space12
        name: root.iconName
        size: Theme.sizeIconMd
        color: root.iconColor
    }
    Column {
        id: column
        x: Theme.space12 + 3 + (root.iconName.length > 0 ? Theme.sizeIconMd + Theme.space8 : 0); y: Theme.space12
        width: parent.width - x - root.trailing
    }
    Item { id: overlay; anchors.fill: parent }
}
