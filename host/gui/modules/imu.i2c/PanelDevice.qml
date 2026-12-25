import QtQuick
import QtQml.Models
import DriveLink.Modules.ImuI2c

// What both imu.i2c panels need from the backend: the instance and its live
// sensor state, its actions by name, sending one once, and the per-instance
// memory with the last operation. Draws nothing.
Item {
    id: device

    property var backend
    property string nodeKey
    // Observe on a timer too (a panel waiting for samples that may not come).
    property bool watching: false

    // Every backend or live change, and the timer while `watching`.
    signal observed()
    // Another instance's memory is about to load: a panel with an operation
    // in flight calls recordInterrupted() and forgets it.
    signal leaving()
    signal loaded(var saved)

    readonly property var nodeInfo: backend && backend.layout.node ? backend.layout.node : ({})
    readonly property var sensor: ImuCalibration.sensorState(backend ? backend.live : null)
    readonly property string loopText: nodeInfo.loopName ? qsTr("%1 loop").arg(nodeInfo.loopName) : ""

    // The last device id seen: it reads empty while the link is lost, and
    // the panel's memory must not switch away mid-operation.
    property string deviceKey: ""
    Binding on deviceKey {
        when: device.backend !== undefined && device.backend !== null && device.backend.deviceId.length > 0
        value: device.backend ? device.backend.deviceId : ""
        restoreMode: Binding.RestoreNone
    }
    readonly property string storeKey: deviceKey.length > 0 && nodeKey.length > 0 ? ImuCalibration.storeKey(deviceKey, nodeKey) : ""

    // ---- Actions ----------------------------------------------------------
    // The instance's actions by name (from the descriptors).
    property var actionKeys: ({})
    Instantiator {
        id: actionList
        model: device.backend ? device.backend.actions : null
        delegate: QtObject {
            required property string key
            required property string name
        }
        onObjectAdded: function(index, object) { device.rebuildKeys() }
        onObjectRemoved: function(index, object) { device.rebuildKeys() }
    }
    function rebuildKeys() {
        var keys = {}
        for (var i = 0; i < actionList.count; ++i) {
            var o = actionList.objectAt(i)
            if (o) keys[o.name] = o.key
        }
        actionKeys = keys
    }
    function blockOf(name, blob) {
        var key = actionKeys[name]
        if (!key || !backend) return qsTr("The instance has no %1 action").arg(name)
        // Re-evaluated with every backend change (configuration, arm, OTA, an action).
        void backend.actionRunning
        void backend.armState
        void backend.configAction
        var check = backend.checkAction(key, [], blob || "")
        return check.blocked ? check.problem : ""
    }
    // Sends the action once and returns its outcome so far. runAction emits
    // the backend's change signal before it returns, which observes again:
    // `sending` makes that nested call a no-op in the panels, so a step is
    // never observed (or sent) before the caller recorded it.
    property bool sending: false
    function send(key, blob) {
        sending = true
        try {
            backend.runAction(key, [], blob)
            return ImuCalibration.sentOutcome(key, backend.actionResults, backend.actionRunning)
        } finally {
            sending = false
        }
    }
    // What ImuCalibration.advance and advanceCapture look at.
    function view() {
        return {results: backend.actionResults, running: backend.actionRunning, linked: backend.ready && backend.linked,
                nodeKey: nodeKey, sensor: sensor, now: Date.now()}
    }

    // Every backend change can end a step; the timer catches "no new sample".
    Connections {
        target: device.backend
        ignoreUnknownSignals: true
        function onChanged() { device.observed() }
        function onLiveChanged() { device.observed() }
    }
    Timer {
        interval: 250; repeat: true
        running: device.watching
        onTriggered: device.observed()
    }

    // ---- Per-instance memory (survives reloads and reconnects) -------------
    // {title, state: ok | running | refused | uncertain | info, text,
    // steps: [{title, state, text}]} or null: Last operation.
    property var operation: null
    // The key whose memory the panel shows: an operation still running when
    // the instance changes (or the panel unloads: the link dropped, another
    // type selected) is recorded there as interrupted, and nothing further
    // is sent for it.
    property string loadedKey: ""
    onStoreKeyChanged: {
        if (!storeKey) return
        leaving()
        loadedKey = storeKey
        var saved = ImuCalibration.recall(storeKey)
        operation = saved.operation || null
        loaded(saved)
    }
    function keep(field, value) { if (loadedKey) ImuCalibration.remember(loadedKey, field, value) }
    function setOperation(op) { operation = op; keep("operation", op) }
    function recordInterrupted() {
        keep("operation", {title: operation ? operation.title : qsTr("Operation"), state: "uncertain",
                           text: qsTr("Interrupted: the panel closed while a step was running. It may have run; nothing further was sent."),
                           steps: operation ? operation.steps : []})
    }
}
