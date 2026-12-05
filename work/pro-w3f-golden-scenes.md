# Product golden HASH scenes — W3F

## Acceptance status

**The six original fixtures are valid, deterministic and compact. The strict cross-engine preservation gate is FAIL on the tested `origin/main` revision.**

Linux verification on 2026-12-05 completed **12,993 recorded checks**. All six scenes pass byte determinism, production Web decoding and authoring validation, independent feature coverage, native open/import, finite geometry/bounds/normals, native feature inspection, and native reopening of their exported files. There are **74 failed preservation assertions**, caused by the five production defects described below. The validator exits **1**; there is no expected-failure allowlist or mode that converts these regressions to success.

The six committed `.hash` files total **100,668 bytes**, or **5.0334%** of the strict **2,000,000-byte** aggregate budget. No production source, `index.html`, existing test, or existing scene was modified. Only the requested generator, validator, six fixtures and this passport are added.

The requested condition that all six strict tests pass cannot be certified without production fixes outside this change's permitted paths. This report separates a successful scene load from a successful preservation round-trip. Browser GPU rendering, Windows DX12 rendering and sustained physics playback were **not run** in the Linux CPU environment.

## Reproduction

Run from the repository root with a current Node runtime providing `Blob` and `DecompressionStream` (tested with Node 24.22.3):

```bash
node tests/scenes/generate-pro-product-scenes.mjs
node tests/scenes/generate-pro-product-scenes.mjs --check

FRAME_NATIVE_CORE_BRIDGE=/absolute/path/to/frame_core_bridge \
  node tests/pro-w3f-golden-scenes.mjs \
  --report=/tmp/pro-w3f-validation-linux.json
```

`--check` does not write files. The validator also never rewrites fixtures. It independently generates the full batch twice in memory and compares both generations with every committed byte. A separate `--check` invocation verified the bytes in a fresh Node process.

Windows can run the same validator against its actual native bridge:

```powershell
node tests/scenes/generate-pro-product-scenes.mjs --check
node tests/pro-w3f-golden-scenes.mjs `
  --binary=C:\Frame\native\build\Release\frame_core_bridge.exe `
  --report=$env:TEMP\pro-w3f-validation-windows.json
```

Exit codes are **0 = every check passed**, **1 = regression or invalid fixture**, **2 = native bridge unavailable**. An explicit nonexistent `FRAME_NATIVE_CORE_BRIDGE` was tested: the suite reports `BLOCKED`, exits 2 and reports zero checked scenes. A missing native executable is never a native PASS. `--binary`, the environment override, standard native build locations and `PATH` are supported; an explicit override is authoritative.

The Linux bridge was built from the unmodified repository core:

```bash
git clone --depth=1 --branch v1.3 \
  https://github.com/zeux/meshoptimizer.git /tmp/frame-w3f-meshoptimizer
cmake -S native -B /tmp/frame-w3f-build \
  -DFRAME_CPU_TESTS_ONLY=ON -DCMAKE_BUILD_TYPE=Release \
  -DFRAME_MESHOPT_DIR=/tmp/frame-w3f-meshoptimizer
cmake --build /tmp/frame-w3f-build --target frame_core_bridge -j3
```

The actual build and temporary JSON/log reports were kept outside the repository. No replacement bridge, mocked C++ geometry implementation or modified runtime was used.

## What the validator establishes

The generator extracts the shipped `FrameHash`, SPL1 codec, `FrameSplineKernel`, plant definitions and authoring validators directly from `index.html`. Extraction anchors fail visibly if the production code moves. The only host stub says that no optional plugin is loaded. It writes supported, **uncompressed HASH v1 records**, avoiding compressor-version differences in golden bytes. Stable namespaced SHA-256 identities, fixed seeds, explicitly ordered records and an embedded deterministic 4 × 4 PNG eliminate random UUIDs, dates, external images and network dependencies. Native-generated plant surfaces and textures are regenerated on load.

The validator executes these stages for each scene:

1. **Determinism:** exact six-file manifest, byte-for-byte regeneration twice, equality with committed data, per-file SHA-256 and aggregate byte budget.
2. **Web decode:** every physical record through production `FrameHash.index/read`, every SPL1 shape through its production decoder, finite stored numbers, valid geometry indices, finite ordered raw/cage/world bounds, invertible affine matrices, valid identities/references and acyclic hierarchy. Camera records and embedded material maps are checked.
3. **Feature coverage:** independent assertions for the intended content, production authoring/cage schema validation, real spline boundary differentials and real Web CPU plant generation. A syntactically valid scene with a missing feature fails this stage.
4. **Native load:** `scene.open`, `scene.inspect`, `diagnostics.import`; all 103 authored entity IDs/names/parents inspected across the suite, with zero entity errors and zero unknown HASH records.
5. **Native geometry:** every nonempty evaluated owner mesh, plus required named outputs, through `diagnostics.mesh` and `diagnostics.normals`. All vertices and indices are checked; every stored normal is checked by the production diagnostic. Returned normal samples are additionally finite and approximately unit length. The 66 inspected meshes account for 72,216 native stored vertices and 36,496 triangles in this run; these are scene mesh statistics, not an estimate of GPU draw work with instances.
6. **Native features:** exact Doc text, the independent Bezier sample, six expanded Cloner occurrences, physics configuration, SceneControl source/widgets and readable plant metadata.
7. **Preservation:** native `scene.export`, declared byte count/SHA verification, production Web decoding of the export, shipped HTML authoring validation, then semantic comparison of all original entities, transforms, pivots, shapes, controls, tags, masks, UVs, materials, images, cameras and metadata.
8. **Native reopen and cleanup:** the exported bytes reopen with zero entity errors and all IDs, and the bridge exits cleanly.

Preservation permits only identified equivalent representations: omitted identity pivots and empty/default authoring, omitted all-zero image slots, zero tails in masks, map ordering, `soft:false` omitted as its false default, and tightly bounded Float32 metre/millimetre conversions. Spline/affine doubles use a much tighter tolerance. Light temperature allows the native RGB-to-Kelvin inverse-fit tolerance of 10 K. New procedural plant materials/slots are allowed, but every originally authored material and slot must survive. Derived cells/allocation counters are not treated as authored surface topology.

**There is no tolerance for a missing true flag, tag, mask, vector channel, source mesh or saved camera.** Native-export byte determinism is not claimed: generated plant asset IDs and PNG output may vary. The required deterministic artifact is the generator's original compact fixture.

## Manifest and measured Linux results

### Committed source bytes

| Fixture in `tests/scenes/` | Bytes | Entities | Authored materials | Camera objects | SHA-256 |
| --- | ---: | ---: | ---: | ---: | --- |
| `pro-cad-assembly.hash` | 16,093 | 31 | 3 | 1 | `961ec71c6fa98bb49fa2c4651fac3f06dc832d8a9a587c0a327dfa18580eec35` |
| `pro-spline-industrial.hash` | 12,526 | 6 | 3 | 1 | `34205c3dd8e0483101c63c50f4d9df85abefb08a802446a73631a8f1e9d9afbf` |
| `pro-materials-lighting.hash` | 18,113 | 24 | 16 | 2 | `23e38ffd29f49cf46e4da24029942fb7910879e91b4359afe128fe461a1f37cc` |
| `pro-animation-physics.hash` | 13,584 | 11 | 3 | 1 | `b63cc1b6b9ea7fad8b3109921865b0de92df1eca6d5179949e8ba2e6c38ad809` |
| `pro-large-scale-10km.hash` | 6,352 | 11 | 2 | 2 | `c3d0a57442435cb2c3703d31a841000633068e67b9bf6b2169d47a189fa8360c` |
| `pro-organic-landscape.hash` | 34,000 | 20 | 1 | 1 | `9486d70019a710a1fd9434b2bbfca55982719152e30ed3a7640ad34f07362687` |
| **Total** | **100,668** | **103** | **28** | **8** | **Limit: 2,000,000 bytes** |

### One recorded CPU run

All times below are milliseconds from the final focused validation run. Native open includes completion of the production CPU generators and bridge transport. Web decode is binary/authoring decoding, not time to the first browser frame. Process startup is outside the native open timer. These single-run timings are evidence of completed loading, not hardware performance thresholds or statistical benchmarks.

