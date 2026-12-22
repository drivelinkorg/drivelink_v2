cmake_minimum_required(VERSION 3.20)

# Native tests of the aux firmware common code (the `aux-native` check):
# C++20 without extensions, as the aux targets build it, and warnings as
# errors.
#
#   cmake -S aux_controller/test/native -B aux_controller/test/native/build -G Ninja
#   cmake --build aux_controller/test/native/build
#   ctest --test-dir aux_controller/test/native/build --output-on-failure

# protocol/ and hwcaps/ take their version from here (a sibling include is not seen).
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkVersion.cmake)
project(drivelink_aux_native_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(REPO_DIR ${CMAKE_CURRENT_LIST_DIR}/../../..)

add_subdirectory(${REPO_DIR}/protocol ${CMAKE_CURRENT_BINARY_DIR}/protocol)
target_compile_options(drivelink_protocol PRIVATE -Werror)
# hwcaps builds here under strict C++20 too (no extensions, warnings as errors).
add_subdirectory(${REPO_DIR}/hwcaps ${CMAKE_CURRENT_BINARY_DIR}/hwcaps)
target_compile_options(drivelink_hwcaps PRIVATE -Werror -pedantic-errors)
add_subdirectory(${REPO_DIR}/aux_controller/common ${CMAKE_CURRENT_BINARY_DIR}/common)
target_compile_options(drivelink_aux_common PRIVATE -Werror)
add_subdirectory(${REPO_DIR}/aux_controller/runtime ${CMAKE_CURRENT_BINARY_DIR}/runtime)
target_compile_options(drivelink_aux_runtime PRIVATE -Werror)
add_subdirectory(${REPO_DIR}/firmware/components/fw_update ${CMAKE_CURRENT_BINARY_DIR}/fw_update)
add_subdirectory(${REPO_DIR}/aux_controller/bootloader ${CMAKE_CURRENT_BINARY_DIR}/bootloader)
target_compile_options(drivelink_aux_bootloader PRIVATE -Werror)
add_subdirectory(${REPO_DIR}/aux_controller/test/support ${CMAKE_CURRENT_BINARY_DIR}/support)
target_compile_options(drivelink_aux_test_support PRIVATE -Werror)
target_compile_options(drivelink_aux_seam_fakes PRIVATE -Werror)

add_executable(aux_native_tests
    # The STM32 TIM driver's pure math: the F411 board limits are checked
    # against it.
    ${REPO_DIR}/firmware/platforms/stm32/tim/src/tim_math.cpp
    # The vector table check the F411 bootloader hands its updater.
    ${REPO_DIR}/firmware/platforms/stm32/boot/src/app_vector.cpp
    tests/test_main.cpp
    tests/test_board.cpp
    tests/test_configure_check.cpp
    tests/test_watchdog.cpp
    tests/test_channel_bank.cpp
    tests/test_link_slave.cpp
    tests/test_conformance.cpp
    tests/test_identity.cpp
    tests/test_control_timer.cpp
    tests/test_exchange_start.cpp
    tests/test_hal_math.cpp
    tests/test_runtime_stats.cpp
    tests/test_runtime_schedule.cpp
    tests/test_runtime_handover.cpp
    tests/test_seam_hal.cpp
    tests/test_s3_target.cpp
    tests/test_f411_target.cpp
    tests/test_bootloader.cpp
)
# The S3 target's pure headers and board files, checked against the hwcaps
# boards (DriveLink's S3 devkit and the generated aux devkits).
target_include_directories(aux_native_tests PRIVATE
    tests
    ${REPO_DIR}/firmware/test/native/third_party/doctest
    ${REPO_DIR}/aux_controller/targets/esp32s3/include
    ${REPO_DIR}/aux_controller/targets/esp32s3
    # The F411 target's pure headers (clock plan, DFU serial, board type)
    # and board files.
    ${REPO_DIR}/aux_controller/targets/stm32f411/include
    ${REPO_DIR}/aux_controller/targets/stm32f411
    ${REPO_DIR}/firmware/platforms/stm32/boot/include
    ${REPO_DIR}/firmware/platforms/stm32/tim/include
)
target_link_libraries(aux_native_tests PRIVATE drivelink::aux_test_support drivelink::aux_seam_fakes drivelink::aux_runtime drivelink::hwcaps
    drivelink::aux_bootloader)
target_compile_options(aux_native_tests PRIVATE -Wall -Wextra -Werror)

enable_testing()
add_test(NAME aux_native_tests COMMAND aux_native_tests)
