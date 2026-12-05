# Animation and viewport camera fixes

## Scope and source identity

Branch: `pro/fix-animation`, based on `origin/main` at
`258bdf796db74f36435e2bad33ae18a847b524d0` after `git fetch --all` and
`git checkout -B pro/fix-animation origin/main`.

The audited report and the **unmodified** test translation unit were read with
`git show origin/pro/w4c:...`. That branch resolves to
`9be183dd1adf8d8b85ef82050188c338e2c4efa3`. The test's SHA-256 is
`c013b5a42cea1d914bebc4a18f872615496bde2f2346d636318e8874a41f3b40`.
The baseline production source identities match the original w4c report even
though its recorded main commit predates this branch's main commit.

Only these production files are changed:

- `native/src/scene/animation.hpp`
- `native/src/scene/animation.cpp`
- `native/src/scene/viewport_camera.hpp`
- `native/src/scene/viewport_camera.cpp`

This report is the only other changed repository file. Test sources, CMake files,
`scene_store.cpp`, `hash_codec.cpp`, `command_bus.cpp`, the Windows host, geometry
code, `index.html`, and shipped WASM binaries are not modified. The borrowed test,
additional review probes, dependency checkout, build trees and logs are temporary
files outside the repository. No assertions are disabled or marked as expected
failures.

## Verification

The unchanged baseline was built and run in a separate detached checkout before
testing the fixes. Both builds use the real `frame_test_core`, GNU C++ 14.2.0,
CMake 4.5.1, and meshoptimizer v1.3 at
`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`.

| Check | Baseline | Fixed branch |
| --- | --- | --- |
| Original w4c animation/rigging matrix | 142/160 PASS; 18 FAIL; 34,769 assertions; 149 failed assertions; exit 1 | **154/160 PASS; 6 external FAIL; 34,769 assertions; 40 failed assertions; exit 1** |
| `test_scene_workflows.cpp` | 90/90 PASS; 126,752 assertions; exit 0 | **90/90 PASS; 126,752 assertions; 0 failures; exit 0** |
| `frame_core_tests` | 24 CPU suites PASS; 1,978,455 assertions; exit 0 | **24 CPU suites PASS; 1,978,455 assertions; 0 failures; exit 0** |
| Additional camera probe | 2,376 failed checks | 5,915 checks; 0 failures |
| Additional animation regression probe | Not used to replace w4c | **10/10 PASS; 2,441 assertions; 0 failures; exit 0** |
| Additional extreme-time numerical probe | Concrete review failures reproduced before their fixes | **15/15 PASS**, including overflow-duration handles and stationary-endpoint inversion |
| GNU C++23 warning-enabled syntax checks for both changed translation units | Not required | PASS, no warnings |
| Portable `__EMSCRIPTEN__` preprocessing/syntax check | Not required | PASS, no warnings |

The CPU core runner explicitly excludes 11 Windows/hardware blocks and has zero
blocked CPU fixtures. Those exclusions are not hardware passes. Direct em++/WASM
target compilation and Windows Look-Through/input/rendering tests were unavailable
in this Linux environment; the portable syntax check is not a substitute for
those executions.

All 12 previously failing in-scope w4c cases now pass. The six remaining failures
are cases **126, 127, 128, 131, 137 and 153**, with respectively **3, 3, 5, 24, 4 and
1** failed assertions. The same 34,769 assertions execute before and after the
fixes. Supplemental probes do not alter this original aggregate result.

The final CMake build includes the header/layout changes in every dependent
translation unit. After the two final numerical review fixes, `animation.cpp`
was incrementally rebuilt and all executables relinked before their final runs.
All 76 recorded build inputs remained unchanged through final verification.
Standalone test compilation and the changed-file syntax checks produced no
warnings; unchanged core warnings remain unchanged.

Initial Release compilations exhausted the available compiler RAM with `-O3`,
including at parallelism 1. Both successful baseline and fixed builds therefore
use the same `-O2 -DNDEBUG --param ggc-min-expand=10 --param ggc-min-heapsize=32768`
flags and parallelism 1. These GCC garbage-collection options bound compiler
memory; no production algorithms or test assertions are replaced. The standard
CMake core target also applies `-ffp-contract=off`.

### Reproduction

From the repository root, with CMake on PATH:

