# Test builds with GCC's sanitizers, on Linux.
#
#   include(<repo>/cmake/DriveLinkSanitize.cmake) # after project(), before the first target
#   cmake ... -DDRIVELINK_SANITIZE=address        # address and undefined behaviour
#   cmake ... -DDRIVELINK_SANITIZE=thread
#
# The flags apply to everything built below the including directory, vendored code too. In such
# a build a warning is no error (static_analysis/D-42). tools/sanitizers.py runs the tests with
# the options they need, and first the program sanitizer_control, whose planted bugs prove that
# the build finds any.

include_guard(GLOBAL)
include(${CMAKE_CURRENT_LIST_DIR}/DriveLinkWarnings.cmake)

set(DRIVELINK_SANITIZE "" CACHE STRING "Sanitizer of a test build: empty, address or thread")

if(DRIVELINK_SANITIZE)
    if(WIN32 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        message(FATAL_ERROR "DRIVELINK_SANITIZE needs GCC on Linux")
    endif()
    if(DRIVELINK_SANITIZE STREQUAL "address")
        set(_sanitize -fsanitize=address,undefined)
        add_compile_options(${_sanitize})
        # As shared libraries the two runtimes don't share their settings: a report of undefined
        # behaviour then goes to stderr, which a test that starts a program may drop.
        add_link_options(-static-libasan -static-libubsan)
    elseif(DRIVELINK_SANITIZE STREQUAL "thread")
        set(_sanitize -fsanitize=thread)
        add_compile_options(${_sanitize} -Wno-tsan)
    else()
        message(FATAL_ERROR "DRIVELINK_SANITIZE is address or thread, not '${DRIVELINK_SANITIZE}'")
    endif()
    # -O1 as the sanitizers' manual advises: three times as fast as no optimization.
    add_compile_options(-O1 -g -fno-omit-frame-pointer)
    add_link_options(${_sanitize})

    find_package(Threads REQUIRED)
    add_executable(sanitizer_control ${CMAKE_CURRENT_LIST_DIR}/sanitizer_control.cpp)
    drivelink_warnings(sanitizer_control)
    target_link_libraries(sanitizer_control PRIVATE Threads::Threads)
    set_target_properties(sanitizer_control PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
endif()
