import QtQuick
import DriveLink.Style
import DriveLink.Modules.ImuI2c

// The custom panel Layout loads for imu.i2c (DriveLink/Modules/<type name>/Panel.qml).
// It shows the running model's own panel (imu_i2c/D-65), or a note for a model
// without one. Layout gives it `backend` (the Connection), `nodeKey` (the
// selected instance, "type:instance"), `dialogParent` and `pickerHost`;
// `dialogOpen` dims the page while a panel's dialog is open.
Item {
    id: root

    property var backend
    property string nodeKey
    property Item dialogParent
    // The shell, for the file picker (FileRequest.host).
    property var pickerHost
    readonly property string title: qsTr("Calibration")
    readonly property bool dialogOpen: loader.item !== null && loader.item.dialogOpen === true

    readonly property var nodeInfo: backend && backend.layout.node ? backend.layout.node : ({})
    // From Layout's node map, which the Params filter doesn't touch.
    readonly property var content: ImuCalibration.panelContent(nodeInfo.typeName || "", ImuCalibration.runningModel(nodeInfo))

    Loader {
        id: loader
        anchors.fill: parent
        sourceComponent: root.content.calibration ? bno055 : root.content.gyroBias ? mpu6050 : null
    }
    Component {
        id: bno055
        CalibrationPanel { backend: root.backend; nodeKey: root.nodeKey; dialogParent: root.dialogParent; pickerHost: root.pickerHost }
    }
    Component {
        id: mpu6050
        Mpu6050Panel { backend: root.backend; nodeKey: root.nodeKey }
    }
    Text {
        objectName: "modelNote"
        visible: root.content.note.length > 0
        width: parent.width; wrapMode: Text.Wrap
        text: root.content.note
        font: Theme.fontBodyDefault; color: Theme.textSecondary
    }
}
