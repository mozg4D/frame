# W1C — headless gizmo and selection behavioral tests

## Result

Tested Frame commit **`32235a449e74bd09ef82fb9ba985c4cacce64327`**, which satisfies the requested `>= 32235a4` baseline, on Linux with GCC **14.2.0**, C++23, and the portable CPU core. No Windows, DX12, GPU, browser, or application UI is used.

The new executable runs **413 cases: 380 pass and 33 fail**, with **6,986 assertions, including 61 failing assertions**. Its exit status is **1**, intentionally. All observed contract failures remain ordinary, active assertions; there are no expected-failure wrappers, disabled cases, conditional skips, or changes to production code.

| Area | Cases | Pass | Fail | Assertions | Failed assertions |
| --- | ---: | ---: | ---: | ---: | ---: |
| Finite expression parser | 73 | 70 | 3 | 153 | 3 |
| Selection, click stacks, and explicit cleanup | 21 | 12 | 9 | 91 | 9 |
| Hit testing, orientation, modifiers, snap, quantization | 97 | 95 | 2 | 1,175 | 3 |
| Polygon and spline component gestures | 49 | 33 | 16 | 473 | 41 |
| Object gestures, hierarchy, affine frames, and history | 173 | 170 | 3 | 5,094 | 5 |
| **Total** | **413** | **380** | **33** | **6,986** | **61** |

Only these two deliverable files are added:

- `native/tests/pro/test_gizmo_selection.cpp`
- `work/pro-w1c-gizmo-selection.md`

No CMake file, production source, existing test, or `index.html` was edited. Repository source inspection was limited to the three requested sections of `AGENTS.md`, `transform_gizmo.{hpp,cpp}`, `selection_tools.{hpp,cpp}`, `viewport_camera.{hpp,cpp}`, and `scene_store.hpp`. Public types transitively included by those headers are used normally by the compiler; other production sources and existing tests were not opened. A local checkout at the requested commit and meshoptimizer **v1.3** were used to avoid changing other concurrent work.

## Reproduction

From the repository root, with CMake and GCC available:

```bash
python3 native/tests/build_cpu.py --jobs 2

g++ -std=c++23 -O0 -g -Wall -Wextra -I native/src \
  native/tests/pro/test_gizmo_selection.cpp \
  native/build/cpu/tests/libframe_test_core.a \
  native/build/cpu/tests/meshoptimizer/libmeshoptimizer.a \
  -pthread -o native/build/cpu/tests/test_gizmo_selection

native/build/cpu/tests/test_gizmo_selection
```

The supplied build script configures the core in **Release** mode. The standalone behavioral executable is compiled with `-O0 -g`; its checks do not depend on the standard `assert` macro and remain enabled with `NDEBUG` as well. Both tested editor translation units are already in `libframe_test_core.a`; no CMake registration or separate production-source compilation is necessary.

The environment initially lacked `cmake` on PATH. An existing CMake **4.5.1** installation was supplied through the build script's `--cmake` option:

```bash
python3 native/tests/build_cpu.py \
  --cmake /workspace/scratch/9d4bb54230bf/frame/native/build/cpu/build-tools/cmake/data/bin/cmake \
  --jobs 2
```

The first full build produced the archives and existing CPU executables, but its source-stability receipt rejected concurrent edits to the new test file. The final clean build was repeated after freezing the test source and completed with a **PASS** receipt. The unmodified production build emits existing warnings. The final standalone test compile produced **zero warnings or other diagnostics**.

An optional first argument filters case names by substring. For example:

```bash
native/build/cpu/tests/test_gizmo_selection parser/
native/build/cpu/tests/test_gizmo_selection selection/
native/build/cpu/tests/test_gizmo_selection component/
native/build/cpu/tests/test_gizmo_selection object/symmetry/
native/build/cpu/tests/test_gizmo_selection projected-move-target
```

Exit codes are `0` for a passing selected set, `1` for assertion failures, and `2` when a filter matches no cases. Every case continues independently after failures; a failed prerequisite aborts only that case to avoid invalid memory access. The full run completes in roughly 0.02 seconds in this environment, excluding compilation.

## Coverage and independent oracles

### Hit testing and views

All **13 spatial parts**—uniform center, X/Y/Z move strips, X/Y/Z scale extensions, three plane areas, and three outer rotation arcs—are checked in **Perspective, Top, Front, and Right**, at UI scales **1.0 and 1.75**. Each expected hit uses an authored interior point of the documented gizmo shape, rather than searching for a pixel that the implementation itself labels with the desired part.

