find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Multimedia Network OpenGL OpenGLWidgets Concurrent)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
file(GLOB LP_APP_SRC CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/*.h ${CMAKE_CURRENT_SOURCE_DIR}/*.qrc
  ${CMAKE_SOURCE_DIR}/src/ui/*.cpp ${CMAKE_SOURCE_DIR}/src/ui/*.h)
qt_add_executable(liveu-player MACOSX_BUNDLE WIN32 ${LP_APP_SRC})
target_include_directories(liveu-player PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/ui)
target_link_libraries(liveu-player PRIVATE lpcore Qt6::Widgets Qt6::Multimedia Qt6::Network Qt6::OpenGL Qt6::OpenGLWidgets Qt6::Concurrent)
set_target_properties(liveu-player PROPERTIES
  OUTPUT_NAME "LiveU Player"
  MACOSX_BUNDLE_GUI_IDENTIFIER tv.liveu.player
  MACOSX_BUNDLE_BUNDLE_NAME "LiveU Player"
  MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
  MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
if(NOT APPLE AND NOT WIN32)
  set_target_properties(liveu-player PROPERTIES OUTPUT_NAME liveu-player)
endif()

# Windows: embed the application icon + version info in the .exe
if(WIN32)
  set(LP_ICO "${CMAKE_SOURCE_DIR}/packaging/icons/LiveUPlayer.ico")
  file(TO_CMAKE_PATH "${LP_ICO}" LP_ICO)
  set(LP_RC "${CMAKE_CURRENT_BINARY_DIR}/liveu-player.rc")
  file(WRITE ${LP_RC} "IDI_ICON1 ICON \"${LP_ICO}\"\n")
  target_sources(liveu-player PRIVATE ${LP_RC})
endif()
