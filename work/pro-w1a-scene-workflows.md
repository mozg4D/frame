# SceneStore functional workflow tests

## Scope and build

Baseline: `32235a449e74bd09ef82fb9ba985c4cacce64327` (`32235a4`).
Only `native/tests/pro/test_scene_workflows.cpp` and this report are changed.
Production sources, existing tests, and CMake configuration are unchanged.

The standalone executable uses the actual portable C++23 CPU library and
meshoptimizer v1.3 (`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`). It has no
Windows, DX12, renderer, or GPU dependency. Assertions remain active with
`NDEBUG`. Contract failures produce exit status 1; none are marked expected,
skipped, or disabled. Invalid arguments and an unmatched filter return 2.

This run uses GCC/gcov 14.2.0 and CMake 4.5.1. The build wrapper was run with
`--coverage`, which selects Debug and instruments the real core. Its build
receipt completed with `PASS`.

```sh
git clone --branch v1.3 --depth 1 https://github.com/zeux/meshoptimizer.git native/third_party/meshoptimizer
python3 native/tests/build_cpu.py --coverage --jobs 3
g++ -std=c++23 -O0 -g --coverage -ffp-contract=off -Wall -Wextra -pthread \
  -I native/src native/tests/pro/test_scene_workflows.cpp \
  native/build/cpu/tests/libframe_test_core.a \
  native/build/cpu/tests/meshoptimizer/libmeshoptimizer.a \
  -o native/build/cpu/test_scene_workflows
native/build/cpu/test_scene_workflows
```

CMake was absent from this sandbox. It was installed under the ignored build
directory with `python3 -m pip install --target native/build/cpu/build-tools
cmake`. The actual wrapper command therefore additionally passed
`--cmake native/build/cpu/build-tools/cmake/data/bin/cmake`. No project build
configuration was edited.

Run a focused reproduction with `--filter=substring`; enumerate case names with
`--list`. Use `--verbose-failures` for every individual diagnostic. By default,
at most 12 failed assertion messages are printed per case, but every assertion
is counted and contributes to the nonzero exit status.

## Verification results

Final run on **2026-12-05** completed every case and every seeded sequence.
The standalone compiler emitted no warnings. The executable returned **1**
because the active contract assertions failed; there were **no aborted cases,
unexpected exceptions, timeouts, or profiling warnings**. Summed case execution
time was approximately **25.3 seconds** in this instrumented Debug build.

| Area | Cases passed | Cases failed | Assertions passed | Assertions failed |
| --- | ---: | ---: | ---: | ---: |
| Hierarchy, transforms, rescale, Isolate | 5 | 4 | 2,914 | 6 |
| Generators, clipboard, constraints, Make Editable | 20 | 10 | 513 | 16 |
| Fifty deterministic history sequences | 0 | 50 | 119,134 | 4,150 |
| Isolated HASH material-tag collision | 0 | 1 | 3 | 2 |
| **Total** | **25** | **65** | **122,564** | **4,174** |

The total is **90 cases and 126,738 assertions**. The runner's final record was:

```json
{"cases":90,"passed_cases":25,"failed_cases":65,"assertions":126738,"passed_assertions":122564,"failed_assertions":4174,"aborted_cases":0}
```

Every general history sequence completes all 21 edits, every Undo/Redo suffix,
its branch checks and all three successful binary HASH decode/import paths.
The sequences' 4,150 failures are exclusively **order mismatches**: 4,000
repeated suffix-state order checks, 100 branch-setup order checks, and 50 HASH
order checks. Their independent exact authored-content and evaluated-world
assertions all pass. Each sequence has 83 order failures. The separate
structured-GUID case exposes two additional decode failures, one per encoding
mode, without preventing any general history sequence from running.

Before running the new executable, these three existing scene-focused CTest
suites passed (3/3, 1.35 seconds total):

- `native.cpu.CoreSceneHistoryGeneratorsAndCommands`
- `native.cpu.FullCoreGeneratorsTagsDocAndFrameAi`
- `native.cpu.CoreCoverageCombinations`

### Measured SceneStore coverage increase

The coverage baseline is the three suites above, **not the entire native test
suite**. Production `.gcda` counters were saved after the baseline and restored
before one full execution of the final standalone test source. Earlier debugging
runs therefore do not contribute to the following delta.

| `native/src/scene/scene_store.cpp` | Three-suite baseline | Baseline plus new suite | Increase |
| --- | ---: | ---: | ---: |
| Executable lines | 1,793 / 3,858 (46.47%) | 2,173 / 3,858 (56.32%) | **380 lines; 9.85 percentage points** |
| Compiler-emitted functions | 119 / 227 (52.42%) | 136 / 227 (59.91%) | **17 functions; 7.49 percentage points** |

