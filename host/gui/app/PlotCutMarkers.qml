import QtQuick
import DriveLink.Style

// Where a Stop or a disarm cut a run (Tune) or a step (plant
// identification): a line and its label at each marker's time. An overlay
// of a PlotArea; the model is the plot info's markers ({us, text}).
Repeater {
    id: root
    required property Item area
    property real startUs
    property real spanUs
    delegate: Item {
        id: marker
        required property var modelData
        x: (modelData.us - root.startUs) / root.spanUs * root.area.width
        height: root.area.height
        Rectangle { width: 2; height: parent.height; color: Theme.stateArmed }
        Text {
            x: Theme.space4; y: Theme.space4
            text: marker.modelData.text
            font: Theme.fontLabelCaps; color: Theme.stateArmed
        }
    }
}
