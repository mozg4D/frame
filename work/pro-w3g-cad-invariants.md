# W3G: deterministic CAD invariant matrix

## Result and provenance

The requested standalone suite is `native/tests/pro/test_cad_invariants_matrix.cpp`.
It compiles and runs against the production C++23 CPU core. The full run completed
all **551 independently initialized scenarios**, with **1,263,436 checks**, **244
passing scenarios**, **307 failing scenarios**, **4,746 failed checks**, and **zero
aborted scenarios**. All **47 required operation coverage gates passed**. The
executable correctly exits **1** on this source revision; known failures are not
suppressed, marked expected, or converted to skips.

The 4,746 failures are repeated observations of the defect families below, not
4,746 independent bugs. In particular, disconnected spline sequences and tiny
history matrix drift are checked again at later checkpoints.

- Tested production base: `a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a` (`origin/main`
  when the requested `git fetch origin && git checkout -B pro/w3g origin/main`
  completed).
- Branch: `pro/w3g`; destination: `origin/pro/w3g`.
- Execution date: 2026-12-05, Linux CPU-only, GCC 14.2.0, CMake 4.5.1, Debug core.
- meshoptimizer: tag `v1.3`, commit
  `9e1f07b159d3cb777f1c67ed31fc11fd117986f4`, clean source checkout selected through
  `FRAME_MESHOPT_DIR`.
- Test source SHA-256:
  `4c8756ebdb538401993f5962aa0cafe0a399467c6382236ee8d244efa3914f30`.
- Executable SHA-256:
  `5c312870babe9fded13fa1e0ecfb4da093432e3a630d89428a98ed56587b9410`.
- Full-run log SHA-256:
  `94004ba78e1b34f59351db7430c3fbe2a793b16196b40ae30e3b80d82142c7c6`.
- Observed full-run wall time: **47.404 s**. This is a measurement of this small
  CPU fixture matrix, not a desktop/GPU performance qualification.

Only the requested new test and this report are deliverables. No production
source, existing test, `index.html`, or CMake file is changed. The root and native
AGENTS contracts, CPU CMake runner, existing `main_tests.cpp`, and standalone
geometry/scene workflow tests informed the implementation.

## Build and reproduce

Run from the Frame repository root. If meshoptimizer v1.3 is already present,
reuse that clean checkout; do not clone over an existing directory.

```sh
git clone --depth=1 --branch v1.3 https://github.com/zeux/meshoptimizer.git native/third_party/meshoptimizer
cmake -S native -B native/build/pro-w3g-cpu \
  -DFRAME_CPU_TESTS_ONLY=ON -DCMAKE_BUILD_TYPE=Debug \
  -DFRAME_MESHOPT_DIR="$PWD/native/third_party/meshoptimizer"
cmake --build native/build/pro-w3g-cpu --target frame_test_core frame_core_tests -j 4
c++ -std=c++23 -O0 -g -ffp-contract=off -Wall -Wextra -Wpedantic -pthread \
  -I native/src native/tests/pro/test_cad_invariants_matrix.cpp \
  native/build/pro-w3g-cpu/tests/libframe_test_core.a \
  native/build/pro-w3g-cpu/tests/meshoptimizer/libmeshoptimizer.a \
  -o native/build/pro-w3g-cpu/test_cad_invariants_matrix
native/build/pro-w3g-cpu/test_cad_invariants_matrix
```

The ordinary CMake CPU build provides the unchanged production static libraries.
The last link command adds this standalone test without registering or modifying
any CMake target. The test translation unit compiles cleanly under the warning
flags above; the existing core build emits some pre-existing warnings elsewhere.

```sh
# One scenario, complete numbered operation trace, all failures:
native/build/pro-w3g-cpu/test_cad_invariants_matrix --case=245 --verbose

# One complete block:
native/build/pro-w3g-cpu/test_cad_invariants_matrix --block=3

# Discover IDs without executing, or stop after the first failing scenario:
native/build/pro-w3g-cpu/test_cad_invariants_matrix --list
native/build/pro-w3g-cpu/test_cad_invariants_matrix --fail-fast

# Capture the full structured result; exit 1 is expected on the tested base:
native/build/pro-w3g-cpu/test_cad_invariants_matrix > native/build/pro-w3g-cpu/matrix.log 2>&1
```

Exit codes are 0 for passing executed checks, 1 for invariant/coverage failures,
and 2 for invalid arguments. `--case` accepts exactly one ID in 1..551 and cannot
be combined with `--block`. Unrecognized, malformed, out-of-range and repeated
arguments reject before executing a scenario. Ten negative CLI invocations and
the full/single-case/single-block list filters were verified.

Every `[CASE_JSON]` contains the global case number, assertion counts, all failed
invariants and priorities, exact **one-based trace steps**, the complete operation
trace, operation attempts/effective applications, and elapsed time. `[SUMMARY_JSON]`
contains block totals and mandatory effective-coverage gates. A trace step is not
necessarily a modelling step: initial fixture checks, interleaved Undo/Redo and
the final restoration passes also have trace steps. The appendix uses trace
steps, so its numbers match JSON and `--verbose` directly.

Independent replays of cases **1, 6, 99, 221, 245, 251, 275, 295, 315, 351, 354,
357 and 551** reproduced the full case records exactly after excluding only the
elapsed-time field. Case 1 exits 0; the other twelve exit 1. No previous scenario
is needed to reproduce any case.

## Executed coverage and oracle boundaries

| Block | Global IDs | Work performed | Passed / failed | Checks / failed checks |
| --- | --- | --- | --- | --- |
| Polygon modelling and History | 1–200 | 200 chains of 10–25 modelling edits; 3,468 edits, 4,395 Undo and 3,987 Redo calls | 158 / 42 | 344,762 / 45 |
| Boolean and Unite | 201–350 | 150 configurations; all three Boolean operations and one Unite mode per configuration; 15 additional deterministic Union repeats | 60 / 90 | 30,175 / 696 |
| Spline and SplinePatch | 351–550 | 200 chains of 20–25 edits; 4,496 modelling edits and 4,696 cage checkpoints | 26 / 174 | 583,008 / 1,621 |
| SceneStore, History and Clipboard | 551 | 300 user operations plus full Undo/Redo/Undo verification | 0 / 1 | 305,444 / 2,384 |
| Effective-operation gates | Per completed block | Every required operation must have at least one effective application | 47 / 0 | 47 / 0 |

