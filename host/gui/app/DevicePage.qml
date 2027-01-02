import QtQuick
import QtQuick.Layouts
import DriveLink.Style

// G3 Device, in two columns that stack on their own, so a short card leaves no
// hole. Left: loops and CPU per core, identity with Rename, the device settings
// (closed until clicked) and diagnostics. Right: ARM checks and faults,
// configuration (Save, Revert, Reboot, Save and reboot, Factory reset) and the
// firmware update. Refused-while-armed buttons say why.
Flickable {
    id: page
    objectName: "devicePage"

    required property var backend
    signal renameRequested()
    signal factoryResetRequested()
    signal rebootRequested(bool saveFirst)
    signal faultsRequested()
    signal loopRequested(int loopId)
    signal updateRequested(launcher: Item)
    signal firmwareRequested()
    // Remote mode (G6): the shell opens the take and release dialogs.
    signal takeLeaseRequested()
    signal releaseLeaseRequested()

    property var diagnosticTasks: []
    property string crashSummary: ""
    Connections {
        target: page.backend
        function onSystemDiagnosticsRead(tasks, crash) {
            page.diagnosticTasks = tasks
            page.crashSummary = crash
        }
        function onChanged() {
            if (!page.backend.ready) {
                page.diagnosticTasks = []
                page.crashSummary = ""
            }
        }
    }

    // The labels of the right column's rows, narrower than InfoRow's own.
    readonly property real sideLabel: 110
    // Loop table column fractions (G7b Device loop table).
    readonly property var loopWidths: [0.20, 0.14, 0.12, 0.12, 0.12, 0.18, 0.12]
    function formatId(id) { return id.length === 12 ? id.match(/../g).join(":") : id }
    // Half of the identity card's width: its rows run in two columns.
    component IdentityRow: InfoRow {
        width: parent ? Math.floor((parent.width - parent.spacing) / 2) : 400
        labelWidth: 130
        wrap: true
    }
    // Scrolls the Clients and lease card into view (the lease chip, the revoked banner).
    function showClients() {
        if (!backend.remote) return
        const top = remoteCards.clientsCard.mapToItem(page.contentItem, 0, 0).y
        page.contentY = Math.max(0, Math.min(top - Theme.space24, page.contentHeight - page.height))
    }
    // Scrolls the Device settings card to the top (the device-settings screenshot).
    function showSettings() {
        const top = settingsCard.mapToItem(page.contentItem, 0, 0).y
        page.contentY = Math.max(0, Math.min(top - Theme.space24, page.contentHeight - page.height))
    }
    function micros(value) { return value === undefined ? "—" : value >= 1000 ? (value / 1000).toFixed(2) + " ms" : value + " µs" }

    contentHeight: grid.implicitHeight + 2 * Theme.space24
    clip: true
    boundsBehavior: Flickable.StopAtBounds

    GridLayout {
        id: grid
        x: Theme.space24; y: Theme.space24
        width: page.width - 2 * Theme.space24
        columns: 2
        columnSpacing: Theme.space24
        rowSpacing: Theme.space24

        RemoteCards {
            id: remoteCards
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            Layout.columnSpan: grid.columns
            visible: page.backend.remote
            backend: page.backend
            onTakeLeaseRequested: page.takeLeaseRequested()
            onReleaseLeaseRequested: page.releaseLeaseRequested()
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            spacing: Theme.space24
            Card {
                objectName: "loopsCard"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                title: qsTr("Loops")
                contentSpacing: Theme.space4

                Row {
                    width: parent.width
                    Repeater {
                        model: [qsTr("Loop"), qsTr("Rate"), qsTr("Core"), qsTr("Run time"),
                                qsTr("Longest"), qsTr("Budget"), qsTr("Overruns")]
                        Text {
                            required property string modelData
                            required property int index
                            width: parent.width * page.loopWidths[index]
                            text: modelData
                            font: Theme.fontLabelCaps
                            color: Theme.textSecondary
                        }
                    }
                }
                Repeater {
                    id: loopRepeater
                    model: page.backend.loops
                    Rectangle {
                        id: loopRow
                        required property int loopId
                        required property string name
                        required property var rateHz
                        required property bool realtime
                        required property string core
                        required property bool running
                        required property var lastRunUs
                        required property var maxRunUs
                        required property var budget
                        required property var overruns
                        required property string runTimeNote
                        objectName: "loop_" + loopId
                        width: parent.width
                        height: Theme.sizeControl
                        color: rowMouse.containsMouse ? Theme.bgHover : "transparent"
                        radius: Theme.radiusSm
                        readonly property var w: page.loopWidths
                        Row {
                            anchors.fill: parent
                            Item {
                                width: parent.width * loopRow.w[0]; height: parent.height
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - Theme.space8
                                    elide: Text.ElideRight
                                    text: (loopRow.name || qsTr("loop")) + "  #" + loopRow.loopId
                                    font: Theme.fontBodyStrong
                                    color: Theme.accentText
                                }
                            }
                            Text {
                                width: parent.width * loopRow.w[1]; anchors.verticalCenter: parent.verticalCenter
                                text: loopRow.rateHz + " Hz" + (loopRow.realtime ? "  RT" : "")
                                font: Theme.fontBodyNumeric; color: Theme.textPrimary
                            }
                            Text {
                                width: parent.width * loopRow.w[2]; anchors.verticalCenter: parent.verticalCenter
                                text: !loopRow.running ? qsTr("not running") : loopRow.core === "any" ? qsTr("Any core")
                                    : loopRow.core.startsWith("core_") ? qsTr("Core %1").arg(loopRow.core.slice(5)) : loopRow.core
                                font: Theme.fontBodyDefault
                                color: loopRow.running ? Theme.textPrimary : Theme.textTertiary
                            }
                            DLReasonHover {
                                width: parent.width * loopRow.w[3]; height: parent.height
                                reason: loopRow.runTimeNote
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    enabled: loopRow.lastRunUs !== undefined
                                    text: page.micros(loopRow.lastRunUs)
                                    font: Theme.fontBodyNumeric; color: Theme.textPrimary
                                }
                            }
                            Text {
                                width: parent.width * loopRow.w[4]; anchors.verticalCenter: parent.verticalCenter
                                text: page.micros(loopRow.maxRunUs)
                                font: Theme.fontBodyNumeric; color: Theme.textPrimary
                            }
                            Item {
                                width: parent.width * loopRow.w[5]; height: parent.height
                                DLProgressBar {
                                    id: budgetBar
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - budgetText.width - Theme.space24
                                    visible: loopRow.budget !== undefined
                                    value: Math.min(1, loopRow.budget || 0)
                                }
                                Text {
                                    id: budgetText
                                    anchors.right: parent.right; anchors.rightMargin: Theme.space12
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: loopRow.budget === undefined ? "—" : Math.round(loopRow.budget * 100) + " %"
                                    font: Theme.fontBodyNumeric
                                    color: (loopRow.budget || 0) > 0.8 ? Theme.stateFault : Theme.textPrimary
                                }
                            }
                            Text {
                                width: parent.width * loopRow.w[6]; anchors.verticalCenter: parent.verticalCenter
                                text: loopRow.overruns === undefined ? "—" : loopRow.overruns
                                font: Theme.fontBodyNumeric
                                color: (loopRow.overruns || 0) > 0 ? Theme.stateFault : Theme.textPrimary
                            }
                        }
                        MouseArea {
                            id: rowMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton
                            cursorShape: Qt.PointingHandCursor
                            onClicked: page.loopRequested(loopRow.loopId)
                        }
                    }
                }
                Text {
                    visible: loopRepeater.count === 0
                    text: page.backend.safeMode ? qsTr("No loop runs in safe mode") : qsTr("No loops configured")
                    font: Theme.fontBodyDefault; color: Theme.textSecondary
                }
                Item { width: 1; height: Theme.space8 }
                Text { text: qsTr("CPU per core"); font: Theme.fontLabelCaps; color: Theme.textSecondary }
                Repeater {
                    model: page.backend.cpuLoad
                    Row {
                        required property var modelData
                        required property int index
                        width: parent.width
                        spacing: Theme.space12
                        Text { width: 80; text: qsTr("Core %1").arg(index); font: Theme.fontBodyDefault; color: Theme.textSecondary }
                        DLProgressBar {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - 80 - 80 - 2 * Theme.space12
                            value: modelData < 0 ? 0 : modelData / 100
                        }
                        Text {
                            width: 80
                            text: modelData < 0 ? qsTr("n/a") : modelData + " %"
                            font: Theme.fontBodyNumeric; color: Theme.textPrimary
                        }
                    }
                }
            }

            Card {
                objectName: "identityCard"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                title: page.backend.deviceName || page.formatId(page.backend.deviceId)
                actions: DLReasonHover {
                    reason: page.backend.actionBlocked.rename || ""
                    DLButton {
                        objectName: "renameButton"
                        text: qsTr("Rename")
                        iconName: "pencil"
                        enabled: !page.backend.actionBlocked.rename
                        onClicked: page.renameRequested()
                    }
                }
                Flow {
                    objectName: "identityRows"
                    width: parent.width
                    spacing: Theme.space12
                    IdentityRow { label: qsTr("Device id"); value: page.formatId(page.backend.deviceId); mono: true }
                    IdentityRow { label: qsTr("Endpoint"); value: page.backend.endpoint; mono: true }
                    IdentityRow {
                        visible: !page.backend.remote && page.backend.endpoint.startsWith("serial://") && page.backend.baud > 0
                        label: qsTr("Link rate")
                        value: qsTr("%1 baud").arg(page.backend.baud)
                    }
                    IdentityRow { label: qsTr("Firmware"); value: page.backend.info.firmware || "" }
                    IdentityRow { label: qsTr("Image"); value: page.backend.info.image || qsTr("Unknown"); mono: true }
                    IdentityRow { label: qsTr("Board"); value: page.backend.info.board || qsTr("Unknown") }
                    IdentityRow { label: qsTr("MCU"); value: page.backend.info.mcu || qsTr("Unknown") }
                    IdentityRow { label: qsTr("Transport"); value: page.backend.info.transport || qsTr("Unknown") }
                    IdentityRow {
                        // The board's PSRAM pins that this device keeps for its PSRAM (closed at boot).
                        visible: (page.backend.info.closedPins || "").length > 0
                        label: qsTr("PSRAM pins"); value: page.backend.info.closedPins || ""
                    }
                    IdentityRow { label: qsTr("Build id"); value: page.backend.info.buildId || ""; mono: true }
                    IdentityRow { label: qsTr("Core protocol"); value: "v" + (page.backend.info.protocol || "") }
                    IdentityRow { label: qsTr("Last reset"); value: page.backend.info.resetReason || qsTr("Unknown") }
                    IdentityRow {
                        label: qsTr("Configuration")
                        value: page.backend.info.layoutInvalid ? qsTr("Saved layout invalid; factory layout running")
                             : page.backend.info.configLoaded ? qsTr("Loaded from storage") : qsTr("Factory defaults")
                    }
                    IdentityRow { label: qsTr("Max payload"); value: (page.backend.info.maxPayload || 0) + " bytes" }
                    IdentityRow { label: qsTr("Capture memory"); value: Math.round((page.backend.info.captureCapacity || 0) / 1024) + " KiB" }
                }
            }

            DeviceSettingsCard {
                id: settingsCard
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                backend: page.backend
            }

            Card {
                objectName: "diagnosticsCard"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                title: qsTr("System diagnostics")
                actions: DLButton {
                    text: qsTr("Read diagnostics")
                    enabled: page.backend.ready
                    onClicked: page.backend.readSystemDiagnostics()
                }
                InfoRow { visible: page.crashSummary !== ""; label: qsTr("Last crash"); value: page.crashSummary }
                Repeater {
                    model: page.diagnosticTasks
                    InfoRow {
                        required property var modelData
                        label: modelData.name
                        value: modelData.detail
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: false
            Layout.preferredWidth: Math.max(400, Math.min(600, grid.width * 0.32))
            Layout.alignment: Qt.AlignTop
            spacing: Theme.space24
            Card {
                objectName: "armCard"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                title: qsTr("Arming")
                contentSpacing: Theme.space8
                actions: [
                    DLStateChip {
                        status: page.backend.safeMode ? DLStateChip.SafeMode
                              : page.backend.armState === 1 ? DLStateChip.Armed
                              : page.backend.armState === 2 ? DLStateChip.Fault : DLStateChip.Disarmed
                        onFaultsRequested: page.faultsRequested()
                    },
                    DLReasonHover {
                        visible: page.backend.armState === 2
                        reason: page.backend.ackBlockedReason
                        DLButton {
                            objectName: "ackButton"
                            text: qsTr("Acknowledge fault")
                            enabled: page.backend.ackEnabled
                            onClicked: page.backend.acknowledge()
                        }
                    }
                ]
                InfoRow { labelWidth: page.sideLabel; wrap: true; label: qsTr("Last disarm"); value: page.backend.reason }
                Item {
                    objectName: "faultsRow"
                    width: parent.width; height: Math.max(Theme.sizeControl, faultCounts.implicitHeight)
                    InfoRow {
                        id: faultCounts
                        width: parent.width - openFaults.width - Theme.space8
                        wrap: true
                        anchors.verticalCenter: parent.verticalCenter
                        labelWidth: page.sideLabel
                        label: qsTr("Faults")
                        value: qsTr("%1 active · %2 since boot").arg(page.backend.activeFaults).arg(page.backend.faultHistory)
                        valueColor: page.backend.activeFaults > 0 ? Theme.stateFault : Theme.textPrimary
                    }
                    DLButton {
                        id: openFaults
                        objectName: "openFaultsButton"
                        anchors.right: parent.right
                        text: qsTr("Open")
                        iconName: "bell"
                        Accessible.name: qsTr("Open faults")
                        onClicked: page.faultsRequested()
                    }
                }
                Repeater {
                    model: page.backend.armChecks
                    DLCheckItem {
                        required property var modelData
                        width: parent.width
                        label: modelData.label
                        detail: modelData.detail
                        status: modelData.state === "pass" ? DLCheckItem.Pass
                              : modelData.state === "fail" ? DLCheckItem.Fail : DLCheckItem.Pending
                    }
                }
            }

            Card {
                objectName: "configCard"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                title: qsTr("Configuration")
                actions: DLBadge {
                    visible: page.backend.unsaved
                    text: qsTr("Unsaved")
                    tone: DLBadge.Unsaved
                }
                Text {
                    width: parent.width
                    wrapMode: Text.Wrap
                    text: page.backend.configBusy ? qsTr("Working…")
                        : page.backend.unsaved ? qsTr("Changes apply now and are lost at reboot unless saved.")
                        : qsTr("The device runs its saved configuration.")
                    font: Theme.fontBodyDefault; color: Theme.textSecondary
                }
                Repeater {
                    model: page.backend.unsavedChanges
                    Text {
                        required property string modelData
                        width: parent.width; elide: Text.ElideRight
                        text: "•  " + modelData
                        font: Theme.fontBodyDefault; color: Theme.textPrimary
                    }
                }
                Flow {
                    width: parent.width
                    spacing: Theme.space8
                    Repeater {
                        model: [
                            {key: "save", text: qsTr("Save"), icon: "save", kind: DLButton.Primary},
                            {key: "revert", text: qsTr("Revert"), icon: "undo-2", kind: DLButton.Secondary},
                            {key: "reboot", text: qsTr("Reboot"), icon: "rotate-ccw", kind: DLButton.Secondary},
                            {key: "saveAndReboot", text: qsTr("Save and reboot"), icon: "", kind: DLButton.Secondary},
                            {key: "factoryReset", text: qsTr("Factory reset"), icon: "trash-2", kind: DLButton.Danger}
                        ]
                        DLReasonHover {
                            required property var modelData
                            reason: page.backend.actionBlocked[modelData.key] || ""
                            DLButton {
                                objectName: "device_" + parent.modelData.key
                                text: parent.modelData.text
                                iconName: parent.modelData.icon
                                kind: parent.modelData.kind
                                enabled: !page.backend.actionBlocked[parent.modelData.key]
                                onClicked: {
                                    const key = parent.modelData.key
                                    if (key === "factoryReset") page.factoryResetRequested()
                                    else if (key === "reboot") page.rebootRequested(false)
                                    else if (key === "saveAndReboot") page.rebootRequested(true)
                                    else page.backend[key]()
                                }
                            }
                        }
                    }
                }
            }

            Card {
                objectName: "firmwareCard"
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                title: qsTr("Firmware update")
                InfoRow { labelWidth: page.sideLabel; wrap: true; label: qsTr("Running"); value: page.backend.firmware.running || "" }
                InfoRow { labelWidth: page.sideLabel; wrap: true; label: qsTr("Slots"); value: page.backend.firmware.slots || "—" }
                InfoRow { labelWidth: page.sideLabel; wrap: true; label: qsTr("Last update"); value: page.backend.firmware.lastUpdate || qsTr("None from this computer") }
                Text {
                    objectName: "firmwareState"
                    width: parent.width; wrapMode: Text.Wrap
                    visible: text.length > 0
                    text: page.backend.firmware.state || ""
                    font: Theme.fontBodyDefault; color: Theme.statePending
                }
                Text {
                    width: parent.width; wrapMode: Text.Wrap
                    visible: text.length > 0
                    text: page.backend.firmware.note || ""
                    font: Theme.fontCaption; color: Theme.textSecondary
                }
                Flow {
                    width: parent.width
                    spacing: Theme.space8
                    DLButton {
                        objectName: "openFirmwareButton"
                        text: qsTr("Versions…"); iconName: "download"
                        onClicked: page.firmwareRequested()
                    }
                    DLReasonHover {
                        reason: page.backend.firmware.updateBlocked || ""
                        DLButton {
                            id: chooseImageButton
                            objectName: "chooseImageButton"
                            text: qsTr("Choose image…")
                            iconName: "upload"
                            enabled: !page.backend.firmware.updateBlocked
                            onClicked: page.updateRequested(chooseImageButton)
                        }
                    }
                    DLReasonHover {
                        visible: page.backend.firmware.canConfirm === true
                        reason: page.backend.firmware.confirmBlocked || ""
                        DLButton {
                            objectName: "confirmFirmwareButton"
                            text: qsTr("Confirm running build"); iconName: "check"; kind: DLButton.Primary
                            enabled: !page.backend.firmware.confirmBlocked
                            onClicked: page.backend.confirmFirmware()
                        }
                    }
                    DLReasonHover {
                        visible: page.backend.firmware.canRollBack === true
                        reason: page.backend.firmware.confirmBlocked || ""
                        DLButton {
                            objectName: "rollBackButton"
                            text: qsTr("Roll back"); iconName: "undo-2"
                            enabled: !page.backend.firmware.confirmBlocked
                            onClicked: page.backend.rollBackFirmware()
                        }
                    }
                    DLReasonHover {
                        visible: page.backend.firmware.canAbort === true
                        reason: page.backend.firmware.abortBlocked || ""
                        DLButton {
                            objectName: "abortPreparedButton"
                            text: qsTr("Abort update"); iconName: "x"
                            enabled: !page.backend.firmware.abortBlocked
                            onClicked: page.backend.abortPreparedUpdate()
                        }
                    }
                }
            }
        }
    }
}
