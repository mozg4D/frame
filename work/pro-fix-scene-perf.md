# Scene/history performance and HASH persistence fixes

## Acceptance result

**The permitted changes are implemented and verified, but the entire requested
acceptance is not green within the specified edit boundary.** All five W3F
preservation families, W3G Block 4, the three W3E texture regressions, sparse
hierarchy scaling, Cloner background scaling, typed-history accounting and
oversized-entry handling are fixed. Four original W3E checks still fail in
out-of-scope geometry or opaque mesh-snapshot producers. The distinction between
the accounted history cap and a global actual-RAM guarantee is explicit below.

Final verification ran on Linux on 2026-12-05, after the last source change and
completed rebuild. Original tests are unchanged and retain their original exit
statuses, including nonzero statuses for the remaining failures.

| Suite / gate | Before: fetched `main` | After: this change |
| --- | --- | --- |
| W3E `test_perf_memory_stress` | 230/243 pass; **13 fail** | **239/243 pass; 4 fail** |
| W3F `pro-w3f-golden-scenes.mjs` | 12,919/12,993 pass; **74 fail** | **13,222/13,222 pass**, all six scenes |
| W3G Block 4 | 2,384 failures / 305,457 checks | **305,457 checks, 0 failures**; all 13 coverage gates pass |
| `test_scene_workflows` | 90/90 cases, 126,752 assertions | **90/90 cases, 126,752 assertions** |
| `test_gizmo_selection` | 413/413 cases, 6,990 assertions | **413/413 cases, 6,990 assertions** |
| `frame_core_tests` | 24 suites, 1,978,455 assertions, 0 failures | **24 suites, 1,978,455 assertions, 0 failures** |
| W3B HASH section | 121/156 pass; 35 fail | **152/156 pass; 4 fail**, diagnosed below |
| W4A full HTML/Share matrix | 364/465 pass; 101 fail | **439/465 pass; 26 fail**, all remaining failures in HTML packaging |
| W4A ShareURL matrix subgroup | 102/152 pass; 50 fail | **152/152 pass** |
| W4A invalid-input section | 55/72 pass; 17 fail | **68/72 pass; 4 fail**, all Web legacy routing |
| W4A size-limit section | 29/31 pass; 2 fail | **30/31 pass; 1 fail**, Web packed-size limit |

The core suite explicitly skips 11 Windows/DX12/hardware-only checks in this CPU
configuration; those skips are not counted as passes. W3F executes more
assertions after repair because previously absent authoring/camera records are
now present and individually checked.

### Golden scenes

| Unchanged source fixture | Bytes | Preservation failures before | After |
| --- | ---: | ---: | ---: |
| `pro-cad-assembly.hash` | 16,093 | 1 | 0 |
| `pro-spline-industrial.hash` | 12,526 | 55 | 0 |
| `pro-materials-lighting.hash` | 18,113 | 1 | 0 |
| `pro-animation-physics.hash` | 13,584 | 15 | 0 |
| `pro-large-scale-10km.hash` | 6,352 | 1 | 0 |
| `pro-organic-landscape.hash` | 34,000 | 1 | 0 |
| **Total** | **100,668** | **74** | **0** |

The five repaired W3F families are saved viewport state, spline Morph reference
flags, masked material tags, QuadPatch source geometry and vector/PLA animation
authoring. These results cover production Web codecs/authoring validation and
the native CPU bridge, not browser or EXE visual sign-off.

### Performance and retained memory: before / after

These are the final sequential W3E full-suite runs, with no build or other test
running concurrently from this task. Timings are the original suite's medians,
in milliseconds. The host is shared and sub-microsecond readings approach the
timer/measurement overhead; the sparse scaling result is supported by traversal
structure and dirty-count/untouched-state assertions, not a claimed precise
10,000-fold latency ratio.

