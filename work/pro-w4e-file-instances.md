# W4E — File instances and multi-file projects

## Result

The standalone C++23 suite was built against the actual portable `frame_test_core` and executed on Linux. **39 cases completed: 21 PASS, 18 FAIL; 1,729 assertions, 40 failed assertions, zero aborted cases.** The failures reproduce **nine distinct defects: seven P1 and two P2**. No P0 crash, hang, or uncontrolled recursion was observed in the exercised cases.

The suite deliberately returns **exit code 1** for these unresolved production defects. There are no expected-failure allowances, skipped assertions, production substitutes, or switches that turn failures into success. Production code and CMake configuration are unchanged.

Only these repository files belong to this change:

- `native/tests/pro/test_file_instances_projects.cpp`
- `work/pro-w4e-file-instances.md`

### Tested identity and environment

| Item | Value |
| --- | --- |
| Date | 2026-12-05 |
| Base | `origin/main`, `ed03e2d2db7b74a536278f225ab3791ff839c13f` |
| Branch | `pro/w4e` |
| Platform | Linux x86_64; CPU only |
| Compiler | GCC / g++ 14.2.0; C++23 |
| CMake | 4.5.1 |
| Core configuration | `FRAME_CPU_TESTS_ONLY=ON`, Release, target `frame_test_core` |
| Dependency | Unmodified meshoptimizer v1.3, `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` |
| Test compile | `-O2 -g -DNDEBUG -Wall -Wextra -Wpedantic -ffp-contract=off` |
| Test-source SHA-256 | `c0a7fdfac853fb322f150cdc24180683acdee6060ce8440ba7a9c04c449daa63` |
| Full-suite elapsed time | 90 ms, excluding compilation; tiny deterministic fixtures, not a performance qualification |

Source identities for reproducible attribution:

| Production source | SHA-256 |
| --- | --- |
| `native/src/io/file_instance.hpp` | `45edaee78b0960fd84d610e49212e1797a1cb6d8a0270074f24757bbac4565f2` |
| `native/src/io/file_instance.cpp` | `42400debfe44f29719047af77049f890931ae54b604412b7a88624e4ae5c4a1e` |
| `native/src/scene/scene_store.cpp` | `12f1ef196a5f50192a9b3d1c837e95ec8e9c005ff7f95ab4affdf11b79857c27` |
| `native/src/io/hash_codec.cpp` | `a6955e99b3c80d846ad4a67a89ebc13e059735efda4f72da8160bf16d40ec1d3` |

## Reproduce without modifying repository build files

Run from the repository root. The temporary directory contains the dependency checkout, core build, and executable; the shell trap removes it even when the suite returns 1. The qualification run used an isolated clone of the same verified meshoptimizer tag already available locally; the following uses its upstream URL.

```bash
set -eu
task_tmp="$(mktemp -d /tmp/frame-pro-w4e.XXXXXX)"
trap 'rm -rf -- "$task_tmp"' EXIT

git clone --branch v1.3 --single-branch \
  https://github.com/zeux/meshoptimizer.git "$task_tmp/meshoptimizer"

cmake -S native -B "$task_tmp/build" \
  -DFRAME_CPU_TESTS_ONLY=ON \
  -DFRAME_MESHOPT_DIR="$task_tmp/meshoptimizer" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build "$task_tmp/build" --target frame_test_core -j2

g++ -std=c++23 -O2 -g -DNDEBUG -DFRAME_TEST_CPU_ONLY=1 \
  -Wall -Wextra -Wpedantic -ffp-contract=off \
  -I native/src -I "$task_tmp/meshoptimizer/src" \
  native/tests/pro/test_file_instances_projects.cpp \
  "$task_tmp/build/tests/libframe_test_core.a" \
  "$task_tmp/build/tests/meshoptimizer/libmeshoptimizer.a" \
  -pthread -o "$task_tmp/test_file_instances_projects"

"$task_tmp/test_file_instances_projects"
```

The new translation unit compiled without warnings. The unmodified production core compiled successfully with existing warnings; this report does not claim a warning-free core.

To select individual families with a substring, replace the final execution command in the build script with one of these commands. The script's exit trap removes the executable when that invocation ends.

```bash
"$task_tmp/test_file_instances_projects" --list
"$task_tmp/test_file_instances_projects" --case=cycles/
"$task_tmp/test_file_instances_projects" --case=hot-reload/hash
"$task_tmp/test_file_instances_projects" --case=hash/group-cloner-symmetry-roundtrip
"$task_tmp/test_file_instances_projects" --case=bounds/same-radius-obj
```

