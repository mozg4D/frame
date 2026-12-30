# Single source inventory for the Windows editor, portable tests and WebAssembly.
# Keep host file watching, player packaging and Win32 path lookup out of WASM.

include("${CMAKE_CURRENT_LIST_DIR}/../cmake/CoreId.cmake")

set(FRAME_CORE_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/core/frame_value.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/core/job_system.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/core/pure_math.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/gzip_codec.cpp"
)

set(FRAME_GEOMETRY_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/geometry/belt_routing.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/boolean_csg.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/boolean_kernel.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/boolean_planar.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/cad_generators.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/cage_resolver.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/canonical_mesh.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/mesh_incidence.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/clearance_kernel.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/fast_patch_topology.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/frame_parametric.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/mesh_boolean.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/mesh_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/mesh_unite.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/normal_map_kernel.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/primitives.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/procedural_plants.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/quad_spline_patch.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/retopology.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/rmf_ribbon_plan.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/source_accuracy.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_authoring.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_bevel.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_generators.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_line_cut.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_outline.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_outline_cage.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_patch.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_primitives.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/spline_sampling.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/stock_audit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/surface_builder.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/surface_recognition.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/unite_kernel.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/geometry/uv_tools.cpp"
)

set(FRAME_SCENE_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/scene/animation.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/animation_eval.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/curves_dependency.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/cloner.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/morph_math.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/morph_physics.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/scene_store.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/scene_store_helpers.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/scene_properties.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/scene_hierarchy.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/scene_history.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/scene_evaluation.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/scene_instances.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/documentation.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/scene_programs.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/scene/viewport_camera.cpp"
)

set(FRAME_IO_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/io/extra_io.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/gltf_io.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/hash_codec.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/mesh_io.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/polygon_import.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/radiance.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/step_io.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/web_io_dxf.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/web_io_gltf.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/web_io_step.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/web_io_xml.cpp"
)

# Small portable operations called by SceneStore and the browser ABI.
# Keep CommandBus and desktop services out of this list.
set(FRAME_PORTABLE_EDITOR_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/editor/command_service.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/command_catalog.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/history_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/ungroup.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/parent_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/property_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/transform_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/solo_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/delete_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/creation_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/copy_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/convert_edit.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/position.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/rescale.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/numeric_scrub.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/fields_contract.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/author_contract.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/inspection.cpp"
)

set(FRAME_EDITOR_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/editor/command_bus.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/scene_creation.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/frame_ai_bridge.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/frame_ai_tools.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/frame_ai_values.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/frame_ai_editing.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/frame_ai_materials.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/frame_ai_animation.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/frame_ai_views.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/frame_ai_collaboration.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/plugin_host.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/transform_gizmo.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/editor/selection_tools.cpp"
)

set(FRAME_HOST_IO_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/io/file_instance.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/io/player_overlay.cpp"
    "$<$<PLATFORM_ID:Windows>:${CMAKE_CURRENT_LIST_DIR}/platform/executable_path_win32.cpp>"
)
