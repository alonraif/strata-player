find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Multimedia Network OpenGL OpenGLWidgets Concurrent Svg)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
file(GLOB LP_APP_SRC CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/*.h ${CMAKE_CURRENT_SOURCE_DIR}/*.qrc
  ${CMAKE_SOURCE_DIR}/src/ui/*.cpp ${CMAKE_SOURCE_DIR}/src/ui/*.h
  ${CMAKE_SOURCE_DIR}/src/ui/theme/*.cpp ${CMAKE_SOURCE_DIR}/src/ui/theme/*.h
  ${CMAKE_SOURCE_DIR}/src/ui/widgets/*.cpp ${CMAKE_SOURCE_DIR}/src/ui/widgets/*.h)
qt_add_executable(strata-player MACOSX_BUNDLE WIN32 ${LP_APP_SRC})
target_include_directories(strata-player PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/ui)
target_link_libraries(strata-player PRIVATE lpcore Qt6::Widgets Qt6::Multimedia Qt6::Network Qt6::OpenGL Qt6::OpenGLWidgets Qt6::Concurrent Qt6::Svg)
set_target_properties(strata-player PROPERTIES
  OUTPUT_NAME "Strata Player"
  MACOSX_BUNDLE_GUI_IDENTIFIER tv.liveu.strata
  MACOSX_BUNDLE_BUNDLE_NAME "Strata Player"
  MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
  MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
# macOS: app icon in the bundle (Info.plist.in already names CFBundleIconFile StrataPlayer), so dev builds get it too
if(APPLE)
  set(LP_ICNS "${CMAKE_SOURCE_DIR}/packaging/icons/StrataPlayer.icns")
  set_source_files_properties(${LP_ICNS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  target_sources(strata-player PRIVATE ${LP_ICNS})
  set_target_properties(strata-player PROPERTIES MACOSX_BUNDLE_ICON_FILE StrataPlayer.icns)
endif()
if(NOT APPLE AND NOT WIN32)
  set_target_properties(strata-player PROPERTIES OUTPUT_NAME strata-player)
endif()

# Windows: embed the application icon + version info in the .exe
if(WIN32)
  set(LP_ICO "${CMAKE_SOURCE_DIR}/packaging/icons/StrataPlayer.ico")
  file(TO_CMAKE_PATH "${LP_ICO}" LP_ICO)
  set(LP_RC "${CMAKE_CURRENT_BINARY_DIR}/strata-player.rc")
  file(WRITE ${LP_RC} "IDI_ICON1 ICON \"${LP_ICO}\"\n")
  target_sources(strata-player PRIVATE ${LP_RC})
endif()