Both reports were produced by the existing `native/tests/collect_coverage.py`,
which verified the unchanged core build receipt, source hashes and coverage
notes. The collector emitted no warnings. Function counts include compiler
emissions such as lambdas; execution coverage is not a proof of complete
behavioral coverage or of passing contracts.

Relevant evidence files under `native/build/cpu/` are:

- `build.log` and `build-receipt.json`
- `workflows-baseline.log`
- `workflows-compile.log` (empty: warning-free standalone compile)
- `workflows-final.log` (all 4,174 diagnostics with `--verbose-failures`)
- `workflows-coverage-baseline.json` and `workflows-coverage-final.json`

The final execution used `timeout 300s native/build/cpu/test_scene_workflows
--verbose-failures`; its exit status was 1, not a timeout. No CMake test target
was added because modifying `CMakeLists.txt` is outside the permitted scope.

## Behavioral coverage and comparison rules

The executable has 90 independently named cases: 9 hierarchy cases, 30
generator/clipboard cases, 50 seeded history cases, and one isolated HASH
material-tag collision case. The tests call production APIs and use real
canonical geometry, CPU CAD evaluation, and HASH/STL codecs.

### Hierarchy, affine frames, and selection

- Five nested Groups lead into ParamSolid, ParamSpline, Instance, Symmetry and
  Cloner nodes and a leaf. Every one of the ten ancestor/generator nodes is
  reparented under another transformed hierarchy. Fixtures include rotation,
  nonuniform scaling, shear, reflection, fractional coordinates and a translated
  scene origin.
- Every saved world matrix, including descendants and unrelated nodes, is
  checked with a **finite absolute tolerance of `1e-9`**. Undo/Redo restores the
  parent GUID and each local/pivot Float64 value **bit-for-bit**. Matrices are
  never decomposed into approximate PSR values for comparison.
- A separate reparent case edits both parent chains without evaluating cached
  world matrices first. Cycle, self-parent, invalid-ID and same-parent rejection
  are checked, along with explicit `preserveWorldFrame=false` behavior.
- Group covers nested selections and roots from different parents, world-pivot
  centering, insertion order, one-step history and exact ordered-tree recovery.
  Ungroup covers natural and explicitly reordered siblings and children.
- Rescale applies both `10.0` and `0.1`, checking each descendant against the
  required world-space affine delta. Selected roots scale once about their own
  pivots; empty selection scales roots about world zero. Selected sets, cached
  selected counts and the primary selected handle are checked through both
  operations and their individual Undo/Redo steps. Invalid factors cannot
  mutate the scene or add history.
- Isolate is checked with visible and authored-hidden descendants. Both Undo
  and Redo stacks are already populated; isolation must preserve their depths,
  labels and byte accounting, every authored visibility flag, and all matrices.

### Copies, occurrences, constraints, and Make Editable

- Duplicate preserves a subtree, empty names, exact local/pivot matrices,
  internal Instance references and independent canonical mesh contents.
- Clipboard tests modify original vertices, UVs and material values after
  Paste, and also between Copy and Paste. They cover repeated independent
  pastes, deleting the original parent/subtree, empty operations and history.
  The host mesh-clone callback copies only when production requests it; it does
  not manufacture Copy-time snapshots to hide clipboard defects.
- Symmetry X, Y, Z, XY and XYZ are checked for 2, 2, 2, 4 and 8 occurrences,
  complete affine mappings and determinant parity. A real binary STL export is
  decoded in the test, and the signed volume of **each individual occurrence**
  proves outward winding after reflection. Source-pivot changes must not move
  Symmetry output.
- All four Cloner modes cover exact counts, bitwise matrix repeatability,
  changed seeds, seed Undo/Redo and authored input-family/descendant placement.
  Linear/Surface count-prefix stability, alternating multi-mesh families, and
  Surface vertex/edge/Poisson sampling receive additional cases.
- Instance tests cancel nontrivial source/ancestor placement about a rotated,
  translated pivot. Target tests assert pivot +X alignment, unchanged pivot
  position, unchanged stretch/shear Gram matrix and authored local frame,
  descendant propagation, unaffected siblings, repeated evaluation, disabling,
  a coincident target and a 180-degree aim.
- Make Editable covers ParamSpline and ParamSolid placement, pivot, material
  and history, Instance/Cloner occurrence placement, independent frozen output
  under real source regeneration, and Instance hierarchy/parameter retention.
  Initial buffer sharing is permitted; the frozen-mesh test detects actual
  later content changes, rather than treating equal mesh indices as a defect.

