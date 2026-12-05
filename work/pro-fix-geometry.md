# Geometry fixes: W3G blocks 1-3

## Scope and provenance

This branch addresses the confirmed geometry families in
`origin/pro/w3g:work/pro-w3g-cad-invariants.md`. The requested checkout was made
with `git fetch --all && git checkout -B pro/fix-geometry origin/main` after
obtaining an independent checkout of the Frame repository.

- Production baseline: `258bdf796db74f36435e2bad33ae18a847b524d0`.
- W3G source branch: `fddb7adb857ed7e08f0fee5bb8af1d94aaf04852`.
- W3G test SHA-256:
  `4c8756ebdb538401993f5962aa0cafe0a399467c6382236ee8d244efa3914f30`.
- Geometry-tools test SHA-256:
  `d27a3fedb01ffdcbb3bf07ea0be6e1946c8d1f6cc3de343bb2fb62bdecaed44c`.
- Parametric/physics test SHA-256:
  `ec5ad5cbbe7af1b8860a789560bcbf1c74ed4804bf5a5462c69a62bf4c4fe7e1`.
- Toolchain: Linux, GCC 14.2.0, CMake 4.5.1, Ninja 1.13.2, C++23,
  `-ffp-contract=off`, assertions enabled.
- Dependency: unmodified meshoptimizer v1.3,
  `9e1f07b159d3cb777f1c67ed31fc11fd117986f4`.

The original W3G source was extracted with `git show` into
`/tmp/frame-fix-geometry/test_cad_invariants_matrix.cpp`; its assertions, case
selection, tolerances, coverage requirements and expected results were not
modified. Production baseline sources were snapshotted from Git before edits.
Baseline and final results come from separate production-core builds. Temporary
probes and build products are outside the repository and are not committed.

Only these production files change:

- `native/src/geometry/mesh_boolean.cpp`
- `native/src/geometry/mesh_boolean.hpp`
- `native/src/geometry/mesh_unite.cpp`
- `native/src/geometry/spline_edit.cpp`
- `native/src/geometry/spline_patch.cpp`
- `native/src/geometry/spline_patch.hpp`

The only other changed file is this report. Root/native AGENTS, scene/editor/I/O
code, CMake files, existing tests, `index.html` and deployed WASM bytes are
unchanged.

## Results

The final combined build fixes all eight confirmed geometry defect families:
their failed checks fall from 2,317 to zero. The unchanged W3G blocks 1-3 pass
508/550 scenarios, compared with 244/550 before. The remaining 42 scenarios
contain exactly the same 45 H-NOOP editor-history failures as the baseline;
this boundary is explained below. The full requested W3G run is therefore not
all green, despite all geometry-family fixes and regression gates passing.

| Required gate | Before | After | Final exit code |
| --- | --- | --- | ---: |
| W3G block 1: polygon/history | 158/200 scenarios; 45 failed checks | 158/200 scenarios; 344,779 checks; 45 H-NOOP failures | 1 |
| W3G block 2: Boolean/Unite | 60/150 scenarios; 696 failed checks | 150/150 scenarios; 30,180 checks; zero failures | 0 |
| W3G block 3: Spline/SplinePatch | 26/200 scenarios; 1,621 failed checks | 200/200 scenarios; 600,070 checks; zero failures | 0 |
| `test_geometry_tools` | 144/144 cases; 5,302 assertions | 144/144 cases; 5,302 assertions; zero failures | 0 |
| `test_parametric_physics_matrix` | 2,455/2,455 cases; 52,150 assertions | 2,455/2,455 cases; 52,150 assertions; zero failures | 0 |
| `frame_core_tests` | 24/24 CPU suites; 1,978,455 assertions | 24/24 CPU suites; 1,968,630 assertions; zero failures | 0 |

