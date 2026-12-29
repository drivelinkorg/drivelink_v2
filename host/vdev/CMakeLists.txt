include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/DriveLinkWarnings.cmake)

set(COMPONENTS ${CMAKE_CURRENT_LIST_DIR}/../../firmware/components)
if(NOT TARGET drivelink_aux_common)
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../aux_controller/common aux_common)
endif()
include(${COMPONENTS}/native.cmake)
# bus.sim's aux runs the F411's bootloader.
if(NOT TARGET drivelink_aux_bootloader)
    add_subdirectory(${COMPONENTS}/fw_update fw_update)
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../aux_controller/bootloader aux_bootloader)
endif()
if(NOT TARGET drivelink_link)
    add_subdirectory(${COMPONENTS}/rtos_util rtos_util)
    add_subdirectory(${COMPONENTS}/link link)
endif()

# Host tests use the same native firmware core and allocator wrappers as vdev. Each program also links the
# diagnostics sink of its choice (simulation/D-78): the device's in vdev, the recording one in the tests.
add_library(drivelink_native_core INTERFACE)
target_include_directories(drivelink_native_core INTERFACE ${COMPONENTS}/diag/priv_include)
target_link_options(drivelink_native_core INTERFACE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)
target_link_libraries(drivelink_native_core INTERFACE
    drivelink_core drivelink_diag drivelink_mod_mock drivelink_mod_motor drivelink_mod_imu_i2c)

add_executable(drivelink-vdev
    src/main.cpp
    src/frame_faults.cpp
    src/link_port.cpp
    src/config_task.cpp
    src/core_link_platform_vdev.cpp
    src/diag_platform_vdev.cpp
    ${COMPONENTS}/core/backend/freertos/src/core_link.cpp
    src/servo_hw_sim.cpp
    src/motor_hw_sim.cpp
    src/pin_drive_sim.cpp
    src/aux_plant.cpp
    src/i2c_master_sim.cpp
    ${COMPONENTS}/mod_aux_link/src/native/reset_line_native.cpp)
target_include_directories(drivelink-vdev PRIVATE
    src ${COMPONENTS}/mod_aux_link/src/native ${COMPONENTS}/core/backend/freertos/include)
drivelink_warnings(drivelink-vdev)
target_include_directories(drivelink_diag_device PRIVATE src) # diag_platform_config.hpp
# drivelink_link comes first: libdrivelink has another drivelink/link.hpp.
target_link_libraries(drivelink-vdev PRIVATE drivelink_link drivelink_rtos_util drivelink_native_core
    drivelink_diag_device drivelink_mod_aux_link drivelink_bus_sim drivelink_mod_bus drivelink_bus_master drivelink_i2c_sim drivelink_asio drivelink)
if(WIN32)
  target_link_libraries(drivelink-vdev PRIVATE winmm)
endif()
set(DRIVELINK_VDEV_BUILD_ID "" CACHE STRING "Override vdev's 16-hex source build id")
set(BUILD_ID ${DRIVELINK_VDEV_BUILD_ID})
if(NOT BUILD_ID)
  execute_process(COMMAND git rev-parse --short=16 HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} OUTPUT_VARIABLE BUILD_ID OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
string(LENGTH "${BUILD_ID}" BUILD_ID_LENGTH)
if(NOT BUILD_ID MATCHES "^[0-9a-fA-F]+$" OR NOT BUILD_ID_LENGTH EQUAL 16)
  # Source archives and Windows worktree gitfiles viewed from WSL have no
  # usable Git metadata. Keep the wire identity defined in either case.
  set(BUILD_ID "0000000000000000")
endif()
set(DRIVELINK_VDEV_RESOLVED_BUILD_ID "${BUILD_ID}" PARENT_SCOPE)
# vdev reports <VERSION>-vdev: deterministic, and the -vdev marker makes physical preflights refuse it.
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/vdev_build_info.cpp
  CONTENT "#include \"build_info.hpp\"\nnamespace drivelink::vdev {\nconst char *buildId() noexcept { return \"@BUILD_ID@\"; }\nconst char *version() noexcept { return \"@DRIVELINK_VERSION@-vdev\"; }\n}\n"
  @ONLY)
target_sources(drivelink-vdev PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated/vdev_build_info.cpp)
