include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

idf_component_register(
    SRCS "src/motor_hw_idf.cpp" "src/servo_hw_idf.cpp" "src/reset_line_idf.cpp"
         "src/pin_drive_idf.cpp"
    # The seams alone (module_seams), not the modules, so the S3 aux builds
    # these backends without DriveLink's core.
    PRIV_REQUIRES module_seams motor_hal rotary_encoder_hal servo_hal esp_driver_gpio
    # The modules call these backend entry points. Carry their definitions
    # into the final link regardless of component archive order.
    WHOLE_ARCHIVE)
drivelink_warnings(${COMPONENT_LIB})
