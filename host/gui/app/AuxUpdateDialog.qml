import QtQuick
import DriveLink.Style

// An aux controller's firmware update: the chosen image for the aux with
// row key `node`, then the running or finished update from
// `backend.auxUpdate`. Not in Figma, by decision (design-figma.md).
UpdateDialog {
    id: dialog
    objectName: "auxUpdateDialog"
    prefix: "auxUpdate"
    property string node
    readonly property var card: backend.auxControllers
    // Its unfinished update goes on with a new choice of the same image, so
    // that one doesn't block it.
    readonly property bool unfinished: node.length > 0 && (card.unfinished || {}).key === node && card.unfinished.recovery !== true
    chooseBlocked: (unfinished ? card.actionBlocked : card.updateBlocked) || ""
    // It goes on with the unfinished update on the device.
    readonly property bool resuming: (choice.resume || "").length > 0
    update: backend.auxUpdate
    // By the row, so that the title names the aux also while its image is read or when it was refused.
    readonly property string label: ((card.rows || []).find(row => row.key === node) || choice).label || ""
    chooseTitle: resuming || unfinished ? qsTr("Continue the update of %1").arg(label) : qsTr("Update %1").arg(label)
    measuredPhase: "receiving"
    installBlocked: (resuming ? card.actionBlocked : card.updateBlocked)
        || (choice.mismatch === true && !mismatch.checked ? qsTr("Allow the version difference to install this image") : "")
    readonly property var shown: choosing ? choice : update
    rows: [
        {label: qsTr("Image"), value: (shown.fileName || "") + (shown.size ? " · " + shown.size : "")},
        {label: qsTr("Versions"), value: shown.versions},
        {label: qsTr("Built for"), value: shown.target},
        {label: qsTr("SHA-256"), value: shown.sha, mono: true}
    ]
    onChoosingChanged: if (choosing) mismatch.checked = false
    onInstallRequested: backend.startAuxUpdate(mismatch.checked)
    onAbortRequested: backend.abortAuxUpdate()
    onCloseRequested: backend.closeAuxUpdate()

    Text {
        width: parent.width; wrapMode: Text.Wrap
        text: dialog.resuming ? dialog.choice.resume
            : qsTr("The main controller streams the image to the aux's bootloader and does not reboot. The aux has one image: once its old firmware is erased, it runs nothing until an update completes. ARM is refused meanwhile.")
        font: Theme.fontBodyDefault; color: Theme.textSecondary
    }
    DLCheckBox {
        id: mismatch
        objectName: "auxUpdateMismatch"
        visible: dialog.choice.mismatch === true
        text: qsTr("Install although the versions differ (ARM stays blocked)")
    }
    updateActions: DLReasonHover {
        visible: dialog.update.canRetry === true
        reason: dialog.update.retryBlocked || ""
        DLButton {
            objectName: "auxUpdateRetry"
            text: qsTr("Try again"); iconName: "refresh-cw"; kind: DLButton.Secondary
            enabled: !dialog.update.retryBlocked
            onClicked: dialog.backend.retryAuxUpdate()
        }
    }
}
