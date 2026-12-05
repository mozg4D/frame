# Pro W1B — portable geometry accuracy tests

## Result

Implemented the standalone C++23 suite in
[`native/tests/pro/test_geometry_tools.cpp`](../native/tests/pro/test_geometry_tools.cpp).
The final integrated run on **2026-12-05** executed **144 cases**:

- **116 cases passed; 28 cases failed.**
- **5,187 assertions passed; 100 assertions failed; 5,287 assertions executed.**
- The executable returned **1**, intentionally exposing the active contract failures below.
- Compilation with `-Wall -Wextra -Wpedantic -Werror` emitted **zero diagnostics**.
- Observed suite runtime was **1.314 seconds** in this environment; this is a measured run, not a performance guarantee.
- The five existing focused geometry suites passed **5/5**.

Only this report and the new test translation unit are task changes. No production
source, existing test, `CMakeLists.txt`, or `index.html` was edited. The tests are
not registered with CTest because changing CMake was outside the requested scope.
Build products and the required meshoptimizer checkout are ignored build dependencies.

| Group | Cases passed | Cases failed | Assertions passed | Assertions failed |
| --- | ---: | ---: | ---: | ---: |
| Independent oracle controls | 2 | 0 | 25 | 0 |
| Polygon modeling / crease normals | 20 | 6 | 1,451 | 24 |
| Spline editing | 22 | 7 | 1,105 | 54 |
| CAD generators | 19 | 8 | 531 | 8 |
| Retopology / remeshing / slicing | 13 | 4 | 288 | 8 |
| Unite | 16 | 2 | 270 | 4 |
| UV tools | 24 | 1 | 1,517 | 2 |
| **Total** | **116** | **28** | **5,187** | **100** |

The 28 failing cases include parameterized reproductions of the same defects;
they do not imply 28 unrelated root causes. None is skipped, marked expected-fail,
or converted into a passing characterization of incorrect behavior. Nonfatal
checks collect discrepancies, while failed prerequisites abort only their own case.
Assertions remain active under `NDEBUG`.

## Revision and toolchain

| Item | Tested value |
| --- | --- |
| Frame production revision | `32235a449e74bd09ef82fb9ba985c4cacce64327` |
| Environment | Linux, portable CPU core; no Windows, DX12, or GPU execution |
| Compiler | GCC / G++ `14.2.0` (`Debian 14.2.0-19`) |
| Language | C++23 |
| CMake | `4.5.1` |
| CPU library configuration | Release, `FRAME_CPU_TESTS_ONLY=ON`, coverage instrumentation off |
| meshoptimizer | tag `v1.3`, commit `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` |
| Test source SHA-256 | `d27a3fedb01ffdcbb3bf07ea0be6e1946c8d1f6cc3de343bb2fb62bdecaed44c` |

The requested `native/tests/build_cpu.py` clean build completed with a **PASS**
build receipt. CMake was absent from the initial `PATH`; the successful invocation
used the script's existing `CMAKE` environment override:

```bash
CMAKE=/workspace/scratch/9d4bb54230bf/frame/native/build/cpu/build-tools/cmake/data/bin/cmake \
  python3 native/tests/build_cpu.py
```

The new standalone test file was added after the clean core build completed.
The receipt certifies the core build inputs and existing executables; the source
hash above identifies the separately compiled test translation unit.

## Reproduce

Run from the Frame repository root. On a machine with CMake on `PATH`:

```bash
# Only if the dependency is absent:
git clone --branch v1.3 --depth 1 https://github.com/zeux/meshoptimizer.git \
  native/third_party/meshoptimizer

python3 native/tests/build_cpu.py

g++ -std=c++23 -O2 -g -Wall -Wextra -Wpedantic -Werror -ffp-contract=off \
  -I native/src native/tests/pro/test_geometry_tools.cpp \
  native/build/cpu/tests/libframe_test_core.a \
  native/build/cpu/tests/meshoptimizer/libmeshoptimizer.a \
  -pthread -o native/build/cpu/tests/test_geometry_tools

native/build/cpu/tests/test_geometry_tools
```

The last command currently returns **1**. The successful compiler invocation
and failing test run are separate outcomes. No assertion requires an unoptimized
or Debug test executable to remain enabled.

The runner supports deterministic case selection and listing:

