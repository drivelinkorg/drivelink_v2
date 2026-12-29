# Simulated I2C sensors (imu_i2c/D-39): native only. The virtual device and
# the native tests link it; no target build does. IDF finds this folder
# through EXTRA_COMPONENT_DIRS, so it registers an empty component there.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

set(i2c_sim_sources "src/bus.cpp" "src/motion.cpp" "src/noise.cpp" "src/bno055.cpp" "src/mpu6050.cpp")

if(ESP_PLATFORM)
    idf_component_register()
else()
    add_library(drivelink_i2c_sim STATIC ${i2c_sim_sources})
    target_include_directories(drivelink_i2c_sim PUBLIC "include")
    target_link_libraries(drivelink_i2c_sim PUBLIC drivelink_core_os)
    drivelink_warnings(drivelink_i2c_sim)
endif()