Camera-facing proper permutation bases keep each tested part nondegenerate in the orthographic views. Separate canonical World-view cases check the normal visible controls and correct camera axis/parity behavior; depth-aligned World controls are not falsely required to appear in an orthographic view. Additional checks cover screen-plane controls, disabled-part eligibility, triangle painter order at a shared boundary, projection/ray agreement, frozen reflection signs, and fresh reflection signs after completion, cancellation, and a subsequent gesture.

Pivot-key tests cover tap, hold, key repeat, restoration of the previous state, and the exact 0.25-second threshold. Q/S tests cover public setters and toggles. Radial rotation checks cover the 10/5/1-degree boundaries and actual drag matrices. Axis/plane snapping is exercised in all four projections; grid snapping retains an oblique Object plane. Relative quantization starts from a non-grid origin.

### Object gestures and Undo

The main cross-product covers **4 hierarchy arrangements × 2 affine shapes × 2 coordinate spaces × 3 operations**, each with commit, cancel, and no-motion variants: **144 cases**. Arrangements are one root, multiple roots, a selected parent plus selected child, and a selected nested child under an unselected transformed parent. Affine fixtures include nonuniform stretch and explicit symmetric shear.

Expected world deltas, affine products, inverses, and determinants are computed independently in the test. The sheared fixtures are `R * S` with a known positive-definite symmetric stretch `S`, so the expected polar basis `R` is known analytically. Repeated updates at the same accepted pointer must not compound transforms or erase shear. Rotation checks preserve the complete Gram matrix, including off-diagonal shear terms. Selected children retain their local matrices while inheriting exactly one root delta.

Eight additional Perspective RotateX cases distinguish World X from Object X, avoiding the false confidence that would result from testing only rotations around a common Z axis. Other cases verify strictly positive/invertible scaling, additional inward travel staying clamped, immediate reversal growth, all three scale axes, independent pivot editing, exact cancellation, late-input rejection, independent copied descendant geometry, copy+move in one Undo, copy cancellation, and six mirrored-occurrence transform scenarios. The numerical scale floor is deliberately **not** pinned to the current implementation's constant: the contract requires a precision-dependent positive minimum.

For object commits, a small test adapter registers `transform.commitDelta` with its real `TransformDelta` parameter type and forwards the emitted delta to `SceneStore::commitTransformDelta`. Undo/Redo then execute through the real SceneStore. Ctrl-copy uses the production direct history path. No transformation or history implementation is mocked.

Symmetry tests construct an independent reflection about a translated/rotated owner frame. They verify `M * newSource = displayedDelta * M * oldSource`, and change the live occurrence metadata after press to ensure the gesture retains its frozen map. Object-space Symmetry tests use the public computed basis for selecting the handle, while independently checking delta conjugation; they do not claim an independent oracle for reflected polar-basis sign conventions.

### Polygon and spline components

Hand-authored mesh/cage fixtures exercise lone hard-vertex eligibility, tangent-bearing vertex rotation/scaling, conjugation through a sheared owner, selected-versus-stationary vertices, all Ctrl/Shift combinations, Ctrl precedence, complete-face copies, perimeter/edge extrusion counts, exact topology cancellation, no-motion gestures, and late input. Completed Move welding checks the stationary destination, degenerate-face removal and merged-vertex compaction, remapped selection, spline destination-span preservation, and an exact before snapshot/Undo.

Polygon `endComponentDrag` returns an edit flag and `outBeforeMesh` for its owner to commit. Tests validate those values rather than inventing a separate application history path. Spline APIs commit directly to SceneStore, so their Undo count and exact Undo/Redo data are tested directly.

### Selection and numeric text

The picker fixture uses three hand-authored plates with independently known intersections and front-to-back distances. It covers cycles, wrap, the 8px boundary, shifts, camera/scene/selection invalidation, explicit reset, and refreshed draw/hit state after clearing selection.

Parser tests cover precedence, associativity, parentheses, unary operators, exponent notation, decimal comma, fullwidth/Arabic-Indic/Persian digits, Unicode minus and supported operators/whitespace, explicit zero, tiny finite values, malformed UTF-8, embedded NUL, incomplete input, zero division, non-finite arithmetic, and bounded size/nesting. Invalid input must preserve the previous output, and a subsequent valid parse must still work.

## Contract discrepancy ledger

Source locations below refer to the unchanged baseline commit. Each row maps to active failing cases; multiple cases may expose the same underlying defect.

