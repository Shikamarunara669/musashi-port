# FSR 2, FSR 3 and AMD's frame generation on top of paraLLEl-GS (gs_temporal.hpp).
add_library(gs_temporal STATIC gs_temporal.cpp gs_fsr4.cpp)
target_include_directories(gs_temporal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gs_temporal PUBLIC parallel-gs PRIVATE ffx_port granite-volk granite-volk-headers)
target_include_directories(gs_temporal PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/fidelityfx/api)
set_target_properties(gs_temporal PROPERTIES CXX_STANDARD 17 POSITION_INDEPENDENT_CODE ON)
