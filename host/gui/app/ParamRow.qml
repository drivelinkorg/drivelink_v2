import QtQuick
import DriveLink.Style

// One row of a node's param table (`backend.params` on Layout,
// `backend.auxParams` on the Aux page): the device's value, the locks that
// apply to it and its pin or unit choices. Esc and DISARM cancel an open edit.
DLParamRow {
    id: row
    required property var backend
    // The node's {rows: {<item key>: {choices, currentText, pendingText, blocked}}}; a
    // drive setting's row has {choices, note, warning}.
    property var hardware: ({})
    // Why a reboot_required param, and any other, can't change now.
    property string rebootBlocked
    property string liveBlocked

    required property string key
    required name
    required unit
    required description
    required editor
    required valueText
    required pinName
    required pendingText
    required isPending
    required unsaved
    required locked
    required readOnly
    required rebootRequired
    required rangeText
    required enums
    required valueBits
    required editState
    required editNote
    required editText
    required drive
    readonly property var hardwareRow: (hardware.rows || ({}))[key] || ({})
    // Of the setting beside the pin, or of this row when it is a drive setting itself.
    readonly property var driveDetails: hasDrive ? (hardware.rows || ({}))[drive.key] || ({}) : hardwareRow

    objectName: "param_" + name
    valueChoices: hardwareRow.choices || []
    choiceCurrent: hardwareRow.currentText || ""
    choicePending: hardwareRow.pendingText || ""
    nameWidth: Math.min(220, width * 0.25)
    editorWidth: Math.min(240, width * 0.3)
    blockedReason: hardwareRow.blocked || (rebootRequired ? rebootBlocked : liveBlocked)
    driveChoices: hasDrive ? driveDetails.choices || [] : []
    driveBlockedReason: liveBlocked
    infoNote: driveDetails.note || ""
    warningNote: driveDetails.warning || ""
    onCommitDrive: function(bits) { backend.setParamValue(drive.key, bits) }
    onCommitText: function(text) { backend.setParamText(key, text) }
    onCommitValue: function(bits) { backend.setParamValue(key, bits) }
    onClearEdit: backend.clearParamEdit(key)
    onClearDriveEdit: backend.clearParamEdit(drive.key)
    onCommittedByEnter: safetyKeys.editCommitted()
    Connections {
        target: safetyKeys
        function onEscapeRequested() { if (row.editing || row.refused(row.drive.editState)) row.cancel() }
    }
}