| ID | Discrepancy and observed result | Failing cases | Failed assertions | Contract / implementation evidence |
| --- | --- | ---: | ---: | --- |
| P1 | Finite division rejects tiny nonzero denominators: `1e-310/1e-310`, `0/1e-310`, and `1e-300/1e-310` fail instead of returning finite results. | 3 | 3 | `AGENTS.md:33–34`; `selection_tools.cpp:95` rejects every denominator with magnitude below `1e-300`. |
| S1 | The initial click anchor drifts. Clicks at X=500, 508, 516 continue the old stack although the third is 16px from the initial click. | 1 | 1 | `AGENTS.md:71`; `selection_tools.cpp:329–330` replaces the anchor while building the stack on the second click. |
| S2 | The click tolerance is an axis-aligned square. A `(6,6)` displacement, distance approximately 8.485px, continues cycling. **This assertion interprets “within 8 CSS pixels” as Euclidean distance; clarify the contract if independent axis thresholds are intended. It remains active.** | 1 | 1 | `AGENTS.md:71`; separate absolute-X/Y comparisons at `selection_tools.cpp:318–320`. |
| S3 | Camera navigation fails to restart a cached stack, including after panning the ray onto empty background. | 2 | 2 | `AGENTS.md:71`; cached early return at `selection_tools.cpp:322–325`; no camera pose tracking in `selection_tools.hpp:48–52`. |
| S4 | Scene changes fail to restart the stack: moving a candidate off-ray, hiding it, deleting a candidate, and bumping document generation. | 4 | 4 | `AGENTS.md:71`; cached early return checks only the next entity's liveness, without scene revisions. |
| S5 | Explicit selection changes fail to restart the stack. | 1 | 1 | `AGENTS.md:71`; no selection state tracking in the picker. |
| G1 | Snap measures from the strip pointer, not the projected moving target. A target at X=2.37 is missed, yielding grid X=2.0 instead; the pointer remains about 34px offset from the dragged pivot. | 1 | 2 | `AGENTS.md:47`; raw mouse passed at `transform_gizmo.cpp:668–669`, candidate distances at `459–462`. |
| G2 | Q breaks an oblique Object-plane constraint. For a PlaneXY tilted 8° about X, the resulting displacement has plane-normal component **-0.13917310096006544**, instead of 0. The equivalent Snap case passes. | 1 | 1 | `AGENTS.md:46`; independent world-X/Y/Z rounding at `transform_gizmo.cpp:726–728`. |
| C1 | A lone hard polygon vertex cannot start Rotate in Pivot Edit. | 1 | 1 | `AGENTS.md:41`; `beginComponentDrag` uses `!loneVert` for rotation at `transform_gizmo.cpp:1177–1178`; extended preflight repeats it at `1282`. |
| C2 | Pivot Edit permits Scale for a polygon vertex group and a tangent-bearing spline vertex. | 2 | 2 | `AGENTS.md:49`; eligibility at `transform_gizmo.cpp:1178,1444` does not apply the Pivot Edit scale prohibition. |
| C3 | Polygon component Pivot Edit Move changes vertex geometry instead of only the temporary pivot. | 1 | 1 | `AGENTS.md:29,49`; ordinary geometric delta applied without a Pivot Edit branch at `transform_gizmo.cpp:1347–1353`. |
| C4 | Ctrl face copy moves original faces together with their copies; Ctrl+Shift has the same error. All six original triangle corners move from Y=0 to Y=1. Originals are identified by unselected faces, independent of vertex-slot ordering. | 2 | 12 | `AGENTS.md:50`; copy entry path `transform_gizmo.cpp:1293–1295`, component movement `1353`. |
| G3 | Modified press/release without pointer motion retains edits. Polygon Ctrl/Shift/Ctrl+Shift returns an Undo-ready topology edit; spline edge Ctrl/Shift/Ctrl+Shift and spline vertex-group Ctrl copy each retain topology and commit one Undo; object Ctrl retains a copy and commits one Undo. | 8 | 21 | User's explicit zero-motion/zero-Undo requirement; `AGENTS.md:43,50`. Polygon marks topology changed at `1323–1324` and accepts it at `1369`; spline marks moved at `1571`; object copy commits unconditionally at `1080–1092`. |
| C5 | Spline Rotate auto-welds an independent coincident endpoint: four authored vertices become three and a weld destination is reported. Undo restores the original cage. | 1 | 2 | `AGENTS.md:48` permits only completed single-vertex **Move** to auto-weld; `transform_gizmo.cpp:1624` lacks an operation guard. |
| C6 | Component axis scale ignores the selected boundary span. A polygon boundary or selected tangent at distance 4, dragged outward by 1, goes to 8 instead of 5. | 2 | 5 | `AGENTS.md:31–32`; `startScaleSpan_` defaults to unit spans in `transform_gizmo.hpp`, is consumed at cpp `812`, and is initialized only in the object begin path `926–973`. |
| G4 | Cancel after changing Pivot Edit leaves the previously moved object matrix authored. The original matrix must be restored regardless of the current toggle state. | 1 | 1 | User cancellation requirement; `AGENTS.md:43`. `transform_gizmo.cpp:1134–1135` restores either pivot or local matrix according to the **current** flag. |
| G5 | An active drag uses a changed camera projection. Pan/zoom after an accepted pointer, then the same pointer coordinate again, changes the object frame. | 1 | 1 | `AGENTS.md:43` requires gesture-start projection; `transform_gizmo.cpp:1050` passes the live camera into delta computation, which creates rays from it at `663`. |
| **Total** | | **33** | **61** | |

