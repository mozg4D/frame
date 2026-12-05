# W3C — HTML core contracts audit

## Result and provenance

**The audit reproduces 14 distinct defects: 6 P1 and 8 P2. No P0 was established.**
The executable suite has **101 checks: 83 PASS and 18 FAIL**. Multiple failures
exercise different paths of the same defect. These failures are ordinary assertions
of the required behavior, not expected-failure waivers. Production remains unchanged.

- Date: 2026-12-05.
- Repository: mozg4D/frame.
- Audited base: **a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a**.
- Branch initialized with the requested **git fetch origin && git checkout -B pro/w3c origin/main**.
- Read the complete root **AGENTS.md**, all 264 lines, including its long contract paragraphs.
- Only new task files: **tests/pro-w3c-html-core-contracts.mjs** and this report.
- Runtime: Linux, Node **v24.22.3**, CPU only; no npm installation, browser, GPU or Windows.
- Full suite execution: **635.507195 ms**, exit **1**. This is diagnostic elapsed time,
  not a renderer performance measurement or portable timing guarantee.
- **node --check tests/pro-w3c-html-core-contracts.mjs** passed.
- No production fix, existing-test edit, package-script registration, baseline update,
  native build or generated result file is part of this change.

| Input/artifact | SHA-256 |
| --- | --- |
| index.html | 89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa |
| AGENTS.md | f4821394007ada89c5f0b6d381ae7bcf915a13ac79bfd5ed67856d3c66bd342e |
| tests/pro-w3c-html-core-contracts.mjs | 6ad4a2228d318a782a9dd08f11b670b13c6e1053a83113916074a212d34a9281 |
| Existing tests/texture-history-fixture.mjs adapter | 24c538ba49968016a88dbe0e15acde143673b9d1e6f78699004ddf34c79d7dfd |

