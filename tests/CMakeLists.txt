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
  gtest_discover_tests(lp_core_tests DISCOVERY_TIMEOUT 60)
endif()

# Test tools (media generators etc.): tests/tools/*.cpp, one executable each
file(GLOB LP_TEST_TOOLS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/*.cpp)
foreach(tool ${LP_TEST_TOOLS})
  get_filename_component(name ${tool} NAME_WE)
  add_executable(${name} ${tool})
  target_link_libraries(${name} PRIVATE lpcore)
endforeach()
