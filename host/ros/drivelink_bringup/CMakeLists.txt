cmake_minimum_required(VERSION 3.24)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkVersion.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)
project(drivelink_bringup VERSION ${DRIVELINK_VERSION} LANGUAGES CXX)

find_package(ament_cmake REQUIRED)
find_package(controller_manager_msgs REQUIRED)
find_package(diagnostic_msgs REQUIRED)
find_package(drivelink REQUIRED)
find_package(lifecycle_msgs REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_srvs REQUIRED)

add_executable(diagnostics src/diagnostics.cpp)
target_compile_features(diagnostics PRIVATE cxx_std_23)
drivelink_warnings(diagnostics -Wpedantic)
target_link_libraries(diagnostics PRIVATE drivelink::drivelink rclcpp::rclcpp
  ${controller_manager_msgs_TARGETS} ${diagnostic_msgs_TARGETS} ${lifecycle_msgs_TARGETS} ${std_srvs_TARGETS})
install(TARGETS diagnostics DESTINATION lib/${PROJECT_NAME})
install(DIRECTORY config launch urdf DESTINATION share/${PROJECT_NAME})

if(BUILD_TESTING)
  find_package(ament_cmake_gtest REQUIRED)
  ament_add_gtest(test_recovery test/test_recovery.cpp)
  target_compile_features(test_recovery PRIVATE cxx_std_23)
  drivelink_warnings(test_recovery -Wpedantic)

  if("$ENV{DRIVELINK_HW_INTEGRATION}")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    ament_add_test(test_bringup TIMEOUT 240 GENERATE_RESULT_FOR_RETURN_CODE_ZERO
      COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/../../test/ros_bringup_check.py --mock)
    ament_add_test(test_bringup_without_imu TIMEOUT 240 GENERATE_RESULT_FOR_RETURN_CODE_ZERO
      COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/../../test/ros_bringup_check.py --mock --imu-label=)
    ament_add_test(test_bringup_relative_yaw TIMEOUT 240 GENERATE_RESULT_FOR_RETURN_CODE_ZERO
      COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/../../test/ros_bringup_check.py --mock --launch-only
      --imu-model mpu6050 --imu-orientation relative-yaw)
    ament_add_test(test_bringup_unknown_orientation TIMEOUT 240 GENERATE_RESULT_FOR_RETURN_CODE_ZERO
      COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/../../test/ros_bringup_check.py --mock --launch-only
      --imu-orientation unknown)
  endif()
endif()

ament_package()
