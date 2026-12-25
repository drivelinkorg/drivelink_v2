# Shared build pieces of the STM32 targets (H723 app, F411 aux controller).
#
# A target includes this module after project(), sets DRIVELINK_ROOT, and
# calls the functions below; it keeps its own memory map, linker scripts,
# executables and bench modes. The family is "h7" or "f4" and picks the
# vendored ST CMSIS device and LL directories (README "Families").

include_guard(GLOBAL)

if(NOT DEFINED DRIVELINK_ROOT)
    message(FATAL_ERROR "drivelink_stm32.cmake needs DRIVELINK_ROOT")
endif()

# The vendored CMSIS device and LL header directories of a family.
function(_drivelink_stm32_family_dirs family out_device out_ll)
    if(family STREQUAL "h7")
        set(${out_device} "${DRIVELINK_ROOT}/vendor/cmsis_device_h7" PARENT_SCOPE)
        set(${out_ll} "${DRIVELINK_ROOT}/vendor/stm32h7xx_hal_driver" PARENT_SCOPE)
    elseif(family STREQUAL "f4")
        set(${out_device} "${DRIVELINK_ROOT}/vendor/cmsis_device_f4" PARENT_SCOPE)
        set(${out_ll} "${DRIVELINK_ROOT}/vendor/stm32f4xx_hal_driver" PARENT_SCOPE)
    else()
        message(FATAL_ERROR "Unknown STM32 family '${family}' (expected h7 or f4)")
    endif()
endfunction()

# The CPU and float ABI of a family, for every target in the directory.
function(drivelink_stm32_cpu_options family)
    if(family STREQUAL "h7")
        set(_cpu -mcpu=cortex-m7 -mfpu=fpv5-d16 -mfloat-abi=hard -mthumb)
    elseif(family STREQUAL "f4")
        set(_cpu -mcpu=cortex-m4 -mfpu=fpv4-sp-d16 -mfloat-abi=hard -mthumb)
    else()
        message(FATAL_ERROR "Unknown STM32 family '${family}' (expected h7 or f4)")
    endif()
    add_compile_options(${_cpu})
    add_link_options(${_cpu})
endfunction()

# drivelink_stm32_cmsis_library(<name> FAMILY <h7|f4> PART <define>
#     HSE_VALUE <hz> [INCLUDE_DIRS <dir>...])
# An INTERFACE library with CMSIS core, the family's device and LL headers
# (as SYSTEM), the shared config/ headers, the target's own include
# directories (config/, generated/),
# the part define, USE_FULL_LL_DRIVER and HSE_VALUE.
function(drivelink_stm32_cmsis_library name)
    cmake_parse_arguments(ARG "" "FAMILY;PART;HSE_VALUE" "INCLUDE_DIRS" ${ARGN})
    if(NOT ARG_FAMILY OR NOT ARG_PART OR NOT ARG_HSE_VALUE)
        message(FATAL_ERROR "drivelink_stm32_cmsis_library needs FAMILY, PART and HSE_VALUE")
    endif()
    _drivelink_stm32_family_dirs("${ARG_FAMILY}" _device _ll)
    add_library(${name} INTERFACE)
    target_include_directories(${name} SYSTEM INTERFACE
        "${DRIVELINK_ROOT}/vendor/cmsis_core/Include"
        "${_device}/Include"
        "${_ll}/Inc"
    )
    # The configs the targets share (FreeRTOS, tinyusb), which the target's
    # own config/ headers include.
    target_include_directories(${name} INTERFACE "${DRIVELINK_ROOT}/firmware/platforms/stm32/config")
    if(ARG_INCLUDE_DIRS)
        target_include_directories(${name} INTERFACE ${ARG_INCLUDE_DIRS})
    endif()
    target_compile_definitions(${name} INTERFACE
        ${ARG_PART}
        USE_FULL_LL_DRIVER
        HSE_VALUE=${ARG_HSE_VALUE}
    )
endfunction()