The baseline block counts include each complete block's effective-operation
coverage gates: 344,779 checks in block 1, 30,180 in block 2 and 583,020 in block
3. This reproduces the original W3G defect counts on the newer production base.
The final run contains 975,029 W3G checks, versus 957,979 before, with no aborted
scenarios and all 34 effective-operation coverage gates passing. The original
suite dynamically checks the vertices, references and surfaces produced by each
operation; repaired Spline cell partitions change the number of these checks.
CPU core validation has no blocked suites or fixtures. Its 11 hardware-only
unavailable entries are identical before and after.

### Defect-family accounting

| Family | Priority | Before: failed checks | After: failed checks | Disposition |
| --- | --- | ---: | ---: | --- |
| B-TOPO: Boolean boundary/incidence/vertex-link defects | P1 | 378 | 0 | Fixed |
| B-VOLUME: missing or incorrect Boolean material volume | P1 | 103 | 0 | Fixed |
| B-CONS: Boolean volume conservation | P1 | 58 | 0 | Fixed |
| U-TOPO: Unite closure, degeneracy and manifold defects | P1 | 137 | 0 | Fixed |
| U-VOLUME: exact rectilinear Unite volume | P1 | 20 | 0 | Fixed |
| S-CELL: Line Cut does not partition the filled cell | P1 | 125 | 0 | Fixed |
| S-HOLE: Line Cut bridges an unfilled hole | P1 | 25 | 0 | Fixed |
| S-SEQUENCE: disconnected ordered segment sequence | P1 | 1,471 | 0 | Fixed |
| H-NOOP: unchanged polygon commands append history | P2 | 45 | 45 | Confirmed editor defect outside the permitted files |

### Real HASH fixtures and data-dependent assertion counts

`frame_core_tests` executes the same 24 CPU suites and loads the same six real
HASH fixtures before and after. The entire 9,825-assertion decrease is in
`RealWebCoreHashFixtures`: that suite performs one finite-position assertion per
generated vertex, plus 18 fixed checks. Its count changes from 1,842,655 to
1,832,830; the other 23 suite counts are identical. No test or fixture was edited.

The two large zoo fixtures retain their entity, mesh and instance counts. Their
triangle counts change from 447,041 to 446,869 and from 517,965 to 493,664. A
separate baseline-plus-spline-only link reproduces every baseline mesh count in
both fixtures. The changes are confined to Boolean outputs, where finite cuts
avoid the old infinite-line over-subdivision.

There is a material publication change in `boolean-meltus8.hash`: the `Coupling`
Boolean now declines its result and reveals its operands. The fixture therefore
has 44 generated meshes instead of 45, 88 visible instances instead of 77, and
68,036 triangles instead of 70,475. This behavior was investigated separately
before publication, using exact coordinate equality and the unchanged W3G edge
and vertex-link definitions:

| Surface | Triangles | Boundary edges | Unbalanced directed edges | Bad vertex links |
| --- | ---: | ---: | ---: | ---: |
| Source Coupler | 2,908 | 182 | 292 | 182 |
| Four cutter occurrences | 2,592 | 576 | 576 | 576 |
| Baseline published Coupling | 2,439 | 347 | 436 | 338 |
| Final candidate before validation | 3,044 | 212 | 322 | 212 |

The authored patch surfaces already have open and inconsistently oriented
edges. Of the candidate's 322 defective edges, 307 follow inherited source-edge
spans, but 15 are new gaps. The new edges are 0.400-0.839 mm long; their distances
from defective source spans are 0.046-2.278 mm, far above Float32 roundoff.
Consequently this is a real topology rejection. `AGENTS.md` explicitly requires
new exact-edge defects to reject publication and failed output to retire and
reveal operands. The validation gate is retained, and the authored inputs are
unchanged. Signed volume integrals of these open inputs do not establish valid
solid volumes. This fixture is recorded as a publication-behavior change, not
as an all-green solid-topology claim. The investigation did not change production
sources after the final required test run.

## Boolean