### Polygon chains

Five initial families (closed box, open box, separate grids, bent grid and
cylinder) combine five scales with a fixed-width xorshift PRNG and rotated
operation schedules. The scenario number fixes the seed, selections, parameters
and complete history trace. A cosmetic mesh-name change does not count as an
effective modelling edit.

Add Point, Line Cut, face Extrude, Bridge, Close Hole, vertex/edge/face Delete,
Subdivision, Taubin Smooth, Slice and QEM use the shipped `CommandBus` commands
and their real history transactions. Edge Extrude, Isotropic Remesh and crease
normal recomputation call their production kernels and commit through the public
`HistoryCustomOp`, matching the application's custom-geometry history mechanism.
Those three adapters test the kernel plus unified history, not Windows input or
an unavailable public command registration. No parallel mock history is used;
the test's expected-state vector is only an independent comparison oracle.

Every checkpoint verifies finite positions/normals/UVs and metadata, index range,
triangle arity, optional channel sizes and material references. Logical topology
is checked for reciprocal alias ownership, bounded positional welds, unique
logical edges and exact edge-to-triangle incidence reconstructed independently
from the canonical triangle list. Open and intentionally nonmanifold edited
meshes are valid inputs to these structural checks; closedness is not imposed
after Delete. Edge encounter order is ignored because production does not sort
`uniqueEdges`, despite the header's comment.

Intermediate Undo/Redo, branching after Undo, full Undo and full Redo compare
every CanonicalMesh field bit-for-bit: positions, normals, UVs, all optional
vertex/triangle channels, palette, names, crease angle, projection, bounds and
sphere. Equality is field-wise and does not rely on a fingerprint or padding.
All exact mesh-restoration checks passed in these 200 scenarios.

### Boolean/Unite configurations

The case formula is **`201 + 10*recipe + 2*scaleIndex + mode`**, where `mode=0`
means Unite Fast and `mode=1` means QEF. Scales are `1e-3`, `0.03162277660168379`,
`1`, `31.622776601683793`, `1e3`. Some rotated recipes vary an angle with mode;
this is a configuration matrix, not a byte-equality comparison of Unite modes.

| Recipe | Case range | Geometry |
| --- | --- | --- |
| 0 | 201–210 | Identical unit cubes |
| 1 | 211–220 | Coplanar face contact |
| 2 | 221–230 | Edge contact |
| 3 | 231–240 | Vertex contact |
| 4 | 241–250 | Relative overlap `1e-4` of unit cubes, including absolute `1e-4` at scale 1 |
| 5 | 251–260 | Partial coplanar overlap, offset `(0.375,0.25,0)` |
| 6 | 261–270 | Offset inner cube fully enclosed by a cube of side 2 |
| 7 | 271–280 | Co-rotated cubes with coplanar overlap |
| 8 | 281–290 | Independently rotated cubes |
| 9 | 291–300 | Rotated, overlapping faceted spheres |
| 10 | 301–310 | Crossed, rotated cylinders |
| 11 | 311–320 | Intersecting nonconvex rotated tori |
| 12 | 321–330 | Disjoint rotated sphere and torus |
| 13 | 331–340 | Rotated sphere inside rotated cube |
| 14 | 341–350 | Rotated cylinder inside the empty torus hole |

Unite uses resolution 24, smoothing 0 and optimize 0, with 75 Fast and 75 QEF
executions. Nested shells use Unite's documented alternating solid/cavity
semantics; their expected volume differs intentionally from Boolean Union.

An independent triangle integral computes signed volume in normalized coordinates
(`V_reported = V_physical / scale^3`). Analytic box volumes and an independent
double-precision convex half-space clipping implementation provide absolute
references for convex cases. Analytic cases cross-check the clipping reference.
Nonconvex overlapping tori use set-volume bounds and inclusion–exclusion; no
independent exact torus-intersection volume is claimed. Analytically empty
regularized Boolean results must contain no triangles. Inputs are preflighted
for closure; the sphere fixture has single exact poles to avoid misattributing
display-primitive `sin(pi_float)` seams to CSG. Inputs and outputs are not repaired
or welded by the test. Both source meshes remain bit-exact after operations.

Closed-output checks independently merge only exactly equal Float32 positions,
then count boundary edges, directed incidence, edge multiplicity, degeneracy and
vertex links. Edge/vertex-contact unions permit the mathematically singular
connection of closed shells; they still reject open boundaries, unbalanced edges
and degenerate faces. Combinatorial manifold checks do not prove the absence of
geometric triangle self-intersections.

Boolean and exact rectilinear Unite use tolerance
`32 * FLT_EPSILON * (VA + VB)` in normalized volume. The sampled Unite path has an
explicit engineering budget `0.5*area*h^2/rmin + 0.5*sharpEdgeLength*h^2 + roundoff`,
where `h` is the longest dimension divided by 24. This is a resolution-dependent
acceptance target, not a certified Hausdorff error estimate; failures of this
sampled budget are P2. Topology is never relaxed by the volume budget. All
observed Unite volume-budget failures in this run were on the exact rectilinear
path and are P1.

### Spline and SplinePatch chains

Eight planar/spatial/open/hole variants vary scale and selection across 200
cases. Direct production kernels perform Line Cut, Bevel, Outline, de Casteljau
Subdivision, Extrude, vertex/segment Delete, Weld and Toggle Smooth. Reference
bounds include every segment endpoint, sequence/free-handle index and oriented
source/resolved cell loop. Positions and relative handles remain finite.

Each of 4,696 checkpoints resolves cells twice and evaluates both CAD and Organic
surfaces twice at subdivision 4–6. The 18,784 evaluator calls include legitimate
empty-surface rejections (408 per mode); these are checked for a consistent
error and empty output and are not counted as successful surfaces. Independent
Bernstein sampling verifies split geometry and inverse dissolution; extrusion
checks translated curves, and weld checks the stationary destination. All
reference-range, finite-output, geometric split/extrusion/weld and repeatability
checks passed. Cell partition and sequence semantics expose the failures below.