| Measurement | Before | After |
| --- | ---: | ---: |
| 10k entities, one dirty, hierarchy median | 0.009540 ms | 0.000049 ms |
| 500k entities, one dirty, hierarchy median | 0.524284 ms | 0.000048 ms |
| 500k entities, 100 dirty, hierarchy median | 0.555646 ms | 0.002289 ms |
| 500k entities, 100 dirty, mutation + hierarchy + upload preparation | 0.571911 ms | 0.007950 ms |
| Warm sparse evaluation allocations | 0 | 0 |
| 1k clones + 1k unrelated groups | 0.421223 ms | 0.086857 ms |
| 4k clones + 4k unrelated groups | 5.176401 ms | 0.467028 ms |
| 16k clones + 16k unrelated groups | 83.905255 ms | 1.747103 ms |
| Cloner empirical exponent for 16x size growth | 1.9095 | 1.0825 |
| 100k-clone warm scratch allocations | 7 calls / 12,800,134 bytes | 5 calls / 130 bytes |
| One transform entry: reported / owned-container lower bound | 624 / 3,528 bytes | 3,552 / 3,552 bytes |
| Retained entries after 100,000 transform commits | 100,000 | 100 |
| Those transforms: reported / owned-storage lower bound | 63,300,000 / 352,800,000 bytes | 357,440 / 355,200 bytes |
| One oversized rename: retained history bytes | 268,442,540, above 256 MiB | 0; completed edit remains, history barrier |
| Pressure test peak `historyBytes()` | 268,434,570 bytes, incomplete old accounting | 264,367,811 bytes |
| Pressure test cap observations / violations | 43,074 / 0 reported | 43,074 / 0 |
| No-op prune retained texture payload | 0 bytes, corrupted | 4,096 bytes, unchanged |
| Redo material texture index after one-asset compaction | 1, outside the table | 0, correct retained asset |
| Assets removed while material-delete Undo still needs one | 1, incorrect | 0 |
| Mesh custom snapshot: reported / payload lower bound | 298,415 / 467,008 bytes | 301,303 / 467,008 bytes; **producer still undercounts** |
| Scene RSS after 500k fixture | 323,166,208 bytes | 330,248,192 bytes |

The adjacency, widened depths and reusable traversal work buffer cost roughly
6.7 MiB at 500k entities. They belong to scene evaluation, not Undo history.

Full hierarchy locality was separately checked because an intermediate
parent-grouped BFS order caused a measurable regression; the final code restores
dense order inside each level. The final full-suite pair measured 4.258581 ms
before and 7.332125 ms after for a full 500k update. Three subsequent alternating
`--suite=scene` runs measured before `[7.307451, 5.881217, 5.328176]` and after
`[5.240750, 7.716064, 5.673498]` ms: medians **5.881217 / 5.673498 ms**. This noisy
control does not establish a full-update speedup or a consistent remaining
regression. All three new-branch scene-only runs pass; the original branch still
fails its two sparse scaling checks each time.

### Additional focused checks, kept only in `/tmp`

| Probe | Final result | Main coverage |
| --- | --- | --- |
| `test_scene_perf_extra` | **32/32** | Dirty overlapping roots, GPU-dirty backlog, CSR invalidation, 1,100-deep graphs, cycle/selection/material/Isolate ancestry, Target/Cloner boundaries |
| `test_scene_history_extra` | **183/183** | Texture leases/compaction/retirement, branch and refreshed-snapshot ordering, material/environment clipboard collisions, exact matrices, nested snapshot capacities, large Scene Control captures |
| `test_hash_fidelity` | **122/122** | Actual evaluated Morph, three reloads, authored rest/source topology, UV and hard-crease aliases, stale-map fallback, camera/layout/units, native extensions and RGB |
| `test_morph_aliases` | **78/78** | Added shading aliases retain source identity, UVs/flags/weights/poses; no accumulation; downstream QuadPatch rebuilds for a changed pose |

These probes supplement the original suites; they do not replace failing
assertions or change original acceptance criteria.

### Exact remaining failures

The four W3E failures are:

1. `history_memory_accounting_lower_bounds / mesh_history_counts_all_owned_buffers`.
2. `geometry.unite_quality / closed_genus_zero_surface`: unchanged two
   nonmanifold edges and two zero-area faces.
