cmake_minimum_required(VERSION 3.20)

get_filename_component(DRIVELINK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include(${DRIVELINK_ROOT}/cmake/DriveLinkVersion.cmake)

project(drivelink_stm32h723
    VERSION ${DRIVELINK_VERSION}
    DESCRIPTION "DriveLink bare-metal firmware for STM32H723"
    LANGUAGES C CXX ASM
)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    add_compile_options(-Os -g3)
endif()

include("${DRIVELINK_ROOT}/firmware/platforms/stm32/cmake/drivelink_stm32.cmake")
set(DRIVELINK_STM32_FAMILY h7)

# Enforce single Cortex-M7 hard-float ABI across all vendored and first-party targets.
drivelink_stm32_cpu_options(${DRIVELINK_STM32_FAMILY})

# Parse single-source flash & RAM layout (multi_controller/D-85).
set(_mm_json_path "${CMAKE_CURRENT_SOURCE_DIR}/memory_map.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_mm_json_path}")
file(READ "${_mm_json_path}" _mm_json)

string(JSON MM_FLASH_SECTOR_BYTES  GET "${_mm_json}" "flash_sector_bytes")
string(JSON MM_FLASH_LOADER_ORIGIN GET "${_mm_json}" "flash" "loader" "origin")
string(JSON MM_FLASH_LOADER_SIZE   GET "${_mm_json}" "flash" "loader" "size_bytes")
string(JSON MM_FLASH_APP_ORIGIN    GET "${_mm_json}" "flash" "app" "origin")
string(JSON MM_FLASH_APP_SIZE      GET "${_mm_json}" "flash" "app" "size_bytes")

string(JSON MM_NOR_CAPACITY GET "${_mm_json}" "nor" "capacity_bytes")
string(JSON MM_NOR_SECTOR_SIZE GET "${_mm_json}" "nor" "sector_bytes")
if(NOT MM_NOR_CAPACITY EQUAL 8388608 OR NOT MM_NOR_SECTOR_SIZE EQUAL 4096)
    message(FATAL_ERROR "Expected an 8 MiB W25Q64 with 4 KiB NOR sectors")
endif()
set(_nor_end 0)
foreach(_region IN ITEMS staging previous boot_state reserved bench_scratch kv)
    string(TOUPPER "${_region}" _name)
    string(JSON _offset GET "${_mm_json}" "nor" "regions" "${_region}" "offset")
    string(JSON _size GET "${_mm_json}" "nor" "regions" "${_region}" "size_bytes")
    math(EXPR _offset_dec "${_offset} + 0")
    math(EXPR _offset_mod "${_offset} % ${MM_NOR_SECTOR_SIZE}")
    math(EXPR _size_mod "${_size} % ${MM_NOR_SECTOR_SIZE}")
    if(NOT _offset_dec EQUAL _nor_end OR NOT _offset_mod EQUAL 0 OR
       NOT _size_mod EQUAL 0 OR _size LESS_EQUAL 0)
        message(FATAL_ERROR "Invalid NOR ${_region} region: expected an aligned, contiguous region at ${_nor_end}")
    endif()
    math(EXPR _nor_end "${_offset} + ${_size}")
    if(_nor_end GREATER MM_NOR_CAPACITY)
        message(FATAL_ERROR "NOR ${_region} region exceeds the flash capacity")
    endif()
    set(MM_NOR_${_name}_OFFSET "${_offset}")
    set(MM_NOR_${_name}_SIZE "${_size}")
endforeach()
if(NOT _nor_end EQUAL MM_NOR_CAPACITY OR
   MM_NOR_STAGING_SIZE LESS MM_FLASH_APP_SIZE OR MM_NOR_PREVIOUS_SIZE LESS MM_FLASH_APP_SIZE)
    message(FATAL_ERROR "NOR regions must cover the flash and both image slots must fit FLASH_APP")
endif()

string(JSON MM_RAM_ITCM_ORIGIN       GET "${_mm_json}" "ram" "itcm" "origin")
string(JSON MM_RAM_ITCM_SIZE         GET "${_mm_json}" "ram" "itcm" "size_bytes")
string(JSON MM_RAM_DTCM_ORIGIN       GET "${_mm_json}" "ram" "dtcm" "origin")
string(JSON MM_RAM_DTCM_SIZE         GET "${_mm_json}" "ram" "dtcm" "size_bytes")
string(JSON MM_RAM_AXISRAM_ORIGIN    GET "${_mm_json}" "ram" "axisram" "origin")
string(JSON MM_RAM_AXISRAM_SIZE      GET "${_mm_json}" "ram" "axisram" "size_bytes")
string(JSON MM_RAM_D2_DMA_ORIGIN     GET "${_mm_json}" "ram" "d2_dma" "origin")
string(JSON MM_RAM_D2_DMA_SIZE       GET "${_mm_json}" "ram" "d2_dma" "size_bytes")
string(JSON MM_RAM_SRAM4_RET_ORIGIN  GET "${_mm_json}" "ram" "sram4_ret" "origin")
string(JSON MM_RAM_SRAM4_RET_SIZE    GET "${_mm_json}" "ram" "sram4_ret" "size_bytes")
string(JSON MM_RAM_SRAM4_BDMA_ORIGIN GET "${_mm_json}" "ram" "sram4_bdma" "origin")
string(JSON MM_RAM_SRAM4_BDMA_SIZE   GET "${_mm_json}" "ram" "sram4_bdma" "size_bytes")

string(JSON MM_LOADER_STACK_BYTES GET "${_mm_json}" "main_stack" "loader_bytes")
string(JSON MM_APP_STACK_BYTES    GET "${_mm_json}" "main_stack" "app_bytes")
string(JSON MM_CAPTURE_RING_BYTES GET "${_mm_json}" "capture_ring_bytes")
string(JSON MM_HANDOFF_OFFSET     GET "${_mm_json}" "handoff_offset")
string(JSON MM_ECC_FLUSH_OFFSET   GET "${_mm_json}" "ecc_flush_offset")
string(JSON MM_CRASH_COUNTER_OFFSET GET "${_mm_json}" "crash_counter_offset")
string(JSON MM_LOADER_DESCRIPTOR_OFFSET GET "${_mm_json}" "loader_descriptor" "offset")
string(JSON MM_BOOT_ABI GET "${_mm_json}" "loader_descriptor" "boot_abi")

# Validate memory_map.json layout invariants at configure time (multi_controller/D-85).
if(NOT MM_FLASH_SECTOR_BYTES EQUAL 131072)
    message(FATAL_ERROR "Expected STM32H723 128 KB flash_sector_bytes, got ${MM_FLASH_SECTOR_BYTES}")
endif()
math(EXPR _loader_end "${MM_FLASH_LOADER_ORIGIN} + ${MM_FLASH_LOADER_SIZE}")
math(EXPR _app_origin_dec "${MM_FLASH_APP_ORIGIN} + 0")
math(EXPR _loader_origin_mod "${MM_FLASH_LOADER_ORIGIN} % ${MM_FLASH_SECTOR_BYTES}")
math(EXPR _loader_size_mod "${MM_FLASH_LOADER_SIZE} % ${MM_FLASH_SECTOR_BYTES}")
math(EXPR _app_size_mod "${MM_FLASH_APP_SIZE} % ${MM_FLASH_SECTOR_BYTES}")
math(EXPR _total_flash "${MM_FLASH_LOADER_SIZE} + ${MM_FLASH_APP_SIZE}")
if(NOT _loader_origin_mod EQUAL 0 OR NOT _loader_size_mod EQUAL 0 OR NOT _app_size_mod EQUAL 0)
    message(FATAL_ERROR "Flash regions must align to ${MM_FLASH_SECTOR_BYTES}-byte sectors")
endif()
if(MM_FLASH_LOADER_SIZE LESS_EQUAL 0 OR MM_FLASH_APP_SIZE LESS_EQUAL 0)
    message(FATAL_ERROR "Flash slots must have positive size")
endif()
if(NOT _loader_end EQUAL _app_origin_dec)
    message(FATAL_ERROR "FLASH_APP (${MM_FLASH_APP_ORIGIN}) must follow FLASH_LOADER end (${_loader_end})")
endif()
if(_total_flash GREATER 1048576)
    message(FATAL_ERROR "Combined flash slots (${_total_flash}) exceed 1 MB STM32H723VG flash")
endif()

math(EXPR _sram4_ret_end "${MM_RAM_SRAM4_RET_ORIGIN} + ${MM_RAM_SRAM4_RET_SIZE}")
math(EXPR _sram4_bdma_origin_dec "${MM_RAM_SRAM4_BDMA_ORIGIN} + 0")
math(EXPR _sram4_total "${MM_RAM_SRAM4_RET_SIZE} + ${MM_RAM_SRAM4_BDMA_SIZE}")
if(NOT _sram4_ret_end EQUAL _sram4_bdma_origin_dec OR NOT _sram4_total EQUAL 16384)
    message(FATAL_ERROR "SRAM4 regions must be contiguous and sum to 16384 bytes")
endif()

math(EXPR _handoff_mod "${MM_HANDOFF_OFFSET} % 4")
math(EXPR _flush_mod "${MM_ECC_FLUSH_OFFSET} % 4")
math(EXPR _handoff_end "${MM_HANDOFF_OFFSET} + 256")
math(EXPR _flush_end "${MM_ECC_FLUSH_OFFSET} + 4")
if(NOT _handoff_mod EQUAL 0 OR NOT _flush_mod EQUAL 0 OR
   _handoff_end GREATER MM_ECC_FLUSH_OFFSET OR _flush_end GREATER MM_RAM_SRAM4_RET_SIZE)
    message(FATAL_ERROR "Invalid handoff_offset / ecc_flush_offset within SRAM4_RET")
endif()
# Keep in sync with kHandoffBackupOffset and HandoffBlock (checked in the generated header).
math(EXPR MM_SRAM4_HANDOFF_RESERVED_BYTES "${MM_ECC_FLUSH_OFFSET} + 32 + 256")
if(MM_SRAM4_HANDOFF_RESERVED_BYTES GREATER MM_RAM_SRAM4_RET_SIZE)
    message(FATAL_ERROR "Retained handoff backup exceeds SRAM4")
endif()
# The safe-mode crash counter: magic, count, check and its own ECC flush word.
math(EXPR _crash_counter_mod "${MM_CRASH_COUNTER_OFFSET} % 4")
math(EXPR MM_SRAM4_RESERVED_BYTES "${MM_CRASH_COUNTER_OFFSET} + 16")
if(NOT _crash_counter_mod EQUAL 0 OR MM_CRASH_COUNTER_OFFSET LESS MM_SRAM4_HANDOFF_RESERVED_BYTES OR
   MM_SRAM4_RESERVED_BYTES GREATER MM_RAM_SRAM4_RET_SIZE)
    message(FATAL_ERROR "crash_counter_offset must be word aligned, after the handoff backup and within SRAM4_RET")
endif()

# The loader descriptor sits in sector 0 after the loader's vector table; the
# boot ABI is the loader-app contract version (README "Loader and app pairing").
math(EXPR _loader_descriptor_mod "${MM_LOADER_DESCRIPTOR_OFFSET} % 4")
if(NOT _loader_descriptor_mod EQUAL 0 OR MM_LOADER_DESCRIPTOR_OFFSET LESS 64 OR
   MM_LOADER_DESCRIPTOR_OFFSET GREATER 4096 OR MM_BOOT_ABI LESS 1 OR MM_BOOT_ABI GREATER 255)
    message(FATAL_ERROR "loader_descriptor needs a word-aligned offset in 64..4096 and a boot_abi in 1..255")
endif()

math(EXPR _loader_stack_mod "${MM_LOADER_STACK_BYTES} % 8")
math(EXPR _app_stack_mod "${MM_APP_STACK_BYTES} % 8")
if(NOT _loader_stack_mod EQUAL 0 OR NOT _app_stack_mod EQUAL 0 OR
   NOT MM_LOADER_STACK_BYTES LESS MM_RAM_DTCM_SIZE OR NOT MM_APP_STACK_BYTES LESS MM_RAM_DTCM_SIZE)
    message(FATAL_ERROR "Main stack sizes must be 8-byte aligned and smaller than DTCM")
endif()

math(EXPR MM_APP_VECT_TAB_OFFSET "${MM_FLASH_APP_ORIGIN} - ${MM_FLASH_LOADER_ORIGIN}" OUTPUT_FORMAT HEXADECIMAL)

set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(_gen_ld "${_gen_dir}/stm32h723_memory.ld")
set(_gen_hpp "${_gen_dir}/include/target/memory_map.hpp")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/linker/stm32h723_memory.ld.in"
    "${_gen_ld}"
    @ONLY
)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/config/memory_map.hpp.in"
    "${_gen_hpp}"
    @ONLY
)

