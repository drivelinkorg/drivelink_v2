cmake_minimum_required(VERSION 3.20)

# Test-only support library shared by aux_controller/test/native and (Phase 5)
# firmware/test/native: FakeBus, FakeHal and test board fixtures. Keeps
# aux_controller/common strictly embedded-only.

add_library(drivelink_aux_test_support STATIC
    ${CMAKE_CURRENT_LIST_DIR}/src/fake_bus.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/fake_hal.cpp
)
add_library(drivelink::aux_test_support ALIAS drivelink_aux_test_support)
target_include_directories(drivelink_aux_test_support PUBLIC ${CMAKE_CURRENT_LIST_DIR}/include)
target_link_libraries(drivelink_aux_test_support PUBLIC drivelink::aux_common)
target_compile_features(drivelink_aux_test_support PUBLIC cxx_std_20)
set_target_properties(drivelink_aux_test_support PROPERTIES CXX_EXTENSIONS OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(drivelink_aux_test_support PRIVATE -Wall -Wextra -Wconversion -Wshadow)
endif()

# Fake module hardware seams and a fake BoardIo for the runtime's SeamHal. A
# library of its own: it defines the seams' free functions, which a test
# binary must get from one place only. Only where the runtime is built
# (aux_controller/test/native); firmware/test/native has its own seam fakes.
if(NOT TARGET drivelink::aux_runtime)
    return()
endif()
add_library(drivelink_aux_seam_fakes STATIC ${CMAKE_CURRENT_LIST_DIR}/src/fake_seams.cpp)
add_library(drivelink::aux_seam_fakes ALIAS drivelink_aux_seam_fakes)
target_include_directories(drivelink_aux_seam_fakes PUBLIC ${CMAKE_CURRENT_LIST_DIR}/include)
target_link_libraries(drivelink_aux_seam_fakes PUBLIC drivelink::aux_runtime)
target_compile_features(drivelink_aux_seam_fakes PUBLIC cxx_std_20)
set_target_properties(drivelink_aux_seam_fakes PROPERTIES CXX_EXTENSIONS OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(drivelink_aux_seam_fakes PRIVATE -Wall -Wextra -Wconversion -Wshadow)
endif()
