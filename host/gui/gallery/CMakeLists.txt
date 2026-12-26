include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

qt_add_executable(drivelink-style-gallery main.cpp picker_demo.cpp picker_demo.hpp)
drivelink_warnings(drivelink-style-gallery)
set_target_properties(drivelink-style-gallery PROPERTIES WIN32_EXECUTABLE FALSE)
qt_add_qml_module(drivelink-style-gallery
  URI DriveLink.Gallery
  VERSION 1.0
  QML_FILES Gallery.qml PickerGallery.qml
)
target_link_libraries(drivelink-style-gallery PRIVATE drivelink_gui_shell Qt6::Gui Qt6::Qml Qt6::Quick)
