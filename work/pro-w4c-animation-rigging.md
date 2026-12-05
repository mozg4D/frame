# W4C — Animation and rigging CPU conformance matrix

## Result

Implemented `native/tests/pro/test_animation_rigging_matrix.cpp` and ran it on Linux against the **real, unmodified `frame_test_core`** from the standard CMake CPU build.

| Measure | Observed result |
| --- | ---: |
| Cases executed | 160 |
| Passing cases | 142 |
| Failing cases | 18 |
| Assertions executed | 34,769 |
| Failed assertions | 149 |
| Default/full-run exit code | 1 |
| Reproduced defect groups | 15 |
| P0 defect groups found | 0 |
| P1 defect groups found | 8 |
| P2 defect groups found | 7 |

Several cases expose the same root cause, so 18 failing cases are **not** 18 distinct bugs. The failures remain ordinary active assertions. There are no XFAILs, skips, disabled assertions, expected-error suppression, or production replacements. The separate P2 capability note about tangent-free PointDeform below is not counted among the 15 failing defect groups.

Baseline: `ed03e2d2db7b74a536278f225ab3791ff839c13f` (`origin/main` fetched before creating `pro/w4c`). Verification date: **2026-12-05**. Toolchain: GNU C++ **14.2.0**, CMake **4.5.1**, meshoptimizer **v1.3**, commit `9e1f07b159d3cb777f1c67ed31fc11fd117986f4`. The core was built in `Release`; the standalone suite was compiled with `-O2`, C++23 and `-ffp-contract=off`, with no compiler warnings from the suite translation unit. Existing production warnings were left unchanged.

Only the requested test translation unit and this report are repository changes. `native/src/`, `index.html`, and the repository CMake files were not edited. Build products, dependency sources, temporary review probes and machine-readable execution output were kept outside the repository checkout.

## Reproduction

Run from the repository root. Supply an existing meshoptimizer v1.3 source checkout through `FRAME_MESHOPT_DIR`; the following example obtains a separate dependency checkout if needed:

```bash
git clone --depth 1 --branch v1.3 https://github.com/zeux/meshoptimizer.git /tmp/frame-w4c-meshoptimizer

cmake -S native -B /tmp/frame-w4c-cpu \
  -DFRAME_CPU_TESTS_ONLY=ON \
  -DCMAKE_BUILD_TYPE=Release \
  -DFRAME_MESHOPT_DIR=/tmp/frame-w4c-meshoptimizer

cmake --build /tmp/frame-w4c-cpu --target frame_test_core --parallel 4

c++ -std=c++23 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off \
  -I native/src \
  native/tests/pro/test_animation_rigging_matrix.cpp \
  /tmp/frame-w4c-cpu/tests/libframe_test_core.a \
  /tmp/frame-w4c-cpu/tests/meshoptimizer/libmeshoptimizer.a \
  -pthread -o /tmp/frame-w4c-cpu/test_animation_rigging_matrix

/tmp/frame-w4c-cpu/test_animation_rigging_matrix
/tmp/frame-w4c-cpu/test_animation_rigging_matrix --json > /tmp/frame-w4c-results.json
```

Both full test invocations return **1 on the audited baseline** because of the recorded defects. Compilation succeeds. No CMake registration was added because the allowed repository changes are exactly two files; the standalone executable links to the CMake-produced core and dependency archives.

Runner options:

```bash
/tmp/frame-w4c-cpu/test_animation_rigging_matrix --list
/tmp/frame-w4c-cpu/test_animation_rigging_matrix --list --json
/tmp/frame-w4c-cpu/test_animation_rigging_matrix --case=117
/tmp/frame-w4c-cpu/test_animation_rigging_matrix --case=hash/sparse-psr-keeps-unkeyed-axes/Scl.X
/tmp/frame-w4c-cpu/test_animation_rigging_matrix --group=camera --json
```

`--case` accepts a one-based ID or an exact case name. `--group` selects the name segment before the first `/`. Exit codes are **0** for a passing selection, **1** for a failing selection, and **2** for invalid arguments or an empty selection. A setup failure stops its case, not subsequent cases. Every assertion is counted; at most 12 diagnostic messages are retained per case, and JSON explicitly reports diagnostic truncation. No-assertion cases cannot pass.

The runner itself was checked for JSON parsing, the complete 160-entry unique-name list, a passing individual case, a failing individual case, a group selection, an unknown case and an unknown option. All six runner checks produced the expected exit status.

