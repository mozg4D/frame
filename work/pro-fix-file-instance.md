# File instances: dependency refresh and appearance preservation

## Scope and result

Branch: `pro/fix-file-instance`, based on `origin/main` at
`258bdf796db74f36435e2bad33ae18a847b524d0`.

This change is restricted to `native/src/io/file_instance.hpp`,
`native/src/io/file_instance.cpp`, and this report. The W4E acceptance suite is
extracted unchanged from `origin/pro/w4e` into `/tmp`; no test, build configuration,
WASM binary, or other production file is included in the commit.

The implementation fixes **six P1 defects and one P2 defect** within the permitted
resolver. The unchanged W4E acceptance suite improves from **21/39 to 37/39 PASS**.
The complete `frame_core_tests` CPU run passes **24 suites, 1,978,455 assertions,
zero failures**. W4E-006 and W4E-008 require changes to `scene_store.cpp` and
`hash_codec.cpp`, respectively, and remain explicitly open below. There are no
expected-failure allowances: the two unresolved W4E cases still return exit 1.

## Defect disposition

| W4E ID | Severity | Disposition | Implementation / remaining owner |
| --- | --- | --- | --- |
| 001 | P1 | Fixed | Cache the accepted transitive dependency graph; compare nested file and companion content, including OBJ MTL and supported path-backed textures. |
| 002 | P1 | Fixed | `forceReload` rebuilds each canonical source once per sync, while identical content preserves its version/revision and emits no changed-part record. |
| 003 | P1 | Fixed | Refresh the complete sphere and invalidate every alias on publication, even when radius and mesh index are unchanged. |
| 004 | P1 | Fixed | Compare all 20 numeric material parameters and all eight remapped texture slots; isolate external texture GUIDs from authored assets. |
| 005 | P1 | Fixed | Bake the evaluated occurrence's resolved `materialId`, preserving inherited Group and generator-source appearance. |
| 006 | P1 | Open: outside scope | Effective ancestor visibility is owned by `SceneStore::isSlotVisibleEffective` in `scene_store.cpp`. |
| 007 | P1 | Fixed | A valid source with no visible surfaces publishes an empty mesh successfully; hidden stored meshes are never substituted. |
| 008 | P2 | Open: outside scope | `hash::exportSceneToHash` in `hash_codec.cpp` serializes every texture asset, including source-only runtime textures. |
| 009 | P2 | Fixed | Preserve aggregate failure diagnostics, including a failed link beside a successfully reloaded sibling. |

## Implementation decisions

### Paths, dependencies, cycles, and recovery

Resolved paths use the existing portable UTF-8 conversion helpers. This includes
nested `externalFile` references and relative texture paths. Nested references
continue to resolve from their containing file, while canonical aliases share one
cache entry. Cycle detection uses the current recursion chain rather than the
global dependency set, preserving valid diamond graphs.

Each accepted cache entry records its direct file, transitive linked files, and
consumed companion resources. An unchanged containing HASH or OBJ no longer hides
a changed dependency. The resource discovery pass follows the existing OBJ
`mtllib` filename convention and the current glTF loader's first-buffer URI
support. It does not add unsupported MTL texture-map or glTF external-image
import features.

Content signatures use streaming reads with a fixed 8 KiB buffer, including files
above the previous 32 MiB metadata-only threshold. This detects replacements that
preserve both size and mtime. A sync/poll memoizes repeated dependency observations;
aliases do not cause repeated loads or duplicate changed-mesh entries. Full
content verification necessarily reads the bytes and is not a constant-time
metadata operation; large-project polling latency is not qualified by these small
fixtures.

A failed replacement preserves the accepted dependency graph and cached geometry.
It exposes `entityError` on each public alias and retains the aggregate diagnostic.
Restoring identical original bytes clears the error without an unnecessary
publication. Dependencies are checked again after preparation so a changed file
during loading cannot be recorded as the accepted version.

### Appearance and publication

