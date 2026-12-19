# Compiles a Slang shader entry point to SM 6.6 DXIL at build time.
function(frame_add_slang_shader)
    cmake_parse_arguments(ARG "" "TARGET;SOURCE;ENTRY;PROFILE;OUTPUT_NAME" "DEPENDS" ${ARGN})

    set(OUT_DIR "${CMAKE_BINARY_DIR}/shaders")
    set(OUT_FILE "${OUT_DIR}/${ARG_OUTPUT_NAME}.dxil")

    add_custom_command(
        OUTPUT "${OUT_FILE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${OUT_DIR}"
        COMMAND "${FRAME_SLANGC}"
            "${ARG_SOURCE}"
            -target dxil
            -profile "${ARG_PROFILE}"
            -entry "${ARG_ENTRY}"
            -matrix-layout-column-major
            -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            -I "${CMAKE_CURRENT_BINARY_DIR}/generated"
            -O3
            -o "${OUT_FILE}"
        DEPENDS "${ARG_SOURCE}" ${ARG_DEPENDS}
        COMMENT "Slang -> DXIL: ${ARG_OUTPUT_NAME}.dxil (${ARG_PROFILE}:${ARG_ENTRY})"
        VERBATIM
    )

    set_property(TARGET ${ARG_TARGET} APPEND PROPERTY FRAME_COMPILED_SHADERS "${OUT_FILE}")
endfunction()

# Compiles a shared Slang shader entry point to WebGPU WGSL (SYNC-003: Slang -> DXIL/WGSL).
function(frame_add_slang_wgsl_shader)
    cmake_parse_arguments(ARG "" "TARGET;SOURCE;ENTRY;STAGE;OUTPUT_NAME" "DEPENDS" ${ARGN})

    set(OUT_DIR "${CMAKE_BINARY_DIR}/shaders/wgsl")
    set(OUT_FILE "${OUT_DIR}/${ARG_OUTPUT_NAME}.wgsl")

    add_custom_command(
        OUTPUT "${OUT_FILE}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${OUT_DIR}"
        COMMAND "${FRAME_SLANGC}"
            "${ARG_SOURCE}"
            -target wgsl
            -stage "${ARG_STAGE}"
            -entry "${ARG_ENTRY}"
            -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
            -I "${CMAKE_CURRENT_BINARY_DIR}/generated"
            -O3
            -o "${OUT_FILE}"
        DEPENDS "${ARG_SOURCE}" ${ARG_DEPENDS}
        COMMENT "Slang -> WGSL: ${ARG_OUTPUT_NAME}.wgsl (${ARG_STAGE}:${ARG_ENTRY})"
        VERBATIM
    )

    set_property(TARGET ${ARG_TARGET} APPEND PROPERTY FRAME_COMPILED_WGSL "${OUT_FILE}")
endfunction()
