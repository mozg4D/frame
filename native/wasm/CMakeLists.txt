cmake_minimum_required(VERSION 3.28)
project(FrameWasmCore VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "native/wasm/CMakeLists.txt must be configured with Emscripten toolchain (use native/build-wasm.cmd)")
endif()

set(FRAME_NATIVE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(FRAME_SRC_DIR     "${FRAME_NATIVE_ROOT}/src")
set(FRAME_THIRD_PARTY "${FRAME_NATIVE_ROOT}/third_party")
set(FRAME_MESHOPT_DIR "${FRAME_THIRD_PARTY}/meshoptimizer")

set(FRAME_WASM_OPT_LEVEL "O3" CACHE STRING "WASM optimization level: O3 (speed), Os (balanced), Oz (size)")
option(FRAME_WASM_SIMD "Enable WASM SIMD128" ON)

set(FRAME_OPT_FLAG "-${FRAME_WASM_OPT_LEVEL}")

# Common compile flags for zero-exception, zero-RTTI, LTO C++23 WASM builds
add_library(frame_wasm_opts INTERFACE)
target_compile_options(frame_wasm_opts INTERFACE
    ${FRAME_OPT_FLAG}
    -flto
    -fno-exceptions
    -fno-rtti
    -ffp-contract=off
    -ffunction-sections
    -fdata-sections
    -Wall
    -Wextra
    -Wno-unused-parameter
    -Wno-missing-field-initializers
    -Wno-sign-compare
)
if(FRAME_WASM_SIMD)
    target_compile_options(frame_wasm_opts INTERFACE -msimd128)
endif()

# 1. meshoptimizer (platform-agnostic)
set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory("${FRAME_MESHOPT_DIR}" third_party_build/meshoptimizer EXCLUDE_FROM_ALL)
target_compile_options(meshoptimizer PRIVATE ${FRAME_OPT_FLAG} -flto -fno-exceptions -fno-rtti)
if(FRAME_WASM_SIMD)
    target_compile_options(meshoptimizer PRIVATE -msimd128)
endif()

# 2. Platform-agnostic Frame Core Libraries
add_library(frame_core STATIC
    "${FRAME_SRC_DIR}/core/job_system.cpp"
)
target_include_directories(frame_core PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_core PUBLIC frame_wasm_opts)

add_library(frame_geometry STATIC
    "${FRAME_SRC_DIR}/geometry/cad_generators.cpp"
    "${FRAME_SRC_DIR}/geometry/canonical_mesh.cpp"
    "${FRAME_SRC_DIR}/geometry/frame_parametric.cpp"
    "${FRAME_SRC_DIR}/geometry/mesh_boolean.cpp"
    "${FRAME_SRC_DIR}/geometry/mesh_edit.cpp"
    "${FRAME_SRC_DIR}/geometry/mesh_unite.cpp"
    "${FRAME_SRC_DIR}/geometry/primitives.cpp"
    "${FRAME_SRC_DIR}/geometry/procedural_plants.cpp"
    "${FRAME_SRC_DIR}/geometry/quad_spline_patch.cpp"
    "${FRAME_SRC_DIR}/geometry/retopology.cpp"
    "${FRAME_SRC_DIR}/geometry/rmf_ribbon_plan.cpp"
    "${FRAME_SRC_DIR}/geometry/spline_edit.cpp"
    "${FRAME_SRC_DIR}/geometry/spline_patch.cpp"
    "${FRAME_SRC_DIR}/geometry/uv_tools.cpp"
)
target_include_directories(frame_geometry PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_geometry PUBLIC frame_core meshoptimizer)

add_library(frame_scene STATIC
    "${FRAME_SRC_DIR}/scene/animation.cpp"
    "${FRAME_SRC_DIR}/scene/morph_physics.cpp"
    "${FRAME_SRC_DIR}/scene/scene_store.cpp"
    "${FRAME_SRC_DIR}/scene/scene_store_helpers.cpp"
    "${FRAME_SRC_DIR}/scene/scene_properties.cpp"
    "${FRAME_SRC_DIR}/scene/scene_hierarchy.cpp"
    "${FRAME_SRC_DIR}/scene/scene_history.cpp"
    "${FRAME_SRC_DIR}/scene/scene_evaluation.cpp"
    "${FRAME_SRC_DIR}/scene/scene_instances.cpp"
    "${FRAME_SRC_DIR}/scene/scene_programs.cpp"
    "${FRAME_SRC_DIR}/scene/viewport_camera.cpp"
)
target_include_directories(frame_scene PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_scene PUBLIC frame_core frame_geometry)

# Note: file_instance.cpp is desktop filesystem-watcher only and omitted from WASM
add_library(frame_io STATIC
    "${FRAME_SRC_DIR}/io/extra_io.cpp"
    "${FRAME_SRC_DIR}/io/gltf_io.cpp"
    "${FRAME_SRC_DIR}/io/gzip_codec.cpp"
    "${FRAME_SRC_DIR}/io/hash_codec.cpp"
    "${FRAME_SRC_DIR}/io/mesh_io.cpp"
    "${FRAME_SRC_DIR}/io/step_io.cpp"
)
target_include_directories(frame_io PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_io PUBLIC frame_core frame_scene frame_geometry)

# Shared Emscripten standalone WASM linker options (pure .wasm, zero JS runtime bloat)
function(frame_configure_standalone_wasm TARGET_NAME EXPORT_LIST)
    set_target_properties(${TARGET_NAME} PROPERTIES SUFFIX ".wasm")
    target_link_options(${TARGET_NAME} PRIVATE
        ${FRAME_OPT_FLAG}
        -flto
        -Wl,--gc-sections
        --no-entry
        -sSTANDALONE_WASM=1
        -sFILESYSTEM=0
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=16777216
        -sSTACK_SIZE=2097152
        -sERROR_ON_UNDEFINED_SYMBOLS=1
        "-sEXPORTED_FUNCTIONS=${EXPORT_LIST}"
    )
    if(FRAME_WASM_SIMD)
        target_link_options(${TARGET_NAME} PRIVATE -msimd128)
    endif()
endfunction()

# Target A: Pure Geometry Engine WASM (Boolean, Unite, Retopo, SplinePatch, RMF-Ribbon Plan, CAD, UV, Plants)
set(GEOM_EXPORTS
    "['_frame_wasm_abi_version','_frame_wasm_alloc','_frame_wasm_free','_frame_wasm_last_error_ptr','_frame_wasm_last_error_len','_frame_wasm_mesh_header','_frame_wasm_mesh_free','_frame_wasm_bytes_ptr','_frame_wasm_bytes_len','_frame_wasm_bytes_free','_frame_wasm_rmf_plan_header','_frame_wasm_rmf_plan_free','_frame_wasm_boolean','_frame_wasm_unite','_frame_wasm_retopo_qem','_frame_wasm_isotropic_remesh','_frame_wasm_subdivide','_frame_wasm_taubin_smooth','_frame_wasm_plane_slice','_frame_wasm_spline_patch_eval','_frame_wasm_spline_patch_rmf_plan','_frame_wasm_quad_patch_bvh','_frame_wasm_quad_patch_bvh_bytes','_frame_wasm_quad_patch_bvh_free','_frame_wasm_quad_patch_topo','_frame_wasm_param_solid_from_spl1','_frame_wasm_uv_project','_frame_wasm_procedural_plant','_frame_wasm_plant_texture_png']"
)
add_executable(frame_geometry_wasm
    wasm_geometry_api.cpp
)
target_include_directories(frame_geometry_wasm PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(frame_geometry_wasm PRIVATE frame_geometry)
frame_configure_standalone_wasm(frame_geometry_wasm "${GEOM_EXPORTS}")

# Target B: Full Geometry + Scene + 11-Format I/O + Web Engine Accelerators WASM
set(CORE_IO_EXPORTS
    "['_frame_wasm_abi_version','_frame_wasm_alloc','_frame_wasm_free','_frame_wasm_last_error_ptr','_frame_wasm_last_error_len','_frame_wasm_mesh_header','_frame_wasm_mesh_free','_frame_wasm_bytes_ptr','_frame_wasm_bytes_len','_frame_wasm_bytes_free','_frame_wasm_rmf_plan_header','_frame_wasm_rmf_plan_free','_frame_wasm_boolean','_frame_wasm_unite','_frame_wasm_retopo_qem','_frame_wasm_isotropic_remesh','_frame_wasm_subdivide','_frame_wasm_taubin_smooth','_frame_wasm_plane_slice','_frame_wasm_spline_patch_eval','_frame_wasm_spline_patch_rmf_plan','_frame_wasm_quad_patch_bvh','_frame_wasm_quad_patch_bvh_bytes','_frame_wasm_quad_patch_bvh_free','_frame_wasm_quad_patch_topo','_frame_wasm_param_solid_from_spl1','_frame_wasm_uv_project','_frame_wasm_procedural_plant','_frame_wasm_plant_texture_png','_frame_wasm_io_convert','_frame_wasm_io_import_flat','_frame_wasm_flat_scene_header','_frame_wasm_flat_scene_mesh','_frame_wasm_flat_scene_free','_frame_wasm_hash_to_share_url','_frame_wasm_share_url_to_hash','_frame_wasm_gzip_compress','_frame_wasm_gzip_decompress','_frame_wasm_hash_prepare_predict','_frame_wasm_hash_restore_predict','_frame_wasm_hash_decode_block','_frame_wasm_hash_encode_block','_frame_wasm_bvh_build_blas','_frame_wasm_bvh_blas_header','_frame_wasm_bvh_blas_free','_frame_wasm_bvh_build_tlas','_frame_wasm_bvh_tlas_header','_frame_wasm_bvh_tlas_free','_frame_wasm_decode_rgbe','_frame_wasm_env_pack_f16_cdf','_frame_wasm_spline_physics_step','_frame_wasm_soft_selection_weights','_frame_wasm_mesh_delete','_frame_wasm_mesh_delete_header','_frame_wasm_mesh_delete_free','_frame_wasm_surface_sample_areas','_frame_wasm_surface_sample_points','_frame_wasm_fast_patch_wire_pack','_frame_wasm_fast_patch_wire_header','_frame_wasm_fast_patch_wire_free','_frame_wasm_uv_unwrap_mesh','_frame_wasm_uv_stats','_frame_wasm_parse_ply','_frame_wasm_parse_vtk','_frame_wasm_parse_obj','_frame_wasm_parsed_mesh_header','_frame_wasm_parsed_mesh_free']"
)
add_executable(frame_core_io_wasm
    wasm_geometry_api.cpp
    wasm_core_io_api.cpp
    wasm_web_accel_api.cpp
)
set_source_files_properties(wasm_web_accel_api.cpp PROPERTIES COMPILE_OPTIONS "-O3")
target_include_directories(frame_core_io_wasm PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(frame_core_io_wasm PRIVATE frame_io)
frame_configure_standalone_wasm(frame_core_io_wasm "${CORE_IO_EXPORTS}")