drivelink_stm32_cmsis_library(drivelink_stm32_cmsis
    FAMILY ${DRIVELINK_STM32_FAMILY}
    PART STM32H723xx
    HSE_VALUE 25000000U
    INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/config" "${_gen_dir}/include"
)

add_subdirectory("${DRIVELINK_ROOT}/hwcaps" "${CMAKE_CURRENT_BINARY_DIR}/hwcaps" EXCLUDE_FROM_ALL)
set_target_properties(drivelink_hwcaps PROPERTIES POSITION_INDEPENDENT_CODE OFF)

add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/boot" "${CMAKE_CURRENT_BINARY_DIR}/stm32_boot")
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/nor" "${CMAKE_CURRENT_BINARY_DIR}/stm32_nor")
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/octospi" "${CMAKE_CURRENT_BINARY_DIR}/stm32_octospi")
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/flash" "${CMAKE_CURRENT_BINARY_DIR}/stm32_flash")
add_subdirectory("${DRIVELINK_ROOT}/firmware/components/fw_update" "${CMAKE_CURRENT_BINARY_DIR}/fw_update")
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/cortex_m7" "${CMAKE_CURRENT_BINARY_DIR}/stm32_cm7")
set(DRIVELINK_STM32_USB_TINYUSB stm32h723_tinyusb)
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/usb" "${CMAKE_CURRENT_BINARY_DIR}/stm32_usb")
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/gpio" "${CMAKE_CURRENT_BINARY_DIR}/stm32_gpio")
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/iwdg" "${CMAKE_CURRENT_BINARY_DIR}/stm32_iwdg")
set(DRIVELINK_STM32_TIM_UNITS "${DRIVELINK_ROOT}/firmware/platforms/stm32/tim/src/tim_units_h72x.cpp")
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/tim" "${CMAKE_CURRENT_BINARY_DIR}/stm32_tim")