## Coverage and independent oracles

| Group | Cases | Pass | Fail | What is exercised |
| --- | ---: | ---: | ---: | --- |
| `channel` | 49 | 49 | 0 | All 16 scalar enum channels × all three modes; actual destination values, unkeyed axes, pivots, history isolation, dangling targets and unknown property isolation |
| `property` | 45 | 45 | 0 | Every implemented named CustomProperty path × Step/Linear/CubicBezier |
| `property-clamp` | 15 | 15 | 0 | Lower/upper parameter domains and unrestricted signed properties |
| `channel-clamp` | 1 | 1 | 0 | Hue wrapping, material percentages, intensity and positive scale |
| `point-apply` | 8 | 7 | 1 | Real polygon and spline deformation, all stored mode tags, absolute local coordinates, cage handles, transforms/pivots, UVs, masks, normals, bounds, topology mismatch and a changing crease |
| `history` | 9 | 7 | 2 | Unrelated Undo/Redo, current Camera pose, exact key/tangent snapshots, first-key Undo, no-op/Redo behavior, bulk PSR capture/deletion for Group/Light/Extrude |
| `hash` | 5 | 2 | 3 | Compressed/plain HASH v1, every scalar channel, CustomProperty identity, both PointDeform domains, all key/handle metadata, sparse PSR and a trackless timeline |
| `rig` | 4 | 2 | 2 | Animated shear, hierarchy, custom pivot, Target metric preservation, antiparallel/coincident aim, disable/delete history and sampled motion paths |
| `camera` | 5 | 0 | 5 | Continuous yaw/pitch, both poles, restored up/right, animated Camera frame/projection/rays, 27-value HASH camera records and Target leveling around a custom pivot |
| `interpolation` | 13 | 11 | 2 | Independent cubic oracle, Step boundaries, mixed endpoint modes, automatic/manual handles, time clamping, very close keys, mutation identity and finite-input admission |
| `playback` | 6 | 3 | 3 | FPS changes, negative/fractional ranges, loop/non-loop playback, large overflow, range commands and key navigation |
| **Total** | **160** | **142** | **18** | **34,769 assertions** |

The enum ledger explicitly includes `PosX/Y/Z`, `RotX/Y/Z`, `SclX/Y/Z`, `LightIntensity`, `ExtrudeDepth`, `MatHue`, `MatRough`, `MatMetal`, `MatOpac` and `CustomProperty`. `PointDeformTrack` is a separate API, not an additional `AnimChannelKind` enumerator.

Named property coverage is `camera.fov`, `plant.growth`, `plant.day`, `plant.density`, `lathe.angle`, `sweep.twist`, `sweep.scale`, `extrude.depth`, `extrude.bevel`, `unite.smoothing`, `cloner.radius`, `cloner.angle`, `light.intensity`, `light.radius`, and `morph.0`.

The cubic reference uses **long-double de Casteljau evaluation of explicit two-dimensional control polygons**. It samples parametric time/value pairs and asks the production evaluator to recover the value at that time; it does not copy the production Newton/bisection time inversion. Automatic two-key curves additionally use the independent smoothstep closed form. Handle tests check derivative continuity or independently broken derivatives, monotonicity between adjacent values, extrema/plateaus, sorting and idempotence. Oversized time handles are checked against explicit clipped control polygons without allowing authoring to be rewritten.

The coupled rig uses a positive-definite shear/stretch matrix with a known polar rotation, an animated parent, a translated and rotated child pivot, an independently animated Target, an animated Camera descendant and an unaffected sibling. Assertions check full affine composition, fixed pivot, aim direction, all independent entries of `A^T A`, determinant, authored-local preservation and descendant propagation. Additional fixtures include exact antiparallel aim and coincident Target positions.

HASH tests compare track identity and **every key field**: exact fractional/negative frame, value, interpolation, incoming/outgoing time/value deltas, automatic flag and both authored-handle flags. They compare polygon/spline PointDeform identities, Float32 position values and sampled results, and timeline FPS/start/end/current/loop. Sparse PSR tests separately ensure that originally absent channels remain absent and preserve their authored values.

## Confirmed P1 defects

### W4C-01 — Sparse PSR HASH introduces extra tracks and changes the object

