# libusb 1.0 as the target drivelink_libusb: USB for host/update (distribution/D-DU7a-2).
# LGPL-2.1-or-later, so it is always linked as a shared library.

# Puts the DLL beside a program that uses it. Ubuntu finds its library by itself.
function(drivelink_beside_libusb target)
  if(WIN32)
    add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_FILE:drivelink_libusb> $<TARGET_FILE_DIR:${target}> VERBATIM)
  endif()
endfunction()

if(TARGET drivelink_libusb)
  return()
endif()
if(NOT WIN32)
  find_path(DRIVELINK_LIBUSB_INCLUDE libusb.h PATH_SUFFIXES libusb-1.0 REQUIRED)
  find_library(DRIVELINK_LIBUSB_LIBRARY NAMES usb-1.0 REQUIRED)
  add_library(drivelink_libusb INTERFACE)
  target_include_directories(drivelink_libusb SYSTEM INTERFACE ${DRIVELINK_LIBUSB_INCLUDE})
  target_link_libraries(drivelink_libusb INTERFACE ${DRIVELINK_LIBUSB_LIBRARY})
  return()
endif()

# Windows: a DLL from the official archive, whose own build needs a POSIX shell or Visual Studio. The sources are
# those of OS_WINDOWS_SRC in its libusb/Makefile.am.
include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/SharedDeps.cmake)
FetchContent_Declare(libusb
  URL https://github.com/libusb/libusb/releases/download/v1.0.30/libusb-1.0.30.tar.bz2
  URL_HASH SHA256=fea36f34f9156400209595e300840767ab1a385ede1dc7ee893015aea9c6dbaf
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(libusb)
enable_language(RC)
set(_libusb ${libusb_SOURCE_DIR}/libusb)
add_library(drivelink_libusb SHARED ${_libusb}/core.c ${_libusb}/descriptor.c ${_libusb}/hotplug.c ${_libusb}/io.c
  ${_libusb}/strerror.c ${_libusb}/sync.c ${_libusb}/os/events_windows.c ${_libusb}/os/threads_windows.c
  ${_libusb}/os/windows_common.c ${_libusb}/os/windows_usbdk.c ${_libusb}/os/windows_winusb.c
  ${_libusb}/libusb-1.0.rc ${_libusb}/libusb-1.0.def)
set_target_properties(drivelink_libusb PROPERTIES PREFIX "" OUTPUT_NAME libusb-1.0 C_STANDARD 11 C_EXTENSIONS ON)
# What its configure writes for MinGW.
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/libusb/config.h CONTENT
"#define DEFAULT_VISIBILITY __attribute__ ((visibility (\"default\")))
#define ENABLE_LOGGING 1
#define PLATFORM_WINDOWS 1
#define PRINTF_FORMAT(a, b) __attribute__ ((__format__ (__printf__, a, b)))
#define HAVE_STRUCT_TIMESPEC 1
#define _GNU_SOURCE 1
" @ONLY)
target_include_directories(drivelink_libusb SYSTEM PRIVATE ${CMAKE_BINARY_DIR}/libusb PUBLIC ${_libusb})
target_compile_definitions(drivelink_libusb PRIVATE _WIN32_WINNT=0x0A00)
target_compile_options(drivelink_libusb PRIVATE $<$<COMPILE_LANGUAGE:C>:-w>)
