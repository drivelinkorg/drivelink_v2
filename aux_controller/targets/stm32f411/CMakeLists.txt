cmake_minimum_required(VERSION 3.20)

# The aux controller's STM32F411 (WeAct Black Pill): the aux bootloader of the
# image's bus (boot_spi or boot_i2c, aux_controller/D-29) and the app it starts (aux_controller/D-25),
# flashed over ROM USB DFU (tools/bench_fw.py f411), on the shared STM32
# platform (firmware/platforms/stm32/, README "Families").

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

# The memory map (memory_map.json, aux_controller/D-25): the bootloader, record and app
# flash regions, SRAM below the shared block, the shared block, and the
# main stacks.
set(_mm_json_path "${CMAKE_CURRENT_SOURCE_DIR}/memory_map.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_mm_json_path}")
file(READ "${_mm_json_path}" _mm_json)
foreach(_region boot record app)
    string(TOUPPER "${_region}" _upper)
    foreach(_field origin size_bytes first_sector sectors)
        string(TOUPPER "${_field}" _field_upper)
        string(JSON MM_FLASH_${_upper}_${_field_upper} GET "${_mm_json}" "flash" "${_region}" "${_field}")
    endforeach()
    math(EXPR MM_FLASH_${_upper}_ORIGIN "${MM_FLASH_${_upper}_ORIGIN} + 0" OUTPUT_FORMAT HEXADECIMAL)
endforeach()
foreach(_region sram shared)
    string(TOUPPER "${_region}" _upper)
    string(JSON MM_RAM_${_upper}_ORIGIN GET "${_mm_json}" "ram" "${_region}" "origin")
    string(JSON MM_RAM_${_upper}_SIZE   GET "${_mm_json}" "ram" "${_region}" "size_bytes")
    math(EXPR MM_RAM_${_upper}_ORIGIN "${MM_RAM_${_upper}_ORIGIN} + 0" OUTPUT_FORMAT HEXADECIMAL)
endforeach()
string(JSON MM_APP_STACK_BYTES  GET "${_mm_json}" "main_stack" "app_bytes")
string(JSON MM_BOOT_STACK_BYTES GET "${_mm_json}" "main_stack" "boot_bytes")

# STM32F411xE: 512 KB of flash at 0x08000000 in sectors 4 x 16, 64, 3 x 128 KB;
# 128 KB of SRAM1 at 0x20000000 (RM0383 memory map, embedded flash). The
# three regions are whole sectors, in order, filling the flash; the shared
# block ends SRAM.
string(JSON _sector_count LENGTH "${_mm_json}" "flash_sector_bytes")
set(_expect_origin 134217728)
set(_expect_sector 0)
foreach(_upper BOOT RECORD APP)
    set(_bytes 0)
    math(EXPR _last "${MM_FLASH_${_upper}_FIRST_SECTOR} + ${MM_FLASH_${_upper}_SECTORS} - 1")
    foreach(_i RANGE ${MM_FLASH_${_upper}_FIRST_SECTOR} ${_last})
        string(JSON _sector GET "${_mm_json}" "flash_sector_bytes" ${_i})
        math(EXPR _bytes "${_bytes} + ${_sector}")
    endforeach()
    math(EXPR _origin "${MM_FLASH_${_upper}_ORIGIN} + 0")
    if(NOT _origin EQUAL _expect_origin OR NOT MM_FLASH_${_upper}_FIRST_SECTOR EQUAL _expect_sector OR
       NOT MM_FLASH_${_upper}_SIZE_BYTES EQUAL _bytes)
        message(FATAL_ERROR "memory_map.json: the ${_upper} region must be whole sectors after the one before it")
    endif()
    math(EXPR _expect_origin "${_origin} + ${_bytes}")
    math(EXPR _expect_sector "${MM_FLASH_${_upper}_FIRST_SECTOR} + ${MM_FLASH_${_upper}_SECTORS}")
endforeach()
math(EXPR _sram_origin "${MM_RAM_SRAM_ORIGIN} + 0")
math(EXPR _shared_origin "${MM_RAM_SHARED_ORIGIN} + 0")
math(EXPR _sram_end "${_sram_origin} + ${MM_RAM_SRAM_SIZE}")
math(EXPR _shared_end "${_shared_origin} + ${MM_RAM_SHARED_SIZE}")
if(NOT _expect_origin EQUAL 134742016 OR NOT _expect_sector EQUAL _sector_count)
    message(FATAL_ERROR "memory_map.json: the regions must fill the F411's 512 KB of flash")
