import QtQuick
import QtQuick.Templates as T

// A checkbox with its label: a small box, filled with the accent and a check
// mark when checked. Colours, sizes and fonts come from Theme.
T.CheckBox {
    id: control
    spacing: Theme.space8
    padding: 0
    font: Theme.fontBodyDefault
    implicitWidth: implicitContentWidth + leftPadding + rightPadding
    implicitHeight: 20
    leftPadding: indicator.width + spacing

    indicator: Rectangle {
        y: (control.height - height) / 2
        implicitWidth: Theme.sizeIconSm
        implicitHeight: Theme.sizeIconSm
        radius: Theme.radiusSm
        color: control.checked ? Theme.accentDefault : Theme.bgField
        border.width: control.checked ? 0 : Theme.borderWidth
        border.color: Theme.borderStrong
        DLIcon { anchors.centerIn: parent; visible: control.checked; name: "check"; size: 12; color: Theme.textOnAccent }
    }
    contentItem: Text {
        verticalAlignment: Text.AlignVCenter
        text: control.text
        font: control.font
        color: Theme.textPrimary
    }
}