# Vendored ST LL source (no -Werror; headers included as SYSTEM).
add_library(stm32h723_ll STATIC
    "${DRIVELINK_ROOT}/vendor/stm32h7xx_hal_driver/Src/stm32h7xx_ll_rcc.c"
)
target_link_libraries(stm32h723_ll PUBLIC drivelink_stm32_cmsis)

# Vendored CMSIS system_stm32h7xx.c for loader (provides SystemCoreClock / SystemCoreClockUpdate; loader never calls SystemInit or writes PWR_CR3).
add_library(stm32h723_sys_loader STATIC
    "${DRIVELINK_ROOT}/vendor/cmsis_device_h7/Source/Templates/system_stm32h7xx.c"
)
target_link_libraries(stm32h723_sys_loader PUBLIC drivelink_stm32_cmsis)

# Vendored CMSIS system_stm32h7xx.c for app (D2 SRAM clocks enabled, VTOR offset 0x20000, no PWR_CR3 write).
add_library(stm32h723_sys_app STATIC
    "${DRIVELINK_ROOT}/vendor/cmsis_device_h7/Source/Templates/system_stm32h7xx.c"
)
target_compile_definitions(stm32h723_sys_app PRIVATE
    DATA_IN_D2_SRAM
    USER_VECT_TAB_ADDRESS
    "VECT_TAB_OFFSET=${MM_APP_VECT_TAB_OFFSET}U"
)
target_link_libraries(stm32h723_sys_app PUBLIC drivelink_stm32_cmsis)

