# The compiler warnings of all first-party C++ (static_analysis/D-35).
#
#   include(<repo>/cmake/DriveLinkWarnings.cmake)
#   drivelink_warnings(<target> [extra flags...])
#
# Every first-party target that compiles sources calls it, tests included. No other CMake
# file sets a warning flag; what one target needs beyond the shared set is an extra flag of
# its call. The flags apply to C++ only: vendored C keeps its own.
#
# Under ESP-IDF, call it with ${COMPONENT_LIB} after idf_component_register(), never for a
# whole project: ESP-IDF's own components don't pass these flags. ESP-IDF also runs each
# component's CMake file as a script to collect the requirements, so this file only
# defines the function.

include_guard(GLOBAL)

function(drivelink_warnings target)
    get_target_property(_type ${target} TYPE)
    if(_type STREQUAL "INTERFACE_LIBRARY") # a header-only ESP-IDF component
        return()
    endif()
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        return()
    endif()
    set(_flags -Wall -Wextra -Werror -Wconversion -Wshadow -Wdouble-promotion -Wsign-compare ${ARGN})
    target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${_flags}>")
endfunction()