Exit codes: `0` all selected cases pass; `1` assertion/process/cleanup failure; `2` invalid arguments, no matching case, or runner setup failure. `--timeout-ms=N` accepts `1..60000`; the default is 10,000 ms per case on Unix.

## Coverage and observed outcomes

| Cases | Count | Result | What is checked |
| --- | ---: | --- | --- |
| `paths/*` | 5 | PASS | Relative/absolute paths, nested folders, `.`/`..`, spaces, UTF-8/Cyrillic names, canonical aliases sharing one mesh, no-op allocation stability |
| `nested/world-materials-visibility`, `nested/acyclic-diamond` | 2 | PASS | `Root -> SubA -> SubB`, containing-file-relative resolution, noncommuting affine/shear/reflection composition, two face materials, explicit visibility/enabled state, shared leaf without a false cycle |
| `cycles/length-1`, `length-2`, `length-3` | 3 | PASS | `A -> A`, `A -> B -> A`, `A -> B -> C -> A`; canonical path spelling, diagnostic on the public problem node, no partial mesh publication, healthy sibling, repeated attempts, repair |
| `recovery/{hash,glb,obj,stl}` | 4 | PASS | Cold missing/corrupt files, error diagnostics, independent sibling, hot deletion/corruption retaining last-good geometry, restoration of identical bytes, unchanged authoring/history |
| `hot-reload/{hash,glb,obj,stl}` | 4 | PASS | Geometry/topology change, supported face materials, unchanged mtime, version/revision, in-place cache replacement, exact local matrix/pivot/name/parent/link/selection, live Undo and Redo |
| `bounds/same-radius-{hash,glb,obj,stl}` | 4 | FAIL | Complete entity bounding sphere follows translated replacement geometry |
| `nested/hot-reload`, `nested/forced-reload` | 2 | FAIL | Deep dependency changes invalidate the root link, with cold-manager controls |
| `cache/force-unchanged`, `cache/mtime-only` | 2 | FAIL / PASS | Public force-reload contract; timestamp-only edits remain content no-ops |
| `dependencies/obj-mtl` | 1 | FAIL | MTL-only changes refresh a linked OBJ, with identical OBJ bytes and a cold-load control |
| `materials/*` | 5 | FAIL | Fifteen independently changed non-key material fields, distinct same-label materials, effective Group/Cloner/Symmetry base material |
| `visibility/all-hidden-source`, `visibility/hidden-group-descendants` | 2 | FAIL | Empty visible source stays empty; hidden ancestor suppresses links before and after HASH round-trip |
| `textures/hot-reload` | 1 | FAIL | Changed texture binding resolves to replacement encoded bytes |
| `hash/runtime-texture-isolation` | 1 | FAIL | Saved links exclude source-only textures as well as runtime geometry/materials |
| `hash/group-cloner-symmetry-roundtrip` | 1 | PASS | Nine authored entities, relative and absolute aliases, three Cloner copies, two-axis Symmetry, full raw/compressed HASH v1 round-trips and fresh source resolution |
| `projects/watch-and-dirty-state` | 1 | PASS | Saved cursor, immediate wait, addressed linked events, clean-root acknowledgement, preserved dirty local draft, root-file conflict without implicit replacement |
| `diagnostics/failure-status` | 1 | FAIL | Optional aggregate status retains a failed-load diagnostic |

The full run emitted:

```json
{"cases":39,"passed":21,"failed":18,"assertions":1729,"assertionFailures":40,"aborted":0,"cleanup":true,"elapsedMs":90}
```

### Oracle and history details

Fixture coordinates are authored directly. Expected world coordinates use a separate column-major matrix multiplication implementation and point transform, not `SceneStore`'s evaluated frames or `Mat4d::mulAffine`. Triangle multisets are compared at 10 micrometre resolution, using small dyadic fixture coordinates. The tests validate triangle/index/material references before reading them.

Face materials are resolved from the actual evaluated triangle: a nonzero `triMaterialIds` slot indexes the one-based `materialPalette`; otherwise the occurrence base material applies. Global material indices are not compared across source imports. HASH compares all twenty numeric parameters; GLB/OBJ compare the exported HSL, roughness, metallic, and transparency fields with a small conversion tolerance. STL is explicitly geometry-only.

Every hot-reload case creates real transform, pivot, and name history entries, undoes the name to leave a nonempty Redo branch, reloads the file, and checks history depth and byte accounting. It then executes name Redo/Undo, pivot Undo, placement Undo, and placement/pivot Redo. The current disk geometry must survive every history operation; name, parent, pivot, selection, and full affine placement must stay coherent.