# Vendored FreeRTOS-Kernel (ARM_CM4F port for Cortex-M7 r1p2, heap_4 in AXI SRAM).
drivelink_stm32_freertos_library(stm32h723_freertos CMSIS drivelink_stm32_cmsis)

set(DRIVELINK_H723_BENCH_STARTUP "off" CACHE STRING "Select a bare-board test image")
set_property(CACHE DRIVELINK_H723_BENCH_STARTUP PROPERTY STRINGS off fault hang selftest starve late-start tim5-stall crash variant)
if(NOT DRIVELINK_H723_BENCH_STARTUP MATCHES "^(off|fault|hang|selftest|starve|late-start|tim5-stall|crash|variant)$")
    message(FATAL_ERROR "DRIVELINK_H723_BENCH_STARTUP has an unsupported mode")
endif()
get_filename_component(_h723_bin_real "${CMAKE_BINARY_DIR}" REALPATH)
get_filename_component(_h723_normal_real "${CMAKE_CURRENT_SOURCE_DIR}/build" REALPATH)
if(_h723_bin_real STREQUAL _h723_normal_real AND NOT DRIVELINK_H723_BENCH_STARTUP STREQUAL "off")
    message(FATAL_ERROR
        "Normal build directory cannot be configured with DRIVELINK_H723_BENCH_STARTUP=${DRIVELINK_H723_BENCH_STARTUP}; use a separate build directory")
