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
set(FRAME_WASM_OPT_LEVEL "O3" CACHE STRING "WASM optimization level: O3 (speed), Os (balanced), Oz (size)")
option(FRAME_WASM_SIMD "Enable WASM SIMD128" ON)

set(FRAME_OPT_FLAG "-${FRAME_WASM_OPT_LEVEL}")

# Common compile flags for zero-exception, zero-RTTI, LTO C++23 WASM builds
add_library(frame_wasm_opts INTERFACE)
# In standalone mode emscripten_get_heap_max() reports the current committed size.
set(FRAME_WASM_MAXIMUM_MEMORY 2147483648)
target_compile_definitions(frame_wasm_opts INTERFACE FRAME_WASM_MAXIMUM_MEMORY=${FRAME_WASM_MAXIMUM_MEMORY})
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

# Platform-agnostic Frame Core Libraries
include("${FRAME_SRC_DIR}/core_sources.cmake")
add_library(frame_core STATIC
    ${FRAME_CORE_SOURCES}
)
target_include_directories(frame_core PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_core PUBLIC frame_wasm_opts)

add_library(frame_geometry STATIC
    ${FRAME_GEOMETRY_SOURCES}
)
target_include_directories(frame_geometry PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_geometry PUBLIC frame_core)

add_library(frame_scene STATIC
    ${FRAME_SCENE_SOURCES}
    ${FRAME_PORTABLE_EDITOR_SOURCES}
)
target_include_directories(frame_scene PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_scene PUBLIC frame_core frame_geometry)

# Note: file_instance.cpp / player_overlay.cpp / desktop_file_runtime.cpp are desktop host-IO only and omitted from WASM
add_library(frame_io STATIC
    ${FRAME_IO_SOURCES}
)
target_include_directories(frame_io PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_io PUBLIC frame_core frame_scene frame_geometry)

add_library(frame_editor STATIC
    ${FRAME_EDITOR_SOURCES}
)
target_include_directories(frame_editor PUBLIC "${FRAME_SRC_DIR}")
target_link_libraries(frame_editor PUBLIC frame_core frame_scene frame_geometry frame_io)

# Shared Emscripten standalone WASM linker options (pure .wasm, zero JS runtime bloat)
function(frame_configure_standalone_wasm TARGET_NAME EXPORT_LIST)
    # Keep the growing export list outside the Windows command line. Emscripten
    # accepts one symbol per line. Changes to that list must relink the module.
    set(exports "${CMAKE_CURRENT_BINARY_DIR}/${TARGET_NAME}.exports")
    list(JOIN EXPORT_LIST "\n" symbols)
    file(CONFIGURE OUTPUT "${exports}" CONTENT "@symbols@\n" @ONLY NEWLINE_STYLE LF)
    set_property(TARGET ${TARGET_NAME} APPEND PROPERTY LINK_DEPENDS "${exports}")
    set_target_properties(${TARGET_NAME} PROPERTIES SUFFIX ".wasm")
    target_link_options(${TARGET_NAME} PRIVATE
        ${FRAME_OPT_FLAG}
        -flto
        -Wl,--gc-sections
        --no-entry
        -sSTANDALONE_WASM=1
        -sFILESYSTEM=0
        -sALLOW_MEMORY_GROWTH=1
        -sMAXIMUM_MEMORY=${FRAME_WASM_MAXIMUM_MEMORY}
        -sINITIAL_MEMORY=16777216
        -sSTACK_SIZE=2097152
        -sERROR_ON_UNDEFINED_SYMBOLS=1
        "-sEXPORTED_FUNCTIONS=@${exports}"
    )
    if(FRAME_WASM_SIMD)
        target_link_options(${TARGET_NAME} PRIVATE -msimd128)
    endif()
endfunction()

