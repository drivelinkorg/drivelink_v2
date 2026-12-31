# The clock, mutex, event, TaskTimer and real-time guard behind core_os/*.hpp,
# below core_os so that every image can link them (README.md). Select a backend
# by source and include directory. An STM32 target builds it with
# drivelink_stm32_os_base_library() instead (platforms/stm32/cmake).
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

if(NOT ESP_PLATFORM)
    # realtime_native.cpp replaces operator new and defines the --wrap hooks of
    # malloc: a program that links this library also passes
    # -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc. One that needs only the
    # types takes the include directory.
    add_library(drivelink_os_base STATIC
        "backend/native/src/clock_native.cpp"
        "backend/native/src/realtime_native.cpp"
        "backend/native/src/sync_native.cpp"
        "backend/native/src/timed_wait.cpp")
    target_include_directories(drivelink_os_base PUBLIC "include" "backend/native/include")
    find_package(Threads REQUIRED)
    target_link_libraries(drivelink_os_base PUBLIC drivelink_rtos_util Threads::Threads)
    target_compile_features(drivelink_os_base PUBLIC cxx_std_20)
    drivelink_warnings(drivelink_os_base)
    return()
endif()

set(idf_backend "../../platforms/esp_idf/os_base")
idf_component_register(
    SRCS "${idf_backend}/src/clock.cpp"
         "${idf_backend}/src/task_timer.cpp"
         "backend/freertos/src/realtime_noop.cpp"
         "backend/freertos/src/sync.cpp"
    INCLUDE_DIRS "include" "backend/freertos/include" "${idf_backend}/include"
    REQUIRES rtos_util freertos esp_timer
)
drivelink_warnings(${COMPONENT_LIB})
