cmake_minimum_required(VERSION 3.20)

# Native unit tests: everything that builds without ESP-IDF, run on the host.
#   - the protocol/ library (CRC, framing, frame scanner, wire codec, the
#     generated definitions; its tests are protocol/test)
#   - core_os's native backend and the pure core (registry, bind API, values,
#     loops, the param service, the layout, NVS persistence, safe mode and the
#     boot), with the generator's fixture types as test module types
#   - time v1, diag and its slot table, the PID and the velocity estimator
#   - the production CoreLink on the native Link, with test platform hooks
#     (core_link_platform/)
#   - the production diagnostics reporter on it, in diag_reporter_tests
#     (diag_platform/)
#   - the aux link node (mod_aux_link) and bus.sim (mod_bus), against the aux
#     firmware's common code (aux_controller/common) and its test support
# Non-core sources may include the sdkconfig shim (shim/sdkconfig.h). The core
# includes neither IDF headers nor shims.
#
#   cmake -S firmware/test/native -B firmware/test/native/build -G Ninja
#   cmake --build firmware/test/native/build
#   ctest --test-dir firmware/test/native/build --output-on-failure

project(drivelink_native_tests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON) # gnu++23, matching IDF's gnu++2b

set(COMPONENTS_DIR ${CMAKE_CURRENT_LIST_DIR}/../../components)
set(PROTOCOL_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../protocol)
set(HWCAPS_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../hwcaps)
set(FIXTURE_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../fixture)
set(HOST_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../host)

include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkVersion.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkSanitize.cmake)

find_package(Threads REQUIRED)

# The pure wire library, built as the ordinary host library.
add_subdirectory(${PROTOCOL_DIR} ${CMAKE_CURRENT_BINARY_DIR}/protocol)

# Pure C++20 hardware capabilities library.
add_subdirectory(${HWCAPS_DIR} ${CMAKE_CURRENT_BINARY_DIR}/hwcaps)

# The aux firmware's common code and its test support (FakeBus, FakeHal, the
# test boards): DriveLink's aux link node runs against the real aux side.
# bus.sim hosts aux_common too.
set(AUX_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../aux_controller)
add_subdirectory(${AUX_DIR}/common ${CMAKE_CURRENT_BINARY_DIR}/aux_common)
add_subdirectory(${AUX_DIR}/test/support ${CMAKE_CURRENT_BINARY_DIR}/aux_test_support)

include(${COMPONENTS_DIR}/native.cmake)