3. `spline_patch_2304_cad / incident_result_equals_fresh_full_per_cell_exactly`.
4. `spline_patch_2304_cad / cad_updates_full_adaptive_dependency_closure`:
   partial output has 4,632 triangles versus 4,952 for a fresh full rebuild;
   160 cells mismatch. Both direct geometry results are unchanged.

The four W3B failures are the three out-of-scope public API issues in the
boundary table below, plus `polygon Morph preserves its indexed source target`.
That last original assertion reads **exported HASH rest positions** and expects
the evaluated 5 mm displacement. The repaired HASH correctly stores 0 mm rest;
the independent C++ probe verifies the intended source vertex actually evaluates
to 5 mm after each reopen. The original Morph persistence check and all composite
Morph/Curvature/QuadPatch scene comparisons now pass. The original assertion is
still reported failed, not reclassified or suppressed.

W4A's 26 remaining matrix failures are eight external-resource checks, eight
export-name checks, eight plugin-catalogue checks and two additional embedded
resource checks. Its four invalid-input failures are Web raw/gzip `#hash=`
open/start routes. Its only limit failure is Web accepting 16,777,217 packed
bytes. Native packed and decoded lower/exact/upper-bound cases all pass,
including rejection above 16 MiB and 512 MiB respectively. An earlier concurrent
development run hit a source-fingerprint guard and a boundary worker termination;
the final frozen-source, serial run completed all 31 checks and is the result
reported here.

## Scope and provenance

Work starts from freshly fetched `origin/main`, commit
`258bdf796db74f36435e2bad33ae18a847b524d0`, on `pro/fix-scene-perf`.
The requested `git fetch --all` and
`git checkout -B pro/fix-scene-perf origin/main` were executed before edits.
Both root `AGENTS.md` and `native/AGENTS.md` were read.

Only these production files and this report are changed:

- `native/src/scene/scene_store.hpp`
- `native/src/scene/scene_store.cpp`
- `native/src/io/hash_codec.hpp`
- `native/src/io/hash_codec.cpp`
- `work/pro-fix-scene-perf.md`

Original reports, test sources, the golden-scene generator and all six golden
HASH fixtures were extracted with `git show` into `/tmp/frame-scene-perf`.
No test source, fixture, build file or generated test output is committed.
A detached worktree at the exact base commit supplies the before measurements;
the before/after runs use the same test sources, compiler and build options.

| Source branch | Commit used |
| --- | --- |
| `origin/pro/w3e` | `949e83f76ed77bc1f168cbb40fca0d8240afbbd6` |
| `origin/pro/w3f` | `7bb9e9cb2934355128cc1500420ef47114851dbe` |
| `origin/pro/w3b` | `62582c5572cd2dbe6511c4b2231b30de31ec95d7` |
| `origin/pro/w4a` | `1f7009a4c39bc2a96815bab0d29fa69ca7bbd064` |
| `origin/pro/w3g` | `fddb7adb857ed7e08f0fee5bb8af1d94aaf04852` |

The original Wave reports used an older production base. All before numbers in
this report are newly measured against the fetched `origin/main`, rather than
copied from those reports.

## Implementation

### Sparse hierarchy and generators

SceneStore caches ordered child adjacency as CSR offsets and dense child slots,
invalidated by `structureRevision_`. A sparse evaluation marks the dirty
inheriting descendant closure and evaluates its roots breadth-first. It does
not scan the complete depth order or accumulated GPU-dirty backlog. Direct
Cloner inputs remain independent transform roots.

Depth construction uses a linear breadth-first walk, followed by a dense-stable
counting scatter within levels. The latter preserves sequential SoA access for
full evaluations even when children are interleaved across many parents in
dense storage. Depth storage is widened to `u32`; ancestry guards use the live
entity count instead of fixed 64/512/4096 limits. Reorder, reparent, destroy,
restore and custom history order changes invalidate the child index.

Generator traversal uses cached child spans instead of repeatedly searching all
entities for children. Grid, Linear and Radial Cloners emit each transform
directly instead of allocating an intermediate matrix for every copy. The
deterministic copy order, random seed semantics and source-family alternation
are retained.