endif()
if(NOT _sram_origin EQUAL 536870912 OR NOT _sram_end EQUAL _shared_origin OR NOT _shared_end EQUAL 537001984 OR
   NOT MM_RAM_SHARED_SIZE EQUAL 64)
    message(FATAL_ERROR "memory_map.json: expected SRAM1 at 0x20000000, then the 64-byte shared block ending its 128 KB")
endif()
foreach(_stack ${MM_APP_STACK_BYTES} ${MM_BOOT_STACK_BYTES})
    math(EXPR _stack_mod "${_stack} % 8")
    if(NOT _stack_mod EQUAL 0 OR _stack LESS 1024 OR NOT _stack LESS MM_RAM_SRAM_SIZE)
        message(FATAL_ERROR "A main stack must be 8-byte aligned, at least 1 KB and smaller than SRAM")
    endif()
endforeach()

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
# The aux link the image runs (aux_controller/D-20): SPI2, or I2C2 at 400 or 100 kHz, which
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
# The name tools/bench_fw.py checks in the image's stamp: the bench startup
# mode for the SPI images (as in 9a-9c), the link for the I2C ones, and both
# for a bench image with an I2C bootloader. The hang image starts no link; its
# bus is its bootloader's.
if(DRIVELINK_F411_LINK STREQUAL "spi")
    set(_f411_image_name "${DRIVELINK_F411_BENCH_STARTUP}")
elseif(NOT DRIVELINK_F411_BENCH_STARTUP STREQUAL "off")
    set(_f411_image_name "${DRIVELINK_F411_BENCH_STARTUP}-${DRIVELINK_F411_LINK}")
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

# Vendored CMSIS system_stm32f4xx.c (SystemInit: FPU access, and for the app
# VTOR at its region; SystemCoreClock) and the LL RCC query. The bootloader
# points VTOR at its SRAM table itself (src/boot_startup.s).
math(EXPR _app_vector_offset "${MM_FLASH_APP_ORIGIN} - 0x08000000" OUTPUT_FORMAT HEXADECIMAL)
set(_system_c "${DRIVELINK_ROOT}/vendor/cmsis_device_f4/Source/Templates/system_stm32f4xx.c")
add_library(stm32f411_sys STATIC "${_system_c}")
target_compile_definitions(stm32f411_sys PRIVATE USER_VECT_TAB_ADDRESS VECT_TAB_OFFSET=${_app_vector_offset}U)
target_link_libraries(stm32f411_sys PUBLIC drivelink_stm32_cmsis)
add_library(stm32f411_boot_sys STATIC "${_system_c}")
target_link_libraries(stm32f411_boot_sys PUBLIC drivelink_stm32_cmsis)
add_library(stm32f411_ll STATIC "${DRIVELINK_ROOT}/vendor/stm32f4xx_hal_driver/Src/stm32f4xx_ll_rcc.c")
target_link_libraries(stm32f411_ll PUBLIC drivelink_stm32_cmsis)

drivelink_stm32_freertos_library(stm32f411_freertos CMSIS drivelink_stm32_cmsis)

add_subdirectory("${DRIVELINK_ROOT}/hwcaps" "${CMAKE_CURRENT_BINARY_DIR}/hwcaps" EXCLUDE_FROM_ALL)
set_target_properties(drivelink_hwcaps PROPERTIES POSITION_INDEPENDENT_CODE OFF)
add_subdirectory("${DRIVELINK_ROOT}/protocol" "${CMAKE_CURRENT_BINARY_DIR}/protocol" EXCLUDE_FROM_ALL)
set_target_properties(drivelink_protocol PROPERTIES POSITION_INDEPENDENT_CODE OFF)
add_subdirectory("${_platform}/boot" "${CMAKE_CURRENT_BINARY_DIR}/stm32_boot")
drivelink_stm32_rtos_util_library(FREERTOS stm32f411_freertos)
drivelink_stm32_os_base_library(FAMILY ${DRIVELINK_STM32_FAMILY} FREERTOS stm32f411_freertos)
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
# The F4 flash driver and the shared Cortex-M library (aux_controller/D-30), which the
# bootloader images link.
add_subdirectory("${_components}/fw_update" "${CMAKE_CURRENT_BINARY_DIR}/fw_update")
add_subdirectory("${_platform}/flash" "${CMAKE_CURRENT_BINARY_DIR}/stm32_flash")
add_subdirectory("${_platform}/cortex_m" "${CMAKE_CURRENT_BINARY_DIR}/stm32_cm")
add_library(drivelink_core_os INTERFACE)
target_include_directories(drivelink_core_os INTERFACE "${_components}/core_os/include")
target_link_libraries(drivelink_core_os INTERFACE drivelink::protocol drivelink_os_base)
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
add_subdirectory("${DRIVELINK_ROOT}/aux_controller/bootloader" "${CMAKE_CURRENT_BINARY_DIR}/aux_bootloader")
target_compile_options(drivelink_aux_bootloader PRIVATE -Werror)
set(DRIVELINK_AUX_RUNTIME_PLATFORM stm32)
add_subdirectory("${DRIVELINK_ROOT}/aux_controller/runtime" "${CMAKE_CURRENT_BINARY_DIR}/aux_runtime")
target_compile_options(drivelink_aux_runtime PRIVATE -Werror)

