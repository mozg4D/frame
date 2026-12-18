# Native hosts run the data-only web spline kernel. Web workers already have a JS engine.
include_guard(GLOBAL)
include(FetchContent)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)
FetchContent_Declare(frame_quickjs
    URL https://codeload.github.com/quickjs-ng/quickjs/tar.gz/d7215b0ad3fc2c562e8317fd9bca058fd4863804
    URL_HASH SHA256=a49defe70cbcae9226d9fac025af116e87ebae2440dcff1ca3c80b79e1cdef0b
    EXCLUDE_FROM_ALL
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(frame_quickjs)

function(frame_add_cage_kernel target)
    set(base "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/..")
    set(out "${CMAKE_CURRENT_BINARY_DIR}/pwa_kernel/frame_cage.inc")
    add_custom_command(OUTPUT "${out}"
        COMMAND "${Python3_EXECUTABLE}" "${base}/cmake/pack_cage.py"
            "${base}/../index.html" "${base}/src/geometry/pwa_cage.js"
            "${frame_quickjs_SOURCE_DIR}/LICENSE" "${out}"
        DEPENDS "${base}/cmake/pack_cage.py" "${base}/../index.html" "${base}/src/geometry/pwa_cage.js"
            "${frame_quickjs_SOURCE_DIR}/LICENSE"
        VERBATIM)
    target_sources(${target} PRIVATE "${out}" "${base}/src/geometry/pwa_cage.cpp")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/pwa_kernel")
    target_link_libraries(${target} PRIVATE qjs)
endfunction()