Group/Cloner/Symmetry round-trip expectations separately encode Cloner cancellation of the source frame about its pivot and Symmetry reflection of the authored source placement. Both compressed and uncompressed HASH roots retain stable GUIDs, links, parentage, matrices, pivots, visibility, and generator settings, omit cached external meshes/materials, and reproduce the expected occurrences using a fresh manager. Repeat saves do not accumulate runtime records in this untextured fixture.

## Confirmed defects

### W4E-001 — P1: dependency-only changes leave linked content stale

**Reproduce:** `--case=nested/hot-reload` and `--case=dependencies/obj-mtl`.

After loading `Root -> A.hash -> B.hash`, changing only B leaves the root's old two-triangle mesh rather than the replacement three-triangle mesh. Editing only an OBJ's MTL similarly leaves the old appearance. Both replacements load correctly through fresh managers, so the failing condition is cache invalidation rather than malformed fixtures.

`syncExternalInstances` signs only the directly referenced path and has no transitive dependency/resource signature in its cache admission decision. See [file_instance.cpp](../native/src/io/file_instance.cpp#L598). A fix needs dependency-aware invalidation, including companion resources; rewriting an unchanged containing file should not be required.

### W4E-002 — P1: forceReload does not force a reload

**Reproduce:** `--case=cache/force-unchanged` and `--case=nested/forced-reload`.

The public [header contract](../native/src/io/file_instance.hpp#L34) promises reloading unchanged files when forced. The implementation uses `(forceReload && sigChanged)` alongside `sigChanged`, making the force argument ineffective. An unchanged direct file is not reloaded, and force cannot recover the stale nested dependency. See [file_instance.cpp](../native/src/io/file_instance.cpp#L604).

The test also requires forced loading of identical content to leave `outChangedParts` empty, as documented; a fix must preserve that distinction between rebuilding geometry and reporting changed file versions.

### W4E-003 — P1: same-radius replacement retains a stale entity sphere centre

**Reproduce:** `--case=bounds/`.

All four tested formats reproduce this. Translating the source by +8 m changes the cached mesh sphere's X centre from **0.5 to 8.5**, while the instance's `localSpheres` centre remains **0.5**. The radius is unchanged and the actual triangle geometry updates correctly.

The publication guard compares only mesh index and radius before calling `setMeshIndex`; centre-only changes are ignored. See [file_instance.cpp](../native/src/io/file_instance.cpp#L653). This leaves scene bounds inconsistent with geometry; erroneous culling/picking is a potential downstream consequence, not a GPU observation from this CPU run.

### W4E-004 — P1: incomplete material deduplication loses distinct appearance and updates

**Reproduce:** `--case=materials/fifteen-property-reloads`, `--case=materials/distinct-same-label`, and `--case=textures/hot-reload`.

All fifteen numeric properties outside name/HSL/roughness/metal remain stale when changed independently: emission, transparency, normal strength, opacity/roughness/metal/AO channels, alpha mode/cutoff, AO strength, height bump, normal-Y convention, IOR, SSS, and SSS radius. Examples: transparency stays **0 instead of 35**, IOR **1.5 instead of 1.9**, and normal-Y **+1 instead of -1**.

Two distinct same-label materials with identical compared fields but different transparency/IOR collapse during initial loading. A changed texture GUID and encoded BMP payload is imported but the rendered face still binds the previous texture.

The matching predicate ignores these fields and map bindings, then reuses the old runtime material. See [file_instance.cpp](../native/src/io/file_instance.cpp#L118). Matching/reuse must respect the complete effective appearance rather than these six fields alone.

### W4E-005 — P1: baking external occurrences discards effective base materials

**Reproduce:** `--case=materials/inherited-group`, `--case=materials/cloner-source`, `--case=materials/symmetry-source`.

The source-scene controls have the correct material. After loading through a FileInstance, geometry remains correct but the Group-inherited material or the generator source's material disappears from the evaluated face binding.

The resolver reads the raw material of `o.ownerId`, instead of the occurrence's resolved `o.materialId`. A generator owner can differ from its material-bearing source. See [file_instance.cpp](../native/src/io/file_instance.cpp#L157).

### W4E-006 — P1: hidden Group ancestors do not suppress FileInstance descendants

**Reproduce:** `--case=visibility/hidden-group-descendants`.

Hiding the parent Group leaves its linked child's two triangles visible. The same incorrect result survives root HASH round-trip and fresh synchronization. The child's own authored visibility remains enabled, as it should; ancestor visibility must suppress the effective occurrence without rewriting that bit.

`SceneStore::isSlotVisibleEffective` checks only the entity's own visibility and returns immediately when not isolated. It does not check hidden ancestors. See [scene_store.cpp](../native/src/scene/scene_store.cpp#L957). This is a shared scene visibility defect exposed by the file-project workflow.

### W4E-007 — P1: an all-hidden external source is made visible by fallback

**Reproduce:** `--case=visibility/all-hidden-source`.

This fixture explicitly hides the mesh itself as well as its Group, independently of W4E-006. The source correctly produces zero occurrences. Loading the file nevertheless emits its hidden mesh.

When visible occurrence collection produces no sources, the loader falls back to every stored mesh at identity. A valid empty visible result is consequently turned into visible geometry. See [file_instance.cpp](../native/src/io/file_instance.cpp#L164).

### W4E-008 — P2: source-only texture assets leak into root HASH

**Reproduce:** `--case=hash/runtime-texture-isolation`.

A root containing just one textured FileInstance correctly saves a link without cached mesh data or external material records, but embeds the source's texture asset. This defeats the saved-link resource isolation contract and can inflate project files.

The exporter excludes runtime materials but serializes every texture asset unconditionally. See [hash_codec.cpp](../native/src/io/hash_codec.cpp#L2924) and [runtime material filtering](../native/src/io/hash_codec.cpp#L2970). The fixture's root has no authored texture that could justify the extra asset.

### W4E-009 — P2: failed-load status is overwritten with “No external file changes”

**Reproduce:** `--case=diagnostics/failure-status`.

Decoding a corrupt HASH sets an informative `entityError`, but `outStatus` ends as **`No external file changes`**. The failure text is assigned and then overwritten by the final no-change branch. See [file_instance.cpp](../native/src/io/file_instance.cpp#L642) and [the final status branch](../native/src/io/file_instance.cpp#L671).

The entity-level diagnostics and recovery tests pass; this defect concerns the separate aggregate status string, not absence of `entityError`.

## Runner validation, cleanup, and qualification limits

Each Unix case runs in a child created before its `JobSystem`. The parent imposes a timeout, kills/reaps a hung child, receives only a small result record, and owns cleanup. Child core dumps are disabled so a crash cannot leave a core file in the repository. Fixtures use unique directories under the system temporary directory (`/tmp` in this run), with no fixed shared names or filesystem-mtime sleeps.

The normal run completed all 39 cases with `aborted:0` and `cleanup:true`. A separate deliberate `--case=materials/fifteen-property-reloads --timeout-ms=1` run exercised the timeout path: exit 1, `aborted:1`, `cleanup:true`. `--list` returned all 39 cases and exit 0. An unmatched case filter returned exit 2 instead of silently passing. The timeout check is runner validation and is not included in the 39-case product result. Temporary builds, dependency checkout, binary, logs, and fixture directories were removed after recording the results.

The project-state case reproduces the linked-refresh and acknowledgement portion of production `scene.file.sync`: record whether a local draft exists, sync, acknowledge linked changes, and refresh the saved revision only when the root was previously clean. This portion preserves both clean roots and dirty drafts. Calling raw `syncExternalInstances` alone changes revision counters; that observation is not reported as a user-visible defect because the production caller explicitly compensates. Full command dispatch and its subsequent root save are outside this test. See [frame_ai_tools.cpp](../native/src/editor/frame_ai_tools.cpp#L2769).

Limits of this qualification:

- Linux CPU behavior is verified. Windows path encoding, DX12/DXR rendering, UI red-error styling, visual picking/culling, and GPU resource lifetime were not run.
- The non-Unix fallback runs in process and requires an external timeout. Linux process isolation and cleanup are the tested implementation.
- The face oracle verifies triangle membership and placement, not winding or normals: it sorts the three corner coordinates. An unassigned expected material permits an importer-provided default.
- Fixtures are compact. No assertion here qualifies multi-gigabyte files, dependency depth beyond the specified chains, filesystem polling latency under contention, or exhaustive coverage of every importer.
- Nested Windows UTF-8 remains a specific follow-up: the combined loader uses `std::filesystem::path(std::string)` for nested references, whereas top-level paths use `pathFromUtf8`. Linux success must not be presented as Windows Cyrillic qualification.
- No production fix is included. The strict failing cases remain available as acceptance criteria for subsequent fixes.