### Scene graph and history chain

The starting scene is nonempty: five Group/Mesh entities, four hierarchy levels,
shear/reflection/nonunit scale, custom pivots and real canonical cube geometry.
Fifteen 20-operation cycles create parent/child objects, reparent, attempt cycles,
select, group/ungroup, duplicate, freeze a clipboard subtree, change the copied
source's frame and geometry, paste, delete a parent or subtree, undo/redo,
isolate, select duplicate/stale handles, leave isolate, undo and branch.

Checks before and after each operation cover acyclicity, all SoA column lengths,
dense-to-sparse and GUID bijections, stale generations, parent/child reciprocity,
`parentSlots`, depths, finite affine matrices, independently composed world
frames, exact `selectedCount()`, live selection and history bounds. Clipboard
uses the real mesh-cloning callback and compares copied geometry at Copy time,
not the later source. New copies use independent mesh slots and remapped parents.

History checkpoints read the SoA fields directly, not the production
`snapshotEntity()` serializer. Every authored field exercised by this
Group/Mesh fixture and every live mesh byte is compared, including exact local
and pivot bits and sibling ordering. Selection, isolate, clipboard contents and
retired pool slots are transient; they are checked separately and never rewritten
to make a history comparison pass. This does not claim coverage of unrelated
scene authoring such as animation, tags, documentation or program state.

Native-created GUID values contain entropy. The schedule never branches on their
values; identity relationships are checked within the run, and comparison output
is ordered by stable fixture data. The full case-551 replay matched exactly
apart from elapsed time. Both complete returns to the initial authored scene
passed. Intermediate Delete/Undo/Redo and the fully redone end state fail strict
local-bit restoration by tiny Float64 roundoff, as detailed under H-AFFINE.

## Defect catalog and concrete reproductions

Priority meanings: **P0** is an observed crash, hang or memory-safety failure;
**P1** is invalid geometry/topology or incorrect geometric semantics; **P2** is a
history-fidelity/no-op-history discrepancy or an approximate-volume acceptance
budget miss. No P0 occurred. This ordinary Debug run is not an ASan/UBSan claim.

### B-TOPO / B-VOLUME / B-CONS — P1 Boolean robustness

All valid input calls report success, but some outputs have open edges, invalid
incidence/vertex links, missing positive-volume geometry or incorrect volume
identities. The owner is `cad::computeMeshBoolean` in
`native/src/geometry/mesh_boolean.cpp`.

1. **Case 245, steps 2–5:** construct two unit cubes, with B translated by
   `(0.9999,0,0)`, and run Union, Subtract and Intersect. Union has **16 open
   edges**, Subtract **12**. The small intersection is also checked against
   positive expected volume `1e-4`, plus both conservation identities.
2. **Case 251, step 2:** scale both cubes and the relative placement by `1e-3`;
   B's unit-scale offset is `(0.375,0.25,0)`. Union has **31 open edges** and
   normalized signed volume **1.4231772467137551** instead of **1.53125**;
   tolerance is `7.62939453125e-6`. The physical signed integral is the reported
   value times `1e-9`. With open topology this integral is not certification of a
   physical solid volume.
3. **Case 295, steps 2–3:** rotated overlapping spheres of radii `.65` and `.5`
   at scale 1. Union and Subtract each have **4 open edges** and **6 unbalanced
   edges**. The independently clipped convex reference remains valid.
4. **Case 315, step 4:** rotated intersecting tori, major radius `.65`, minor
   radius `.22`, 16×8 tessellation. Intersect has **9 open edges**, **14
   unbalanced edges**, and **12 invalid vertex links**. The failure does not
   depend on an approximate torus-volume oracle.

The source contains absolute small-triangle emission thresholds as well as
relative welding tolerances; their interaction is a plausible contributor to
scale-sensitive failures. This report does not claim a proven single root cause
or apply a production fix.

### U-TOPO / U-VOLUME — P1 Unite closure, manifold and exact-volume failures

Owner: `cad::computeMeshUnite`, including `tryExactRectilinearUnite`, in
`native/src/geometry/mesh_unite.cpp`.

1. **Case 221, step 6:** unit cubes touch along an edge; B offset `(1,1,0)`,
   global scale `1e-3`, Unite Fast, resolution 24, smoothing/optimize 0. Output
   has **4 open edges** and **6 unbalanced edges**. Normalized signed volume is
   **2.1666668492835073**, expected **2**, tolerance `7.62939453125e-6`. Contact
   singularities are allowed by this case; these failures concern holes and
   orientation/volume, not the permitted singular edge itself.
2. **Case 275, step 6:** two co-rotated partially overlapping cubes, scale 1,
   Fast mode. Output has no open/unbalanced edges but **7 edges whose incidence
   is not two** and **14 invalid vertex links**. Volume alone would miss this.
3. **Case 315, step 6:** the torus configuration above similarly produces **7
   nonmanifold edges** and **14 invalid vertex links**.

### S-CELL — P1 Line Cut fails to partition a surface cell

**Case 351, step 2** is the smallest matrix reproduction. Create the square
fixture of width `1.4`, height `1.05`; cut from `(-2.1,0.0791,0)` to
`(2.1,0.0791,0)` with view direction `(0,0,1)`. There are two boundary
intersections and an interior join, but `resolveSplineCells` still reports **one
cell**, expected **two**. This repeats for explicit-cell and implicit closed-
sequence fixtures (125 cases).

`spline_edit::splineLineCut` subdivides crossings and adds joins without
partitioning `sourceCells`. `resolveSplineCells` prefers explicit cells;
`resolveFallbackCells` first accepts authored closed sequences and returns before
resolving the new chord. Owning files are `geometry/spline_edit.cpp` and
`geometry/spline_patch.cpp`.

### S-HOLE — P1 Line Cut bridges through an unfilled hole

