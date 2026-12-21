# The buffer ownership the STM32 slave drivers share (README.md): pure C++20,
# built everywhere; spi_v1_slave/ and i2c_v1_slave/ link it.
if(NOT TARGET drivelink_stm32_slave_buffers)
    add_library(drivelink_stm32_slave_buffers STATIC src/slave_buffers.cpp)
    target_include_directories(drivelink_stm32_slave_buffers PUBLIC include)
    target_compile_features(drivelink_stm32_slave_buffers PUBLIC cxx_std_20)
    set_target_properties(drivelink_stm32_slave_buffers PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(drivelink_stm32_slave_buffers PRIVATE -Wall -Wextra -Werror)
endif()