### Fifty deterministic editing sequences

Each `history/seed-000` through `history/seed-049` case has **21 tracked edits**:
six creates; material creation; eight deterministically shuffled operations
(rename, reparent, transform, pivot edit, material assignment, solid parameter
edit, spline parameter edit and material edit); visibility; disable/enable;
sibling reorder; subtree duplicate; and subtree delete. Even-numbered sequences
use Cube/Square, and odd-numbered sequences use Cylinder/Circle.

The xorshift edit seed is
`0x53ce9a17u ^ ((sequence + 1u) * 0x9e3779b9u)`. Seed 000 is `3455706030`.
General fixture GUIDs use `Guid128::fromSeed`; production-created duplicate
GUIDs are resolved and compared by their actual stable identity within each
run. Edit choices, inputs and branch lengths are reproducible from the seed.

Every rollback length **1 through 21** is exercised, checking every intermediate
Undo and Redo state and both stack depths. This executes **23,100 Undo/Redo
operations** across the 50 cases before the additional branch checks. Each
sequence then undoes a seeded number of steps, creates a new edit, rejects
stale Redo, and checks exact branch Undo/Redo recovery.

Each sequence performs three real compressed HASH export/decode/import
round-trips: with explicit sibling order before duplication, after subtree
deletion, and after the branch edit. That gives **150 general round-trips**.
The structured-GUID regression separately tests compressed and uncompressed
export. A codec boundary failure remains an active failed assertion but returns
only from that round-trip helper, allowing independent history checks to run.

The state oracle reads SceneStore independently of both `EntitySnapshot` and
the HASH encoder. It compares entity/parent GUIDs, names, kinds, authored
visible/enabled flags, material references, all local/pivot IEEE Float64 bits,
every ParamSolid/ParamSpline descriptor field, polygon Float32 positions and
indices, authored corner UV semantics, crease angle, projection, per-face
material references, material names/all 20 parameters/map references, and
texture asset identity/content. Hierarchy and material order are asserted
separately, followed by evaluated world matrices at `1e-9`.

Runtime handles, dense slots, revisions, selection/history, derived normals and
bounds, generated surfaces and sampled ParamSpline cages are excluded from
**persisted authoring equality**. These exclusions follow the HASH contract;
they do not hide changes to authored geometry or parameters. Selection behavior
is checked explicitly where required, and freshly imported scenes must have
empty history and selection. HASH unit conversion is `1.0` in both directions
so exact authored Float64 comparisons do not introduce a unit-conversion
round-trip.

## Active contract mismatches

All failures below are ordinary active assertions. Production fixes are
deliberately outside this task. A failing case can contain many passing checks;
repeated ordering failures in 50 sequences are not counted as thousands of
different bugs.

Use the listed substring with
`native/build/cpu/test_scene_workflows --filter=SUBSTRING --verbose-failures`.