**Case 357, step 2:** the explicit annular cell has an outer rounded square
spanning `±0.84` and an inner cubic circle of radius `.315`. The inner cell loop
is clockwise and has Border flags. Apply the same cut as case 351. Four proper
boundary intersections are found, but one added join has its midpoint strictly
inside the hole. The line-cut loop connects consecutive sorted hits without
testing whether the interval belongs to filled material. The failure repeats in
25 cases; it is not a boundary-roundoff test.

### S-SEQUENCE — P1 segment deletion leaves a disconnected ordered sequence

**Case 354, step 11** and **case 352, step 20** expose this failure after the
preceding recorded edits. A minimal explanation is: create a four-edge square,
delete segment 1, then inspect the remaining sequence. It retains original edges
`0,2,3` and start vertex 0; edge 0 ends at vertex 1 while the next edge starts at
vertex 2. A closed contour must be rotated into a continuous open contour, or an
open sequence split into its surviving connected runs.

`spline_edit::deleteSplineSelection` filters/remaps spans and clears `closed`, but
does not repair sequence order/start. `extractOrderedPolylines` consumes this
authoring before any serialization sanitization. The validator permits traversal
in either direction; it fails only genuinely disconnected sequences. There are
134 affected cases and 1,471 failed checkpoints including later repeated exposure.

### H-NOOP — P2 unchanged polygon commands append Undo records

**Case 6, step 2:** initialize a closed cube of size `.5 × .625 × .75`, clear
history, and dispatch `mesh.edit` with `op="closeHole"`. The command succeeds,
the entire mesh is bit-for-bit unchanged, and Undo depth increases from 0 to 1.
There are **44 Close Hole findings** across the matrix.

**Case 99, step 20:** Taubin Smooth (`iterations=3`, `lambda=.45`, `mu=-.47`,
`preserveBoundary=true`) also leaves the current boundary-pinned mesh unchanged
but appends history. Its prior modelling sequence is Delete Face → Add Point →
Delete Edge → Recompute Crease Normals → Delete Vertex → Isotropic Remesh →
branch Undo → Close Hole → QEM → Bridge → Slice → Edge Extrude, with the
interleaved Undo/Redo operations printed by `--verbose`.

Owner: the `mesh.edit` dispatch/commit path in `editor/frame_ai_tools.cpp`. No
geometry corruption or exact mesh Undo/Redo failure accompanies these 45 findings.

### H-AFFINE — P2 Delete/Undo recomputes rather than exactly restores child locals

**Case 551, trace step 15 (user operation 14):** after the first cycle's create,
reparent, group/ungroup, copy/duplicate/paste and source edit, delete the original
parent while retaining its children, then Undo. `c0.node1` and `c0.node2` differ
from their saved local matrices by **2.2204460492503131e-16**. Redo and a later
branch Undo propagate this discrepancy. Maximum observed difference across the
entire run is **3.552713678800501e-15**; all numerical world-frame comparisons
still pass.

The `HistoryEntityDeleteOp` stores detached child GUIDs, and
`SceneStore::applyHistoryOp` rebuilds their locals from inverse parent world and
child world instead of retaining the exact original locals. Tiny finite roundoff
is therefore exposed by strict bit restoration. There are 2,384 repeated failed
checks in this one long case; this is one fidelity issue, not 2,384 graph bugs.
The initial authored scene is fully restored after draining all Undo entries;
the fully redone end state retains the small discrepancy against its own saved
checkpoint. Dense/sparse handles, acyclicity, `parentSlots`, selected counts,
clipboard geometry and all exact pivot/mesh/metadata checks pass.

## Existing CPU regression gates

The following unchanged CTest suites were run and all four passed:

```sh
ctest --test-dir native/build/pro-w3g-cpu --output-on-failure \
  -R 'native.cpu.(CoreSceneHistoryGeneratorsAndCommands|CorePolygonModelingAndPrimitives|CadInteractiveSplinesAndGenerators|CadBooleanAndRetopology)$'
```

This verifies the relevant existing CPU gates alongside the stronger new
matrix. It does not claim the entire repository's aggregate test suite was run.
No Windows, DX12/DXR, GPU, browser-input, visual or sanitizer results are claimed.

## Exhaustive failing-case index

The following generated tables are derived from every `[CASE_JSON]` record of
the complete run, not a manually selected subset. Each failing scenario is listed
with the failed-check count and every affected trace step, compressed into
inclusive ranges. Codes map to the defect catalog above: `B-TOPO` = Boolean
incidence/link/closure; `B-VOLUME` = independent volume/set bounds/missing
material; `B-CONS` = inclusion–exclusion; `U-TOPO` = Unite topology; `U-VOLUME` =
Unite volume; `S-CELL`, `S-HOLE`, `S-SEQUENCE`, `H-NOOP`, `H-AFFINE` have the exact
meanings given above. Reproduce any row with `--case=<ID> --verbose`. Complete
numeric details and the preceding edits are emitted by that single command.

### Failure families and priorities

| Code | Priority | Affected scenarios | Failed checks |
| --- | --- | ---: | ---: |
| B-CONS | P1 | 34 | 58 |
| B-TOPO | P1 | 40 | 378 |
| B-VOLUME | P1 | 32 | 103 |
| H-AFFINE | P2 | 1 | 2,384 |
| H-NOOP | P2 | 42 | 45 |
| S-CELL | P1 | 125 | 125 |
| S-HOLE | P1 | 25 | 25 |
| S-SEQUENCE | P1 | 134 | 1,471 |
| U-TOPO | P1 | 66 | 137 |
| U-VOLUME | P1 | 10 | 20 |

### Block 1: Polygon

