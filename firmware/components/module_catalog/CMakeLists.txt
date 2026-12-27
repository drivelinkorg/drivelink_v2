# The main-controller targets' module type list (README.md).
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

set(module_catalog_sources "src/module_types.cpp")

if(ESP_PLATFORM)
    idf_component_register(SRCS ${module_catalog_sources} INCLUDE_DIRS "include"
        REQUIRES core
        PRIV_REQUIRES mod_mock mod_motor mod_servo mod_imu_i2c mod_bus mod_aux_link)
    drivelink_warnings(${COMPONENT_LIB})
else()
    add_library(drivelink_module_catalog STATIC ${module_catalog_sources})
    target_include_directories(drivelink_module_catalog PUBLIC "include")
    target_link_libraries(drivelink_module_catalog PUBLIC drivelink_core PRIVATE drivelink_mod_mock drivelink_mod_motor
        drivelink_mod_servo drivelink_mod_imu_i2c drivelink_mod_bus drivelink_mod_aux_link)
    drivelink_warnings(drivelink_module_catalog)
endif()
