cmake_minimum_required(VERSION 3.20)

# The aux controller's STM32F411 skeleton (WeAct Black Pill): one app at the
# start of flash, flashed over ROM USB DFU (tools/bench_fw.py f411), on the
# shared STM32 platform (firmware/platforms/stm32/, README "Families").

get_filename_component(DRIVELINK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include(${DRIVELINK_ROOT}/cmake/DriveLinkVersion.cmake)

project(drivelink_stm32f411
    VERSION ${DRIVELINK_VERSION}
    DESCRIPTION "DriveLink aux controller firmware for STM32F411"
    LANGUAGES C CXX ASM
)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    add_compile_options(-Os -g3)
endif()

include("${DRIVELINK_ROOT}/firmware/platforms/stm32/cmake/drivelink_stm32.cmake")
set(DRIVELINK_STM32_FAMILY f4)
drivelink_stm32_cpu_options(${DRIVELINK_STM32_FAMILY})

# The memory map (memory_map.json): one app region at the start of flash,
# SRAM1 and the main stack.
set(_mm_json_path "${CMAKE_CURRENT_SOURCE_DIR}/memory_map.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_mm_json_path}")
file(READ "${_mm_json_path}" _mm_json)
string(JSON MM_FLASH_APP_ORIGIN GET "${_mm_json}" "flash" "app" "origin")
string(JSON MM_FLASH_APP_SIZE   GET "${_mm_json}" "flash" "app" "size_bytes")
string(JSON MM_RAM_SRAM_ORIGIN  GET "${_mm_json}" "ram" "sram" "origin")
string(JSON MM_RAM_SRAM_SIZE    GET "${_mm_json}" "ram" "sram" "size_bytes")
string(JSON MM_APP_STACK_BYTES  GET "${_mm_json}" "main_stack" "app_bytes")
string(JSON _sector_count LENGTH "${_mm_json}" "flash_sector_bytes")
set(_sector_total 0)
math(EXPR _last_sector "${_sector_count} - 1")
foreach(_i RANGE ${_last_sector})
    string(JSON _sector GET "${_mm_json}" "flash_sector_bytes" ${_i})
    math(EXPR _sector_total "${_sector_total} + ${_sector}")
endforeach()

# STM32F411xE: 512 KB of flash at 0x08000000 in sectors 4 x 16, 64, 3 x 128 KB;
# 128 KB of SRAM1 at 0x20000000 (RM0383 memory map, embedded flash).
math(EXPR _app_origin "${MM_FLASH_APP_ORIGIN} + 0")
math(EXPR _sram_origin "${MM_RAM_SRAM_ORIGIN} + 0")
if(NOT _app_origin EQUAL 134217728 OR NOT MM_FLASH_APP_SIZE EQUAL _sector_total OR
   NOT _sector_total EQUAL 524288)
    message(FATAL_ERROR "The F411 app must fill the 512 KB flash from 0x08000000 (ROM DFU writes it there)")
endif()
if(NOT _sram_origin EQUAL 536870912 OR NOT MM_RAM_SRAM_SIZE EQUAL 131072)
    message(FATAL_ERROR "Expected the F411's 128 KB SRAM1 at 0x20000000")
endif()
math(EXPR _stack_mod "${MM_APP_STACK_BYTES} % 8")
if(NOT _stack_mod EQUAL 0 OR MM_APP_STACK_BYTES LESS 1024 OR NOT MM_APP_STACK_BYTES LESS MM_RAM_SRAM_SIZE)
    message(FATAL_ERROR "The main stack must be 8-byte aligned, at least 1 KB and smaller than SRAM")
endif()

set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(_gen_ld "${_gen_dir}/stm32f411_memory.ld")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/linker/stm32f411_memory.ld.in" "${_gen_ld}" @ONLY)

drivelink_stm32_cmsis_library(drivelink_stm32_cmsis
    FAMILY ${DRIVELINK_STM32_FAMILY}
    PART STM32F411xE
    HSE_VALUE 25000000U
    INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/config"
)

set(DRIVELINK_F411_BENCH_STARTUP "off" CACHE STRING "Select a bare-board test image")
set_property(CACHE DRIVELINK_F411_BENCH_STARTUP PROPERTY STRINGS off hang)
if(NOT DRIVELINK_F411_BENCH_STARTUP MATCHES "^(off|hang)$")
    message(FATAL_ERROR "DRIVELINK_F411_BENCH_STARTUP has an unsupported mode")
endif()
# The aux link the image runs (D-20): SPI2, or I2C2 at 400 or 100 kHz, which
# must match DriveLink's bus.i2c clock_hz. Each I2C image builds in its own
# folder (build/i2c, build/i2c-100khz); the normal build stays the SPI image.
set(DRIVELINK_F411_LINK "spi" CACHE STRING "The aux link the image runs: spi, i2c (400 kHz) or i2c_100khz")
set_property(CACHE DRIVELINK_F411_LINK PROPERTY STRINGS spi i2c i2c_100khz)
if(DRIVELINK_F411_LINK STREQUAL "spi")
    set(_f411_link_image 0)
    set(_f411_transport_src src/spi_transport.cpp)
elseif(DRIVELINK_F411_LINK STREQUAL "i2c")
    set(_f411_link_image 1)
    set(_f411_transport_src src/i2c_transport.cpp)
elseif(DRIVELINK_F411_LINK STREQUAL "i2c_100khz")
    set(_f411_link_image 2)
    set(_f411_transport_src src/i2c_transport.cpp)
else()
    message(FATAL_ERROR "DRIVELINK_F411_LINK has an unsupported link")
endif()
if(NOT DRIVELINK_F411_BENCH_STARTUP STREQUAL "off" AND NOT DRIVELINK_F411_LINK STREQUAL "spi")
    message(FATAL_ERROR "The ${DRIVELINK_F411_BENCH_STARTUP} image starts no link: build it with DRIVELINK_F411_LINK=spi")
endif()
# The name tools/bench_fw.py checks in the image's stamp: the bench startup
# mode for the SPI images (as in 9a-9c), the link for the I2C ones.
if(DRIVELINK_F411_LINK STREQUAL "spi")
    set(_f411_image_name "${DRIVELINK_F411_BENCH_STARTUP}")
else()
    set(_f411_image_name "${DRIVELINK_F411_LINK}")
endif()
get_filename_component(_f411_bin_real "${CMAKE_BINARY_DIR}" REALPATH)
get_filename_component(_f411_normal_real "${CMAKE_CURRENT_SOURCE_DIR}/build" REALPATH)
if(_f411_bin_real STREQUAL _f411_normal_real AND NOT DRIVELINK_F411_BENCH_STARTUP STREQUAL "off")
    message(FATAL_ERROR
        "Normal build directory cannot be configured with DRIVELINK_F411_BENCH_STARTUP=${DRIVELINK_F411_BENCH_STARTUP}; use a separate build directory")
endif()
if(_f411_bin_real STREQUAL _f411_normal_real AND NOT DRIVELINK_F411_LINK STREQUAL "spi")
    message(FATAL_ERROR
        "Normal build directory cannot be configured with DRIVELINK_F411_LINK=${DRIVELINK_F411_LINK}; use a separate build directory")
endif()

set(_platform "${DRIVELINK_ROOT}/firmware/platforms/stm32")
set(_components "${DRIVELINK_ROOT}/firmware/components")

# Vendored CMSIS system_stm32f4xx.c (SystemInit: FPU access and VTOR at the
# flash, which ROM DFU's Go needs; SystemCoreClock) and the LL RCC query.
add_library(stm32f411_sys STATIC
    "${DRIVELINK_ROOT}/vendor/cmsis_device_f4/Source/Templates/system_stm32f4xx.c"
)
target_compile_definitions(stm32f411_sys PRIVATE USER_VECT_TAB_ADDRESS)
target_link_libraries(stm32f411_sys PUBLIC drivelink_stm32_cmsis)
add_library(stm32f411_ll STATIC "${DRIVELINK_ROOT}/vendor/stm32f4xx_hal_driver/Src/stm32f4xx_ll_rcc.c")
target_link_libraries(stm32f411_ll PUBLIC drivelink_stm32_cmsis)

drivelink_stm32_freertos_library(stm32f411_freertos CMSIS drivelink_stm32_cmsis)

add_subdirectory("${DRIVELINK_ROOT}/hwcaps" "${CMAKE_CURRENT_BINARY_DIR}/hwcaps" EXCLUDE_FROM_ALL)
set_target_properties(drivelink_hwcaps PROPERTIES POSITION_INDEPENDENT_CODE OFF)
add_subdirectory("${DRIVELINK_ROOT}/protocol" "${CMAKE_CURRENT_BINARY_DIR}/protocol" EXCLUDE_FROM_ALL)
set_target_properties(drivelink_protocol PROPERTIES POSITION_INDEPENDENT_CODE OFF)
add_subdirectory("${_platform}/boot" "${CMAKE_CURRENT_BINARY_DIR}/stm32_boot")
drivelink_stm32_rtos_util_library(FAMILY ${DRIVELINK_STM32_FAMILY} FREERTOS stm32f411_freertos)
add_subdirectory("${_components}/link" "${CMAKE_CURRENT_BINARY_DIR}/link")
target_compile_options(drivelink_link PRIVATE -Wall -Wextra -Werror)
add_subdirectory("${_platform}/gpio" "${CMAKE_CURRENT_BINARY_DIR}/stm32_gpio")
add_subdirectory("${_platform}/iwdg" "${CMAKE_CURRENT_BINARY_DIR}/stm32_iwdg")
drivelink_stm32_tinyusb_library(stm32f411_tinyusb FREERTOS stm32f411_freertos)
set(DRIVELINK_STM32_USB_TINYUSB stm32f411_tinyusb)
add_subdirectory("${_platform}/usb" "${CMAKE_CURRENT_BINARY_DIR}/stm32_usb")

# The pin types' STM32 backends on the F411's TIM unit table: not linked by
# the skeleton yet, built so the F4 keeps compiling them (the aux-f411 check).
# The F411 keeps TIM5 for the system clock (stm32_core_os::startClock), as the
# H723 does; the app that links them reserves it with stm32_tim::reserve(5).
set(DRIVELINK_STM32_TIM_UNITS "${_platform}/tim/src/tim_units_f411.cpp")
add_subdirectory("${_platform}/tim" "${CMAKE_CURRENT_BINARY_DIR}/stm32_tim")
# The F4 flash driver and the shared Cortex-M library (D-30), which the
# bootloader images link.
add_subdirectory("${_components}/fw_update" "${CMAKE_CURRENT_BINARY_DIR}/fw_update")
add_subdirectory("${_platform}/flash" "${CMAKE_CURRENT_BINARY_DIR}/stm32_flash")
add_subdirectory("${_platform}/cortex_m" "${CMAKE_CURRENT_BINARY_DIR}/stm32_cm")
add_library(drivelink_core_os INTERFACE)
target_include_directories(drivelink_core_os INTERFACE "${_components}/core_os/include")
target_link_libraries(drivelink_core_os INTERFACE drivelink::protocol)
add_subdirectory("${_platform}/module_adapters" "${CMAKE_CURRENT_BINARY_DIR}/stm32_module_adapters")

# The aux link: aux_common (pure) and the runtime's pure parts, tasks and
# STM32 adapters (runtime/stm32/).
add_subdirectory("${DRIVELINK_ROOT}/aux_controller/common" "${CMAKE_CURRENT_BINARY_DIR}/aux_common")
target_compile_options(drivelink_aux_common PRIVATE -Werror)
target_compile_options(drivelink_motor_control PRIVATE -Wall -Wextra -Werror)
set(DRIVELINK_STM32_SPI_SLAVE_UNITS "${_platform}/spi_v1_slave/src/units_f411.cpp")
add_subdirectory("${_platform}/spi_v1_slave" "${CMAKE_CURRENT_BINARY_DIR}/stm32_spi_slave")
set(DRIVELINK_STM32_I2C_SLAVE_UNITS "${_platform}/i2c_v1_slave/src/units_f411.cpp")
add_subdirectory("${_platform}/i2c_v1_slave" "${CMAKE_CURRENT_BINARY_DIR}/stm32_i2c_slave")
set(DRIVELINK_AUX_RUNTIME_PLATFORM stm32)
add_subdirectory("${DRIVELINK_ROOT}/aux_controller/runtime" "${CMAKE_CURRENT_BINARY_DIR}/aux_runtime")
target_compile_options(drivelink_aux_runtime PRIVATE -Werror)

add_executable(drivelink_f411_app
    src/startup.s
    src/main.cpp
    src/clocks.cpp
    src/device_identity.cpp
    src/faults.cpp
    src/f411_board_io.cpp
    src/session_noise.cpp
    ${_f411_transport_src}
    "${_platform}/core_os/src/memory.cpp"
    "${_platform}/core_os/src/syscalls.cpp"
)
target_include_directories(drivelink_f411_app PRIVATE src include .)
target_compile_options(drivelink_f411_app PRIVATE -Wall -Wextra -Werror)
target_link_libraries(drivelink_f411_app PRIVATE
    drivelink_aux_runtime_stm32
    drivelink_aux_runtime
    drivelink_aux_common
    drivelink_stm32_spi_slave
    drivelink_stm32_i2c_slave
    drivelink_stm32_module_adapters
    drivelink_stm32_tim
    drivelink_core_os
    drivelink_stm32_boot
    drivelink_stm32_usb_cdc
    drivelink_stm32_usb
    drivelink_stm32_gpio
    drivelink_stm32_iwdg
    drivelink_link
    drivelink_rtos_util
    drivelink_stm32_cmsis
    stm32f411_sys
    stm32f411_ll
    stm32f411_freertos
    stm32f411_tinyusb
)
# Only the file that reads the version gets it (it names the commit).
set_source_files_properties(src/device_identity.cpp
    PROPERTIES COMPILE_DEFINITIONS "DRIVELINK_F411_VERSION=\"${DRIVELINK_VERSION_FULL}\"")
target_compile_definitions(drivelink_f411_app PRIVATE DRIVELINK_F411_LINK_IMAGE=${_f411_link_image})
if(DRIVELINK_F411_BENCH_STARTUP STREQUAL "hang")
    target_compile_definitions(drivelink_f411_app PRIVATE DRIVELINK_F411_BENCH_HANG)
endif()
target_link_options(drivelink_f411_app PRIVATE
    -Wl,--wrap=malloc,--wrap=free,--wrap=dcd_event_handler
    -Wl,--build-id=sha1
)
drivelink_stm32_finalize_elf(drivelink_f411_app
    LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/linker/app.ld" LINK_DIR "${_gen_dir}" LINK_DEPENDS "${_gen_ld}")

# Bind the binary to its build mode (bench_fw.py f411 --no-build checks it).
set(_app_stamp_script "${_platform}/cmake/stamp_bench_image.cmake")
set_property(TARGET drivelink_f411_app APPEND PROPERTY LINK_DEPENDS "${_app_stamp_script}")
add_custom_command(TARGET drivelink_f411_app POST_BUILD
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/drivelink_f411_app.bin.mode"
    COMMAND "${CMAKE_COMMAND}"
        "-DIMAGE=$<TARGET_FILE_DIR:drivelink_f411_app>/drivelink_f411_app.bin"
        "-DMODE=${_f411_image_name}"
        -P "${_app_stamp_script}"
    VERBATIM
)