All source coordinates below refer to that immutable base, with one-based line
numbers and, where given, one-based columns. Symbols and owning call paths are
included so that future line movement does not obscure the finding.
[Audited index.html](https://github.com/mozg4D/frame/blob/a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a/index.html)
and [audited contracts](https://github.com/mozg4D/frame/blob/a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a/AGENTS.md)
are the authoritative sources.

## Reproduction and interpretation

Run the entire standalone audit from the repository root:

    node tests/pro-w3c-html-core-contracts.mjs

Run one group while repairing its owning subsystem:

    node tests/pro-w3c-html-core-contracts.mjs --section=numeric
    node tests/pro-w3c-html-core-contracts.mjs --section=affine
    node tests/pro-w3c-html-core-contracts.mjs --section=history
    node tests/pro-w3c-html-core-contracts.mjs --section=gesture-render

| Group | Checks | PASS | FAIL | Distinct defect IDs |
| --- | ---: | ---: | ---: | ---: |
| Numeric parser, editor and Rescale | 24 | 16 | 8 | 6 |
| Affine frames and pivots | 21 | 19 | 2 | 2 |
| Unified history and RAM admission | 28 | 24 | 4 | 3 |
| Gizmo, gestures, lines and resource ownership | 28 | 24 | 4 | 3 |
| **Total** | **101** | **83** | **18** | **14** |

The runner continues after each failed assertion and prints a final JSON summary
with source hashes and issue IDs. Its **bug()** helper only labels a test; it does
not suppress errors, invert assertions or accept the faulty result. A corrected
production implementation can satisfy the existing assertion without removing an
expected-failure annotation. All 18 recorded failures are contract assertions;
there were no extraction, missing-global or adapter exceptions in the final run.

The suite follows existing CPU-test extraction patterns from numeric-display,
affine-source-invalidation, transform-metadata-work, transform-background-work,
animation-transaction and texture-history-fixture. It loads actual embedded code
and complete pure kernels in Node **vm**, preserving shipped function bodies.
Source boundaries are asserted. Potentially adversarial parser fuzzing executes
under a VM deadline. The script writes no reports, fixtures or cache files.

### Evidence levels

1. **Executed production JavaScript:** parser, formatter, registered event handlers,
   affine math, hierarchy composition, binary UI snapshot codec, checkpoint/restore,
   chronological arbitration, resource admission, cage transforms and welding.
2. **Executed production orchestration with explicit boundary adapters:** DOM event
   delivery, native record/publication transport, GPU copy/readback descriptors and
   resource destruction counters. These adapters do not replace the logic under
   test. The memory interleave uses logical resident archive sizes instead of a
   wasteful 256 MiB allocation.
3. **Static checks/review:** WGSL branch wiring, pipeline constants, renderer teardown,
   callback registration, final-pointer application and source publication order.

There is **no claim of real WGSL compilation, rendered pixels, GPU completion or
physical VRAM reclamation, OS pointer-lock behavior, native C++ execution, universal
race coverage, or complete application coverage**. Native/browser acceptance lanes
remain separate. In particular, component restoration is verified through the
native boundary, not by an actual GPU Delete immediately after Undo.

## AGENTS.md coverage map and native-test boundary

The complete document was reviewed. This task concentrates executable additions
on the five requested core groups; unrelated contracts are not marked closed
merely because their section was read.

| AGENTS.md section | Audit disposition and remaining boundary |
| --- | --- |
| Development, lines 3–12 | Embedded ownership and existing test conventions followed; only the two authorized files created. No parallel runtime or production changes. |
| Ownership, GPU data and history, 13–25 | Actual chronological arbitration, both Redo branches, no-op/cancel handling, 256/64 MiB admission, metadata count, camera/playhead restoration and resource leases exercised. Canonical GPU topology/normal execution remains a hardware lane. |
| Affine frames, pivots and numeric editing, 26–36 | All requested parser/editor, relative-frame, pivot, polar, shear and Rescale themes exercised. Findings N1–N6, A1–A2 and H3 expose independent HTML paths despite analogous C++ tests. |
| Gizmo and gesture ownership, 37–53 | Q/S API transitions, hit priority, hard/tangent eligibility, finalization/weld, all-window cache clearing, pointer-lock lifecycle and transform backgrounds exercised or source-checked. GPU snap winners, real touch delivery and screen-space artwork require browser qualification. |
| Views, selection and camera ownership, 54–76 | Nine shading states and stored index order, camera index validation, camera-preserving history, plainSurfaceWire routing and geometric-plane/resource ownership covered. Actual clipping, opaque/transparent line visibility and click-stack pixels are not certified. |
| Detached windows and Scene Doc, 77–86 | Shared-scene view cleanup and detached resource isolation exercised. Real popup focus/permissions, Doc transport leases, IME and close/seal behavior remain with the existing documentation/popup suites; no closure claim here. |
| Browser, copies, generators and stock assets, 87–107 | Selected roots, full-affine reparenting, Cloner input policy, nested Instance pivot cancellation and copy-history camera-preservation wiring reviewed. Stock asset generation, file watchers and full occurrence publication are outside these CPU additions. |
| Spline sources, evaluation and tools, 108–147 | Actual cage kernel validates tiny-control fixtures and executes transform/weld; geometry-dependent pivot freeze ordering is checked. Surface tessellation, masks/UV remapping after GPU topology operations and broader modeling tools retain their own lanes. |
| Appearance and render snapshots, 148–172 | Actual pipeline-descriptor specialization, transparency bypass, background invalidation, resource retirement and history leases exercised. Material shading, atlas pixels and path-tracing quality are not inferred from descriptors. |
| Animation and Morph, 173–184 | Current playhead and camera restoration routing exercised. Morph callbacks are explicit adapters in gesture tests; solve/physics/animation trajectory correctness is not newly qualified. |
| Persistence and files, 185–209 | Real binary HASH UI snapshots and legacy shading index/schema contracts used. Full nine-mode file save/open, importer families, permissions, streaming and offline installation were not rerun. |
| AI, author data and programs, 210–239 | Actual parameter validation/patch path used in N4; view.set's shared Q/S setter checked; history author-data preflight exercised. Program execution, CAS and broader API/Doc barriers retain their existing suites. |
| Change-impact map and verification, 240–261 | CPU/source results kept separate from hardware; focused standalone run and exact source identities recorded. No unrelated aggregate suite or source-baseline rewriting. |
| Embedded popup resources, 262–264 | Detached host/resource ownership reviewed through actual view cleanup. Service-worker packaging, Blob lifetime across real popup Reload and PWA/offline behavior remain unexecuted here. |

### Why native tests do not close these HTML contracts

Native coverage was inspected, not rerun. The portable target in
**native/tests/CMakeLists.txt:18–105** compiles C++ core/editor/scene/geometry/I/O
sources and registers native suites; it does not execute this HTML's DOM handlers,
JavaScript history branches or WebGPU factories. Shared API scenarios likewise
cannot turn a C++ pass into a JS input/rendering pass.

| Existing native source | Analogous coverage | HTML gap exercised here |
| --- | --- | --- |
| native/src/tests/main_tests.cpp:697–811 | Parser, ordinary polar basis, gizmo drag/cancel/Undo, pivot editing | Independent numericExpressionValue/bindNumber, FM.rigid, implicit-pivot mutation and JS finalization |
| native/tests/pro/test_gizmo_selection.cpp:194–203 | Arabic-Indic/Persian/fullwidth digits and Unicode operators | HTML normalization/tokenizer divergence |
| Same file:888–916, 997, 1098–1114 | Single Move weld, cancel/multiple selections, tangent operations and rotation not welding | FrameSpline.finishTransform's missing Move-only gate |
| Same file:1310–1462 | Hierarchy/coordinate/operation combinations, scale minimum, shear and pivot cancellation | JS LCA paths, capture-phase priority, tiny-control eligibility and Q-rounded no-op history |
| native/src/tests/core_coverage_combinations.cpp:393–499 | Reflection/shear/offset/HASH combinations, reparent, full authored history and new-branch invalidation | Two JS Redo branches, GPU offload reservations, metadata byte charging and UI/camera restoration |
| native/tests/pro/test_scene_workflows.cpp:355, 1269, 1307, 2057–2061 | Reparent/cycles, Instance source-pivot cancellation, Target stretch, property sequences | JS Cloner transform-parent policy, nested occurrence paths and live pivot-freeze lifecycle |
| native/tests/pro/test_parametric_physics_matrix.cpp:399–414 | Authored origin/explicit pivot/parameter/bake lifecycle | Perspective compensating pivot and suppression of freezing during incomplete loads |

Relevant existing browser gates include numeric-display-browser, selection-gizmo-browser,
viewport-connected-browser, pointer-lock, plain-polygon-lines-browser,
surface-wire-stability-browser, transform-background-browser and
material-wire-specialization-browser. Their existence is not a recorded pass in
this audit.

## Confirmed defects

Priority convention: **P0** is an established immediate critical failure;
**P1** is author-data/topology/history loss, wrong physical dimensions or an
unaccounted large-scene memory obligation; **P2** is a narrower contract failure,
extreme-input defect or qualified concurrency/resilience defect. Priorities describe
engineering impact, not measured frequency in user sessions.

| ID | Priority | Owning symbol / exact source | Confirmed outcome |
| --- | --- | --- | --- |
| W3C-N1 | P2 | numericExpressionValue, 17187:1; normalization 17188:3; tokenization 17194:7 | Arabic-Indic and Persian digits are rejected |
| W3C-N2 | P2 | numericExpressionValue, 17188:154 | Leading = prevents scalar decimal-comma normalization |
| W3C-N3 | P2 | numericExpressionValue, 17188–17189 | Raw input can exceed 4096 characters before the limit applies |
| W3C-N4 | P1 | bindNumber, 20964:3, 20976:3, 20997:3; FrameParameters.validate 19934:2; parameterPatch 20186:3 | Finite input can persist Infinity into a built-in parameter |
| W3C-N5 | P2 | finishNumericDrag 21002:1; blur/visibility handlers 21005–21006 | Interrupted scrub commits instead of rolling back |
| W3C-N6 | P1 | bindNumber conversion/clamp 20964:3, 20967:3; numberOptions 21030:3 | Valid 0.01 mm module becomes 10 mm in metre display units |
| W3C-A1 | P1 | applyObjectDelta 32257:5 / 32260:33; frameSnapshotsEqual 32209:5; commitFrames 32210:5 | Quantized identity gesture authors pivot, adds Undo and destroys Redo |
| W3C-A2 | P2 | FM.rigid, 31856:7 | Finite invertible high-anisotropy matrix produces non-unit gizmo basis |
| W3C-H1 | P1 | captureUndo 40573:5 / 40574:7; endTransform 41263:5 / 41266 | Cancel/return-to-start polygon gesture irreversibly clears both Redo branches |
| W3C-H2 | P2 | archiveRedoRecord 40538:5 / 40541:7; reserveUIUndo 47363:5 | Unreserved awaited Redo readback over-admits RAM |
| W3C-H3 | P1 | snapshotFrames 32204:5; commitFrames 32210:5; trimMetadataHistory 40508:5; frameUIUndoBytes 20672:1 | Retained affine metadata is absent from RAM admission accounting |
| W3C-G1 | P2 | createViewGizmo 40990:5; capture handler 40991:774 | Axis Scale handles lose priority to an overlapping spline control |
| W3C-G2 | P2 | singleSelectedControl 41009:5 / 41009:274 | Two tiny-separated selected controls are treated as one hard vertex |
| W3C-G3 | P1 | weldSingle 25774:3; finishTransform 25781:3 / 25781:389; completeGizmo 41126:5 / 41128:223 | Accepted spline Rotate/Scale can weld away an independent vertex |

### N1 — Unicode decimal digits

The actual parser returns null for **١٢٣**, **۱۲۳** and **−١٢+۳** instead of
123, 123 and -9. NFKC handles fullwidth forms but does not map Arabic-Indic and
Persian decimal digits to ASCII; subsequent numeric regular expressions use ASCII
digit matching. Fullwidth digits and the supported Unicode minus/dashes pass the
adjacent controls. The native test matrix explicitly accepts these digit families,
so existing C++ coverage concealed no JS guarantee.

Repair direction: normalize the supported decimal-digit families before tokenization,
with the raw-length guard first, and retain the same finite-result contract.

### N2 — Prefix ordering breaks scalar decimal comma

**1,5** evaluates to 1.5, while **=1,5** returns null. The scalar-comma recognition
runs before the optional leading equals sign is removed. This is an ordering
defect between two supported syntax forms, not a request to introduce ambiguous
decimal commas into function argument lists.

Repair direction: remove the accepted prefix before scalar-comma recognition.
Keep min(1,2) and other function commas unambiguous.

### N3 — The input limit excludes preprocessing work

The reproducer supplies **65,535 spaces followed by 1**, 65,536 characters total.
The parser returns 1. Its 4096-character guard is reached only after
String conversion, NFKC normalization, replacement and trimming. Oversized padded
input therefore bypasses the intended work boundary.

This establishes a preprocessing-limit bypass. It does **not** establish an
observed browser hang, superlinear complexity or a particular denial-of-service
duration. Normalized over-limit expressions and deep parentheses are rejected;
2,000 deterministic fuzz cases return finite values or null under the VM deadline.
Repair direction: bound raw textual input before normalization and retain the
normalized/token/nesting bounds.

### N4 — Finite parsing is insufficient after unit conversion or stepping

The parser accepts finite **1e308**. With kilometre display units, bindNumber's
length setter multiplies it by 1e6 and produces Infinity. The reproducer continues
through the **actual gear descriptor, FrameParameters.validate and parameterPatch**:
the authored owner ends with **params.module === Infinity**.

The downstream guard does not rescue this built-in path: validate skips keys with
no fieldOptions, and the gear descriptor at 19721 has none. The Attributes binding
at 21154 uses this patch path. Separately, a wheel increment from finite
1.79e308 overflows and passes Infinity to the numeric setter. Both are failures
after successful finite parsing.

Repair direction: check finiteness after arithmetic, rounding and unit conversion
and before stage/set/publication. Preserve the last valid canonical value. Basic
type/finiteness validation must not depend on optional UI field metadata.

### N5 — Blur/hidden-document incorrectly accepts an active scrub

Start at 5, scrub to 5.2, then deliver window blur or visibilitychange with hidden
document. Both actual registered global handlers keep 5.2 and create one history
entry. They call finishNumericDrag, which dispatches the accepting _scrubEnd.
The contract requires interrupted gestures to restore their authored start.

Escape and pointercancel are positive controls: they restore 5, release capture,
create no entry and reject subsequent stale movement. Ordinary field blur after
typing remains a separate accepting action.

Repair direction: route interrupted scrub cleanup through cancelNumericDrag,
including correct emitting-document ownership for detached hosts.

### N6 — Dimensional limits are applied in the wrong unit space

The actual numberOptions('gear','module') declares a canonical minimum of
**0.01 mm**. In metre display units, entering **1e-5 m** is exactly that valid
minimum. Actual result: **10 mm**, a factor of 1000 larger.

bindNumber converts get/set to the display unit but leaves min/max in their
original numeric magnitude; clamp consequently treats 0.01 as metres. Display
units thereby alter authored geometry constraints. This is P1 here because it
silently changes a valid physical dimension, not just its label.

Repair direction: apply limits/rounding in a clearly defined canonical unit space,
or convert every relevant limit and step consistently into display space. Keep
the current no-typing/no-round-trip-mutation behavior.

### A1 — Quantized identity movement freezes a pivot and manufactures history

The integrated reproducer executes gizmoMatrix (41072), applyGizmoEvent (41097),
applyObjectDelta, completeGizmo (41126), snapshot comparison and commitFrames.
A mesh with implicit pivot has local bounds [1,2,3] to [5,6,7]. An accepted
eight-pixel drag corresponds to 0.1 world unit, while Q uses step 1. The accepted
transform is identity.

Actual result: one Undo entry, empty Redo, and a newly written pivot at [3,4,5].
Expected: no entry, unchanged Redo, still-implicit pivot. applyObjectDelta
unconditionally freezes pivots before discovering that the transform has no
effective change. The new record then makes frameSnapshotsEqual return false.
The equivalent cancelled gesture correctly restores implicit metadata and Redo.

Repair direction: preserve lazy pivot state until an effective accepted edit,
or roll back provisional freezing when the authored transformation is a no-op.

### A2 — Polar iteration lacks convergence for extreme but finite frames

For **diag(1e-12,1,1)**, FM.rigid returns first-column length
**1.2494946899444135**, squared norm **1.561236980199286**, and determinant
1.2494946899444135. For diag(1e-13,1,1), length becomes 9.131567900890115.
The input is finite and invertible; forty unscaled Newton iterations after the
maximum-column normalization are insufficient.

The suite also passes 64 ordinary reflected/sheared polar cases and 128 affine
inverse/point round trips. This defect is qualified as extreme-condition robustness:
minimumScaleSize at 32354 constrains individual ordinary UI gestures. Imported,
plugin-authored and composed frames can still reach a wider condition range.
Repair direction: use scaled iteration/residual validation and a defined fallback,
without replacing the authored affine matrix with its rigid basis.

### H1 — Geometry preparation destroys Redo before acceptance

captureUndo calls releaseRedo immediately, before the held gesture is accepted.
endTransform restores/discards its GPU snapshot on cancellation or zero effective
delta, but cannot recover the already discarded UI and metadata/geometry Redo.

Both reproductions start with an existing entry in each branch. The gesture moves
away far enough to admit preparation; one case cancels, the other returns to its
press position and releases. Actual final branch lengths are [0,0], expected [1,1].
Separate positive assertions verify that the cancelled/no-op GPU Undo itself is
discarded and its three buffers are released.

Repair direction: defer branch invalidation until successful effective commit, or
retain rollback ownership of both branches throughout tentative preparation.

### H2 — Redo offload checks capacity but does not reserve across await

archiveRedoRecord checks the sum of undoBytes, undoReservedBytes, UI bytes and the
incoming record, then awaits nativeReadGPU without reserving the incoming bytes.
It subsequently increases undoBytes without checking capacity again.

The deterministic interleave models a retained object-copy archive in metaUndo
of limit minus 16 bytes, plus a 16-byte Redo record. While its readback is awaiting,
reserveUIUndo admits another 16-byte UI snapshot. Completing the readback yields
**268,435,472 bytes**, exceeding the 256 MiB limit by 16. The existing logical
archive is explicitly owned; no hundreds-of-MiB fixture allocation is needed.

Direct commit/checkpoint at 20677/20676 has no undoBusy guard, unlike API admission,
so an admitted UI edit is a relevant boundary. This test proves the accounting
interleave, not actual browser timing or measured process RSS. undoObjectCopy at
40516 has a related unreserved awaited archive path requiring the same review.
Repair direction: reserve before the first await and release/transfer the
reservation exactly once on success, failure and cancellation.

### H3 — Affine metadata is retained but absent from the RAM budget

The small execution witness uses the actual snapshotFrames, frameSnapshotsEqual,
commitFrames, trimMetadataHistory and reserveUIUndo. One transformed owner retains
two independent 12-Float64 matrix copies and two independent 16-Float64 world
arrays in metaUndo.before/after: **448 bytes**, before Map/object overhead.
Nevertheless reserveUIUndo(0) reports all **268,435,456 bytes** as available.

frameUIUndoBytes counts binary UI snapshots and plugin leases. undoBytes tracks
geometry and copy archives. Neither charges these metadata frames; the 100-action
limit is a count bound, not a byte bound.

A conservative consequence using only world arrays:

    128 bytes × 2 snapshots × 100 actions × 10,486 objects
      = 268,441,600 bytes > 256 MiB

With authored matrix and pivot arrays:

    (128 + 96 + 96) bytes × 2 × 100 × 5,000 objects
      = 320,000,000 bytes

These are lower-bound arithmetic examples, **not an observed RSS stress test**.
The finding is retained-history under-accounting, not a permanent resource leak.
Repair direction: charge retained metadata snapshots, including Redo, through
the same admission/retirement policy while retaining the independent 100-action cap.

### G1 — Explicit axis Scale loses capture-phase priority

createViewGizmo protects only the exact part string **scale**. Generated axis
parts are **scale0**, **scale1**, **scale2**; all three are forwarded to the canvas
when an active spline control overlaps them. The real registered capture handler
runs before the bubble-phase gizmo handler, so its stop/forward decision loses
the explicit Scale action.

Uniform Scale and the intended control/navigation forwarding are passing controls.
Repair direction: share a Scale-family predicate with transform dispatch rather
than testing the uniform part alone.

### G2 — Tiny multiselection is mistaken for one hard control

The test now builds a **valid, nondegenerate two-segment cage** through the shipped
FrameSplineKernel:

    a = [0,0,0]       to c = [0,1,0]
    b = [1e-9,0,0]    to d = [1,1,0]
    selected vertices = {a,b}

validateSpline reports ok with no errors/warnings. Actual componentEdges,
editPlan and selectedControls return two distinct selected vertices. Their
derived bounds have diagonal 1e-9. singleSelectedControl returns true because it
uses a fixed 1e-8 bounds threshold without checking logical cardinality, then
examines the first matching point. drawGizmo at 41046/41053 suppresses Rotate/Scale.

Repair direction: count selected logical controls first. Do not infer identity
from the spatial extent of two different vertices.

### G3 — Rotate/Scale can delete a vertex through automatic welding

The fixture has two independent segments and four vertices. One selected vertex
has a real tangent, so rotation/scale handles are eligible. A previously relocated
component pivot allows the selected [1,0,0] to reach an independent stationary
vertex by either a 90-degree rotation to [0,1,0] or scale ×2 to [2,0,0].

The test executes the shipped applyTransform, completeGizmo, finishTransform,
weldSingle and FrameSplineKernel welding. Before completion both points exist;
accepted Rotate and Scale each reduce the vertex count **from 4 to 3**.
The outer gesture knows its kind but passes only accept to finishTransform,
which unconditionally attempts single-vertex welding.

Completed Move welding, stationary destination position, remapped selection,
cancel/untouched cages and multiple-vertex exclusion are passing controls.
Rendering, Morph notifications and history publication are adapters; topology
transformation/welding are real code.

Repair direction: carry explicit Move-only weld admission through gesture and
numeric completion. A resulting matrix alone is not a reliable user-operation
identity. The analogous polygon gate is a separately qualified risk below.

## Passing invariants and edge-case coverage

### Numeric editing

Precedence, right-associative powers, unary signs, functions/constants, scientific
notation, fullwidth digits/operators, Unicode minus/en/em dashes, scalar comma,
negative zero and subnormal scalars execute correctly in the tested cases.
Invalid/incomplete/code-like inputs and nonfinite final parser results return null.
The fuzz matrix contains 2,000 deterministic inputs.

Relative zero tolerance matches 16 machine epsilons at the supplied vector scale.
Actual HUD bindings use one revolution for rotation, selection size for position,
and consistent conversion through all seven display units. Tiny real scalars and
thin nonzero dimensions remain visible in the formatter fixtures.

Focus/Enter/blur/Escape without typing preserves exact authored values and no
history; explicitly typed zero remains an edit. Active refresh preserves expression
and caret. Deferred Cloner/Tree wiring, composition suppression, exact starting
values for arrows/scrub, modifier ownership, completed wheel transactions,
matching pointer IDs, Escape/pointercancel rollback and stale movement suppression
are exercised.

Actual FM/rescaleScene tests confirm ×10/÷10, selected-root filtering, fixed pivot,
no double transform of a selected child, unchanged unrelated roots, affine shear,
and empty-selection scaling about world zero while retaining empty selection.
The Rescale fixture counts the real call to its commit boundary; it does not
substitute that count for an independent GPU-history acceptance result.

### Frames, pivots and history

The tests cover exact Float64 packing, reflected/sheared inverses, ordinary polar
bases, both directions across a lowest common ancestor, shared huge-ancestor
cancellation without evaluated-world reads, unique Target/Camera fallback, actual
Cloner parent policy and two nested Instance pivot cancellations.

Polygon pivots use own geometry; Group/Target retain origin; Extrude uses generated
local minimum with empty-origin/explicit overrides. Ancestors freeze before a
child change, once only; loading/finalization suppress incomplete freezes.
Parent/child transforms and reparenting retain full shear. Perspective and
detached-Perspective creation use ordinary compensating pivot metadata.

UI snapshot trimming enforces its 64 MiB byte boundary, counts Redo/plugin leases
and pending geometry reservations, and retains aligned sequence stacks. Metadata
count trimming retains the latest 100 actions. Oversized geometry stays GPU-owned.
Ordinary offload reserves before awaiting, publishes exact copied bytes, and
releases reservations/resources correctly on interruption or rejection.

All six UI/metadata/geometry chronological orderings execute Undo and Redo in the
right order. History admission waits for pointer work and final selection, retires
requests from replaced scenes and recovers after a rejected request. UI no-ops
preserve both Redo branches. Unrelated Undo/Redo preserves the live playhead and
camera navigation; authored camera/timeline changes remain undoable. Author-data
preflight occurs before UI stack movement.

### Gestures, rendering routes and resource lifetime

All 27 combinations of valid initial Q/S state and undefined/false/true API writes
remain mutually exclusive. Triangle hit ordering/clipping, live tangent eligibility,
per-view reflection-sign wiring, one eligibility computation per draw, and clearing
SVG content/hit caches in eight main/additional view stubs are checked.

Actual pointer-lock registrations are driven through edge/interior/hover,
negative-monitor coordinates, pending/delayed acquisition, native-owner detection,
one coalesced centre-warp contribution, residual movement, subsequent large deltas,
release/cancel/blur/hidden/Escape and delayed acquisition after termination.
The request retains platform acceleration. These are state-machine/handler
results, not native OS pointer execution.

All nine Surface/Lines combinations round-trip through the shared mapping. The
exact legacy stored index order is retained, and validNativeCamera accepts 0–8
while rejecting invalid/fractional/nonfinite indices. This is mapping/schema
qualification, not a full nine-mode HASH file round trip.

Actual material-pipeline factory descriptors cover 32 combinations of projection,
plain/classified geometry, mapped/unmapped material, opacity and surface-wire
routing. Vertex/fragment constants agree. Static WGSL checks cover reciprocal-W
barycentrics, physical-pixel derivatives, plain-surface cage-mask bypass and
fragment-derived planes. Shader compilation and line images remain unexecuted.

Transform-background tests verify stationary reuse; moving-only edits; static,
camera, appearance and viewport invalidation; transparency/no-motion/whole-scene/
Off bypass; touching-neighbor inclusion and bounded fallback. Resize retires old
color/depth/ID/plane targets; plane accounting is 16 bytes/pixel. Ending cleanup
retains normal scene instance buffers while releasing background-only buffers.

Actual dropView/retireViewSurface and mask/OIT clearers retire 14 owned resources
of one detached view exactly once while keeping another view. Actual releaseGPU
and disposeMesh release owned buffers, retain a live history lease and destroy its
allocation after the lease ends. Renderer-teardown and gesture-cancel callback
wiring are also checked statically.

## Additional qualified risks and semantic edges

These are **not additional failing-test IDs** and must not be reported as
hardware-confirmed defects.

| Priority / category | Exact source / symbol | Observation and remaining qualification |
| --- | --- | --- |
| P2, partial-allocation resilience | index.html:38949–38950, transformBackground | Resize releases old targets before creating/publishing all replacements. No local unwind protects intermediate allocations/bind-group construction. A thrown creation can orphan a new allocation or leave the old entry pointing at retired targets. Normal resize/teardown passes; allocation/device-loss fault behavior was not exercised. |
| P2, compact-cloud routing | 38910–38915 renderGeometry; 37988 drawCloudInstances | Cloud drawing is not obviously filtered by the same moving/stationary include predicate. Mixed compact clouds and cached backgrounds need a real GPU reproduction for stale/duplicated content. |
| P2, non-Move polygon weld gate | 41200–41202 weldMovedVertex; 41266 endTransform | Operation kind is absent from the acceptance guard. This resembles the fully executed spline G3, but polygon welding depends on GPU results and was not executed here. |
| P2, visibility lifecycle | 20962 pointer-lock handler; 41133 gizmo blur; 41605 visibility handler | Locked navigation cleanup passes. Ordinary gizmo cleanup relies on blur/capture loss; the shown visibility path explicitly cancels touch navigation and checks the lexical main document. Hidden detached hosts without the expected blur sequence need browser qualification. |
| P2, tiny affine values | 31859:7 FM.equal; 32195:5 putFrame | Absolute 1e-12 near-identity comparison can erase tiny authored translation. This is wider than display-only relative tolerance; the full numeric-to-transform user path was not reproduced in this suite. |
| P2, extreme inverse range | 31850 FM.inv | Determinant overflow/underflow can reject mathematically invertible diag(1e±200). Supported affine magnitude/condition policy should be explicit; no ordinary UI path claimed. |
| P2, plugin pivot cancellation | 32377 finishNumeric | Plugin branch can call commitFrames for pivotOnly even when accept is false; correctness depends on plugin.finish(false) restoring the pivot. No end-to-end plugin witness; inspect owning plugin before changing. |
| P2, tiny tangent eligibility | 41009 singleSelectedControl | Absolute 1e-12 tangent-component threshold treats smaller nonzero tangents as hard. G2 establishes cardinality failure; this threshold is a related scale-policy limitation. |
| P2, horizontal wheel input | 20997 _stepWheel; 21015 wheel router | deltaY=0 with horizontal movement is treated as decrement, e.g. 5 becomes 4.9 and commits. Decide whether horizontal-only input should be ignored. |
| P2, finite-intermediate policy | 17195 and 17219–17223 numericExpressionValue | sign(1e309), min(1/0,2) and atan(1/0) can return finite values because only the final result is checked. No nonfinite output escapes this parser route; distinguish this semantic choice from N4's actual authored Infinity. |
| P2, grammar divergence | 17188–17223 numericExpressionValue; native test_gizmo_selection.cpp:188–203 | Native accepts Unicode multiplication/division and comma arithmetic that HTML rejects. AGENTS specifies scalar comma, so comma-arithmetic parity is not asserted as a mandatory HTML behavior. |

## Repair order and acceptance criteria

1. **Protect authored values and topology:** fix N4 post-operation finiteness,
   N6 canonical-unit limits, and G3 explicit Move-only welding. Retain the current
   invalid-text/no-typing controls and stationary-destination/multiselection controls.
2. **Make tentative gestures history-neutral:** fix A1 provisional pivot writes
   and H1 early Redo destruction. Accept, cancel, return-to-start and quantized-zero
   must each preserve the correct chronology.
3. **Use one complete RAM ledger:** fix H3 metadata charging and H2 awaited
   reservations; include Undo, Redo, pending work and pinned ownership, with the
   existing UI-byte and metadata-count limits still independently enforced.
4. **Close narrower input/math gaps:** N1–N3 normalization and preprocessing
   boundaries, N5 interrupted scrub cancellation, G1 Scale-family priority,
   G2 logical selection cardinality and A2 converged rigid-basis validation.
5. **Qualify the affected hardware paths after fixes:** actual numeric browser
   interactions; spline/polygon gesture completion; both storage backends;
   active/passive/detached views; transparency and line modes; device-loss and
   allocation-failure cleanup. Missing hardware runs must stay explicitly unavailable.

All repair suggestions are review guidance only. The authorized deliverable is
the executable audit and this report; **index.html and native/src/** were not edited.
