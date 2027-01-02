# drivelink_update (distribution/D-27): finds, downloads and checks versions of DriveLink.
# No Qt. libdrivelink doesn't know it, so the ROS plugin gets no HTTP or signature code.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/DriveLinkWarnings.cmake)
include(../cmake/Json.cmake)
include(../cmake/Libusb.cmake)
set(_vendor ${CMAKE_CURRENT_SOURCE_DIR}/../../vendor)

# Ed25519, and reading zip files. vendor/ holds their sources unchanged.
add_library(drivelink_ed25519 STATIC ${_vendor}/monocypher/monocypher.c ${_vendor}/monocypher/monocypher-ed25519.c)
target_include_directories(drivelink_ed25519 SYSTEM PUBLIC ${_vendor}/monocypher)
add_library(drivelink_unzip STATIC ${_vendor}/miniz/miniz.c ${_vendor}/miniz/miniz_tinfl.c ${_vendor}/miniz/miniz_zip.c)
target_include_directories(drivelink_unzip SYSTEM PUBLIC ${_vendor}/miniz ${CMAKE_CURRENT_SOURCE_DIR}/miniz)
# Reading only, and only from memory.
target_compile_definitions(drivelink_unzip PUBLIC MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_DEFLATE_APIS
  MINIZ_NO_ZLIB_APIS MINIZ_NO_ZLIB_COMPATIBLE_NAMES)

# The ROM loader of an ESP32-S3 over its serial port. vendor/ has neither the flasher stubs nor the eFuse sources, and
# host/test/no_efuse_writer.py keeps the latter out of our programs. Objects, like the two below: MinGW's `ar` can fail when
# several archives are written into one folder at the same time.
set(_flasher ${_vendor}/esp_serial_flasher)
add_library(drivelink_esp_serial_flasher OBJECT ${_flasher}/src/esp_loader.c ${_flasher}/src/esp_loader_security.c
  ${_flasher}/src/esp_targets.c ${_flasher}/src/md5_hash.c ${_flasher}/src/protocol_serial.c
  ${_flasher}/src/protocol_uart.c ${_flasher}/src/slip.c)
target_include_directories(drivelink_esp_serial_flasher SYSTEM PRIVATE ${_flasher}/include ${_flasher}/private_include)
target_compile_definitions(drivelink_esp_serial_flasher PRIVATE SERIAL_FLASHER_LOG_LEVEL=0)
# What stands for its other buses is ours.
add_library(drivelink_serial_only OBJECT esp_serial_flasher/serial_only.c)
target_include_directories(drivelink_serial_only SYSTEM PRIVATE ${_flasher}/include ${_flasher}/private_include)
target_compile_definitions(drivelink_serial_only PRIVATE SERIAL_FLASHER_LOG_LEVEL=0)
drivelink_warnings(drivelink_serial_only)

# Apart from the rest, because Asio needs other settings of the Windows headers.
add_library(drivelink_board_port OBJECT src/board_port.cpp)
target_include_directories(drivelink_board_port PRIVATE include src)
drivelink_warnings(drivelink_board_port)
target_link_libraries(drivelink_board_port PRIVATE drivelink_asio)

# The schemas and the public keys are part of the program.
set(_channels ${CMAKE_CURRENT_SOURCE_DIR}/../../packaging/channels)
foreach(_name package.schema index.schema keys)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_channels}/${_name}.json)
  string(REPLACE "." "_" _variable ${_name})
  file(READ ${_channels}/${_name}.json _${_variable})
endforeach()
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/built_in.cpp CONTENT
"// Written by host/update/CMakeLists.txt from packaging/channels.
#include \"built_in.hpp\"
namespace drivelink::update::built_in {
const char *const kPackageSchema = R\"json(@_package_schema@)json\";
const char *const kIndexSchema = R\"json(@_index_schema@)json\";
const char *const kKeys = R\"json(@_keys@)json\";
}
" @ONLY)

add_library(drivelink_update STATIC src/error.cpp src/version.cpp src/json.cpp src/record.cpp src/index.cpp
  src/url.cpp src/http.cpp src/files.cpp src/cache.cpp src/channel.cpp src/channel_refresh.cpp src/package.cpp src/compatibility.cpp
  src/device.cpp src/plan.cpp src/method.cpp src/dfu_client.cpp src/dfu_usb.cpp src/dfu_method.cpp src/dfu_boards.cpp
  src/app_update.cpp src/debian.cpp src/backup.cpp src/updater.cpp src/rom_loader.cpp src/serial_rom.cpp src/kept_plan.cpp
  $<TARGET_OBJECTS:drivelink_esp_serial_flasher> $<TARGET_OBJECTS:drivelink_serial_only> $<TARGET_OBJECTS:drivelink_board_port>
  ${CMAKE_CURRENT_BINARY_DIR}/generated/built_in.cpp)
target_include_directories(drivelink_update PUBLIC include PRIVATE src)
target_include_directories(drivelink_update SYSTEM PRIVATE ${_flasher}/include ${_flasher}/private_include)
target_compile_definitions(drivelink_update PRIVATE SERIAL_FLASHER_LOG_LEVEL=0)
drivelink_warnings(drivelink_update)
target_link_libraries(drivelink_update PUBLIC drivelink::drivelink
  PRIVATE drivelink_libusb drivelink_ed25519 drivelink_unzip drivelink_config_yaml nlohmann_json::nlohmann_json)
if(WIN32)
  target_sources(drivelink_update PRIVATE src/http_winhttp.cpp src/app_setup_windows.cpp src/dfu_driver_windows.cpp)
  target_compile_definitions(drivelink_update PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(drivelink_update PRIVATE winhttp shell32 ole32 setupapi cfgmgr32)
else()
  find_package(CURL 7.85 REQUIRED)
  target_sources(drivelink_update PRIVATE src/http_curl.cpp src/app_setup_linux.cpp src/dfu_driver_other.cpp src/process.cpp src/system_update.cpp)
  target_link_libraries(drivelink_update PRIVATE CURL::libcurl)

  # The helper that installs DriveLink's packages as administrator, and one for the tests alone with the keys and the
  # address of a test. Never package the second.
  set(_apt ${CMAKE_CURRENT_SOURCE_DIR}/../../packaging/apt)
  foreach(_name drivelink-archive-keyring drivelink-main-archive-keyring)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_apt}/${_name}.asc)
    string(REPLACE "-" "_" _variable ${_name})
    file(READ ${_apt}/${_name}.asc _${_variable})
  endforeach()
  file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/apt_keys.hpp CONTENT
"// Written by host/update/CMakeLists.txt from packaging/apt.
#pragma once
namespace drivelink::update::built_in {
inline constexpr const char *kAptKey = R\"asc(@_drivelink_archive_keyring@)asc\";
inline constexpr const char *kAptMainKey = R\"asc(@_drivelink_main_archive_keyring@)asc\";
}
" @ONLY)
  add_executable(drivelink-update-helper helper/main.cpp helper/source.cpp)
  add_executable(drivelink-update-helper-test helper/main.cpp helper/source_test.cpp)
  foreach(_program drivelink-update-helper drivelink-update-helper-test)
    target_include_directories(${_program} PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
    drivelink_warnings(${_program})
    target_link_libraries(${_program} PRIVATE drivelink_update nlohmann_json::nlohmann_json)
  endforeach()
endif()
