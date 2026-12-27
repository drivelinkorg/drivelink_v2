cmake_minimum_required(VERSION 3.16)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_fixture_common STATIC
    src/cobs.cpp
    src/crc16.cpp
    src/codec.cpp
    src/pin_policy.cpp
    src/capture_reduce.cpp
    src/quad_schedule.cpp
    src/self_qual.cpp
)
add_library(drivelink::fixture_common ALIAS drivelink_fixture_common)

target_include_directories(drivelink_fixture_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_features(drivelink_fixture_common PUBLIC cxx_std_20)
drivelink_warnings(drivelink_fixture_common)