The 8px picker comment in `selection_tools.hpp:28` still says **3px**, while the contract and implemented threshold use 8px. This is a documentation discrepancy, not an additional failing case.

### Exact failing case names

These names are also usable as substring filters. Numeric modifier suffixes mean `1=Ctrl`, `2=Shift`, `3=Ctrl+Shift`.

```text
parser/valid/tiny_finite_division
parser/valid/tiny_denominator_zero_numerator
parser/valid/tiny_denominator_finite_result
selection/click_tolerance_stays_anchored_to_initial_point
selection/click_tolerance_is_8px_distance
selection/camera_motion_restarts_stack
selection/camera_motion_to_background_discards_cached_hit
selection/scene_transform_restarts_stack
selection/scene_visibility_restarts_stack
selection/scene_deletion_restarts_stack
selection/document_change_restarts_stack
selection/explicit_selection_change_restarts_stack
snap/measures-projected-move-target-not-strip-pointer
quantize/oblique-object-plane-retains-constraint
component/polygon lone hard vertex allows rotation in Pivot Edit
component/polygon Pivot Edit disables group Scale
component/polygon Pivot Edit Move leaves geometry and world frame fixed
component/polygon complete faces copy or perimeter extrusion 1
component/polygon modifier zero motion creates no edit 1
component/polygon modifier zero motion creates no edit 2
component/polygon complete faces copy or perimeter extrusion 3
component/polygon modifier zero motion creates no edit 3
component/spline edge modifiers zero motion creates zero Undo 1
component/spline edge modifiers zero motion creates zero Undo 2
component/spline edge modifiers zero motion creates zero Undo 3
component/spline Ctrl vertex copy zero motion creates zero Undo
component/spline rotation must not auto-weld coincident independent endpoint
component/spline Pivot Edit disables tangent Scale
component/polygon axis Scale uses farthest selected boundary
component/spline axis Scale uses selected tangent span
object/cancel-after-pivot-toggle-restores-both-authored-matrices
object/ctrl-press-release-zero-motion-no-copies-no-undo
object/frozen-press-projection-during-camera-navigation
```

## Ownership boundaries and limits

- This is behavioral coverage of the public CPU APIs, not a claim of exhaustive statement/branch coverage or browser-level event coverage. DOM pointer capture, RAF queues, multiwindow overlay caches, keyboard routing, renderer clipping, GPU picking/readback, and application ownership of active views are outside the permitted files/environment.
- Clearing selection is tested with the explicit public refresh/reset sequence: no computed frame, empty reused draw list, no hit/hover, no active Symmetry occurrence, cleared click cache, and no Undo. The standalone SceneStore cannot be assumed to notify arbitrary standalone picker/gizmo instances. Automatic click-cache invalidation is tested separately through `resolveClick` and remains failing where described above.
- Polygon and spline cancellation methods do not receive their external selection objects. Exact polygon positions/indices and spline positions, segment endpoints/handles, and exercised node settings are verified; selection remapping after cancelling copied/extruded topology requires its application owner and is not falsely claimed here.
- Weld tests cover the requested stationary position, topology, selection, and Undo behavior. They do not claim coverage of renderer-owned storage backends, UV/material-mask remapping, or cross-window component-map invalidation.
- Actual HASH serialization is outside the read scope. Ordinary fresh-gesture scale floor/reversal behavior is tested; HASH reload behavior is not claimed.
- Existing CPU test executables are built by `build_cpu.py`. This task runs the new test executable; it does not report an unperformed full existing-suite run as green.

## Final validation

Final validation completed on 2026-12-05:

- Required `build_cpu.py` clean build: **exit 0**, receipt **PASS** at `native/build/cpu/build-receipt.json`.
- Standalone compile/link against the freshly rebuilt CPU archives: **exit 0**, **zero compiler diagnostic bytes** with `-Wall -Wextra`.
- Complete standalone test run: **exit 1**, approximately **0.023 seconds**, with the same 33 contract-failing cases as before the clean rebuild.
- Only the requested new test and this report appear in the deliverable diff; existing production/build/test sources remain unchanged.

Final observed output:

```text
SUMMARY cases=413 passed=380 failed=33 assertions=6986 failed_assertions=61
```

The intentionally failing assertions above are the deliverable: they remain available to verify subsequent production fixes without weakening the contracts.
