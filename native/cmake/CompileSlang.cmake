# Keep compilation and the bundle manifest tied to the same outputs. The
# hardware probes have a separate target and never enter the editor's DXIL.
function(frame_slang_command FORMAT)
    cmake_parse_arguments(ARG "" "TARGET;SOURCE;ENTRY;PROFILE;STAGE;OUTPUT_NAME" "DEPENDS" ${ARGN})
    set(OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    if(FORMAT STREQUAL "dxil")
        set(OPTIONS -profile "${ARG_PROFILE}" -entry "${ARG_ENTRY}" -matrix-layout-column-major)
    else()
        set(OUT_DIR "${OUT_DIR}/wgsl")
        set(OPTIONS -stage "${ARG_STAGE}" -entry "${ARG_ENTRY}")
    endif()
    set(OUT_FILE "${OUT_DIR}/${ARG_OUTPUT_NAME}.${FORMAT}")
    add_custom_command(
        OUTPUT "${OUT_FILE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${OUT_DIR}"
        COMMAND "${FRAME_SLANGC}" "${ARG_SOURCE}" -target ${FORMAT} ${OPTIONS}
            -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            -I "${CMAKE_CURRENT_BINARY_DIR}/generated"
            -O3 -o "${OUT_FILE}"
        DEPENDS "${ARG_SOURCE}" ${ARG_DEPENDS}
        COMMENT "Slang -> ${ARG_OUTPUT_NAME}.${FORMAT} (${ARG_ENTRY})"
        VERBATIM
    )
    set_property(DIRECTORY APPEND PROPERTY "${ARG_TARGET}_outputs" "${OUT_FILE}")
endfunction()

function(frame_add_slang_shader)
    frame_slang_command(dxil ${ARGN})
endfunction()

function(frame_add_slang_wgsl_shader)
    frame_slang_command(wgsl ${ARGN})
endfunction()