| Scene | Web decode | Native open | Native export | Export Web decode | Native reopen | Meshes checked | Native triangles | Preservation failures |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| CAD | 4.88 | 55.93 | 0.39 | 13.86 | 51.34 | 18 | 17,966 | 1 |
| Industrial spline | 1.80 | 1.45 | 1.05 | 6.29 | 3.69 | 3 | 1,782 | 55 |
| Materials/light | 2.57 | 1.39 | 0.52 | 9.17 | 1.70 | 20 | 3,234 | 1 |
| Animation/physics | 1.48 | 0.96 | 0.58 | 5.95 | 1.41 | 5 | 756 | 15 |
| 10 km | 0.83 | 0.58 | 0.24 | 3.03 | 0.66 | 3 | 36 | 1 |
| Organic landscape | 2.96 | 37.66 | 93.05 | 555.68 | 179.26 | 17 | 12,722 | 1 |

Native export byte sizes were respectively **12,736 / 13,884 / 12,817 / 9,394 / 4,643 / 2,137,495**. The landscape exporter includes generated bark/foliage assets and grows to over 2 MB; this is deliberately measured. Those generated exports are not the six committed compact fixtures and are not substituted for them. Replacing the landscape golden with that export would violate the requested aggregate source budget.

Environment: Linux 6.18.64 x86_64, AMD EPYC 9V45 host, Node 24.22.3, GCC 14.2.0, CMake 4.5.1, Release CPU bridge. The host is shared; timings can vary.

| Provenance | Value |
| --- | --- |
| Tested production baseline | `a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a` |
| `index.html` SHA-256 | `89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa` |
| Linux `frame_core_bridge` SHA-256 | `37d91433a55379f1f490e59d4ecbddc858ace31ee19e1f7a9256e229111330f1` |
| meshoptimizer v1.3 commit | `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` |

## Passport 1 — CAD assembly

**File:** [pro-cad-assembly.hash](../tests/scenes/pro-cad-assembly.hash). Millimetre-scale mechanical display, 31 entities, saved assembly overview and three materials.

The live assembly contains a DIN 912 M6 × 20 bolt, regular M6 nut, DIN 125 washer and installed bolt Instance; a 20-tooth module-2 involute gear and 24-tooth GT2 pulley under Extrude; a Lathe seal; a curved Sweep tube; a Boolean plate with a through bore; overlapping blocks under Unite; and Symmetry mounting lugs. The bolt sits five levels deep when the leaf is counted. Three ancestors have nonidentity pivots. `Sheared bracket frame` contains explicit shear terms 0.18, 0.06 and 0.12.

The three folded polygon coupons share actual **20° and 60°** folds and use crease thresholds **15° / 44° / 80°**. They exercise both hard, one smooth/one hard, and both smooth classifications without duplicating three large meshes. Thresholds, fold angles, hardware dimensions, generator types, shear, hierarchy and pivots are independently asserted.

**HTML visual acceptance:** inspect the saved overview, then zoom into the hardware. Check the bore is open, gear/pulley outlines differ, the seal closes and the Sweep follows its bent centreline without a twist spike. Orbit the three coupons under the same key light: the 15° coupon should retain both hard folds, 44° should smooth the 20° fold, and 80° should smooth both. Move the mounting pivot and inspect the instance to expose an accidental TRS decomposition or lost shear. Toggle Symmetry and verify opposite lugs.

**EXE acceptance:** use the same poses and inspect numeric parameters in millimetres. Confirm mirrored occurrences have valid winding/normals and inherited materials. Save a separate copy and reopen it in both engines; compare pivots, generator inputs and material assignments. The Linux native core produces 18 nonempty meshes and 17,966 triangles with finite positions/bounds/normals. The present bridge round-trip fails only the saved global viewport check, not the authored Camera object.

**Performance focus:** initial Boolean/Unite evaluation, orbit latency around crease aliases, and repeated generator edits. Record CPU rebuild time and first usable frame separately.

## Passport 2 — Industrial SplinePatch enclosure

**File:** [pro-spline-industrial.hash](../tests/scenes/pro-spline-industrial.hash). A CAD SplinePatch roof/wall, independent QuadPatch calibration block, base, light and camera.

The cage has **21 authored vertices, 32 spans, 12 filled cells**: nine curved roof cells and three planar wall cells. Span **`e31`** is intentionally dangling; its endpoint `v20` is not part of the filled surface. The source control graph, not a stored cell table, determines the surface.