Reproduce: **126**, **127**; `hash/sparse-psr-keeps-unkeyed-axes/Pos.X` and `/Scl.X`.

A single PosX track returns as three tracks. Authored Y/Z values **7 / -9** become **0 / 0**. A single ScaleX track similarly acquires zero-valued ScaleY/Z tracks; evaluation clamps the previously authored scales **3 / 4** to **0.0001 / 0.0001**. The round-trip is therefore visibly destructive even though a full nine-axis fixture passes.

Owner: `native/src/io/hash_codec.cpp`, `emitVec3Anim` around 3675, especially missing-axis zero values and unconditional axis emission around 3695/3714/3715; `addVec3Tracks` around 2318; subsequent global-track reconciliation around 2567. The global list replaces existing matching tracks but leaves synthetic axes behind. Preserve actual keyed-axis membership and authored unkeyed bases during serialization/reconciliation.

### W4C-02 — Undo of the first key does not restore the unanimated value

Reproduce: **121**, `history/first-key-undo-restores-authored-value`.

Start at authored X **7.25**, create/evaluate the first key with X **15**, then Undo. The track is removed and the fractional playhead remains correct, but X stays **15**. Redo correctly reapplies 15.

Owner: `AnimationSystem::setSingleChannelKeyWithUndo`, `native/src/scene/animation.cpp` around 299; `evaluateIntoScene` returns immediately for an empty restored track list around 415. Track-only snapshots cannot recover a previously unkeyed authored value. The history operation needs the affected pre-animation authoring as well as track data.

### W4C-03 — PointDeform stops after a crease creates shading aliases

Reproduce: **117**, `point-apply/crease-transition-return-to-first-frame`.

A four-vertex quad is keyed from flat to a fold exceeding the default **44-degree** crease. The folded frame evaluates and recomputes crease normals, splitting shading vertices. Returning to the flat key then returns `false`; one face corner remains at **Z=4** instead of **Z=0**.

Owner: `AnimationSystem::evaluatePointDeforms`, `native/src/scene/animation.cpp` around 632–649, together with `CanonicalMesh::computeCreaseNormals` in `native/src/geometry/canonical_mesh.cpp`. The next evaluation compares the logical key count with the now-expanded shading-position count. Point identity must survive shading-alias changes; a pose-dependent crease must not disable later animation.

### W4C-04 — Target deletion and Redo snap back instead of freezing the evaluated pose

Reproduce: **131**, `rig/target_delete_freezes_pose_undo_redo`.

Deleting through `deleteEntitiesWithUndo` restores the owner's original authored frame instead of retaining the last evaluated aim. Undo restores the Target and its aimed pose; Redo repeats the snap. The maximum compared matrix-entry discrepancy is approximately **1.24695**.

Owner: `SceneStore::deleteEntitiesWithUndo` and `destroyEntity`, `native/src/scene/scene_store.cpp` around 2861 and 1144. The explicit `AGENTS.md` Target contract distinguishes disable (restore authored orientation) from delete (freeze evaluated orientation). The deletion history must include the constrained owner's frozen affine state.

### W4C-05 — Camera pitch clamps before the poles, including on HASH reload

Reproduce: **133**, `camera/pole_navigation_preserves_continuous_angles`; **136**, `camera/hash_view_pose_near_pole`.

`setTargetAndAngles`, `orbit` and `updateOrbitDrag` return **±1.55 rad** when the requested continuous pitch is **±1.7 rad**. Unwrapped yaw passes. Loading a valid 27-Float64 HASH camera record also changes near-pole eye position and direction because it calls the same clamping setter. At distance 7, tested reload eye displacements are approximately **0.07–0.08115 scene units**.

Owner: `native/src/scene/viewport_camera.cpp`, the three navigation methods around 26/45/105, and `fromHashCameraArray` around 395–399. This is one clamp root cause with two different entry-path regressions. Continuous camera policy requires preserving authored angles through the poles rather than silently changing the pose.

### W4C-06 — Restored and animated camera up/right flip at the poles

Reproduce: **134**, `camera/pole_restore_up_hemisphere`; **135**, `camera/animated_pose_look_through_cpu_invariants`.

Adjacent restored poses at either `±(pi/2 ± 1e-5)` retain continuous forward but have up/right dot products near **-1**. In the animated Camera fixture, a world point displaced along authored Camera-up projects **below** the image center after crossing a pole. The Camera entity's rotation itself, rigidity, eye and center ray remain correct; the viewport basis chooses the opposite up/right hemisphere.

