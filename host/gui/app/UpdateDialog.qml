import QtQuick
import DriveLink.Style

// The dialog of an update (OtaDialog, AuxUpdateDialog): the chosen image
// before it starts, then its steps, progress and outcome. Like DLDialog it is
// not a Qt modal: the shell's scrim blocks only the page, so DISARM stays
// live. The buttons and texts are named `prefix` + "Install", "Abort", …
Rectangle {
    id: dialog

    required property var backend
    required property string prefix
    // The inspected image while choosing ({} otherwise): fileName, ok, problem,
    // and reading while the file is still being read.
    property var choice: ({})
    // The running or finished update ({} otherwise): title, headline, tone,
    // explanation, steps, progress, progressLabel, percent, note, details,
    // active, canAbort, canCopy.
    required property var update
    readonly property bool choosing: choice.fileName !== undefined && update.visible !== true
    property string chooseTitle
    // [{label, value, mono}]; a row without a value is left out.
    property var rows: []
    // Why the chosen image can't be installed now.
    property string installBlocked
    readonly property bool reading: choosing && choice.reading === true
    readonly property string installProblem: choice.ok !== true ? (choice.problem || "") : installBlocked
    // Why no other image can be chosen now: the gate of the first choice.
    property string chooseBlocked
    // The phase that has a percentage; the bar is indeterminate in the others.
    property string measuredPhase
    property bool closeIsPrimary: true
    property bool canChooseAnother: true
    // Items under the rows while choosing, and buttons once it runs.
    default property alias chooseContent: chooseColumn.data
    property alias updateActions: updateRow.data
    signal chooseAnother(launcher: Item)
    signal installRequested()
    signal abortRequested()
    signal closeRequested()
    signal dismissed()

    visible: choosing || update.visible === true
    width: 560
    height: column.implicitHeight + 2 * Theme.space24
    color: Theme.bgRaised
    radius: Theme.radiusLg
    border.width: Theme.borderWidth
    border.color: Theme.borderDefault

    function cancel() { dialog.choice = ({}); dialog.dismissed() }

    DLShadow { dialog: true; radius: parent.radius }

    Column {
        id: column
        x: Theme.space24; y: Theme.space24
        width: parent.width - 2 * Theme.space24
        spacing: Theme.space16

        Text {
            objectName: dialog.prefix + "Title"
            width: parent.width
            text: dialog.choosing ? dialog.chooseTitle : (dialog.update.title || "")
            font: Theme.fontTitleSection; color: Theme.textPrimary
            wrapMode: Text.Wrap
        }
        // Rolled back / failed / done: the outcome in one line (G3 rolled back).
        Rectangle {
            objectName: dialog.prefix + "Headline"
            width: parent.width
            height: headline.implicitHeight + 2 * Theme.space12
            visible: !dialog.choosing && (dialog.update.headline || "").length > 0
            radius: Theme.radiusMd
            readonly property color tone: dialog.update.tone === "fault" ? Theme.stateFault
                                        : dialog.update.tone === "ok" ? Theme.stateOk
                                        : dialog.update.tone === "pending" ? Theme.statePending : Theme.accentDefault
            color: dialog.update.tone === "fault" ? Theme.stateFaultSubtle
                 : dialog.update.tone === "ok" ? Theme.stateOkSubtle
                 : dialog.update.tone === "pending" ? Theme.statePendingSubtle : Theme.bgSelected
            border.width: Theme.borderWidth; border.color: tone
            Row {
                x: Theme.space12; anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space8
                DLIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: dialog.update.tone === "ok" ? "circle-check" : dialog.update.tone === "fault" ? "circle-alert" : "info"
                    size: Theme.sizeIconSm; color: parent.parent.tone
                }
                Text {
                    id: headline
                    width: column.width - 2 * Theme.space12 - Theme.sizeIconSm - Theme.space8
                    text: dialog.update.headline || ""
                    wrapMode: Text.Wrap
                    font: Theme.fontBodyStrong; color: Theme.textPrimary
                }
            }
        }
        Text {
            width: parent.width; wrapMode: Text.Wrap
            visible: text.length > 0
            text: dialog.choosing ? "" : (dialog.update.explanation || "")
            font: Theme.fontBodyDefault; color: Theme.textPrimary
        }
        Column {
            width: parent.width
            spacing: Theme.space4
            Repeater {
                model: dialog.visible ? dialog.rows.filter(row => (row.value || "").length > 0) : []
                InfoRow {
                    required property var modelData
                    label: modelData.label
                    value: modelData.value
                    mono: modelData.mono === true
                }
            }
        }
        Text {
            objectName: dialog.prefix + "Reading"
            width: parent.width; wrapMode: Text.Wrap
            visible: dialog.reading
            text: qsTr("Reading the image…")
            font: Theme.fontBodyDefault; color: Theme.textSecondary
        }
        // Choosing: what is wrong with the image, then the dialog's own choices.
        Text {
            objectName: dialog.prefix + "Problem"
            width: parent.width; wrapMode: Text.Wrap
            visible: dialog.choosing && text.length > 0
            text: dialog.choosing ? dialog.installProblem : ""
            font: Theme.fontBodyDefault; color: Theme.stateFault
        }
        Column {
            id: chooseColumn
            width: parent.width
            spacing: Theme.space16
            visible: dialog.choosing && dialog.choice.ok === true
        }
        // The update: one row per step (G3 CheckItems).
        Column {
            width: parent.width
            spacing: Theme.space4
            visible: !dialog.choosing
            Repeater {
                model: dialog.choosing ? [] : (dialog.update.steps || [])
                DLCheckItem {
                    required property var modelData
                    width: parent.width
                    label: modelData.label
                    detail: modelData.detail
                    status: modelData.state === "pass" ? DLCheckItem.Pass
                          : modelData.state === "fail" ? DLCheckItem.Fail
                          : modelData.state === "active" ? DLCheckItem.Active : DLCheckItem.Pending
                }
            }
        }
        Column {
            readonly property bool measured: dialog.update.phase === dialog.measuredPhase
            width: parent.width
            spacing: Theme.space8
            visible: !dialog.choosing && (dialog.update.progress ?? -1) >= 0
            Item {
                width: parent.width; height: progressLabel.implicitHeight
                Text {
                    id: progressLabel
                    text: dialog.update.progressLabel || ""
                    font: Theme.fontCaption; color: Theme.textSecondary
                }
                Text {
                    anchors.right: parent.right
                    visible: parent.parent.measured
                    text: (dialog.update.percent || 0) + " %"
                    font: Theme.fontCaption; color: Theme.textSecondary
                }
            }
            DLProgressBar {
                objectName: dialog.prefix + "Progress"
                width: parent.width
                value: parent.measured ? (dialog.update.progress || 0) : 0
                indeterminate: !parent.measured
            }
        }
        Text {
            objectName: dialog.prefix + "Note"
            width: parent.width; wrapMode: Text.Wrap
            visible: !dialog.choosing && text.length > 0
            text: dialog.update.note || ""
            font: Theme.fontCaption; color: Theme.textSecondary
        }
        Item {
            width: parent.width
            implicitHeight: actions.implicitHeight
            Row {
                id: actions
                anchors.right: parent.right
                spacing: Theme.space8
                // Choosing
                DLReasonHover {
                    visible: dialog.choosing && dialog.canChooseAnother
                    reason: dialog.chooseBlocked
                    DLButton {
                        id: another
                        objectName: dialog.prefix + "ChooseAnother"
                        text: qsTr("Choose another…"); iconName: "folder-open"; kind: DLButton.Ghost
                        enabled: dialog.chooseBlocked.length === 0
                        onClicked: dialog.chooseAnother(another)
                    }
                }
                DLButton {
                    objectName: dialog.prefix + "Cancel"
                    visible: dialog.choosing
                    text: qsTr("Cancel"); kind: DLButton.Secondary
                    onClicked: dialog.cancel()
                }
                DLReasonHover {
                    visible: dialog.choosing
                    reason: dialog.installProblem
                    DLButton {
                        objectName: dialog.prefix + "Install"
                        text: qsTr("Install"); iconName: "upload"; kind: DLButton.Primary
                        enabled: dialog.choice.ok === true && dialog.installBlocked.length === 0
                        onClicked: { dialog.installRequested(); dialog.choice = ({}) }
                    }
                }
                // Running or finished
                DLButton {
                    objectName: dialog.prefix + "Abort"
                    visible: !dialog.choosing && dialog.update.canAbort === true
                    text: qsTr("Abort"); iconName: "x"; kind: DLButton.Secondary
                    onClicked: dialog.abortRequested()
                }
                Row {
                    id: updateRow
                    spacing: Theme.space8
                    visible: !dialog.choosing
                }
                DLButton {
                    objectName: dialog.prefix + "Copy"
                    visible: !dialog.choosing && dialog.update.canCopy === true
                    text: qsTr("Copy details"); iconName: "copy"; kind: DLButton.Secondary
                    onClicked: dialog.backend.copyToClipboard(dialog.update.details || "")
                }
                DLButton {
                    objectName: dialog.prefix + "Close"
                    visible: !dialog.choosing && !dialog.update.active
                    text: qsTr("Close")
                    kind: dialog.closeIsPrimary ? DLButton.Primary : DLButton.Secondary
                    onClicked: { dialog.closeRequested(); dialog.dismissed() }
                }
            }
        }
    }
}