Complexity qualification: with unchanged structure and no Target components,
hierarchy evaluation is `O(D)`, where `D` is the affected inheriting descendant
closure. The existing Target pass still visits every Target constraint and its
ancestry/affected owner subtree; it is not claimed to be `O(D)` for a scene with
many unrelated constraints. A topology/order mutation rebuilds adjacency in
`O(N + sibling sorting)`. The existing recursive generator depth limit is not
changed.

### History accounting, texture leases and exact replay

History now charges the allocated `HistoryOp` variant buffer, transform item
capacity, nested snapshot buffers and strings, and unused stack capacity. The
budget includes both Undo and Redo. SceneStore-owned callbacks account for
their known material, stock-asset, Scene Control field/program, Morph and
Physics payloads. Heap strings distinguish inline SSO storage from separately
allocated capacity. Unordered-container node overhead and callable control
storage use conservative estimates; this is allocated payload accounting, not
an operating-system RSS measurement.

The accounted retained history budget is 256 MiB and transform-only history is limited to
100 actions. An entry larger than the budget leaves the completed edit in place
and establishes a history barrier, rather than retaining an over-budget entry
or allowing older history to replay across an unrecorded edit. Refreshed create
snapshots are reaccounted and rebudgeted. Undo/Redo stack moves retain leases and
are budgeted after replay.

History texture references use stable GUIDs. Shared image payloads retained only
by history are charged once; live scene material/environment payloads remain
scene-owned. Typed material snapshots are remapped after asset compaction;
SceneStore material callbacks retain explicit GUID leases and resolve indices
after replay. New branch/snapshot leases are retained before old leases are
released. When the last history lease disappears and there is no live scene
reference, image/path allocations are freed immediately; the unused asset-table
row remains for explicit compaction.

`pruneUnusedTextureAssets()` first establishes whether anything will be removed.
A no-op prune no longer moves live payloads into a temporary vector that is then
discarded. Clipboard freezes referenced material image bytes at Copy time and
remaps assets at Paste time, including source clear/prune and GUID collisions.
Embedded camera environment assets are also frozen; a path collision gets a
fresh path and the pasted camera reference is remapped. Native environment
rendering still has the separate host-loader limitation described below.

Delete history now stores exact local matrices of detached surviving children.
Undo restores those Float64 matrices directly, avoiding accumulated inverse and
matrix-multiplication roundoff. Graph cache invalidation follows restoration.

**The global exact-RAM requirement is not fully closed:** arbitrary external
`HistoryCustomOp` callbacks still declare their own payload size. A portable
`std::function` does not expose nested captured allocations. The concrete
out-of-scope producers and failing W3E check are listed below.

### HASH v1 authoring fidelity

The codec preserves all 27 root camera values for headless save, independent
display/rescale units, four-view layout/shading and the canonical boolean
navigation flag. A supplied live camera updates the perspective pose while
retaining saved orthographic panes. Missing camera environment and omitted
hardware parameters use the Web defaults.

Morph reference flags, vector/PLA animation records, authored crease angle,
material tag identities/order/masks (including explicitly empty masks), source
vertex identity and UV corner data survive round trips. Polygon serialization
uses authored/rest geometry for Morph, Curvature and QuadPatch, instead of
feeding previously evaluated output back into the modifier on reopen.

Transient alias provenance records exact source indices and a topology
signature, without retaining a duplicate polygon scene. It is not exported.
Source collapse requires matching topology, rest positions and Morph pose
deltas; edited divergent aliases use the safe live-geometry fallback. Runtime
normal reconstruction must preserve source-index correspondence and propagate
new shading aliases consistently through rest data, poses and this provenance.

Root Scene Control metadata keeps canonical numeric source references without
hydrating incompatible duplicate native programs. Physics gravity converts
between HASH mm/s² and native m/s².

