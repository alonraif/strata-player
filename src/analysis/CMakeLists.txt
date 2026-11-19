# Pure C++ analysis library: no FFmpeg, no Qt. Unit-testable.
file(GLOB LP_ANALYSIS_SRC CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp ${CMAKE_CURRENT_SOURCE_DIR}/*.h)
add_library(lpanalysis STATIC ${LP_ANALYSIS_SRC})
target_include_directories(lpanalysis PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lpanalysis PUBLIC nlohmann_json::nlohmann_json PRIVATE ${LP_EBUR128_TARGET})
