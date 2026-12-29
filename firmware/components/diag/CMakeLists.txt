include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

set(diag_sources "src/diag_protocol.cpp" "src/diag_table.cpp")

# diag implements core_os's sink (core_os/diag_sink.hpp) in each backend:
# diag_sink_freertos.cpp and diag_sink_native.cpp. core_os calls it without
# depending on diag, so a program that links core_os links diag too, and a
# native one also the sink of its choice (simulation/D-78).
#
# The FreeRTOS backend is shared by the FreeRTOS targets; each platform supplies diag_platform.hpp's hooks and its
# diag_platform_config.hpp (multi_controller/D-118).
set(diag_freertos_sources
    "backend/freertos/src/diag.cpp"
    "backend/freertos/src/diag_reporter.cpp"
    "backend/freertos/src/diag_sink_freertos.cpp")

if(ESP_PLATFORM)
    set(idf_backend "../../platforms/esp_idf/diag")
    idf_component_register(
        SRCS ${diag_sources} ${diag_freertos_sources} "${idf_backend}/src/diag_platform_idf.cpp"
        INCLUDE_DIRS "include" "${idf_backend}/include"
        PRIV_INCLUDE_DIRS "priv_include" "backend/freertos/include" "backend/freertos/src"
        REQUIRES protocol
        PRIV_REQUIRES core_os freertos link rtos_util esp_timer esp_system esp_app_format)
    drivelink_warnings(${COMPONENT_LIB})
else()
    add_library(drivelink_diag STATIC ${diag_sources})
    target_include_directories(drivelink_diag PUBLIC "include" PRIVATE "priv_include")
    target_link_libraries(drivelink_diag PUBLIC drivelink_core_os drivelink::protocol)
    target_compile_features(drivelink_diag PUBLIC cxx_std_23)
    drivelink_warnings(drivelink_diag)
    # A FreeRTOS target outside IDF (the H723) adds the shared backend. It
    # links FreeRTOS, link and rtos_util, and supplies the hooks and
    # diag_platform_config.hpp (multi_controller/D-118).
    if(DRIVELINK_DIAG_FREERTOS)
        target_sources(drivelink_diag PRIVATE ${diag_freertos_sources})
        target_include_directories(drivelink_diag PRIVATE "backend/freertos/include" "backend/freertos/src")
    else()
        # Natively each program links one of two sinks itself (simulation/D-78). They are object libraries, so the
        # order of the archives never decides which one it gets, and a program that names both doesn't link.
        #
        # The recording one, for tests that read back what was reported.
        add_library(drivelink_diag_recording OBJECT EXCLUDE_FROM_ALL "backend/native/src/diag_sink_native.cpp")
        target_include_directories(drivelink_diag_recording PUBLIC "backend/native/include" PRIVATE "priv_include")
        target_link_libraries(drivelink_diag_recording PUBLIC drivelink_diag)
        drivelink_warnings(drivelink_diag_recording)
        # The device's, with its Reporter. The program that links it supplies the hooks, and the folder of its
        # diag_platform_config.hpp with target_include_directories(drivelink_diag_device PRIVATE ...).
        add_library(drivelink_diag_device OBJECT EXCLUDE_FROM_ALL
            ${diag_freertos_sources} "backend/native/src/diag_restart.cpp")
        target_include_directories(drivelink_diag_device
            PUBLIC "backend/native/include" "backend/freertos/include"
            PRIVATE "priv_include" "backend/freertos/src")
        target_link_libraries(drivelink_diag_device PUBLIC drivelink_diag drivelink_link drivelink_rtos_util_freertos)
        drivelink_warnings(drivelink_diag_device)
    endif()
endif()