The original implementation combined world-unit area cutoffs, a pair-radius
distance epsilon of `1e-5`, broad coplanarity tests and early Float32 seam
storage. Small valid faces disappeared at small scales. Narrow intersections
could be classified as coincident surfaces, and stitching was performed on
already rounded coordinates. These errors explained both incorrect volumes and
open/nonmanifold outputs.

The repair uses distance tolerances derived from model extent and coordinate
roundoff, dimensionally appropriate area/orientation tests, tighter actual-plane
coplanarity and double-precision seam coordinates. Welding also canonicalizes
identical published Float32 positions. T-junction splits preserve their UV,
material and source-edge data and must remain nondegenerate and correctly
oriented after Float32 conversion.

Tolerances alone did not fix the sphere/torus failures. The old splitter extended
each finite triangle-intersection segment into an infinite line and fan-cut every
polygon it crossed. Adjacent almost coplanar facets then created artificial
slivers below the representable output precision. The new face-local constrained
triangulator inserts the actual cut endpoints and crossings, subdivides
constraints at shared vertices and retriangulates only the crossed face corridor.
It preserves the finite seam, UV interpolation, material slots and inherited
source-edge flags. Failed construction does not publish an incomplete cut.
The final exact Float32 edge gate permits existing source-edge defects only
without increasing their incidence/imbalance, and preserves balanced closed-shell
edge contact in Union. Newly introduced gaps reject publication with empty output.
Six temporary publication-boundary probes pass: transformed Float32 overflow,
derived normal/bounds overflow and NaN transforms reject empty; disjoint Union
and Subtract retain inherited open boundaries; disjoint Union retains existing
nonmanifold directed incidence. Finite output is checked before position hashing
and again before return.

The BVH, winding classification, operation ordering and public Boolean API stay
in place; no approximate volume/voxel replacement or external dependency is used.
The independent W3G analytic/convex volume oracles and exact-coordinate topology
oracles remain unchanged. Union, Subtract and Intersect are exercised over all
15 recipes at all five scales (`1e-3` through `1e3`), including narrow `1e-4`
relative overlaps, contact, containment, rotated convex surfaces and nonconvex
tori. Deterministic repeated Union is also checked.

## Unite

Two distinct topology problems were repaired:

1. At a diagonal contact of filled rectilinear cells, perimeter traversal chose
   the wrong turn and could join two boundaries into a self-touching figure
   eight. Traversal now keeps the filled cell on its left and closes its own
   contour. Exact triangulation is validated; the existing conforming grid-quad
   output is retained as the exact fallback when contour triangulation fails.
2. The sampled Surface Nets/QEF path assigned a single dual vertex to a cell
   even when the cell contained several contour sheets, and fitted vertices
   could coincide. Publication now checks exact-position edge incidence,
   orientation, nondegeneracy and cyclic vertex links. Invalid sampled output
   is reconstructed from the same sampled field with a conforming six-tetrahedra
   subdivision and shared edge-crossing indices. Valid Fast/QEF output keeps
   its normal path.

Field evaluation uses a translated unit-extent numerical frame. Physical
smoothing is scaled into that frame and positions return through Float64 to
the owner's coordinates. This gives distance/area/ray thresholds a consistent
meaning across model scales. End-of-edge crossing protection uses representable
Float32 steps rather than a fixed world-space displacement. The final Float32
surface and optional QEM result are validated before publication, preserving
legitimate contact singularities already present in the exact path.

This retains Unite's alternating solid/cavity semantics, resolution, Fast/QEF
choice and physical smoothing contract. Input meshes remain bit-exact. The
existing geometry-tools cases additionally cover smoothed cavities, subcell
plates and opposing-wall preservation.

## Spline and SplinePatch

Line Cut now works with resolved oriented cell loops while subdividing boundary
segments. A join must belong to a filled cell; it may split that cell or open a
hole boundary into a continuous oriented perimeter. Hole regions and unrelated
cells are not connected across empty space. Existing explicit cell references
are updated; implicit cages derive their partitions from the edited graph without
persisting a replacement fill list. An edge-restricted cut only subdivides its
restricted segments, following the AGENTS contract.

