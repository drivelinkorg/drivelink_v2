# Pure C++20 update library (multi_controller/D-42, multi_controller/D-142): the boot-state journal, image checks
# and the install and rollback engine. No platform, RTOS or HAL dependency.
# The H723 loader and app use it; the aux F411 bootloader can too.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

set(DRIVELINK_FW_UPDATE_SOURCES
    src/crc32.cpp
    src/flash.cpp
    src/journal.cpp
    src/engine.cpp
    src/app_update.cpp
    src/descriptor_check.cpp
)

if(ESP_PLATFORM)
    idf_component_register(SRCS ${DRIVELINK_FW_UPDATE_SOURCES} INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "priv_include" REQUIRES protocol)
    drivelink_warnings(${COMPONENT_LIB})
    return()
endif()

add_library(drivelink_fw_update STATIC ${DRIVELINK_FW_UPDATE_SOURCES})
add_library(drivelink::fw_update ALIAS drivelink_fw_update)
target_include_directories(drivelink_fw_update PUBLIC include PRIVATE priv_include)
target_compile_features(drivelink_fw_update PUBLIC cxx_std_20)
set_target_properties(drivelink_fw_update PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(drivelink_fw_update PUBLIC drivelink::protocol)
drivelink_warnings(drivelink_fw_update)
