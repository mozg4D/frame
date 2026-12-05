# W4D — Web / Native materials and lighting parity

## Result and scope

**FAIL: 564 checks, 521 PASS, 40 FAIL, 3 BLOCKED.** The failures comprise **1 P0, 36 P1 and 3 P2 checks**. Several checks expose the same underlying defect; these counts are assertions, not a count of independent bugs. Existing differences are ordinary failing assertions, with no expected-failure allowlist.

The audit ran on Linux against the real, freshly built `frame_core_bridge`. All **32 normal-map preset records** agree field by field. All **32 texture files**, totaling **797,626 bytes**, are readable, nonempty WebP files with valid checked headers/containers; the Web and Native texture catalogs agree with the files. Those successes do not establish parity of the normal-generation algorithms or rendered output.

| Area | PASS | FAIL | BLOCKED | Total |
| --- | ---: | ---: | ---: | ---: |
| Preset data, texture inventory and normal-generation contracts | 489 | 10 | 0 | 499 |
| PBR, AgX, SmartGlass, SmartSSS, Curvature, lights and environment contracts | 12 | 13 | 0 | 25 |
| Real bridge availability and material scenarios | 18 | 17 | 3 | 38 |
| Bridge shutdown and unchanged-source verification | 2 | 0 | 0 | 2 |
| **Total** | **521** | **40** | **3** | **564** |

Only `tests/pro-w4d-materials-lighting-parity.mjs` and this report are task changes. Production sources, texture files, existing test helpers and build configuration are unchanged. The suite reads the actual source tables/functions and uses the existing `tests/native-bridge.mjs` transport and `tests/hash-codec-fixture.mjs` extraction of the Web `FrameHash` implementation.

Evidence has three distinct scopes:

- **Source/numerical:** extracted constants, actual source expressions, selected scalar kernels and concrete counterexamples. These checks cover the contracts named below, rather than proving equivalence of entire shader programs.
- **Executed Native CPU:** commands, schema discovery, scene state, encoded texture payloads, geometry observations, Undo/Redo, and native HASH import/export decoded with the Web codec. The bridge advertised **218 commands** and exited normally with code 0.
- **Not executed:** Windows WIC image decoding, DX12/DXR rendering, WebGPU shaders, image/pixel comparisons and GPU performance. Texture header/container validity is not a full pixel-decoder qualification. The small-image finding below is source-derived bounds evidence, not an observed Windows crash.

## Reproduction and provenance

