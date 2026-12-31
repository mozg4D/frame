# Test scenes

## Local inputs and generated scenes

Keep authored inputs in `tests/scenes/`. Automatic fixture builds first check for a local file and otherwise reuse a single output in `tests/results/`. That directory can be removed between runs. Start each recipe from the repository root with `node tests/scenes/<script>`.

- `generate-heavy.mjs` builds `stress-mesh-100m.hash` from local `tst.stl` or `test.stl`. The generator checks the core's STL output against the reference hashes and applies the fixture's 41 vertex aliases, removing 82 faces. Each of the 64 independent objects has 785,493 vertices and 1,571,067 triangles at 1000x scale. The total is 100,548,288 triangles. Ordinary import of `test.stl` keeps 785,534 vertices and 1,571,149 triangles at its original scale.
- `generate-material-gallery.mjs` assembles the licensed models below. The material and animation suites request it on demand. The generator removes the temporary GLB after the HASH download. Use `--prepare` to inspect `tests/results/material-gallery-import.glb`.
- `generate-engineering-zoo.mjs` and `generate-zoo-10k.mjs` reconstruct the frozen 10,000-object HASH files from `*.records.gz` and the identical image records in the respective 1,000-object references. Each fixture is checked against its JSON byte count and SHA-256. Use `--count=1000` for the smaller reference or `--force` for a separate run using the current kernels. Fresh files and metadata default to `tests/results/*-generated.*`.
- `release-1000-10m.hash` is a local reference. The import checks in `tests/file-io-browser.mjs` verify its identity and topology and adapt a copy in `tests/results/` for the current stock library. `generate-release.mjs --stress` builds a new sample in `tests/results/`. `spread-release.mjs --existing` writes `release-1000-spread.hash` there. Neither command replaces the reference.
- `generate-release.mjs --hands` writes a candidate under `tests/results/`. Both hosts use the checked-in `morph-hands.hash` reference. The Atomic impact reference is shared at [scenes/atomic-tube-impact.hash](../../scenes/atomic-tube-impact.hash).

## Reference data

- `unique-patches.hash`: deterministic seed 6139, a 48×48 grid of different nonplanar curved cells. 2304 cells, 2401 authored vertices, 4704 spline segments; 337398 surface triangles / 169605 vertices at the stored approximation. Every cell has different positions/tangents. It exercises the general Float64 worker builder, not a repeated-cell cache or the regular translational GPU fast path. Source recipe: `generate-unique.mjs`.
- `resolver-feedback.json`: the sixteen-vertex, twenty-eight-segment cage supplied in the 21 October 2026 share link, plus fourteen oriented reference cells obtained from `origin/main` r248 (`238944a`). Its obsolete twelve-cell table is deliberately retained in the input to verify that segment geometry determines the surface.
- The tiny OBJ and six-vertex polygon weld scenes are generated directly in `suite.js`, avoiding binary fixture duplication.

- `boolean-patch-regression.hash` contains the 269-vertex / 534-triangle Boolean mesh supplied in the user's share link on 18.10.2026. Expected: exact position digest and signed volume after To Spline Patch; 534 authored cells without resolver cycle-budget overflow.

- `morph-hands.hash`: horizontal polygon/patch fingers with 16 controls, four side quads per phalanx and a single tip quad (13 quads total, open root), plus a two-segment elbow. Each finger has independent Proximal/Middle/Distal region Morphs; the elbow has Flex. Zero animation channels and zero baked point samples.
- `release-1000-10m.hash` opens in Top view with 1000 objects across 32 types, including 916 polygon meshes, generators, library models, curves, lights and a camera. The migrated file stores binary parameters and retains the hierarchy, materials, face masks, UVs and Morph data. The original `generate-release.mjs --stress` run recorded 9,993,256 triangles.
- `material-selects.gltf` / `shared-mesh.gltf`: deterministic embedded buffers for normalized UVs, two material primitives on one object, repeated mesh nodes and node hierarchy. Metres in glTF become millimetres.
- `DamagedHelmet/`: unchanged Khronos sample asset for the native glTF importer. Model/rebuild attribution and license information are preserved in its README; test data only, not a runtime library.

- `material-gallery.hash` combines 12 imported Khronos sample models, 18 materials, 40 source images and 567,305 triangles. The gallery camera covers a 4x3 arrangement with base color, normal, AO, emissive, packed MR and alpha test examples.
- `material-models/`: original GLB fixtures from [Khronos glTF Sample Assets](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/6927e3f720516e33929f0361d564a2c075f4b3d2/Models). [Model notes and licenses](material-models/README.md) preserve all upstream attributions and link to the source revision and the local visual test guides. These are test fixtures, not application dependencies. Models: Avocado, BoomBox, DamagedHelmet, Duck, Lantern, WaterBottle, BarramundiFish, AntiqueCamera, BoxTextured, MetalRoughSpheres, AlphaBlendModeTest, NormalTangentMirrorTest.

`text-packed-reference.json` uses the independent Python reader in `tools/fonts/reference.py` to check all 812 packed outlines, four legacy layout inputs and a mixed alphabet sample. The original reference below records the source repertoire.

`text-glyph-reference.json`: generated from the embedded native font and unchanged Text fitter at frame revision df4e11d; font SHA-256, rounded cubic-control digests for all 591 glyphs and full original controls for four representative multiline/fallback layouts. No upstream asset was replaced.

`outline-inputs.json`: exact native Text cages generated by df4e11d, bound to all twenty unchanged SHA-256 outputs in `tests/outline-reference.json`. The Outline Float64 regression uses fixed authored input so tiny floating-point translation differences in cached Text presets do not replace or relax its exact algorithm oracle.
