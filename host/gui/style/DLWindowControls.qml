import QtQuick
import QtQuick.Templates as T

// Minimize, maximize or restore, and close, at the right end of the status
// bar: the window has no system title bar. Each hit area is as high as the
// bar, so a maximized window closes from the screen's corner; the hover square
// is a normal icon button. No button is red: only DISARM is. None takes focus,
// so a click never ends (and sends) an open param edit.
Row {
    id: controls

    property bool maximized: false
    // Windows treats the maximize button as part of the window frame (its Snap
    // layouts menu needs that), so its hover and press come from the frame.
    property bool maximizeHovered: false
    property bool maximizePressed: false
    readonly property Item maximizeButton: maximizeItem

    signal minimizeRequested()
    signal maximizeRequested()
    signal closeRequested()

    component ControlButton: T.AbstractButton {
        id: button
        property string iconName
        required property int iconInkWidth
        property bool hot: hovered
        property bool held: down

        implicitWidth: Theme.sizeControl + Theme.space8
        implicitHeight: Theme.sizeStatusbar
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        Accessible.name: text

        contentItem: Item {
            Rectangle {
                anchors.centerIn: parent
                width: Theme.sizeControl
                height: Theme.sizeControl
                radius: Theme.radiusMd
                color: button.held ? Theme.bgPressed : button.hot ? Theme.bgHover : "transparent"
                DLIcon {
                    anchors.centerIn: parent
                    name: button.iconName
                    // Lucide's 24-unit viewBoxes have different amounts of padding.
                    // Fit the drawn width to three quarters of the small icon token.
                    size: Math.round(Theme.sizeIconSm * 18 / button.iconInkWidth)
                    color: button.hot ? Theme.textPrimary : Theme.textSecondary
                }
            }
        }
    }

    ControlButton {
        objectName: "windowMinimize"
        text: qsTr("Minimize")
        iconName: "minus"
        iconInkWidth: 16
        onClicked: controls.minimizeRequested()
    }
    ControlButton {
        id: maximizeItem
        objectName: "windowMaximize"
        text: controls.maximized ? qsTr("Restore") : qsTr("Maximize")
        iconName: controls.maximized ? "copy" : "square"
        iconInkWidth: controls.maximized ? 22 : 20
        hot: hovered || controls.maximizeHovered
        held: down || controls.maximizePressed
        onClicked: controls.maximizeRequested()
    }
    ControlButton {
        objectName: "windowClose"
        text: qsTr("Close")
        iconName: "x"
        iconInkWidth: 14
        onClicked: controls.closeRequested()
    }
}
