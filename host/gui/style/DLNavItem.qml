import QtQuick
import QtQuick.Templates as T

// Figma NavItem: icon over label, 72 × 64. `checked` marks the current page;
// the rail sets it (the item never toggles itself). `marked` adds a dot: there is something new on that page.
T.AbstractButton {
    id: control

    property string iconName
    property bool marked: false

    implicitWidth: Theme.sizeNavrail
    implicitHeight: 64
    padding: 0
    spacing: Theme.space4
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    font: Theme.fontLabelDefault
    opacity: enabled ? 1 : 0.4
    Accessible.role: Accessible.PageTab
    Accessible.name: text
    Accessible.description: marked ? qsTr("Something new") : ""

    contentItem: Item {
        Column {
            anchors.centerIn: parent
            spacing: control.spacing

            DLIcon {
                anchors.horizontalCenter: parent.horizontalCenter
                name: control.iconName
                size: Theme.sizeIconMd
                color: control.checked ? Theme.accentText : Theme.textSecondary

                Rectangle {
                    objectName: "mark"
                    visible: control.marked
                    x: parent.width - width / 2; y: -height / 2
                    width: Theme.space8; height: Theme.space8
                    radius: width / 2
                    color: Theme.accentDefault
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: control.text
                font: control.font
                color: control.checked ? Theme.textPrimary : Theme.textSecondary
            }
        }
    }

    background: Rectangle {
        color: control.checked ? Theme.bgSelected : control.enabled && control.hovered ? Theme.bgHover : "transparent"

        Rectangle {
            objectName: "indicator"
            visible: control.checked
            anchors.verticalCenter: parent.verticalCenter
            width: 3
            height: 40
            color: Theme.accentDefault
        }
        Rectangle {
            visible: control.visualFocus
            anchors.fill: parent
            anchors.margins: Theme.borderFocusWidth
            color: "transparent"
            border.width: Theme.borderFocusWidth
            border.color: Theme.borderFocus
        }
    }
}