| Filter | Expected contract | Observed mismatch and owning path |
| --- | --- | --- |
| `hierarchy/group-` | Group occupies the first selected row and preserves world placement. | Both same-parent and mixed-parent cases produce `[B, D, Grouped parts]` instead of `[Grouped parts, B, D]`. `groupSelected` appends the new Group without placing it at the selected row. Affine placement and Group Undo/Redo restoration pass. |
| `hierarchy/ungroup-` | Undo restores the original Group sibling position and exact ordered hierarchy. | Undo changes `[Left sibling, Middle group, Right sibling]` to `[Left sibling, Right sibling, Middle group]`, with natural and explicit order. `destroyEntity` swap-removes dense slots; `EntitySnapshot`/`restoreEntitySnapshot` do not retain sibling order. Matrices and parentage recover correctly. |
| `clipboard-post-paste` | Under the user-requested independent-paste contract, editing the original material cannot alter pasted appearance. | Paste retains the original material index, and `updateMaterial` changes the pasted appearance. This is a clipboard-ownership mismatch; ordinary edits to a shared Materials-shelf resource intentionally affect all of that resource's users. |
| `clipboard-freezes-copy-time` | Copy freezes source-time geometry and appearance. | Source edits between Copy and Paste appear in the pasted mesh and material. `SceneClipboard::copySelected` captures indices; `paste` clones the current mesh later and retains the material reference. Source-time name and world transform do freeze correctly. |
| `input-world-preservation` | Cloner input families and descendants keep authored world frames when the distributor moves. | Both frames move with the Cloner in Grid, Linear, Radial and Surface modes. `setLocalTransform`/`evaluateHierarchy` apply ordinary parent inheritance without the documented Cloner input-link exception. Explicit detachment still preserves the current world frame and supports exact Undo. |
| `target-plus-x-pivot` | Disabling Target restores the constrained object's authored orientation. | The constrained orientation remains cached. `setEnabled` does not dirty the constrained object's transform, and `evaluateHierarchy` returns early. Alignment, pivot position, full stretch/shear and descendant propagation pass while Target is enabled. |
| `make-editable-paramspline` | Make Editable retains assigned material. | The editable Spline loses its explicit material assignment. The ParamSpline branch of `bakeGeneratorToEntities` copies preview color but omits `materialId`. Cage, placement, pivot and Undo/Redo checks pass. |
| `make-editable-paramsolid` | A baked editable mesh stays frozen under later source edits. | Re-enable the retained source and change cube width from 2 to 7: real CAD reevaluation overwrites the baked mesh. Baking shares the source `meshIndex`; `assignGeneratedMesh` later overwrites that storage without detaching the baked owner. |
| `make-editable-instance-keeps-authoring` | Instance Make Editable preserves independent source hierarchy and parameters. | A source containing two Groups, one Mesh and one ParamSpline becomes only the rendered Mesh. Occurrence baking drops both Groups and the parametric profile. The separate occurrence-placement tests pass. |
| `history/seed-000` | Every Undo/Redo prefix exactly restores sibling order. | Undo of subtree deletion, and subsequent restoration/replay of explicit reordering, change the ordered child lists. Authored content and world frames are checked separately, so these failures do not mask transform/material/geometry restoration. `EntitySnapshot` omits sibling order; reorder history also captures raw handles that can become stale when nodes are recreated. |
| `history/seed-000` | HASH preserves explicit hierarchy order. | The round-trip before duplication loses the reordered Cradle child list. `exportSceneToHash` writes the dense GUID sequence to `K::all` and does not persist the authored sibling ordering. |
| `hash-structured-guid-material-collision` | Distinct valid owner/material GUIDs export to a decodable HASH document. | Two meshes and two materials with GUID low halves 4/9 and 1/12 and a common high half export duplicate material-tag record IDs. Both compressed and uncompressed decode reject with `Duplicate HASH record ID`. |

The immediate Ungroup flatten order also fails an active ordering expectation:
children should replace the Group between its unchanged siblings. Natural
order produces `[Left, Right, A, B, C]` instead of `[Left, A, B, C, Right]`;
custom order produces `[Left, C, A, Right, B]` instead of
`[Left, C, A, B, Right]`. The user explicitly requires exact Undo/Redo hierarchy
order; the immediate insertion convention is stated separately here because
the public Ungroup command description promises world preservation without
spelling out the flattened insertion position.

### Minimal HASH identifier collision

The four authored GUIDs are distinct and nonzero. Let all have high half
`0x7363656e652d7465`; set the low halves of Paint A, Part A, Part B and Paint B
to `1`, `4`, `9` and `12`. Assign Paint A to Part A and Paint B to Part B.
The exporter synthesizes a whole-object material tag with:

```cpp
Guid128{objectGuid.hi ^ 0x5441474D41544552ull,
        objectGuid.lo ^ materialGuid.lo ^ 0xA5A55A5Aull}
```

Both assignments have `objectGuid.lo ^ materialGuid.lo == 5`, so both tag IDs
are identical. The decoder rejects the duplicate during initial record
indexing, before compression, geometry or parameter interpretation. This
regression was retained separately when the general sequence fixtures were
changed to mixed deterministic GUIDs, so none of the observed contract failures
was removed or converted into an expected failure.

## Evidence identity

- `native/tests/pro/test_scene_workflows.cpp` SHA-256:
  `cefa6470f3278d953a238dc48f4542176912075aa4da72408e40311361187fc9`
- `native/build/cpu/test_scene_workflows` SHA-256:
  `408c042244e00c3218bab949789cb07e1eb4bef23148c920646db2881faa850d`
- `native/src/scene/scene_store.cpp` SHA-256:
  `2780e46d8896cb4006360a9fb356c4e9420672f3fb4875567c36315974e40803`
- `native/src/io/hash_codec.cpp` SHA-256:
  `a9e8f2db6b26d916337a2760469c65ae2413c5417692e6ff254f73113f8e0e2c`
- `native/build/cpu/tests/libframe_test_core.a` SHA-256:
  `aa2bc8f9e74d35b8fe0aff31c2a9d9645a5508a7b6fa65be89e4e07db2265813`

Build logs, counters, coverage JSON, and executables are generated under ignored
`native/build/cpu/`. They are execution evidence, not additional source changes.
