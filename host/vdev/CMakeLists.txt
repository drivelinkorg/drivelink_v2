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
    add_subdirectory(${COMPONENTS}/link link)
endif()

# Host tests use the same native firmware core and allocator wrappers as vdev. Each program also links the
# diagnostics sink of its choice (simulation/D-78): the device's in vdev, the recording one in the tests.
add_library(drivelink_native_core INTERFACE)
target_include_directories(drivelink_native_core INTERFACE ${COMPONENTS}/diag/priv_include)
target_link_options(drivelink_native_core INTERFACE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)
target_link_libraries(drivelink_native_core INTERFACE
    drivelink_core drivelink_diag drivelink_mod_mock drivelink_mod_motor drivelink_mod_imu_i2c)

# The hardware models (README.md, "Models by board"), for vdev and their own tests. An object library:
# the module libraries call the seams that the models implement, and the models use the modules.
# The H723's models use the firmware's own code without registers: its motor and servo adapters,
# the arithmetic of its drivers, its pin lookup and its clock plan.
set(STM32 ${COMPONENTS}/../platforms/stm32)
set(AUX ${CMAKE_CURRENT_LIST_DIR}/../../aux_controller/targets)
foreach(driver tim spi_h7 i2c_v2)
    add_subdirectory(${STM32}/${driver} stm32_${driver})
endforeach()
add_library(drivelink_vdev_models OBJECT
    src/board_models.cpp
    src/servo_hw_sim.cpp
    src/motor_hw_sim.cpp
    src/motor_axes.cpp
    src/stm32_timers_sim.cpp
    src/pin_drive_sim.cpp
    src/motor_plant.cpp
    src/i2c_master_sim.cpp
    src/spi_master_sim.cpp
    ${STM32}/module_adapters/src/pins.cpp
    ${STM32}/module_adapters/src/motor_hw_stm32.cpp
    ${STM32}/module_adapters/src/servo_hw_stm32.cpp
    ${COMPONENTS}/mod_aux_link/src/native/reset_line_native.cpp)
target_include_directories(drivelink_vdev_models
    PUBLIC src ${COMPONENTS}/mod_aux_link/src/native ${STM32}/module_adapters/include
    PRIVATE ${AUX}/esp32s3 ${AUX}/esp32s3/include ${AUX}/stm32f411 ${AUX}/stm32f411/include
        ${STM32}/gpio/include ${STM32}/boot/include ${STM32}/../../targets/stm32h723/config)
# These two define the same functions as the S3's models, which call them by these names for the H723.
set_source_files_properties(${STM32}/module_adapters/src/motor_hw_stm32.cpp PROPERTIES
    COMPILE_DEFINITIONS "openPwmDir=openStm32PwmDir;openQuadrature=openStm32Quadrature")
set_source_files_properties(${STM32}/module_adapters/src/servo_hw_stm32.cpp PROPERTIES
    COMPILE_DEFINITIONS openServoPwm=openStm32ServoPwm)
drivelink_warnings(drivelink_vdev_models)
target_link_libraries(drivelink_vdev_models PUBLIC drivelink_native_core drivelink_module_catalog
    drivelink_mod_aux_link drivelink_bus_sim drivelink_mod_bus drivelink_bus_master drivelink_i2c_sim
    PRIVATE drivelink_stm32_tim_math drivelink_stm32_spi_math drivelink_stm32_i2c_timing)

add_executable(drivelink-vdev
    src/main.cpp
    src/frame_faults.cpp
    src/link_port.cpp
    src/older_core.cpp
    src/config_task.cpp
    src/file_trace.cpp
    src/core_link_platform_vdev.cpp
    src/diag_platform_vdev.cpp
    ${COMPONENTS}/core/backend/freertos/src/core_link.cpp)
target_include_directories(drivelink-vdev PRIVATE ${COMPONENTS}/core/backend/freertos/include)
drivelink_warnings(drivelink-vdev)
# core::Core::save(), for the test trace (src/config_task.cpp). A changed signature fails the build.
target_link_options(drivelink-vdev PRIVATE -Wl,--wrap=_ZN4core4Core4saveEv)
target_include_directories(drivelink_diag_device PRIVATE src) # diag_platform_config.hpp
# drivelink_link comes first: libdrivelink has another drivelink/link.hpp.
target_link_libraries(drivelink-vdev PRIVATE drivelink_link drivelink_rtos_util drivelink_vdev_models drivelink_diag_device drivelink_asio drivelink)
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
