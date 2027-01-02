import QtQuick
import DriveLink.Style

// An installation of the Firmware page: the question before it, then `firmware.job`.
UpdateDialog {
    id: dialog
    objectName: "firmwareDialog"
    prefix: "firmwareJob"

    required property var firmware
    signal assignAllRequested()

    readonly property var plan: firmware.plan
    readonly property var job: firmware.job
    update: job
    chooseTitle: qsTr("Install %1?").arg(choice.fileName || "")
    installBlocked: firmware.blocked
    canChooseAnother: false
    measuredPhase: "measured"
    closeIsPrimary: job.heldBack !== true && job.canComplete !== true
    rows: choosing ? [
        {label: qsTr("Installed"), value: plan.from || "", mono: true},
        {label: qsTr("New"), value: plan.version || "", mono: true},
        {label: qsTr("Configuration"), value: plan.canBackUp !== true ? qsTr("Can't be saved first")
                                            : firmware.backup ? qsTr("Saved to a file first") : qsTr("Not saved")}
    ] : []
    onInstallRequested: firmware.install()
    onAbortRequested: firmware.abort()
    onCloseRequested: firmware.closeJob()

    function ask() { choice = {fileName: plan.version, ok: true} }

    // The question is about one version on one device.
    readonly property string planned: plan.version || ""
    onPlannedChanged: if (choosing && planned !== choice.fileName) cancel()

    Column {
        width: parent.width
        spacing: Theme.space8
        Repeater {
            model: dialog.choosing ? (dialog.plan.steps || []).filter(step => step.erases.length > 0) : []
            Text {
                required property var modelData
                width: parent.width; wrapMode: Text.Wrap
                textFormat: Text.PlainText
                text: qsTr("Erases: %1").arg(modelData.erases)
                font: Theme.fontBodyDefault; color: Theme.textPrimary
            }
        }
        Text {
            width: parent.width; wrapMode: Text.Wrap
            text: (dialog.backend.unsaved ? qsTr("Unsaved changes are lost at the restart. ") : "")
                + qsTr("The device restarts, and DriveLink disconnects from it until the installation ends. DISARM has no link meanwhile, and the device refuses ARM.")
            font: Theme.fontBodyDefault; color: Theme.textSecondary
        }
    }
    updateActions: [
        DLReasonHover {
            visible: dialog.job.heldBack === true
            reason: dialog.job.confirmBlocked || ""
            DLButton {
                objectName: "firmwareGoBack"
                text: qsTr("Go back"); iconName: "undo-2"
                enabled: !dialog.job.confirmBlocked
                onClicked: dialog.firmware.goBack()
            }
        },
        DLReasonHover {
            visible: dialog.job.heldBack === true
            reason: dialog.job.confirmBlocked || ""
            DLButton {
                objectName: "firmwareKeep"
                text: qsTr("Keep"); iconName: "check"; kind: DLButton.Primary
                enabled: !dialog.job.confirmBlocked
                onClicked: dialog.firmware.keep()
            }
        },
        DLButton {
            objectName: "firmwareAssign"
            visible: dialog.job.canComplete === true
            text: qsTr("Auto-assign all…"); kind: DLButton.Primary
            enabled: dialog.backend.ready
            onClicked: { dialog.firmware.closeJob(); dialog.assignAllRequested() }
        }
    ]
}
