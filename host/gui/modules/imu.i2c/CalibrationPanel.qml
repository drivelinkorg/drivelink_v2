import QtQuick
import DriveLink.Shell
import DriveLink.Style
import DriveLink.Modules.ImuI2c

// The imu.i2c calibration panel (G7, H2f) for model bno055, or no model param
// (Panel.qml picks it). Panel.qml gives it `backend`, `nodeKey`,
// `dialogParent` and `pickerHost`; `dialogOpen` dims the page while its Apply review is open.
//
// This file holds the state and every device call; the cards only draw it
// and call the functions below. Contract for the cards (all read-only):
//   sensor        ImuCalibration.sensorState(backend.live): state, note, levels, euler,
//                 quat, valid, sampleCount, ageUs, mode
//   loopText      "sensor loop" (the loop the instance runs in)
//   readReason    why Read from IMU is disabled ("" when enabled)
//   lastRead      {cal, read (provenance), at} or null: the last Read
//   imported      {fileName, path, cal, source, warnings} or null
//   importError   the last refused import's reason ("" when none)
//   operation     {title, state: ok | running | refused | uncertain | info,
//                 text, steps: [{title, state, text}]} or null: Last operation
//   applyReason   why Apply is disabled ("" when enabled)
//   applying      an Apply, a Read or a file operation is in flight (buttons wait)
//   fileStep      {job, name, write} while a file is read or written, or null
//   target        {deviceId, deviceName, instance, type}
//   content       ImuCalibration.panelContent(type, model): {calibration, note}
// Functions: openImport(launcher), openExport(launcher), stopWaiting(), read(), requestApply() (opens the
// review), confirmApply(), cancelApply(), discardImport().
Item {
    id: panel
    objectName: "calibrationPanel"

    property alias backend: device.backend
    property alias nodeKey: device.nodeKey
    property Item dialogParent
    property var pickerHost
    readonly property bool dialogOpen: applyDialog.visible

    readonly property var sensor: device.sensor
    readonly property var nodeInfo: device.nodeInfo
    readonly property var target: ({deviceId: backend ? backend.deviceId : "", deviceName: backend ? backend.deviceName : "",
                                     instance: nodeInfo.label || "", type: nodeInfo.typeName || ""})
    // Panel.qml unloads this panel when the running model isn't its own;
    // until then nothing is sent.
    readonly property var content: ImuCalibration.panelContent(target.type, ImuCalibration.runningModel(nodeInfo))

    // Why nothing is sent then. Never empty: an empty reason enables a button.
    readonly property string contentReason: content.calibration ? "" : content.note || qsTr("Not a BNO055")

    readonly property string loopText: device.loopText
    readonly property var operation: device.operation
    PanelDevice {
        id: device
        watching: ImuCalibration.busy(panel.sequence) || panel.sequence !== null && panel.sequence.phase === "noSample"
        onObserved: { panel.finishRead(); panel.advanceSequence() }
        onLeaving: panel.interrupt()
        onLoaded: function(saved) {
            panel.lastRead = saved.lastRead || null
            panel.imported = saved.imported || null
            panel.importError = ""
        }
    }

    property var lastRead: null
    property var imported: null
    property string importError: ""
    property var sequence: null      // the Apply in flight or last finished
    property var readStep: null      // {key, read (provenance)} while Read runs
    property var fileStep: null
    readonly property bool sent: ImuCalibration.busy(sequence) || readStep !== null
    readonly property bool applying: sent || fileStep !== null
    readonly property string readReason: contentReason ? contentReason
                                       : applying ? qsTr("Wait for the current operation")
                                                  : ImuCalibration.readBlock(sensor, device.blockOf(ImuCalibration.actionRead))
    readonly property string applyReason: {
        if (contentReason) return contentReason
        if (applying) return qsTr("Wait for the current operation")
        if (!imported) return qsTr("Import a file first")
        var write = device.blockOf(ImuCalibration.actionWrite, ImuCalibration.encodeBlob(imported.cal))
        if (write) return write
        return device.blockOf(ImuCalibration.actionApply)
    }

    // An operation in flight when the instance changes or the panel unloads.
    function interrupt() {
        if (sent) device.recordInterrupted()
        else if (fileStep) endFileStep()
        sequence = null
        readStep = null
    }
    Component.onDestruction: interrupt()

    // ---- Files (on this PC only) -------------------------------------------
    // The backend reads and writes off the GUI thread and answers with the
    // job's number. Nothing else starts meanwhile, so that a review, a Read or
    // an Apply never sees the imported file change.
    function startFileStep(title, name, write, job) {
        fileStep = {job: job, name: name, write: write}
        device.operation = {title: title, state: "running", text: write ? qsTr("Writing %1").arg(name) : qsTr("Reading %1").arg(name), steps: []}
    }
    // Stop waiting, another instance, or the panel unloads. An import is
    // dropped; an export may still reach the disk.
    function endFileStep() {
        var step = fileStep
        fileStep = null
        if (!step.write && backend) backend.cancelTextFile(step.job)
        device.setOperation(step.write
            ? {title: qsTr("Export"), state: "uncertain", text: qsTr("Not waited for: %1 may have been written. Check the file.").arg(step.name), steps: []}
            : {title: qsTr("Import"), state: "info", text: qsTr("%1 was not imported; nothing was sent").arg(step.name), steps: []})
    }
    function stopWaiting() {
        if (!fileStep) return
        backend.cancelTextFile(fileStep.job) // an export too, if it can still be stopped
        endFileStep()
    }
    Connections {
        target: panel.backend
        ignoreUnknownSignals: true
        function onTextFileFinished(job, result) {
            var step = panel.fileStep
            if (!step || step.job !== job) return
            panel.fileStep = null
            var name = panel.fileName(result.path) || step.name
            if (step.write) panel.exported(result, name); else panel.imports(result, name)
        }
    }
    // A chosen file belongs to the instance shown when the picker opened.
    component InstanceRequest: FileRequest { host: panel.pickerHost; context: device.storeKey }
    function fileName(path) { return String(path).replace(/\\/g, "/").split("/").pop() }

    // ---- Import -----------------------------------------------------------
    InstanceRequest {
        id: importRequest
        onChosen: function(file) { panel.importFile(file.toString()) }
    }
    function openImport(launcher) {
        if (applying) return
        importRequest.open({
            mode: FilePicker.OpenFile, title: qsTr("Import an IMU calibration file"),
            filters: [{label: qsTr("IMU calibration"), patterns: ["*" + ImuCalibration.fileSuffix, "*.json"]}],
            settingsKey: "imu-calibration"
        }, launcher)
    }
    function importFile(url) {
        if (applying) return
        startFileStep(qsTr("Import"), fileName(url), false, backend.readTextFile(url))
    }
    // Validates locally; sends nothing.
    function imports(file, name) {
        if (!file.ok) { rejectImport(name, file.error); return }
        var parsed = ImuCalibration.parseFile(file.text, target)
        if (!parsed.ok) { rejectImport(fileName(file.path), parsed.error); return }
        imported = {fileName: fileName(file.path), path: file.path, cal: parsed.cal, source: parsed.source, warnings: parsed.warnings}
        importError = ""
        device.keep("imported", imported)
        device.setOperation({title: qsTr("Import"), state: "info",
                      text: qsTr("%1 validated locally; nothing was sent").arg(imported.fileName), steps: []})
    }
    function rejectImport(name, why) {
        importError = why
        device.setOperation({title: qsTr("Import"), state: "refused",
                      text: qsTr("%1 rejected: %2. Nothing was sent.").arg(name).arg(why), steps: []})
    }
    function discardImport() { imported = null; importError = ""; device.keep("imported", null) }

    // ---- Read and Export --------------------------------------------------
    function read() {
        if (readReason) return
        var key = device.actionKeys[ImuCalibration.actionRead]
        // Provenance as it is now: the levels that allowed the read.
        var provenance = {type: target.type, createdUtc: ImuCalibration.nowUtcText(), deviceId: target.deviceId,
                          deviceName: target.deviceName, instance: target.instance,
                          firmware: backend.info.firmware || "", gui: ("drivelink-gui " + (Qt.application.version || "")).trim(),
                          levels: sensor.levels, actualMode: sensor.mode}
        if (device.sending) return
        var sent = device.send(key, "")
        if (sent.state !== "running") {
            device.setOperation({title: qsTr("Read from IMU"), state: "refused", text: sent.text, steps: []})
            return
        }
        readStep = {key: key, read: provenance}
        device.setOperation({title: qsTr("Read from IMU"), state: "running",
                      text: qsTr("Reading; the sensor loop pauses while the sensor is in CONFIG"), steps: []})
    }
    function finishRead() {
        if (!readStep || device.sending) return
        var o = ImuCalibration.stepOutcome(readStep.key, backend.actionResults, backend.actionRunning, backend.linked)
        if (o.state === "running") return
        var step = readStep
        readStep = null
        if (o.state !== "ok") {
            device.setOperation({title: qsTr("Read from IMU"), state: o.state === "rebooted" ? "uncertain" : o.state, text: o.text, steps: []})
            return
        }
        var decoded = ImuCalibration.decodeBlob(o.blobHex)
        if (!decoded.ok) {
            device.setOperation({title: qsTr("Read from IMU"), state: "refused", text: qsTr("The device returned an unreadable profile: %1").arg(decoded.error), steps: []})
            return
        }
        lastRead = {cal: decoded.cal, read: step.read, at: step.read.createdUtc}
        device.keep("lastRead", lastRead)
        device.setOperation({title: qsTr("Read from IMU"), state: "ok",
                      text: qsTr("Read; the profile is also staged on the device (Unsaved). Export saves it on this PC."), steps: []})
    }

    property string exportNote: ""
    InstanceRequest {
        id: exportRequest
        onChosen: function(file, text, target) { panel.writeExport(file.toString(), text, target) }
    }
    function exportText() { return ImuCalibration.buildFile(lastRead.cal, lastRead.read, exportNote) }
    function openExport(launcher) {
        if (!lastRead || applying) return
        exportRequest.open({
            mode: FilePicker.SaveFile, title: qsTr("Export the IMU calibration"),
            filters: [{label: qsTr("IMU calibration"), patterns: ["*" + ImuCalibration.fileSuffix]}],
            suggestedName: ImuCalibration.suggestedName(lastRead.read), defaultSuffix: ".json",
            settingsKey: "imu-calibration"
        }, launcher, exportText())
    }
    function exportFile(url) { if (lastRead) writeExport(url, exportText()) }
    function writeExport(url, text, target) {
        if (applying) return
        startFileStep(qsTr("Export"), fileName(url), true, backend.writeTextFile(url, text, target))
    }
    function exported(written, name) {
        device.setOperation(written.ok
            ? {title: qsTr("Export"), state: "ok", text: qsTr("Saved %1 on this PC").arg(name), steps: []}
            : {title: qsTr("Export"), state: "refused", text: written.error, steps: []})
    }

    // ---- Apply ------------------------------------------------------------
    function requestApply() { if (!applyReason) applyDialog.open() }
    function cancelApply() { applyDialog.close() }
    // Write, then (only after the write's reply) apply. Each sent once.
    function confirmApply() {
        applyDialog.close()
        if (applyReason || !imported || device.sending) return
        var blob = ImuCalibration.encodeBlob(imported.cal)
        var seq = ImuCalibration.newApply(nodeKey, device.actionKeys[ImuCalibration.actionWrite], device.actionKeys[ImuCalibration.actionApply], blob, imported.fileName)
        sequence = seq
        sequence = ImuCalibration.markSent(seq, device.send(seq.writeKey, blob))
        showSequence()
    }
    function advanceSequence() {
        if (!sequence || device.sending) return
        var step = ImuCalibration.advance(sequence, device.view())
        var seq = step.seq
        if (step.send === "apply") {
            sequence = seq
            seq = ImuCalibration.markSent(seq, device.send(seq.applyKey, ""))
        }
        if (JSON.stringify(seq) !== JSON.stringify(sequence) || step.send) { sequence = seq; showSequence() }
    }
    function showSequence() {
        var s = sequence
        var state = s.phase === "applied" ? "ok" : ImuCalibration.busy(s) ? "running"
                  : s.phase === "failed" ? "refused" : s.phase === "noSample" ? "info" : "uncertain"
        var op = {title: qsTr("Apply %1").arg(s.label), state: state, text: s.note,
                  steps: s.steps.map(function(t) { return {title: t.title, state: t.state, text: t.text} })}
        // The memory keeps only finished sequences: a reloaded panel never
        // resumes one (nothing is ever re-sent).
        if (ImuCalibration.busy(s)) device.operation = op; else device.setOperation(op)
    }

    ApplyDialog {
        id: applyDialog
        parent: panel.dialogParent ? panel.dialogParent : panel
        panel: panel
    }

    // ---- Layout (G7): levels across the top; orientation and guidance on
    // the left; calibration on this PC and the last operation on the right.
    Flickable {
        anchors.fill: parent
        contentHeight: cards.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        Column {
            id: cards
            width: parent.width
            spacing: Theme.space24
            StatusBanner { width: parent.width; panel: panel }
            LevelsRow { width: parent.width; panel: panel }
            CardColumns {
                width: parent.width
                main: [
                    OrientationCard {
                        width: parent.width; panel: panel
                        note: qsTr("Euler angles as the BNO055 reports them: heading increases clockwise.")
                    },
                    GuidanceCard { width: parent.width; panel: panel }
                ]
                side: [
                    FileCard { width: parent.width; panel: panel },
                    OperationCard {
                        width: parent.width; panel: panel
                        note: qsTr("Operation results are shown here. Import and Export stay on this PC. A device result is never inferred from a timeout.")
                    }
                ]
            }
        }
    }
}