# drivelink_stm32_freertos_library(<name> CMSIS <cmsis target>)
# The vendored FreeRTOS kernel with the ARM_CM4F port (Cortex-M4F, and the
# Cortex-M7 r1p2 of the H7) and heap_4. FreeRTOSConfig.h comes from the
# CMSIS target's include directories.
function(drivelink_stm32_freertos_library name)
    cmake_parse_arguments(ARG "" "CMSIS" "" ${ARGN})
    if(NOT ARG_CMSIS)
        message(FATAL_ERROR "drivelink_stm32_freertos_library needs CMSIS")
    endif()
    set(_kernel "${DRIVELINK_ROOT}/vendor/freertos_kernel")
    add_library(${name} STATIC
        "${_kernel}/list.c"
        "${_kernel}/queue.c"
        "${_kernel}/tasks.c"
        "${_kernel}/portable/GCC/ARM_CM4F/port.c"
        "${_kernel}/portable/MemMang/heap_4.c"
    )
    target_include_directories(${name} SYSTEM PUBLIC
        "${_kernel}/include"
        "${_kernel}/portable/GCC/ARM_CM4F"
    )
    target_link_libraries(${name} PUBLIC ${ARG_CMSIS})
endfunction()

# drivelink_stm32_rtos_util_library(FREERTOS <kernel target>)
# drivelink_rtos_util: the FreeRTOS queues, mutexes and tasks with the STM32
# task platform. It also carries the freertos/*.h wrappers, which ESP-IDF has
# of its own.
function(drivelink_stm32_rtos_util_library)
    cmake_parse_arguments(ARG "" "FREERTOS" "" ${ARGN})
    if(NOT ARG_FREERTOS)
        message(FATAL_ERROR "drivelink_stm32_rtos_util_library needs FREERTOS")
    endif()
    set(_rtos_util "${DRIVELINK_ROOT}/firmware/components/rtos_util")
    set(_stm32_core_os "${DRIVELINK_ROOT}/firmware/platforms/stm32/core_os")
    add_library(drivelink_rtos_util STATIC
        "${_rtos_util}/backend/freertos/src/rtos_sync.cpp"
        "${_rtos_util}/backend/freertos/src/stoppable_task.cpp"
        "${_stm32_core_os}/src/task_platform.cpp"
    )
    target_compile_features(drivelink_rtos_util PUBLIC cxx_std_20)
    target_compile_options(drivelink_rtos_util PRIVATE -Wall -Wextra -Werror)
    target_include_directories(drivelink_rtos_util PUBLIC
        "${_rtos_util}/include"
        "${_rtos_util}/backend/freertos/include"
        "${_stm32_core_os}/include"
    )
    target_link_libraries(drivelink_rtos_util PUBLIC ${ARG_FREERTOS})
endfunction()

# drivelink_stm32_os_base_library(FAMILY <h7|f4> FREERTOS <kernel target>)
# drivelink_os_base: core_os's mutex, event and clock, the timer service and
# TaskTimer on TIM5, with the family's hooks. Needs drivelink_rtos_util and
# drivelink_stm32_boot to exist.
function(drivelink_stm32_os_base_library)
    cmake_parse_arguments(ARG "" "FAMILY;FREERTOS" "" ${ARGN})
    if(NOT ARG_FAMILY OR NOT ARG_FREERTOS)
        message(FATAL_ERROR "drivelink_stm32_os_base_library needs FAMILY and FREERTOS")
    endif()
    set(_os_base "${DRIVELINK_ROOT}/firmware/components/os_base")
    set(_stm32_core_os "${DRIVELINK_ROOT}/firmware/platforms/stm32/core_os")
    add_library(drivelink_os_base STATIC
        "${_os_base}/backend/freertos/src/realtime_noop.cpp"
        "${_os_base}/backend/freertos/src/sync.cpp"
        "${_stm32_core_os}/src/clock.cpp"
        "${_stm32_core_os}/src/timer_service.cpp"
        "${_stm32_core_os}/src/task_timer.cpp"
    )
    target_compile_features(drivelink_os_base PUBLIC cxx_std_20)
    target_compile_options(drivelink_os_base PRIVATE -Wall -Wextra -Werror)
    target_include_directories(drivelink_os_base PUBLIC
        "${_os_base}/include"
        "${_os_base}/backend/freertos/include"
        "${_stm32_core_os}/include"
    )
    target_include_directories(drivelink_os_base PRIVATE "${_stm32_core_os}/src/family/${ARG_FAMILY}")
    target_link_libraries(drivelink_os_base PUBLIC drivelink_rtos_util ${ARG_FREERTOS} PRIVATE drivelink_stm32_boot)
