include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_stm32_nor STATIC src/w25q64.cpp)
target_include_directories(drivelink_stm32_nor PUBLIC include)
target_compile_features(drivelink_stm32_nor PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_nor PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_nor)
