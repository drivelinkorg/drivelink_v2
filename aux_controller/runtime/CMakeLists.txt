cmake_minimum_required(VERSION 3.20)

# Aux firmware runtime: target-shared, not pure (README.md). FreeRTOS,
# rtos_util and core_os::nowUs() for the link and stats tasks; per-platform
# adapters for the rest.
#
#   - Under ESP-IDF this directory is the `runtime` component (the S3 aux
#     target adds it through EXTRA_COMPONENT_DIRS) with the IDF adapters
#     from idf/.
#   - Otherwise it is a static library of the pure parts (the stats
#     formatter, the schedule, the seam Hal) for the native tests and the
#     STM32 targets.
#   - With DRIVELINK_AUX_RUNTIME_PLATFORM set to stm32 (an STM32 aux target,
#     which defines drivelink_os_base, drivelink_rtos_util,
#     drivelink_stm32_iwdg and drivelink_link first), also drivelink_aux_runtime_stm32: the tasks and
#     the STM32 adapters from stm32/.

set(DRIVELINK_AUX_RUNTIME_PURE_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/src/seam_hal.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/stats_format.cpp
)

if(ESP_PLATFORM)
    idf_component_register(
        SRCS ${DRIVELINK_AUX_RUNTIME_PURE_SOURCES}
             "src/link_runner.cpp"
             "src/stats_task.cpp"
             "idf/src/idf_adapters.cpp"
        INCLUDE_DIRS "include" "idf/include"
        REQUIRES common module_seams os_base rtos_util freertos esp_hw_support
        PRIV_REQUIRES esp_system log
    )
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wconversion -Wshadow)
    return()
endif()

set(COMPONENTS_DIR ${CMAKE_CURRENT_LIST_DIR}/../../firmware/components)
add_library(drivelink_aux_runtime STATIC ${DRIVELINK_AUX_RUNTIME_PURE_SOURCES})
add_library(drivelink::aux_runtime ALIAS drivelink_aux_runtime)
target_include_directories(drivelink_aux_runtime PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/include
    # The seams and the core_os types they use (the IDF build's module_seams).
    ${COMPONENTS_DIR}/mod_motor/include
    ${COMPONENTS_DIR}/mod_servo/include
    ${COMPONENTS_DIR}/pin_drive/include
    ${COMPONENTS_DIR}/core_os/include
    ${COMPONENTS_DIR}/os_base/include
)
target_link_libraries(drivelink_aux_runtime PUBLIC drivelink::aux_common)
target_compile_features(drivelink_aux_runtime PUBLIC cxx_std_20)
set_target_properties(drivelink_aux_runtime PROPERTIES CXX_EXTENSIONS OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(drivelink_aux_runtime PRIVATE -Wall -Wextra -Wconversion -Wshadow)
endif()

if(DRIVELINK_AUX_RUNTIME_PLATFORM STREQUAL "stm32")
    add_library(drivelink_aux_runtime_stm32 STATIC
        ${CMAKE_CURRENT_LIST_DIR}/src/link_runner.cpp
        ${CMAKE_CURRENT_LIST_DIR}/src/stats_task.cpp
        ${CMAKE_CURRENT_LIST_DIR}/stm32/src/stm32_adapters.cpp
    )
    target_include_directories(drivelink_aux_runtime_stm32 PUBLIC ${CMAKE_CURRENT_LIST_DIR}/stm32/include)
    target_link_libraries(drivelink_aux_runtime_stm32 PUBLIC
        drivelink_aux_runtime drivelink_os_base drivelink_rtos_util drivelink_link PRIVATE drivelink_stm32_iwdg)
    set_target_properties(drivelink_aux_runtime_stm32 PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(drivelink_aux_runtime_stm32 PRIVATE -Wall -Wextra -Wconversion -Wshadow -Werror)
elseif(DRIVELINK_AUX_RUNTIME_PLATFORM)
    message(FATAL_ERROR "DRIVELINK_AUX_RUNTIME_PLATFORM: only stm32 is known")
endif()
