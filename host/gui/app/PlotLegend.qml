import QtQuick
import DriveLink.Style

// A Tune or plant identification plot's title (with its unit) and legend
// chips: {title, unit, legend[{colour, text, faded}]}, or nothing for null.
Flow {
    id: root
    required property var info
    // The chip colour for a colour index (the page's palette).
    required property var colorOf
    spacing: Theme.space8
    Text {
        height: Theme.sizeControlSm; verticalAlignment: Text.AlignVCenter
        text: root.info ? root.info.title + (root.info.unit.length > 0 ? " (" + root.info.unit + ")" : "") : ""
        textFormat: Text.PlainText
        font: Theme.fontBodyStrong; color: Theme.textPrimary
    }
    Repeater {
        model: root.info ? root.info.legend : []
        delegate: Rectangle {
            id: chip
            required property var modelData
            height: Theme.sizeControlSm; width: chipRow.implicitWidth + 2 * Theme.space8
            radius: Theme.radiusSm; color: Theme.bgSecondary
            Row {
                id: chipRow
                x: Theme.space8; height: parent.height; spacing: Theme.space8
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter; width: 10; height: 10; radius: 2
                    color: root.colorOf(chip.modelData.colour); opacity: chip.modelData.faded ? 0.5 : 1
                }
                Text { anchors.verticalCenter: parent.verticalCenter; text: chip.modelData.text; textFormat: Text.PlainText; font: Theme.fontMonoSmall; color: Theme.textPrimary }
            }
        }
    }
}
