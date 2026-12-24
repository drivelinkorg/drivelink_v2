import QtQuick
import DriveLink.Style

// Auto-assign for the selected instance's fields, or for whole instances
// planned together (`all`). Both review the planner's proposal, then stage it.
DLDialog {
    id: dialog
    objectName: "layoutHardwareDialog"
    width: 570
    title: all ? qsTr("Auto-assign all") : qsTr("Auto-assign hardware")
    closeOnAccept: false

    required property var backend
    readonly property var info: backend.layout
    readonly property var proposal: info.hardwareProposal || null
    readonly property bool review: proposal !== null && !proposal.problem
    readonly property var changes: review ? proposal.changes : []
    readonly property bool planning: info.hardwarePlanning === true
    readonly property bool staging: delivering && backend.configBusy
    property bool delivering: false
    // Field keys, or instance keys for `all`.
    property var chosen: []
    property bool all: false
    property alias reassign: reassignSwitch.checked
    property var instances: []
    property string instanceKey
    property string refusal

    function openFor(everything) { all = everything; open() }
    function selectable(row) { return !row.blocked && (row.unset > 0 || (reassign && row.set > 0)) }
    function choose(keys) {
        backend.cancelHardwareAllocation()
        refusal = ""
        chosen = keys
    }
    function toggle(key) {
        choose(chosen.indexOf(key) < 0 ? chosen.concat([key]) : chosen.filter(function(k) { return k !== key }))
    }
    function selectableKeys() { return instances.filter(selectable).map(function(row) { return row.key }) }
    function rowDetail(row) {
        if (row.blocked) return qsTr("Skipped: %1").arg(row.blocked)
        const parts = [row.type]
        if (row.unset > 0) parts.push(qsTr("%1 unset").arg(row.unset))
        if (row.set > 0) parts.push(reassign ? qsTr("%1 set, may change").arg(row.set) : qsTr("%1 set, kept").arg(row.set))
        return parts.join(" · ")
    }

    acceptText: review ? qsTr("Stage changes") : qsTr("Review assignment")
    acceptEnabled: !planning && !staging && (all || instanceKey === info.selected) && !info.blocked
                   && (review ? changes.length > 0 : chosen.length > 0)
    text: !all ? review ? qsTr("Review the proposed assignments for %1.").arg((info.node || {}).label || "")
                        : qsTr("Select the fields to assign. Other values stay fixed.")
        : review ? qsTr("Review the proposed assignments.")
        : instances.length === 0 ? qsTr("No instance in this layout uses pins.")
                 : qsTr("The selected instances are planned together. The others keep their pins and units.")

    // The rows follow the layout and the declared boards while the dialog is open.
    readonly property var revision: info.hardwareRevision
    onRevisionChanged: {
        if (!visible || !all) return
        instances = backend.hardwareInstances()
        const keys = selectableKeys()
        const kept = chosen.filter(function(key) { return keys.indexOf(key) >= 0 })
        if (kept.length !== chosen.length) chosen = kept
    }

    onAboutToShow: {
        backend.cancelHardwareAllocation()
        reassign = false
        instances = all ? backend.hardwareInstances() : []
        chosen = selectableKeys()
        instanceKey = info.selected || ""
        refusal = ""
        delivering = false
    }
    onClosed: backend.cancelHardwareAllocation()
    onInfoChanged: if (visible && !all && instanceKey && info.selected !== instanceKey) reject()
    onAcceptRequested: {
        refusal = ""
        if (review) {
            delivering = true
            backend.stageHardwareAllocation()
        } else {
            if (all) backend.previewHardwareAssignAll(chosen, reassign)
            else backend.previewHardwareAllocation(chosen)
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
            objectName: "allocationInstances"
            width: parent.width
            height: Math.min(contentHeight, 260)
            clip: true
            visible: dialog.all && !dialog.review
            model: dialog.instances
            delegate: DLMenuItem {
                required property var modelData
                width: ListView.view.width
                objectName: "allocationInstance_" + modelData.label
                enabled: dialog.selectable(modelData) && !dialog.planning && !dialog.staging
                text: modelData.label
                detail: dialog.rowDetail(modelData)
                highlighted: dialog.chosen.indexOf(modelData.key) >= 0
                iconName: highlighted ? "check" : ""
                onClicked: dialog.toggle(modelData.key)
            }
        },
        DLSwitch {
            id: reassignSwitch
            objectName: "allocationReassign"
            visible: dialog.all && !dialog.review && dialog.instances.length > 0
            enabled: !dialog.planning && !dialog.staging
            text: qsTr("Reassign pins and units that are already set")
            onToggled: {
                // Set instances join only when the user selects them.
                const keys = dialog.selectableKeys()
                dialog.choose(dialog.chosen.filter(function(k) { return keys.indexOf(k) >= 0 }))
            }
        },
        DLButton {
            objectName: "allocationSelectAll"
            visible: dialog.all && !dialog.review && dialog.chosen.length < dialog.selectableKeys().length
            enabled: !dialog.planning && !dialog.staging
            kind: DLButton.Secondary
            text: qsTr("Select all")
            onClicked: dialog.choose(dialog.selectableKeys())
        },
        ListView {
            width: parent.width
            height: Math.min(contentHeight, 260)
            clip: true
            visible: !dialog.all && !dialog.review
            model: dialog.all ? [] : (dialog.info.hardware || {}).fields || []
            delegate: DLMenuItem {
                required property var modelData
                width: ListView.view.width
                objectName: "allocationField_" + modelData.name
                enabled: !dialog.planning && !dialog.staging
                text: modelData.name
                detail: modelData.value
                highlighted: dialog.chosen.indexOf(modelData.key) >= 0
                iconName: highlighted ? "check" : ""
                onClicked: dialog.toggle(modelData.key)
            }
        },
        ListView {
            width: parent.width
            height: Math.min(contentHeight, dialog.all ? 320 : 200)
            clip: true
            visible: dialog.review
            model: dialog.changes
            delegate: Column {
                id: change
                required property var modelData
                required property int index
                width: ListView.view.width
                Text {
                    width: parent.width
                    // The changes come grouped by instance.
                    visible: dialog.all && (change.index === 0
                             || (dialog.changes[change.index - 1] || {}).instance !== change.modelData.instance)
                    topPadding: change.index === 0 ? 0 : Theme.space8
                    // The same GPIO name can appear once per board.
                    text: change.modelData.aux ? qsTr("%1 · on %2").arg(change.modelData.instance).arg(change.modelData.aux)
                                               : change.modelData.instance
                    font: Theme.fontCaption; color: Theme.textSecondary
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                }
                Text {
                    width: parent.width
                    text: qsTr("%1 · %2 → %3").arg(change.modelData.name).arg(change.modelData.from).arg(change.modelData.to)
                    font: Theme.fontBodyDefault; color: Theme.textPrimary
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                }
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
                : dialog.review ? dialog.proposal.warnings.join("\n") || (dialog.changes.length ? "" : qsTr("The current values already fit.")) : ""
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
