import QtQuick
import DriveLink.Style

// G3 "Update firmware" (writing, waiting to confirm, rolled back): the main
// controller's image, then the running or finished update from `backend.ota`.
UpdateDialog {
    id: dialog
    objectName: "otaDialog"
    prefix: "ota"
    update: backend.ota
    readonly property var ota: update
    chooseTitle: qsTr("Update firmware")
    measuredPhase: "writing"
    installBlocked: backend.firmware.updateBlocked || ""
    chooseBlocked: installBlocked
    closeIsPrimary: ota.canConfirm !== true
    rows: choosing ? [
        {label: qsTr("Image"), value: choice.fileName + (choice.size ? " · " + choice.size : "")},
        {label: qsTr("Versions"), value: choice.versions},
        {label: qsTr("SHA-256"), value: choice.sha, mono: true},
        {label: qsTr("Built"), value: [choice.project || "", choice.built || ""].filter(t => t.length > 0).join(" · ")}
    ] : [
        {label: qsTr("Image"), value: (ota.fileName || "") + " · " + (ota.size || "")},
        {label: qsTr("Versions"), value: ota.versions},
        {label: qsTr("SHA-256"), value: ota.sha, mono: true}
    ]
    onChoosingChanged: if (choosing) unconfirmed.checked = false
    onInstallRequested: backend.startUpdate(!unconfirmed.checked)
    onAbortRequested: backend.abortUpdate()
    onCloseRequested: backend.closeUpdate()

    Text {
        width: parent.width; wrapMode: Text.Wrap
        text: (dialog.choice.sameBuild ? qsTr("This build is already running. ") : "")
            + (dialog.backend.unsaved ? qsTr("Unsaved changes are lost at the reboot. ") : "")
            + qsTr("The device writes the inactive slot, reboots once into it and is confirmed after DriveLink checks the running build.")
        font: Theme.fontBodyDefault; color: Theme.textSecondary
    }
    Text {
        objectName: "otaImageWarning"
        width: parent.width; wrapMode: Text.Wrap
        visible: text.length > 0
        text: dialog.choice.imageWarning || ""
        font: Theme.fontBodyStrong; color: Theme.stateFault
    }
    DLCheckBox {
        id: unconfirmed
        objectName: "otaNoConfirm"
        text: qsTr("Install without confirming (a reset rolls back)")
    }
    updateActions: [
        DLButton {
            objectName: "otaStopReconnect"
            visible: dialog.backend.reconnecting
            text: qsTr("Stop and disconnect"); kind: DLButton.Secondary
            onClicked: dialog.backend.disconnectDevice()
        },
        DLButton {
            objectName: "otaRollBack"
            visible: dialog.ota.canRollBack === true
            text: qsTr("Roll back"); iconName: "undo-2"; kind: DLButton.Secondary
            onClicked: dialog.backend.rollBackFirmware()
        },
        DLButton {
            objectName: "otaConfirm"
            visible: dialog.ota.canConfirm === true
            text: qsTr("Confirm"); iconName: "check"; kind: DLButton.Primary
            onClicked: dialog.backend.confirmFirmware()
        }
    ]
}
