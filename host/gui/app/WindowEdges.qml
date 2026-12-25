import QtQuick
import DriveLink.Style

// The border and resize edges of a window without a system frame (Linux; on
// Windows the system keeps its own). The system does the resizing.
Item {
    id: edges

    required property Window window

    Repeater {
        // Corners last: they lie over the ends of the sides.
        model: [Qt.TopEdge, Qt.BottomEdge, Qt.LeftEdge, Qt.RightEdge,
                Qt.TopEdge | Qt.LeftEdge, Qt.TopEdge | Qt.RightEdge,
                Qt.BottomEdge | Qt.LeftEdge, Qt.BottomEdge | Qt.RightEdge]
        MouseArea {
            required property int modelData
            readonly property bool atTop: modelData & Qt.TopEdge
            readonly property bool atBottom: modelData & Qt.BottomEdge
            readonly property bool atLeft: modelData & Qt.LeftEdge
            readonly property bool atRight: modelData & Qt.RightEdge
            readonly property bool corner: (atTop || atBottom) && (atLeft || atRight)
            readonly property real thickness: corner ? Theme.space8 : Theme.space4
            objectName: "windowEdge" + modelData
            x: atRight ? edges.width - width : 0
            y: atBottom ? edges.height - height : 0
            width: atLeft || atRight ? thickness : edges.width
            height: atTop || atBottom ? thickness : edges.height
            cursorShape: !corner ? (atTop || atBottom ? Qt.SizeVerCursor : Qt.SizeHorCursor)
                       : atTop === atLeft ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
            onPressed: edges.window.startSystemResize(modelData)
        }
    }
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        border.width: Theme.borderWidth
        border.color: Theme.borderDefault
    }
}