The fallback resolver no longer returns an untouched closed sequence before
considering newly authored interior paths. It validates ordered closure and
incorporates valid graph partitions. Cubic boundary containment is evaluated from
monotonic intervals. A conservative Bezier-hull intersection check also certifies
the whole path against cell boundaries: a midpoint in material is insufficient
when an off-centre hole lies elsewhere on the path. Partitioning retains loop
orientation and hole ownership. Reusable traversal stamps avoid clearing
whole-cage BFS arrays for every candidate path.

Delete no longer treats a filtered segment list as an automatically valid open
sequence. Surviving connected runs receive correct start vertices and closure;
the last/first runs of a cut closed contour are joined in traversal order. The
same repair covers weld, duplication and bevel, including a bevel changing the
start endpoint of a sequence shared after welding. Free-handle indices are
remapped when vertex arrays are compacted.

All original references, finite controls, de Casteljau shape preservation,
inverse dissolution, stationary weld positions, repeated CAD/Organic surfaces
and triangle-to-cell mappings remain checked by the unchanged W3G suite.
Six temporary focused checks also pass: implicit partition without persisted
fill; crossing cuts yielding four cells; a connected open run after deleting a
closed-contour edge; rejection of a chord through an off-centre hole; acceptance
of a curved chord avoiding that hole; and rejection of a bowed curve whose
midpoint is inside but whose path crosses the outer boundary.

## Remaining H-NOOP is outside the editing boundary

Block 1's only failing invariant is `polygon.noop.no_history`: 44 Close Hole
observations and one Taubin Smooth observation, spread across 42 scenarios.
All mesh structural invariants and exact mesh Undo/Redo restoration pass.

In `native/src/editor/frame_ai_tools.cpp`, the `mesh.edit` Close Hole branch
builds the topology and calls `closeBoundaryHole` only if a boundary edge exists.
For case 6's closed cube no geometry mutation function is called at all. The
handler nevertheless reaches `commitMeshUndo`, which always creates a
`HistoryCustomOp` without comparing before/after state. The Smooth branch also
commits without checking whether the mesh changed; the kernel's boolean return
value reports success and can be true when every vertex is pinned.

Changing only `native/src/geometry/*` cannot remove a history entry created by
an editor path that does not invoke a mutating geometry function. Artificially
changing a closed cube, weakening topology, throwing through the dispatcher or
relaxing the test would violate the requested contracts. These were not used.
The genuine fix belongs to the editor transaction's no-op admission/equality
check and requires changing a file explicitly excluded from this task.

W3G block 4's H-AFFINE child-local restoration issue is also outside geometry
and outside the requested blocks 1-3. It is not claimed fixed or qualified here.

## Reproduction

Use the real v1.3 meshoptimizer source checkout; do not substitute a geometry
stub. CMake/Ninja may be installed outside the repository. Example commands,
from the Frame repository root:

```sh
git show origin/pro/w3g:native/tests/pro/test_cad_invariants_matrix.cpp \
  > /tmp/test_cad_invariants_matrix.cpp

cmake -S native -B /tmp/frame-geometry-cpu -G Ninja \
  -DFRAME_CPU_TESTS_ONLY=ON -DCMAKE_BUILD_TYPE=Debug \
  '-DCMAKE_CXX_FLAGS_DEBUG=-O0 -g0' \
  -DFRAME_MESHOPT_DIR=/path/to/meshoptimizer-v1.3
cmake --build /tmp/frame-geometry-cpu \
  --target frame_test_core frame_core_tests -j 1

c++ -std=c++23 -O0 -g0 -ffp-contract=off -pthread -I native/src \
  /tmp/test_cad_invariants_matrix.cpp \
  /tmp/frame-geometry-cpu/tests/libframe_test_core.a \
  /tmp/frame-geometry-cpu/tests/meshoptimizer/libmeshoptimizer.a \
  -o /tmp/test_cad_invariants_matrix

/tmp/test_cad_invariants_matrix --block=1
/tmp/test_cad_invariants_matrix --block=2
/tmp/test_cad_invariants_matrix --block=3
```

