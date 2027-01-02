pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import DriveLink.Style

// The Firmware page (distribution/design.md, section 13): the boards, the versions of a channel or files of this computer,
// and the backups on the left, what the selected version or the files mean for this device on the right. It works without a device: then it only lists. Everything it
// says about a version comes from host/update, through `firmware` (FirmwareUpdater).
Flickable {
    id: page
    objectName: "firmwarePage"

    required property var firmware
    required property var backend
    signal installRequested()
    signal settingsRequested()
    signal assignAllRequested()
    signal closeRequested()
    signal fileRequested(controller: int, launcher: Item) // of this computer, for FirmwareUpdater.chooseFile()
    signal backupRequested(launcher: Item)

    readonly property bool ofFiles: firmware.channel === "files"
    readonly property string filesBlocked: backend.armState === 1 || backend.arming ? qsTr("Disarm the device first.") : ""
    readonly property var list: firmware.list
    readonly property var device: firmware.device
    readonly property var plan: firmware.plan
    readonly property bool planned: plan.version !== undefined
    readonly property var entry: ofFiles ? ({}) : firmware.versions.find(row => row.version === firmware.selected) || ({})
    // A build that runs unconfirmed, also one that waits since an earlier window.
    readonly property bool unconfirmed: backend.ready && backend.firmware.canConfirm === true && !firmware.installing

    contentHeight: column.implicitHeight + 2 * Theme.space24
    clip: true
    boundsBehavior: Flickable.StopAtBounds

    // Plain text: versions, notes and changelogs come from the network and must never be read as markup.
    component Body: Text {
        width: parent.width; wrapMode: Text.Wrap
        visible: text.length > 0
        textFormat: Text.PlainText
        font: Theme.fontBodyDefault; color: Theme.textPrimary
    }
    component Caption: Body { font: Theme.fontCaption; color: Theme.textSecondary }

    function badgeTone(tone) {
        return tone === "ok" ? DLBadge.Ok : tone === "pending" ? DLBadge.Pending : tone === "fault" ? DLBadge.Fault : DLBadge.Neutral
    }
    function toneColor(tone) {
        return tone === "ok" ? Theme.stateOk : tone === "pending" ? Theme.statePending : tone === "fault" ? Theme.stateFault : Theme.accentDefault
    }

    Column {
        id: column
        x: Theme.space24; y: Theme.space24
        width: page.width - 2 * Theme.space24
        spacing: Theme.space24

        Item {
            width: parent.width; height: Theme.sizeControl
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Firmware")
                font: Theme.fontTitlePage; color: Theme.textPrimary
            }
            DLIconButton {
                objectName: "firmwareClose"
                anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                iconName: "x"; toolTipText: qsTr("Close")
                onClicked: page.closeRequested()
            }
        }

        Callout {
            objectName: "firmwareUnconfirmed"
            visible: page.unconfirmed
            color: Theme.statePendingSubtle; tone: Theme.statePending
            iconName: "info"
            spacing: Theme.space12
            Body { text: qsTr("The running firmware isn't confirmed. A restart goes back to the one before."); font: Theme.fontBodyStrong }
            Body {
                text: qsTr("Motors, encoders and servos without a hardware unit get one with Auto-assign all in Layout. A BNO055 needs its bus, which you set by hand there.")
            }
            Row {
                spacing: Theme.space8
                DLReasonHover {
                    reason: page.backend.firmware.confirmBlocked || ""
                    DLButton {
                        objectName: "firmwarePageKeep"
                        kind: DLButton.Primary
                        text: qsTr("Keep"); iconName: "check"
                        enabled: !page.backend.firmware.confirmBlocked
                        onClicked: page.backend.confirmFirmware()
                    }
                }
                DLReasonHover {
                    visible: page.backend.firmware.canRollBack === true
                    reason: page.backend.firmware.confirmBlocked || ""
                    DLButton {
                        objectName: "firmwarePageGoBack"
                        text: qsTr("Go back"); iconName: "undo-2"
                        enabled: !page.backend.firmware.confirmBlocked
                        onClicked: page.backend.rollBackFirmware()
                    }
                }
                DLButton {
                    objectName: "firmwarePageAssign"
                    kind: DLButton.Ghost
                    text: qsTr("Auto-assign all…")
                    onClicked: page.assignAllRequested()
                }
            }
        }

        RowLayout {
            width: parent.width
            spacing: Theme.space24

            Column {
                Layout.preferredWidth: 2
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                spacing: Theme.space24

                Card {
                    objectName: "firmwareBoards"
                    width: parent.width
                    title: qsTr("Boards")
                    contentSpacing: Theme.space12
                    Caption {
                        objectName: "firmwareDeviceState"
                        text: page.device.state === "none" ? qsTr("No device is connected. Connect one to see which versions fit it.")
                            : page.device.state === "waiting" ? qsTr("The boards are read once the device is disarmed and idle.")
                            : page.device.state === "reading" ? qsTr("Reading the boards…") : ""
                    }
                    Body { objectName: "firmwareDeviceError"; text: page.device.error || ""; color: Theme.stateFault }
                    Caption { text: page.device.next || "" }
                    DLButton {
                        objectName: "firmwareReadAgain"
                        visible: page.device.state === "failed"
                        text: qsTr("Read again"); iconName: "refresh-cw"
                        onClicked: page.firmware.readAgain()
                    }
                    Repeater {
                        model: page.device.boards
                        delegate: Item {
                            id: board
                            required property var modelData
                            width: parent.width
                            height: boardTexts.implicitHeight
                            Column {
                                id: boardTexts
                                width: parent.width - boardVersion.width - Theme.space12
                                Body { text: board.modelData.title; font: Theme.fontBodyStrong; wrapMode: Text.NoWrap; elide: Text.ElideRight }
                                Caption { text: board.modelData.detail }
                            }
                            Text {
                                id: boardVersion
                                anchors.right: parent.right
                                text: board.modelData.version || "—"
                                textFormat: Text.PlainText
                                font: Theme.fontMonoDefault
                                color: board.modelData.tone === "pending" ? Theme.statePending : Theme.textPrimary
                            }
                        }
                    }
                    Caption {
                        visible: page.device.older === true
                        text: qsTr("This device is too old for everything but an update of its firmware. Its configuration can't be saved first.")
                    }
                }

                Card {
                    objectName: "firmwareVersions"
                    width: parent.width
                    title: qsTr("Versions")
                    actions: DLButton {
                        objectName: "firmwareRefresh"
                        visible: !page.ofFiles
                        enabled: page.list.state !== "loading"
                        text: qsTr("Refresh"); iconName: "refresh-cw"
                        onClicked: page.firmware.refresh()
                    }
                    Row {
                        spacing: Theme.space4
                        Repeater {
                            model: [{value: "release", name: "firmwareRelease", text: qsTr("Release")},
                                    {value: "main", name: "firmwareMain", text: qsTr("Main")},
                                    {value: "files", name: "firmwareFiles", text: qsTr("Files")}]
                            delegate: DLTabButton {
                                required property var modelData
                                objectName: modelData.name
                                text: modelData.text
                                checkable: false
                                checked: page.firmware.channel === modelData.value
                                onClicked: page.firmware.channel = modelData.value
                            }
                        }
                    }
                    DLProgressBar { width: parent.width; visible: !page.ofFiles && page.list.state === "loading"; indeterminate: true }
                    Body { objectName: "firmwareListError"; text: page.ofFiles ? "" : page.list.error || ""; color: Theme.stateFault }
                    Caption { text: page.ofFiles ? "" : page.list.next || "" }
                    Caption {
                        objectName: "firmwareListNote"
                        text: page.ofFiles ? (page.firmware.files.length > 0 ? qsTr("Firmware that you have as a file: a package (.zip) or a single image (.bin).")
                                                                             : qsTr("Connect a device to install files on it."))
                            : page.list.state === "none" ? qsTr("This channel has no version yet.")
                            : page.list.offline ? qsTr("The list is from %1. A newer one couldn't be loaded: %2").arg(page.list.published).arg(page.list.offline)
                            : ""
                    }
                    Column {
                        width: parent.width
                        spacing: Theme.space4
                        Repeater {
                            model: page.ofFiles ? [] : page.firmware.versions
                            delegate: VersionRow {
                                width: parent.width
                                selected: page.firmware.selected === modelData.version
                                badgeTone: page.badgeTone(modelData.tone)
                                onClicked: page.firmware.selected = modelData.version
                            }
                        }
                    }
                    Repeater {
                        // By count: the button that opened the picker gets the focus back.
                        model: page.ofFiles ? page.firmware.files.length : 0
                        delegate: Item {
                            id: file
                            required property int index
                            readonly property var modelData: page.firmware.files[index] || ({})
                            readonly property string name: "firmwareFile" + (modelData.controller < 0 ? "Main" : modelData.controller)
                            readonly property bool chosen: modelData.state !== ""
                            width: parent.width
                            height: fileTexts.implicitHeight
                            Column {
                                id: fileTexts
                                width: parent.width - fileActions.width - Theme.space12
                                spacing: Theme.space4
                                Body { text: file.modelData.title; font: Theme.fontBodyStrong; wrapMode: Text.NoWrap; elide: Text.ElideRight }
                                Caption {
                                    objectName: file.name + "Text"
                                    wrapMode: Text.WrapAnywhere
                                    text: !file.chosen ? qsTr("No file chosen")
                                        : file.modelData.state === "reading" ? qsTr("Reading %1…").arg(file.modelData.name)
                                        : file.modelData.version ? qsTr("%1 · %2").arg(file.modelData.name).arg(file.modelData.version) : file.modelData.name
                                }
                                Caption { objectName: file.name + "Error"; text: file.modelData.error || ""; color: Theme.stateFault }
                            }
                            Row {
                                id: fileActions
                                anchors.right: parent.right
                                spacing: Theme.space4
                                DLReasonHover {
                                    reason: page.filesBlocked
                                    DLButton {
                                        id: chooseFile
                                        objectName: file.name
                                        text: file.chosen ? qsTr("Change…") : qsTr("Choose…"); iconName: "folder-open"
                                        enabled: page.filesBlocked === ""
                                        onClicked: page.fileRequested(file.modelData.controller, chooseFile)
                                    }
                                }
                                DLIconButton {
                                    objectName: file.name + "Remove"
                                    visible: file.chosen
                                    iconName: "x"; toolTipText: qsTr("Remove")
                                    onClicked: page.firmware.removeFile(file.modelData.controller)
                                }
                            }
                        }
                    }
                }

                Card {
                    objectName: "firmwareBackups"
                    width: parent.width
                    title: qsTr("Configuration backup")
                    contentSpacing: Theme.space12
                    Caption { text: qsTr("DriveLink saves the configuration to a file before it installs firmware. Restoring one shows its differences first.") }
                    DLReasonHover {
                        reason: page.firmware.restore.blocked
                        DLButton {
                            id: chooseBackup
                            objectName: "firmwareRestore"
                            text: qsTr("Restore a backup…"); iconName: "folder-open"
                            enabled: page.firmware.restore.blocked === ""
                            onClicked: page.backupRequested(chooseBackup)
                        }
                    }
                }
            }

            Card {
                objectName: "firmwareDetails"
                Layout.preferredWidth: 3
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                title: page.ofFiles ? qsTr("Files of this computer") : page.firmware.selected || qsTr("No version selected")
                actions: DLBadge {
                    // The plan follows the choices below, the row in the list doesn't.
                    readonly property bool ofPlan: page.planned && !page.entry.withdrawn && !page.entry.installed
                    objectName: "firmwareBadge"
                    visible: text.length > 0
                    text: (ofPlan ? page.plan.badge : page.entry.label) || ""
                    tone: page.badgeTone(ofPlan ? page.plan.badgeTone : page.entry.tone)
                }
                Caption { text: page.ofFiles ? (page.planned ? "" : page.firmware.blocked) : page.entry.published ? qsTr("Published %1").arg(page.entry.published) : page.firmware.versions.length ? qsTr("Choose a version on the left.") : qsTr("The list has no version to show.") }

                Callout {
                    objectName: "firmwareVerdict"
                    visible: page.planned
                    color: Theme.bgRaised
                    tone: page.toneColor(page.plan.tone)
                    iconName: page.plan.tone === "ok" ? "circle-check" : page.plan.tone === "fault" ? "circle-alert" : "info"
                    spacing: Theme.space8
                    Body { objectName: "firmwareHeadline"; text: page.plan.headline || ""; font: Theme.fontBodyStrong }
                    Repeater {
                        model: page.plan.findings || []
                        Body {
                            required property var modelData
                            text: modelData.text
                            color: modelData.tone === "fault" ? Theme.stateFault : Theme.textSecondary
                        }
                    }
                }
                Body { objectName: "firmwarePlanError"; text: page.plan.error || "" }

                Column {
                    width: parent.width
                    spacing: Theme.space12
                    visible: page.planned && (page.plan.steps || []).length > 0
                    Body { text: qsTr("What happens"); font: Theme.fontBodyStrong }
                    Repeater {
                        model: page.plan.steps || []
                        delegate: Row {
                            id: step
                            required property var modelData
                            required property int index
                            objectName: "firmwareStep" + index
                            width: parent.width
                            spacing: Theme.space8
                            Text {
                                width: Theme.space24
                                text: qsTr("%1.").arg(step.index + 1)
                                font: Theme.fontBodyNumeric; color: Theme.textSecondary
                            }
                            Column {
                                width: parent.width - Theme.space24 - parent.spacing
                                spacing: Theme.space4
                                Body { text: step.modelData.text; color: step.modelData.byUser ? Theme.statePending : Theme.textPrimary }
                                Caption { text: step.modelData.erases ? qsTr("Erases: %1").arg(step.modelData.erases) : "" }
                                CommandLine { command: step.modelData.command; backend: page.backend }
                            }
                        }
                    }
                }

                Column {
                    width: parent.width
                    visible: page.planned && page.plan.verdict !== "refused"
                    DLCheckBox {
                        objectName: "firmwareBackup"
                        visible: page.plan.canBackUp === true
                        text: qsTr("Save the configuration to a file first")
                        checked: page.firmware.backup
                        onToggled: page.firmware.backup = checked
                    }
                    DLCheckBox {
                        objectName: "firmwareMainOnly"
                        visible: page.plan.canLeaveAuxes === true || page.firmware.mainOnly
                        text: qsTr("Update only the main controller")
                        checked: page.firmware.mainOnly
                        onToggled: page.firmware.mainOnly = checked
                    }
                    Caption {
                        objectName: "firmwareMainOnlyWarning"
                        text: page.firmware.mainOnly ? qsTr("ARM stays blocked until every aux controller has the same version as the main controller.") : ""
                    }
                }

                DLCheckBox {
                    objectName: "firmwareTrust"
                    visible: page.planned && page.plan.needsTrust === true && page.plan.verdict !== "refused"
                    text: qsTr("These files aren't from DriveLink's list. I trust their source")
                    checked: page.firmware.trusted
                    onToggled: page.firmware.trusted = checked
                }

                Row {
                    visible: page.planned
                    spacing: Theme.space12
                    DLReasonHover {
                        reason: page.firmware.blocked
                        DLButton {
                            objectName: "firmwareInstall"
                            kind: DLButton.Primary
                            text: qsTr("Install…"); iconName: "upload"
                            enabled: page.firmware.blocked === ""
                            onClicked: page.installRequested()
                        }
                    }
                    DLButton {
                        objectName: "firmwareOpenSettings"
                        visible: page.plan.needsApp === true
                        text: qsTr("Open Settings")
                        onClicked: page.settingsRequested()
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: page.entry.downloaded === true ? qsTr("Already downloaded")
                            : page.plan.size > 0 ? qsTr("%1 MB to download").arg((page.plan.size / 1e6).toFixed(1)) : ""
                        font: Theme.fontCaption; color: Theme.textSecondary
                    }
                }

                Body { visible: changes.text.length > 0; text: qsTr("What's new"); font: Theme.fontBodyStrong }
                Caption { id: changes; objectName: "firmwareChanges"; text: page.entry.changelog || "" }
            }
        }
    }
}