Native controls absent from the Web SPL1 schema are preserved in an owner-scoped
typed AuthorData opaque record, format `frame.native-parameters`, version 1:
nondefault camera FOV/clips/projection; Lathe segments/axis/sampling/caps; Sweep
scale/twist/sampling/caps/pivot; and exact RGB/point-light identity. Existing
canonical SPL1/light records remain usable. IDs avoid active/retired records;
payloads validate type, range and version; returning to defaults retires the
extension. This preserves the data through the real Web semantic codec; it does
not add Web renderer support for those native controls. Likewise, preserving
vector animation records does not add native evaluation of every Web animation
channel.

### ShareURL

Version parsing is local to the URL fragment. `#scene=v1.` requires gzip and
canonical unpadded base64url, including zero unused pad bits. Duplicate scene
fragments, whitespace/padding/standard alphabet in a canonical link, absent
version, reserved gzip flag bits and over-limit inputs are rejected before scene
replacement. Legacy `#hash=` accepts raw HASH and gzip; a hostname containing
`v1.` cannot change its interpretation.

The packed limit is 16 MiB and the decoded gzip limit is 512 MiB. The encoded-size
guard precedes allocation of the decoded buffer. The generic binary base64 API
continues to accept standard base64; ShareURL validation is deliberately stricter.

### Portable-core / WASM checks

All changes use portable C++23 and existing portable core dependencies. The four
edited source/header files contain zero Windows, DX12, DXGI or WRL includes.
Linux compilation/linking and all requested CPU executables complete. Both
changed translation units also pass this final syntax check with empty output:

```sh
g++ -std=c++23 -D__EMSCRIPTEN__ \
  --param=ggc-min-expand=10 --param=ggc-min-heapsize=32768 \
  -Inative/src -I/tmp/frame-scene-perf/meshoptimizer/src \
  -fsyntax-only native/src/scene/scene_store.cpp native/src/io/hash_codec.cpp
```

The new source-alias helper links SceneStore to the portable HASH codec; the
native application, CPU test and `native/wasm` source lists already include both
translation units. This is source/conditional-branch verification, not a claim
that an actual Emscripten WASM binary, Windows executable or GPU renderer was
rebuilt or run here.

## Boundaries that prevent a completely green requested result

| Remaining issue | Owning code outside the allowed edits | Evidence / consequence |
| --- | --- | --- |
| Full mesh callback RAM accounting | `native/src/editor/frame_ai_tools.cpp`, `commitMeshUndo` | Captures complete before/after `CanonicalMesh` objects but declares only positions and indices. Normals, UVs and auxiliary arrays remain unreported. SceneStore cannot portably inspect those captures. |
| Other opaque callback estimates | `native/src/scene/animation.cpp` | Per-track constants do not describe arbitrary key/rest/deformation buffers. Exact global history RAM needs corrected producers or a typed ownership/accounting interface. |
| CAD incident/full equality | `native/src/geometry/spline_patch.cpp`, `evaluateSplinePatchIncidentCells` | W3E calls this free function directly. The partial adaptive dependency closure misses 160 changed cells; SceneStore already uses full rebuild and does not own this direct call. |
| Unite manifold quality | `native/src/geometry/mesh_unite.cpp`, `computeMeshUnite` | The existing W3E closed-genus-zero check still observes degenerate/nonmanifold output. |
| Web legacy ShareURL routing and Web packed limit | `index.html` | Native codec fixes cannot change the Web `#hash=` startup/open route or its acceptance of a packed payload one byte above 16 MiB. |
| HTML player resources/title | `native/src/io/extra_io.cpp` and exporter dispatch | W4A HTML packaging still leaves external resources/plugin catalogues and a generic exported scene name. The ShareURL subgroup is separate. |
| Native public API units/spelling | `native/src/editor/frame_ai_tools.cpp`, `native/src/editor/command_bus.cpp` | `transform.set` absolute size, `physics.configure` ground height and `scene.inspect` shading spelling are outside codec ownership. |
| Embedded camera environment rendering | Native application/material-system host loader | Clipboard/HASH now retains image bytes and path identity; the runtime environment loader still opens filesystem paths rather than resolving embedded SceneStore assets. |

No test is weakened, removed, marked expected-failure or counted as passed to
hide these boundaries. Direct geometry functions are not intercepted by test
hooks or replacement definitions.

## Reproduction environment