Owner: `ViewportCamera::recomputePose`, `native/src/scene/viewport_camera.cpp` around 453–460, with the related orbit basis in `computePerspBasisFloat64`. Rebuilding right from normalized `cross(forward, worldUp)` loses the continuous hemisphere. This remains a separate problem even when `restorePose` bypasses the pitch clamp.

### W4C-07 — Camera Target leveling moves its custom pivot

Reproduce: **137**, `camera/target_custom_pivot_stays_fixed`.

Aim initially rotates around the custom pivot, but subsequent camera horizon leveling shifts it by approximately **0.0404313 scene units**. The aim dot product falls to **0.99998983580402423**, versus the invariant 1. Stretch and determinant checks still pass.

Owner: the Camera branch of `SceneStore::evaluateHierarchy`, `native/src/scene/scene_store.cpp` around 3627–3644. The leveled basis keeps object-origin translation without compensating around the custom pivot. Leveling must preserve the same pivot used by the Target rotation.

### W4C-08 — PointDeform accepts nonfinite authoring

Reproduce: **150**, `interpolation/point-finite-input-admission`.

NaN and positive/negative infinity in either the frame or a point coordinate create tracks and increment animation revision. All **12** polygon/spline invalid-input assertions fail. The corresponding scalar-key admission tests pass.

Owner: `AnimationSystem::setPointDeformKey`, `native/src/scene/animation.cpp` around 256–282. Validate finite frame and every point component before replacing/inserting a key or changing revision. The test stops at admission; it does not feed malformed time data into sorted sampling or invoke undefined conversions.

## Confirmed P2 defects

### W4C-09 — Identical key insertion adds history and clears Redo

Reproduce: **122**, `history/key-no-op-keeps-redo`.

Rewriting a CubicBezier key with the identical frame and value increases Undo depth and destroys an unrelated pending Redo. Owner: `setSingleChannelKeyWithUndo`, `native/src/scene/animation.cpp`, unconditional `commitHistory` around 314. Compare complete affected authoring before committing; a no-op must retain history branches.

### W4C-10 — A trackless HASH loses timeline settings

Reproduce: **128**, `hash/trackless-timeline-preserves-fps-range-loop`.

| Timeline field | Authored | Reloaded |
| --- | ---: | ---: |
| FPS | 23.976 | 60 |
| Start frame | -10.25 | 0 |
| End frame | 95.75 | 96 |
| Current frame | -2.375 | 0 |
| Loop | false | true |

Owner: `native/src/io/hash_codec.cpp`, `hasTimelineMeta` around 2744, rounded/clamped global frame/total around 2752, and the exact timeline payload guarded by `hasTracks()` around 2834. Timeline authoring must not depend on whether any object currently has a track.

### W4C-11 — Motion paths discard animated ancestor shear

Reproduce: **132**, `rig/motion_path_preserves_animated_parent_shear`.

All nine sampled helper positions disagree with the analytic affine reference by approximately **0.724955 scene units**. Real animation/hierarchy evaluation agrees with that reference at every tested frame. Owner: `AnimationSystem::sampleEntityMotionPath`, `native/src/scene/animation.cpp` around 698–724, which reconstructs animated matrices with `Mat4d::trs`. Motion-path evaluation should share the stretch-preserving affine policy used by real scene evaluation.

### W4C-12 — Start-only range editing accepts an inverted timeline

Reproduce: **153**, `playback/start-only-range-edit-maintains-order`.

Starting from range `[-5, 5]`, `anim.setRange({startFrame:10.25})` reports success while leaving the end at **5**. Owner: `anim.setRange`, `native/src/editor/command_bus.cpp` around 1739–1746. Normalize the resulting complete range or reject before mutation; validating the end only when supplied is insufficient.

### W4C-13 — Navigation hides a valid quarter-frame-separated key

Reproduce: **155**, `playback/navigation-retains-distinct-quarter-frame-keys`.

`setKey` admits two distinct keys at **-0.25** and **0**, but `collectKeyFrames` returns only one. Owner: the `< 0.25` key replacement rule in `AnimationSystem::setKey` versus the `> 0.25` uniqueness rule in `collectKeyFrames`, `native/src/scene/animation.cpp` around 206 and 755. Navigation must retain every admitted distinct time.