endif()
option(DRIVELINK_H723_RELEASE_ARTIFACT "Build for distribution" OFF)
if(DRIVELINK_H723_RELEASE_ARTIFACT)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/config/usb_identity.h" _usb_vid
         REGEX "^#define DRIVELINK_USB_VID 0x[0-9a-fA-F]+$")
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/config/usb_identity.h" _usb_pid
         REGEX "^#define DRIVELINK_USB_PID 0x[0-9a-fA-F]+$")
    string(REGEX REPLACE "^.+ " "" _usb_vid "${_usb_vid}")
    string(REGEX REPLACE "^.+ " "" _usb_pid "${_usb_pid}")
    math(EXPR _usb_vid "${_usb_vid}")
    math(EXPR _usb_pid "${_usb_pid}")
    if((_usb_vid EQUAL 4617 AND _usb_pid GREATER_EQUAL 1 AND _usb_pid LESS_EQUAL 16)
       OR NOT DRIVELINK_H723_BENCH_STARTUP STREQUAL "off")
        message(FATAL_ERROR "H723 production packaging requires an assigned USB PID and a normal app")
    endif()
endif()

set(_components "${DRIVELINK_ROOT}/firmware/components")
set(_stm32_core_os "${DRIVELINK_ROOT}/firmware/platforms/stm32/core_os")
set(_freertos_os "${_components}/core_os/backend/freertos")
add_subdirectory("${_components}/core_os/backend/littlefs" "${CMAKE_CURRENT_BINARY_DIR}/lfs_kv")
add_subdirectory("${DRIVELINK_ROOT}/protocol" "${CMAKE_CURRENT_BINARY_DIR}/protocol" EXCLUDE_FROM_ALL)
set_target_properties(drivelink_protocol PROPERTIES POSITION_INDEPENDENT_CODE OFF)
drivelink_stm32_rtos_util_library(FREERTOS stm32h723_freertos)
drivelink_stm32_os_base_library(FAMILY ${DRIVELINK_STM32_FAMILY} FREERTOS stm32h723_freertos)
set(DRIVELINK_STM32_I2C_UNITS "${DRIVELINK_ROOT}/firmware/platforms/stm32/i2c_v2/src/i2c_units_h72x.cpp")
set(DRIVELINK_STM32_I2C_RTOS drivelink_rtos_util)
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/i2c_v2" "${CMAKE_CURRENT_BINARY_DIR}/stm32_i2c")
set(DRIVELINK_STM32_SPI_UNITS "${DRIVELINK_ROOT}/firmware/platforms/stm32/spi_h7/src/spi_units_h72x.cpp")
set(DRIVELINK_STM32_SPI_RTOS drivelink_os_base)
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/spi_h7" "${CMAKE_CURRENT_BINARY_DIR}/stm32_spi")
set(DRIVELINK_STM32_USART_UNITS "${DRIVELINK_ROOT}/firmware/platforms/stm32/usart/src/usart_units_h72x.cpp")
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/usart" "${CMAKE_CURRENT_BINARY_DIR}/stm32_usart")
add_subdirectory("${_components}/link" "${CMAKE_CURRENT_BINARY_DIR}/link")
target_compile_options(drivelink_link PRIVATE -Wall -Wextra -Werror)

