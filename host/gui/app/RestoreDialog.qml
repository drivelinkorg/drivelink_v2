import QtQuick
import DriveLink.Style

// A configuration backup before it is restored, with every difference, and how it ended (ConfigRestore). Like DLDialog it is not a
// Qt modal: the shell's scrim blocks only the page, so DISARM stays live.
Rectangle {
    id: dialog
    objectName: "restoreDialog"

    required property var restore
    required property var backend
    signal restartRequested()

    readonly property var view: restore.view
    readonly property bool reading: view.state === "reading"
    readonly property bool review: view.state === "review"
    readonly property bool restoring: view.state === "restoring"
    readonly property bool ended: view.state === "ended"
    readonly property var differences: view.rows || []
    readonly property var problems: view.problems || []
    readonly property bool compared: (review || restoring) && view.rows !== undefined
    readonly property string other: view.other || ""
    readonly property string why: !compared ? qsTr("This file can't be restored.")
        : differences.length === 0 ? qsTr("There is nothing to restore.")
        : restore.blocked !== "" ? restore.blocked
        : other !== "" && !otherDevice.checked ? qsTr("Confirm first that the file is meant for this device.") : ""
    // The room between the dialog and the edges of the page.
    property real available: 720

    visible: reading || review || restoring || ended
    width: 640
    height: column.implicitHeight + 2 * Theme.space24
    color: Theme.bgRaised
    radius: Theme.radiusLg
    border.width: Theme.borderWidth
    border.color: Theme.borderDefault

    // The yes is about one file.
    onReadingChanged: if (reading) otherDevice.checked = false

    DLShadow { dialog: true; radius: parent.radius }

    // Plain text: names and values come from a file.
    component Body: Text {
        width: parent.width; wrapMode: Text.Wrap
        visible: text.length > 0
        textFormat: Text.PlainText
        font: Theme.fontBodyDefault; color: Theme.textPrimary
    }

    Column {
        id: column
        x: Theme.space24; y: Theme.space24
        width: parent.width - 2 * Theme.space24
        spacing: Theme.space16

        Body {
            objectName: "restoreTitle"
            text: dialog.restoring ? qsTr("Restoring the configuration") : dialog.ended ? qsTr("Restore a backup") : qsTr("Restore this backup?")
            font: Theme.fontTitleSection
        }
        Column {
            width: parent.width
            spacing: Theme.space4
            InfoRow { visible: !dialog.ended; label: qsTr("File"); value: dialog.view.fileName || "" }
            InfoRow { visible: value.length > 0; label: qsTr("Backup of"); value: dialog.view.device || "" }
        }
        Callout {
            objectName: "restoreOutcome"
            visible: dialog.ended
            color: Theme.bgApp
            tone: dialog.view.tone === "ok" ? Theme.stateOk : dialog.view.tone === "fault" ? Theme.stateFault
                : dialog.view.tone === "pending" ? Theme.statePending : Theme.accentDefault
            iconName: dialog.view.tone === "ok" ? "circle-check" : dialog.view.tone === "fault" ? "circle-alert" : "info"
            spacing: Theme.space8
            Body { objectName: "restoreHeadline"; text: dialog.view.headline || ""; font: Theme.fontBodyStrong }
            Body { objectName: "restoreExplanation"; text: dialog.view.explanation || ""; color: Theme.textSecondary }
        }
        Body { visible: dialog.reading; text: qsTr("Reading the file…"); color: Theme.textSecondary }
        Body { objectName: "restoreProblem"; text: dialog.problems.slice(0, 8).join("\n"); color: Theme.stateFault }
        Body { text: dialog.problems.length > 8 ? qsTr("… and %1 more").arg(dialog.problems.length - 8) : ""; color: Theme.stateFault }

        Body {
            objectName: "restoreSame"
            text: dialog.compared && dialog.differences.length === 0 ? qsTr("The device has this configuration already.") : ""
        }
        Body { visible: dialog.compared && dialog.differences.length > 0; text: qsTr("What changes on the device"); font: Theme.fontBodyStrong }
        Flickable {
            objectName: "restoreDifferences"
            width: parent.width
            visible: dialog.compared && dialog.differences.length > 0
            height: Math.min(rows.implicitHeight, Math.max(160, dialog.available - 420))
            contentHeight: rows.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            Column {
                id: rows
                width: parent.width - Theme.space12
                spacing: Theme.space12
                Repeater {
                    model: dialog.differences
                    delegate: Column {
                        id: entry
                        required property var modelData
                        required property int index
                        objectName: "restoreEntry" + index
                        width: parent.width
                        spacing: Theme.space4
                        Row {
                            spacing: Theme.space8
                            Text {
                                text: entry.modelData.title
                                textFormat: Text.PlainText
                                font: Theme.fontBodyStrong; color: Theme.textPrimary
                            }
                            DLBadge {
                                visible: entry.modelData.action !== ""
                                size: DLBadge.Sm
                                text: entry.modelData.action === "add" ? qsTr("Added") : entry.modelData.action === "remove" ? qsTr("Removed") : qsTr("Replaced")
                                tone: entry.modelData.action === "remove" ? DLBadge.Fault : DLBadge.Pending
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: entry.modelData.detail
                                textFormat: Text.PlainText
                                font: Theme.fontMonoSmall; color: Theme.textSecondary
                            }
                        }
                        Repeater {
                            model: entry.modelData.params
                            delegate: Row {
                                id: param
                                required property var modelData
                                x: Theme.space12
                                width: parent.width - x
                                spacing: Theme.space8
                                Text {
                                    width: 200
                                    text: param.modelData.name
                                    textFormat: Text.PlainText; elide: Text.ElideRight
                                    font: Theme.fontMonoSmall; color: Theme.textSecondary
                                }
                                Text {
                                    width: parent.width - 200 - parent.spacing
                                    text: qsTr("%1 → %2").arg(param.modelData.from).arg(param.modelData.to)
                                    textFormat: Text.PlainText; wrapMode: Text.Wrap
                                    font: Theme.fontMonoSmall; color: Theme.textPrimary
                                }
                            }
                        }
                    }
                }
            }
        }
        Callout {
            visible: dialog.compared && dialog.other !== ""
            color: Theme.statePendingSubtle; tone: Theme.statePending
            iconName: "triangle-alert"
            spacing: Theme.space8
            Body { objectName: "restoreOther"; text: dialog.other; font: Theme.fontBodyStrong }
            Body { text: qsTr("Its pins, motor settings and calibration may not fit this one. Check them before you arm.") }
            DLCheckBox {
                id: otherDevice
                objectName: "restoreOtherDevice"
                enabled: dialog.review
                text: qsTr("Restore it on this device all the same")
            }
        }
        Body {
            visible: dialog.compared && dialog.differences.length > 0
            text: dialog.view.restart === true ? qsTr("DriveLink saves the configuration on the device. Some of it is used only after a restart, which you start yourself.")
                                               : qsTr("DriveLink saves the configuration on the device. No restart is needed.")
            font: Theme.fontCaption; color: Theme.textSecondary
        }
        DLProgressBar { width: parent.width; visible: dialog.restoring; indeterminate: true }

        Row {
            anchors.right: parent.right
            spacing: Theme.space8
            visible: !dialog.restoring
            DLButton {
                objectName: "restoreClose"
                text: dialog.ended || !dialog.compared || dialog.differences.length === 0 ? qsTr("Close") : qsTr("Cancel")
                onClicked: dialog.restore.close()
            }
            DLReasonHover {
                visible: dialog.review && dialog.compared && dialog.differences.length > 0
                reason: dialog.why
                DLButton {
                    objectName: "restoreAccept"
                    kind: DLButton.Primary
                    text: qsTr("Restore and save"); iconName: "save"
                    enabled: dialog.why === ""
                    onClicked: dialog.restore.restore(otherDevice.checked)
                }
            }
            DLReasonHover {
                visible: dialog.ended && dialog.view.restart === true
                reason: (dialog.backend.actionBlocked || {}).reboot || ""
                DLButton {
                    objectName: "restoreRestart"
                    kind: DLButton.Primary
                    text: qsTr("Restart the device"); iconName: "refresh-cw"
                    enabled: !(dialog.backend.actionBlocked || {}).reboot
                    onClicked: { dialog.restore.close(); dialog.restartRequested() }
                }
            }
        }
    }
}
