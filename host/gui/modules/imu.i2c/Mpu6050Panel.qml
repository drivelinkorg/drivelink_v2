import QtQuick
import DriveLink.Modules.ImuI2c

// The imu.i2c panel for model mpu6050 (imu_i2c/D-65): live orientation and the
// gyro-bias capture. This file holds the state and the one device call; the
// cards only draw it and call the functions below. Contract for the cards (all
// read-only):
//   sensor         ImuCalibration.sensorState(backend.live)
//   loopText       "sensor loop" (the loop the instance runs in)
//   rates, bias    {x, y, z} in rad/s or null: the live gyro and the running bias
//   previousBias   the bias before the last capture that ran, or null
//   captureReason  why Capture is disabled ("" when enabled)
//   asking         the "is the robot standing still?" step is open
//   capturing      a capture is in flight
//   operation      Last operation (PanelDevice.qml)
// Functions: requestCapture() (opens the step), cancelCapture(),
// confirmCapture() (sends the action once).
Item {
    id: panel
    objectName: "mpu6050Panel"

    property alias backend: device.backend
    property alias nodeKey: device.nodeKey

    readonly property var sensor: device.sensor
    readonly property string loopText: device.loopText
    readonly property var operation: device.operation
    readonly property var rates: ImuCalibration.gyroRates(device.backend ? device.backend.live : null)
    readonly property var bias: ImuCalibration.gyroBias(device.nodeInfo)
    property var previousBias: null
    property var capture: null
    property var biasAtStart: null   // the bias when the capture in flight was sent
    property bool asking: false
    readonly property bool capturing: ImuCalibration.captureBusy(capture)
    readonly property string captureReason: ImuCalibration.captureBlock(sensor, capturing, device.blockOf(ImuCalibration.actionBias))

    PanelDevice {
        id: device
        watching: ImuCalibration.captureWatching(panel.capture)
        onObserved: panel.advanceCapture()
        onLeaving: panel.interrupt()
        onLoaded: function(saved) { panel.previousBias = saved.previousBias || null }
    }
    function interrupt() {
        if (capturing) {
            keepPreviousBias()
            device.recordInterrupted()
        }
        capture = null
        asking = false
    }
    Component.onDestruction: interrupt()

    function requestCapture() { if (!captureReason) asking = true }
    function cancelCapture() { asking = false }
    function confirmCapture() {
        if (!asking || captureReason || device.sending) return
        asking = false
        var key = device.actionKeys[ImuCalibration.actionBias]
        biasAtStart = bias
        show(ImuCalibration.startCapture(key, device.send(key, "")))
    }
    function advanceCapture() {
        if (!ImuCalibration.captureWatching(capture) || device.sending) return
        var next = ImuCalibration.advanceCapture(capture, device.view())
        if (JSON.stringify(next) !== JSON.stringify(capture)) show(next)
    }
    // Once per capture that ran or may have run.
    function keepPreviousBias() {
        if (biasAtStart === null) return
        previousBias = biasAtStart
        biasAtStart = null
        device.keep("previousBias", previousBias)
    }
    function show(next) {
        capture = next
        // Not for a refused capture: it leaves the bias.
        if (["confirming", "uncertain", "ended"].indexOf(next.phase) >= 0) keepPreviousBias()
        var op = {title: qsTr("Gyro bias"), state: ImuCalibration.captureState(next), text: next.note, steps: []}
        // The memory keeps only finished captures: nothing is ever re-sent.
        if (capturing) device.operation = op; else device.setOperation(op)
    }

    Flickable {
        anchors.fill: parent
        contentHeight: cards.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        CardColumns {
            id: cards
            width: parent.width
            main: [
                OrientationCard {
                    width: parent.width; panel: panel
                    note: qsTr("Right-handed Z-Y-X angles. Yaw is relative: it starts at 0, increases counter-clockwise and drifts with the gyro's Z bias.")
                },
                GyroBiasCard { width: parent.width; panel: panel }
            ]
            side: OperationCard {
                width: parent.width; panel: panel
                note: qsTr("A device result is never inferred from a timeout.")
            }
        }
    }
}
