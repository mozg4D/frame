cmake_minimum_required(VERSION 3.28)
cmake_policy(SET CMP0091 NEW)
project(FrameNative VERSION 0.1.0 LANGUAGES C CXX)

option(FRAME_STATIC_CRT "Link MSVC static runtime (/MT) for zero-dependency single-file Frame.exe" OFF)
if(FRAME_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The engine core is platform independent. This explicit test build never loads
# the Windows renderer and cannot qualify DX12, native UI or hardware timings.
option(FRAME_CPU_TESTS_ONLY "Build portable native core tests and the real frameAI pipe" OFF)
if(FRAME_CPU_TESTS_ONLY)
    include(CTest)
    add_subdirectory(tests)
    return()
endif()

set(FRAME_THIRD_PARTY "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(FRAME_AGILITY_DIR "${FRAME_THIRD_PARTY}/agility_sdk/build/native")
set(FRAME_WINPIX_DIR  "${FRAME_THIRD_PARTY}/winpix")
set(FRAME_D3D12MA_DIR    "${FRAME_THIRD_PARTY}/d3d12ma")
set(FRAME_YOGA_DIR       "${FRAME_THIRD_PARTY}/yoga")
set(FRAME_STREAMLINE_DIR "${FRAME_THIRD_PARTY}/streamline")
set(FRAME_LIBWEBP_DIR    "${FRAME_THIRD_PARTY}/libwebp")
set(FRAME_WEBVIEW2_DIR   "${FRAME_THIRD_PARTY}/webview2")

find_program(FRAME_SLANGC slangc
    HINTS "${CMAKE_CURRENT_SOURCE_DIR}/.toolchain/slang/bin"
    REQUIRED)

include(cmake/CompileSlang.cmake)

# Common compiler flags for Frame C++ targets
add_library(frame_compile_opts INTERFACE)
target_compile_options(frame_compile_opts INTERFACE
    /W4
    /permissive-
    /Zc:__cplusplus
    /Zc:preprocessor
    /EHsc
    /MP
    /utf-8
    $<$<CONFIG:Release>:/O2 /Oi /GL /arch:AVX2>
    $<$<CONFIG:RelWithDebInfo>:/O2 /Oi /Zi /arch:AVX2>
)
target_compile_definitions(frame_compile_opts INTERFACE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    UNICODE
    _UNICODE
    _CRT_SECURE_NO_WARNINGS
)

# =============================================================================
# Third-party libraries (clean warnings & exact Agility SDK header order)
# =============================================================================

# D3D12MemoryAllocator (compiled directly against Agility SDK 621 headers)
add_library(frame_d3d12ma STATIC
    "${FRAME_D3D12MA_DIR}/src/D3D12MemAlloc.cpp"
)
target_include_directories(frame_d3d12ma PUBLIC
    "${FRAME_AGILITY_DIR}/include"
    "${FRAME_D3D12MA_DIR}/include"
)
target_compile_definitions(frame_d3d12ma PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
target_compile_options(frame_d3d12ma PRIVATE /W0 /EHsc)

# Meta Yoga v3.2.1 (CSS Flexbox layout engine, zero /WX surprises)
file(GLOB_RECURSE FRAME_YOGA_SOURCES CONFIGURE_DEPENDS
    "${FRAME_YOGA_DIR}/yoga/*.cpp"
)
add_library(frame_yoga STATIC ${FRAME_YOGA_SOURCES})
target_include_directories(frame_yoga PUBLIC "${FRAME_YOGA_DIR}")
target_compile_features(frame_yoga PUBLIC cxx_std_20)
target_compile_options(frame_yoga PRIVATE /W0 /EHsc /utf-8)

# Google libwebp decoder (BSD, static C library for WebP textures on all Windows machines without Store codec)
set(FRAME_HAS_LIBWEBP OFF)
if(EXISTS "${FRAME_LIBWEBP_DIR}/CMakeLists.txt")
    set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_CWEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_DWEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_GIF2WEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_IMG2WEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_VWEBP OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_WEBPINFO OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_LIBWEBPMUX OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_WEBPMUX OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
    set(WEBP_BUILD_WEBP_JS OFF CACHE BOOL "" FORCE)
    set(WEBP_LINK_STATIC ON CACHE BOOL "" FORCE)
    add_subdirectory("${FRAME_LIBWEBP_DIR}" third_party_build/libwebp EXCLUDE_FROM_ALL)
    set(FRAME_HAS_LIBWEBP ON)
endif()

# =============================================================================
# Platform-agnostic Frame Core Libraries (Zero Win32/DX12 headers -> WASM-ready)
# =============================================================================

include(src/core_sources.cmake)
add_library(frame_core STATIC
    ${FRAME_CORE_SOURCES}
)
target_include_directories(frame_core PUBLIC src)
target_link_libraries(frame_core PUBLIC frame_compile_opts)

add_library(frame_geometry STATIC
    ${FRAME_GEOMETRY_SOURCES}
)
target_include_directories(frame_geometry PUBLIC src)
target_link_libraries(frame_geometry PUBLIC frame_core)

add_library(frame_scene STATIC
    ${FRAME_SCENE_SOURCES}
    ${FRAME_PORTABLE_EDITOR_SOURCES}
)
target_include_directories(frame_scene PUBLIC src)
target_link_libraries(frame_scene PUBLIC frame_core frame_geometry)

add_library(frame_io STATIC
    ${FRAME_IO_SOURCES}
    ${FRAME_HOST_IO_SOURCES}
)
target_include_directories(frame_io PUBLIC src)
target_link_libraries(frame_io PUBLIC frame_core frame_scene frame_geometry)

add_library(frame_editor STATIC
    ${FRAME_EDITOR_SOURCES}
)
target_include_directories(frame_editor PUBLIC src)
target_link_libraries(frame_editor PUBLIC frame_core frame_scene frame_geometry frame_io)

# =============================================================================
# Windows / DirectX 12 Engine Libraries (No RHI wrapper - Direct DX12 Agility 621)
# =============================================================================

add_library(frame_gpu STATIC
    src/gpu/dx12_context.cpp
    src/gpu/embedded_bundle.cpp
    src/gpu/streamline_bridge.cpp
    src/gpu/win32_window.cpp
)
target_include_directories(frame_gpu PUBLIC
    "${FRAME_AGILITY_DIR}/include"
    "${FRAME_WINPIX_DIR}/Include/WinPixEventRuntime"
    "${FRAME_STREAMLINE_DIR}/include"
    src
)
target_link_libraries(frame_gpu PUBLIC
    frame_core
    frame_d3d12ma
    d3d12.lib
    dxgi.lib
    dxguid.lib
    user32.lib
    gdi32.lib
    dwmapi.lib
    comdlg32.lib
    shell32.lib
    "${FRAME_WINPIX_DIR}/bin/x64/WinPixEventRuntime.lib"
)
target_compile_definitions(frame_gpu PUBLIC USE_PIX=1)

add_library(frame_render STATIC
    src/render/dxr_accel.cpp
    src/render/dxr_pathtracer.cpp
    src/render/gpu_quad_patch.cpp
    src/render/gpu_spline_patch.cpp
    src/render/gpu_unite.cpp
    src/render/material_system.cpp
    src/render/mp4_video_writer.cpp
    src/render/visbuf_renderer.cpp
)
target_include_directories(frame_render PUBLIC src)
target_link_libraries(frame_render PUBLIC
    frame_io
    frame_gpu
    frame_scene
    frame_geometry
    windowscodecs.lib
    ole32.lib
    mfplat.lib
    mfreadwrite.lib
    mfuuid.lib
)
if(FRAME_HAS_LIBWEBP)
    target_link_libraries(frame_render PRIVATE webpdecoder)
    target_include_directories(frame_render PRIVATE "${FRAME_LIBWEBP_DIR}/src")
    target_compile_definitions(frame_render PRIVATE FRAME_HAS_LIBWEBP=1)
endif()

add_library(frame_ui STATIC
    src/ui/editor_ui.cpp
    src/ui/editor_ui_helpers.cpp
    src/ui/editor_ui_fields.cpp
    src/ui/editor_ui_frame.cpp
    src/ui/editor_ui_windows.cpp
    src/ui/scene_control_host.cpp
    src/ui/svg_icon_atlas.cpp
    src/ui/text_atlas.cpp
    src/ui/ui_renderer.cpp
    src/ui/yoga_ui.cpp
)
target_include_directories(frame_ui PUBLIC src)
target_link_libraries(frame_ui PUBLIC
    frame_gpu
    frame_render
    frame_editor
    frame_yoga
    dwrite.lib
    d2d1.lib
)
if(EXISTS "${FRAME_WEBVIEW2_DIR}/build/native/include/WebView2.h" AND EXISTS "${FRAME_WEBVIEW2_DIR}/build/native/x64/WebView2LoaderStatic.lib")
    target_include_directories(frame_ui PRIVATE "${FRAME_WEBVIEW2_DIR}/build/native/include")
    target_link_libraries(frame_ui PUBLIC
        "${FRAME_WEBVIEW2_DIR}/build/native/x64/WebView2LoaderStatic.lib"
        version.lib
        shlwapi.lib
        advapi32.lib
    )
    target_compile_definitions(frame_ui PUBLIC FRAME_HAS_WEBVIEW2=1)
endif()

# =============================================================================
# Slang -> DXIL & WGSL Shader Compilation Target (SYNC-003)
# =============================================================================

add_custom_target(frame_shaders ALL)
set(SLANG_COMMON "${CMAKE_CURRENT_SOURCE_DIR}/shaders/common.slang")
set(SLANG_VIS_LIGHT "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_lighting.slang")
set(SLANG_SHARED_PBR "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_pbr.slang")
set(SLANG_SHARED_CURV "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_curvature.slang")
set(SLANG_SHARED_VIEWPORT "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_viewport_math.slang")
set(SLANG_SHARED_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_patch_math.slang")
set(SLANG_SHARED_UNITE_RASTER  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_unite_raster.slang")
set(SLANG_SHARED_UNITE_FILTER  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_unite_filter.slang")
set(SLANG_SHARED_UNITE_RESTORE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_unite_restore.slang")
set(SLANG_SHARED_UNITE_QEF     "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_unite_qef.slang")
set(SLANG_SHARED_UNITE_RELAX   "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_unite_relax.slang")
set(SLANG_SHARED_MODULES "${SLANG_SHARED_PBR}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/frame_studio.h" "${SLANG_SHARED_CURV}" "${SLANG_SHARED_VIEWPORT}" "${SLANG_SHARED_PATCH}"
    "${SLANG_SHARED_UNITE_RASTER}" "${SLANG_SHARED_UNITE_FILTER}" "${SLANG_SHARED_UNITE_RESTORE}"
    "${SLANG_SHARED_UNITE_QEF}" "${SLANG_SHARED_UNITE_RELAX}")
set(SLANG_SHARED_DEPS "${SLANG_COMMON}" "${SLANG_VIS_LIGHT}" ${SLANG_SHARED_MODULES})

frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cull_instances.slang"
    ENTRY csCullInstances PROFILE cs_6_6 OUTPUT_NAME cull_instances DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cull_instances.slang"
    ENTRY csCullLargeMeshlets PROFILE cs_6_6 OUTPUT_NAME cull_large_meshlets DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cull_instances.slang"
    ENTRY csFinalizeIndirect PROFILE cs_6_6 OUTPUT_NAME finalize_indirect DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_mesh.slang"
    ENTRY msMeshletEmit PROFILE ms_6_6 OUTPUT_NAME visbuf_ms DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_mesh.slang"
    ENTRY psVisBuf PROFILE ps_6_6 OUTPUT_NAME visbuf_ps DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_mesh.slang"
    ENTRY msMeshletEmitFiltered PROFILE ms_6_6 OUTPUT_NAME visbuf_ms_filtered DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_mesh.slang"
    ENTRY psVisBufFiltered PROFILE ps_6_6 OUTPUT_NAME visbuf_ps_filtered DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_mesh.slang"
    ENTRY psVisBufCutout PROFILE ps_6_6 OUTPUT_NAME visbuf_ps_cutout DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_mesh.slang"
    ENTRY psVisBufWboit PROFILE ps_6_6 OUTPUT_NAME visbuf_ps_wboit DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/hiz_build.slang"
    ENTRY csHizMip0 PROFILE cs_6_6 OUTPUT_NAME hiz_mip0 DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/hiz_build.slang"
    ENTRY csHizDownsample PROFILE cs_6_6 OUTPUT_NAME hiz_downsample DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_shade.slang"
    ENTRY csVisBufShade PROFILE cs_6_6 OUTPUT_NAME visbuf_shade DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/visbuf_shade.slang"
    ENTRY csWboitComposite PROFILE cs_6_6 OUTPUT_NAME visbuf_wboit_composite DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/line_overlay.slang"
    ENTRY msMeshEdgeLines PROFILE ms_6_6 OUTPUT_NAME line_mesh_ms DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/line_overlay.slang"
    ENTRY psMeshEdgeLines PROFILE ps_6_6 OUTPUT_NAME line_mesh_ps DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/line_overlay.slang"
    ENTRY vsWorldLines PROFILE vs_6_6 OUTPUT_NAME line_world_vs DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/line_overlay.slang"
    ENTRY psWorldLines PROFILE ps_6_6 OUTPUT_NAME line_world_ps DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/pick.slang"
    ENTRY csPick PROFILE cs_6_6 OUTPUT_NAME pick DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/marquee.slang"
    ENTRY csMarqueeClear PROFILE cs_6_6 OUTPUT_NAME marquee_clear DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/marquee.slang"
    ENTRY csMarqueeSelect PROFILE cs_6_6 OUTPUT_NAME marquee_select DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui_sdf.slang"
    ENTRY vsUiQuad PROFILE vs_6_6 OUTPUT_NAME ui_vs DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui_sdf.slang"
    ENTRY psUiQuad PROFILE ps_6_6 OUTPUT_NAME ui_ps DEPENDS ${SLANG_SHARED_DEPS})
# Compile the same special CAD surface equations as the PWA.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(SCENE_RUNTIME "${CMAKE_CURRENT_BINARY_DIR}/frame_programs.inc")
add_custom_command(OUTPUT "${SCENE_RUNTIME}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_programs.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/../index.html" "${SCENE_RUNTIME}"
    DEPENDS cmake/pack_programs.py "${CMAKE_CURRENT_SOURCE_DIR}/../index.html"
    VERBATIM)
target_sources(frame_ui PRIVATE "${SCENE_RUNTIME}")
target_include_directories(frame_ui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

set(PATCH_SHARED "${CMAKE_CURRENT_BINARY_DIR}/generated/frame_revolution.slang"
                 "${CMAKE_CURRENT_BINARY_DIR}/generated/frame_quad.slang"
                 "${CMAKE_CURRENT_BINARY_DIR}/generated/frame_edge_exact.slang"
                 "${CMAKE_CURRENT_BINARY_DIR}/generated/frame_grid.slang")
add_custom_command(OUTPUT ${PATCH_SHARED}
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_patch.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/../index.html" "${CMAKE_CURRENT_BINARY_DIR}/generated"
    DEPENDS cmake/pack_patch.py "${CMAKE_CURRENT_SOURCE_DIR}/../index.html"
    VERBATIM)
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/spline_rmf_ribbon.slang"
    ENTRY csPrepEdges PROFILE cs_6_6 OUTPUT_NAME rmf_prep_edges DEPENDS ${SLANG_SHARED_DEPS} ${PATCH_SHARED})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/spline_rmf_ribbon.slang"
    ENTRY csPrepCells PROFILE cs_6_6 OUTPUT_NAME rmf_prep_cells DEPENDS ${SLANG_SHARED_DEPS} ${PATCH_SHARED})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/spline_rmf_ribbon.slang"
    ENTRY csEvalAliases PROFILE cs_6_6 OUTPUT_NAME rmf_eval_aliases DEPENDS ${SLANG_SHARED_DEPS} ${PATCH_SHARED})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/spline_rmf_ribbon.slang"
    ENTRY csOrganicEval PROFILE cs_6_6 OUTPUT_NAME rmf_organic_eval DEPENDS ${SLANG_SHARED_DEPS} ${PATCH_SHARED})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/quad_patch_gpu.slang"
    ENTRY csQuadRelax PROFILE cs_6_6 OUTPUT_NAME quad_patch_relax DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/quad_patch_gpu.slang"
    ENTRY csQuadBezierFit PROFILE cs_6_6 OUTPUT_NAME quad_patch_bezier DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/quad_patch_gpu.slang"
    ENTRY csQuadG1Align PROFILE cs_6_6 OUTPUT_NAME quad_patch_g1 DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/dxr_tlas_build.slang"
    ENTRY csBuildTlasInstances PROFILE cs_6_6 OUTPUT_NAME dxr_tlas_build DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/dxr_pathtrace.slang"
    ENTRY csDxrPathTrace PROFILE cs_6_6 OUTPUT_NAME dxr_pathtrace DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/dxr_resolve.slang"
    ENTRY csPtAtrousDenoise PROFILE cs_6_6 OUTPUT_NAME dxr_atrous DEPENDS ${SLANG_SHARED_DEPS})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/dxr_resolve.slang"
    ENTRY csPtResolveOverlay PROFILE cs_6_6 OUTPUT_NAME dxr_resolve DEPENDS ${SLANG_SHARED_DEPS})

# Dual-target Shared Slang -> DXIL + WebGPU WGSL exports (BRDF / Smart Glass / Smart SSS / AgX / Curvature / Viewport / FastPatch)
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/wgsl_exports.slang"
    ENTRY csSharedPbrEval PROFILE cs_6_6 OUTPUT_NAME shared_pbr_eval DEPENDS ${SLANG_SHARED_MODULES})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/wgsl_exports.slang"
    ENTRY csSharedCurvatureEval PROFILE cs_6_6 OUTPUT_NAME shared_curv_eval DEPENDS ${SLANG_SHARED_MODULES})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/wgsl_exports.slang"
    ENTRY csSharedViewportEval PROFILE cs_6_6 OUTPUT_NAME shared_viewport_eval DEPENDS ${SLANG_SHARED_MODULES})