```bash
native/build/cpu/tests/test_geometry_tools --list
native/build/cpu/tests/test_geometry_tools --filter=spline/
native/build/cpu/tests/test_geometry_tools --filter=retopology/qem_max_deviation_1x
native/build/cpu/tests/test_geometry_tools --filter=cad/lathe_X_90
```

`--filter` performs a substring match; a filter matching no cases returns **2**.
All fixtures are authored in the test file and require no external model files.

## Independent oracles and tolerances

1. **Volume and area:** direct triangle tetrahedral signed-volume sums and
   cross-product areas, using double arithmetic and long-double accumulation.
   Expected results come from analytic boxes, prisms, sectors, cylinders,
   frusta, toroidal tubes, square offsets, and integrated fillet cross-sections.
   Positive signed volume alone is never used as a substitute for consistent winding.
2. **Topology:** an independent exact Float32 position map identifies shading
   and UV aliases. It counts directed and undirected edge incidences,
   non-manifold vertex links, face-connected components, degenerate faces,
   orphan aliases, and Euler characteristic. It does not call
   `LogicalMeshTopology` as its correctness oracle and does not epsilon-weld
   output before asserting closure. The production logical-topology API is
   used only to address selected components and to cross-check logical counts.
3. **Normals:** geometric cross products, outward/inward hemisphere tests,
   unit-length checks, and closed-form two-face hinge normals. The nominal
   44-degree fixture has an actual Float32 angle of approximately
   `44.0000016536794` degrees, so that single control establishes behavior at
   representational precision. The failing probes measure
   `44.0001006890405` and `44.0004992028065` degrees, well above coordinate roundoff.
4. **Splines:** an independent long-double Bernstein evaluator samples 20
   global parameters for each of five de Casteljau split positions, with
   `1e-9` positional tolerance. Independent graph traversal verifies sequence
   order and oriented cell loops; line offsets, polygon areas, cubic fillet
   midpoints, tangency, and handle vectors provide analytic editing checks.
5. **QEM deviation:** brute-force point-to-triangle distance, checked first
   against analytic interior, edge, vertex, degenerate-triangle, and box probes.
   Barycentric samples in both directions produce witnesses. Sampling does
   **not** certify a continuous Hausdorff upper bound, but a single witness
   exceeding `maxDeviation` definitively disproves that bound.
6. **UVs:** independent charts join complete edges by exact `(position, UV)`
   endpoint identities. Double-precision triangle clipping detects positive-area
   overlap. Analytic planar scale, physical box projection area, angular
   coordinates, and per-triangle signed-area determinants check projection,
   transformation, density, and packing. Cylindrical/spherical seam repair may
   produce U outside `[0,1]`; unit-square bounds apply to packed UVs.
7. **Curved surfaces:** tolerances explicitly include the four-cubic circle's
   radial approximation and tessellation chord error. Lathe volume is also
   checked against the exact inscribed polygon-sector volume
   `N * r^2 * h * sin(theta/N) / 2`. For an eight-segment quarter-circle fillet,
   the integrated inset error is bounded by
   `b^2 * (pi/4 - 4*sin(pi/16))`, multiplied by an upper bound on the derivative
   of cross-sectional area. Flat geometry uses tight absolute tolerances.
8. **Smoothed Unite:** positive smoothing intentionally changes the sharp
   analytic surface. Explicit engineering volume budgets are 5% for simple
   solids, 3% for the cavity fixture, and 10% for the resolved thin wall, with
   separate manifold, winding, normals, and wall-thickness checks. These are
   consistency budgets, not exact analytic solutions of the smoothing filter.

The oracle controls deliberately remove, duplicate, and flip box triangles to
verify that boundary, non-manifold, orientation, and signed-volume checks fail
for the corresponding geometric corruption.

## Coverage of the requested workflows