| Case | Failed checks | Codes @ trace steps |
| ---: | ---: | --- |
| 3 | 1 | H-NOOP @ 18 |
| 6 | 1 | H-NOOP @ 2 |
| 12 | 1 | H-NOOP @ 23 |
| 13 | 1 | H-NOOP @ 26 |
| 15 | 1 | H-NOOP @ 34 |
| 21 | 1 | H-NOOP @ 2 |
| 28 | 1 | H-NOOP @ 26 |
| 36 | 1 | H-NOOP @ 2 |
| 39 | 1 | H-NOOP @ 13 |
| 43 | 1 | H-NOOP @ 26 |
| 45 | 1 | H-NOOP @ 34 |
| 47 | 1 | H-NOOP @ 14 |
| 48 | 1 | H-NOOP @ 45 |
| 51 | 1 | H-NOOP @ 2 |
| 58 | 1 | H-NOOP @ 26 |
| 60 | 1 | H-NOOP @ 34 |
| 61 | 1 | H-NOOP @ 37 |
| 66 | 1 | H-NOOP @ 2 |
| 73 | 1 | H-NOOP @ 26 |
| 75 | 1 | H-NOOP @ 34 |
| 81 | 1 | H-NOOP @ 2 |
| 88 | 1 | H-NOOP @ 26 |
| 90 | 1 | H-NOOP @ 34 |
| 96 | 1 | H-NOOP @ 2 |
| 99 | 2 | H-NOOP @ 13,20 |
| 103 | 1 | H-NOOP @ 26 |
| 111 | 1 | H-NOOP @ 2 |
| 112 | 1 | H-NOOP @ 31 |
| 114 | 1 | H-NOOP @ 13 |
| 118 | 1 | H-NOOP @ 26 |
| 122 | 1 | H-NOOP @ 14 |
| 126 | 2 | H-NOOP @ 2,29 |
| 127 | 1 | H-NOOP @ 31 |
| 141 | 2 | H-NOOP @ 2,29 |
| 144 | 1 | H-NOOP @ 40 |
| 152 | 1 | H-NOOP @ 14 |
| 156 | 1 | H-NOOP @ 2 |
| 157 | 1 | H-NOOP @ 31 |
| 171 | 1 | H-NOOP @ 2 |
| 172 | 1 | H-NOOP @ 31 |
| 186 | 1 | H-NOOP @ 2 |
| 189 | 1 | H-NOOP @ 40 |

### Block 2: Boolean / Unite

| Case | Failed checks | Codes @ trace steps |
| ---: | ---: | --- |
| 221 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 222 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 223 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 224 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 225 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 226 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 227 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 228 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 229 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 230 | 4 | U-TOPO @ 6; U-VOLUME @ 6 |
| 241 | 13 | B-CONS @ 5; B-TOPO @ 2–3; B-VOLUME @ 2,4 |
| 242 | 13 | B-CONS @ 5; B-TOPO @ 2–3; B-VOLUME @ 2,4 |
| 243 | 13 | B-CONS @ 5; B-TOPO @ 2–3; B-VOLUME @ 2,4 |
| 244 | 13 | B-CONS @ 5; B-TOPO @ 2–3; B-VOLUME @ 2,4 |
| 245 | 15 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 3–4 |
| 246 | 15 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 3–4 |
| 247 | 11 | B-CONS @ 5; B-TOPO @ 3–4; B-VOLUME @ 3–4 |
| 248 | 11 | B-CONS @ 5; B-TOPO @ 3–4; B-VOLUME @ 3–4 |
| 249 | 11 | B-CONS @ 5; B-TOPO @ 3–4; B-VOLUME @ 3–4 |
| 250 | 11 | B-CONS @ 5; B-TOPO @ 3–4; B-VOLUME @ 3–4 |
| 251 | 17 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4 |
| 252 | 17 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4 |
| 271 | 19 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4; U-TOPO @ 6 |
| 272 | 19 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4; U-TOPO @ 6 |
| 273 | 2 | U-TOPO @ 6 |
| 274 | 2 | U-TOPO @ 6 |
| 275 | 2 | U-TOPO @ 6 |
| 276 | 2 | U-TOPO @ 6 |
| 277 | 2 | U-TOPO @ 6 |
| 278 | 2 | U-TOPO @ 6 |
| 279 | 2 | U-TOPO @ 6 |
| 280 | 3 | U-TOPO @ 6 |
| 281 | 19 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4; U-TOPO @ 6 |
| 282 | 19 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4; U-TOPO @ 6 |
| 283 | 2 | U-TOPO @ 6 |
| 284 | 10 | B-TOPO @ 2–3; U-TOPO @ 6 |
| 285 | 2 | U-TOPO @ 6 |
| 286 | 6 | B-TOPO @ 2; U-TOPO @ 6 |
| 287 | 2 | U-TOPO @ 6 |
| 288 | 6 | B-TOPO @ 2; U-TOPO @ 6 |
| 289 | 2 | U-TOPO @ 6 |
| 290 | 6 | B-TOPO @ 2; U-TOPO @ 6 |
| 291 | 9 | B-CONS @ 5; B-VOLUME @ 2–4 |
| 292 | 10 | B-CONS @ 5; B-VOLUME @ 2–4; U-TOPO @ 6 |
| 293 | 17 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4 |
| 294 | 17 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4 |
| 295 | 12 | B-TOPO @ 2–4 |
| 296 | 10 | B-TOPO @ 2–4 |
| 297 | 12 | B-TOPO @ 2–4 |
| 298 | 10 | B-TOPO @ 2–4 |
| 299 | 12 | B-TOPO @ 2–4 |
| 300 | 10 | B-TOPO @ 2–4 |
| 301 | 20 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4; U-TOPO @ 6 |
| 302 | 22 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4; U-TOPO @ 6 |
| 303 | 19 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–4; U-TOPO @ 6 |
| 304 | 17 | B-CONS @ 5; B-TOPO @ 2–4; B-VOLUME @ 2–3; U-TOPO @ 6 |
| 305 | 2 | U-TOPO @ 6 |
| 306 | 2 | U-TOPO @ 6 |
| 307 | 2 | U-TOPO @ 6 |
| 308 | 3 | U-TOPO @ 6 |
| 309 | 2 | U-TOPO @ 6 |
| 310 | 2 | U-TOPO @ 6 |
| 311 | 5 | B-CONS @ 5; B-VOLUME @ 2; U-TOPO @ 6 |
| 312 | 5 | B-CONS @ 5; B-VOLUME @ 2; U-TOPO @ 6 |
| 313 | 16 | B-CONS @ 5; B-TOPO @ 2–4; U-TOPO @ 6 |
| 314 | 15 | B-CONS @ 5; B-TOPO @ 2–4; U-TOPO @ 6 |
| 315 | 6 | B-TOPO @ 4; U-TOPO @ 6 |
| 316 | 10 | B-TOPO @ 2–3; U-TOPO @ 6 |
| 317 | 6 | B-TOPO @ 4; U-TOPO @ 6 |
| 318 | 10 | B-TOPO @ 2–3; U-TOPO @ 6 |
| 319 | 6 | B-TOPO @ 4; U-TOPO @ 6 |
| 320 | 10 | B-TOPO @ 2–3; U-TOPO @ 6 |
| 321 | 7 | B-CONS @ 5; B-VOLUME @ 2–3 |
| 322 | 7 | B-CONS @ 5; B-VOLUME @ 2–3 |
| 331 | 4 | B-CONS @ 5; B-VOLUME @ 3–4 |
| 332 | 6 | B-CONS @ 5; B-VOLUME @ 3–4; U-TOPO @ 6 |
| 334 | 2 | U-TOPO @ 6 |
| 336 | 2 | U-TOPO @ 6 |
| 338 | 2 | U-TOPO @ 6 |
| 340 | 2 | U-TOPO @ 6 |
| 341 | 9 | B-CONS @ 5; B-VOLUME @ 2–3; U-TOPO @ 6 |
| 342 | 11 | B-CONS @ 5; B-VOLUME @ 2–3; U-TOPO @ 6 |
| 343 | 2 | U-TOPO @ 6 |
| 344 | 2 | U-TOPO @ 6 |
| 345 | 2 | U-TOPO @ 6 |
| 346 | 2 | U-TOPO @ 6 |
| 347 | 2 | U-TOPO @ 6 |
| 348 | 2 | U-TOPO @ 6 |
| 349 | 2 | U-TOPO @ 6 |
| 350 | 2 | U-TOPO @ 6 |