# Core, diag and the pinless module types (multi_controller/D-117, multi_controller/D-118). The STM32 core_os
# backend builds into the app, so drivelink_core_os carries its headers only.
add_library(drivelink_core_os INTERFACE)
target_include_directories(drivelink_core_os INTERFACE
    "${_components}/core_os/include"
    "${_stm32_core_os}/include"
    "${_freertos_os}/include"
)
target_link_libraries(drivelink_core_os INTERFACE drivelink::protocol drivelink_os_base drivelink_rtos_util drivelink_stm32_boot)
set(DRIVELINK_DIAG_FREERTOS ON)
set(DRIVELINK_CORE_FREERTOS ON)
add_subdirectory("${_components}/diag" "${CMAKE_CURRENT_BINARY_DIR}/diag")
target_include_directories(drivelink_diag PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/config")
target_link_libraries(drivelink_diag PRIVATE drivelink_link drivelink_rtos_util)
add_subdirectory("${_components}/core" "${CMAKE_CURRENT_BINARY_DIR}/core")
target_include_directories(drivelink_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/config")
target_link_libraries(drivelink_core PRIVATE drivelink_link drivelink_diag drivelink_rtos_util)
add_subdirectory("${_components}/imu_fusion" "${CMAKE_CURRENT_BINARY_DIR}/imu_fusion")
add_library(drivelink_h723_modules STATIC
    "${_components}/mod_mock/src/modules.cpp"
    "${_components}/mod_motor/src/controller.cpp"
    "${_components}/mod_motor/src/pwm_dir.cpp"
    "${_components}/mod_motor/src/quadrature.cpp"
    "${_components}/mod_motor/src/hardware_types.cpp"
    "${_components}/mod_servo/src/servo_pwm.cpp"
    "${_components}/mod_imu_i2c/src/sample_status.cpp"
    "${_components}/mod_imu_i2c/src/publisher.cpp"
    "${_components}/mod_imu_i2c/src/module.cpp"
    "${_components}/mod_imu_i2c/src/bno055/state.cpp"
    "${_components}/mod_imu_i2c/src/bno055/driver.cpp"
    "${_components}/mod_imu_i2c/src/bno055/model.cpp"
    "${_components}/mod_imu_i2c/src/mpu6050/config.cpp"
    "${_components}/mod_imu_i2c/src/mpu6050/driver.cpp"
    "${_components}/mod_imu_i2c/src/mpu6050/model.cpp"
    "${_components}/mod_bus/src/bus_spi.cpp"
    "${_components}/mod_bus/src/bus_i2c.cpp"
    "${_components}/mod_bus/src/i2c_register_client.cpp"
    "${_components}/mod_aux_link/src/engine.cpp"
    "${_components}/mod_aux_link/src/update_driver.cpp"
    "${_components}/mod_aux_link/src/rom_driver.cpp"
    "${_components}/mod_aux_link/src/module.cpp"
    "${_components}/mod_aux_link/src/backends.cpp"
    "${_components}/mod_aux_link/src/aux_types.cpp"
    "${_components}/mod_aux_link/src/aux_controller.cpp"
    "${_components}/module_catalog/src/module_types.cpp"
    "${_components}/cascade/src/cascade.cpp"
    "${_components}/velocity_estimator/src/velocity_estimator.cpp"
)
target_include_directories(drivelink_h723_modules PUBLIC
    "${_components}/mod_mock/include"
    "${_components}/mod_motor/include"
    "${_components}/mod_servo/include"
    "${_components}/mod_imu_i2c/include"
    "${_components}/mod_bus/include"
    "${_components}/mod_aux_link/include"
    "${_components}/module_catalog/include"
    "${_components}/cascade/include"
    "${_components}/pid/include"
    "${_components}/velocity_estimator/include"
)
# The bus types' private headers and the aux claim table (M11).
target_include_directories(drivelink_h723_modules PRIVATE
    "${_components}/mod_bus/priv_include"
    "${DRIVELINK_ROOT}/aux_controller/common/include"
)
# The pin types' STM32 backends (M10a) link after the modules that call them.
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/module_adapters"
    "${CMAKE_CURRENT_BINARY_DIR}/stm32_module_adapters")
target_link_libraries(drivelink_h723_modules PUBLIC drivelink_core drivelink_imu_fusion drivelink_stm32_module_adapters)
# bus_master on STM32 (M11): the I2C, SPI and BOOT0 backends of the bus
# modules, after the module adapters whose pin table it reads.
add_subdirectory("${DRIVELINK_ROOT}/firmware/platforms/stm32/bus_master"
    "${CMAKE_CURRENT_BINARY_DIR}/stm32_bus_master")
target_link_libraries(drivelink_h723_modules PUBLIC drivelink_stm32_bus_master)
# The shared component sources build with the native tests' warning set.
foreach(_lib IN ITEMS drivelink_diag drivelink_core drivelink_h723_modules)
    set_target_properties(${_lib} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(${_lib} PRIVATE -Wall -Wextra -Werror -Wno-unused-parameter -Wno-sign-compare)
endforeach()

drivelink_stm32_tinyusb_library(stm32h723_tinyusb FREERTOS stm32h723_freertos)

function(drivelink_h723_finalize_elf target_name linker_script)
    drivelink_stm32_finalize_elf(${target_name}
        LINKER_SCRIPT "${linker_script}" LINK_DIR "${_gen_dir}" LINK_DEPENDS "${_gen_ld}")
endfunction()

# Sector-0 minimal loader
add_executable(drivelink_h723_loader
    bootloader/loader_startup.s
    bootloader/main.cpp
    bootloader/loader_update.cpp
    bootloader/loader_runtime.cpp
    src/board_io.cpp
    "${DRIVELINK_ROOT}/firmware/platforms/stm32/core_os/src/syscalls.cpp"
)
target_include_directories(drivelink_h723_loader PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(drivelink_h723_loader PRIVATE
    drivelink_stm32_cm7
    drivelink_stm32_boot
    drivelink_stm32_flash
    drivelink_stm32_octospi
    drivelink_fw_update
    drivelink_stm32_cmsis
    drivelink::hwcaps
    stm32h723_sys_loader
)
drivelink_h723_finalize_elf(drivelink_h723_loader "${CMAKE_CURRENT_SOURCE_DIR}/linker/loader.ld")

# Minimal FreeRTOS + IWDG application (Sectors 1..7)
add_executable(drivelink_h723_app
    app/app_startup.s
    app/main.cpp
    src/app_descriptor.cpp
    src/core_config.cpp
    src/bus_irqs.cpp
    src/device_identity.cpp
    src/platform_hooks.cpp
    src/uart_link.cpp
    "${_stm32_core_os}/src/core_os_stm32.cpp"
    "${_stm32_core_os}/src/crash_report_check.cpp"
    "${_stm32_core_os}/src/ota_stm32.cpp"
    "${_stm32_core_os}/src/memory.cpp"
    "${_stm32_core_os}/src/kv_store_stm32.cpp"
    "${_stm32_core_os}/src/periodic_task_stm32.cpp"
    "${_freertos_os}/src/periodic_task_freertos.cpp"
    "${_freertos_os}/src/diag_sink_freertos.cpp"
    "${_stm32_core_os}/src/callback_timers.cpp"
    "${_stm32_core_os}/src/watchdog.cpp"
    src/startup_init.cpp
    src/mpu_config.cpp
    src/clocks.cpp
    src/board_io.cpp
    "${DRIVELINK_ROOT}/firmware/platforms/stm32/core_os/src/syscalls.cpp"
)
target_include_directories(drivelink_h723_app PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${_components}/diag/backend/freertos/include"
)
target_link_libraries(drivelink_h723_app PRIVATE
    drivelink_h723_modules
    drivelink_core
    drivelink_diag
    drivelink_stm32_cm7
    drivelink_stm32_boot
    drivelink_stm32_usb_cdc
    drivelink_stm32_usb
    drivelink_stm32_nor
    drivelink_stm32_octospi
    drivelink_stm32_tim
    drivelink_stm32_gpio
    drivelink_stm32_iwdg
    drivelink_stm32_i2c
    drivelink_stm32_spi
    drivelink_stm32_usart
    drivelink_stm32_bus_master
    drivelink_fw_update
    drivelink_lfs_kv
    drivelink_stm32_cmsis
    drivelink::hwcaps
    stm32h723_sys_app
    stm32h723_ll
    stm32h723_freertos
    stm32h723_tinyusb
    drivelink_link
    drivelink_os_base
    drivelink_rtos_util
    drivelink::protocol
)
# The recovery suite's image B (M9c, multi_controller/D-153) is the normal app under another
# version, so it links to another ELF and the board can tell A and B apart.
set(_h723_app_version "${DRIVELINK_VERSION_FULL}")
if(DRIVELINK_H723_BENCH_STARTUP STREQUAL "variant")
    if(_h723_app_version MATCHES "\\+")
        string(APPEND _h723_app_version ".b")
    else()
        string(APPEND _h723_app_version "+b")
    endif()
endif()
# Only the files that read the version get it: it names the commit, and on
# every target TU it would make each new commit miss ccache everywhere.
set_source_files_properties(app/main.cpp src/app_descriptor.cpp src/device_identity.cpp src/platform_hooks.cpp
    PROPERTIES COMPILE_DEFINITIONS "DRIVELINK_H723_VERSION=\"${_h723_app_version}\"")
if(DRIVELINK_H723_BENCH_STARTUP STREQUAL "fault")
    target_compile_definitions(drivelink_h723_app PRIVATE DRIVELINK_H723_BENCH_FAULT)
elseif(DRIVELINK_H723_BENCH_STARTUP STREQUAL "hang")
    target_compile_definitions(drivelink_h723_app PRIVATE DRIVELINK_H723_BENCH_HANG)
elseif(DRIVELINK_H723_BENCH_STARTUP STREQUAL "selftest")
    target_sources(drivelink_h723_app PRIVATE src/m7b_bench.cpp)
    target_compile_definitions(drivelink_h723_app PRIVATE DRIVELINK_H723_BENCH_SELFTEST)
elseif(DRIVELINK_H723_BENCH_STARTUP STREQUAL "starve")
    target_compile_definitions(drivelink_h723_app PRIVATE DRIVELINK_H723_BENCH_STARVE)
elseif(DRIVELINK_H723_BENCH_STARTUP STREQUAL "late-start")
    target_compile_definitions(drivelink_h723_app PRIVATE DRIVELINK_H723_BENCH_LATE_START)
elseif(DRIVELINK_H723_BENCH_STARTUP STREQUAL "tim5-stall")
    target_compile_definitions(drivelink_h723_app PRIVATE DRIVELINK_H723_BENCH_TIM5_STALL)
elseif(DRIVELINK_H723_BENCH_STARTUP STREQUAL "crash")
    # BenchCrash and BenchStall: a fault from a known PC, and one loop
    # participant starved until the supervisor names it (multi_controller/D-116, multi_controller/D-119).
    target_compile_definitions(drivelink_core PRIVATE DRIVELINK_H723_BENCH_CRASH)
endif()
target_link_options(drivelink_h723_app PRIVATE -Wl,--wrap=malloc,--wrap=free,--wrap=dcd_event_handler)
drivelink_h723_finalize_elf(drivelink_h723_app "${CMAKE_CURRENT_SOURCE_DIR}/linker/app.ld")
set(_app_stamp_script "${DRIVELINK_ROOT}/firmware/platforms/stm32/cmake/stamp_bench_image.cmake")
set_property(TARGET drivelink_h723_app APPEND PROPERTY LINK_DEPENDS "${_app_stamp_script}")
# Stamp the descriptor (multi_controller/D-116) before the build-mode record hashes the image.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(_descriptor_stamper "${DRIVELINK_ROOT}/tools/stamp_h723_descriptor.py")
set_property(TARGET drivelink_h723_app APPEND PROPERTY LINK_DEPENDS "${_descriptor_stamper}")
add_custom_command(TARGET drivelink_h723_app POST_BUILD
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/drivelink_h723_app.bin.mode"
    COMMAND "${Python3_EXECUTABLE}" "${_descriptor_stamper}"
        "$<TARGET_FILE_DIR:drivelink_h723_app>/drivelink_h723_app.bin" "$<TARGET_FILE:drivelink_h723_app>"
    COMMAND "${CMAKE_COMMAND}"
        "-DIMAGE=$<TARGET_FILE_DIR:drivelink_h723_app>/drivelink_h723_app.bin"
        "-DMODE=${DRIVELINK_H723_BENCH_STARTUP}"
        -P "${_app_stamp_script}"
    VERBATIM
)