Recursive resolution and mesh preparation use temporary scenes. Live materials
and textures are imported only after successful preparation and dependency
validation. An external texture GUID never overwrites a different authored or
linked asset: equal payloads can be reused, while different payloads get a fresh
destination identity. Path-backed image bytes are captured for the accepted
version, including replacements with unchanged timestamps.

Materials are compared after texture remapping, using the complete parameter
array, all map indices/GUIDs, name, and runtime scope. The same comparison is used
when localizing a link into authored content. Deduplication occurs before
`connectMeshes` allocates its face-material palette, preserving the previous
behavior for many equivalent material records.

Hot reload replaces the cached mesh in place and updates each alias's binding and
full local sphere. It does not overwrite local affine transforms, pivot, name,
parent, selection, material override, link identity, or Undo/Redo records.
Forced identical reloads rebuild geometry but do not advance content revisions.

### Project watcher

Linked-part watcher versions include accepted dependency graphs. The first graph
discovery reconciles a watcher installed before initial sync without inventing a
disk-change event. Acknowledgement uses the successfully accepted version and
does not acknowledge failed loads or a later disk edit. Existing root-file
conflict and local-draft handling remains with the production caller.

## Required follow-up outside the allowed files

### W4E-006: `visibility/hidden-group-descendants`

`SceneStore::isSlotVisibleEffective` returns true for an individually visible
entity when isolation is disabled, without checking its ancestors. The test hides
the parent Group **after** successful file synchronization and immediately collects
evaluated occurrences. No resolver call occurs between those operations.

The correction must be in `native/src/scene/scene_store.cpp`: evaluate ancestor
visibility consistently with the existing Isolate semantics. It must preserve the
child's authored visibility bit and restore the occurrence when the Group is
shown again. Changing the child's flags or suppressing its cached mesh in
`file_instance.cpp` would violate that contract and would not cover immediate
post-sync changes.

### W4E-008: `hash/runtime-texture-isolation`

`hash::exportSceneToHash` unconditionally serializes `scene.textureAssets()`;
runtime-material filtering occurs separately. The external appearance needs a
valid live texture asset, so deleting its data in the resolver would break the
rendered material and texture-reload contract.

The correction must be in `native/src/io/hash_codec.cpp`: persist assets reachable
from authored materials, environment, and other legitimate authored references,
while excluding textures used only by runtime external content. Shared assets
that also serve authored content must remain. The resolver cannot express this
export policy through the current `TextureAssetRecord`/export API.

## Verification

### Measured results

| Check | Result | Assertions | Exit |
| --- | --- | ---: | ---: |
| Original resolver + unchanged W4E suite | 21 PASS / 18 FAIL; 40 failed assertions | 1,729 | 1 |
| Fixed resolver + unchanged W4E suite | **37 PASS / 2 FAIL; 3 failed assertions** | **1,733** | **1** |
| Full `frame_core_tests` | **24 suites PASS; 0 failed assertions** | **1,978,455** | **0** |
| Temporary focused follow-up suite | 8 PASS / 1 FAIL; 2 failed assertions, both pre-existing exporter byte-stability checks described below | 558 | 1 |
| Original resolver + the follow-up first-sync case | Same 2 exporter byte-stability failures | 36 | 1 |
| Independent raw-HASH diagnostic | Exact one-record difference confirmed; watcher/authoring state unchanged | 46 | 0 |
| `__EMSCRIPTEN__` macro-path syntax check | PASS, using host GCC; no Emscripten link claimed | — | 0 |
| `git diff --check` | PASS | — | 0 |

The final W4E run completed in 121 ms, with no aborted cases and successful
fixture cleanup. Its only failures are the two ancestor-visibility assertions
at test lines 736/743 and the runtime-texture-export assertion at line 795:

```json
{"cases":39,"passed":37,"failed":2,"assertions":1733,"assertionFailures":3,"aborted":0,"cleanup":true,"elapsedMs":121}
```

The core runner explicitly reports 11 Windows/GPU checks as unavailable or
excluded. They are not counted as hardware passes. No CPU suite was blocked.
The elapsed times above describe tiny acceptance fixtures, not a performance
qualification.