# Target A: Pure Geometry Engine WASM (Boolean, Unite kernel, Plants)
set(GEOM_EXPORTS
    _frame_wasm_abi_version
    _frame_wasm_core_source_id
    _frame_wasm_alloc
    _frame_wasm_free
    _frame_wasm_last_error_ptr
    _frame_wasm_last_error_len
    _frame_wasm_mesh_header
    _frame_wasm_mesh_free
    _frame_wasm_bytes_ptr
    _frame_wasm_bytes_len
    _frame_wasm_bytes_free
    _frame_wasm_boolean
    _frame_wasm_plant_admit_v1
    _frame_wasm_plant_build_web
    _frame_wasm_plant_web_header
    _frame_wasm_plant_web_free
    _frame_wasm_plant_bark_pixels
    _frame_wasm_unite_prepare
    _frame_wasm_unite_prepare_raster
    _frame_wasm_unite_admit_v1
    _frame_wasm_unite_begin_surface
    _frame_wasm_unite_end_surface
    _frame_wasm_unite_surface_counts
    _frame_wasm_unite_perimeter_counts
    _frame_wasm_unite_surface_vertices
    _frame_wasm_unite_surface_indices
    _frame_wasm_unite_resize_surface
    _frame_wasm_unite_finish_surface
    _frame_wasm_unite_contour_slab
    _frame_wasm_unite_begin_volume
    _frame_wasm_unite_end_volume
    _frame_wasm_unite_volume_slab
    _frame_wasm_unite_begin_filter
    _frame_wasm_unite_filter_tile
    _frame_wasm_unite_accept_filter_tile
    _frame_wasm_unite_finish_filter
    _frame_wasm_unite_volume_bytes
    _frame_wasm_unite_contour_volume
    _frame_wasm_unite_refine_contour
    _frame_wasm_unite_volume_ingest_hermite
    _frame_wasm_unite_volume_clear_hermite
    _frame_wasm_unite_volume_hermite_overflow
    _frame_wasm_unite_prepare_hermite
    _frame_wasm_unite_hermite_qef_data
    _frame_wasm_unite_hermite_qef_meta
    _frame_wasm_unite_solve_qef_batch
    _frame_wasm_unite_finish_hermite
    _frame_wasm_unite_volume_begin_restore
    _frame_wasm_unite_volume_restore_base_packed
    _frame_wasm_unite_volume_restore_base_len
    _frame_wasm_unite_volume_restore_smooth_packed
    _frame_wasm_unite_volume_restore_smooth_len
    _frame_wasm_unite_volume_restore_tile
    _frame_wasm_unite_volume_finish_restore
    _frame_wasm_unite_prepare_relax
    _frame_wasm_unite_relax_vertex_class
    _frame_wasm_unite_relax_vertex_locks
    _frame_wasm_unite_relax_packed_field
    _frame_wasm_unite_relax_packed_field_len
)
add_executable(frame_geometry_wasm
    wasm_geometry_api.cpp
)
target_include_directories(frame_geometry_wasm PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(frame_geometry_wasm PRIVATE frame_geometry)
frame_configure_standalone_wasm(frame_geometry_wasm "${GEOM_EXPORTS}")

# Target B: Full Geometry + Scene + 11-Format I/O + Web Engine Accelerators WASM
set(CORE_IO_EXPORTS
    ${GEOM_EXPORTS}
    _frame_wasm_command_validate_v1
    _frame_wasm_command_open_v1
    _frame_wasm_command_step_v1
    _frame_wasm_command_close_v2
    _frame_wasm_edit_hierarchy_v1
    _frame_wasm_place_hierarchy_v1
    _frame_wasm_move_rows_v1
    _frame_wasm_clipboard_capture_v1
    _frame_wasm_copy_plan_v1
    _frame_wasm_paste_plan_v1
    _frame_wasm_plan_convert_v1
    _frame_wasm_plan_connect_v1
    _frame_wasm_bake_local_origin_v1
    _frame_wasm_comp_validate_v1
    _frame_wasm_comp_mode_switch_v1
    _frame_wasm_comp_set_op_v1
    _frame_wasm_viewport_sel_policy_v1
    _frame_wasm_instance_source_v1
    _frame_wasm_doc_v1
    _frame_wasm_instance_local_v1
    _frame_wasm_inspect_groups_v1
    _frame_wasm_measure_points_v1
    _frame_wasm_light_profiles_v1
    _frame_wasm_studio_fill_v1
    _frame_wasm_creation_catalog_v1
    _frame_wasm_validate_params_v1
    _frame_wasm_plan_creation_placement_v1
    _frame_wasm_validate_create_inputs_v1
    _frame_wasm_pixel_plan_v1
    _frame_wasm_inverse_affine_v1
    _frame_wasm_rigid_frame_v1
    _frame_wasm_euler_xyz_v1
    _frame_wasm_apply_stretch_v1
    _frame_wasm_roundoff_tolerance_v1
    _frame_wasm_min_scale_size_v1
    _frame_wasm_coord_pose_v1
    _frame_wasm_transform_delta_v1
    _frame_wasm_apply_object_delta_v1
    _frame_wasm_auto_pivot_v1
    _frame_wasm_position_v1
    _frame_wasm_replay_position_v1
    _frame_wasm_plan_rescale_v1
    _frame_wasm_numeric_step_v1
    _frame_wasm_numeric_edit_v1
    _frame_wasm_numeric_scrub_step_v2
    _frame_wasm_field_validate_text_v1
    _frame_wasm_field_validate_number_v1
    _frame_wasm_field_write_preflight_v1
    _frame_wasm_field_native_options_v2
    _frame_wasm_author_reference_status_v1
    _frame_wasm_author_validate_v1
    _frame_wasm_author_transform_v1
    _frame_wasm_change_parent_v1
    _frame_wasm_write_parents_v1
    _frame_wasm_write_owner_links_v1
    _frame_wasm_write_owner_payload_v1
    _frame_wasm_write_instance_v1
    _frame_wasm_replica_links_v1
    _frame_wasm_target_links_v1
    _frame_wasm_target_order_v2
    _frame_wasm_camera_transfer_v1
    _frame_wasm_channel_reference_v1
    _frame_wasm_freeze_targets_v1
    _frame_wasm_write_row_order_v1
    _frame_wasm_restore_slots_v1
    _frame_wasm_write_selection_v1
    _frame_wasm_mesh_topology_v1
    _frame_wasm_profile_paths_v1
    _frame_wasm_selection_roots_v1
    _frame_wasm_browser_rows_v1
    _frame_wasm_stock_layout_v1
    _frame_wasm_property_plan_v1
    _frame_wasm_property_replay_v1
    _frame_wasm_property_paint_v1
    _frame_wasm_transform_plan_v1
    _frame_wasm_transform_replay_v1
    _frame_wasm_solo_v1
    _frame_wasm_solo_visibility_v1
    _frame_wasm_plan_delete_v1
    _frame_wasm_reveal_row_v1
    _frame_wasm_order_selection_v1
    _frame_wasm_toggle_selection_v1
    _frame_wasm_gzip_compress
    _frame_wasm_gzip_decompress
    _frame_wasm_hash_prepare_predict
    _frame_wasm_hash_restore_predict
    _frame_wasm_hash_decode_block
    _frame_wasm_hash_encode_block
    _frame_wasm_hash_owners_v1
    _frame_wasm_hash_owner_fields_v2
    _frame_wasm_hash_layout_v1
    _frame_wasm_hash_write_units_v1
    _frame_wasm_empty_perspective_v1
    _frame_wasm_valid_camera_v1
    _frame_wasm_hash_records_v1
    _frame_wasm_bvh_build_blas
    _frame_wasm_bvh_blas_header
    _frame_wasm_bvh_blas_free
    _frame_wasm_bvh_build_tlas
    _frame_wasm_bvh_tlas_header
    _frame_wasm_bvh_tlas_free
    _frame_wasm_decode_rgbe
    _frame_wasm_env_pack_f16_cdf
    _frame_wasm_pt_panels
    _frame_wasm_spline_physics_step
    _frame_wasm_soft_selection_weights
    _frame_wasm_mesh_delete
    _frame_wasm_mesh_delete_header
    _frame_wasm_mesh_delete_free
    _frame_wasm_poly_edit_header
    _frame_wasm_poly_edit_free
    _frame_wasm_poly_availability
    _frame_wasm_poly_loop_or_boundary
    _frame_wasm_poly_add_point
    _frame_wasm_poly_close_hole
    _frame_wasm_poly_bridge
    _frame_wasm_poly_line_cut
    _frame_wasm_poly_extrude_faces
    _frame_wasm_poly_extrude_edges
    _frame_wasm_poly_duplicate_faces
    _frame_wasm_poly_auto_weld
    _frame_wasm_poly_connect
    _frame_wasm_poly_crease_cos
    _frame_wasm_poly_crease_normals
    _frame_wasm_surface_sample_areas
    _frame_wasm_surface_sample_points
    _frame_wasm_surface_sample_points_range
    _frame_wasm_cloner_path_indices
    _frame_wasm_cloner_path_create
    _frame_wasm_cloner_path_destroy
    _frame_wasm_relative_frame_v1
    _frame_wasm_surface_cofactor_v1
    _frame_wasm_replica_dirty_v1
    _frame_wasm_replica_eval_v1
    _frame_wasm_replica_materialize_v1
    _frame_wasm_replica_pick_v1
    _frame_wasm_cloner_placements
    _frame_wasm_fast_patch_wire_pack
    _frame_wasm_fast_patch_wire_header
    _frame_wasm_fast_patch_wire_free
    _frame_wasm_fast_patch_admit_v1
    _frame_wasm_fast_patch_levels_v1
    _frame_wasm_fast_patch_origin_v1
    _frame_wasm_fast_patch_jobs_v1
    _frame_wasm_fast_patch_edge_v1
    _frame_wasm_fast_patch_compile
    _frame_wasm_fast_patch_plan_header
    _frame_wasm_fast_patch_plan_free
    _frame_wasm_fast_patch_hard_edges
    _frame_wasm_fast_patch_subdiv_key
    _frame_wasm_uv_unwrap_mesh
    _frame_wasm_uv_unwrap_cells
    _frame_wasm_uv_transform
    _frame_wasm_uv_cell_stats
    _frame_wasm_material_profiles
    _frame_wasm_glb_project
    _frame_wasm_glb_plans
    _frame_wasm_glb_pixels
    _frame_wasm_material_validate_v1
    _frame_wasm_material_tags_plan_v1
    _frame_wasm_material_shelf_plan_v1
    _frame_wasm_appearance_report_v1
    _frame_wasm_uv_plan_v1
    _frame_wasm_normal_map_settings_v1
    _frame_wasm_patch_mask
    _frame_wasm_uv_template
    _frame_wasm_uv_stats
    _frame_wasm_parse_ply
    _frame_wasm_parse_vtk
    _frame_wasm_parse_obj
    _frame_wasm_parse_stl
    _frame_wasm_write_stl
    _frame_wasm_parsed_mesh_header
    _frame_wasm_parsed_mesh_free
    _frame_wasm_spline_is_straight
    _frame_wasm_spline_carry_handles
    _frame_wasm_spline_tangent_ends
    _frame_wasm_spline_split
    _frame_wasm_spline_split_edit
    _frame_wasm_spline_boundaries
    _frame_wasm_spline_copy_plan
    _frame_wasm_spline_stationary_params
    _frame_wasm_spline_turn_integral
    _frame_wasm_spline_adaptive_breaks
    _frame_wasm_organic_edge_density_one
    _frame_wasm_organic_edge_density_pack
    _frame_wasm_spline_primitive
    _frame_wasm_spline_font_control_bytes
    _frame_wasm_spline_font_install
    _frame_wasm_ui_name_tip
    _frame_wasm_ui_icons
    _frame_wasm_ui_stripes
    _frame_wasm_ui_paint
    _frame_wasm_ui_sidebar
    _frame_wasm_hardware_catalog_v1
    _frame_wasm_hardware_choice_v1
    _frame_wasm_hardware_auto_name
    _frame_wasm_affine_transform
    _frame_wasm_param_solid_cage
    _frame_wasm_cage_resolve
    _frame_wasm_cage_ring_candidate
    _frame_wasm_cage_translated_rings
    _frame_wasm_cubic_fit
    _frame_wasm_outline_prepare
    _frame_wasm_outline_free
    _frame_wasm_outline_offset
    _frame_wasm_outline_arrangement
    _frame_wasm_spline_generate
    _frame_wasm_extrusion_reuse
    _frame_wasm_extrusion_plan_free
    _frame_wasm_boolean_prepare_operand
    _frame_wasm_boolean_begin
    _frame_wasm_boolean_session_header
    _frame_wasm_boolean_session_free
    _frame_wasm_boolean_finish
    _frame_wasm_boolean_finish_f64
    _frame_wasm_boolean_result_header
    _frame_wasm_boolean_result_free
    _frame_wasm_boolean_planar
    _frame_wasm_boolean_float_check
    _frame_wasm_boolean_display_edges
    _frame_wasm_boolean_triangulate_pslg
    _frame_wasm_boolean_ray_vote_batch
    _frame_wasm_boolean_ray_leaves_check
    _frame_wasm_boolean_topo_check
    _frame_wasm_normal_map_presets_v1
    _frame_wasm_normal_map_generate
    _frame_wasm_spline_line_cut
    _frame_wasm_spline_bevel
    _frame_wasm_spline_outline_analyze
    _frame_wasm_spline_outline_prepare
    _frame_wasm_spline_outline_free
    _frame_wasm_spline_outline_apply
    _frame_wasm_spline_edit_plan_v1
    _frame_wasm_spline_extrude_v1
    _frame_wasm_patch_remap_v1
    _frame_wasm_mesh_edit_plan_v1
    _frame_wasm_clearance_plan_v1
    _frame_wasm_stock_audit_batch_v1
    _frame_wasm_surface_distribute
    _frame_wasm_quad_patch_cage_v1
    _frame_wasm_surface_recognize
    _frame_wasm_earcut_2d
    _frame_wasm_surface_patch_create
    _frame_wasm_surface_patch_free
    _frame_wasm_surface_patch_eval
    _frame_wasm_surface_patch_diff
    _frame_wasm_surface_patch_transverse
    _frame_wasm_surface_patch_enclosure
    _frame_wasm_surface_builder_cell
    _frame_wasm_spline_classify_cell
    _frame_wasm_spline_surface_kinds
    _frame_wasm_spline_triangulate_planar
    _frame_wasm_spline_orient_surface
    _frame_wasm_spline_build_cell
    _frame_wasm_spline_build_surface
    _frame_wasm_source_accuracy
    _frame_wasm_spline_delete_elements
    _frame_wasm_spline_weld_vertices
    _frame_wasm_spline_set_soft
    _frame_wasm_spline_set_sequence
    _frame_wasm_spline_resolve_topology
    _frame_wasm_spline_validate
    _frame_wasm_morph_anchor
    _frame_wasm_morph_frame
    _frame_wasm_morph_region
    _frame_wasm_morph_fit
    _frame_wasm_morph_capture
    _frame_wasm_morph_adapt
    _frame_wasm_morph_adapt_polygon
    _frame_wasm_morph_evaluate
    _frame_wasm_morph_inverse
    _frame_wasm_morph_pose_tracks
    _frame_wasm_morph_bake_skeleton
    _frame_wasm_morph_plan_v1
    _frame_wasm_morph_sync_tracks_v1
    _frame_wasm_morph_skeleton_plan_v1
    _frame_wasm_decode_svg
    _frame_wasm_decode_3mf
    _frame_wasm_parse_dxf
    _frame_wasm_parse_step
    _frame_wasm_decode_gltf
    _frame_wasm_prepare_gltf
    _frame_wasm_finish_gltf
    _frame_wasm_eval_expr
    _frame_wasm_target_orient
    _frame_wasm_pick_chord_v1
    _frame_wasm_navigation_winner_v1
    _frame_wasm_cursor_zoom_v1
    _frame_wasm_navigation_plane_v1
    _frame_wasm_project_point_v1
    _frame_wasm_anim_auto_slope
    _frame_wasm_anim_segment_control
    _frame_wasm_anim_bezier_time
    _frame_wasm_anim_eval_cubic
    _frame_wasm_anim_sample_batch
    _frame_wasm_anim_plan_key_v1
    _frame_wasm_anim_batch_v1
    _frame_wasm_anim_timeline_v1
    _frame_wasm_anim_apply_psr_v1
    _frame_wasm_anim_timed_graph_v1
    _frame_wasm_curves_dependency
    _frame_wasm_curves_value_bounds
    _frame_wasm_curves_view_v1
    _frame_wasm_physics_plan_v1
    _frame_wasm_physics_topology_v1
    _frame_wasm_author_ledger
    _frame_wasm_author_validate_text
    _frame_wasm_author_validate_cas
    _frame_wasm_clearance_parts_v1
    _frame_wasm_clearance_copies_v1
    _frame_wasm_clearance_projection_v1
    _frame_wasm_clearance_closest
    _frame_wasm_clearance_swept
    _frame_wasm_belt_route
    _frame_wasm_stock_audit
    _frame_wasm_hash_validate_plan_v1
    _frame_wasm_hash_index_diff_v1
    _frame_wasm_export_subset_plan_v1
    _frame_wasm_share_link_v1
    _frame_wasm_file_policy_v1
    _frame_wasm_player_assets_v1
    _frame_wasm_doc_session_v1
    _frame_wasm_plugin_contract_v1
    _frame_wasm_scene_control_v1
    _frame_wasm_field_descriptor_batch_v1
    _frame_wasm_view_shading_v1
    _frame_wasm_view_camera_math_v1
    _frame_wasm_floating_origin_v1
    _frame_wasm_plan_view_set_v1
    _frame_wasm_render_settings_v1
    _frame_wasm_diagnostics_view_v1
    _frame_wasm_doc_session_default_v1
    _frame_wasm_doc_session_create_v1
    _frame_wasm_doc_session_destroy_v1
    _frame_wasm_doc_session_reset_v1
    _frame_wasm_doc_session_dispatch_v1
    _frame_wasm_doc_session_host_v1
    _frame_wasm_doc_session_history_v1
    _frame_wasm_doc_session_batch_v1
    _frame_wasm_doc_session_exec_v1
    _frame_wasm_doc_session_mesh_meta_v1
    _frame_wasm_doc_session_views_v1
    _frame_wasm_marquee_clip_6p_v1
    _frame_wasm_bounds_flash_clip_v1
    _frame_wasm_native_helper_v1
    _frame_wasm_gizmo_math_v1
    _frame_wasm_gesture_policy_v1
    _frame_wasm_fv_encode_v1
    _frame_wasm_fv_decode_v1
    _frame_wasm_fv_strings_v1
    _frame_wasm_plant_foliage_shapes_v1
    _frame_wasm_plant_garden_png_v1
    _frame_wasm_parse_mtl_v1
    _frame_wasm_write_indexed_mesh_v1
)
add_executable(frame_core_io_wasm
    wasm_geometry_api.cpp
    wasm_core_io_api.cpp
    wasm_web_accel_api.cpp
    wasm_boolean_api.cpp
    wasm_morph_api.cpp
    wasm_file_io_api.cpp
    wasm_pure_anim_api.cpp
    wasm_io_plan_api.cpp
    wasm_u9_data_api.cpp
    wasm_u8_view_diag_api.cpp
    wasm_document_api.cpp
    wasm_gizmo_gesture_api.cpp
)
set_source_files_properties(wasm_web_accel_api.cpp wasm_boolean_api.cpp wasm_morph_api.cpp wasm_file_io_api.cpp wasm_pure_anim_api.cpp wasm_io_plan_api.cpp wasm_u9_data_api.cpp wasm_u8_view_diag_api.cpp wasm_document_api.cpp wasm_gizmo_gesture_api.cpp PROPERTIES COMPILE_OPTIONS "-O3")
target_include_directories(frame_core_io_wasm PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(frame_core_io_wasm PRIVATE frame_editor frame_io)
frame_configure_standalone_wasm(frame_core_io_wasm "${CORE_IO_EXPORTS}")
