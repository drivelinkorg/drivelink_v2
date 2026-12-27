include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_stm32_octospi STATIC src/indirect.cpp)
target_include_directories(drivelink_stm32_octospi PUBLIC include)
target_compile_features(drivelink_stm32_octospi PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_octospi PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_octospi)
target_link_libraries(drivelink_stm32_octospi PUBLIC drivelink_stm32_nor PRIVATE drivelink_stm32_cmsis)