frame_add_slang_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/wgsl_exports.slang"
    ENTRY csSharedPatchEval PROFILE cs_6_6 OUTPUT_NAME shared_patch_eval DEPENDS ${SLANG_SHARED_MODULES})
frame_add_slang_wgsl_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/wgsl_exports.slang"
    ENTRY csSharedPbrEval STAGE compute OUTPUT_NAME frame_pbr_shared DEPENDS ${SLANG_SHARED_MODULES})
frame_add_slang_wgsl_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/wgsl_exports.slang"
    ENTRY csSharedCurvatureEval STAGE compute OUTPUT_NAME frame_curvature_shared DEPENDS ${SLANG_SHARED_MODULES})
frame_add_slang_wgsl_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/wgsl_exports.slang"
    ENTRY csSharedViewportEval STAGE compute OUTPUT_NAME frame_viewport_shared DEPENDS ${SLANG_SHARED_MODULES})
frame_add_slang_wgsl_shader(TARGET frame_shaders SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shared/wgsl_exports.slang"
    ENTRY csSharedPatchEval STAGE compute OUTPUT_NAME frame_patch_shared DEPENDS ${SLANG_SHARED_MODULES})

# Phase 5d: Single-source Slang GPU Compute Unite shaders (compiled to DXIL cs_6_6 for Frame.exe & WGSL for PWA)
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RASTER}"
    ENTRY small PROFILE cs_6_6 OUTPUT_NAME unite_small DEPENDS "${SLANG_SHARED_UNITE_RASTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RASTER}"
    ENTRY large PROFILE cs_6_6 OUTPUT_NAME unite_large DEPENDS "${SLANG_SHARED_UNITE_RASTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RASTER}"
    ENTRY scan PROFILE cs_6_6 OUTPUT_NAME unite_scan DEPENDS "${SLANG_SHARED_UNITE_RASTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RASTER}"
    ENTRY pack PROFILE cs_6_6 OUTPUT_NAME unite_pack DEPENDS "${SLANG_SHARED_UNITE_RASTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_FILTER}"
    ENTRY seed PROFILE cs_6_6 OUTPUT_NAME unite_seed DEPENDS "${SLANG_SHARED_UNITE_FILTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_FILTER}"
    ENTRY extend PROFILE cs_6_6 OUTPUT_NAME unite_extend DEPENDS "${SLANG_SHARED_UNITE_FILTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_FILTER}"
    ENTRY blurX PROFILE cs_6_6 OUTPUT_NAME unite_blur_x DEPENDS "${SLANG_SHARED_UNITE_FILTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_FILTER}"
    ENTRY blurY PROFILE cs_6_6 OUTPUT_NAME unite_blur_y DEPENDS "${SLANG_SHARED_UNITE_FILTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_FILTER}"
    ENTRY blurZ PROFILE cs_6_6 OUTPUT_NAME unite_blur_z DEPENDS "${SLANG_SHARED_UNITE_FILTER}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RESTORE}"
    ENTRY restore PROFILE cs_6_6 OUTPUT_NAME unite_restore DEPENDS "${SLANG_SHARED_UNITE_RESTORE}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_QEF}"
    ENTRY solveQef PROFILE cs_6_6 OUTPUT_NAME unite_solve_qef DEPENDS "${SLANG_SHARED_UNITE_QEF}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RELAX}"
    ENTRY relaxInit PROFILE cs_6_6 OUTPUT_NAME unite_relax_init DEPENDS "${SLANG_SHARED_UNITE_RELAX}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RELAX}"
    ENTRY relaxPrepare PROFILE cs_6_6 OUTPUT_NAME unite_relax_prepare DEPENDS "${SLANG_SHARED_UNITE_RELAX}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RELAX}"
    ENTRY relaxPropose PROFILE cs_6_6 OUTPUT_NAME unite_relax_propose DEPENDS "${SLANG_SHARED_UNITE_RELAX}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RELAX}"
    ENTRY relaxProject PROFILE cs_6_6 OUTPUT_NAME unite_relax_project DEPENDS "${SLANG_SHARED_UNITE_RELAX}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RELAX}"
    ENTRY relaxValidateVerts PROFILE cs_6_6 OUTPUT_NAME unite_relax_val_verts DEPENDS "${SLANG_SHARED_UNITE_RELAX}")