| Area | Implemented geometric checks |
| --- | --- |
| Face Extrude | Perimeter-only walls across adjacent selected triangles; no diagonal interior wall; closed incidence; exact volume/area; custom oblique offset; cap selection; inherited materials; distinct cap UV seams |
| Edge Extrude | Two triangles per boundary edge; translated frontier; area; oriented adjacency; same geometry with permuted vertex IDs |
| Bridge / Close Hole | Four `bridgeEdges` calls joining two square boundary loops into a box; boundary validation; open-box cap area/volume/normals; UV/material preservation; repeated Close Hole no-op |
| Delete / Connect | Vertex, edge, face, and all-face deletion with orphan cleanup and retained corner attributes; reflected, nonuniformly scaled Connect with outward winding, UV corner reversal, and shared/global material-palette remapping |
| Polygon Auto-Weld | Near and exactly coincident single-vertex welds; stationary destination; degenerate/orphan removal; surviving UV/material preservation; outside-tolerance no-op |
| Soft Selection / creases | Folded-strip geodesic distance, monotonic cosine weights, exact zero beyond radius, disconnected nearby geometry, zero radius; 0/43.999/44/44.0001/44.0005/44.001/45/90-degree hinges; alias rejoin and resplit |
| Spline subdivision / handles | Five exact split positions with 20 samples each; reversed cell references; Hard, Soft, Equal, mirrored and broken handles, branch directions and lengths |
| Spline topology tools | Outline with/without rings; square offset and annulus area; Bevel geometry and sequence/cell updates; shared-rail segment extrusion; degree-two dissolve, split reversal, adjacent deleted runs, closed loops, explicit cuts; stationary Auto-Weld and coincident/distinct spans |
| Extrude CAD | Square plus circular through hole; signed volume, area, genus and normals; negative depth; oblique/reversed custom directions; all four independent front/back flat/round fillet combinations; unequal radii; holed fillets; disabled-cap behavior |
| Lathe CAD | X/Y/Z at 90/180/360 degrees; exact pole counts; logical vertices and triangle counts; polygon-sector volume; partial cap orientation; cap-disabled control |
| Sweep CAD | Circular cylinder and tapered frustum; sufficiently sampled full twist/taper; single-span twist regression; quarter arc; closed toroidal loop with full twist and optional taper |
| Retopology | Deterministic QEM 1x/10x geometry/area/volume invariance; `maxDeviation` at both scales and after smoothing; exact box and curved-surface isotropic reprojection; flat and Loop 1-to-4 subdivision; closed tetrahedron Loop weights |
| Taubin / Plane Slice | Fixed boundaries and exact spectral response; axis-aligned half volumes; oblique central half volume/area/cap; off-origin cut; both halves retained |
| Unite | Fast and QEF modes; exact and smoothed disjoint, overlapping, nested-cavity, resolved-wall and subcell-wall fixtures; inward cavity normals and independent solid-angle occupancy; manifold edges/vertex links |
| UV | All eight dispatcher variants; finite coordinates and invariant 3D geometry; exact planar/box/angular mapping; six offset/rotation/anisotropic-scale/flip determinants; Smart Unwrap density and bounds; shelf bounds, overlap, relative area, and continuity across shading aliases |

The native API names corresponding to the request's `taubinSmooth` and
`planeSliceMesh` are `cad::smoothMeshTaubin` and `cad::sliceMeshWithPlane`.
There is a pairwise `bridgeEdges` API, so the complete two-loop bridge fixture
joins its four corresponding boundary pairs explicitly.

## Active polygon failures — 6 cases, 24 assertions

Case names below use the `mesh/` prefix.

| Case(s) | Expected | Observed discrepancy |
| --- | --- | --- |
| `face_extrude_preserves_distinct_cap_corner_uvs` | Moving two adjacent top triangles retains each authored UV corner, including their seam | Two shared cap corners acquire the first triangle's UVs; four scalar UV assertions fail. For example, U `0.33` becomes `0.22`. The perimeter, volume, and materials pass. |
| `edge_extrude_boundary_winding_original` | A unit sheet extended along its bottom boundary has coherent +Z winding | One same-direction shared edge and two reversed new triangles. The equivalent fixture with permuted vertex IDs passes, exposing orientation dependence on sorted logical IDs. |
| `bridge_two_boundary_loops_closed_box` | Four bridges close a translated unit box with volume 1 and coherent outward winding | Eight shared edges have matching direction; signed volume is `0.3333333333333333` instead of 1. Surface area and undirected closure alone pass. |
| `bridge_rejects_nonboundary_edges` | Two interior face diagonals are rejected without changing the box | Returns 2 added triangles, changes the mesh, and produces four non-manifold edges and four invalid vertex links. Area becomes `7.414213562373095` instead of 6. |
| `crease_44_strict_angle_44.0001`, `crease_44_strict_angle_44.0005` | Above-threshold hinge splits two shared shading aliases while retaining four logical vertices | Output has four aliases instead of six and smoothed edge normals. `cosThresh - 1e-5` in crease comparison explains the allowance above 44 degrees. The 44.001/45/90-degree controls split correctly. |