Production boundary differentials establish **17 shared seams**, of which **14 are G1** and precisely **`e0/e1/e2` are hard**. Nine differential samples are checked along each seam. The maximum G1 cross-vector error is **1.3878e-17**; the hard-seam cross magnitude is **0.96542908**, approximately 74.89°. The coarse production Web surface has 20 positions and 24 triangles, 14 boundary edges, zero nonmanifold edges, zero winding errors and zero degenerate triangles. Open boundaries and the one unused span are intentional, not failed import entities.

Amber selects cells **0/1**; pale selects **6/7**. The generator authors both Web binary face masks and native `cellMasks`. The validator derives mask bits from each resolved fill's triangle count, rather than assuming a fixed triangulation. Morph contains distinct **Lift** and **Taper** poses with nonzero deltas and zero rest weights. The separate 8-vertex/12-triangle block carries a real **QuadPatch cells=24** tag.

**HTML visual acceptance:** use wireframe/control mode to identify the loose span; it must not create an extra face. Inspect a grazing highlight across the smooth roof and the hard roof/wall transition. Verify that only the specified cells receive amber/pale paint. Move Lift and Taper independently to 100 and back to 0; controls and cell boundaries should return to rest. Inspect the QuadPatch result and then its editable source.

**EXE acceptance:** repeat the cell selection and Morph inspections, including pivot-independent deformation. Native initial generation gives three evaluated meshes and 1,782 triangles with valid diagnostics. Check both the original and a separately saved copy: this scene exposes lost true `soft` flags, two missing Web material tags/masks, and the QuadPatch source being exported as the evaluated mesh. Those are reported failures; visually intact G1 derivatives alone do not prove authored metadata survived.

**Performance focus:** cell-resolution/rebuild latency after a control edit and after a Morph weight change, plus the cost of the QuadPatch source/evaluated transition. Do not equate this small acceptance scene with the existing large unique-patch stress fixtures.

## Passport 3 — Materials and lighting gallery

**File:** [pro-materials-lighting.hash](../tests/scenes/pro-materials-lighting.hash). 24 entities, 16 materials, one embedded image and two Camera objects.

The 3 × 3 sphere lattice spans roughness **5 / 45 / 90** and metallic **0 / 50 / 100**. The spheres touch the platform. Additional samples are closed SmartGlass at **IOR 1.5**, an open thin SmartGlass sheet, and SmartSSS wax with strength **85** and radius **4.5 mm**. The two alpha cards share a 4 × 4 RGBA ramp with alpha columns **0 / 85 / 170 / 255**. It is bound only as the base-color image, avoiding the current native double multiplication when one texture occupies both color and opacity slots. Cutout uses alpha mode **2**, cutoff **50**; soft transparency uses mode **3**. Both cards have explicit UVs.

Light representations are deliberately concrete:

| Category | Actual representation |
| --- | --- |
| Directional | Analytic Infinite/Directional light, intensity 85, 6500 K, angular size 12 |
| Point-like | Finite emitting sphere, diameter 12 mm |
| Spot | Emitting disk inside a matte-black tube, with an opaque back cap |
| Area | Downward-facing emissive rectangle, 95 × 65 mm |

**These are not four shared analytic light enums.** Web and Native do not both implement four corresponding analytic types at this revision. Native has Directional/Point support while the common Web light record is Infinite; the last three fixtures therefore use actual emitting geometry. Native emissive-triangle next-event estimation is not implemented, so emitter-driven convergence may be noisy and is not an equal-sample parity promise.

The two cameras have matching poses and Path tracer settings, but environments **`default`** and **`off`**. Only the default-environment camera starts enabled. Enable exactly one when comparing lighting. Both use 1280 × 720, 64 samples, realtime off as stored settings.

**HTML visual acceptance:** check decreasing highlight sharpness with roughness, metallic response across rows, refraction through the closed sphere versus the thin sheet, and light diffusion through wax. Cutout must have binary coverage around the 50% threshold; Blend must show intermediate transparency. Compare environment off/default from the identical pose. Inspect spot spill below its opening and the area emitter's orientation.

**EXE acceptance:** use the same cameras, sample count and exposure. Compare topology/alpha silhouette first, then material response; record denoiser/integrator settings with screenshots. Do not use absolute pixel equality between different integrators as a CPU codec test. Initial native diagnostics cover 20 meshes and 3,234 triangles. All original material values, image bytes, UVs and object cameras survive the measured round-trip; the saved global viewport does not.