# Generator fixtures: the generator runs on tools/gen/tests/fixtures at build
# time. test_defs.cpp includes the type headers it writes, and the core tests
# use the fixture types as test module types. That proves the generated
# headers compile with -Werror, and nothing extra is checked in. (The fixture
# type_system.hpp is written too but never included: the core uses the real
# one, through drivelink/protocol/gen/.)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(GEN_DIR ${CMAKE_CURRENT_LIST_DIR}/../../../tools/gen)
set(GEN_FIXTURE_DEFS ${GEN_DIR}/tests/fixtures)
set(GEN_FIXTURE_ROOT ${CMAKE_CURRENT_BINARY_DIR}/gen_fixture)
set(GEN_FIXTURE_INCLUDE ${GEN_FIXTURE_ROOT}/protocol/include/drivelink/protocol/gen)
set(GEN_FIXTURE_HEADERS
    ${GEN_FIXTURE_INCLUDE}/type_fixture_full.hpp
    ${GEN_FIXTURE_INCLUDE}/type_fixture_sensor.hpp
    ${GEN_FIXTURE_INCLUDE}/type_actuator_fixture.hpp
    ${GEN_FIXTURE_INCLUDE}/type_feedback_fixture.hpp
    ${GEN_FIXTURE_INCLUDE}/type_fixture_wired.hpp
    ${GEN_FIXTURE_INCLUDE}/type_fixture_estop.hpp
    ${GEN_FIXTURE_INCLUDE}/type_fixture_drive.hpp
)
file(GLOB GEN_SOURCES ${GEN_DIR}/*.py ${GEN_DIR}/../genlib/*.py)
file(GLOB GEN_FIXTURE_FILES ${GEN_FIXTURE_DEFS}/*.yaml)
add_custom_command(
    OUTPUT ${GEN_FIXTURE_HEADERS}
    COMMAND ${Python3_EXECUTABLE} ${GEN_DIR}/gen.py --defs ${GEN_FIXTURE_DEFS} --out ${GEN_FIXTURE_ROOT}
    DEPENDS ${GEN_SOURCES} ${GEN_FIXTURE_FILES}
    COMMENT "Generating the test fixture headers"
    VERBATIM
)

set(TEST_SOURCES
    tests/test_main.cpp
    ${PROTOCOL_DIR}/test/test_crc.cpp
    ${PROTOCOL_DIR}/test/test_framing.cpp
    ${PROTOCOL_DIR}/test/test_scanner.cpp
    ${PROTOCOL_DIR}/test/test_wire_codec.cpp
    ${PROTOCOL_DIR}/test/test_time_codec.cpp
    ${PROTOCOL_DIR}/test/test_system_diagnostics.cpp
    ${PROTOCOL_DIR}/test/test_sha256.cpp
    ${PROTOCOL_DIR}/test/test_app_descriptor.cpp
    ${PROTOCOL_DIR}/test/test_defs.cpp
    ${PROTOCOL_DIR}/test/test_pin_needs.cpp
    ${PROTOCOL_DIR}/test/test_link.cpp
    ${PROTOCOL_DIR}/test/test_aux_link_cyclic.cpp
    ${PROTOCOL_DIR}/test/test_aux_link_frame.cpp
    ${PROTOCOL_DIR}/test/test_aux_link_mailbox.cpp
    ${PROTOCOL_DIR}/test/test_aux_link_session.cpp
    ${PROTOCOL_DIR}/test/test_aux_link_transfer.cpp
    ${PROTOCOL_DIR}/test/test_aux_link_update.cpp
    ${PROTOCOL_DIR}/test/test_aux_update_codec.cpp
    ${HWCAPS_DIR}/test/test_registry.cpp
    ${HWCAPS_DIR}/test/test_mcus.cpp
    ${HWCAPS_DIR}/test/test_drive.cpp
    ${HWCAPS_DIR}/test/test_checker.cpp
    ${HWCAPS_DIR}/test/test_boards.cpp
    tests/test_core_commands.cpp
    tests/test_core_ota.cpp
    tests/test_core_aux_update.cpp
    tests/test_core_link.cpp
    tests/test_core_link_task.cpp
    tests/test_firmware_link.cpp
    tests/test_core_groups.cpp
    tests/test_core_capture.cpp
    tests/test_core_testgen.cpp
    tests/test_core_sources.cpp
    tests/test_core_safety.cpp
    tests/test_configurable_loops.cpp
    tests/test_core_os.cpp
    tests/test_device_clock.cpp
    tests/test_core_registry.cpp
    tests/test_core_bind.cpp
    tests/test_core_value.cpp
    tests/test_core_params.cpp
    tests/test_core_loop.cpp
    tests/test_core_threaded.cpp
    tests/test_core_blob.cpp
    tests/test_core_persistence.cpp
    tests/test_core_layout.cpp
    tests/test_pin_drive.cpp
    tests/test_core_boot.cpp
    tests/test_module_catalog.cpp
    tests/test_core_safe_mode.cpp
    tests/test_core_system_settings.cpp
    tests/test_pid.cpp
    tests/test_motor_modules.cpp
    tests/test_motor_hardware.cpp
    tests/test_servo_module.cpp
    tests/test_imu_modules.cpp
    tests/test_imu_sample.cpp
    tests/test_imu_i2c_model.cpp
    tests/test_imu_mpu6050_driver.cpp
    tests/test_imu_mpu6050.cpp
    tests/test_imu_fusion.cpp
    tests/test_i2c_sim.cpp
    tests/fake_imu_bus.cpp
    tests/fake_mpu6050.cpp
    tests/fake_motor_hw.cpp
    tests/fake_servo_hw.cpp
    tests/fake_pin_drive.cpp
    tests/test_velocity_estimator.cpp
    tests/test_cascade.cpp
    tests/test_diag_protocol.cpp
    tests/test_diag_table.cpp
    tests/test_aux_link_engine.cpp
    tests/test_aux_update_driver.cpp
    tests/test_aux_rom_driver.cpp
    tests/test_hardware_bus.cpp
    tests/test_i2c_register_client.cpp
    tests/fake_bus_master.cpp
    tests/test_aux_link_module.cpp
    tests/test_aux_conformance.cpp
    tests/test_aux_types.cpp
    tests/test_aux_types_module.cpp
    tests/test_fw_update.cpp
    tests/test_stm32_boot.cpp
    tests/test_stm32_boot_record.cpp
    tests/test_stm32_diagnostics.cpp
    tests/test_stm32_flash.cpp
    tests/test_stm32_nor.cpp
    tests/test_stm32_timing.cpp
    tests/test_stm32_tim_math.cpp
    tests/test_stm32_iwdg_math.cpp
    tests/test_stm32_i2c_timing.cpp
    tests/test_stm32_spi_math.cpp
    tests/test_stm32_slave_buffers.cpp
    tests/test_stm32_usart_math.cpp
    tests/test_lfs_kv.cpp
    tests/test_usb_lifecycle.cpp
    ${FIXTURE_DIR}/test/native/test_cobs.cpp
    ${FIXTURE_DIR}/test/native/test_codec.cpp
    ${FIXTURE_DIR}/test/native/test_pin_policy.cpp
    ${FIXTURE_DIR}/test/native/test_capture_reduce.cpp
    ${FIXTURE_DIR}/test/native/test_quad_schedule.cpp
    ${FIXTURE_DIR}/test/native/test_self_qual.cpp
)

set(STM32_PLATFORM_DIR ${CMAKE_CURRENT_LIST_DIR}/../../platforms/stm32)
add_subdirectory(${COMPONENTS_DIR}/fw_update ${CMAKE_CURRENT_BINARY_DIR}/fw_update)
add_subdirectory(${AUX_DIR}/bootloader ${CMAKE_CURRENT_BINARY_DIR}/aux_bootloader)
add_subdirectory(${STM32_PLATFORM_DIR}/boot ${CMAKE_CURRENT_BINARY_DIR}/stm32_boot)
add_subdirectory(${STM32_PLATFORM_DIR}/nor ${CMAKE_CURRENT_BINARY_DIR}/stm32_nor)
add_subdirectory(${STM32_PLATFORM_DIR}/usb ${CMAKE_CURRENT_BINARY_DIR}/stm32_usb)
add_subdirectory(${STM32_PLATFORM_DIR}/tim ${CMAKE_CURRENT_BINARY_DIR}/stm32_tim)
add_subdirectory(${STM32_PLATFORM_DIR}/iwdg ${CMAKE_CURRENT_BINARY_DIR}/stm32_iwdg)
add_subdirectory(${STM32_PLATFORM_DIR}/i2c_v2 ${CMAKE_CURRENT_BINARY_DIR}/stm32_i2c)
add_subdirectory(${STM32_PLATFORM_DIR}/spi_h7 ${CMAKE_CURRENT_BINARY_DIR}/stm32_spi)
add_subdirectory(${STM32_PLATFORM_DIR}/slave_buffers ${CMAKE_CURRENT_BINARY_DIR}/stm32_slave_buffers)
add_subdirectory(${STM32_PLATFORM_DIR}/spi_v1_slave ${CMAKE_CURRENT_BINARY_DIR}/stm32_spi_slave)
add_subdirectory(${STM32_PLATFORM_DIR}/i2c_v1_slave ${CMAKE_CURRENT_BINARY_DIR}/stm32_i2c_slave)
add_subdirectory(${STM32_PLATFORM_DIR}/usart ${CMAKE_CURRENT_BINARY_DIR}/stm32_usart)

add_subdirectory(${COMPONENTS_DIR}/core_os/backend/littlefs ${CMAKE_CURRENT_BINARY_DIR}/lfs_kv)
add_subdirectory(${COMPONENTS_DIR}/link ${CMAKE_CURRENT_BINARY_DIR}/link)
add_subdirectory(${FIXTURE_DIR}/common ${CMAKE_CURRENT_BINARY_DIR}/fixture_common)

# The production CoreLink (shared FreeRTOS code) on the native Link and
# core_os, with test platform hooks, so tests drive its RX callbacks and
# command queue (multi_controller/D-118).
add_executable(native_tests ${TEST_SOURCES} ${GEN_FIXTURE_HEADERS}
    ${COMPONENTS_DIR}/mod_aux_link/src/native/reset_line_native.cpp
    ${COMPONENTS_DIR}/core/backend/freertos/src/core_link.cpp
    core_link_platform/core_link_platform_native.cpp)
target_link_libraries(native_tests PRIVATE
    drivelink::hwcaps drivelink::aux_test_support drivelink_core drivelink_diag drivelink_diag_recording drivelink_mod_mock drivelink_module_catalog
    drivelink_mod_motor drivelink_mod_servo drivelink_mod_imu_i2c drivelink_mod_aux_link
    drivelink_bus_master drivelink_mod_bus drivelink_bus_sim drivelink_i2c_sim drivelink_link drivelink_rtos_util
    drivelink::aux_bootloader drivelink_fw_update drivelink_stm32_boot drivelink_stm32_nor drivelink_stm32_usb drivelink_stm32_tim_math drivelink_stm32_iwdg_math drivelink_stm32_i2c_timing drivelink_stm32_spi_math drivelink_stm32_slave_buffers drivelink_stm32_usart_math
    drivelink_lfs_kv drivelink::fixture_common)

target_include_directories(native_tests PRIVATE
    shim
    ${COMPONENTS_DIR}/core/priv_include
    ${COMPONENTS_DIR}/core/backend/freertos/include
    core_link_platform
    ${COMPONENTS_DIR}/mod_bus/priv_include
    ${COMPONENTS_DIR}/mod_aux_link/src/native
    ${COMPONENTS_DIR}/diag/include
    ${COMPONENTS_DIR}/diag/priv_include
    ${STM32_PLATFORM_DIR}/flash/include
    ${AUX_DIR}/test/native/tests
    tests)

# The generated fixture headers, written at build time.
target_include_directories(native_tests PRIVATE ${GEN_FIXTURE_INCLUDE})
# Third-party headers: no warnings from them.
target_include_directories(native_tests SYSTEM PRIVATE
    ${STM32_PLATFORM_DIR}/core_os/include
    third_party/doctest
)

drivelink_warnings(native_tests)

target_link_options(native_tests PRIVATE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)

enable_testing()
add_test(NAME native_tests COMMAND native_tests)

# Compile the pure host solver without importing host headers into firmware
# tests, where some headers have the same names and different interfaces.
add_executable(host_allocation_tests
    ${HOST_DIR}/libdrivelink/src/allocation_solver.cpp
    ${HOST_DIR}/libdrivelink/src/allocation_candidates.cpp
    ${HOST_DIR}/libdrivelink/src/allocation_bounds.cpp
    ${HOST_DIR}/libdrivelink/src/allocation_compatible.cpp
    ${HOST_DIR}/test/test_allocation_solver.cpp)
target_link_libraries(host_allocation_tests PRIVATE drivelink::hwcaps drivelink::protocol)
target_include_directories(host_allocation_tests PRIVATE
    ${HOST_DIR}/libdrivelink/include ${HOST_DIR}/libdrivelink/src)
target_include_directories(host_allocation_tests SYSTEM PRIVATE third_party/doctest)
target_compile_definitions(host_allocation_tests PRIVATE DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN)
drivelink_warnings(host_allocation_tests)
add_test(NAME host_allocation_tests COMMAND host_allocation_tests)

# The version numbers of a package record against the constants (host headers too, so apart from native_tests).
set(PACKAGE_RECORD_TOOL ${CMAKE_CURRENT_LIST_DIR}/../../../tools/package_record.py)
set(PACKAGE_RECORD_DIR ${CMAKE_CURRENT_BINARY_DIR}/package_record)
file(MAKE_DIRECTORY ${PACKAGE_RECORD_DIR})
add_custom_command(
    OUTPUT ${PACKAGE_RECORD_DIR}/package_record_versions.hpp
    COMMAND ${Python3_EXECUTABLE} ${PACKAGE_RECORD_TOOL} header ${PACKAGE_RECORD_DIR}/package_record_versions.hpp
    DEPENDS ${PACKAGE_RECORD_TOOL}
        ${PROTOCOL_DIR}/include/drivelink/protocol/core_codec.hpp
        ${PROTOCOL_DIR}/include/drivelink/protocol/diag_codec.hpp
        ${PROTOCOL_DIR}/include/drivelink/protocol/app_descriptor.hpp
        ${PROTOCOL_DIR}/include/drivelink/protocol/aux_link/frame.hpp
        ${COMPONENTS_DIR}/core/include/core/config_blob.hpp
        ${HOST_DIR}/libdrivelink/include/drivelink/agent.hpp
    COMMENT "Reading the version numbers of the package record"
    VERBATIM
)
add_executable(package_record_tests tests/test_package_record.cpp ${PACKAGE_RECORD_DIR}/package_record_versions.hpp)
target_link_libraries(package_record_tests PRIVATE drivelink_core drivelink::protocol)
target_include_directories(package_record_tests PRIVATE ${PACKAGE_RECORD_DIR} ${HOST_DIR}/libdrivelink/include)
target_include_directories(package_record_tests SYSTEM PRIVATE third_party/doctest)
target_compile_definitions(package_record_tests PRIVATE DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN)
drivelink_warnings(package_record_tests)
# os_base's native backend counts the allocations.
target_link_options(package_record_tests PRIVATE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)
add_test(NAME package_record_tests COMMAND package_record_tests)

# Exercise the H723 delivery code with a model of TIM5 and FreeRTOS calls.
# Keep the shim include paths private to this test executable.
add_executable(stm32_timer_service_tests
    tests/test_stm32_timer_service.cpp
    tests/test_tick_util.cpp
    ${STM32_PLATFORM_DIR}/core_os/src/timer_service.cpp
)
target_include_directories(stm32_timer_service_tests PRIVATE
    tests/stm32_timer_shim
    ${STM32_PLATFORM_DIR}/core_os/include
    ${COMPONENTS_DIR}/rtos_util/backend/freertos/include
    ${COMPONENTS_DIR}/os_base/include
)
target_include_directories(stm32_timer_service_tests SYSTEM PRIVATE third_party/doctest)
target_link_libraries(stm32_timer_service_tests PRIVATE Threads::Threads)
drivelink_warnings(stm32_timer_service_tests)
add_test(NAME stm32_timer_service_tests COMMAND stm32_timer_service_tests)
set_tests_properties(stm32_timer_service_tests PROPERTIES TIMEOUT 20)

# The STM32 GPIO helper and TIM driver on a register model, with a test unit
# table in place of the H72x one.
add_executable(stm32_tim_driver_tests
    tests/test_stm32_tim_driver.cpp
    tests/stm32_h7_model/model.cpp
    tests/stm32_model/units.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/gpio.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/family/h7/compensation.cpp
    ${STM32_PLATFORM_DIR}/module_adapters/src/pin_drive_stm32.cpp
    ${STM32_PLATFORM_DIR}/module_adapters/src/pins.cpp
    ${STM32_PLATFORM_DIR}/tim/src/timer.cpp
)
target_include_directories(stm32_tim_driver_tests PRIVATE
    tests/stm32_h7_model
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/gpio/src/family/h7
    ${STM32_PLATFORM_DIR}/module_adapters/include
    ${STM32_PLATFORM_DIR}/tim/priv_include
)
target_include_directories(stm32_tim_driver_tests SYSTEM PRIVATE third_party/doctest)
target_link_libraries(stm32_tim_driver_tests PRIVATE drivelink_stm32_tim_math drivelink_pin_drive)
drivelink_warnings(stm32_tim_driver_tests)
add_test(NAME stm32_tim_driver_tests COMMAND stm32_tim_driver_tests)

# The H723 register model's own cases: every hardware rule broken and kept.
add_executable(stm32_h7_rules_tests
    tests/test_stm32_h7_rules.cpp
    tests/stm32_h7_model/model.cpp
    tests/stm32_model/units.cpp
)
target_include_directories(stm32_h7_rules_tests PRIVATE tests tests/stm32_h7_model)
target_include_directories(stm32_h7_rules_tests SYSTEM PRIVATE third_party/doctest)
target_compile_features(stm32_h7_rules_tests PRIVATE cxx_std_20)
drivelink_warnings(stm32_h7_rules_tests)
add_test(NAME stm32_h7_rules_tests COMMAND stm32_h7_rules_tests)

# The same GPIO helper and TIM driver on the F4 register layout: ST's
# stm32f411xe.h structs in host memory (tests/stm32_f4_shim, with a host
# core_cm4.h), the F4 port clock file and a test unit table with F4 RCC bits.
set(STM32_F4_VENDOR_INCLUDE ${CMAKE_CURRENT_LIST_DIR}/../../../vendor/cmsis_device_f4/Include)
add_executable(stm32_f4_tim_driver_tests
    tests/test_stm32_f4_tim_driver.cpp
    tests/stm32_f4_model/model.cpp
    tests/stm32_model/units.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/gpio.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/family/f4/compensation.cpp
    ${STM32_PLATFORM_DIR}/tim/src/timer.cpp
)
target_include_directories(stm32_f4_tim_driver_tests PRIVATE
    tests/stm32_f4_model
    tests/stm32_f4_shim
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/gpio/src/family/f4
    ${STM32_PLATFORM_DIR}/tim/priv_include
)
target_include_directories(stm32_f4_tim_driver_tests SYSTEM PRIVATE third_party/doctest ${STM32_F4_VENDOR_INCLUDE})
target_compile_definitions(stm32_f4_tim_driver_tests PRIVATE STM32F411xE)
target_link_libraries(stm32_f4_tim_driver_tests PRIVATE drivelink_stm32_tim_math)
drivelink_warnings(stm32_f4_tim_driver_tests)
add_test(NAME stm32_f4_tim_driver_tests COMMAND stm32_f4_tim_driver_tests)

# The F411 register model's own cases: every hardware rule broken and kept.
add_executable(stm32_f4_rules_tests
    tests/test_stm32_f4_rules.cpp
    tests/stm32_f4_model/model.cpp
    tests/stm32_model/units.cpp
)
target_include_directories(stm32_f4_rules_tests PRIVATE tests tests/stm32_f4_model tests/stm32_f4_shim)
target_include_directories(stm32_f4_rules_tests SYSTEM PRIVATE third_party/doctest ${STM32_F4_VENDOR_INCLUDE})
target_compile_definitions(stm32_f4_rules_tests PRIVATE STM32F411xE)
target_compile_features(stm32_f4_rules_tests PRIVATE cxx_std_20)
drivelink_warnings(stm32_f4_rules_tests)
add_test(NAME stm32_f4_rules_tests COMMAND stm32_f4_rules_tests)

# The F411 unit table against the hwcaps stm32f411ceux pins.
add_executable(stm32_f411_tim_units_tests
    tests/test_stm32_f411_tim_units.cpp
    ${STM32_PLATFORM_DIR}/tim/src/tim_units_f411.cpp
    ${STM32_PLATFORM_DIR}/tim/src/timer.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/gpio.cpp
)
target_include_directories(stm32_f411_tim_units_tests PRIVATE
    tests/stm32_f4_shim
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/gpio/src/family/f4
    ${STM32_PLATFORM_DIR}/tim/priv_include
)
target_include_directories(stm32_f411_tim_units_tests SYSTEM PRIVATE third_party/doctest ${STM32_F4_VENDOR_INCLUDE})
target_compile_definitions(stm32_f411_tim_units_tests PRIVATE STM32F411xE)
target_link_libraries(stm32_f411_tim_units_tests PRIVATE drivelink_stm32_tim_math drivelink::hwcaps)
drivelink_warnings(stm32_f411_tim_units_tests)
add_test(NAME stm32_f411_tim_units_tests COMMAND stm32_f411_tim_units_tests)

# The STM32 SPI v1 slave (the F411 aux's SPI2, aux_controller/D-15) and the GPIO helper on
# the F4 register layout, with a test unit in host memory.
add_executable(stm32_f4_spi_slave_tests
    tests/test_stm32_f4_spi_slave.cpp
    tests/stm32_f4_model/model.cpp
    tests/stm32_model/units.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/gpio.cpp
    ${STM32_PLATFORM_DIR}/spi_v1_slave/src/slave.cpp
)
target_include_directories(stm32_f4_spi_slave_tests PRIVATE
    tests/stm32_f4_model
    tests/stm32_f4_shim
    ${STM32_PLATFORM_DIR}/spi_v1_slave/include
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/gpio/src/family/f4
)
target_include_directories(stm32_f4_spi_slave_tests SYSTEM PRIVATE third_party/doctest ${STM32_F4_VENDOR_INCLUDE})
target_compile_definitions(stm32_f4_spi_slave_tests PRIVATE STM32F411xE)
target_link_libraries(stm32_f4_spi_slave_tests PRIVATE drivelink_stm32_slave_buffers)
drivelink_warnings(stm32_f4_spi_slave_tests)
add_test(NAME stm32_f4_spi_slave_tests COMMAND stm32_f4_spi_slave_tests)

# The STM32 I2C v1 target (the F411 aux's I2C2, aux_controller/D-18, aux_controller/D-19) on a register
# model of its own (tests/stm32_i2c_v1_shim, first on the include path in
# place of the driver's regs/ layout) and the GPIO helper on the F4 layout.
add_executable(stm32_f4_i2c_slave_tests
    tests/test_stm32_f4_i2c_slave.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/gpio.cpp
    ${STM32_PLATFORM_DIR}/i2c_v1_slave/src/slave.cpp
)
target_include_directories(stm32_f4_i2c_slave_tests PRIVATE
    tests/stm32_i2c_v1_shim
    tests/stm32_f4_shim
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/gpio/src/family/f4
    ${STM32_PLATFORM_DIR}/i2c_v1_slave/include
    ${STM32_PLATFORM_DIR}/i2c_v1_slave/priv_include
)
target_include_directories(stm32_f4_i2c_slave_tests SYSTEM PRIVATE third_party/doctest ${STM32_F4_VENDOR_INCLUDE})
target_compile_definitions(stm32_f4_i2c_slave_tests PRIVATE STM32F411xE)
target_link_libraries(stm32_f4_i2c_slave_tests PRIVATE drivelink_stm32_slave_buffers)
drivelink_warnings(stm32_f4_i2c_slave_tests)
add_test(NAME stm32_f4_i2c_slave_tests COMMAND stm32_f4_i2c_slave_tests)

# The STM32 I2C v2 master on its own register and bus model (M11).
add_executable(stm32_i2c_driver_tests
    tests/test_stm32_i2c_driver.cpp
    tests/stm32_h7_model/model.cpp
    tests/stm32_model/units.cpp
    ${STM32_PLATFORM_DIR}/i2c_v2/src/master.cpp
)
target_include_directories(stm32_i2c_driver_tests PRIVATE
    tests/stm32_h7_model
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/i2c_v2/include
    ${STM32_PLATFORM_DIR}/i2c_v2/priv_include
)
target_include_directories(stm32_i2c_driver_tests SYSTEM PRIVATE third_party/doctest)
target_compile_features(stm32_i2c_driver_tests PRIVATE cxx_std_20)
drivelink_warnings(stm32_i2c_driver_tests)
add_test(NAME stm32_i2c_driver_tests COMMAND stm32_i2c_driver_tests)

# The STM32 SPI DMA master and the GPIO helper on their register model (M11).
add_executable(stm32_spi_driver_tests
    tests/test_stm32_spi_driver.cpp
    tests/stm32_h7_model/model.cpp
    tests/stm32_model/units.cpp
    tests/test_stm32_unit_table.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/gpio.cpp
    ${STM32_PLATFORM_DIR}/spi_h7/src/master.cpp
)
target_include_directories(stm32_spi_driver_tests PRIVATE
    tests/stm32_h7_model
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/gpio/src/family/h7
    ${STM32_PLATFORM_DIR}/spi_h7/priv_include
)
target_include_directories(stm32_spi_driver_tests SYSTEM PRIVATE third_party/doctest)
target_link_libraries(stm32_spi_driver_tests PRIVATE drivelink_stm32_spi_math)
drivelink_warnings(stm32_spi_driver_tests)
add_test(NAME stm32_spi_driver_tests COMMAND stm32_spi_driver_tests)

# The STM32's bus_master and module adapters with the drivers below them, on the
# H723 register model and the real pin table.
add_executable(stm32_joining_tests
    tests/test_stm32_joining.cpp
    tests/stm32_h7_model/model.cpp
    tests/stm32_model/units.cpp
    ${STM32_PLATFORM_DIR}/bus_master/src/gpio.cpp
    ${STM32_PLATFORM_DIR}/bus_master/src/i2c.cpp
    ${STM32_PLATFORM_DIR}/bus_master/src/spi.cpp
    ${STM32_PLATFORM_DIR}/gpio/src/gpio.cpp
    ${STM32_PLATFORM_DIR}/i2c_v2/src/master.cpp
    ${STM32_PLATFORM_DIR}/module_adapters/src/motor_hw_stm32.cpp
    ${STM32_PLATFORM_DIR}/module_adapters/src/pins.cpp
    ${STM32_PLATFORM_DIR}/module_adapters/src/reset_line_stm32.cpp
    ${STM32_PLATFORM_DIR}/module_adapters/src/servo_hw_stm32.cpp
    ${STM32_PLATFORM_DIR}/spi_h7/src/master.cpp
    ${STM32_PLATFORM_DIR}/tim/src/timer.cpp
)
target_include_directories(stm32_joining_tests PRIVATE
    tests/stm32_h7_model
    ${COMPONENTS_DIR}/bus_master/include
    ${COMPONENTS_DIR}/core_os/include
    ${COMPONENTS_DIR}/mod_aux_link/include
    ${COMPONENTS_DIR}/mod_motor/include
    ${COMPONENTS_DIR}/mod_servo/include
    ${COMPONENTS_DIR}/os_base/include
    ${STM32_PLATFORM_DIR}/boot/include
    ${STM32_PLATFORM_DIR}/bus_master/src
    ${STM32_PLATFORM_DIR}/cortex_m7/include
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/gpio/src/family/h7
    ${STM32_PLATFORM_DIR}/i2c_v2/priv_include
    ${STM32_PLATFORM_DIR}/module_adapters/include
    ${STM32_PLATFORM_DIR}/spi_h7/priv_include
    ${STM32_PLATFORM_DIR}/tim/priv_include
)
target_include_directories(stm32_joining_tests SYSTEM PRIVATE third_party/doctest)
target_link_libraries(stm32_joining_tests PRIVATE
    drivelink_stm32_i2c_timing drivelink_stm32_spi_math drivelink_stm32_tim_math drivelink::hwcaps drivelink::protocol)
drivelink_warnings(stm32_joining_tests)
add_test(NAME stm32_joining_tests COMMAND stm32_joining_tests)

# The STM32 USART byte driver on its register and line model (M14).
add_executable(stm32_usart_driver_tests
    tests/test_stm32_usart_driver.cpp
    tests/stm32_h7_model/model.cpp
    tests/stm32_model/units.cpp
    ${STM32_PLATFORM_DIR}/usart/src/usart.cpp
)
target_include_directories(stm32_usart_driver_tests PRIVATE
    tests/stm32_h7_model
    ${STM32_PLATFORM_DIR}/gpio/include
    ${STM32_PLATFORM_DIR}/usart/priv_include
)
target_include_directories(stm32_usart_driver_tests SYSTEM PRIVATE third_party/doctest)
target_link_libraries(stm32_usart_driver_tests PRIVATE drivelink_stm32_usart_math)
drivelink_warnings(stm32_usart_driver_tests)
add_test(NAME stm32_usart_driver_tests COMMAND stm32_usart_driver_tests)

# The device's diagnostics backend (diag's shared FreeRTOS code) on the native Link, over the FreeRTOS
# names of rtos_util's native backend. A program of its own: native_tests records diagnostics instead.
add_executable(diag_reporter_tests
    tests/test_main.cpp
    tests/test_diag_reporter.cpp
    tests/test_diag_restart.cpp
    tests/test_native_freertos.cpp
    diag_platform/diag_platform_native.cpp
)
target_link_libraries(diag_reporter_tests PRIVATE drivelink_diag_device drivelink_core drivelink_link)
target_include_directories(drivelink_diag_device PRIVATE diag_platform)
target_include_directories(diag_reporter_tests PRIVATE
    core_link_platform
    diag_platform
    tests
    ${COMPONENTS_DIR}/diag/priv_include
    ${COMPONENTS_DIR}/diag/backend/freertos/src)
target_include_directories(diag_reporter_tests SYSTEM PRIVATE third_party/doctest)
target_link_options(diag_reporter_tests PRIVATE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)
drivelink_warnings(diag_reporter_tests)
add_test(NAME diag_reporter_tests COMMAND diag_reporter_tests)
set_tests_properties(diag_reporter_tests PROPERTIES TIMEOUT 120)

# The `kv` region with a confirmed UART link for the emulated H723 (tools/renode_h723.py): a program that writes
# it to a file, and its test. Both have the firmware's littlefs store as their KvStore, so neither links the
# in-memory one.
add_executable(h723_kv_seed h723_kv_seed/kv_region.cpp h723_kv_seed/main.cpp)
add_executable(h723_kv_seed_tests h723_kv_seed/kv_region.cpp tests/test_main.cpp tests/test_h723_kv_seed.cpp)
target_include_directories(h723_kv_seed_tests PRIVATE h723_kv_seed)
target_include_directories(h723_kv_seed_tests SYSTEM PRIVATE third_party/doctest)
foreach(seed_target h723_kv_seed h723_kv_seed_tests)
    target_link_libraries(${seed_target} PRIVATE drivelink_lfs_kv drivelink_core drivelink_diag_recording drivelink::hwcaps)
    target_link_options(${seed_target} PRIVATE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)
    drivelink_warnings(${seed_target})
endforeach()
add_test(NAME h723_kv_seed_tests COMMAND h723_kv_seed_tests)