```bash
mkdir -p /tmp/pro-fix-animation
git show origin/pro/w4c:native/tests/pro/test_animation_rigging_matrix.cpp \
  > /tmp/pro-fix-animation/test_animation_rigging_matrix.cpp

git clone --depth 1 --branch v1.3 https://github.com/zeux/meshoptimizer.git \
  /tmp/pro-fix-animation/meshoptimizer

cmake -S native -B /tmp/pro-fix-animation/build \
  -DFRAME_CPU_TESTS_ONLY=ON \
  -DFRAME_MESHOPT_DIR=/tmp/pro-fix-animation/meshoptimizer \
  -DCMAKE_BUILD_TYPE=Release \
  '-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG --param ggc-min-expand=10 --param ggc-min-heapsize=32768'
cmake --build /tmp/pro-fix-animation/build --target frame_core_tests --parallel 1

c++ -std=c++23 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off \
  -I native/src /tmp/pro-fix-animation/test_animation_rigging_matrix.cpp \
  /tmp/pro-fix-animation/build/tests/libframe_test_core.a \
  /tmp/pro-fix-animation/build/tests/meshoptimizer/libmeshoptimizer.a \
  -pthread -o /tmp/pro-fix-animation/test_animation_rigging_matrix

c++ -std=c++23 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off \
  -I native/src native/tests/pro/test_scene_workflows.cpp \
  /tmp/pro-fix-animation/build/tests/libframe_test_core.a \
  /tmp/pro-fix-animation/build/tests/meshoptimizer/libmeshoptimizer.a \
  -pthread -o /tmp/pro-fix-animation/test_scene_workflows

/tmp/pro-fix-animation/test_animation_rigging_matrix --json
/tmp/pro-fix-animation/test_scene_workflows
/tmp/pro-fix-animation/build/frame_core_tests --repo-root="$PWD"
```

The full w4c matrix must continue returning exit 1 until the six external cases
below are fixed in their owning files. Do not mask that status to publish a green
aggregate result.

## Fixes in the permitted files

| W4C defect | Original cases | Change |
| --- | --- | --- |
| W4C-02, first-key Undo | 121 | Capture the affected unkeyed authoring and restore it before evaluating surviving tracks at the current playhead. |
| W4C-03, PointDeform crease transition | 117 | Retain exact runtime corner/point provenance through shading alias splits, merges and reordering. |
| W4C-05, pole pitch clamp | 133, 136 | Remove the three pitch clamps; retain continuous authored angles and the HASH camera hemisphere. |
| W4C-06, flipped up/right | 134, 135 | Use one analytic Float64 perspective basis for pose reconstruction and cursor-anchored orbit. |
| W4C-08, nonfinite PointDeform inputs | 150 | Validate frame and every position component before track creation, replacement or revision changes. |
| W4C-09, identical keys create history | 122 | Preserve complete existing key/handle authoring on identical writes; skip history publication and preserve Redo. |
| W4C-11, sheared motion paths | 132 | Share the same polar/stretch-preserving PSR application between scene evaluation and path sampling. |
| W4C-13, missing quarter-frame key | 155 | Deduplicate only identical times and use strict next/previous comparisons. |
| W4C-14, missing PointDeform navigation | 156 | Collect polygon and spline point-key times with the same target filter as scalar tracks. |
| W4C-15, short interpolation intervals | 146 | Normalize Bezier time and use actual positive segment durations rather than absolute frame epsilons. |

### Interpolation, tangents and playback

Bezier inversion now operates in `[0,1]`, using bounded Newton/bisection steps.
It no longer stops early because a segment is shorter than `1e-9` frames or its
absolute time residual is smaller than a fixed epsilon. Oversized time handles
are clipped with an overflow-safe ratio that scales their time and value deltas
together, preserving slopes and leaving authored handles untouched. Linear and
PointDeform interpolation also use the actual segment fraction. Automatic
harmonic tangents are expressed as scaled handle deltas, avoiding absolute time
cutoffs and products of potentially huge or tiny slopes. Manual/broken handles
and their metadata remain intact.

The review probe also covers finite frame endpoints `-DBL_MAX` and `+DBL_MAX`:
their difference can overflow even though the one-third time handles are finite.
Automatic handles and time normalization now avoid that overflow. For stationary
time controls `[0,0,0,1]`, the monotone bound `x(u) >= u^3` supplies a tighter
initial upper bracket near zero. The actual probe at frame `1e-100` with linear
value controls spanning `0..1e12` now returns
`4.6415888336127793e-22`, matching the independent cube-root oracle.

Navigation preserves every distinct admitted time, including different channels
closer than the editing API's quarter-frame replacement tolerance. Scalar and
point tracks share the same ordering/filter/wrap behavior.

Playback retains the real duration of sub-frame ranges, evaluates exact inclusive
endpoints, preserves phase across multiple forward or reverse wraps, and stops
at the appropriate endpoint in nonloop mode. A zero-duration range evaluates its
sole frame and stops. Invalid/nonfinite timing and overflow do not mutate the
playhead or scene. This does not normalize the separate `anim.setRange` command:
that command's pre-mutation validation remains an external fix.