Audited production revision: [`ed03e2d2db7b74a536278f225ab3791ff839c13f`](https://github.com/mozg4D/frame/commit/ed03e2d2db7b74a536278f225ab3791ff839c13f). Branch: `pro/w4d`, reset from `origin/main` after the requested fetch. Run date: **2026-12-05**. Platform: **Linux x64**, Node **v24.22.3**, GCC **14.2.0**, CMake **4.5.1**. The CPU bridge was built with meshoptimizer **v1.3**, revision `9e1f07b159d3cb777f1c67ed31fc11fd117986f4`.

The following build and test commands were executed from the repository. Build products and the optional JSON/log output were outside the repository:

```bash
git fetch origin && git checkout -B pro/w4d origin/main

cmake -S native -B /workspace/scratch/b831c5e3b4cf/build-w4d \
  -DFRAME_CPU_TESTS_ONLY=ON -DCMAKE_BUILD_TYPE=Release \
  -DFRAME_MESHOPT_DIR=/workspace/scratch/b831c5e3b4cf/meshoptimizer
cmake --build /workspace/scratch/b831c5e3b4cf/build-w4d \
  --target frame_core_bridge -j 3

node --check tests/pro-w4d-materials-lighting-parity.mjs
node tests/pro-w4d-materials-lighting-parity.mjs \
  --bridge=/workspace/scratch/b831c5e3b4cf/build-w4d/frame_core_bridge \
  --json=/workspace/scratch/b831c5e3b4cf/w4d-full.json \
  > /workspace/scratch/b831c5e3b4cf/w4d-full.log 2>&1
```

The syntax check returned **0**. The complete parity run returned **1**, because the discrepancies are real failures. No npm dependencies are needed; the suite requires Node 22 or newer and the existing repository helpers.

For another checkout, use `--bridge=/absolute/path/frame_core_bridge` or `FRAME_NATIVE_CORE_BRIDGE`. Without an explicit path, the suite searches standard build/configuration directories under `native/build`, a bounded additional build-directory walk, and `PATH`. Windows paths such as `--bridge=C:/Frame/native/build/cpu/Release/frame_core_bridge.exe` are accepted. An explicit invalid path is never silently replaced by another binary.

`--section=presets|shaders|bridge` selects a diagnostic subset. `--static-only` explicitly leaves bridge coverage blocked; it cannot qualify the requested runtime scenarios. `--verbose` prints passing checks. `--json=<path>` writes machine-readable results with check IDs, source hashes and observations; the default run writes no files. Exit codes are **0 = every selected check passed**, **1 = failure**, **2 = blocked without failures**. A missing/dead bridge cannot become a simulated pass.

## P0 — derived-normal blur can index outside a small image

**Check:** `normal.generator.small-image-wrap`.

In [`material_system.cpp`](../native/src/render/material_system.cpp), `generateDerivedNormalMapRgba8` / `boxBlurWrap` wraps the X and Y coordinates by adding the dimension once before signed remainder:

```cpp
static_cast<u32>((static_cast<i32>(x) + k + static_cast<i32>(w)) % static_cast<i32>(w))
```

With radius **4**, dimension **2**, coordinate **0** and offset **-3**, the numerator is **-1**. C++ signed remainder remains **-1**, and the conversion to `u32` yields **4,294,967,295**, which is then used to index the source vector. The analogous Y expression has the same defect. Dimensions 2 and 3 are valid accepted input dimensions, and the coarse-band blur calls this radius.

The test extracts both current expressions and the actual blur radii, evaluates their integer semantics for dimensions 1 through 8, and requires every resulting coordinate to lie inside the dimension. It finds these six out-of-range coordinates:

| Axis | Radius | Dimension | Coordinate | Offset | Calculated index |
| --- | ---: | ---: | ---: | ---: | ---: |
| X | 4 | 2 | 0 | -3 | 4294967295 |
| X | 4 | 2 | 1 | -4 | 4294967295 |
| X | 4 | 3 | 0 | -4 | 4294967295 |
| Y | 4 | 2 | 0 | -3 | 4294967295 |
| Y | 4 | 2 | 1 | -4 | 4294967295 |
| Y | 4 | 3 | 0 | -4 | 4294967295 |

**Impact:** a memory-safety defect in normal generation for sufficiently small image dimensions. This is prioritized P0 because an accepted image can cause an out-of-bounds read. The suite safely validates arithmetic; it does not attempt to crash a decoder or renderer. The same function's later `scharrGrad` sampler already uses a double-remainder wrap that does not have this negative-remainder problem. Production remediation belongs in a separate change.

## P1 — normal generation differs despite identical preset records

The sources are [`index.html`](../index.html), `frame-normal-map-kernel` / `FrameNormalMaps`, and [`material_system.cpp`](../native/src/render/material_system.cpp), `generateDerivedNormalMapRgba8`. All eight checks below fail independently of the preset-data comparison.

| Check ID | Web behavior | Native behavior and consequence |
| --- | --- | --- |
| `normal.generator.range-floor` | Minimum normalization range is **0.02**. | Uses **0.0001**, a 200-times smaller floor. Low-contrast input receives a different height amplification. |
| `normal.generator.normal-y` | Generated normal uses `(-g.x, +g.y * ySign, 1)`, with generated-map `ySign = 1`. | Uses `(-dx, -dy, 1)`. The Y component of derived normals has the opposite convention. |
| `normal.generator.alpha-analysis` | Range analysis excludes fully transparent pixels. | Quantile samples include every sampled RGB height, including zero-alpha pixels. Hidden RGB can change the range of visible detail. |
| `normal.generator.denoise` | A bilateral denoise stage is controlled by a parameter whose default is **0.85**. | The corresponding stage/parameter is absent. |
| `normal.generator.band-model` | Combines differences of mip gradients: `(g0-g1)*b0 + (g1-g3)*b1 + (g3-g5)*b2`. | Combines absolute Scharr gradients of separately blurred fields, at strides **1/2/4**, and divides strength by the band sum. Equal three-band weights do not implement equal frequency bands. |
| `normal.generator.feature.bevel-radius` | `feature.z` controls the feature bevel radius/distance behavior. | `feature[2]` is stored in the preset but never consumed by the generator. |
| `normal.generator.feature.microdetail` | `feature.w` controls microdetail mixing. | `feature[3]` is stored but never consumed. |
| `normal.generator.morphology` | MorphBevel performs morphology, and feature modes use the distance/bevel stages. | Both modes with numeric ID at least 2 receive only a smooth height threshold; the morphological/distance stages are missing. |

The tests inspect implementation bodies after removing comments, so mentioning a feature in a comment cannot satisfy implementation coverage. These are source/formula findings; no normal-map pixel comparison was performed.

## P1 — PBR, SmartGlass, SmartSSS, Curvature and lighting

Evidence comes from the actual embedded Web shader/renderer code and [`frame_pbr.slang`](../native/shaders/shared/frame_pbr.slang), [`dxr_pathtrace.slang`](../native/shaders/dxr_pathtrace.slang), [`visbuf_lighting.slang`](../native/shaders/visbuf_lighting.slang), [`visbuf_shade.slang`](../native/shaders/visbuf_shade.slang), [`visbuf_renderer.hpp`](../native/src/render/visbuf_renderer.hpp) and [`material_system.cpp`](../native/src/render/material_system.cpp).

| Check ID | Extracted difference | Effect / qualification |
| --- | --- | --- |
| `shader.roughness-sampling` | Web microfacet-sampling alpha floor is **0.0004**; Native glass uses **0.002**, Native opaque uses **0.0016**. | Very smooth surfaces sample different lobes. The separate shared direct-light BRDF roughness floor does match. |
| `shader.ibl-ior` | Web derives dielectric IBL F0 from `((ior-1)/(ior+1))²`; Native VisBuf IBL fixes it at **0.04**. | IOR **1** gives Web **0**, Native **0.04**. IOR 1.5 happens to agree, so a default-material-only test would miss this. |
| `shader.glass-absorption` | Web absorption is proportional to `-log(base)` with distance/scene scaling; Native uses `(1-clamp(base,0.02,1))*absorptionScale`, with scale **0.004** and its own distance conversion. | A single scale cannot reconcile the color dependence. The coefficient ratio for base **0.02** versus **0.5** is Web **5.643856189774725**, Native **1.96**. This ratio avoids assuming that Web and Native ray distances use identical units. |
| `shader.glass-thin-tint` | Thin-sheet tint interpolation weight is Web **0.35**, Native **0.30**. | Different transmission tint even when thin-sheet Fresnel agrees. |
| `shader.sss-probe-scope` | Web thickness uses `traceInstance(instIdx, ...)`; Native traces the scene TLAS without filtering the result to the original instance. | Neighboring objects can affect Native thickness. This is a traversal-contract finding from source. |
| `shader.sss-thick-regions` | Web has a bounded local volumetric random walk for thick regions. | Native evaluates slab backscatter and then an ordinary surface BSDF; the corresponding bounded local volume path is absent. |
| `shader.curvature-display` | Web uses a per-tag **95% histogram ceiling** and the unsigned common heatmap. Native uses `1-exp(-k*0.45)`, a separate signed-Gaussian palette and view modulation. | Matching curvature kernels do not yield matching visualization scales/colors. |
| `shader.light-limits` | Executing the extracted Web light-packing function with **17** enabled lights packs all 17. Native's CPU structure and shader loops cap the list at **16**. | Scenes with more than 16 lights differ. The test verifies both Native capacity and shader limits. |
| `shader.environment-off-lighting` | With no authored lights, Web adds studio lights only for `default`; `off` and `image` each pack **0** fallback lights. Native DXR takes its **3-light** fallback without an environment-mode gate. | Turning the environment off, or using an image, can still add Native studio direct lighting. This is distinct from merely recognizing the three mode names. |
| `shader.studio-lights` | Default studio directions differ. The first normalized X component is Web **-0.7532435771547095**, Native **+0.5274581357616412**. | The default light rig does not illuminate equivalent directions. |
| `shader.derived-normal-convention` | Web forces generated normal maps to OpenGL **+1**, independently of the saved explicit-map convention. | Native packs `m.normalY` and does not reset it in the auto-derived branch. A retained DirectX setting can flip a generated map after an explicit normal texture is removed. |

## P1 — executed bridge material scenarios

### Six named texture slots target the wrong canonical fields

The canonical layout is the same in [`material.hpp`](../native/src/scene/material.hpp) and Web material storage. All eight **numeric** slot scenarios pass storage, byte preservation, Undo/Redo, removal and HASH tests. However, the named dispatch in [`frame_ai_tools.cpp`](../native/src/editor/frame_ai_tools.cpp), `material.texture`, uses a different order:

| Web/API name | Canonical slot | Observed Native slot | Check |
| --- | ---: | ---: | --- |
| `baseColor` | 0 | 0 | `bridge/named-slot-baseColor` — PASS |
| `opacity` | 1 | 5 | `bridge/named-slot-opacity` — FAIL |
| `emissive` | 2 | 4 | `bridge/named-slot-emissive` — FAIL |
| `roughness` | 4 | 1 | `bridge/named-slot-roughness` — FAIL |
| `metalness` | 5 | 2 | `bridge/named-slot-metalness` — FAIL |
| `normal` | 6 | 3 | `bridge/named-slot-normal` — FAIL |
| `ao` | 7 | 6 | `bridge/named-slot-ao` — FAIL |

Slot **3** is the stored legacy packed `metalRough` field. The Web API exposes the seven names above; this report does not invent an eighth Web named-slot contract. The eight-slot numeric bridge tests cover the full storage layout.

### Texture command semantics

| Check ID | Executed result | Required Web behavior / source |
| --- | --- | --- |
| `bridge/texture-channel` | Supplying `channel: "g"` for roughness leaves `roughChannel = 0`. | It must persist **1** for green. See Web `material.texture` and `loadMaterialTexture`; Native's wrapper ignores this option. |
| `bridge/packed-orm` | `packed: true` does not install the requested shared ORM links/channels; the first missing link already fails the scenario. | Web `loadMaterialTexture` links one asset into Rough/Metal/AO (**4/5/7**), sets channels **G/B/R = 1/2/0**, and clears legacy MR slot **3**. Native's wrapper does not implement the packed option. |
| `bridge/normal-strength-default` | Connecting named `normal` to a material with `bump = 0` leaves it at **0**. | Web initializes an empty zero-strength normal slot to **100**. The named-slot error also affects this path; source inspection confirms the Native texture mutation does not perform the strength initialization. |

Eight distinct, valid 1×1 PNG payloads are used for byte/order tests. Their headers and CRCs are validated in the suite, and payloads are required to be distinct before use. This tests real encoded asset storage, not Native WIC decoding or texture upload.

### Face selection and persistence

| Check ID(s) | Fixture and observation | Consequence |
| --- | --- | --- |
| `bridge/polygon-mask-explicit`, `bridge/polygon-mask-selection` | A two-triangle mesh has base material A; assign material B to explicit `faces: [0]`, or select polygon 0 and use `selection: true`. Native replaces the whole unmasked assignment. | The second triangle loses material A. Geometry stays unchanged and Undo restores the previous assignment, but Redo and HASH reproduce the incorrect whole-object assignment. |
| `bridge/invalid-face--1`, `bridge/invalid-face-2`, `bridge/invalid-face-0.5` | Negative, out-of-range and fractional IDs are accepted and replace the base material on the two-triangle fixture. | Invalid selection requests mutate the document instead of being rejected without state/history changes. |
| `bridge/spline-cell-mask` | An actual six-cell SplinePatch selects `cell:0`; the bridge confirms this selection. Assignment replaces the whole owner's unmasked material. | The five unselected cells do not retain their material. Undo restores the baseline; Redo/HASH retain the incorrect assignment. The oracle requires exact authored `cellMasks: [{material, cells: [0]}]`, including removal on Undo, instead of accepting an arbitrary nonempty mask. |
| `bridge/imported-mask-spline_patch` | A Web-codec-authored canonical `K.faces` mask paints exactly triangle 0 of the actual **432-triangle** Native patch. The full **54-byte** mask imports, but Native export omits the masked tag. | SplinePatch painted-face data is lost through HASH. The equivalent polygon fixture survives two Native round-trips with exact mask bytes. |

`material.assign` in [`command_bus.cpp`](../native/src/editor/command_bus.cpp) consumes the owner/material but does not apply the Web `faces` / selection semantics. The mask persistence defect is separate: [`hash_codec.cpp`](../native/src/io/hash_codec.cpp) applies imported binary masks, while its authored-Spline export branch emits the base tag and skips the masked-tag emission used by the polygon branch. The imported patch fixture tests explicit source-triangle paint; it does not guess tessellation ranges for a source cell and is not represented as a browser-rendered fixture.

The mask scenarios make independent assertions for assignment, unchanged geometry/cage, Undo, Redo and HASH. Failure after assignment does not suppress those later observations. All mask bytes are compared for imported masks, including zero bits for unpainted triangles. For cell selection, the oracle follows `MaterialFaceTag.cellIndices`, whose authored `cellMasks` representation survives subdivision; the bridge does not expose the `triCellIds` stream needed to infer equivalent triangle ranges.

### Advertised update command cannot accept its JSON material argument

**Check:** `bridge/material-update-json`.

Calling advertised `material.update` with its material object fails with the actual response:

```text
Type mismatch for parameter 'material' in command 'material.update'
```

The schema expects `ArgType::Material`; [`frame_ai_bridge.cpp`](../native/src/editor/frame_ai_bridge.cpp), its JSON argument conversion, does not construct that variant. The value reaches dispatch as a serialized string. This is a CPU bridge/automation defect, not evidence that editing the material through every Native UI path fails.

## P2 — further visual and lookup differences

| Check ID | Evidence and consequence |
| --- | --- |
| `normal.preset.path-lookup` | Web takes a matching `tex-N` path segment; Native uses the last occurrence of `tex-` and reads exactly two digits. `textures/custom-tex-01.webp` and `textures/tex-010.webp` use Web defaults but Native `tex-01`; `tex-01/tex-02.webp` resolves to Web `tex-01`, Native `tex-02`. All 32 canonical library paths agree. Custom asset names can select unintended presets. |
| `shader.normal-hemisphere` | Web `perturbHitNormal` clamps decoded normal Z to at least **0.05**; Native `perturbWorldNormal` accepts zero/negative Z. Extreme map texels perturb the normal differently. |
| `shader.texture-color-transfer` | Web color texture views use standard sRGB decoding; Native `srgbToLinear` uses `pow(c, 2.2)`. For a sample **0.01**, Web gives **0.0007739938080495357**, Native **0.000039810717055349695**. The dark end differs. This is texture transfer, distinct from the matching HSL-material gamma of 2.2. |

## BLOCKED — true Auto-Split, Rejoin and cleanup/deduplication

These are **three P2 coverage gaps**, separate from the 40 failing checks. The relevant operations exist in [`scene_store.cpp`](../native/src/scene/scene_store.cpp) / [`scene_store.hpp`](../native/src/scene/scene_store.hpp) and are invoked by [`editor_ui.cpp`](../native/src/ui/editor_ui.cpp), but are not exposed through the audited CommandBus/JSON bridge:

| Blocked check | Actual core operation |
| --- | --- |
| `bridge/auto-split` | `beginAutoSplitMaterialEdit` / `commitAutoSplitMaterialEdit` |
| `bridge/auto-rejoin` | `commitAutoSplitMaterialEdit` / `deduplicateMaterialIfIdenticalWithUndo` |
| `bridge/cleanup-deduplicate` | `cleanupAndDeduplicateMaterialsWithUndo` |

The real material command inventory is `material.assign`, `material.create`, `material.delete`, `material.duplicate`, `material.remove`, `material.rename`, `material.texture`, and `material.update`. None starts/commits the UI's object-local edit transaction or invokes the cleanup operation. The tests inspect the real advertised schema and owning source; they explicitly report the missing capability. If a matching command appears, the check demands a real scenario adapter instead of continuing to accept a stale blocked baseline.

Manual duplication/reassignment and shared texture aliases are executed elsewhere, but cannot prove automatic split, content-based rejoin, material deduplication, or their atomic history. Closing these gaps requires a real existing UI/hardware run or a future production command exposing the actual core operation. Adding such a command would violate this task's two-file/no-production-change scope, so no substitute implementation was introduced.

## Positive coverage and interpretation

### Presets and texture inventory

- Both tables contain exactly **32** unique names, `tex-01` through `tex-32`, with no extras or missing records. The test compares strength, all three band weights, the four mode mappings (**Luma / ChromaSat / MorphBevel / FeatureRelief**), gamma, optional range bounds and all four feature parameters after resolving authoring defaults. This is exact authoring-data equality, not a rendered-normal equivalence claim.
- The library walker reads every regular file under `textures/`. It validates nonzero content, format/extension agreement, dimensions and relevant container structure. It supports WebP, PNG and JPEG; the current library contains only WebP. PNG checks include IHDR constraints and CRCs; JPEG checks include a valid SOF/dimensions and end marker; WebP checks include RIFF length/chunk bounds and image headers.
- The Web preset names, Web catalog and Native editor catalog agree with the file inventory. Literal texture references are resolved, catalog links exist, and case collisions/orphaned catalog files are rejected. Current catalog/header checks all pass. This does not claim that every possible dynamically generated user URL has been enumerated.

### Rendering contracts that pass

The 12 passing shader checks cover the 20-field material layout/order, all eight canonical map slots and defaults; extracted IOR/Fresnel/TIR/GGX scalar kernels; Schlick's exponent and evaluated scalar result; AgX matrices with row/column semantics, exposure normalization, polynomial, look and output constants; shared direct-light roughness and multi-scattering; thin/closed Fresnel; the shared thin/slab SSS constants; curvature affine math, heatmap anchors and triangle degeneracy/conditioning/second-form solve; explicit representation of `default` / `off` / `image`; and HSL gamma. Shader source adapters have strict anchors so an unrecognized implementation fails instead of producing an empty comparison.

AgX passing means the inspected source/math contract agrees. It does not qualify shader compilation, GPU matrix lowering, display configuration, or final rendered images. Similarly, recognizing all environment modes does not override the failing fallback-light behavior check.

### Runtime scenarios that pass

The **17 passing bridge scenarios**, plus bridge availability, verify material creation with all 20 numeric fields and a Unicode/special-character name; HASH persistence; imported index-zero material editability; immutable Default handling; material duplication with a fresh UID and shared map assets; object duplication sharing material resources while preserving geometry/history; all eight individual numeric slots with exact encoded bytes and history/removal/HASH; eight simultaneously distinct maps; shared single-asset links and no-op history; the correct `baseColor` named slot; and two-round-trip polygon mask preservation. Scenario state is reset using the real bridge between cases.

The final checks confirm normal bridge shutdown and unchanged SHA-256 identities for the audited sources and every library texture. No source was patched to manufacture a passing result.

## Audited file identities

The machine-readable run records SHA-256 and byte size for **73** files, including all `.slang` files, the test/helpers and all 32 textures. Selected identities are recorded here to tie the findings to exact bytes. The test's own identity is measured before the run; this report is excluded to avoid a self-referential hash.

| File | SHA-256 |
| --- | --- |
| `index.html` | `89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa` |
| `native/src/scene/material.hpp` | `eeb05c97c05be52f08d48d81b3f3147554c657f8db45020d9f36cf07336efab6` |
| `native/src/render/material_system.cpp` | `27c7a0946bbbd2c9cf23bd5927bedd7a891cc4ddee0c782f6da2dce1ba3c945d` |
| `native/src/render/material_system.hpp` | `f86470aa4a1c409ee8e1e853395e5a7f8a1dc8efaa9be36a3b2561ffd91dbe87` |
| `native/src/render/visbuf_renderer.hpp` | `eec0ac3e7b3973164d35507a6aa0ff07e8a9ddc9cd559fdecb84b153fc213e2e` |
| `native/shaders/shared/frame_pbr.slang` | `f4641accf5a5c36e7c8493c3a3c1efa86eb9e2e006e80faacb096474540dcb4f` |
| `native/shaders/visbuf_lighting.slang` | `ea8c2577e85d832e3613c19325295c313b19f6d73abbe2749efe292eeaa95ed9` |
| `native/shaders/dxr_pathtrace.slang` | `ddf13aecc32efcd7ec161b986fee3c365eddf1011708e9de76276f5ca4ce6ff2` |
| `native/shaders/visbuf_shade.slang` | `425db972ca6b924fbc64726833c60a9adc4c5a1b1d22b29b7cf51b12b9e7d673` |
| `native/src/editor/frame_ai_tools.cpp` | `7fa6c1cb5fad580f15d03b48d9c4c111aae8c8614ce8802cfca142a70538f583` |
| `native/src/editor/command_bus.cpp` | `f3a2dfe33320bf6b0460e28ca4edb1441becdb2ee88927c49f75c68a3ef64792` |
| `native/src/editor/frame_ai_bridge.cpp` | `c75b8179f9cc30091011259169913f0b9308bfd53b984ce65ec15d9a75578723` |
| `native/src/io/hash_codec.cpp` | `a6955e99b3c80d846ad4a67a89ebc13e059735efda4f72da8160bf16d40ec1d3` |
| `tests/pro-w4d-materials-lighting-parity.mjs` | `48db4d60080bbd0eb84d500a05f5b4d0b5fd91c9f4fb54d235a642071bf568de` |
| Built `frame_core_bridge` | `462fc706df1770a41ab43cfc9fbdb9976a09ca0bf84965c8582c11516f930e76` |

Final measured run: `2026-12-05T17:18:57.809Z` to `2026-12-05T17:18:59.107Z` (UTC).

## Follow-up priorities

1. **P0:** correct and independently qualify small-image blur wrapping for both axes before handling those derived-normal inputs in production.
2. **P1 authoring/persistence:** align named slot dispatch, channel/packed/strength semantics, face/cell selection validation and authored-Spline mask export. Preserve the observed passing byte/HASH/history contracts while doing so.
3. **P1 rendering:** reconcile the generator stages/conventions, roughness sampling, IOR-dependent IBL, glass absorption/tint, local SSS traversal/volume behavior, curvature display, light capacity and environment fallback.
4. **P2 and qualification:** reconcile custom-path lookup, normal-hemisphere handling and texture transfer; expose or exercise the true split/rejoin/cleanup transactions; then run Windows WIC/DX12/DXR and WebGPU image comparisons on actual hardware. The current Linux run provides source and CPU evidence only.
