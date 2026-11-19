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