**Performance focus:** alpha traversal, glass/SSS cost, first completed 64-sample image and convergence under environment off. Measure GPU frame/render time separately from HASH decode and image upload.

## Passport 4 — Animation, PointDeform and XPBD

**File:** [pro-animation-physics.hash](../tests/scenes/pro-animation-physics.hash). Eleven entities; frame range 0–120, opened at the rest pose on frame 0.

`Bezier carrier`, its child vane rotation, and the animated camera have keys at **0 / 60 / 120** with explicit nonzero incoming/outgoing vectors, positive time handles and `auto:false`. A Target aims the arm along local +X; another aims the camera. The independent cubic oracle at frame 30 is **`[55,22,-4.5] mm`**, and the real native `animation.trajectory` returns exactly that within the test tolerance. Linear interpolation would give `[55,17.5,0]`, so this check detects ignored handles.

The 2 × 2 diaphragm's centre `v4` moves **`[30,30,30] → [30,55,30] → [30,30,30] mm`**. It is dual authored as Web `pla:v4` and native `global.pointTracks`. Both recipes are linear between keys; at frame 30 the expected centre is `[30,42.5,30]`. Bezier coverage remains on the hierarchy/camera rather than depending on unsupported native PointDeform tangent interpolation.

The XPBD strip has **12 cage vertices, four pinned and eight dynamic masses**, six substeps, and an enabled ground plane at **Y=0** with a matching visible floor. The collider is the common ground-plane setting, not a fake sphere-collider GUID. At initial import the native tag is present but uninitialized (`particles:0`); the validator does not call that a simulation pass.

SceneControl is also dual authored. Web has a source record plus owner-scoped descriptor and provides a timeline slider and reset-to-frame-0 button. Native has a declarative source with a carrier-lift slider and **Play/Pause** buttons. These native button commands require no selected object or argument. Both sources and their owner/reference links are preserved and checked. Shared JavaScript execution in Native is not claimed.

**HTML visual acceptance:** scrub the three keyframes and frame 30, inspect editable tangent handles, then play. Confirm the vane stays under its carrier, Target directions track their objects, and the camera moves while looking at the laboratory. Open SceneControl and scrub/reset. Inspect centre-vertex deformation at intermediate frames. Start/reset physics from the appropriate physics controls and observe the pins and ground plane.

**EXE acceptance:** inspect the same authored trajectories, use the Native SceneControl slider/Play/Pause, and test actual solver motion with the strip selected. Verify finite positions through several collision events and stable pinned vertices. Native currently preserves its own `pointTracks` while destroying the Web vector PLA representation during save. Opening that export back in HTML therefore needs the strict check, even if Native playback still looks correct.

**Known simulation qualification:** Web gravity is interpreted in millimetres per second squared, Native gravity in metres per second squared; the codec does not convert it. Web damping is a loss fraction, whereas Native uses a retention factor. The file stores `[0,-9.81,0]` and `0.985`, preserving native defaults. Equal physical playback across engines is **not** certified. Settings, pin identities and geometry are checked without hiding this unit/meaning mismatch.

**Performance focus:** deterministic frame seeking, Target updates, PointDeform rebuilds and sustained XPBD stepping. Record solver time and dropped frames independently of geometry-load time. The Linux scene has five evaluated meshes and 756 triangles.

## Passport 5 — 10 km floating-origin precision

**File:** [pro-large-scale-10km.hash](../tests/scenes/pro-large-scale-10km.hash). Eleven entities, two cameras, two materials.

The root datum is exactly **`[12500000,350000,-9800000] mm`**, equivalent to **`(+12500 m,+350 m,-9800 m)`**, in Float64. The CAD source is **1 × 0.6 × 0.4 mm**, accompanied by a **0.025 mm** witness strip and nonidentity mounting pivots. A nested **2-row × 3-column Cloner → Instance** graph expands to **six** native final occurrences. The independent original source and a one-metre distant survey reference are also present.

The near eye-to-target distance is **8.72868833 mm**. The saved global viewport points at the detail, and a separate distant camera offers the site overview. Both object cameras start disabled; the close viewport is carried by `K.camera`.

