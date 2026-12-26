cmake_minimum_required(VERSION 3.20)

get_filename_component(DRIVELINK_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
include(${DRIVELINK_ROOT}/cmake/DriveLinkVersion.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../cmake/DriveLinkWarnings.cmake)

set(PICO_BOARD pico2 CACHE STRING "" FORCE)
set(PICO_PLATFORM rp2350-arm-s CACHE STRING "" FORCE)
set(PICO_NO_PICOTOOL 1 CACHE BOOL "" FORCE)

if(NOT DEFINED PICO_SDK_PATH AND DEFINED ENV{PICO_SDK_PATH})
    set(PICO_SDK_PATH "$ENV{PICO_SDK_PATH}")
endif()
if(NOT DEFINED PICO_SDK_PATH)
    message(FATAL_ERROR "PICO_SDK_PATH must be set (run setup_windows.py pico or setup_linux.sh arm)")
endif()
include(${PICO_SDK_PATH}/pico_sdk_init.cmake)

project(drivelink_fixture
    VERSION ${DRIVELINK_VERSION}
    DESCRIPTION "DriveLink RP2350 HIL fixture firmware"
    LANGUAGES C CXX ASM
)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

pico_sdk_init()

add_subdirectory(common)

# Build TinyUSB from vendor/tinyusb untouched in its own static library so
# third-party warnings stay isolated from the first-party targets.
set(_tinyusb "${DRIVELINK_ROOT}/vendor/tinyusb/src")
add_library(fixture_tinyusb STATIC
    "${_tinyusb}/tusb.c"
    "${_tinyusb}/common/tusb_fifo.c"
    "${_tinyusb}/device/usbd.c"
    "${_tinyusb}/class/cdc/cdc_device.c"
    "${_tinyusb}/portable/raspberrypi/rp2040/dcd_rp2040.c"
    "${_tinyusb}/portable/raspberrypi/rp2040/rp2040_usb.c"
)
target_include_directories(fixture_tinyusb SYSTEM PUBLIC
    "${_tinyusb}"
    "${CMAKE_CURRENT_LIST_DIR}/src"
)
target_compile_definitions(fixture_tinyusb PUBLIC
    CFG_TUSB_MCU=OPT_MCU_RP2040
    CFG_TUSB_OS=OPT_OS_NONE
    PICO_RP2040_USB_DEVICE_UFRAME_FIX=1
)
target_compile_options(fixture_tinyusb PRIVATE -w)
target_link_libraries(fixture_tinyusb PUBLIC
    pico_base_headers
    pico_sync
    hardware_irq
    hardware_resets
    hardware_structs
    hardware_timer
)
if(TARGET pico_fix_rp2040_usb_device_enumeration)
    target_link_libraries(fixture_tinyusb PUBLIC pico_fix_rp2040_usb_device_enumeration)
endif()

add_executable(drivelink_fixture
    src/capture_hw.cpp
    src/gpio_hw.cpp
    src/main.cpp
    src/quad_hw.cpp
    src/reset_lines.cpp
    src/self_qual_hw.cpp
    src/usb_descriptors.cpp
)

pico_generate_pio_header(drivelink_fixture ${CMAKE_CURRENT_LIST_DIR}/pio/capture.pio)
pico_generate_pio_header(drivelink_fixture ${CMAKE_CURRENT_LIST_DIR}/pio/quad_out.pio)

target_include_directories(drivelink_fixture PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src
)
target_compile_definitions(drivelink_fixture PRIVATE
    DRIVELINK_FIXTURE_VERSION_FULL="${DRIVELINK_VERSION_FULL}"
    PICO_STACK_SIZE=0x1000
)
drivelink_warnings(drivelink_fixture)
# The Pico SDK's C files, which its interface libraries add to this target.
target_compile_options(drivelink_fixture PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra;-Werror>")

target_link_libraries(drivelink_fixture PRIVATE
    drivelink::fixture_common
    fixture_tinyusb
    pico_stdlib
    hardware_clocks
    hardware_dma
    hardware_gpio
    hardware_irq
    hardware_pio
    hardware_pwm
    pico_bootrom
    pico_unique_id
)
# For tools/size_trend.py, as the STM32 targets have it.
target_link_options(drivelink_fixture PRIVATE
    "-Wl,-Map=$<TARGET_FILE_DIR:drivelink_fixture>/drivelink_fixture.map")

# Emit .bin via objcopy and .uf2 via tools/bin2uf2.py (PICO_NO_PICOTOOL=1).
find_program(ARM_OBJCOPY arm-none-eabi-objcopy REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/drivelink_fixture.bin
           ${CMAKE_CURRENT_BINARY_DIR}/drivelink_fixture.uf2
    DEPENDS drivelink_fixture ${DRIVELINK_ROOT}/tools/bin2uf2.py
    COMMAND ${ARM_OBJCOPY} -O binary $<TARGET_FILE:drivelink_fixture>
        ${CMAKE_CURRENT_BINARY_DIR}/drivelink_fixture.bin
    COMMAND ${Python3_EXECUTABLE} ${DRIVELINK_ROOT}/tools/bin2uf2.py
        --input ${CMAKE_CURRENT_BINARY_DIR}/drivelink_fixture.bin
        --output ${CMAKE_CURRENT_BINARY_DIR}/drivelink_fixture.uf2
        --require-rp2350-image-def
    COMMENT "Generating drivelink_fixture.bin and RP2350 UF2 image"
    VERBATIM
)
add_custom_target(drivelink_fixture_uf2 ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/drivelink_fixture.uf2)
