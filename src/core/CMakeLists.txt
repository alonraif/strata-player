# Playback + analysis pipeline on FFmpeg libraries. No Qt.
file(GLOB LP_CORE_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/*.h)
add_library(lpcore STATIC ${LP_CORE_SRC})
target_include_directories(lpcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
find_package(Threads REQUIRED)
target_link_libraries(lpcore PUBLIC lpanalysis PkgConfig::FFMPEG Threads::Threads)
if(LP_NDI_SDK_DIR)
  target_compile_definitions(lpcore PRIVATE LP_HAVE_NDI=1)
  target_include_directories(lpcore PRIVATE ${LP_NDI_SDK_DIR}/include "${LP_NDI_SDK_DIR}/Include")
endif()
target_link_libraries(lpcore PUBLIC ${CMAKE_DL_LIBS})

# Headless command line tool (probe / record / dump-events) - also used by integration tests.
if(EXISTS ${CMAKE_SOURCE_DIR}/src/cli/main.cpp)
  add_executable(liveu-cli ${CMAKE_SOURCE_DIR}/src/cli/main.cpp)
  target_link_libraries(liveu-cli PRIVATE lpcore)
endif()
