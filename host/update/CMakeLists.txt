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
  src/url.cpp src/http.cpp src/files.cpp src/cache.cpp src/channel.cpp src/package.cpp src/compatibility.cpp
  src/device.cpp src/plan.cpp src/method.cpp src/dfu_client.cpp src/dfu_usb.cpp src/dfu_method.cpp src/dfu_boards.cpp
  src/app_update.cpp src/backup.cpp src/updater.cpp
  ${CMAKE_CURRENT_BINARY_DIR}/generated/built_in.cpp)
target_include_directories(drivelink_update PUBLIC include PRIVATE src)
drivelink_warnings(drivelink_update)
target_link_libraries(drivelink_update PUBLIC drivelink::drivelink
  PRIVATE drivelink_libusb drivelink_ed25519 drivelink_unzip drivelink_config_yaml nlohmann_json::nlohmann_json)
if(WIN32)
  target_sources(drivelink_update PRIVATE src/http_winhttp.cpp src/app_setup_windows.cpp)
  target_compile_definitions(drivelink_update PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(drivelink_update PRIVATE winhttp shell32 ole32)
else()
  find_package(CURL 7.85 REQUIRED)
  target_sources(drivelink_update PRIVATE src/http_curl.cpp src/app_setup_other.cpp)
  target_link_libraries(drivelink_update PRIVATE CURL::libcurl)
endif()
