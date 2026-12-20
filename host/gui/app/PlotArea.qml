import QtQuick
import DriveLink.Style

// A page's plot (Tune, plant identification, Monitor): the plot background
// with its grid (the Y ticks and five time divisions), an optional trigger
// line under the series, the series, the page's own overlays (the children
// given here, drawn over the series) and the Y labels in the 64 px to the
// left. A page part, not a generic control: the page lays it out.
Item {
    id: root
    // The PlotItem's source, series keys and colours, and objectName.
    property alias source: plot.source
    property alias keys: plot.keys
    property alias colors: plot.colors
    property alias plotName: plot.objectName
    // Where the trigger (time 0) is drawn, in area pixels; none when NaN.
    property real triggerX: NaN
    // The plot background, for overlays that place themselves on it.
    readonly property alias area: area
    default property alias overlays: area.data

    Rectangle {
        id: area
        x: 64; width: root.width - 64; height: root.height
        color: Theme.plotBg
        border.width: Theme.borderWidth; border.color: Theme.plotAxis
        clip: true
        Repeater {
            model: plot.ticks
            delegate: Rectangle { required property var modelData; y: modelData.y; width: area.width; height: 1; color: Theme.plotGrid }
        }
        Repeater {
            model: 4
            delegate: Rectangle { required property int index; x: area.width * (index + 1) / 5; width: 1; height: area.height; color: Theme.plotGrid }
        }
        Rectangle {
            visible: !isNaN(root.triggerX)
            x: isNaN(root.triggerX) ? 0 : root.triggerX
            width: 1; height: area.height
            color: Theme.plotAxis
        }
        PlotItem {
            id: plot
            anchors.fill: parent
        }
    }
    Repeater {
        model: plot.ticks
        delegate: Text {
            required property var modelData
            x: 0; width: area.x - Theme.space8
            y: area.y + modelData.y - height / 2
            visible: modelData.y >= 0 && modelData.y <= area.height
            horizontalAlignment: Text.AlignRight
            text: modelData.text
            font: Theme.fontMonoSmall; color: Theme.textSecondary
        }
    }
}