The original resolver baseline was also executed in this session, not merely
copied from the W4E report: its original header and implementation were extracted
to `/tmp`, compiled together, and linked as an explicit object before the current
core archive. The baseline test included the original header first, avoiding an
ABI/layout mismatch with the changed cache structure. The other core sources are
unchanged. Its result exactly reproduced the W4E report's 21/39 and 40 failed
assertions.

### Focused checks and the additional exporter finding

The temporary follow-up suite exercises forced canonical aliases; nested file
deletion and restoration of identical bytes; same-size/same-mtime dependency
versions; same-GUID texture-content changes; collisions with root-authored texture
GUIDs; transitive watcher events; watcher installation before first sync; material
deduplication before Connect's palette limit; and relative UTF-8 path-backed image
replacement without modifying the containing HASH.

All new resolver behavior in these checks passes. The first-sync case also asks
for **byte-identical HASH before and after the first runtime publication**, and
that stronger exporter assertion fails for both the original and fixed resolver.
For both `opened` and `saved` watcher setup, the independent diagnostic measured:

| Observation | Before / after initial sync |
| --- | --- |
| Local dirty / external root dirty | `false` / `false`, unchanged |
| Watch cursor | `1 -> 1` |
| Serialized HASH size | `433 -> 406` bytes |
| Raw record count | `8 -> 7` |
| Raw record changes | One removed `address(owner, K::type)` record, `Bytes`, payload `{0}`; no added or modified records |
| SPL1 Instance authoring | Byte-identical |
| Decoded coarse object type | `0 -> 1` |

This is a separate pre-existing issue in `hash::exportSceneToHash`, at its
`hasMesh` / `objType` calculation: runtime mesh availability changes the coarse
type record, even though the persisted Instance authoring is unchanged. Fixing
byte stability also requires `native/src/io/hash_codec.cpp`, outside this task's
allowed files. The temporary test has not been weakened or marked as an expected
failure.

### Environment and reproduction

Linux x86_64; GCC 14.2.0; C++23; CMake 4.5.1; unmodified meshoptimizer v1.3 at
`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`. The build uses the real portable
`frame_test_core`, with `FRAME_CPU_TESTS_ONLY=ON`, Release, and
`-ffp-contract=off`.

Compilation initially ran out of shared environment memory. The successful build
used one compiler process and `-O1` for the large `hash_codec.cpp`,
`frame_ai_tools.cpp`, and `main_tests.cpp` translation units. Other production
units, including the changed `file_instance.cpp`, used the normal Release `-O3`.
These are temporary generated-build command overrides; no CMake or production
source was modified to obtain the build. Existing warnings remain, including the
unchanged `HistoryEntityDeleteOp::detachedChildren` initializer warning. This is
not a warning-free build claim.

From the repository root, an ordinary build on a machine with sufficient memory
can reproduce the requested acceptance runs without adding test files to the
repository:

```bash
task_tmp=/tmp/frame-fix-file-instance
mkdir -p "$task_tmp"
git show origin/pro/w4e:native/tests/pro/test_file_instances_projects.cpp \
  > "$task_tmp/test_file_instances_projects.cpp"
git clone --branch v1.3 --single-branch \
  https://github.com/zeux/meshoptimizer.git "$task_tmp/meshoptimizer"

cmake -S native -B "$task_tmp/build" \
  -DFRAME_CPU_TESTS_ONLY=ON \
  -DFRAME_MESHOPT_DIR="$task_tmp/meshoptimizer" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build "$task_tmp/build" --target frame_core_tests -j1

g++ -std=c++23 -O2 -g -DNDEBUG -DFRAME_TEST_CPU_ONLY=1 \
  -Wall -Wextra -Wpedantic -ffp-contract=off \
  -I native/src -I "$task_tmp/meshoptimizer/src" \
  "$task_tmp/test_file_instances_projects.cpp" \
  "$task_tmp/build/tests/libframe_test_core.a" \
  "$task_tmp/build/tests/meshoptimizer/libmeshoptimizer.a" \
  -pthread -o "$task_tmp/test_file_instances_projects"

"$task_tmp/test_file_instances_projects"  # exit 1: the two documented outside-scope cases
"$task_tmp/build/frame_core_tests"       # exit 0

g++ -std=c++23 -D__EMSCRIPTEN__ -DFRAME_TEST_CPU_ONLY=1 \
  -Wall -Wextra -Wpedantic -Wno-unused-parameter -ffp-contract=off \
  -I native/src -I "$task_tmp/meshoptimizer/src" \
  -fsyntax-only native/src/io/file_instance.cpp
```

