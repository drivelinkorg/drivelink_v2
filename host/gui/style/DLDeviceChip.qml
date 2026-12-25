import QtQuick
import QtQuick.Templates as T

// Figma DeviceChip: name, device id and connection, at the left of the status
// bar; clicking it opens Device info. A device without a name shows its id in
// the name slot. A 12-digit hex id (the factory MAC) is shown with colons.
T.AbstractButton {
    id: control

    enum Link { Serial, Agent }

    property int link: DLDeviceChip.Serial
    property string name
    property string deviceId
    property string connection
    // Shows only the name (or the id of a device without one).
    property bool compact: false
    readonly property real compactWidth: leftPadding + rightPadding + linkIcon.width + spacing + nameText.implicitWidth
    readonly property real fullWidth: compactWidth + (idText.text.length > 0 && name.length > 0 ? spacing + idText.implicitWidth : 0)
                                      + (connection.length > 0 ? 2 * spacing + separator.width + connectionText.implicitWidth : 0)

    readonly property string formattedId: /^[0-9a-fA-F]{12}$/.test(deviceId)
                                          ? deviceId.toLowerCase().match(/../g).join(":") : deviceId

    text: name.length > 0 ? name : formattedId
    implicitWidth: implicitContentWidth + leftPadding + rightPadding
    implicitHeight: Theme.sizeControl
    padding: 0
    leftPadding: Theme.space12
    rightPadding: Theme.space12
    spacing: Theme.space8
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: [text, connection].filter(s => s.length > 0).join(", ")

    contentItem: Row {
        spacing: control.spacing
        clip: true

        DLIcon {
            id: linkIcon
            anchors.verticalCenter: parent.verticalCenter
            name: control.link === DLDeviceChip.Agent ? "radio" : "usb"
        }
        Text {
            id: nameText
            objectName: "name"
            anchors.verticalCenter: parent.verticalCenter
            text: control.text
            font: control.name.length > 0 ? Theme.fontBodyStrong : Theme.fontMonoDefault
            color: Theme.textPrimary
        }
        Text {
            id: idText
            objectName: "deviceId"
            anchors.verticalCenter: parent.verticalCenter
            visible: !control.compact && control.name.length > 0 && control.formattedId.length > 0
            text: control.formattedId
            font: Theme.fontMonoSmall
            color: Theme.textTertiary
        }
        Rectangle {
            id: separator
            anchors.verticalCenter: parent.verticalCenter
            visible: !control.compact && control.connection.length > 0
            width: 1
            height: 16
            color: Theme.borderDefault
        }
        Text {
            id: connectionText
            anchors.verticalCenter: parent.verticalCenter
            visible: !control.compact && control.connection.length > 0
            text: control.connection
            font: Theme.fontCaption
            color: Theme.textSecondary
        }
    }

    background: Rectangle {
        radius: Theme.radiusMd
        color: control.down ? Theme.bgSecondaryPressed : control.hovered ? Theme.bgSecondaryHover : Theme.bgSecondary
        border.width: Theme.borderWidth
        border.color: Theme.borderDefault

        DLFocusRing { visible: control.visualFocus }
    }
}
