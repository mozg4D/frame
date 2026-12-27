# Configured through: cmake -S native -B native/build/cpu -DFRAME_CPU_TESTS_ONLY=ON
set(FRAME_TEST_SRC "${CMAKE_CURRENT_LIST_DIR}/../src")
set(FRAME_MESHOPT_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party/meshoptimizer"
    CACHE PATH "Existing meshoptimizer v1.3 source checkout")
option(FRAME_TEST_COVERAGE "Instrument portable native tests for gcov coverage" OFF)

if(NOT EXISTS "${FRAME_MESHOPT_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "meshoptimizer sources missing. Clone tag v1.3 into native/third_party/meshoptimizer, "
        "or pass -DFRAME_MESHOPT_DIR=<source-directory>. No substitute geometry is used.")
endif()
set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory("${FRAME_MESHOPT_DIR}" meshoptimizer EXCLUDE_FROM_ALL)
find_package(Threads REQUIRED)

include("${FRAME_TEST_SRC}/core_sources.cmake")
add_library(frame_test_core STATIC
    ${FRAME_CORE_SOURCES}
    ${FRAME_GEOMETRY_SOURCES}
    ${FRAME_SCENE_SOURCES}
    ${FRAME_PORTABLE_EDITOR_SOURCES}
    ${FRAME_IO_SOURCES}
    ${FRAME_HOST_IO_SOURCES}
    ${FRAME_EDITOR_SOURCES}
)
target_include_directories(frame_test_core PUBLIC "${FRAME_TEST_SRC}")
target_link_libraries(frame_test_core PUBLIC meshoptimizer Threads::Threads)
target_compile_features(frame_test_core PUBLIC cxx_std_23)
# A newly added production core translation unit must not silently disappear
# from portable tests or the coverage denominator.
get_target_property(FRAME_LISTED_CORE_SOURCES frame_test_core SOURCES)
set(FRAME_NORMALIZED_CORE_SOURCES)
foreach(source IN LISTS FRAME_LISTED_CORE_SOURCES)
    # A platform-only generator expression has no path at configure time.
    # The unconditional core inventory below still requires every portable file.
    if(source MATCHES "^[$]<")
        continue()
    endif()
    file(REAL_PATH "${source}" normalized)
    list(APPEND FRAME_NORMALIZED_CORE_SOURCES "${normalized}")
endforeach()

foreach(module core editor geometry io scene)
    file(GLOB_RECURSE FRAME_MODULE_SOURCES CONFIGURE_DEPENDS "${FRAME_TEST_SRC}/${module}/*.cpp")
    foreach(source IN LISTS FRAME_MODULE_SOURCES)
        file(REAL_PATH "${source}" normalized)
        if(NOT normalized IN_LIST FRAME_NORMALIZED_CORE_SOURCES)
            message(FATAL_ERROR "Production core source missing from native tests: ${normalized}")
        endif()
    endforeach()
endforeach()
if(MSVC)
    target_compile_options(frame_test_core PUBLIC /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
else()
    target_compile_options(frame_test_core PUBLIC -Wall -Wextra -Wno-unused-parameter -ffp-contract=off)
endif()
if(FRAME_TEST_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        message(FATAL_ERROR "FRAME_TEST_COVERAGE requires GCC/gcov; no synthetic coverage report is produced")
    endif()
    target_compile_options(frame_test_core PUBLIC --coverage -O0 -g)
    target_link_options(frame_test_core PUBLIC --coverage)
endif()

get_filename_component(FRAME_TEST_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
add_executable(frame_core_tests "${FRAME_TEST_SRC}/tests/main_tests.cpp"
    "${FRAME_TEST_SRC}/tests/core_coverage_combinations.cpp"
    "${FRAME_TEST_SRC}/tests/surface_coverage.cpp")
target_link_libraries(frame_core_tests PRIVATE frame_test_core)
if(MSVC)
    # main_tests.cpp exceeds the standard COFF section limit in the Windows CPU build.
    target_compile_options(frame_core_tests PRIVATE /bigobj)
endif()
target_compile_definitions(frame_core_tests PRIVATE FRAME_TEST_CPU_ONLY=1
    "FRAME_TEST_REPO_ROOT=\"${FRAME_TEST_REPO_ROOT}\"")
add_executable(frame_core_bridge frame_core_bridge.cpp)
target_link_libraries(frame_core_bridge PRIVATE frame_test_core)
target_compile_definitions(frame_core_bridge PRIVATE
    "FRAME_TEST_REPO_ROOT=\"${FRAME_TEST_REPO_ROOT}\"")
set_target_properties(frame_core_tests frame_core_bridge PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# One process per suite: a crash is isolated and CTest can still run the rest.
# Existing temporary-file fixtures have fixed names, so keep these serial.
set(FRAME_CPU_SUITES
    SharedPwaCore CoreMath SoaScene500k Meshletizer SplinePatchGenerator HashCodecAndRealFiles
    EditorCoreGizmoCommandBus CoreSceneHistoryGeneratorsAndCommands
    CorePolygonModelingAndPrimitives CoreIoAndCamerasAndGizmo
    CadInteractiveSplinesAndGenerators CadBooleanAndRetopology
    CadUvToolsAndAnimationHashRoundTrip FullCoreParametricShapesAndPlants
    FullCoreGeneratorsTagsDocAndFrameAi FullCoreModelingToolsAndExtraIo
    RealWebCoreHashFixtures Stage38CoreCompleteness Stage39HtmlUiParity
    Stage310FullCoreParity Stage311CoreFidelityAndPerf
    NavigationHoverAndDeterminism QaParityAndRegressions Wave2CoreParity Wave3RenderAndNavParity
    Wave4GizmoInputMenusParity Wave5UiIconsMaterialParity GizmoAndCoordRegressions
    Wave3QaParityAndPerf Wave4QaParity Wave5SceneControlAndFirstClicks
    Wave6Cat1To3Parity Wave6Cat4To6Parity Wave6Cat7To9Parity Wave6Cat10To12Parity
    Wave6Cat13To14Parity Wave6Cat15To17Parity Stage62ModularExeAndHtmlPlayer
    CoreCoverageCombinations SurfaceCoverage AtomicHistory PortableUngroup AxisTravelBeltStockAndSurfaces
    Wave5CoreUndoJobGeometryAndStep U3uSharedFieldsContract U3vUnifiedAuthorContractAndMerge)
foreach(suite IN LISTS FRAME_CPU_SUITES)
    add_test(NAME "native.cpu.${suite}" COMMAND frame_core_tests
        "--suite=${suite}" "--repo-root=${FRAME_TEST_REPO_ROOT}")
    set_tests_properties("native.cpu.${suite}" PROPERTIES
        LABELS "native;cpu" TIMEOUT 300 RUN_SERIAL TRUE
        WORKING_DIRECTORY "${FRAME_TEST_REPO_ROOT}")
endforeach()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME "native.cpu.RunnerScopeContracts" COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_LIST_DIR}/check_runner.py" "--binary=$<TARGET_FILE:frame_core_tests>")
set_tests_properties("native.cpu.RunnerScopeContracts" PROPERTIES
    LABELS "native;cpu;infrastructure" TIMEOUT 120 RUN_SERIAL TRUE
    WORKING_DIRECTORY "${FRAME_TEST_REPO_ROOT}")