### Block 3: Spline / SplinePatch

| Case | Failed checks | Codes @ trace steps |
| ---: | ---: | --- |
| 351 | 1 | S-CELL @ 2 |
| 352 | 4 | S-CELL @ 2; S-SEQUENCE @ 20–22 |
| 353 | 5 | S-CELL @ 2; S-SEQUENCE @ 20–23 |
| 354 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 355 | 7 | S-CELL @ 2; S-SEQUENCE @ 20–25 |
| 357 | 1 | S-HOLE @ 2 |
| 359 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 360 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 361 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 362 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 363 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 365 | 5 | S-HOLE @ 2; S-SEQUENCE @ 20–23 |
| 366 | 14 | S-SEQUENCE @ 11–24 |
| 367 | 1 | S-CELL @ 2 |
| 368 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 369 | 1 | S-CELL @ 2 |
| 370 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 371 | 1 | S-CELL @ 2 |
| 372 | 12 | S-SEQUENCE @ 13–24 |
| 373 | 16 | S-HOLE @ 2; S-SEQUENCE @ 11–25 |
| 375 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 376 | 4 | S-CELL @ 2; S-SEQUENCE @ 20–22 |
| 377 | 5 | S-CELL @ 2; S-SEQUENCE @ 20–23 |
| 378 | 1 | S-CELL @ 2 |
| 379 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 380 | 14 | S-SEQUENCE @ 13–26 |
| 381 | 12 | S-HOLE @ 2; S-SEQUENCE @ 11–21 |
| 382 | 12 | S-SEQUENCE @ 11–22 |
| 383 | 1 | S-CELL @ 2 |
| 384 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 385 | 14 | S-CELL @ 2; S-SEQUENCE @ 13–25 |
| 386 | 1 | S-CELL @ 2 |
| 387 | 1 | S-CELL @ 2 |
| 388 | 10 | S-SEQUENCE @ 13–22 |
| 389 | 1 | S-HOLE @ 2 |
| 391 | 1 | S-CELL @ 2 |
| 392 | 8 | S-CELL @ 2; S-SEQUENCE @ 20–26 |
| 393 | 3 | S-CELL @ 2; S-SEQUENCE @ 20–21 |
| 394 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 395 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 397 | 16 | S-HOLE @ 2; S-SEQUENCE @ 11–25 |
| 399 | 3 | S-CELL @ 2; S-SEQUENCE @ 20–21 |
| 400 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 401 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 402 | 1 | S-CELL @ 2 |
| 403 | 1 | S-CELL @ 2 |
| 405 | 12 | S-HOLE @ 2; S-SEQUENCE @ 11–21 |
| 406 | 12 | S-SEQUENCE @ 11–22 |
| 407 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 408 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 409 | 1 | S-CELL @ 2 |
| 410 | 1 | S-CELL @ 2 |
| 411 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 412 | 12 | S-SEQUENCE @ 11–22 |
| 413 | 1 | S-HOLE @ 2 |
| 415 | 14 | S-CELL @ 2; S-SEQUENCE @ 13–25 |
| 416 | 8 | S-CELL @ 2; S-SEQUENCE @ 20–26 |
| 417 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 418 | 1 | S-CELL @ 2 |
| 419 | 5 | S-CELL @ 2; S-SEQUENCE @ 20–23 |
| 420 | 14 | S-SEQUENCE @ 11–24 |
| 421 | 7 | S-HOLE @ 2; S-SEQUENCE @ 20–25 |
| 422 | 16 | S-SEQUENCE @ 11–26 |
| 423 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 424 | 1 | S-CELL @ 2 |
| 425 | 1 | S-CELL @ 2 |
| 426 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 427 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 429 | 12 | S-HOLE @ 2; S-SEQUENCE @ 11–21 |
| 431 | 1 | S-CELL @ 2 |
| 432 | 1 | S-CELL @ 2 |
| 433 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 434 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 435 | 1 | S-CELL @ 2 |
| 437 | 14 | S-HOLE @ 2; S-SEQUENCE @ 11–23 |
| 438 | 5 | S-SEQUENCE @ 20–24 |
| 439 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 440 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 441 | 1 | S-CELL @ 2 |
| 442 | 1 | S-CELL @ 2 |
| 443 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 445 | 1 | S-HOLE @ 2 |
| 446 | 16 | S-SEQUENCE @ 11–26 |
| 447 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 448 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 449 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 450 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 451 | 1 | S-CELL @ 2 |
| 453 | 12 | S-HOLE @ 2; S-SEQUENCE @ 11–21 |
| 454 | 3 | S-SEQUENCE @ 20–22 |
| 455 | 5 | S-CELL @ 2; S-SEQUENCE @ 20–23 |
| 456 | 6 | S-CELL @ 2; S-SEQUENCE @ 20–24 |
| 457 | 7 | S-CELL @ 2; S-SEQUENCE @ 20–25 |
| 458 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 459 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 461 | 14 | S-HOLE @ 2; S-SEQUENCE @ 11–23 |
| 462 | 14 | S-SEQUENCE @ 11–24 |
| 463 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 464 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 465 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 466 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 467 | 5 | S-CELL @ 2; S-SEQUENCE @ 20–23 |
| 469 | 7 | S-HOLE @ 2; S-SEQUENCE @ 20–25 |
| 470 | 14 | S-SEQUENCE @ 13–26 |
| 471 | 1 | S-CELL @ 2 |
| 472 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 473 | 5 | S-CELL @ 2; S-SEQUENCE @ 20–23 |
| 474 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 475 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 476 | 16 | S-SEQUENCE @ 11–26 |
| 477 | 12 | S-HOLE @ 2; S-SEQUENCE @ 11–21 |
| 479 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 480 | 6 | S-CELL @ 2; S-SEQUENCE @ 20–24 |
| 481 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 482 | 1 | S-CELL @ 2 |
| 483 | 3 | S-CELL @ 2; S-SEQUENCE @ 20–21 |
| 485 | 14 | S-HOLE @ 2; S-SEQUENCE @ 11–23 |
| 486 | 14 | S-SEQUENCE @ 11–24 |
| 487 | 1 | S-CELL @ 2 |
| 488 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 489 | 1 | S-CELL @ 2 |
| 490 | 1 | S-CELL @ 2 |
| 491 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 493 | 7 | S-HOLE @ 2; S-SEQUENCE @ 20–25 |
| 494 | 16 | S-SEQUENCE @ 11–26 |
| 495 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 496 | 4 | S-CELL @ 2; S-SEQUENCE @ 20–22 |
| 497 | 12 | S-CELL @ 2; S-SEQUENCE @ 13–23 |
| 498 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 499 | 14 | S-CELL @ 2; S-SEQUENCE @ 13–25 |
| 500 | 7 | S-SEQUENCE @ 20–26 |
| 501 | 3 | S-HOLE @ 2; S-SEQUENCE @ 20–21 |
| 502 | 12 | S-SEQUENCE @ 11–22 |
| 503 | 1 | S-CELL @ 2 |
| 504 | 15 | S-CELL @ 2; S-SEQUENCE @ 11–24 |
| 505 | 7 | S-CELL @ 2; S-SEQUENCE @ 20–25 |
| 506 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 507 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 509 | 14 | S-HOLE @ 2; S-SEQUENCE @ 11–23 |
| 511 | 1 | S-CELL @ 2 |
| 512 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 513 | 3 | S-CELL @ 2; S-SEQUENCE @ 20–21 |
| 514 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 515 | 3 | S-CELL @ 2; S-SEQUENCE @ 22–23 |
| 516 | 5 | S-SEQUENCE @ 20–24 |
| 517 | 16 | S-HOLE @ 2; S-SEQUENCE @ 11–25 |
| 519 | 3 | S-CELL @ 2; S-SEQUENCE @ 20–21 |
| 520 | 1 | S-CELL @ 2 |
| 521 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 522 | 1 | S-CELL @ 2 |
| 523 | 16 | S-CELL @ 2; S-SEQUENCE @ 11–25 |
| 524 | 14 | S-SEQUENCE @ 13–26 |
| 525 | 3 | S-HOLE @ 2; S-SEQUENCE @ 20–21 |
| 526 | 12 | S-SEQUENCE @ 11–22 |
| 527 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 528 | 1 | S-CELL @ 2 |
| 529 | 1 | S-CELL @ 2 |
| 530 | 17 | S-CELL @ 2; S-SEQUENCE @ 11–26 |
| 531 | 1 | S-CELL @ 2 |
| 533 | 14 | S-HOLE @ 2; S-SEQUENCE @ 11–23 |
| 534 | 14 | S-SEQUENCE @ 11–24 |
| 535 | 7 | S-CELL @ 2; S-SEQUENCE @ 20–25 |
| 536 | 8 | S-CELL @ 2; S-SEQUENCE @ 20–26 |
| 537 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 538 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 539 | 14 | S-CELL @ 2; S-SEQUENCE @ 11–23 |
| 541 | 16 | S-HOLE @ 2; S-SEQUENCE @ 11–25 |
| 542 | 16 | S-SEQUENCE @ 11–26 |
| 543 | 12 | S-CELL @ 2; S-SEQUENCE @ 11–21 |
| 544 | 13 | S-CELL @ 2; S-SEQUENCE @ 11–22 |
| 545 | 1 | S-CELL @ 2 |
| 546 | 1 | S-CELL @ 2 |
| 547 | 7 | S-CELL @ 2; S-SEQUENCE @ 20–25 |
| 549 | 12 | S-HOLE @ 2; S-SEQUENCE @ 11–21 |