add_executable(drivelink_f411_app
    src/startup.s
    src/main.cpp
    src/app_descriptor.cpp
    src/board_pins.cpp
    src/clocks.cpp
    src/device_identity.cpp
    src/faults.cpp
    src/f411_board_io.cpp
    src/session_noise.cpp
    src/shared_region.cpp
    ${_f411_transport_src}
    "${_platform}/core_os/src/memory.cpp"
    "${_platform}/core_os/src/syscalls.cpp"
)
target_include_directories(drivelink_f411_app PRIVATE src include .)
target_compile_options(drivelink_f411_app PRIVATE -Wall -Wextra -Werror)
target_link_libraries(drivelink_f411_app PRIVATE
    drivelink_aux_bootloader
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
    drivelink_os_base
    drivelink_rtos_util
    drivelink_stm32_cmsis
    stm32f411_sys
    stm32f411_ll
    stm32f411_freertos
    stm32f411_tinyusb
)
# Only the files that read the version get it (it names the commit).
set_source_files_properties(src/device_identity.cpp src/app_descriptor.cpp src/boot_main.cpp
    PROPERTIES COMPILE_DEFINITIONS "DRIVELINK_F411_VERSION=\"${DRIVELINK_VERSION_FULL}\"")
# The app descriptor's image name (aux_controller/D-30): the bench startup or the link.
if(DRIVELINK_F411_BENCH_STARTUP STREQUAL "hang")
    set(_f411_descriptor_name "f411_hang")
else()
    set(_f411_descriptor_name "f411_${DRIVELINK_F411_LINK}")
endif()
target_compile_definitions(drivelink_f411_app PRIVATE DRIVELINK_F411_LINK_IMAGE=${_f411_link_image}
    DRIVELINK_F411_IMAGE_NAME="${_f411_descriptor_name}")
if(DRIVELINK_F411_BENCH_STARTUP STREQUAL "hang")
    target_compile_definitions(drivelink_f411_app PRIVATE DRIVELINK_F411_BENCH_HANG)
