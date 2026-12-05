# Native CPU tests and execution coverage

This target compiles the production C++ `core`, `editor`, `geometry`, `io`, and
`scene` sources. It makes the existing CPU assertions executable without the
Windows renderer. It does not change Frame's Windows/DX12 application target and
does not provide substitute GPU, UI, image-decode, or hardware timing results.

## Build and run

Requirements: CMake 3.28+, Python 3, a C++23 compiler, threads, and the same meshoptimizer
v1.3 sources used by the desktop build. Dependencies and binaries remain ignored.

```sh
git clone --depth=1 --branch v1.3 https://github.com/zeux/meshoptimizer.git native/third_party/meshoptimizer
python3 native/tests/build_cpu.py --build-dir native/build/cpu
ctest --test-dir native/build/cpu --output-on-failure --output-junit native-cpu.xml
node tests/native-shared.mjs --binary=native/build/cpu/frame_core_bridge
```

On Windows the executable names end in `.exe`. Pass `--cmake=/absolute/path/to/cmake`
when CMake is not on `PATH`. The wrapper performs a clean build, hashes source and
meshoptimizer inputs before and after the build, rejects changing inputs, and
writes `build-receipt.json` with the resulting executable hashes. It explicitly
selects the checkout above, overriding a cached external dependency path. The
receipt certifies build provenance; tests must still run afterward. Its status is
invalidated before a new build begins.

Direct CMake builds remain available with `-DFRAME_CPU_TESTS_ONLY=ON`; they can
select another meshoptimizer checkout with `-DFRAME_MESHOPT_DIR`. Such builds do
not acquire a source provenance receipt from the wrapper.

The named CTest suites run in separate processes, so a crash cannot prevent the
remaining suites from running. They run serially because some existing fixtures
use fixed temporary filenames. The runner also supports:

```sh
native/build/cpu/frame_core_tests --list
native/build/cpu/frame_core_tests --suite=CoreCoverageCombinations
native/build/cpu/frame_core_tests --export-sample=sample.hash
native/build/cpu/frame_core_tests --verify-hash=sample.hash
```

`--repo-root=/absolute/path/to/frame` overrides fixture discovery. A requested
hardware-only suite exits 77 and prints `UNAVAILABLE` in a CPU build. Mixed suites
print each unavailable Windows block separately; their passed CPU checks do not
qualify those blocks. Missing fixtures required by a selected test produce
`BLOCKED` and exit 77, including a suite that cannot execute any assertions. A
`frame_core_tests` success is always scoped to the CPU tests that actually ran.
The ordinary desktop `frame_tests` executable retains the full Windows/DX12
checks, additionally registered as `native.windows.hardware` in its CTest build.
Each suite also emits a `[SUITE_JSON]` record with its requested/available scope,
assertion count, `skippedHardware`, `blockedFixtures`, and `blockedHardware`.
The final `[SUMMARY_JSON]` record preserves the same exclusions. Hardware
exclusions in a CPU build never represent hardware acceptance.
The separate `RunnerScopeContracts` CTest regression verifies that missing
fixtures and explicit hardware requests remain blocked, while mixed suites
preserve their hardware exclusion metadata.

`SurfaceCoverage` checks RMF planning with analytic rectangle areas, closed cube
volume, holes, curved digons and strips, boundary edge classification, both CAD
and Organic modes, and subdivision/LOD limits. Quad fitting checks original-mesh
BVH containment, topology, pinned crease corners, plane and sphere constraints,
serial/threaded equivalence, and solver callback failure handling. Its public
pure-quad topology assertion remains active at low cell budgets; a runtime that
returns triangle cells is reported as a failing contract.

## Real frameAI transport

`frame_core_bridge` accepts one JSON request per stdin line and writes exactly
one production `executeFrameAiJson` response per stdout line. Diagnostics go to
stderr. It owns a real `SceneStore`, `CommandBus`, canonical meshes, clipboard,
plugin host, and a 1280×720 CPU camera. It uses the desktop pipe's scene/generator
completion barrier and independent mesh cloning, without GPU uploads or host
command overrides. An unsupported or incompatible operation is observable by the
tests; the transport does not manufacture browser API response fields.

## GCC/gcov function and line coverage

```sh
python3 native/tests/build_cpu.py --build-dir native/build/coverage --coverage
ctest --test-dir native/build/coverage --output-on-failure --output-junit coverage-cpu.xml
node tests/native-shared.mjs --binary=native/build/coverage/frame_core_bridge --report=tests/results/native-shared-coverage.json
python3 native/tests/collect_coverage.py
```

The build wrapper clears old `.gcda` counters in the selected configured Frame
build directory before the clean build. Subsequent CTest and shared scenarios
accumulate their executions. Preserve unchanged sources and binaries through the
entire run. The collector verifies the build receipt, current source hashes,
executable hashes, and coverage note hashes before reporting coverage.

The collector reads actual `gcov --json-format` data, includes unexecuted core
translation units in the denominator, and merges inline/header functions by
mangled identity and source position. Tests, third-party code, the standard
library, Windows UI, and GPU rendering are excluded and named in the scope.
Each source has its SHA-256, uncovered executable line numbers, and function
execution counts. Template/lambda instantiations count as compiler-emitted
functions. Execution coverage does not prove all behavior or input combinations
are correct. No data or a production `.cpp` omitted from instrumentation is an
error, never a successful coverage report.
