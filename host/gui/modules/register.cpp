#include "register.hpp"
#include "imu.i2c/calibration_qml.hpp"
#include <QQmlEngine>

namespace drivelink::gui {
void registerModulePanels() {
    static const bool registered=[] {
        // imu.i2c (and imu.mock): one instance per engine, owned by it.
        qmlRegisterSingletonType<imu_calibration::ImuCalibration>("DriveLink.Modules.ImuI2c",1,0,"ImuCalibration",
            [](QQmlEngine *,QJSEngine *)->QObject * {return new imu_calibration::ImuCalibration;});
        return true;
    }();
    (void)registered;
}
}
