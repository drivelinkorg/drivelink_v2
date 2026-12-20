import QtQuick
import DriveLink.Style

// The time labels under a page's plots: six, at the five divisions' edges,
// the first left-aligned and the last right-aligned. `textAt(index)` gives
// the label of edge 0..5.
Item {
    id: root
    required property var textAt
    Repeater {
        model: 6
        delegate: Text {
            required property int index
            x: root.width * index / 5 - (index === 5 ? width : index === 0 ? 0 : width / 2)
            anchors.verticalCenter: parent.verticalCenter
            text: root.textAt(index)
            font: Theme.fontMonoSmall; color: Theme.textSecondary
        }
    }
}