Use a fresh temporary directory or reuse the already prepared dependency/build
when running the commands again. The session's temporary directory also contains
the unchanged W4E source, supplemental probes, build logs, and executable outputs;
none are staged or committed.

For the measured memory-constrained build, these exact generated-object commands
replaced the three large `-O3` compilations after CMake configuration, followed by
the ordinary final build/link command above:

```bash
(
  cd "$task_tmp/build"
  task_core_flags='-O1 -DNDEBUG -std=c++23 -Wall -Wextra -Wno-unused-parameter -ffp-contract=off'
  gmake -f tests/CMakeFiles/frame_test_core.dir/build.make \
    tests/CMakeFiles/frame_test_core.dir/__/src/io/hash_codec.cpp.o \
    CXX_FLAGS="$task_core_flags"
  gmake -f tests/CMakeFiles/frame_test_core.dir/build.make \
    tests/CMakeFiles/frame_test_core.dir/__/src/editor/frame_ai_tools.cpp.o \
    CXX_FLAGS="$task_core_flags"
  gmake -f tests/CMakeFiles/frame_core_tests.dir/build.make \
    tests/CMakeFiles/frame_core_tests.dir/__/src/tests/main_tests.cpp.o \
    CXX_FLAGS="$task_core_flags"
)
```

### Source identity

W4E test/report ref: `cee018df658872fae7311e9e3196d87b7595c2ed`
(`origin/pro/w4e` when fetched).

| Source | SHA-256 |
| --- | --- |
| Fixed `file_instance.hpp` | `17d5012b516f514899d15a3ff14e0e06fb26c91c6ad82731500be9125de86bdb` |
| Fixed `file_instance.cpp` | `33a338db449edc11b1b2482981a1ecfcb204ae4793aad055e959d09333b41245` |
| Original `file_instance.hpp` | `45edaee78b0960fd84d610e49212e1797a1cb6d8a0270074f24757bbac4565f2` |
| Original `file_instance.cpp` | `42400debfe44f29719047af77049f890931ae54b604412b7a88624e4ae5c4a1e` |
| Unchanged `scene_store.cpp` | `12f1ef196a5f50192a9b3d1c837e95ec8e9c005ff7f95ab4affdf11b79857c27` |
| Unchanged `hash_codec.cpp` | `a6955e99b3c80d846ad4a67a89ebc13e059735efda4f72da8160bf16d40ec1d3` |
| Unchanged W4E suite in `/tmp` | `c0a7fdfac853fb322f150cdc24180683acdee6060ce8440ba7a9c04c449daa63` |
| Temporary follow-up suite | `a3761a6958ea5acd7b38693b8b6ca8fa82f36468c2c60f18e254b60e78564ecb` |

## Qualification limits

The requested Linux CPU tests exercise data, history, file I/O, and evaluated
occurrences. They do not qualify Windows path behavior, DX12/DXR rendering,
interactive UI latency, or GPU asset retirement. UTF-8 path construction is
portable in the changed code; native Windows Cyrillic behavior is not claimed as
executed evidence.

The existing standalone WASM build omits the desktop file watcher translation
unit (`native/wasm/CMakeLists.txt`). This change keeps the resolver in portable
C++23, introduces no Win32/DX12/platform API dependency, and retains the
`__EMSCRIPTEN__` guard around blocking waits. The checked-in WASM binary and its
export surface are unchanged; a macro-path syntax check is not a fresh Emscripten
WASM build.