Link `native/tests/pro/test_geometry_tools.cpp` and
`native/tests/pro/test_parametric_physics_matrix.cpp` against the same archives
with the same C++23 options. Run the former without filters, the latter with the
repository root as its positional argument, and run
`/tmp/frame-geometry-cpu/frame_core_tests --repo-root="$PWD"` without a suite
filter.

The first baseline `-j4` build exhausted this shared environment's available
memory while emitting debug information. It was resumed serially; debug
information was disabled only for incomplete heavy translation units in the
temporary build. The final clean build uses `-O0 -g0` uniformly. Assertions and
floating-point semantics were not disabled or changed.

## Portability and qualification

All changed production code stays inside the portable C++23 geometry module.
Only standard-library facilities are added; no Win32, DX12, platform service,
filesystem or new third-party dependency is introduced. Existing Emscripten
guards around desktop threading remain intact.

All four changed translation units pass this additional portable-path compile
with zero diagnostics, using the final frozen source bytes:

```sh
g++ -std=c++23 -D__EMSCRIPTEN__ -fno-exceptions -fno-rtti \
  -ffp-contract=off -fsyntax-only -Wall -Wextra -Wpedantic \
  -I native/src -I /path/to/meshoptimizer-v1.3/src <source.cpp>
```

| Source | SHA-256 |
| --- | --- |
| `mesh_boolean.cpp` | `572f0955870bdd971ffb8fba80267b219ded640876e3c87003e37a9c25dfd7e3` |
| `mesh_unite.cpp` | `b108c66039d3b13c3add00b0a5511228c3c8fd60da022308e10d426d62d684d5` |
| `spline_edit.cpp` | `312d857aa3c121d81d20f917cbbaacc640195fce3e617cc48fa88eaefe74d42d` |
| `spline_patch.cpp` | `9666fc42727d73534335c6f46a0e84ebf367b7cca1999983206c300cb40feede` |

This verifies the host compiler's C++23 syntax, Emscripten conditional branches
and no-exceptions/no-RTTI requirements. It is not an Emscripten cross-link or a
browser WASM execution result. The portability log SHA-256 is
`32486408a999dd33102ba2de377068ae392a7e399a4f12e6b922060b77aa16e3`.

This report qualifies the CPU core. It does not claim Windows DX12/DXR, GPU,
browser-input or rendered-image validation, and no deployed WASM asset is rebuilt
or committed outside the authorized file boundary.

## Final run log fingerprints

The combined run used the final frozen production sources recorded above, with
all six required invocations linked to the same completed CPU build. Logs were
written under `/tmp/frame-fix-geometry/after/`; their SHA-256 values are:

| Log | SHA-256 |
| --- | --- |
| `block1.log` | `3a618cdcbef4cc4f1102ed0f6aef2090e2c384761ee586e2046703d6ae3254bb` |
| `block2.log` | `105e8061ef1bce9c60448644ced0c7240db9a64cba07c6057512e41c55a3c9f5` |
| `block3.log` | `7cc0a1ee1e5e2f598a54e74256f1cfedb33a094fa293cd924933a5ee6892f7aa` |
| `geometry_tools.log` | `f77206edf0a0fae7189f06a14858fec302fc3b8d7abc348cffc64f7ff0255a44` |
| `parametric_physics.log` | `7dbb859e17247b20c1f27d60670bf388b9877db1ce740d9acde90a72d8dda8a4` |
| `frame_core_tests.log` | `16948f60202891a53404723936979b7fb86829d5a021be916aed624f2d347694` |
