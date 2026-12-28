import QtQuick

// Figma ParamRow: name, the editor chosen by item type (number, GPIO, enum,
// bool), and the row's state as a note. A left bar marks Unsaved (yellow) or
// Pending (violet). Pending never looks live: a staged value shows
// "current → pending · after reboot".
//
// A typed value is committed on Enter or when the field loses focus, and only
// when it differs from what the device holds and from what was last sent.
// `cancel()` (Esc or DISARM) puts the device value back without sending.
//
// A second, smaller box holds a pin's drive setting (`drive`), in the same row
// state and note. `infoNote` explains the values shown; `warningNote` stays
// above every state but a value being typed or sent, refused or clamped. Where the column beside
// the boxes is too narrow for them, the note goes underneath.
Item {
    id: row

    property string name
    property string editor: "number"   // number, gpio, enum, bool
    property string unit
    property string description
    property string valueText
    property string pinName
    property string pendingText
    property bool isPending: false
    property bool unsaved: false
    property bool locked: false
    property bool readOnly: false
    property bool rebootRequired: false
    property string rangeText
    property var enums: []
    property var valueChoices: []
    property string choiceCurrent
    property string choicePending
    property real valueBits: 0
    // sending, applied, clamped, rejected, uncertain; cancelled for a moment when
    // an edit held for the operator's confirmation is dropped unsent.
    property string editState
    property string editNote
    property string editText
    // Why the editor is disabled (armed, rebooting, busy); empty when enabled.
    property string blockedReason
    // A short row note for what blocks the row (needs the lease), shown before
    // the value the device runs and instead of the range text; `blockedReason`
    // stays the tooltip.
    property string blockedNote
    // A neutral note for a value that is neither live nor staged (safe mode
    // runs another value than the saved one shown in the field).
    property string neutralNote
    property string infoNote
    property string warningNote
    // Puts a note that does not fit beside the boxes underneath instead of cutting it.
    property bool wrapNote: false
    // The setting beside the value: {key, name, valueText, pendingText, isPending,
    // valueBits, enums, locked, readOnly, unsaved, editState, editNote}. Empty: none.
    property var drive: ({})
    property var driveChoices: []
    property string driveBlockedReason
    property real nameWidth: 160
    property real editorWidth: 200
    property real driveWidth: Math.max(96, Math.min(160, width * 0.17))

    signal commitText(string text)
    signal commitValue(var bits)
    signal commitDrive(var bits)
    signal clearEdit()
    signal clearDriveEdit()
    signal committedByEnter()

    readonly property string shown: isPending ? pendingText : valueText
    readonly property string displayCurrent: choiceCurrent || valueText
    readonly property string displayPending: choicePending || pendingText
    readonly property string pendingChange: isPending && displayCurrent.length > 0 && displayCurrent !== displayPending
        ? qsTr("Current %1 → Pending %2 · after reboot").arg(displayCurrent).arg(displayPending) : ""
    readonly property bool editing: field.activeFocus
    readonly property bool edited: field.visible && field.activeFocus && field.text !== shown
    readonly property bool usable: !readOnly && !locked && blockedReason.length === 0
    readonly property bool hasDrive: drive.key !== undefined
    readonly property bool driveUsable: hasDrive && !drive.readOnly && !drive.locked && driveBlockedReason.length === 0
    readonly property bool anyPending: isPending || drive.isPending === true
    readonly property real noteRoom: trailer.width - (rebootRequired ? 80 : 0)
    readonly property bool noteBelow: noteRoom < 420 && (infoNote.length > 0 || warningNote.length > 0)
                                      || wrapNote && noteMetrics.advanceWidth > noteRoom
    property string lastSent
    // The user has typed since the last commit or reset: their text stays.
    property bool typing: false

    function commit(text) {
        typing = false
        if (!field.visible) return
        // Nothing new: the device's value, the value just sent (still sending,
        // or clamped and not yet read back), or a refused value not edited.
        if (text === shown || text === lastSent) return
        if ((editState === "rejected" || editState === "uncertain") && text === editText) return
        lastSent = text
        commitText(text)
    }
    function cancel() {
        if (refused(editState)) clearEdit()
        if (refused(drive.editState)) clearDriveEdit()
        typing = false
        lastSent = ""
        field.text = shown
    }
    // valueBits is the staged value of a pending row, else the current one.
    function choiceIndex(choices, bits = row.valueBits) {
        for (let i = 0; i < choices.length; ++i) if (choices[i].value === bits) return i
        return -1
    }
    function refused(state) { return state === "rejected" || state === "uncertain" }
    function withInfo(text) { return infoNote.length > 0 ? text + " · " + infoNote : text }
    // A field shows the device's value (a kept refusal: its text) unless the
    // user is typing, or the sent text is still on its way.
    function resetText() {
        if (field.activeFocus && (typing || editState === "sending")) return
        // An unanswered send shows what was read back, not the typed text.
        field.text = editState === "rejected" ? editText : shown
        if (editState !== "sending") lastSent = ""
    }
    onShownChanged: resetText()
    onEditStateChanged: resetText()
    // The model's roles arrive in any order: a refusal can come before its text.
    onEditTextChanged: if (editState === "rejected") resetText()
    Component.onCompleted: resetText()

    implicitWidth: 760
    implicitHeight: Theme.sizeControl + (noteBelow ? note.implicitHeight + Theme.space4 : 0)

    TextMetrics { id: noteMetrics; font: Theme.fontCaption; text: note.text }
    Rectangle {
        width: 2; height: parent.height - Theme.space4
        anchors.verticalCenter: parent.verticalCenter
        visible: row.anyPending || row.unsaved || row.drive.unsaved === true
        color: row.anyPending ? Theme.statePending : Theme.stateUnsaved
    }
    Text {
        id: nameText
        x: Theme.space8
        width: row.nameWidth - Theme.space8; height: Theme.sizeControl
        verticalAlignment: Text.AlignVCenter
        text: row.name
        font: Theme.fontBodyDefault
        color: Theme.textPrimary
        elide: Text.ElideRight
        HoverHandler { id: nameHover }
        DLToolTip { visible: nameHover.hovered && row.description.length > 0; text: row.description }
    }
    DLReasonHover {
        id: editorSlot
        x: row.nameWidth
        reason: row.readOnly ? qsTr("Read-only") : row.locked ? qsTr("Locked while armed; disarm first") : row.blockedReason
        width: row.editorWidth; height: Theme.sizeControl
        // The control the reason hover watches; the editors sit inside it.
        Item {
            width: parent.width; height: parent.height
            enabled: row.usable
            DLNumberField {
                id: field
                objectName: "paramField"
                anchors.fill: parent
                visible: row.valueChoices.length === 0 && (row.editor === "number" || row.editor === "gpio")
                unit: row.editor === "gpio" ? row.pinName : row.unit
                placeholderText: row.editor === "gpio" ? qsTr("No pin") : ""
                status: row.locked ? DLNumberField.Locked
                      : row.editState === "rejected" || row.editState === "uncertain" ? DLNumberField.Rejected
                      : row.edited ? DLNumberField.Edited
                      : row.editState === "clamped" ? DLNumberField.Clamped
                      : row.isPending ? DLNumberField.Pending : DLNumberField.Normal
                onAccepted: { row.commit(text); row.committedByEnter() }
                onEditingFinished: row.commit(text)
                onTextEdited: {
                    row.typing = true
                    if ((row.editState === "rejected" || row.editState === "uncertain") && text !== row.editText) row.clearEdit()
                }
            }
            DLComboBox {
                id: choiceBox
                objectName: "paramEnum"
                anchors.fill: parent
                visible: row.editor === "enum" || row.valueChoices.length > 0
                model: row.valueChoices.length > 0 ? row.valueChoices : row.enums
                textRole: "name"
                currentIndex: row.choiceIndex(model)
                displayText: row.isPending ? row.displayPending : row.displayCurrent
                onActivated: function(index) {
                    row.commitValue(model[index].value)
                    currentIndex = Qt.binding(function() { return row.choiceIndex(choiceBox.model) })
                }
            }
            DLSwitch {
                objectName: "paramSwitch"
                anchors.verticalCenter: parent.verticalCenter
                visible: row.editor === "bool"
                checked: row.valueBits !== 0
                onToggled: {
                    row.commitValue(checked ? 1 : 0)
                    checked = Qt.binding(function() { return row.valueBits !== 0 })
                }
            }
        }
    }
    DLReasonHover {
        id: driveSlot
        visible: row.hasDrive
        x: editorSlot.x + editorSlot.width + Theme.space8
        reason: row.drive.readOnly ? qsTr("Read-only") : row.drive.locked ? qsTr("Locked while armed; disarm first") : row.driveBlockedReason
        width: visible ? row.driveWidth : 0; height: Theme.sizeControl
        DLComboBox {
            id: driveBox
            objectName: "paramDrive"
            width: parent.width; height: parent.height
            enabled: row.driveUsable
            popupMinWidth: 190
            model: row.driveChoices.length > 0 ? row.driveChoices : row.drive.enums || []
            textRole: "name"
            currentIndex: row.choiceIndex(model, row.drive.valueBits)
            displayText: (row.drive.isPending ? row.drive.pendingText : row.drive.valueText) || ""
            Accessible.name: row.drive.name || ""
            onActivated: function(index) {
                row.commitDrive(model[index].value)
                currentIndex = Qt.binding(function() { return row.choiceIndex(driveBox.model, row.drive.valueBits) })
            }
        }
    }
    Item {
        id: trailer
        x: (row.hasDrive ? driveSlot.x + driveSlot.width : editorSlot.x + editorSlot.width) + Theme.space12
        width: row.width - x; height: row.height
        DLBadge {
            id: rebootBadge
            y: (Theme.sizeControl - height) / 2
            visible: row.rebootRequired
            size: DLBadge.Sm
            tone: row.isPending ? DLBadge.Pending : DLBadge.Neutral
            iconName: "rotate-ccw"
            text: qsTr("reboot")
        }
        DLIcon {
            id: warningIcon
            objectName: "paramWarningIcon"
            visible: note.warns
            x: row.noteBelow ? row.nameWidth - trailer.x : row.rebootRequired ? 80 : 0
            y: row.noteBelow ? note.y : (Theme.sizeControl - height) / 2
            name: "triangle-alert"; color: Theme.stateArmed
        }
        Text {
            id: note
            objectName: "paramNote"
            readonly property bool warns: row.warningNote.length > 0 && content[0] === row.warningNote
            x: warningIcon.x + (warns ? warningIcon.width + Theme.space4 : 0)
            y: row.noteBelow ? Theme.sizeControl + Theme.space4 / 2 : (Theme.sizeControl - height) / 2
            width: trailer.width - x
            wrapMode: row.noteBelow ? Text.Wrap : Text.NoWrap
            maximumLineCount: row.noteBelow ? 2 : 1
            elide: Text.ElideRight
            font: Theme.fontCaption
            readonly property var content: {
                // A refused value that was kept (focus stays after Enter) shows its
                // refusal, not "Not sent": it was sent, and the device said no.
                const kept = row.refused(row.editState) && field.text === row.editText
                const driveState = row.drive.editState || ""
                if (row.edited && !kept) return [qsTr("Not sent · Enter sends"), Theme.stateUnsaved]
                if (row.editState === "sending" || driveState === "sending") return [qsTr("Sending…"), Theme.textSecondary]
                if (row.refused(row.editState)) return [row.editNote, Theme.stateFault]
                if (row.refused(driveState)) return [row.drive.editNote, Theme.stateFault]
                if (row.editState === "clamped") return [row.editNote, Theme.accentText]
                if (row.warningNote.length > 0) return [row.warningNote, Theme.stateArmed]
                if (row.locked || row.drive.locked) return [qsTr("Locked while armed"), Theme.stateLocked]
                // The box shows the staged or saved value; the running one stays in the note.
                if (row.blockedNote.length > 0)
                    return [[row.blockedNote, row.neutralNote || row.pendingChange].filter(t => t.length > 0).join(" · "), Theme.stateLocked]
                if (row.isPending && row.neutralNote.length > 0) return [row.neutralNote, Theme.statePending]
                if (row.pendingChange.length > 0) return [row.pendingChange, Theme.statePending]
                if (row.anyPending) return [qsTr("Pending · after reboot"), Theme.statePending]
                if (row.editState === "applied" || driveState === "applied") return [row.withInfo(qsTr("Applied")), Theme.stateOk]
                if (row.unsaved || row.drive.unsaved) return [row.withInfo(qsTr("Changed since the last save")), Theme.textSecondary]
                if (row.neutralNote.length > 0) return [row.neutralNote, Theme.textSecondary]
                return [row.infoNote || row.rangeText, Theme.textTertiary]
            }
            text: content[0]
            color: content[1]
            HoverHandler { id: noteHover }
            DLToolTip { visible: noteHover.hovered && note.truncated; text: note.text }
        }
    }
}
