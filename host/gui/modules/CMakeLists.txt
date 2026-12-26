# Custom panels (H2f): one directory per module type, named after the type the
# device reports. Layout loads DriveLink/Modules/<type name>/Panel.qml from
# these resources; a panel's C++ logic is registered by
# registerModulePanels(). Module-specific GUI code lives only here.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

qt_add_library(drivelink_gui_modules STATIC
  register.cpp register.hpp
  imu.i2c/calibration.cpp imu.i2c/calibration.hpp
  imu.i2c/gyro_bias.cpp imu.i2c/gyro_bias.hpp
  imu.i2c/calibration_qml.cpp imu.i2c/calibration_qml.hpp)
target_include_directories(drivelink_gui_modules PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
drivelink_warnings(drivelink_gui_modules)
target_link_libraries(drivelink_gui_modules PUBLIC Qt6::Core Qt6::Qml)
qt_add_resources(drivelink_gui_modules drivelink_modules
  PREFIX /qt/qml/DriveLink/Modules
  FILES
    imu.i2c/Panel.qml
    imu.i2c/CalibrationPanel.qml
    imu.i2c/Mpu6050Panel.qml
    imu.i2c/PanelDevice.qml
    imu.i2c/CardColumns.qml
    imu.i2c/GyroBiasCard.qml
    imu.i2c/StatusBanner.qml
    imu.i2c/LevelsRow.qml
    imu.i2c/OrientationCard.qml
    imu.i2c/GuidanceCard.qml
    imu.i2c/FileCard.qml
    imu.i2c/OperationCard.qml
    imu.i2c/ApplyDialog.qml)