This choice keeps the original scene useful while retaining an explicit test of an existing native object-camera limitation: at this revision `syncViewportFromCameraEntity` derives orbit distance from the absolute world-space camera position. Near this datum it clamps to 10,000 m, causing a 0.5 m near plane and clipping the millimetre detail. Enabling the close object camera in the EXE is an acceptance step that exposes that bug; it is not silently described as a successful near-camera render.

**HTML visual acceptance:** open at the saved close view. Orbit and make submillimetre camera moves; the witness strip, gaps and six copies should remain separated without swimming. Switch to the far camera, then return to close and verify no accumulated drift. Inspect pivot manipulation and screen selection at the datum. Repeat with the environment/viewport settings recorded.

**EXE acceptance:** first inspect the saved viewport, then explicitly enable the close Camera to test the clipping limitation. Compare the six occurrences, local dimensions and positions after selecting/reparenting without baking world coordinates into Float32 vertices. The native replica diagnostic must be scoped to the outer Cloner: consumed inner/Instance owners report zero standalone occurrences. The validator confirms six at the outer owner.

**Numerical/performance focus:** input/export Float64 matrices, positive local dimensions, witness-width recovery after subtracting the large datum, finite owner meshes and occurrence cardinality. The three stored native meshes contain 36 triangles. These CPU checks **do not establish GPU floating-origin uniform precision**, near-plane correctness or distant/near depth-buffer behavior; those require the visual/GPU steps above. Measure camera-only frame cost separately from geometry rebuilding.

## Passport 6 — Organic landscape and metadata

**File:** [pro-organic-landscape.hash](../tests/scenes/pro-organic-landscape.hash). Twenty entities: survey root, Organic SplinePatch terrain, sixteen plants, camera and light.

The terrain has **8 × 8 cells, 81 control vertices and 144 spans** over 28 × 28 metres. Each plant root sits exactly on a terrain control point, avoiding a discrepancy between an analytic height function and interpolated cell interior. The scene uses the full shipped preset defaults, fixed seeds **6139–6154**, growth **100**, day of year **172**, and procedural detail.

| Plot | Canonical preset | Plot | Canonical preset |
| ---: | --- | ---: | --- |
| 1 | `bush` | 9 | `fern` |
| 2 | `spruce` | 10 | `shrub` |
| 3 | `oak` | 11 | `grass` |
| 4 | `poplar` | 12 | `tall-grass` |
| 5 | `pine` | 13 | `daisy` |
| 6 | `birch` | 14 | `poppy` |
| 7 | `palm` | 15 | `lavender` |
| 8 | `willow` | 16 | `iris` |

The scene Doc describes its recipe. Root AuthorData contains the canonical preset list, 32 typed object/field references and a reproduction source note. Each plant has an opaque plot record with typed links to the root record and seed field. Native custom `plot` fields are `P01` through `P16`.

**HTML visual acceptance:** inspect all sixteen distinguishable growth forms from the overview, then zoom into foliage, twigs, flower cards and roots. Check alpha silhouettes, terrain continuity and plant grounding. Read Doc and AuthorData; resolve object references and `param:seed`/`param:growth` through Web FrameFields. Change one seed, undo, and verify regeneration returns to the original plant.

**EXE acceptance:** inspect the same roots, foliage and plant parameters. Shared `name`/`visible` fields and native custom `plot` fields are verified by the real bridge for all sixteen plants. Native Plant `param:seed`/`param:growth` field access is not implemented; parameter preservation is instead checked in exported library authoring. Full opaque AuthorData payloads are compared in HASH, because the current native `authorData.get` transport may expose an empty string for a payload retained internally as raw object data.

The validator calls the real Web `FramePlants.makePlant` for all sixteen presets and checks finite vertices, valid indices and finite bounds. Native opening builds 17 meshes, 16,222 stored vertices and 12,722 triangles without diagnostic errors. Native material count grows from one authored ground material to 33 after procedural bark/foliage generation; the original ground material must remain unchanged.

**Performance focus:** cold procedural generation, image upload, foliage alpha cost, overview navigation and the enlarged native export. Capture both the 34,000-byte original and generated-export byte sizes when measuring load/save cost. The compact original and a generated native save are materially different workloads.

## Confirmed preservation blockers

The following source locations refer to the tested production baseline. They are evidence and repair pointers; none was edited in this branch.