### W4C-14 — Timeline navigation ignores all PointDeform keys

Reproduce: **156**, `playback/navigation-includes-point-deformation-keys`.

With polygon/spline keys at **-2.25**, **1.5**, **4.75**, the collected list is empty. Filtered Next returns default end **240** instead of **1.5**; Previous returns default start **0** instead of **-2.25**. Owner: `collectKeyFrames`, `native/src/scene/animation.cpp` around 745–755, which scans only scalar tracks. Include point-track times and apply the same target filter.

### W4C-15 — An absolute duration epsilon breaks very short valid segments

Reproduce: **146**, `interpolation/representable-subnanoframe-segment`.

For exactly representable endpoints `0` and `2^-34` frames with values `0 -> 1`, the midpoint yields **0.0291038304567337** for Linear and **0** for CubicBezier instead of **0.5**. Owner: the `1e-9` duration guards in `AnimationTrack::evaluate` and `evalCubicBezierSegment`, `native/src/scene/animation.cpp` around 119 and 19. Use scale-aware numerical handling that distinguishes zero duration from a finite positive interval.

This is explicitly a **direct/serialized track numerical edge**, not an ordinary `setKey` UI fixture: the editing API normally coalesces keys this close. The ordinary close-key interval of `1e-4` frames passes all Step/Linear/Cubic checks.

## P2 capability note — PointDeform CubicBezier is a linear fallback

`PointDeformKey` has no tangent payload. `PointDeformTrack::evaluate` currently accepts `InterpMode::CubicBezier` but computes the same linear position blend as `Linear`; only Step has a distinct branch. Tests exercise and document that actual behavior in both point domains and preserve the mode metadata through HASH. **Passing those tests does not certify genuine cubic PointDeform interpolation or animated spline-handle positions.** This implementation limitation is reported separately from the 15 defects with failing assertions; no unsupported point-tangent model was invented in the suite.

## Scope and limits

- This is native CPU correctness evidence. It does not qualify DX12/WebGPU output, native UI interaction, physical playback timing, or the complete Web runtime.
- The actual Windows Look-Through synchronization lambdas (`syncViewportFromCameraEntity` and `syncCameraEntityFromViewport`) live in `native/src/app_frame/main.cpp`, outside `frame_test_core`. Tests call the real CPU animation, hierarchy, viewport pose, projection, ray and camera-record methods needed by Look-Through; they do not copy those host lambdas or claim to execute navigation-ownership/input routing. Source inspection corroborates the clamp path, but Windows host behavior still requires a host-level test.
- `TargetParams` contains a target GUID, not a stretch toggle. “Target with stretch” is tested as preservation of the owner's affine stretch/shear and custom pivot under the constraint, matching `AGENTS.md`.
- PointDeform application is tested through `evaluatePointDeforms`; playback of point-only scenes also depends on the application's separate deformation/update step. Standalone `advancePlayback` tests assert the scalar scene contract it actually exposes.
- HASH equality is checked on authored track fields, identities and behavior, not on equality of entire compressed file bytes or session-only playback flags.
- This finite conformance matrix covers the requested CPU contracts and all currently defined scalar channel kinds. It does not claim exhaustive enumeration of every possible scene, key combination or floating-point value.

## Audited production source identities

These SHA-256 identities pin the production implementation used for the evidence above:

| Source | SHA-256 |
| --- | --- |
| `native/src/scene/animation.cpp` | `bb4879869dc76deddbcf7820fd4f4ca0208bcafe4c36eeb1b2abce42387e39be` |
| `native/src/scene/scene_store.cpp` | `12f1ef196a5f50192a9b3d1c837e95ec8e9c005ff7f95ab4affdf11b79857c27` |
| `native/src/scene/viewport_camera.cpp` | `996f63e74d1d0813c65ca433b3d2f12ba1ced8bf246ff913ffd4bf1b3e0874ac` |
| `native/src/io/hash_codec.cpp` | `a6955e99b3c80d846ad4a67a89ebc13e059735efda4f72da8160bf16d40ec1d3` |
| `native/src/editor/command_bus.cpp` | `f3a2dfe33320bf6b0460e28ca4edb1441becdb2ee88927c49f75c68a3ef64792` |
| `native/src/editor/frame_ai_tools.cpp` | `7fa6c1cb5fad580f15d03b48d9c4c111aae8c8614ce8802cfca142a70538f583` |