Linux, GCC 14.2.0, C++23, Node v24.22.3, Python 3.12.16; Release `-O2 -DNDEBUG`.
The W3E suite uses its original single-worker JobSystem, steady clock, warm
samples and allocation probe. CPU checks do not certify DX12/GPU/Windows
execution. Hardware-only core suites are explicitly reported unavailable.

CMake/Ninja were invoked through the existing tools under
`/tmp/frame-fix-io-tools`. An external CMake driver in
`/tmp/frame-scene-perf/driver` adds `native` with `FRAME_CPU_TESTS_ONLY=ON` and
links the extracted tests to `frame_test_core`. Meshoptimizer v1.3 is supplied
from `/tmp/frame-scene-perf/meshoptimizer`. One parallel GCC build exceeded the
shared-host memory allowance; serial compilation with GCC garbage-collection
parameters `ggc-min-expand=10`, `ggc-min-heapsize=32768` succeeded without changing
optimization level or floating-point options.

The JS mirrors under `/tmp/frame-scene-perf/verify-{base,current}` retain the
original test-relative layout and symlink production inputs to their respective
worktrees. `FRAME_NATIVE_CORE_BRIDGE` selects the corresponding Linux bridge.
All original `.mjs` files and binary fixtures remain unchanged.

```sh
/tmp/frame-fix-io-tools/cmake/data/bin/cmake \
  -S /tmp/frame-scene-perf/driver -B /tmp/frame-scene-perf/build-current \
  -G Ninja -DCMAKE_MAKE_PROGRAM=/tmp/frame-fix-io-tools/bin/ninja \
  -DFRAME_REPO=/workspace/scratch/8bd1180373ed/frame \
  -DFRAME_REVISION=258bdf7-plus-fix-scene-perf \
  -DFRAME_MESHOPT_DIR=/tmp/frame-scene-perf/meshoptimizer \
  -DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG'

/tmp/frame-fix-io-tools/cmake/data/bin/cmake \
  --build /tmp/frame-scene-perf/build-current -j1 \
  --target test_perf_memory_stress test_cad_invariants_matrix \
  test_scene_workflows test_gizmo_selection frame_core_tests frame_core_bridge \
  test_scene_perf_extra test_scene_history_extra test_hash_fidelity test_morph_aliases

python3 /tmp/frame-scene-perf/run_verification.py current
```

The runner records exit status, duration, command, stdout/stderr and JS JSON
reports under `/tmp/frame-scene-perf/results-current`; before outputs are under
`results-base`. This temporary evidence is not part of the commit.

The four original standalone C++ test targets are defined in the external driver
as follows; `frame_core_tests` and `frame_core_bridge` are supplied by the native
CPU subdirectory itself. The additional focused sources stay in `/tmp` and are
linked in the same way.

```cmake
cmake_minimum_required(VERSION 3.28)
project(FrameScenePerfVerification LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(FRAME_CPU_TESTS_ONLY ON CACHE BOOL "" FORCE)
add_subdirectory("${FRAME_REPO}/native" frame)
add_executable(test_perf_memory_stress
  /tmp/frame-scene-perf/w3e/native/tests/pro/test_perf_memory_stress.cpp)
add_executable(test_cad_invariants_matrix
  /tmp/frame-scene-perf/w3g/native/tests/pro/test_cad_invariants_matrix.cpp)
add_executable(test_scene_workflows
  "${FRAME_REPO}/native/tests/pro/test_scene_workflows.cpp")
add_executable(test_gizmo_selection
  "${FRAME_REPO}/native/tests/pro/test_gizmo_selection.cpp")
foreach(test IN ITEMS test_perf_memory_stress test_cad_invariants_matrix
                      test_scene_workflows test_gizmo_selection)
  target_link_libraries(${test} PRIVATE frame_test_core)
endforeach()
target_compile_definitions(test_perf_memory_stress PRIVATE
  "W3E_SOURCE_REVISION=\"${FRAME_REVISION}\"")
```

Equivalent direct final invocations, after the temporary test layout is prepared:

```sh
/tmp/frame-scene-perf/build-current/test_perf_memory_stress
/tmp/frame-scene-perf/build-current/test_cad_invariants_matrix --block=4
/tmp/frame-scene-perf/build-current/test_scene_workflows
/tmp/frame-scene-perf/build-current/test_gizmo_selection
/tmp/frame-scene-perf/build-current/frame_core_tests \
  --repo-root=/tmp/frame-scene-perf/verify-current
node /tmp/frame-scene-perf/verify-current/tests/pro-w3f-golden-scenes.mjs \
  --binary=/tmp/frame-scene-perf/build-current/frame_core_bridge \
  --report=/tmp/frame-scene-perf/results-current/golden.json
node /tmp/frame-scene-perf/verify-current/tests/pro-w3b-web-native-wasm-parity.mjs \
  --binary=/tmp/frame-scene-perf/build-current/frame_core_bridge --section=hash \
  --json=/tmp/frame-scene-perf/results-current/hash-parity.json
FRAME_NATIVE_CORE_BRIDGE=/tmp/frame-scene-perf/build-current/frame_core_bridge \
  node /tmp/frame-scene-perf/verify-current/tests/pro-w4a-html-player-share.mjs \
  --section=matrix --report=/tmp/frame-scene-perf/results-current/share-matrix.json
# Repeat the last invocation with --section=invalid and --section=limits.
```

## Final evidence fingerprints

| Input / executable | SHA-256 |
| --- | --- |
| W3E original test | `a69abd2929625cff0bc8b7b63731940ba04d80104612634d432c8d4fdb4d60cd` |
| W3F original validator | `d404d682695473e8d3953fa732573c6bc0bb1fad5814a98b8d017092fe835345` |
| W3F original generator | `ba0ef75169fd038c8facf57780f97534ac1a82d5b569b350504d025885eb919e` |
| W3G original test | `4c8756ebdb538401993f5962aa0cafe0a399467c6382236ee8d244efa3914f30` |
| W3B original validator | `1240501328c71e6f5d35f60cd80816b3e24ab3a2b96597b3005c27ca79b64dbd` |
| W4A original validator | `ffd340435b4e49d55ad03a06c84c14663d30c95a62fe7ea110d1e3d9fd70a87c` |
| Unchanged `index.html` | `a64ae7ee26638a829e1db45a9f81a12c66bae3d91239f98732f1bdf72dc08b6c` |
| Final Linux CPU bridge | `2b04048dd6b420e60a5e54a519d814fdf8a86896fa0dd37540b7a8b1d8bdc350` |
| Final `scene_store.hpp` | `c267239b5b4b42c299934dd3b568b7689771b5febae725ce72958c571713bf88` |
| Final `scene_store.cpp` | `fde18cbb3e4913298515fe6f547afab8d420998b5d58a323a169b4cca9a02784` |
| Final `hash_codec.hpp` | `3bbb9caad431d259ad1f318670ab55080776ab3743ec059c949822bd897b4a18` |
| Final `hash_codec.cpp` | `ff0e3cb20dacc931e4efc0c8ed2cb353ccaab306d0b7a0c516c3b9d43eb041cc` |

| Original golden fixture | SHA-256 |
| --- | --- |
| `pro-cad-assembly.hash` | `961ec71c6fa98bb49fa2c4651fac3f06dc832d8a9a587c0a327dfa18580eec35` |
| `pro-spline-industrial.hash` | `34205c3dd8e0483101c63c50f4d9df85abefb08a802446a73631a8f1e9d9afbf` |
| `pro-materials-lighting.hash` | `23e38ffd29f49cf46e4da24029942fb7910879e91b4359afe128fe461a1f37cc` |
| `pro-animation-physics.hash` | `b63cc1b6b9ea7fad8b3109921865b0de92df1eca6d5179949e8ba2e6c38ad809` |
| `pro-large-scale-10km.hash` | `c3d0a57442435cb2c3703d31a841000633068e67b9bf6b2169d47a189fa8360c` |
| `pro-organic-landscape.hash` | `9486d70019a710a1fd9434b2bbfca55982719152e30ed3a7640ad34f07362687` |
