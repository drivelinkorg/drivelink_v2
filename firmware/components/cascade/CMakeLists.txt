# Pure C++20: no IDF dependency. Shared with the aux controller targets.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

idf_component_register(SRCS "src/cascade.cpp" INCLUDE_DIRS "include" REQUIRES pid)
drivelink_warnings(${COMPONENT_LIB})