frame_add_slang_shader(TARGET frame_shaders SOURCE "${SLANG_SHARED_UNITE_RELAX}"
    ENTRY relaxValidateTris PROFILE cs_6_6 OUTPUT_NAME unite_relax_val_tris DEPENDS "${SLANG_SHARED_UNITE_RELAX}")

get_property(ALL_DXIL_SHADERS TARGET frame_shaders PROPERTY FRAME_COMPILED_SHADERS)
get_property(ALL_WGSL_SHADERS TARGET frame_shaders PROPERTY FRAME_COMPILED_WGSL)
add_custom_target(frame_shaders_build DEPENDS ${ALL_DXIL_SHADERS} ${ALL_WGSL_SHADERS})
add_dependencies(frame_shaders frame_shaders_build)

# Helper to deploy Agility SDK + WinPix + NVIDIA Streamline v2.14.16 DLLs next to an executable
function(frame_deploy_runtime_dlls TARGET_NAME)
    set(SL_BIN_DIR "${FRAME_STREAMLINE_DIR}/bin/x64")
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${TARGET_NAME}>/D3D12"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${FRAME_AGILITY_DIR}/bin/x64/D3D12Core.dll"
            "${FRAME_AGILITY_DIR}/bin/x64/d3d12SDKLayers.dll"
            "${FRAME_AGILITY_DIR}/bin/x64/D3D12StateObjectCompiler.dll"
            "$<TARGET_FILE_DIR:${TARGET_NAME}>/D3D12/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${FRAME_WINPIX_DIR}/bin/x64/WinPixEventRuntime.dll"
            "${SL_BIN_DIR}/sl.interposer.dll"
            "${SL_BIN_DIR}/sl.common.dll"
            "${SL_BIN_DIR}/sl.dlss.dll"
            "${SL_BIN_DIR}/sl.dlss_d.dll"
            "${SL_BIN_DIR}/sl.dlss_g.dll"
            "${SL_BIN_DIR}/sl.reflex.dll"
            "${SL_BIN_DIR}/sl.pcl.dll"
            "${SL_BIN_DIR}/nvngx_dlss.dll"
            "${SL_BIN_DIR}/nvngx_dlssd.dll"
            "${SL_BIN_DIR}/nvngx_dlssg.dll"
            "$<TARGET_FILE_DIR:${TARGET_NAME}>/"
        COMMENT "Deploying D3D12 Agility SDK 621, WinPix & NVIDIA Streamline DLLs for ${TARGET_NAME}"
    )
