include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

if(NOT ESP_PLATFORM)
    add_library(drivelink_rtos_util STATIC
        "backend/native/src/clock_rule.cpp"
        "backend/native/src/device_clock.cpp"
        "backend/native/src/rtos_native.cpp")
    target_include_directories(drivelink_rtos_util PUBLIC "include" "backend/native/include")
    target_compile_features(drivelink_rtos_util PUBLIC cxx_std_20)
    find_package(Threads REQUIRED)
    target_link_libraries(drivelink_rtos_util PUBLIC Threads::Threads)
    drivelink_warnings(drivelink_rtos_util)

    # FreeRTOS's names for the programs that build diag's shared FreeRTOS backend, and for no other: the
    # STM32 timer tests have a FreeRTOS.h of their own.
    add_library(drivelink_rtos_util_freertos STATIC EXCLUDE_FROM_ALL "backend/native/freertos/src/freertos_native.cpp")
    target_include_directories(drivelink_rtos_util_freertos PUBLIC "backend/native/freertos/include")
    target_link_libraries(drivelink_rtos_util_freertos PUBLIC drivelink_rtos_util)
    drivelink_warnings(drivelink_rtos_util_freertos)
    return()
endif()

set(idf_backend "../../platforms/esp_idf/rtos_util")
idf_component_register(
    SRCS "backend/freertos/src/stoppable_task.cpp"
         "backend/freertos/src/rtos_sync.cpp"
         "${idf_backend}/src/task_platform.cpp"
    INCLUDE_DIRS "include" "${idf_backend}/include" "backend/freertos/include"
    REQUIRES freertos esp_common
)
drivelink_warnings(${COMPONENT_LIB})
