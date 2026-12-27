import QtQuick

// Figma StatusBar: three zones on every screen. Left: the device (or "Not
// connected"). Centre: arm state, last-disarm reason, the Arm / Ack fault
// button, faults, Unsaved with Save and Revert, Pending reboot; it stays
// centred however wide the sides are, and gives way only to DISARM when the
// window is too narrow for both. Right: the red DISARM, enabled whenever
// there is a link (also while disarmed or in Fault).
//
// In the app it is also the window's title bar (windowControls): the logo and
// the window buttons, with DISARM left of them. Its empty areas move the
// window; its controls never do, also while they are disabled.
//
// A view only: it shows what it is given and emits requests. The shell binds
// it to the device model and sends the requests (H2a-2).
Rectangle {
    id: bar

    enum Mode { NoDevice, Loading, Disarmed, Arming, Armed, Fault, SafeMode, LinkLost }

    property int mode: DLStatusBar.NoDevice

    property int link: DLDeviceChip.Serial
    property string deviceName
    property string deviceId
    property string connection

    // Figma's optional Lease boolean: the lease chip beside the device
    // identity, for remote sessions. Off by default, so local screens are
    // unchanged.
    property bool leaseVisible: false
    property int leaseVariant: DLLeaseChip.Available
    property string leaseHolderName

    // Last-disarm reason, loading progress, fault code: Caption beside the chip.
    property string reason
    // Disarmed: false shows "Arm disabled" with armBlockedReason in a tooltip.
    property bool armEnabled: true
    property string armBlockedReason
    property bool ackEnabled: true
    property string ackBlockedReason

    property bool faultsVisible: false
    property string faultsText
    property bool faultsActive: false

    property bool unsaved: false
    property bool configActionsVisible: true
    property bool saveEnabled: true
    property bool revertEnabled: true
    property string saveBlockedReason
    property string revertBlockedReason
    property bool pendingReboot: false

    readonly property bool linkUp: mode !== DLStatusBar.NoDevice && mode !== DLStatusBar.LinkLost
    property bool disarmEscapeHint: true
    readonly property int chipStatus: [DLStateChip.Offline, DLStateChip.Connecting, DLStateChip.Disarmed,
                                       DLStateChip.Arming, DLStateChip.Armed, DLStateChip.Fault,
                                       DLStateChip.SafeMode, DLStateChip.Offline][mode]
    readonly property bool hasArmButton: mode === DLStatusBar.Disarmed || mode === DLStatusBar.Arming
                                         || mode === DLStatusBar.Fault || mode === DLStatusBar.SafeMode
    readonly property bool hasDevice: mode !== DLStatusBar.NoDevice
    property bool windowControls: false
    property bool windowMaximized: false
    property alias maximizeHovered: controls.maximizeHovered
    property alias maximizePressed: controls.maximizePressed
    readonly property alias maximizeButton: controls.maximizeButton

    // What the centre may use: after the logo, before DISARM.
    readonly property real centreLeft: (windowControls ? logo.width : 0) + Theme.space16
    readonly property real centreRight: disarm.x - Theme.space16
    // In a narrow window things give way in this order: the device's id and
    // port, the reason, then the text of the badges with an icon and the unsaved
    // badge beside Save. The device's name and the lease keep this much:
    readonly property real leftMinimum: hasDevice ? deviceChip.compactWidth + (leaseVisible ? deviceRow.spacing + leaseChip.implicitWidth : 0)
                                                  : notConnected.implicitWidth
    readonly property real centreRoom: centreRight - centreLeft - leftMinimum - Theme.space16
    // The centre's width without the reason, as shown or with every text.
    function centreWidth(withTexts) {
        let sum = 0
        for (const item of centre.children)
            if (item !== reasonText && item.visible)
                sum += (withTexts && item.fullWidth !== undefined ? item.fullWidth : item.width) + centre.spacing
        return sum
    }
    readonly property bool compactBadges: windowControls && centreWidth(true) > centreRoom

    signal armRequested()
    signal disarmRequested()
    signal ackFaultRequested()
    signal saveRequested()
    signal revertRequested()
    signal faultsRequested()
    signal deviceRequested()
    signal leaseClicked()
    signal moveRequested()
    signal minimizeRequested()
    signal maximizeRequested()
    signal closeRequested()

    implicitWidth: 1920
    implicitHeight: Theme.sizeStatusbar
    color: Theme.bgSurface

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: Theme.borderWidth
        color: Theme.borderDefault
    }

    // Under everything else, so it only gets presses that nothing above takes. A
    // MouseArea, not a DragHandler: a handler also sees the presses of the
    // controls above it, and a drag from DISARM would move the window.
    MouseArea {
        objectName: "windowDragArea"
        property point from
        property bool moving: false
        anchors.fill: parent
        enabled: bar.windowControls
        onPressed: function(mouse) { from = Qt.point(mouse.x, mouse.y); moving = false }
        onPositionChanged: function(mouse) {
            if (moving || Math.max(Math.abs(mouse.x - from.x), Math.abs(mouse.y - from.y)) < Application.styleHints.startDragDistance) return
            moving = true
            bar.moveRequested()
        }
        onDoubleClicked: {
            if (moving) return
            // The window moves under the still pressed button, which is no drag.
            moving = true
            bar.maximizeRequested()
        }
    }

    // Takes the presses its control leaves over (a disabled button passes them on).
    component Shield: MouseArea {
        acceptedButtons: Qt.AllButtons
    }

    Item {
        id: logo
        objectName: "logo"
        visible: bar.windowControls
        width: Theme.sizeNavrail
        height: parent.height

        Image {
            anchors.centerIn: parent
            height: Theme.sizeControl
            fillMode: Image.PreserveAspectFit
            mipmap: true
            source: Theme.dark ? "qrc:/DriveLink/brand/drivelink-logo-dark.png"
                               : "qrc:/DriveLink/brand/drivelink-logo-light.png"
            Accessible.role: Accessible.Graphic
            Accessible.name: qsTr("DriveLink")
        }
    }

    Item {
        id: leftZone
        objectName: "leftZone"
        anchors.left: parent.left
        anchors.leftMargin: bar.centreLeft
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, centre.x - Theme.space16 - x)
        height: Theme.sizeControl
        clip: true

        Row {
            id: notConnected
            anchors.verticalCenter: parent.verticalCenter
            visible: !bar.hasDevice
            spacing: Theme.space8

            DLIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "unplug"
                color: Theme.textTertiary
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Not connected")
                font: Theme.fontBodyDefault
                color: Theme.textSecondary
            }
        }

        Shield {
            anchors.fill: deviceRow
            visible: bar.hasDevice
        }
        Row {
            id: deviceRow
            anchors.verticalCenter: parent.verticalCenter
            visible: bar.hasDevice
            spacing: Theme.space8

            DLDeviceChip {
                id: deviceChip
                objectName: "deviceChip"
                compact: bar.windowControls && leftZone.width < bar.leftMinimum + fullWidth - compactWidth
                anchors.verticalCenter: parent.verticalCenter
                link: bar.link
                name: bar.deviceName
                deviceId: bar.deviceId
                connection: bar.connection
                onClicked: bar.deviceRequested()
            }
            DLLeaseChip {
                id: leaseChip
                objectName: "leaseChip"
                anchors.verticalCenter: parent.verticalCenter
                visible: bar.leaseVisible
                variant: bar.leaseVariant
                holderName: bar.leaseHolderName
                onClicked: bar.leaseClicked()
            }
        }
    }

    Shield {
        anchors.fill: centre
    }
    Row {
        id: centre
        objectName: "centreZone"
        // Rounded up: rounded down, it could take a fraction of the lease chip.
        x: Math.ceil(Math.max(bar.centreLeft, Math.min((bar.width - width) / 2, bar.centreRight - width)))
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.space12

        DLStateChip {
            objectName: "stateChip"
            anchors.verticalCenter: parent.verticalCenter
            status: bar.chipStatus
            onFaultsRequested: bar.faultsRequested()
        }
        Text {
            id: reasonText
            objectName: "reasonText"
            // Cut short to what the rest leaves, and gone when that is too little to read.
            readonly property real room: bar.windowControls ? bar.centreRoom - bar.centreWidth(false) : implicitWidth
            anchors.verticalCenter: parent.verticalCenter
            visible: text.length > 0 && room >= Math.min(implicitWidth, Theme.space64)
            width: Math.min(implicitWidth, Math.max(0, room))
            elide: Text.ElideRight
            text: bar.reason
            font: Theme.fontCaption
            color: Theme.textSecondary
        }
        DLReasonHover {
            anchors.verticalCenter: parent.verticalCenter
            visible: bar.hasArmButton
            reason: bar.mode === DLStatusBar.Fault ? bar.ackBlockedReason : bar.armBlockedReason

            DLArmButton {
                objectName: "armButton"
                mode: bar.mode === DLStatusBar.Arming ? DLArmButton.Arming
                    : bar.mode === DLStatusBar.Fault ? DLArmButton.AckFault : DLArmButton.Arm
                enabled: bar.mode === DLStatusBar.Fault ? bar.ackEnabled
                       : bar.mode === DLStatusBar.Disarmed ? bar.armEnabled
                       : bar.mode === DLStatusBar.Arming
                onArmRequested: bar.armRequested()
                onAckFaultRequested: bar.ackFaultRequested()
            }
        }
        DLBadge {
            objectName: "faultsBadge"
            anchors.verticalCenter: parent.verticalCenter
            visible: bar.faultsVisible && bar.hasDevice && bar.mode !== DLStatusBar.Loading
            tone: bar.faultsActive ? DLBadge.Fault : DLBadge.Neutral
            iconName: "triangle-alert"
            compact: bar.compactBadges
            text: bar.faultsText
            TapHandler {
                onTapped: bar.faultsRequested()
            }
        }
        Row {
            id: unsavedGroup
            objectName: "unsavedGroup"
            readonly property real fullWidth: unsavedBadge.implicitWidth
                + (bar.configActionsVisible ? saveHover.width + revertHover.width + 2 * spacing : 0)
            anchors.verticalCenter: parent.verticalCenter
            visible: bar.unsaved && bar.hasDevice
            spacing: Theme.space4

            DLBadge {
                id: unsavedBadge
                objectName: "unsavedBadge"
                // Save and Revert say it too: they only show while there is something unsaved.
                visible: !(bar.compactBadges && bar.configActionsVisible)
                anchors.verticalCenter: parent.verticalCenter
                tone: DLBadge.Unsaved
                text: qsTr("unsaved")
            }
            DLReasonHover {
                id: saveHover
                visible: bar.configActionsVisible
                anchors.verticalCenter: parent.verticalCenter
                reason: bar.saveBlockedReason

                DLButton {
                    objectName: "saveButton"
                    kind: DLButton.Secondary
                    iconName: "save"
                    text: qsTr("Save")
                    enabled: bar.linkUp && bar.saveEnabled
                    onClicked: bar.saveRequested()
                }
            }
            DLReasonHover {
                id: revertHover
                visible: bar.configActionsVisible
                anchors.verticalCenter: parent.verticalCenter
                reason: bar.revertBlockedReason

                DLButton {
                    objectName: "revertButton"
                    kind: DLButton.Ghost
                    text: qsTr("Revert")
                    enabled: bar.linkUp && bar.revertEnabled
                    onClicked: bar.revertRequested()
                }
            }
        }
        DLBadge {
            objectName: "pendingBadge"
            anchors.verticalCenter: parent.verticalCenter
            visible: bar.pendingReboot && bar.hasDevice
            tone: DLBadge.Pending
            iconName: "rotate-ccw"
            compact: bar.compactBadges
            text: qsTr("Reboot pending")
        }
    }

    Shield {
        // With its margins: a near miss of DISARM doesn't move the window.
        x: disarm.x - Theme.space16
        width: bar.width - x
        height: parent.height
    }
    DLArmButton {
        id: disarm
        objectName: "disarmButton"
        anchors.right: divider.left
        anchors.rightMargin: Theme.space16
        anchors.verticalCenter: parent.verticalCenter
        mode: DLArmButton.Disarm
        showEscapeHint: bar.disarmEscapeHint
        enabled: bar.linkUp
        onDisarmRequested: bar.disarmRequested()
    }
    Rectangle {
        id: divider
        anchors.right: controls.left
        anchors.rightMargin: bar.windowControls ? Theme.space16 : 0
        anchors.verticalCenter: parent.verticalCenter
        visible: bar.windowControls
        width: bar.windowControls ? Theme.borderWidth : 0
        height: Theme.sizeControlSm
        color: Theme.borderDefault
    }
    DLWindowControls {
        id: controls
        objectName: "windowControls"
        anchors.right: parent.right
        visible: bar.windowControls
        width: bar.windowControls ? implicitWidth : 0
        maximized: bar.windowMaximized
        onMinimizeRequested: bar.minimizeRequested()
        onMaximizeRequested: bar.maximizeRequested()
        onCloseRequested: bar.closeRequested()
    }
}