### Block 4: Scene / History

| Case | Failed checks | Codes @ trace steps |
| ---: | ---: | --- |
| 551 | 2,384 | H-AFFINE @ 15–16,20,55–56,60,95–96,100,135–136,140,175–176,180,215–216,220,255–256,260,295–296,300,303–305,323–325,343–345,363–365,383–385,403–405,423–425,443–445,462–743 |

### Exact failed-invariant tally

This table retains every distinct invariant label; related labels may describe
the same defective result. No finite-coordinate/index/reference check failed.

| Priority | Invariant | Failed checks | First case / step |
| --- | --- | ---: | --- |
| P1 | `Boolean Intersect independent volume oracle` | 25 | 241 / 4 |
| P1 | `Boolean Intersect: balanced directed edge incidence` | 26 | 245 / 4 |
| P1 | `Boolean Intersect: exactly two incident faces per edge` | 29 | 245 / 4 |
| P1 | `Boolean Intersect: no open boundary` | 26 | 245 / 4 |
| P1 | `Boolean Intersect: one closed cycle per vertex link` | 29 | 245 / 4 |
| P1 | `Boolean Subtract independent volume oracle` | 26 | 245 / 3 |
| P1 | `Boolean Subtract: balanced directed edge incidence` | 34 | 241 / 3 |
| P1 | `Boolean Subtract: exactly two incident faces per edge` | 34 | 241 / 3 |
| P1 | `Boolean Subtract: no open boundary` | 34 | 241 / 3 |
| P1 | `Boolean Subtract: one closed cycle per vertex link` | 34 | 241 / 3 |
| P1 | `Boolean Union independent volume oracle` | 22 | 241 / 2 |
| P1 | `Boolean Union respects set-volume bounds` | 10 | 291 / 2 |
| P1 | `Boolean Union: balanced directed edge incidence` | 33 | 241 / 2 |
| P1 | `Boolean Union: exactly two incident faces per edge` | 33 | 241 / 2 |
| P1 | `Boolean Union: no open boundary` | 33 | 241 / 2 |
| P1 | `Boolean Union: one closed cycle per vertex link` | 33 | 241 / 2 |
| P1 | `Unite independent volume oracle` | 10 | 221 / 6 |
| P1 | `Unite respects resolution-aware volume bounds` | 10 | 221 / 6 |
| P1 | `Unite: balanced directed edge incidence` | 12 | 221 / 6 |
| P1 | `Unite: exactly two incident faces per edge` | 55 | 271 / 6 |
| P1 | `Unite: no open boundary` | 10 | 221 / 6 |
| P1 | `Unite: nondegenerate triangles` | 5 | 280 / 6 |
| P1 | `Unite: one closed cycle per vertex link` | 55 | 271 / 6 |
| P1 | `V(A-B)+V(intersection)=VA` | 24 | 241 / 5 |
| P1 | `V(union)+V(intersection)=VA+VB` | 34 | 241 / 5 |
| P1 | `nonzero Boolean result retains geometry` | 20 | 241 / 4 |
| P1 | `spline.line_cut_partitions_surface_cell` | 125 | 351 / 2 |
| P1 | `spline.line_cut_preserves_hole` | 25 | 357 / 2 |
| P1 | `spline.sequence_continuity` | 1,471 | 352 / 20 |
| P2 | `polygon.noop.no_history` | 45 | 3 / 18 |
| P2 | `scene.history.local_bits` | 2,384 | 551 / 15 |