endfunction()

# =============================================================================
# Standalone Lightweight C++23 MCP Hub (zero DX12/GPU/Node.js deps; embedded in FRMB)
# =============================================================================

add_executable(frame_hub
    src/mcp_hub/main.cpp
    src/editor/command_catalog.cpp
)
set_target_properties(frame_hub PROPERTIES OUTPUT_NAME "frame-hub")
target_link_libraries(frame_hub PRIVATE
    frame_core
    ws2_32.lib
    bcrypt.lib
)

# =============================================================================
# Embedded Single-File Runtime Resource Bundle (Shaders + Agility 621 + Stock Assets + Icon + MCP Hub)
# =============================================================================

set(FRAME_BUNDLE_DIR "${CMAKE_CURRENT_BINARY_DIR}/embedded_bundle")
set(FRAME_BUNDLE_BIN "${FRAME_BUNDLE_DIR}/frame_bundle.bin")
set(FRAME_BUNDLE_ICO "${FRAME_BUNDLE_DIR}/frame.ico")
set(FRAME_BUNDLE_RC  "${FRAME_BUNDLE_DIR}/frame_bundle.rc")
set(FRAME_MODULES_BIN "${FRAME_BUNDLE_DIR}/frame_modules.bin")
set(FRAME_NATIVE_RC_SRC "")
if(Python3_Interpreter_FOUND)
    file(GLOB FRAME_STOCK_MODELS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../models/*.hash")
    file(GLOB FRAME_STOCK_TEXTURES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/../textures/*.webp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../textures/*.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/../textures/*.jpg"
        "${CMAKE_CURRENT_SOURCE_DIR}/../textures/*.jpeg")
    add_custom_command(
        OUTPUT "${FRAME_BUNDLE_BIN}" "${FRAME_BUNDLE_ICO}" "${FRAME_BUNDLE_RC}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_bundle.py"
            --mode=base
            --shaders "${CMAKE_CURRENT_BINARY_DIR}/shaders"
            --agility "${FRAME_AGILITY_DIR}/bin/x64"
            --repo-root "${CMAKE_CURRENT_SOURCE_DIR}/.."
            --out-dir "${FRAME_BUNDLE_DIR}"
            --hub-exe "$<TARGET_FILE:frame_hub>"
        DEPENDS ${ALL_DXIL_SHADERS}
            ${FRAME_STOCK_MODELS}
            ${FRAME_STOCK_TEXTURES}
            frame_hub
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_bundle.py"
            "${FRAME_AGILITY_DIR}/bin/x64/D3D12Core.dll"
            "${FRAME_AGILITY_DIR}/bin/x64/D3D12StateObjectCompiler.dll"
        COMMENT "Packing standalone embedded resource bundle (shaders + Agility SDK 621 + stock assets + icon + frame-hub.exe)"
        VERBATIM
    )
    add_custom_target(frame_bundle_gen DEPENDS "${FRAME_BUNDLE_BIN}" "${FRAME_BUNDLE_ICO}" "${FRAME_BUNDLE_RC}")
    set_source_files_properties("${FRAME_BUNDLE_RC}" PROPERTIES OBJECT_DEPENDS "${FRAME_BUNDLE_BIN};${FRAME_BUNDLE_ICO}")
    set(FRAME_NATIVE_RC_SRC "${FRAME_BUNDLE_RC}")

    add_custom_command(
        OUTPUT "${FRAME_MODULES_BIN}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_bundle.py"
            --mode=build-modules
            --repo-root "${CMAKE_CURRENT_SOURCE_DIR}/.."
            --out-dir "${FRAME_BUNDLE_DIR}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_bundle.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/../index.html"
            "${CMAKE_CURRENT_SOURCE_DIR}/../wasm/frame-core.wasm"
            "${CMAKE_CURRENT_SOURCE_DIR}/../plugins/atomic/plugin.json"
            "${CMAKE_CURRENT_SOURCE_DIR}/../plugins/atomic/icon.svg"
            "${CMAKE_CURRENT_SOURCE_DIR}/../plugins/atomic/plugin.js"
        COMMENT "Packing detachable editor PE overlay blocks (web-exporter + plugin:atomic)"
        VERBATIM
    )
    add_custom_target(frame_modules_gen DEPENDS "${FRAME_MODULES_BIN}")
endif()

# =============================================================================
# Executables
# =============================================================================

add_executable(frame_native
    src/app_frame/main.cpp
    src/app_frame/mcp_bridge_client.cpp
    src/app_frame/viewport_bounds.cpp
    src/app_frame/viewport_picking.cpp
    ${FRAME_NATIVE_RC_SRC}
)
if(TARGET frame_bundle_gen)
    add_dependencies(frame_native frame_bundle_gen)
endif()
if(TARGET frame_modules_gen)
    add_dependencies(frame_native frame_modules_gen)
    # Reattach export resources even when only the shell or WASM changed.
    set_property(TARGET frame_native APPEND PROPERTY LINK_DEPENDS "${FRAME_MODULES_BIN}")
    # Non-incremental link keeps POST_BUILD PE overlay attachment cleanly idempotent without LNK incremental warnings.
    target_link_options(frame_native PRIVATE /INCREMENTAL:NO)
    add_custom_command(TARGET frame_native POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_bundle.py"
            --mode=attach-modules
            --exe "$<TARGET_FILE:frame_native>"
            --modules-bin "${FRAME_MODULES_BIN}"
            --repo-root "${CMAKE_CURRENT_SOURCE_DIR}/.."
        COMMENT "Attaching detachable editor FRMP overlay (web-exporter + plugin:atomic) to frame_native"
        VERBATIM
    )
    add_custom_target(frame_native_modules_sync ALL
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pack_bundle.py"
            --mode=attach-modules
            --exe "$<TARGET_FILE:frame_native>"
            --modules-bin "${FRAME_MODULES_BIN}"
            --repo-root "${CMAKE_CURRENT_SOURCE_DIR}/.."
        DEPENDS frame_native "${FRAME_MODULES_BIN}"
        COMMENT "Synchronizing detachable FRMP overlay on frame_native"
        VERBATIM
    )
endif()
target_link_libraries(frame_native PRIVATE
    frame_render
    frame_ui
    frame_io
    frame_editor
    comdlg32.lib
    ws2_32.lib
)
add_dependencies(frame_native frame_shaders)
frame_deploy_runtime_dlls(frame_native)

add_executable(frame_tests
    src/tests/main_tests.cpp
    src/tests/core_coverage_combinations.cpp
    src/tests/surface_coverage.cpp
    src/app_frame/viewport_bounds.cpp
)
target_compile_options(frame_tests PRIVATE /bigobj)
target_link_libraries(frame_tests PRIVATE
    frame_core
    frame_scene
    frame_geometry
    frame_io
    frame_editor
    frame_gpu
    frame_render
    frame_ui
)
add_dependencies(frame_tests frame_shaders)
frame_deploy_runtime_dlls(frame_tests)

include(CTest)
if(BUILD_TESTING)
    # The desktop gate still executes every real DX12/UI suite. CPU builds have
    # separate labels and must never be reported as this hardware qualification.
    add_test(NAME native.windows.hardware COMMAND frame_tests
        "--repo-root=${CMAKE_CURRENT_SOURCE_DIR}/..")
    set_tests_properties(native.windows.hardware PROPERTIES
        LABELS "native;windows;hardware" TIMEOUT 1800 RUN_SERIAL TRUE
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/..")
endif()