The polygon failures are deterministic, with hand-authored triangle fixtures.
Source review confirms cap UV merging through one new vertex per logical ID,
Edge Extrude/Bridge winding derived from sorted IDs rather than incident faces,
and missing boundary-incidence validation in Bridge. No fixes were applied.

## Active spline failures — 7 cases, 54 assertions

Case names below use the `spline/` prefix.

| Case(s) | Reproducer and expected behavior | Observed discrepancy |
| --- | --- | --- |
| `outline.square_detached_offset`, `outline.square_connected_offset_and_annulus` | Offset `[-1,1]^2` outward by `0.25`; sides at ±1.25, area 6.25, connected strip area 2.25 | Sides at ±`1.176776695296637`: actual normal offset `0.176776695296637`. Outer area `5.539213562373096`; strip area `1.539213562373096`. Corner bisectors lack the miter correction. |
| `bevel.preserves_closed_sequence_and_source_cell` | Beveling one square corner adds a fifth segment and updates the closed sequence and cell loop | Both retain four references and fail oriented endpoint traversal. The separate analytic fillet position/tangency case passes. |
| `delete.degree_two_inverts_verified_de_casteljau_split` | Split the asymmetric spatial cubic at 0.37, then dissolve the inserted knot; restore the curve within `1e-9` | Outer handle errors `2.5231480337070993` and `1.3669985369414261`; maximum of the 20 sampled point errors `0.9069187267915587`. Exact subdivision itself passes. |
| `delete.adjacent_degree_two_run_keeps_connected_chain` | Delete the three interior vertices of a five-vertex line; retain one span between surviving endpoints | Leaves zero spans. |
| `delete.degree_two_closed_sequence_remains_closed` | Dissolving a square corner retains the closed three-edge sequence | The graph remains closed but the sequence's `closed` flag becomes false. |
| `auto_weld.coincident_span_keeps_stationary_span` | Weld the moved endpoint of a duplicate span onto the stationary endpoint; retain the stationary span alone | Two coincident spans remain. Stationary position and the separate distinct-curved-span preservation control pass. |

## Active CAD failures — 8 cases, 8 assertions

Case names below use the `cad/` prefix.

| Case(s) | Reproducer | Observed discrepancy |
| --- | --- | --- |
| `extrude_hole_reversed_custom_direction` | Square side 4, circular hole radius 0.6, positive depth 2.5, no bevel, `customDir={0,0,-1}` | Signed volume **−37.1722803344** instead of **+37.1725666118**, tolerance `0.0028274334`. The solid is consistently inward. Negative-depth and oblique-positive-direction controls pass. |
| `lathe_X_90_pole_weld_and_caps`, `lathe_X_180_pole_weld_and_caps`, `lathe_Y_90_pole_weld_and_caps`, `lathe_Y_180_pole_weld_and_caps`, `lathe_Z_90_pole_weld_and_caps`, `lathe_Z_180_pole_weld_and_caps` | Closed cylinder profile, radius 1.25, height 3, 96 revolution segments, partial caps enabled | Every case has **6 same-direction shared edges** at the partial caps. Pole welding, counts, undirected closure and polygon-sector volumes pass. All 360-degree controls pass. |
| `sweep_circle_single_straight_span_twist_preserves_volume` | Radius 0.4, straight height 3, `twistDeg=180`, `pathSubdiv=64`, one authored path span | Signed volume **0.5027057094** versus **1.5079644737**, tolerance `0.0030159289`: approximately one-third of the cylinder. The span is emitted with only two rings despite the twist. The separate 128-span full-twist/taper control passes. |

The partial-Lathe cases demonstrate why volume and undirected edge counts alone
cannot certify orientation: caps lying in radial planes can contribute zero to
the volume sum while retaining incorrect winding.

## Active retopology failures — 4 cases, 8 assertions

| Full case name | Reproducer | Observed discrepancy |
| --- | --- | --- |
| `retopology/qem_max_deviation_1x` | Independently authored irregular 128-triangle octasphere; ratio 0.25, `maxDeviation=0.035`, hard-edge preservation off | Output→input sampled distance **0.041381**; input→output **0.042932**. Both exceed the hard bound. |
| `retopology/qem_max_deviation_10x` | Same geometry and bound scaled by 10; `maxDeviation=0.35` | Forward **0.413813**; reverse **0.429321**. The violation scales with the model. |
| `retopology/qem_max_deviation_after_smoothing` | Same fixture; ratio 0.4, bound 0.002, three smoothing iterations, hard-edge preservation off | Final forward **0.053937**; reverse **0.080391**. The hard bound is not maintained after smoothing. |
| `retopology/plane_slice_oblique_central_half` | Cube `[-1,1]^3`; plane `x+y+z=0`; retain positive half and cap | Volume 4 and area `12+3*sqrt(3)` pass, but exact topology has **20 boundary edges and 2 face-connected components**. The cap seam is disconnected. |