### Effective-operation accounting

Attempts include rejected/no-op operations and empty-surface evaluation. Effective
modelling counts require actual non-cosmetic changes; kernel acceptance counts
are used for Boolean/Unite and nonempty surface construction. Unchanged crease
recomputation is legitimate and is not reported as a failure.

| Operation | Attempts | Effective / accepted |
| --- | ---: | ---: |
| `boolean.Intersect` | 150 | 150 |
| `boolean.Subtract` | 150 | 150 |
| `boolean.Union` | 150 | 150 |
| `boolean.repeat` | 15 | 15 |
| `polygon.addPoint` | 231 | 231 |
| `polygon.bridge` | 232 | 116 |
| `polygon.closeHole` | 231 | 187 |
| `polygon.delete.edge` | 231 | 231 |
| `polygon.delete.face` | 231 | 231 |
| `polygon.delete.vertex` | 231 | 231 |
| `polygon.extrude.edge` | 232 | 232 |
| `polygon.extrude.face` | 231 | 231 |
| `polygon.isotropicRemesh` | 231 | 231 |
| `polygon.lineCut` | 231 | 231 |
| `polygon.qem` | 231 | 231 |
| `polygon.recomputeCreaseNormals` | 231 | 185 |
| `polygon.redo` | 3,987 | 3,987 |
| `polygon.slice` | 232 | 232 |
| `polygon.subdivide` | 231 | 231 |
| `polygon.taubinSmooth` | 231 | 230 |
| `polygon.undo` | 4,395 | 4,395 |
| `scene.copy` | 15 | 15 |
| `scene.create` | 60 | 60 |
| `scene.destroy` | 15 | 15 |
| `scene.duplicate` | 15 | 15 |
| `scene.group` | 15 | 15 |
| `scene.isolate` | 15 | 15 |
| `scene.isolate_clear` | 15 | 15 |
| `scene.paste` | 15 | 15 |
| `scene.redo` | 165 | 165 |
| `scene.reject_cycle` | 15 | 15 |
| `scene.reparent` | 15 | 15 |
| `scene.select` | 30 | 30 |
| `scene.source_edit` | 15 | 15 |
| `scene.undo` | 330 | 330 |
| `scene.ungroup` | 15 | 15 |
| `spline.bevel` | 566 | 566 |
| `spline.delete.segment` | 400 | 400 |
| `spline.delete.vertex` | 400 | 400 |
| `spline.duplicate_for_weld` | 400 | 400 |
| `spline.evaluateSplinePatch.CAD` | 9,392 | 8,984 |
| `spline.evaluateSplinePatch.Organic` | 9,392 | 8,984 |
| `spline.extrude` | 466 | 466 |
| `spline.lineCut` | 583 | 583 |
| `spline.outline` | 499 | 499 |
| `spline.resolveSplineCells` | 4,696 | 4,696 |
| `spline.subdivide` | 650 | 650 |
| `spline.toggleSmooth` | 532 | 532 |
| `spline.weld` | 800 | 800 |
| `unite.fast` | 75 | 75 |
| `unite.qef` | 75 | 75 |

All evidence above refers to the source hash and production base recorded at the
start. Build products and raw logs are reproducible and are not committed. The
two requested files are the complete source/report deliverable.