endif()
target_link_options(drivelink_f411_app PRIVATE
    -Wl,--wrap=malloc,--wrap=free,--wrap=dcd_event_handler
    -Wl,--build-id=sha1
)
drivelink_stm32_finalize_elf(drivelink_f411_app
    LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/linker/app.ld" LINK_DIR "${_gen_dir}" LINK_DEPENDS "${_gen_ld}")

# Stamp the descriptor (aux_controller/D-30), then bind the binary to its build mode
# (bench_fw.py f411 --no-build checks it).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(_descriptor_stamper "${DRIVELINK_ROOT}/tools/stamp_h723_descriptor.py")
set(_app_stamp_script "${_platform}/cmake/stamp_bench_image.cmake")
set_property(TARGET drivelink_f411_app APPEND PROPERTY LINK_DEPENDS "${_app_stamp_script};${_descriptor_stamper}")
add_custom_command(TARGET drivelink_f411_app POST_BUILD
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/drivelink_f411_app.bin.mode"
    COMMAND "${Python3_EXECUTABLE}" "${_descriptor_stamper}" --mcu stm32f411 --image "${_f411_descriptor_name}"
        "$<TARGET_FILE_DIR:drivelink_f411_app>/drivelink_f411_app.bin" "$<TARGET_FILE:drivelink_f411_app>"
    COMMAND "${CMAKE_COMMAND}"
        "-DIMAGE=$<TARGET_FILE_DIR:drivelink_f411_app>/drivelink_f411_app.bin"
        "-DMODE=${_f411_image_name}"
        -P "${_app_stamp_script}"
    VERBATIM
)

# The aux bootloader of this build's bus (aux_controller/D-29): boot_spi in the SPI build
# folders, boot_i2c in the I2C ones (the same image serves 100 and 400 kHz).
# Bare metal from SRAM: no FreeRTOS, USB or runtime tasks.
if(DRIVELINK_F411_LINK STREQUAL "spi")
    set(_f411_boot_bus spi)
else()
    set(_f411_boot_bus i2c)
endif()
set(_f411_boot drivelink_f411_boot_${_f411_boot_bus})
add_executable(${_f411_boot}
    src/boot_startup.s
    src/startup.s
    src/boot_main.cpp
    src/app_descriptor.cpp
    src/boot_no_channels.cpp
    src/board_pins.cpp
    src/clocks.cpp
    src/shared_region.cpp
    ${_f411_transport_src}
    "${_platform}/core_os/src/syscalls.cpp"
)
target_include_directories(${_f411_boot} PRIVATE src include .)
target_link_libraries(${_f411_boot} PRIVATE
    drivelink_aux_bootloader
    drivelink_aux_runtime
    drivelink_aux_common
    drivelink_fw_update
    drivelink_stm32_flash
    drivelink_stm32_cm
    drivelink_stm32_spi_slave
    drivelink_stm32_i2c_slave
    drivelink_stm32_boot
    drivelink_stm32_gpio
    drivelink_stm32_iwdg
    drivelink_stm32_cmsis
    stm32f411_boot_sys
    stm32f411_ll
)
# Its image name, which only a recovery takes (aux_controller/D-49).
set(_f411_boot_descriptor_name "f411_boot_${_f411_boot_bus}")
target_compile_definitions(${_f411_boot} PRIVATE
    DRIVELINK_F411_LINK_IMAGE=${_f411_link_image}
    DRIVELINK_F411_IMAGE_NAME="${_f411_boot_descriptor_name}"
    DRIVELINK_F411_APP_ORIGIN=${MM_FLASH_APP_ORIGIN}U
    DRIVELINK_F411_APP_BYTES=${MM_FLASH_APP_SIZE_BYTES}U
    DRIVELINK_F411_SRAM_ORIGIN=${MM_RAM_SRAM_ORIGIN}U
    DRIVELINK_F411_SRAM_BYTES=${MM_RAM_SRAM_SIZE}U
    DRIVELINK_F411_APP_FIRST_SECTOR=${MM_FLASH_APP_FIRST_SECTOR}U
    DRIVELINK_F411_APP_SECTORS=${MM_FLASH_APP_SECTORS}U
    DRIVELINK_F411_RECORD_FIRST_SECTOR=${MM_FLASH_RECORD_FIRST_SECTOR}U
    DRIVELINK_F411_RECORD_SECTORS=${MM_FLASH_RECORD_SECTORS}U
)
if(NOT MM_BOOT_STACK_BYTES GREATER 4096)
    message(FATAL_ERROR "memory_map.json: main_stack.boot_bytes (${MM_BOOT_STACK_BYTES}) must exceed 4096 B")
endif()
math(EXPR _f411_boot_stack_limit "${MM_BOOT_STACK_BYTES} - 4096")
target_compile_options(${_f411_boot} PRIVATE
    $<$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>:-Wall;-Wextra;-Werror;-Wstack-usage=${_f411_boot_stack_limit}>)
drivelink_stm32_finalize_elf(${_f411_boot}
    LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/linker/boot.ld" LINK_DIR "${_gen_dir}" LINK_DEPENDS "${_gen_ld}")
set_property(TARGET ${_f411_boot} APPEND PROPERTY LINK_DEPENDS "${_descriptor_stamper}")
add_custom_command(TARGET ${_f411_boot} POST_BUILD
    COMMAND "${Python3_EXECUTABLE}" "${_descriptor_stamper}" --mcu stm32f411 --image "${_f411_boot_descriptor_name}"
        "$<TARGET_FILE_DIR:${_f411_boot}>/${_f411_boot}.bin" "$<TARGET_FILE:${_f411_boot}>"
    VERBATIM
)
