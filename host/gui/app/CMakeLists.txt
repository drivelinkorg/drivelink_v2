include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

qt_add_library(drivelink_gui_shell STATIC)
qt_add_qml_module(drivelink_gui_shell URI DriveLink.Shell VERSION 1.0 NO_PLUGIN
  OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/DriveLink/Shell
  QML_FILES Shell.qml Card.qml InfoRow.qml ConnectPage.qml DevicePage.qml FaultsDrawer.qml UpdateDialog.qml OtaDialog.qml AuxUpdateDialog.qml AuxControllersPage.qml
  LayoutPage.qml LayoutDialogs.qml LayoutHardwareDialog.qml TargetRow.qml ParamRow.qml PendingChangeText.qml DeviceSettingsCard.qml ActionRow.qml SettingsPage.qml UpdateCard.qml FirmwarePage.qml FirmwareDialog.qml VersionRow.qml CommandLine.qml MonitorPage.qml TunePage.qml IdentifyCards.qml PlotArea.qml PlotLegend.qml PlotTimeAxis.qml Popover.qml Callout.qml PlotCutMarkers.qml
   AgentTab.qml RemoteCards.qml LeaseDialogs.qml WindowEdges.qml FilePickerSurface.qml FileRequest.qml
  # PlotItem draws Monitor's and Tune's plots (registered by qml_register_types_DriveLink_Shell).
  # WindowFrame removes the system title bar.
   SOURCES plot_item.cpp plot_item.hpp window_frame.cpp window_frame.hpp
   ../backend/file_picker.cpp ../backend/file_picker.hpp)
target_include_directories(drivelink_gui_shell PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
drivelink_warnings(drivelink_gui_shell)
target_link_libraries(drivelink_gui_shell PUBLIC drivelink_gui_style drivelink_gui_backend drivelink_gui_modules Qt6::Qml Qt6::Quick)
qt_add_executable(drivelink-gui main.cpp options.cpp options.hpp
  screenshots.cpp screenshots.hpp screenshots_update.cpp screenshots_live.cpp)
drivelink_warnings(drivelink-gui)
if(WIN32)
  target_sources(drivelink-gui PRIVATE drivelink-gui.rc)
endif()
# A console program by default: diagnostics and screenshot failures need
# stderr. The installer's Release build is a Windows GUI program (no console
# window); main() then attaches to the parent console when started from one.
option(DRIVELINK_GUI_WIN32 "Build drivelink-gui as a Windows GUI program (no console window)" OFF)
set_target_properties(drivelink-gui PROPERTIES WIN32_EXECUTABLE ${DRIVELINK_GUI_WIN32})
target_link_libraries(drivelink-gui PRIVATE drivelink_gui_backend drivelink_gui_shell)
drivelink_beside_libusb(drivelink-gui)
