# STM32 GPIO helper. The source names the family (its port clock register);
# the H7 build is the only one so far.
add_library(drivelink_stm32_gpio STATIC src/gpio_h7.cpp)
target_include_directories(drivelink_stm32_gpio PUBLIC include)
target_compile_features(drivelink_stm32_gpio PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_gpio PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(drivelink_stm32_gpio PRIVATE -Wall -Wextra -Werror)
target_link_libraries(drivelink_stm32_gpio PRIVATE drivelink_stm32_cmsis)
