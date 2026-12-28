# Platform-independent registry, loop, command and persistence code.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

set(core_sources
    "src/capture_service.cpp"
    "src/ota_service.cpp"
    "src/aux_update_service.cpp"
    "src/testgen_service.cpp"
    "src/command_service.cpp"
    "src/command_system.cpp"
    "src/command_layout.cpp"
    "src/command_groups.cpp"
    "src/command_describe.cpp"
    "src/group_service.cpp"
    "src/source_service.cpp"
    "src/config_blob.cpp"
    "src/core.cpp"
    "src/safety.cpp"
    "src/crc32.cpp"
    "src/instance.cpp"
    "src/layout_validation.cpp"
    "src/loop.cpp"
    "src/loop_instance.cpp"
    "src/param_service.cpp"
    "src/pending_layout.cpp"
    "src/boot.cpp"
    "src/link_service.cpp"
    "src/link_settings.cpp"
    "src/persistence.cpp"
    "src/pin_drive.cpp"
    "src/ram_estimate.cpp"
    "src/registry.cpp"
    "src/value.cpp"
    "src/wiring_order.cpp"
)

# CoreLink is shared FreeRTOS code; each platform supplies the hooks in
# core_link_platform.hpp and its core_link_platform_config.hpp (multi_controller/D-118).
set(core_freertos_sources "backend/freertos/src/core_link.cpp")

if(ESP_PLATFORM)
    set(idf_backend "../../platforms/esp_idf/core")
    idf_component_register(
        SRCS ${core_sources} ${core_freertos_sources} "${idf_backend}/src/core_config_idf.cpp"
             "${idf_backend}/src/core_link_platform_idf.cpp"
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "priv_include" "backend/freertos/include" "${idf_backend}/include"
        REQUIRES core_os protocol hwcaps
        PRIV_REQUIRES link diag pin_drive)
    drivelink_warnings(${COMPONENT_LIB})
else()
    if(NOT TARGET drivelink_pin_drive)
        add_subdirectory(../pin_drive ${CMAKE_CURRENT_BINARY_DIR}/pin_drive)
    endif()
    add_library(drivelink_core STATIC ${core_sources})
    target_include_directories(drivelink_core PUBLIC "include" PRIVATE "priv_include")
    target_link_libraries(drivelink_core PUBLIC drivelink_core_os drivelink::protocol drivelink::hwcaps drivelink_pin_drive
        PRIVATE drivelink_diag)
    target_compile_features(drivelink_core PUBLIC cxx_std_23)
    drivelink_warnings(drivelink_core)
    # A FreeRTOS target outside IDF (the H723) adds CoreLink. It links link,
    # diag and rtos_util, and supplies the hooks and
    # core_link_platform_config.hpp (multi_controller/D-118).
    if(DRIVELINK_CORE_FREERTOS)
        target_sources(drivelink_core PRIVATE ${core_freertos_sources})
        target_include_directories(drivelink_core PUBLIC "backend/freertos/include")
    endif()
endif()
