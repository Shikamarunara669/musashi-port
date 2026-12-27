# AMD FidelityFX SDK 1.1.4 (MIT): FSR 2, FSR 3 upscaler, optical flow and frame interpolation with its Vulkan backend.
# Shaders: build_shaders.py. Local changes are marked "musashi-port".
add_library(ffx_port STATIC src/ffx_vk.cpp src/ffx_shader_blobs.cpp src/fsr2/ffx_fsr2.cpp src/fsr3upscaler/ffx_fsr3upscaler.cpp
    src/opticalflow/ffx_opticalflow.cpp src/frameinterpolation/ffx_frameinterpolation.cpp
    src/shared/ffx_assert.cpp src/shared/ffx_message.cpp src/shared/ffx_object_management.cpp src/shared/ffx_breadcrumbs_list.cpp)
target_include_directories(ffx_port PUBLIC include PRIVATE src src/shared include/FidelityFX/gpu)
target_link_libraries(ffx_port PRIVATE granite-volk granite-volk-headers granite-vulkan)
set_target_properties(ffx_port PROPERTIES CXX_STANDARD 17 POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(ffx_port PRIVATE /FI${CMAKE_CURRENT_SOURCE_DIR}/src/port.h)
else()
    target_compile_options(ffx_port PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/src/port.h)
endif()
if(NOT MSVC OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    target_compile_options(ffx_port PRIVATE -w -fno-strict-aliasing)
endif()
