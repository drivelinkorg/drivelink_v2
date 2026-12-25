import QtQuick
import DriveLink.Style
import DriveLink.Shell
import DriveLink.Modules.ImuI2c

// The gyro bias: the live rates, the bias the device subtracts and the one
// before the last capture, and Capture with its inline "is the robot standing
// still?" step (imu_i2c/D-66). Every device call is the panel's.
Card {
    id: card
    objectName: "gyroBiasCard"

    property var panel

    readonly property bool live: panel.sensor.state === "live"
    readonly property var rows: [
        { key: "rate", title: qsTr("Live rate"), value: panel.rates, muted: !live },
        { key: "bias", title: qsTr("Bias in use"), value: panel.bias, muted: false },
        { key: "previous", title: qsTr("Before the last capture"), value: panel.previousBias, muted: true }
    ]

    title: qsTr("Gyro bias")

    Text {
        width: parent.width
        text: qsTr("At rest the gyro reads a small rate on each axis. Left in, it tilts the orientation and turns the yaw. Capture measures it for about 1 s and replaces the bias. Repeat it once the board is warm.")
        font: Theme.fontBodyDefault
        color: Theme.textSecondary
        wrapMode: Text.Wrap
    }

    component Cell: Text {
        width: 88
        horizontalAlignment: Text.AlignRight
        font: Theme.fontMonoDefault
        color: Theme.textPrimary
    }
    Column {
        width: parent.width
        spacing: Theme.space8
        Row {
            Text {
                width: 200
                text: qsTr("°/s")
                font: Theme.fontCaption
                color: Theme.textSecondary
            }
            Repeater {
                model: ["X", "Y", "Z"]
                Cell { required property string modelData; text: modelData; font: Theme.fontCaption; color: Theme.textSecondary }
            }
        }
        Repeater {
            model: card.rows.length
            Row {
                id: line
                required property int index
                readonly property var row: card.rows[index]
                visible: row.key !== "previous" || row.value !== null
                Text {
                    width: 200
                    text: line.row.title
                    font: Theme.fontBodyDefault
                    color: Theme.textSecondary
                }
                Repeater {
                    model: ["x", "y", "z"]
                    Cell {
                        required property string modelData
                        objectName: line.row.key + "_" + modelData
                        text: ImuCalibration.rateText(line.row.value ? line.row.value[modelData] : null)
                        color: line.row.muted ? Theme.textSecondary : Theme.textPrimary
                    }
                }
            }
        }
    }

    DLReasonHover {
        visible: !card.panel.asking
        reason: card.panel.captureReason
        DLButton {
            objectName: "captureButton"
            kind: DLButton.Primary
            text: qsTr("Capture gyro bias")
            enabled: card.panel.captureReason.length === 0
            onClicked: card.panel.requestCapture()
        }
    }
    Column {
        objectName: "captureStep"
        width: parent.width
        visible: card.panel.asking
        spacing: Theme.space12
        Text {
            width: parent.width
            text: qsTr("Is the robot standing still?")
            font: Theme.fontBodyStrong
            color: Theme.textPrimary
        }
        Text {
            width: parent.width
            text: qsTr("The device refuses a sensor that shakes or turns fast, but takes a slow, steady turn for bias. The sensor loop pauses while it measures.")
            font: Theme.fontBodyDefault
            color: Theme.textSecondary
            wrapMode: Text.Wrap
        }
        Row {
            spacing: Theme.space8
            DLReasonHover {
                reason: card.panel.captureReason
                DLButton {
                    objectName: "captureStart"
                    kind: DLButton.Primary
                    text: qsTr("It stands still, start")
                    enabled: card.panel.captureReason.length === 0
                    onClicked: card.panel.confirmCapture()
                }
            }
            DLButton {
                objectName: "captureCancel"
                kind: DLButton.Ghost
                text: qsTr("Cancel")
                onClicked: card.panel.cancelCapture()
            }
        }
    }
    Text {
        width: parent.width
        text: qsTr("The live rate has the bias in use already taken off. Params holds the bias in rad/s as mpu6050.gyro_bias_x, _y and _z.")
        font: Theme.fontCaption
        color: Theme.textTertiary
        wrapMode: Text.Wrap
    }
}