### Undo and affine motion paths

The first-key fix covers all PSR families, material channels, LightIntensity,
ExtrudeDepth and every implemented CustomProperty destination. Only affected
fields are captured; no entity, cage or material payload snapshot is retained.
An animated bevel restores its independent bevel/start/end values. Rotation/scale
restoration retains the exact original affine linear block, then reevaluates any
surviving tracks at the unchanged current playhead. Restorers resolve stable GUIDs
again on replay.

Bulk PSR capture uses the same restoration policy. Deleting the final key captures
the resulting unkeyed value for Redo. No-op and rejected high-level inputs create
no history and do not clear Redo. History byte estimates now include actual key
and tangent storage plus conservative bounds for field captures, respecting the
existing shared 256 MiB budget.

Scene evaluation and motion paths share `setPsrValue`/`applyPsrValues`, preserving
the polar rotation and affine stretch/shear rather than rebuilding an ancestor
with plain TRS. Path time sampling also retains the actual fractional timeline
range. This does not add complete Target-constraint evaluation to the path helper;
the existing documented limitation for constrained ancestor trajectories remains.

### PointDeform identity and metadata

The runtime binding records only mesh identity, authored point count, the last
published corner indices and alias-to-key IDs. It retains **no duplicate polygon
positions**. Before an update it checks the exact published topology, not merely
the vertex count. Crease rebuilding operates on temporary logical positions and
corners, then derives the new alias map from corner correspondence before
publishing the new arrays. A same-count topology mutation is rejected without
partial geometry changes or speculative rebinding on the next call.

Corner UVs, edge flags and soft-selection weights survive both splitting and
rejoining. Distinct corner metadata retains an additional shading alias instead
of being averaged, ORed, or lost. Face order, material palettes, per-face masks
and cell IDs stay unchanged; bounds/normals are rebuilt and isolated authored
points are retained. Clear/remove/dead-target paths release runtime bindings.

This fixes the live W4C-03 reproduction. It does **not** solve persistence of a
previously split/reordered point layout without a correspondence in HASH; the
required follow-up is specified below. Tangent-free `PointDeformKey` still treats
non-Step modes as linear position blends. No new point-tangent serialization or
spline-handle animation model is invented here.

### Camera basis and HASH pose

`setTargetAndAngles`, `orbit` and `updateOrbitDrag` retain unwrapped yaw/pitch
through either pole. `computePerspBasisFloat64` supplies the same analytic basis
to viewport reconstruction and orbit anchors; it never normalizes a vanishing
`cross(forward, worldUp)`. Authored up/right remain continuous, while the native
Camera frame `[forward, up, -right]` retains determinant `+1` and Frame's screen
reflection convention.

HASH decoding uses saved angles when they agree with eye/pivot within Float64
coordinate roundoff. Otherwise it reconstructs placement with the saved hemisphere
and nearest angle branch. This avoids losing heading by subtracting near-pole
eye/pivot positions. The 27-Float64 layout is unchanged; it still has no separate
roll field and exports yaw modulo a full revolution.

## Required external fixes: six active w4c cases

These are not repaired by side effects in `AnimationSystem` or camera setters.

| Defect | Cases | Owning file / symbols | Minimal required change |
| --- | --- | --- | --- |
| W4C-01, sparse PSR HASH | 126, 127 | `hash_codec.cpp`: `emitVec3Anim`, `addVec3Tracks`, global animation-track reconciliation | Preserve real keyed-axis membership and authored unkeyed values; do not retain synthesized axes when importing the authoritative global track list. |
| W4C-04, deleting Target snaps owner | 131 | `scene_store.cpp`: `destroyEntity`, `deleteEntitiesWithUndo` | Freeze the surviving owner's evaluated affine pose when deleting an active Target, and record both authored/frozen states in the same history entry. |
| W4C-07, Camera Target moves custom pivot | 137 | `scene_store.cpp`: Camera leveling in `evaluateHierarchy` | Compensate the leveled translation about the same custom pivot used for aim. |
| W4C-10, trackless timeline HASH | 128 | `hash_codec.cpp`: `hasTimelineMeta`, exact `timeline` export | Write exact FPS/start/end/current/loop independently of track existence. |
| W4C-12, inverted start-only range | 153 | `command_bus.cpp`: `anim.setRange` | Stage and validate the resulting complete range before changing live timeline state. |

For `pro/fix-scene-perf` and the owning parallel branches:

1. **Sparse PSR:** `emitVec3Anim` must derive absent-axis values from the owner's
   authored local position, polar rotation and accepted scale convention. For each
   time, emit `axes` only for real keys. `addVec3Tracks` must honor that list.
   Validate the complete native global track list before using it as authoritative
   membership, so reconciliation removes synthetic per-object axes. Fixing only
   reconciliation would leave destructive Web-facing export values.
2. **Target deletion:** before removing an enabled Target, capture the constrained
   owner's original local and evaluated world frames. Compute frozen local as
   `inverse(parentWorld) * frozenWorld`, respecting root/Cloner parent policy.
   Put the corresponding transform delta before the Target delete operation in
   the same chronological history entry. Undo restores Target then authored local;
   Redo freezes then deletes. Direct destruction must follow the same semantics
   without overwriting the authoring needed by Undo.
3. **Camera pivot:** after leveling, set translation to
   `pivotPos - leveledLinear * localPivot.translationVec()`. For rotated/sheared
   pivots, also preserve the aimed pivot `+X`, rather than assuming it equals the
   owner's polar `+X`. Original case 137 covers a translated pivot only.
4. **Trackless timeline:** move the exact timeline payload outside `hasTracks()`.
   `hasTimelineMeta` must compare all persisted fields against `TimelineState`
   defaults; its hardcoded end-frame comparison currently disagrees with the
   actual default 240. Rounded/clamped legacy `global.frame/total` cannot replace
   fractional or negative native timeline fields.
5. **Range command:** construct `next = tl`, apply supplied fields to `next`,
   check finite values and full endpoint order, then publish. A start-only edit
   may normalize by the existing range policy or reject without changing any
   field. A getter with hidden normalization would conceal the faulty command
   and is deliberately not introduced.

### Additional boundaries found while fixing the reported cases

**PointDeform HASH correspondence.** A folded four-point quad can save six shading
vertices but four positions per key. A cold `AnimationSystem` has no runtime
binding and must not guess the correspondence. Equal-count reordering can also
lose identity. Coordinate-based welding is not a valid recovery: independent
authored points can coincide in one pose and diverge in another. HASH/geometry
integration must persist and restore corner-to-authored-point IDs, or serialize
logical topology and point keys in a provably consistent order and pass the
mapping into animation. The live fix must not be interpreted as verification of
that additional save/reload scenario.

The final diagnostic concretely reproduced both external persistence gaps:
the folded quad had six positions/four keyed positions and did not resume after
reload; the equal-count reordered quad resumed but had a maximum corner error
of approximately `1.00499` scene units. The diagnostic's exit 0 means it ran to
completion, not that those two invariants passed.

**Windows Look-Through synchronization.** W4C cases 133–136 exercise the actual CPU
animation/viewport pose/projection/ray methods, not
`app_frame/main.cpp::syncViewportFromCameraEntity`. That host lambda still derives
principal angles from eye/target, applies `max(horizontal, 1e-6)`, and resets roll
near a pole. It should reconstruct from the full authored rigid Camera basis while
preserving the angle branch and up hemisphere. A host-level Windows test must
cover navigation/animation/commit/resynchronization through both poles. The host
file is outside this branch's editing boundary.

Source inspection also shows that the host's `updateDeformedMeshesFast` admits
vertex-only GPU updates from matching vertex/triangle counts. A changed corner
index order with the same counts requires topology comparison and meshlet/BLAS
rebuild in that host path. CPU deformation correctness does not certify that
unexecuted renderer update path.

## Portability and acceptance limits

The changed files use only standard portable C++ and the existing core APIs.
There are no Windows/DX12 includes, OS calls, new platform libraries, renderer
dependencies, GPU readbacks or alternate scene models. New runtime mappings are
ephemeral; no HASH/WASM export signature or public serialization layout changes.
The GNU build and `-D__EMSCRIPTEN__` syntax check pass; a real WASM target build is
not claimed. The original matrix, full CPU core suites and supplemental probes
provide CPU correctness evidence only.

## Verified production source SHA-256

| File | SHA-256 |
| --- | --- |
| `native/src/scene/animation.hpp` | `6877dc44c1eccdc9dbdb01efbbc2f8395f8f067182267232f403099d669a128d` |
| `native/src/scene/animation.cpp` | `e9edf33459c90ee2d188e7dda37f4ba07773e9014d7e6725de1cc7af58418d2d` |
| `native/src/scene/viewport_camera.hpp` | `1d73fc79a4ba3eed46be2eeb5347b5cdec5e8939179e754ca9e35ffbff621cde` |
| `native/src/scene/viewport_camera.cpp` | `577bf5a6ecd530ab5c37dc390211f746e61579b4309a1f285db0100999484d3d` |