endfunction()

# drivelink_stm32_tinyusb_library(<name> FREERTOS <kernel target>)
# The vendored tinyusb device stack with the CDC class and the Synopsys
# dwc2 driver. tusb_config.h comes from the CMSIS target's include
# directories (through the kernel target).
function(drivelink_stm32_tinyusb_library name)
    cmake_parse_arguments(ARG "" "FREERTOS" "" ${ARGN})
    if(NOT ARG_FREERTOS)
        message(FATAL_ERROR "drivelink_stm32_tinyusb_library needs FREERTOS")
    endif()
    set(_tinyusb "${DRIVELINK_ROOT}/vendor/tinyusb/src")
    add_library(${name} STATIC
        "${_tinyusb}/tusb.c"
        "${_tinyusb}/common/tusb_fifo.c"
        "${_tinyusb}/device/usbd.c"
        "${_tinyusb}/class/cdc/cdc_device.c"
        "${_tinyusb}/portable/synopsys/dwc2/dcd_dwc2.c"
        "${_tinyusb}/portable/synopsys/dwc2/dwc2_common.c"
    )
    target_include_directories(${name} SYSTEM PUBLIC "${_tinyusb}")
    target_link_libraries(${name} PUBLIC ${ARG_FREERTOS})
endfunction()

# drivelink_stm32_finalize_elf(<target> LINKER_SCRIPT <script>
#     [LINK_DIR <dir>] [LINK_DEPENDS <file>...])
# Names the executable <target>.elf, builds it as C++20 with warnings as
# errors, links it with the script (LINK_DIR on the search path for the
# scripts it includes) and writes <target>.map, then <target>.bin and
# <target>.hex next to it and reports its size.
function(drivelink_stm32_finalize_elf target_name)
    cmake_parse_arguments(ARG "" "LINKER_SCRIPT;LINK_DIR" "LINK_DEPENDS" ${ARGN})
    if(NOT ARG_LINKER_SCRIPT)
        message(FATAL_ERROR "drivelink_stm32_finalize_elf needs LINKER_SCRIPT")
    endif()
    set_target_properties(${target_name} PROPERTIES
        OUTPUT_NAME "${target_name}"
        SUFFIX ".elf"
        CXX_EXTENSIONS OFF
        LINK_DEPENDS "${ARG_LINKER_SCRIPT};${ARG_LINK_DEPENDS}"
    )
    target_compile_features(${target_name} PRIVATE cxx_std_20)
    target_compile_options(${target_name} PRIVATE
        $<$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>:-Wall;-Wextra;-Werror>
    )
    if(ARG_LINK_DIR)
        target_link_options(${target_name} PRIVATE "-L${ARG_LINK_DIR}")
    endif()
    target_link_options(${target_name} PRIVATE
        "-T${ARG_LINKER_SCRIPT}"
        "-Wl,-Map=$<TARGET_FILE_DIR:${target_name}>/${target_name}.map"
        "-Wl,--no-warn-rwx-segments"
    )
    add_custom_command(TARGET ${target_name} POST_BUILD
        COMMAND "${CMAKE_OBJCOPY}" -O binary "$<TARGET_FILE:${target_name}>" "$<TARGET_FILE_DIR:${target_name}>/${target_name}.bin"
        COMMAND "${CMAKE_OBJCOPY}" -O ihex "$<TARGET_FILE:${target_name}>" "$<TARGET_FILE_DIR:${target_name}>/${target_name}.hex"
        COMMAND "${CMAKE_SIZE}" "$<TARGET_FILE:${target_name}>"
        COMMENT "Generating .bin/.hex and reporting size for ${target_name}"
    )
endfunction()
