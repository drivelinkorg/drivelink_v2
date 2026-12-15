import QtQuick
import DriveLink.Style

DLDialog {
    id: dialog
    objectName: "layoutHardwareDialog"
    width: 570
    title: qsTr("Auto-assign hardware")
    closeOnAccept: false

    required property var backend
    readonly property var info: backend.layout
    readonly property var proposal: info.hardwareProposal || null
    readonly property bool review: proposal !== null && !proposal.problem
    readonly property bool planning: info.hardwarePlanning === true
    readonly property bool staging: delivering && backend.configBusy
    property bool delivering: false
    property var chosen: []
    property string instanceKey
    property string refusal

    acceptText: review ? qsTr("Stage changes") : qsTr("Review assignment")
    acceptEnabled: !planning && !staging && instanceKey === info.selected && !info.blocked
                   && (review ? proposal.changes.length > 0 : chosen.length > 0)
    text: review ? qsTr("Review the proposed assignments for %1.").arg((info.node || {}).label || "")
                 : qsTr("Select the fields to assign. Other values stay fixed.")

    onAboutToShow: {
        backend.cancelHardwareAllocation()
        chosen = []
        instanceKey = info.selected || ""
        refusal = ""
        delivering = false
    }
    onClosed: backend.cancelHardwareAllocation()
    onInfoChanged: if (visible && instanceKey && info.selected !== instanceKey) reject()
    onAcceptRequested: {
        refusal = ""
        if (review) {
            delivering = true
            backend.stageHardwareAllocation()
        } else {
            backend.previewHardwareAllocation(chosen)
        }
    }

    Connections {
        target: dialog.backend
        function onLayoutResult(op, ok, message) {
            if (op !== "hardware" || !dialog.visible) return
            dialog.delivering = false
            if (ok) dialog.close()
            else {
                dialog.backend.cancelHardwareAllocation()
                dialog.refusal = message
            }
        }
    }

    extra: [
        ListView {
            width: parent.width
            height: Math.min(contentHeight, 260)
            clip: true
            visible: !dialog.review
            model: (dialog.info.hardware || {}).fields || []
            delegate: DLMenuItem {
                required property var modelData
                width: ListView.view.width
                objectName: "allocationField_" + modelData.name
                enabled: !dialog.planning && !dialog.staging
                text: modelData.name
                detail: modelData.value
                highlighted: dialog.chosen.indexOf(modelData.key) >= 0
                iconName: highlighted ? "check" : ""
                onClicked: {
                    const key = modelData.key
                    const next = dialog.chosen.slice()
                    const index = next.indexOf(key)
                    if (index < 0) next.push(key)
                    else next.splice(index, 1)
                    dialog.backend.cancelHardwareAllocation()
                    dialog.refusal = ""
                    dialog.chosen = next
                }
            }
        },
        ListView {
            width: parent.width
            height: Math.min(contentHeight, 200)
            clip: true
            visible: dialog.review
            model: dialog.review ? dialog.proposal.changes : []
            delegate: Text {
                required property var modelData
                width: ListView.view.width
                text: qsTr("%1 · %2 → %3").arg(modelData.name).arg(modelData.from).arg(modelData.to)
                font: Theme.fontBodyDefault; color: Theme.textPrimary
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
        },
        Text {
            width: parent.width
            visible: text.length > 0
            text: dialog.refusal || (dialog.proposal ? dialog.proposal.problem : "") || (dialog.info.blocked || "")
            font: Theme.fontCaption; color: Theme.stateFault
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        },
        Text {
            width: parent.width
            visible: text.length > 0
            text: dialog.staging ? qsTr("Staging assignments…") : dialog.planning ? qsTr("Finding assignments…")
                : dialog.review ? dialog.proposal.warnings.join("\n") || (dialog.proposal.changes.length ? "" : qsTr("The current values already fit.")) : ""
            font: Theme.fontCaption; color: Theme.textSecondary
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        },
        DLButton {
            visible: dialog.review && !dialog.staging
            kind: DLButton.Secondary
            text: qsTr("Change selection")
            onClicked: dialog.backend.cancelHardwareAllocation()
        }
    ]
}
