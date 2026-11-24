find_package(GTest REQUIRED)
include(GoogleTest)

# Pure analysis tests (only lpanalysis): tests/unit/analysis_*.cpp
file(GLOB LP_ANALYSIS_TEST_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/unit/analysis_*.cpp)
if(LP_ANALYSIS_TEST_SRC)
  add_executable(lp_analysis_tests ${LP_ANALYSIS_TEST_SRC})
  target_link_libraries(lp_analysis_tests PRIVATE lpanalysis GTest::gtest_main)
  target_compile_definitions(lp_analysis_tests PRIVATE LP_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/media")
  gtest_discover_tests(lp_analysis_tests DISCOVERY_TIMEOUT 60)
endif()

# Core pipeline tests (lpcore + FFmpeg): tests/unit/core_*.cpp
file(GLOB LP_CORE_TEST_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/unit/core_*.cpp)
if(LP_CORE_TEST_SRC)
  add_executable(lp_core_tests ${LP_CORE_TEST_SRC})
  target_link_libraries(lp_core_tests PRIVATE lpcore GTest::gtest_main)
  target_compile_definitions(lp_core_tests PRIVATE LP_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/media")
  if(LP_NDI_SDK_DIR)
    # NDI receive tests (skip at run time when the NDI runtime cannot be loaded)
    target_compile_definitions(lp_core_tests PRIVATE LP_HAVE_NDI=1)
    target_include_directories(lp_core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tools ${LP_NDI_SDK_DIR}/include "${LP_NDI_SDK_DIR}/Include")
  endif()
  gtest_discover_tests(lp_core_tests DISCOVERY_TIMEOUT 60)
endif()

# Test tools (media generators etc.): tests/tools/*.cpp, one executable each
file(GLOB LP_TEST_TOOLS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/*.cpp)
foreach(tool ${LP_TEST_TOOLS})
  get_filename_component(name ${tool} NAME_WE)
  if(name STREQUAL "ndi_send" AND NOT LP_NDI_SDK_DIR)
    continue() # NDI test source: only with the NDI SDK
  endif()
  add_executable(${name} ${tool})
  target_link_libraries(${name} PRIVATE lpcore)
  if(name STREQUAL "ndi_send")
    # uses lpcore's runtime loader (the NDI library is dlopen'ed, never linked)
    target_compile_definitions(${name} PRIVATE LP_HAVE_NDI=1)
    target_include_directories(${name} PRIVATE ${LP_NDI_SDK_DIR}/include "${LP_NDI_SDK_DIR}/Include")
  endif()
endforeach()

# UI design-system tests (Format + Theme tokens): tests/unit/ui_*.cpp. The sources are compiled in directly
# (no GUI library target exists); Theme needs QtWidgets but tokensFor()/contrastRatio() need no QApplication.
file(GLOB LP_UI_TEST_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/unit/ui_*.cpp)
if(LP_UI_TEST_SRC AND LP_BUILD_GUI)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets)
  add_executable(lp_ui_tests ${LP_UI_TEST_SRC}
    ${CMAKE_SOURCE_DIR}/src/ui/theme/Format.cpp ${CMAKE_SOURCE_DIR}/src/ui/StreamUrl.cpp ${CMAKE_SOURCE_DIR}/src/ui/RemoteDisplay.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/theme/Theme.cpp ${CMAKE_SOURCE_DIR}/src/ui/theme/Theme.h)
  set_target_properties(lp_ui_tests PROPERTIES AUTOMOC ON)
  target_include_directories(lp_ui_tests PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/ui)
  target_link_libraries(lp_ui_tests PRIVATE lpanalysis Qt6::Widgets GTest::gtest_main)
  gtest_discover_tests(lp_ui_tests DISCOVERY_TIMEOUT 60)
endif()