| Defect | Observed result and failure count | Production path |
| --- | --- | --- |
| Saved viewport omitted by bridge export | All six 27-Float64 `K.camera` records are missing after export: **6 assertions**. All eight authored Camera objects survive. | `scene.export` in [frame_ai_tools.cpp](../native/src/editor/frame_ai_tools.cpp) calls `exportSceneToHash` without a perspective-camera pointer; [hash_codec.cpp](../native/src/io/hash_codec.cpp) writes `K.camera` only when that pointer is provided. |
| Morph spline flags lost | Industrial original has 25 true and seven false `soft` flags; every flag disappears from both the live cage and Morph reference. False defaults are normalized; **50 true-flag assertions fail**. | Morph reference parsing/export in [hash_codec.cpp](../native/src/io/hash_codec.cpp), and `MorphTag::evaluateSpline` in [morph_physics.cpp](../native/src/scene/morph_physics.cpp), which restores the incomplete rest cage. |
| Spline cell material tags/masks dropped | Industrial's two masked tag IDs disappear, along with masks `[15,0,0]` and `[0,240,0]`; tag precedence also fails: **3 assertions**. | The `exportedAuthoringSpline` branch of [hash_codec.cpp](../native/src/io/hash_codec.cpp) emits only the base material tag. Retained native `cellMasks` do not substitute for Web binary appearance tags. |
| QuadPatch source baked into export | Original block: **8 vertices / 12 triangles**. Export: **1,176 vertices / 1,728 triangles**. Kind and tag UID survive, but the original geometry does not: **1 assertion**. | `SceneStore::evaluateCadGenerators` in [scene_store.cpp](../native/src/scene/scene_store.cpp) retains `sourceBackup` and replaces the mesh with the evaluated patch; HASH export serializes `meshes[mIdx]` without consulting that backup. |
| Web PointDeform vector becomes scalar | `pla:v4` changes from dimensions 3 and vector base/keys to dimensions 1 with base/key values zero; vector axis/mode metadata also changes: **14 assertions**. | [hash_codec.cpp](../native/src/io/hash_codec.cpp) handles vectors only for position/rotation/scale; other paths are imported/exported as scalar CustomProperty. Native `global.pointTracks` is a separate preserved channel. |

The viewport finding specifically concerns the **native bridge/API export path**; it does not prove that the Windows UI Save path, which can pass a camera pointer, has the same behavior.

The spline `soft` loss is an authored-state and endpoint-classification defect. A separate production-kernel probe found 50 sample endpoint labels changing soft→hard, while positions and tangent vectors stayed within floating-point error. It is **not evidence that the measured G1 surface joins already break visually**. G1 is tested using actual cross-tangents, not inferred from `soft` flags.

Native-exported object authoring passes the shipped HTML schema for every fixture. The exporter supplies required `version`, `tags` and `animation` fields when necessary; no additional schema-rejection defect is alleged.

Fixing these production paths and rerunning the same unweakened validator is the path to a genuinely green six-scene preservation result. The original snapshots, masks, source meshes and camera records must remain in the fixtures so that those fixes are testable.

## HTML and EXE visual/performance sign-off procedure

Use the original six golden files first, then separate save/reopen copies. Keep failures in exported copies distinct from first-load behavior. For each engine record build/revision, OS, CPU, GPU/driver, viewport resolution, renderer, sample count, denoiser and environment. Use the same camera pose and timeline frame for corresponding screenshots.

For performance, record cold open to first usable frame, warm reopen, steady orbit frame time, the scene-specific edit/rebuild operation, peak process/GPU memory when available, and save/export time and bytes. Repeat five times on the target machine and retain median and worst values. Do not turn the Linux CPU timing table into invented Windows/browser GPU thresholds. Establish target-device budgets and compare the same machine and settings before accepting a performance regression.

Capture the overview and at least one close feature image per scene: CAD coupon/hardware, industrial seam/material boundary, alpha/glass/SSS, animated diaphragm/cloth, the 25-micron witness, and organic roots/foliage. Also inspect pixel stability during camera motion for the 10 km scene and deterministic return to rest after animation/Morph edits. Image review and actual physics stepping remain explicit outstanding qualification tasks; a successful codec or CPU diagnostic is not their substitute.

Current qualification: **CPU fixture/load/geometry checks PASS; strict preservation FAIL; browser GPU and Windows EXE visual/performance acceptance NOT RUN.**