QEM witness points at 1x are approximately `(-1.220098, 0.114837, 0.218828)`
for the forward check and `(0.976988, 0.522604, 0.105921)` for the reverse check.
The executable prints witnesses for both scales. The passing scale-invariance
case establishes normalized geometry/area/volume agreement for this deterministic
fixture and its stated tolerances; it is not a universal scale-invariance proof.

For the slice, a **diagnostic copy only** merges positions to fixed representatives
within `2e-6` (one millionth of the fixture's longest dimension). It removes the
boundary edges and restores one component; maximum movement is
`1.490116119e-7`. This isolates Float32 seam mismatch. The original, unmerged
output still fails the exact topology assertions.

### Taubin qualification

Both Taubin cases pass their independent mathematical expectations. A default
lambda/mu pair on the regular tetrahedron scales each vertex by
`q=(1-4*0.45/3)*(1+4*0.47/3)=0.6506666667`, leaving a volume fraction
`q^3≈0.275471`. Therefore the header's "volume-preserving" description is not
an exact conservation guarantee. The suite verifies the true spectral response
and fixed-boundary behavior rather than asserting impossible exact conservation.

## Active Unite failures — 2 cases, 4 assertions

`unite/smoothed_subcell_opposing_wall_fast` and
`unite/smoothed_subcell_opposing_wall_qef` use a **2 × 2 × 0.01** plate,
`resolution=24`, `smoothing=0.002`, and `optimize=0`.

Both modes return **false and an empty mesh**, although the smoothing support is
below half the wall thickness. This plate is thinner than a grid cell, but is
large in its other two dimensions. The corresponding zero-smoothing fixture
preserves its analytic area, volume, and manifold topology exactly. A separate
resolved 0.2-thick wall at resolution 48 and smoothing 0.05 passes in both modes.

The other exact and smoothed disjoint/overlap/cavity fixtures pass. Representative
smoothed volumes for Fast/QEF are: disjoint `1.953655/1.968821` versus sharp 2;
overlap `1.516163/1.520845` versus sharp 1.5; cavity `6.989093/6.992650` versus
sharp 7; resolved wall `0.784677/0.791403` versus sharp 0.8. These comparisons
use the declared smoothing budgets above.

## Active UV failure — 1 case, 2 assertions

`uv/pack.shading_aliases_preserve_connected_charts` supplies three rectangular
UV charts. Each rectangle has two triangles whose shared diagonal uses separate
shading aliases but identical positions and UVs.

Independent UV-edge connectivity finds **3 charts before packing and 6 afterward**.
Packing introduces seams across the three continuous diagonals. Production
island extraction uses vertex-index connectivity rather than UV-continuous
geometric edges. Packing bounds and overlap still pass, so those checks alone
would miss the altered chart continuity. All projection, determinant, ordinary
packing, Smart Unwrap density and analytic UV tests pass.

## Existing focused regressions

The following existing CTest suites were run from the same CPU build; all passed:

| Suite | Result |
| --- | --- |
| `native.cpu.CorePolygonModelingAndPrimitives` | PASS |
| `native.cpu.CadInteractiveSplinesAndGenerators` | PASS |
| `native.cpu.CadBooleanAndRetopology` | PASS |
| `native.cpu.CadUvToolsAndAnimationHashRoundTrip` | PASS |
| `native.cpu.FullCoreModelingToolsAndExtraIo` | PASS |

```bash
ctest --test-dir native/build/cpu --output-on-failure \
  -R 'native.cpu.(CorePolygonModelingAndPrimitives|CadInteractiveSplinesAndGenerators|CadBooleanAndRetopology|CadUvToolsAndAnimationHashRoundTrip|FullCoreModelingToolsAndExtraIo)$'
```

No source/branch coverage percentage is claimed: this run adds behavioral and
geometric assertions without coverage instrumentation. It also makes no GPU,
Windows/DX12, sanitizer, or exhaustive-input qualification claim.
