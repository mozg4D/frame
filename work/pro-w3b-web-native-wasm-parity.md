# Web / Native C++ / WASM parity audit — pro/w3b

Date: **2026-12-05**. Production baseline: `a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a` (`origin/main` when the requested branch was created).

Test: [`tests/pro-w3b-web-native-wasm-parity.mjs`](../tests/pro-w3b-web-native-wasm-parity.mjs).

## Result

The complete Linux run finished with **219 checks: 169 passed, 50 failed, 0 blocked**, exit code **1**, in **14.630 seconds** after the CPU bridge had been built. All fixture setup, parser integrity, harness controls, and shutdown checks passed. The failures are the discrepancies this gate is intended to expose; the suite contains no expected-failure allowlist and does not change production code to make the result green.

The 50 failed checks comprise **35 P1** and **15 P2** checks. These are check counts, **not counts of distinct defects**: the same defect can fail raw and automatic HASH encodings, different directions, and a focused regression probe.

- **P0:** none established in the exercised scope. No claim is made about untested paths.
- **P1:** measured geometry/authoring/state loss, incorrect public units or size semantics, or a required Web command/argument that Native does not accept.
- **P2:** schema discoverability, extensions, identity/representation drift, or alternative tessellation without a measured surface defect.

Only the test and this report are deliverables. `index.html`, `native/src/`, the committed WASM binary, and existing tests were not modified.

| Area | Passed | Failed | Blocked |
| --- | --- | --- | --- |
| Harness/orchestration/shutdown | 6 | 0 | 0 |
| Native bridge prerequisite | 1 | 0 | 0 |
| Independent Native scene seeds | 19 | 0 | 0 |
| HASH raw/reverse plus focused probes | 59 | 21 | 0 |
| Actual Web authoring decode/restore/re-encode | 28 | 10 | 0 |
| All nine shading modes | 9 | 0 | 0 |
| Shading API spelling | 0 | 1 | 0 |
| Executable unit/size probes | 1 | 3 | 0 |
| WASM/native kernel checks | 43 | 8 | 0 |
| AI schema checks | 3 | 7 | 0 |

## Build and reproduction

The local run used **Linux x86_64, Node v24.22.3, GCC 14.2.0, CMake 4.5.1, Ninja 1.13.2**, and meshoptimizer **v1.3** (`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`). The portable CPU bridge was built from this checkout in Debug mode. Build artifacts and dependencies were kept outside the checkout.

The requested Git commands were executed before the work:

```bash
git fetch origin && git checkout -B pro/w3b origin/main
```

The actual CPU build used the following commands after installing the CMake/Ninja executables in `/tmp/frame-w3b-build-tools` and cloning meshoptimizer v1.3 into `/tmp/frame-w3b-meshoptimizer`:

```bash
python3 -m pip install --target /tmp/frame-w3b-build-tools cmake ninja
git clone --depth 1 --branch v1.3 https://github.com/zeux/meshoptimizer.git /tmp/frame-w3b-meshoptimizer

/tmp/frame-w3b-build-tools/cmake/data/bin/cmake \
  -S native -B /tmp/frame-w3b-cpu -G Ninja \
  -DCMAKE_MAKE_PROGRAM=/tmp/frame-w3b-build-tools/bin/ninja \
  -DFRAME_CPU_TESTS_ONLY=ON \
  -DFRAME_MESHOPT_DIR=/tmp/frame-w3b-meshoptimizer \
  -DCMAKE_BUILD_TYPE=Debug

/tmp/frame-w3b-build-tools/cmake/data/bin/cmake \
  --build /tmp/frame-w3b-cpu --target frame_core_bridge -j3
```

The final complete run was:

```bash
FRAME_NATIVE_CORE_BRIDGE=/tmp/frame-w3b-cpu/frame_core_bridge \
FRAME_CMAKE=/tmp/frame-w3b-build-tools/cmake/data/bin/cmake \
node tests/pro-w3b-web-native-wasm-parity.mjs --json=/tmp/pro-w3b-final.json
```

The optional JSON contains every check, complete schema diff, input/binary fingerprints, per-kernel bounds/volume/topology, and detailed differing paths. It is reproducible output rather than a third committed file. Use `--section=hash`, `--section=wasm`, or `--section=schema` for a targeted run; `--quiet` suppresses per-check progress. `--help` describes the options. Node 20 or newer is required.

Exit codes are **0** for tested parity, **1** for differences or blocked prerequisites, and **2** for runner errors/timeouts. A parent watchdog defaults to 600,000 ms and terminates the worker process tree on timeout. Invalid `--timeout-ms` and unknown options return 2. Missing tools/binaries are reported as blocked failures, never converted into passes.

### Linux and Windows discovery

An explicit `--binary=...` takes precedence over `FRAME_NATIVE_CORE_BRIDGE`. An invalid explicit override fails instead of silently choosing another build. Without an override, the runner searches `native/build/cpu`, `native/build`, and `build` recursively (including configuration subdirectories), then `PATH`, for both `frame_core_bridge` and `frame_core_bridge.exe`.

For example, with an existing Windows CPU build:

```powershell
$env:FRAME_NATIVE_CORE_BRIDGE = 'C:\Frame\native\build\cpu\tests\Debug\frame_core_bridge.exe'
node tests/pro-w3b-web-native-wasm-parity.mjs --json="$env:TEMP\pro-w3b-parity.json"
```

The embedded native-kernel adapter is built in a temporary directory and links the real production CPU core. It reuses an existing CPU static library when suitable, preserving compiler/configuration and Visual Studio platform/toolset settings; otherwise it builds the production CPU sources. Sanitizer/coverage libraries are not reused with mismatched linker flags: they trigger a clean temporary CPU build. CMake/compiler/meshoptimizer must be available unless `FRAME_PARITY_KERNEL_PROBE` supplies an already-built adapter. Additional locators are `FRAME_PARITY_NATIVE_BUILD`, `FRAME_MESHOPT_DIR`, and `FRAME_CMAKE` (or `CMAKE_COMMAND`/`CMAKE`).

**Windows execution was not performed.** Both executable spellings and override precedence were exercised by platform-neutral discovery controls on Linux. `.lib`, multi-config output paths, and MSVC CRT configuration are handled in code, but this is not a claim of a successful Windows build or run. Ninja/MSVC requires its compiler/SDK environment; the Visual Studio generator requires an installed C++ workload.

### Fingerprints of tested inputs

| Input | SHA-256 |
| --- | --- |
| `index.html` | `89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa` |
| `wasm/frame-core.wasm` | `37b09c0b732863e696327994f594224a69b7c1f5d517ebd168a737add7da5d91` |
| `native/src/io/hash_codec.cpp` | `a6955e99b3c80d846ad4a67a89ebc13e059735efda4f72da8160bf16d40ec1d3` |
| `native/src/editor/frame_ai_tools.cpp` | `7fa6c1cb5fad580f15d03b48d9c4c111aae8c8614ce8802cfca142a70538f583` |
| `native/src/editor/command_bus.cpp` | `f3a2dfe33320bf6b0460e28ca4edb1441becdb2ee88927c49f75c68a3ef64792` |
| `native/wasm/wasm_geometry_api.cpp` | `927b396e46870b122a75bc112c98418fff8bae150b2bc524a38de6731a73f659` |
| CPU `frame_core_bridge` | `c72b8c5fb19a6724348ccf30f1f6a8bb8129d0096366295657eda7d5416dad0e` |
| CPU static core library | `d7ddc957383676df2c78676f0814adf790d6d82131b66ae23c064c1091be479a` |

## What the suite compares

The fixtures are authored independently on each side. Native seeds use real bridge commands; Web seeds use deterministic identities and the actual `createFrameHashCodec`, SLP1 codec, production object definitions, and authoring/appearance validators extracted from this checkout. Every Web seed passes the actual CPU `nativeDecodePlan`, with no ignored built-in features or extension records. The same admission gate is run before semantic Web repacking. The plugin registry is deliberately empty because the fixtures use built-in types.

Each of the 19 scenes runs both `raw` and production automatic record packing through three checks:

1. **Native → HASH → Web FrameHash decode/re-encode → Native.** This control verifies typed record preservation and compares actual evaluated Native state before and after the roundtrip.
2. **Native → HASH → actual Web SLP1 decode/restore/re-encode and authoring validation → Native.** This additionally exposes losses hidden by opaque record passthrough, such as FOV and unsupported Native generator parameters.
3. **Independent Web scene → HASH → Native → HASH → Web decode/restore.** The expected Web records are compared with the result, followed by another Native reopen to test persistence/idempotence.

The test obtains evaluated Native matrices from `animation.sampleTransforms`, complete mesh positions/faces from `mesh.inspect`, and scene/light/timeline state from the bridge. It compares all matrix elements, local/world bounds, storage/logical vertex counts, triangle counts, topology, volumes, UV arrays, crease angles, tags, references, materials/texture data, cameras, lights, units, and the nine shading modes. Static Web-authored world matrices are also compared directly with evaluated Native matrices after import.

The saved animated pose is calculated with the **actual Web Bezier evaluator**, not an invented reference formula. At frame 12, its translation is `[47.99838115214198,39.01122749894821,13.601130311482077]` mm; Native agrees within approximately `3.55e-15` per matrix element. Target references, independent tangents, and timeline data remain exercised.

Geometry-only comparisons permit vertex-buffer reindexing by comparing oriented triangle corner positions, preserving face order used by UVs and masks. Indexed Morph data is tested separately against logical source coordinates. Materials and UV tags are compared as distinct ordered channels, so a newly inserted base material cannot be misreported as missing UVs. Keyed Fields/AuthorData records are matched by identity; authored tag order is preserved. Empty `retired` arrays, all-zero texture slots, identity matrices, and ordinary omitted defaults are normalized only when they have the same documented meaning.

Fresh byte arrays bypass the Web SLP1 identity cache. Actual `restore(n,s)` resolves plain spline approximation from the cage; omitting its redundant scalar is not treated as loss of the 12° approximation. Unsupported Native parameters are retained in the comparison so that their disappearance remains visible. The tests do not manufacture invalid Web inputs by pretending Native-only `fov`, Lathe `segments`, or Sweep twist/taper are declared Web controls.

### Tolerances

| Quantity | Rule |
| --- | --- |
| Local/pivot/serialized/evaluated affine matrices | Absolute error ≤ `1e-6`, no relative relaxation for matrices |
| HASH UVs | Absolute error ≤ `1e-6` |
| HASH Float32 geometry/bounds | `1e-6 mm + 2^-21 × max(\|a\|,\|b\|)` |
| Native inspection geometry/bounds/volume | Absolute `1e-6` plus relative `2e-6`; counts and indices exact |
| Absolute-size public API probe | `1e-4 mm` extent tolerance, accounting for Float32 primitive coordinates |
| Isolated Morph/QuadPatch bounds and heights | `1e-5 mm`; counts exact |
| WASM/native positions and bounds | Absolute `1e-6 m` |
| WASM/native volume | Relative `1e-6`, absolute floor `1e-12 m³` |
| WASM/native UVs | Absolute `1e-6` |
| Topology, integer counts, mode enums | Exact |
| Determinism | Two independent executions per engine on identical binary inputs; output hashes must match within each engine |

### Scene matrix and outcomes

Each outcome below covers **both raw and automatic packing**. `P2` is still a nonzero parity failure; it is distinguished from functional P1. Native fixture setup passed for all rows.

| Fixture | Coverage | Native / FrameHash / Native | Native / Web semantics / Native | Web / Native / Web |
| --- | --- | --- | --- | --- |
| `affine-hierarchy-four-levels` | hierarchy, matrix, shear, pivot, reflection | PASS | PASS | PASS |
| `polygon-corner-uv-crease` | vertices, triangles, uv, creaseAngle, projection | PASS | PASS | P2 |
| `parametric-five-solids` | primitives, parameters, bbox, units-mm-m | PASS | PASS | PASS |
| `din-fasteners-and-text` | bolt, nut, washer, text, parameters | PASS | P1 | P1 |
| `plants-all-sixteen-presets` | plants-16, season, seed, library, bbox, uv, materials | PASS | PASS | PASS |
| `editable-bezier-spline` | spline, control-points, handles, boundary | PASS | PASS | PASS |
| `spline-patch-cad` | SplinePatch, cad, sourceCells, subdivision, bbox | PASS | PASS | PASS |
| `spline-patch-organic` | SplinePatch, organic, sourceCells, subdivision, bbox | PASS | PASS | PASS |
| `extrude-independent-bevels` | Extrude, caps, bevel, fillet, units-mm-m | PASS | PASS | PASS |
| `lathe-partial-angle` | Lathe, partial-caps, axis, profile, bbox | PASS | P1 | PASS |
| `sweep-profile-and-path` | Sweep, RMF, profile, path, bbox | PASS | P1 | PASS |
| `boolean-operands` | generator, boolean, transformed-operands, volume, topology | PASS | PASS | PASS |
| `unite-operands` | generator, unite, transformed-operands, volume, topology | PASS | PASS | PASS |
| `materials-pbr-glass-sss-texture-masks` | PBR, Glass, SSS, textures, face-masks, uv | PASS | PASS | P2 |
| `camera-fov-environment-and-lights` | camera, FOV, environment, viewport-camera, Kelvin, arbitrary-RGB, point-light | P1 | P1 | P1 |
| `bezier-animation-and-target` | animation, Bezier-tangents, Target, references, timeline | PASS | PASS | P2 |
| `morph-physics-curvature-quad-tags` | Morph, Physics, Curvature, QuadPatch, tag-payloads | P1 | P1 | P1 |
| `doc-author-data-fields-scene-control` | Doc, AuthorData, Fields, SceneControl, unicode, typed-refs | PASS | PASS | P2 |
| `metre-display-millimetre-storage` | display-units, mm-m, matrix, pivot, bbox | PASS | PASS | PASS |

All nine modes pass both directions: `solid`, `solid-wire`, `solid-isoparms`, `wire`, `isoparms`, `off`, `render`, `render-wire`, `render-isoparms`. A separate P2 below concerns only the string returned by `scene.inspect`, not HASH mode persistence.

## Independently confirmed HASH interoperability findings

These findings were checked against the unchanged production sources at base commit `a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a` and the real Linux CPU bridge built at `/tmp/frame-w3b-cpu/frame_core_bridge`. The isolated probes use the production CommandBus, HASH encoder/decoder and Web metadata admission code. They do not execute the browser renderer or qualify DX12, GPU rendering, or Windows execution.

The focused checks distinguish **first evaluation** from **serialization drift**. A four-vertex source becoming a denser QuadPatch is expected evaluation. The already evaluated result becoming denser again after one HASH save/reopen is the failure. Similarly, a 50% Morph with a 10 mm delta should initially displace its intended vertex by 5 mm; a second 5 mm displacement caused by reopening the saved scene is a persistence defect.

No P0 issue was established by these isolated checks. P1 below denotes a reproducible loss or change of geometry, authoring, camera state, or light state; P2 denotes a representation/metadata difference without demonstrated loss of the original authored content.

### P1: geometry and authoring are not stable across HASH reopen

| ID | Confirmed finding | Runtime evidence | Production source evidence |
| --- | --- | --- | --- |
| HASH-P1-01 | Enabled QuadPatch is regenerated from its already evaluated mesh after reopen. | With `cells:12`, the first evaluated mesh has **49 vertices / 72 triangles**. One HASH export/open changes it to **2842 vertices / 4176 triangles**. The isolated fixture has no Morph or Curvature tag. | `native/src/io/hash_codec.cpp:2139–2147` restores only QuadPatch settings; `3582–3592` exports only tag settings; `3854,3911` serializes the current evaluated mesh. `native/src/scene/scene_store.cpp:4278–4330` captures that imported mesh as a new `sourceBackup` and evaluates it again. |
| HASH-P1-02 | Polygon Morph deformation accumulates after saving and reopening. | A 10 mm linear delta at 50% produces a 5 mm height after initial import. Export/open changes the height to **10 mm**, with the same four vertices and two triangles. An additional independent reopen produced **15 mm**. | `native/src/io/hash_codec.cpp:2038` captures polygon rest positions from the imported mesh; `3854,3911` saves the current evaluated mesh. `native/src/scene/scene_store.cpp:3934` evaluates the Morph again; `native/src/scene/morph_physics.cpp:543–562` starts from the new rest and adds the weighted delta. |
| HASH-P1-03 | Indexed polygon Morph deltas lose their source-vertex correspondence when mesh import reindexes vertices. | The admitted Web fixture targets source vertex `"2"` at **(120,0,80) mm**. Native instead raises source vertex `"1"` at **(120,0,0) mm** to y=5; the intended vertex remains at y=0. The comparison matches unchanged `(x,z)` coordinates rather than buffer indices. | `native/src/io/hash_codec.cpp:1425` calls `computeCreaseNormals` before restoring Morph data. The delta reader around `2070–2095` continues interpreting the original numeric strings as mesh indices. No matching source-index remap is applied to those deltas. |
| HASH-P1-04 | Omitted Web SPL1 defaults are interpreted with different Native defaults. | A valid `DIN 912` bolt and `DIN 125` washer become type `regular` after Web semantic encode/reopen. Hardware approximation **20° becomes 15°**. In the washer fixture, vertices change **152→200**, triangles **144→192**, volume **38.4834272→38.8290731 mm³**, and the Z bounds change from approximately **±4.4316349 to ±4.50000048 mm**. | `index.html:18467,19712–19714` defines the Web hardware defaults. The real encoder at `index.html:23320` deliberately omits default parameters. `native/src/geometry/frame_parametric.hpp:31,34` initializes `approxAngleDeg=15` and `hardwareType="regular"`; `frame_parametric.cpp:1642–1678` overrides only keys present in SPL1. |

#### Minimal QuadPatch reproduction

Use the real bridge calls below, retaining the created object's `hash` as `owner`:

```js
await call('scene.new', {});
const object = await call('mesh.create', {
  name: 'Isolated QuadPatch',
  vertices: [0,0,0, 120,0,0, 120,0,80, 0,0,80],
  indices: [0,2,1, 0,3,2],
  creaseAngle: 37.25
});
await call('shader.quadPatch', {id: object.hash, enabled: true, cells: 12});
const saved = await exportHash();
// HASH mesh before reopen: 49 vertices, 72 triangles.
await openHash(saved);
// HASH mesh after reopen: 2842 vertices, 4176 triangles.
```

The bounds remain close to the same 120×80 mm sheet; the count explosion is decisive and is not a floating-point tolerance issue. The focused check compares counts exactly and uses a separate `1e-5 mm` geometry tolerance for bounds. It does not conflate this tolerance with the suite's `1e-6` affine-matrix requirement.

#### Minimal Morph reproduction

The source mesh is the same four-vertex sheet. Its canonical per-object HASH `parameters` record contains the following authoring metadata:

```json
{
  "version": 1,
  "animation": [],
  "tags": [{
    "kind": "morph",
    "uid": "10000000000000000000000000000002",
    "domain": "polygon",
    "params": {"mode": "Modelling", "Raised": 50},
    "vertexIds": ["0", "1", "2", "3"],
    "poses": [{
      "id": "raised",
      "name": "Raised",
      "weight": 50,
      "min": 0,
      "max": 100,
      "interpolation": "Linear",
      "nativeCurves": false,
      "deltas": [["2", [0, 10, 0]]]
    }]
  }]
}
```

The complete fixture includes HASH v1, owner/type/name/unit records, Float32 positions, Uint32 indices, and this typed value record. **The production Web `nativeDecodePlan` accepted it with empty `ignoredFeatures`, `ignoredExtensionRecords`, `unavailableTags`, and `unavailablePlugins`.** This rules out an unsupported or malformed Morph fixture as the cause.

The isolated results are:

| Logical source vertex | Source `(x,z)`, mm | Expected first y, mm | Actual first Native y, mm | Actual y after one Native save/reopen, mm |
| --- | --- | ---: | ---: | ---: |
| `0` | `(0,0)` | 0 | 0 | 0 |
| `1` | `(120,0)` | 0 | **5** | **10** |
| `2` | `(120,80)` | **5** | **0** | **0** |
| `3` | `(0,80)` | 0 | 0 | 0 |

Two distinct checks report the wrong target and the accumulated deformation. The latter compares the first Native evaluation with the next Native evaluation, so the intended initial 5 mm deformation is not counted as drift. Geometry order is ignored by matching each logical point using its unchanged `(x,z)` coordinates.

### P1: lights and cameras lose state

| ID | Confirmed finding | Evidence and scope | Production source evidence |
| --- | --- | --- | --- |
| HASH-P1-05 | Native RGB light color cannot survive the current canonical HASH export. | A configured RGB light changes from **`[0.2,1,0.3]` to `[0.479359,0.619015,1]`** after one Native export/open; intensity remains 2. Even the default native color `[1,.97,.93]` changes to `[1,.959758,.932913]`. | `native/src/io/hash_codec.cpp:1051–1064` projects arbitrary RGB onto a best-fit Kelvin value, searching only 1800–15000 K in 100 K steps. Export `3067–3073` stores the resulting three-number light record; import `1712–1716` converts Kelvin back to RGB. |
| HASH-P1-06 | Native authored camera FOV is discarded by actual Web SPL1 decoding. | FOV **57° becomes 45°** in Native→HASH→Web SPL1 decode/re-encode→Native. A raw HASH-record repack preserves it, which isolates the loss to semantic Web decoding. | Native import/export handles `fov` at `native/src/io/hash_codec.cpp:1901,3264`. The Web `render` parameter definition at `index.html:19735` has no FOV field; its decoder at `23337` discards unknown parameters. The same definition excludes native `near`, `far`, and `projection`; their exclusion is source-audited, while the runtime fixture specifically proves FOV loss. |
| HASH-P1-07 | `realtime during navigation:false` changes meaning after Native export and Web reload. | The Web boolean `false` is exported as Native string **`"off"`**. Web subsequently evaluates this string as enabled. | Native accepts boolean at `native/src/io/hash_codec.cpp:1898` but emits an on/off string at `3261`. Web decoding admits that string because the field exists and has no enum restriction. The consumer at `index.html:35653` uses `cam.params['realtime during navigation'] !== false`, which is true for `"off"`. |
| HASH-P1-08 | The public Native HASH export path drops the saved root camera record. | A valid Web **27-Float64 `K.camera`** record is absent after `scene.open`/`scene.export`. This is a public CommandBus export-path limitation; it does not mean the underlying codec has no camera-export implementation. | `native/src/io/hash_codec.cpp:2730–2733` writes `K.camera` only when `perspectiveCamera` is supplied. `native/src/editor/frame_ai_tools.cpp:2600` invokes the exporter without this argument. |

#### Minimal RGB light reproduction

```js
await call('scene.new', {});
const light = await call('scene.create', {type: 'infinite', name: 'RGB roundtrip'});
await call('light.configure', {
  entity: light.id, r: 0.2, g: 1, b: 0.3, intensity: 2
});
// scene.inspect lights[0].color: [0.2, 1, 0.3]
await openHash(await exportHash());
// scene.inspect lights[0].color: [0.479359, 0.619015, 1]
// scene.inspect lights[0].intensity remains 2.
```

The light creation helper has an additional API limitation: the Native `scene.create` Light branch (`native/src/editor/frame_ai_tools.cpp:1368–1374`) does not process a color-temperature parameter. Merely renaming a seed's `temperature` key to the Web field `temperature K` does not set the intended Native RGB. The independent repro above uses the supported `light.configure` operation directly.

The small intensity change **213→213.0000114440918 percent** seen in the broad fixture follows conversion through Float32 intensity and is not listed as a functional P1. Its relative error is approximately `5.4e-8`; a representation-aware intensity tolerance is appropriate.

### Metadata augmentation and accepted empty-default normalization

After the comparator matched records by identity and fields by owner/name, the revised broad run preserved Native→HASH→Web→Native documentation, AuthorData, fields, and program metadata. The remaining Web→Native differences were:

| ID | Difference | Assessment / source |
| --- | --- | --- |
| HASH-P2-01 | Root AuthorData gains one record and the Native `programs` array gains one program. The fixture changes from 3 to 4 author records and 1 to 2 programs. | `native/src/io/hash_codec.cpp:1108–1137` hydrates a `frame.scene-control` opaque object as a Native declarative program even when canonical Web `data.source` is a numeric index into `refs`. `2789–2831` exports and mirrors the Native program store back into AuthorData. The original source/opaque records remain; this is additional incompatible representation, not demonstrated loss of the original text. |
| Accepted normalization | An empty owner `authorData.retired:[]` is omitted. | The final suite treats this as the same empty default and does not fail it or report deletion of retired identities. |

The independently established schema gap of nine missing Web Scene Control tools remains P1; the extra metadata described here is a separate issue. The metadata evidence does not establish that Native can execute canonical Web Scene Control programs.

### Additional Native-to-Web authoring limitation

Native Lathe `segments:24` becomes the Native default32 after an actual Web semantic decode/re-encode. The diagnostic fixture changed **4248→5664 vertices**, **1416→1888 triangles**, and approximately **45699.9827→45806.0619 mm³** volume. Web `definitions.lathe` at `index.html:19725` exposes only `angle`, so `23337` discards `segments`. This is loss of a Native authoring setting when saving through Web. It does not make `segments` a valid Web-authored parameter. Unsupported Native Sweep/Extrude extras require the same distinction between declared Web input and Native extension preservation.

### Interpretation safeguards

- The three focused regression checks ran against actual native behavior and failed independently: QuadPatch persistence, Morph target correspondence, and Morph persistence. The separate canonical Web admission check passed.
- Source-vertex identity matters for Morph. Sorting mesh points is appropriate for a geometry-only comparison, but cannot excuse applying a Morph to a different logical point.
- The initial broad report's reordered `scene.objects`, fields, and AuthorData arrays do not establish corruption. The revised comparator matches their stable identities.
- Raw HASH envelope roundtrip and actual Web SPL1 decode/re-encode are distinct observations. The latter is necessary to expose the FOV/default/unsupported-parameter losses.
- No result in this appendix depends on invalid owner UV storage, a simultaneous asset path/image record, or an incorrect surface type; those broad-fixture issues were removed separately.

### P1: additional measured authoring and unit gaps

The final Sweep fixture uses the real `cad.createSweep` command with nondefault inputs. Its Native `scaleEnd:0.75` and `twistDeg:17` become **1 and 0** after actual Web semantic decode/re-encode. Vertices change **10305→10308**, triangles **3435→3436**, boundary edges **3→0**, and the signed-volume magnitude changes **13362.4881→17339.4324 mm³**. The largest bbox-component drift is **1.473336 mm**. A raw FrameHash repack preserves the Native parameters and geometry; the independent canonical Web Sweep fixture passes. Web `definitions.sweep` contains only its supported `movement` control, so it cannot retain these Native controls. Sources: `index.html:19726,23337`; `native/src/editor/command_bus.cpp:741–754`; `native/src/io/hash_codec.cpp:1810,3160`.

The composite Morph/Curvature/QuadPatch Web owner also loses explicit `vertexIds` and nondefault `creaseAngle:37.25` in its authoring record. The isolated Morph probes establish that index correspondence and rest geometry are actually wrong; the combined-scene count increase is not relied on as the sole evidence. Curvature mask contents remain comparable after mapping regenerated tag identities; a changed UID alone is classified P2.

| Priority / probe | Expected | Observed |
| --- | --- | --- |
| PASS: `transform.apply`, 100 mm cube | Extent `[250,100,100]` mm | `[249.999996275,99.9999985099,99.9999985099]` mm, within `1e-4 mm` |
| P1: `transform.set`, channel size / axis 0 / value 250 | Extent `[250,100,100]` mm | `[25000,100,100]` mm |
| P1: `physics.configure`, disabled physics / `groundY:125` | HASH ground `125 mm` | HASH ground `125000 mm` |
| P1: Native default disabled physics | Web HASH gravity `[0,-9810,0] mm/s²` | Native HASH gravity `[0,-9.81,0]` |

`transform.set` treats an absolute requested size as the transform-column scale. The error depends on the original extent; it is not a universal mm/m conversion factor. The Native `transform.apply` control and actual Web `numericDelta` both implement requested size/current size. Sources: `native/src/editor/frame_ai_tools.cpp:3056,3110,3148`; `index.html:32361,49226–49227`.

Native `physics.configure` copies `groundY` directly into scene-space metres, and HASH export multiplies it by `sceneToMmScale`. HASH import already converts mm to scene units. Sources: `native/src/editor/command_bus.cpp:1803,1828`; `native/src/io/hash_codec.cpp:2166,3619`; `index.html:48605`.

Native default gravity is in m/s², while the actual Web default and public tool description use mm/s². HASH import/export copies the gravity vector without conversion, preserving its numbers while changing its meaning. Sources: `native/src/scene/morph_physics.hpp:104`; `native/src/io/hash_codec.cpp:2174,3625`; `index.html:24939,48590`. These probes serialize **disabled** physics; they do not claim a simulated trajectory comparison.

### P2: remaining representation differences

| Difference | Measured scope and interpretation |
| --- | --- |
| Polygon storage aliases | The Web UV sheet and masked-material sheet change from 4 storage vertices to 6; triangle corners, two triangles, UV values, material parameters, texture bytes, and masks are preserved. Counts are still reported exactly. |
| Appearance tag identities | Native regenerates UV/material tag UIDs. The UV-only sheet also gains one implicit base material binding. Channel contents and precedence are compared independently from UID spelling. |
| Curvature/QuadPatch tag identities | UIDs are regenerated; referenced face masks are compared using the corresponding identity mapping. These spelling changes do not by themselves establish mask loss. |
| Owner traversal order | The animation/Target fixture changes `root.all` order from animated mesh / target / child to animated mesh / child / target. References and evaluated pose survive. |
| Scene Control metadata | Root AuthorData grows 3→4 records and `programs` grows 1→2. Original content survives; canonical Web program execution was not demonstrated. |
| Shading API spelling | `view.set({shading:'wire'})` works and persists the correct numeric/HASH mode, but `scene.inspect().view.shading` returns `"wireframe"` instead of Web `"wire"`. |

### Additional creation-path observations

Two focused investigations used while making the fixtures meaningful found accepted-but-ignored Native creation parameters. These are **P1 API behavior gaps observed outside the 219-check summary**; the final matrix uses direct supported commands to avoid mistaking ignored setup for successful parity.

- Native `scene.create` with Sweep `{twist:17,'scale end':0.75}` succeeds but exports `twistDeg:0,scaleEnd:1`. Its dispatch calls `cad.createSweep` with empty arguments and the general parameter application has no Sweep branch. The final fixture instead calls `cad.createSweep({twistDeg:17,scaleEnd:0.75})`, and the final full run measures the subsequent Web loss above. Sources: `native/src/editor/frame_ai_tools.cpp:485,1170,1502,1615`.
- The Native light creation branch does not apply the requested Web color temperature. Renaming `temperature` to canonical `temperature K` does not fix that path. The final fixture configures actual RGB through `light.configure`; its arbitrary RGB loss and Kelvin-derived point-light control are thus real observations. Source: `native/src/editor/frame_ai_tools.cpp:1368–1374`.

## WASM versus Native C++

The suite loads the **committed** `wasm/frame-core.wasm`, ABI 1, and invokes its real exported operations. The temporary C++ adapter invokes the corresponding production kernels on byte-identical Float32/SPL1 input, with explicit mm→m scale where required. It does not duplicate the algorithms in JavaScript. The local adapter links the freshly built current CPU core; the report records the library and binary fingerprints.

The kernel section has **51 checks: 43 PASS, 8 FAIL**. Two are prerequisite/comparator controls; the remaining 49 are kernel or RMF-plan cases. Each operation is repeated twice per engine to test determinism. The comparator has negative controls for changed geometry, removed triangles, changed UVs, and an invalid index.

| Kernel family | Cases | Outcome |
| --- | --- | --- |
| Boolean Union / Subtract / Intersect | All three at scales 0.001 and 1 | 6/6 PASS |
| Unite | Exact nested cavity; smooth QEF | 2/2 PASS |
| Retopology | QEM; Isotropic | Isotropic PASS; QEM P2 |
| Plane Slice | Positive X; negative Y; split-only | 3/3 PASS |
| Smart UV | Same mesh/options with explicit UV comparison | PASS |
| SplinePatch | CAD and Organic at subdivisions 3 and 6 | 4/4 PASS |
| RMF plans | CAD and Organic at subdivisions 3 and 6 | 4/4 byte-exact PASS |
| Parametric solids/parts | Cube, Cylinder, Tube, Sphere, Capsule, DIN 933 bolt, DIN 934 nut, DIN 125 washer | 8/8 PASS |
| Plants | All 16 presets | 9 PASS, 7 P1 FAIL |
| Plant edge cases | Zero growth; ground zero density; winter deciduous | 3/3 PASS |

### P1: seven procedural plant presets produce different geometry

Common input: seed **29**, day **172**, growth **75**, density **45**, height **1500 mm**, unit scale **0.001**. For every failing preset, both engines return **160 storage vertices / 96 triangles**, 96 logical vertices, 184 edges, 80 boundary edges, 8 components, and zero non-manifold/degenerate entries. Topology counts agree and both engines are individually deterministic, but the vertex coordinates and bbox do not agree.

| Preset | Max bbox error (mm) | Sampled surface distance (mm) | WASM volume diagnostic (m³) | Native volume diagnostic (m³) |
| --- | --- | --- | --- | --- |
| 9 shrub | 104.638696 | 307.803363 | 0.021217332346 | 0.017611359130 |
| 10 grass | 103.858829 | 252.070302 | 0.005769629905 | 0.005187263418 |
| 11 tall_grass | 103.858829 | 252.070302 | 0.005769629905 | 0.005187263418 |
| 12 daisy | 104.638696 | 252.136052 | 0.026575675156 | 0.024572353924 |
| 13 poppy | 104.638696 | 252.136052 | 0.026575675156 | 0.024572353924 |
| 14 lavender | 104.638696 | 252.136052 | 0.026575675156 | 0.024572353924 |
| 15 iris | 104.638696 | 252.136052 | 0.026575675156 | 0.024572353924 |

These plant meshes have open foliage components. Their volume value is the triangle-integral diagnostic used by the comparator, not a claim of enclosed physical plant volume. The bbox and coordinate differences independently establish the mismatch.

A source-audit candidate is the ground-foliage branch near `native/src/geometry/procedural_plants.cpp:500`, which supplies two stateful `rng.nextF()` calls as arguments of one `addBentFoliageCard` invocation. Different argument evaluation order could change the random values used for bend and width. Fern uses a different branch and passes. **This is a hypothesis, not a proven causal fix**: the committed WASM binary's build provenance was not reconstructed, and source age/compiler differences have not been experimentally separated.

### P2: QEM uses an alternative planar tessellation

Both engines produce **32 storage vertices / 16 triangles**, the same bounds, **10 logical vertices / 24 edges**, a closed manifold with Euler characteristic 2 and one component. Volume is **1.140000029007594 m³** in WASM versus **1.1400000290075938 m³** in Native. At a 1e-6 m vertex matching tolerance, **6 WASM shading vertices / 3 Native logical vertices** have no counterpart, yet the sampled nearest-surface distance is only **5.76e-16 m**.

This remains a strict parity failure, classified **P2 alternative tessellation**. The evidence does not establish a shape deformation; matching invariants and finite surface samples are not a formal Hausdorff-equivalence proof. Both implementations are individually deterministic. The comparison ignores mere buffer permutations but does not silently accept new vertex placements. Relevant code: `native/src/geometry/retopology.cpp`; dispatch in `native/wasm/wasm_geometry_api.cpp`.

## AI registry parity (source and live CPU bridge)

The test resolves the actual HTML schema constructors and wrappers without initializing the UI or executing handlers. It parses every C++ registration in `command_bus.cpp` followed by `frame_ai_tools.cpp`, preserving the production override order. All 218 parsed native names, descriptions, argument names, types and required flags match live `listTools` exactly. The HTML registry contains 149 tools; 140 names are shared. Source-parser controls exercise constant loops, aliases, inert handlers, ignored comments/strings and explicit rejection of unresolved conditional registrations.

**Priority:** missing Web commands and incompatible required argument names are P1; additional native tools and schema discoverability/validation-description differences are P2. These counts do not claim that every metadata difference is a separate runtime bug.

### P1: nine Web Scene Control commands are absent in Native

- `programs.describe` — `index.html:48191`.
- `programs.invoke` — `index.html:48197`.
- `programs.job` — `index.html:48198`.
- `programs.panel` — `index.html:48193`.
- `programs.restart` — `index.html:48196`.
- `programs.start` — `index.html:48194`.
- `programs.status` — `index.html:48192`.
- `programs.stop` — `index.html:48195`.
- `programs.terminateContext` — `index.html:48199`.

Native `programs.list/get/set/delete/run` are a separate declarative interface; their existence does not implement these nine Web lifecycle commands. A live call to `programs.describe` returns `{"ok":false,"message":"Unknown tool: programs.describe"}`.

### Argument-name differences

| Tool | Web only | Native only | Source |
| --- | --- | --- | --- |
| `authorData.replace` | — | `entity`, `expectedRevision`, `format`, `id`, `kind`, `payload` | `index.html:48202`; `native/src/editor/frame_ai_tools.cpp:7947` |
| `fields.list` | `owner` | `entity` | `index.html:48203`; `native/src/editor/command_bus.cpp:1530` |
| `fields.read` | — | `entity`, `name` | `index.html:48204`; `native/src/editor/frame_ai_tools.cpp:7624` |
| `fields.write` | — | `boolValue`, `entity`, `expectedRevision`, `kind`, `name`, `numValue`, `value` | `index.html:48206`; `native/src/editor/frame_ai_tools.cpp:7699` |

**P1 reproducer:** `fields.list` with the valid Web shape `{"owner":""}` is rejected by the live bridge: `Unknown parameter 'owner' for tool 'fields.list'`. The other three rows expose additional legacy native arguments and weaker required flags; those are P2 schema divergence unless a separate behavior probe demonstrates an unsafe effect.

### Required-argument differences (P2 metadata)

All six entries below are required in Web and optional in the native registry:

- `authorData.replace.owner`.
- `authorData.replace.expected`.
- `authorData.replace.records`.
- `fields.read.owner`.
- `fields.read.field`.
- `fields.write.writes`.

### Type differences (P2 metadata)

There are 132 argument type differences: 70 native `Any` entries omit the Web type, and 62 entity-reference entries expose a broader native JSON transport. Native `EntityId` accepts a string, integer or null (later validity checks still apply); `EntityList` accepts valid string/integer references. These reference extensions do not themselves prove broken calls.

**Web `array<any>` → Native `Any` (`any`):**

`authorData.replace.records`.

**Web `array<array<any>>` → Native `Any` (`any`):**

`morph.edit.deltas`.

**Web `array<array<number>>` → Native `Any` (`any`):**

`diagnostics.pixels.points`, `mesh.edit.line`, `render.pixels.points`, `spline.lineCut.line`.

**Web `array<integer>` → Native `Any` (`any`):**

`animation.capture.vertices`, `curves.view.axes`, `diagnostics.appearance.corners`, `diagnostics.appearance.faces`, `diagnostics.mesh.cells`, `diagnostics.normals.corners`, `diagnostics.softSelection.vertices`, `material.assign.faces`, `mesh.create.indices`, `mesh.edit.vertices`, `mesh.edit.faces`, `mesh.inspect.vertices`, `mesh.inspect.faces`, `mesh.replace.indices`, `mesh.replace.sourceFaces`, `mesh.retopologize.faces`, `uv.transform.cells`, `uv.transform.faces`, `uv.unwrap.cells`, `uv.unwrap.faces`, `view.edgeAngles.faces`.

**Web `array<integer|string>` → Native `Any` (`any`):**

`scene.select.components`.

**Web `array<number>` → Native `Any` (`any`):**

`mesh.create.vertices`, `mesh.replace.vertices`, `mesh.replace.uv`, `morph.importSkeleton.times`, `selection.rectangle.rect`, `uv.set.triangles`, `uv.transform.translate`, `uv.transform.scale`, `uv.transform.pivot`, `view.set.camera`.

**Web `array<object>` → Native `Any` (`any`):**

`api.batch.commands`, `fields.readBatch.reads`, `fields.write.writes`, `morph.edit.regions`, `morph.edit.groups`, `physics.configure.colliders`, `uv.set.cells`.

**Web `array<string>` → Native `Any` (`any`):**

`collab.claim.ids`, `collab.claims.ids`, `geometry.bevel.edges`, `geometry.bevel.vertices`, `mesh.edit.edges`, `spline.border.segments`, `spline.delete.vertices`, `spline.delete.segments`, `spline.lineCut.segments`, `spline.outline.segments`, `spline.tangents.vertices`.

**Web `array<string>` → Native `EntityList` (`array<integer|string>`):**

`animation.sampleTransforms.ids`, `scene.connect.ids`, `scene.create.inputs`, `scene.delete.ids`, `scene.duplicate.ids`, `scene.export.ids`, `scene.group.ids`, `scene.saveAs.ids`, `scene.select.ids`, `tag.read.ids`, `tag.set.ids`, `transform.apply.ids`, `transform.set.ids`.

**Web `array|number` → Native `Any` (`any`):**

`animation.key.value`.

**Web `null|number` → Native `Any` (`any`):**

`physics.configure.groundY`.

**Web `object` → Native `Any` (`any`):**

`authorData.replace.expected`, `collab.run.args`, `collab.run.expected`, `material.create.params`, `morph.edit.values`, `physics.setMasses.masses`, `plugins.command.args`, `scene.catalogue.params`, `scene.create.params`, `scene.update.params`, `spline.replace.data`, `tag.set.params`.

**Web `string` → Native `EntityId` (`integer|null|string`):**

`animation.capture.id`, `animation.inspect.id`, `animation.key.id`, `animation.tangent.id`, `animation.trajectory.id`, `diagnostics.appearance.id`, `diagnostics.mesh.id`, `diagnostics.normals.id`, `diagnostics.replicas.id`, `diagnostics.softSelection.id`, `geometry.bevel.id`, `material.assign.id`, `material.remove.id`, `measure.gap.from`, `measure.gap.to`, `mesh.edit.id`, `mesh.inspect.id`, `mesh.replace.id`, `mesh.retopologize.id`, `mesh.toSplinePatch.id`, `morph.edit.id`, `morph.importSkeleton.id`, `physics.configure.id`, `physics.inspect.id`, `physics.reset.id`, `physics.setMasses.id`, `physics.step.id`, `scene.convert.id`, `scene.create.parent`, `scene.update.id`, `scene.update.parent`, `selection.loop.id`, `shader.quadPatch.id`, `spline.border.id`, `spline.delete.id`, `spline.inspect.id`, `spline.lineCut.id`, `spline.outline.id`, `spline.rebuild.id`, `spline.replace.id`, `spline.tangents.id`, `uv.inspect.id`, `uv.renderTemplate.id`, `uv.set.id`, `uv.transform.id`, `uv.unwrap.id`, `uv.window.id`, `view.edgeAngles.id`, `view.project.id`.

### Enum, range, array and nested-schema differences (P2 metadata)

The native parameter registry carries name/type/required only. The following grouped table is the exact expanded comparison of all 316 differing argument constraints; every argument is listed once. Handlers may perform additional checks, so missing registry constraints are not automatically missing runtime validation.

#### Constraint group 1

- Web: `{"additionalProperties":false,"properties":{"epoch":{"maxLength":4096,"type":"string"},"revision":{"maximum":9007199254740990,"minimum":0,"type":"integer"}},"required":["epoch","revision"]}`.
- Native: `{}`.

`authorData.replace.expected`.

#### Constraint group 2

- Web: `{"additionalProperties":false,"properties":{"epoch":{"maxLength":4096,"type":"string"},"revision":{"minimum":0,"type":"integer"}},"required":["epoch","revision"]}`.
- Native: `{}`.

`collab.run.expected`.

#### Constraint group 3

- Web: `{"additionalProperties":true,"properties":{}}`.
- Native: `{}`.

`collab.run.args`, `material.create.params`, `morph.edit.values`, `physics.setMasses.masses`, `plugins.command.args`, `scene.catalogue.params`, `scene.create.params`, `scene.update.params`, `spline.replace.data`, `tag.set.params`.

#### Constraint group 4

- Web: `{"enum":["Arc","Linear","Spline"]}`.
- Native: `{}`.

`morph.edit.interpolation`.

#### Constraint group 5

- Web: `{"enum":["Bend","Gaussian"]}`.
- Native: `{}`.

`view.edgeAngles.mode`.

#### Constraint group 6

- Web: `{"enum":["Modelling","Edit","Solve"]}`.
- Native: `{}`.

`morph.edit.mode`.

#### Constraint group 7

- Web: `{"enum":["addPoint","lineCut","bridge","closeHole","delete"]}`.
- Native: `{}`.

`mesh.edit.op`.

#### Constraint group 8

- Web: `{"enum":["atlas","box","planar","cylindrical","spherical","grid"]}`.
- Native: `{}`.

`uv.unwrap.method`.

#### Constraint group 9

- Web: `{"enum":["auto","texture"]}`.
- Native: `{}`.

`mesh.create.storage`.

#### Constraint group 10

- Web: `{"enum":["baseColor","emissive","roughness","metalness","opacity","normal","ao"]}`.
- Native: `{}`.

`material.texture.slot`.

#### Constraint group 11

- Web: `{"enum":["create","add","capture","mode","set","solve","key","options","inspect","remove"]}`.
- Native: `{}`.

`morph.edit.action`.

#### Constraint group 12

- Web: `{"enum":["hash","stl","glb","ply","vtk","3mf","html"]}`.
- Native: `{}`.

`scene.export.format`.

#### Constraint group 13

- Web: `{"enum":["image","video"]}`.
- Native: `{}`.

`render.export.kind`.

#### Constraint group 14

- Web: `{"enum":["in","out"]}`.
- Native: `{}`.

`animation.tangent.side`.

#### Constraint group 15

- Web: `{"enum":["keyframes","poses"]}`.
- Native: `{}`.

`morph.importSkeleton.mode`.

#### Constraint group 16

- Web: `{"enum":["object","vertex","edge","polygon"]}`.
- Native: `{}`.

`scene.select.mode`, `view.set.mode`.

#### Constraint group 17

- Web: `{"enum":["open","focus","close","status"]}`.
- Native: `{}`.

`uv.window.action`.

#### Constraint group 18

- Web: `{"enum":["open","focus","close"]}`.
- Native: `{}`.

`view.window.action`.

#### Constraint group 19

- Web: `{"enum":["open","saveAs","save"]}`.
- Native: `{}`.

`scene.file.request.action`.

#### Constraint group 20

- Web: `{"enum":["position","rotation","size"]}`.
- Native: `{}`.

`transform.set.channel`.

#### Constraint group 21

- Web: `{"enum":["r","g","b","a","luminance"]}`.
- Native: `{}`.

`material.texture.channel`.

#### Constraint group 22

- Web: `{"enum":["replace","add","toggle"]}`.
- Native: `{}`.

`selection.pick.operation`, `selection.rectangle.operation`.

#### Constraint group 23

- Web: `{"enum":["soft","hard","equal"]}`.
- Native: `{}`.

`spline.tangents.action`.

#### Constraint group 24

- Web: `{"enum":["soft","hard"]}`.
- Native: `{}`.

`animation.key.interpolation`.

#### Constraint group 25

- Web: `{"enum":["solid","wireframe","solid-wire","isoparms","solid-isoparms","off","render","render-wire","render-isoparms"]}`.
- Native: `{}`.

`view.set.shading`.

#### Constraint group 26

- Web: `{"enum":["time","2d","3d"]}`.
- Native: `{}`.

`curves.view.mode`.

#### Constraint group 27

- Web: `{"enum":["undo","redo"]}`.
- Native: `{}`.

`edit.history.action`.

#### Constraint group 28

- Web: `{"enum":["vertex","edge","polygon"]}`.
- Native: `{}`.

`mesh.edit.mode`.

#### Constraint group 29

- Web: `{"enum":["world","object"]}`.
- Native: `{}`.

`transform.apply.coordinates`, `transform.set.coordinates`, `view.set.coordinates`.

#### Constraint group 30

- Web: `{"enum":["x","y","z"]}`.
- Native: `{}`.

`uv.unwrap.axis`.

#### Constraint group 31

- Web: `{"exclusiveMaximum":1,"exclusiveMinimum":0}`.
- Native: `{}`.

`mesh.edit.t`.

#### Constraint group 32

- Web: `{"exclusiveMinimum":0,"maximum":1}`.
- Native: `{}`.

`physics.step.dt`.

#### Constraint group 33

- Web: `{"exclusiveMinimum":0,"maximum":240}`.
- Native: `{}`.

`morph.importSkeleton.fps`.

#### Constraint group 34

- Web: `{"exclusiveMinimum":0,"maximum":32}`.
- Native: `{}`.

`uv.renderTemplate.lineWidth`.

#### Constraint group 35

- Web: `{"exclusiveMinimum":0}`.
- Native: `{}`.

`mesh.retopologize.deviation`, `selection.soft.radius`, `uv.unwrap.scale`.

#### Constraint group 36

- Web: `{"items":{"additionalProperties":false,"properties":{"a":{"items":{"type":"number"},"maxItems":3,"minItems":3,"type":"array"},"b":{"items":{"type":"number"},"maxItems":3,"minItems":3,"type":"array"},"center":{"items":{"type":"number"},"maxItems":3,"minItems":3,"type":"array"},"radius":{"exclusiveMinimum":0,"type":"number"},"type":{"enum":["sphere","capsule"]}},"type":"object"},"maxItems":128}`.
- Native: `{}`.

`physics.configure.colliders`.

#### Constraint group 37

- Web: `{"items":{"additionalProperties":false,"properties":{"angle":{"type":"number"},"axis":{"items":{"type":"number"},"maxItems":3,"type":"array"},"center":{"items":{"type":"number"},"maxItems":3,"type":"array"},"controls":{"items":{"maxLength":4096,"type":"string"},"maxItems":1000000,"type":"array"},"position":{"items":{"type":"number"},"maxItems":3,"type":"array"},"referenceFrame":{"type":"boolean"},"scale":{"items":{"type":"number"},"maxItems":3,"type":"array"}},"required":["controls","center","axis","angle"],"type":"object"},"maxItems":10000}`.
- Native: `{}`.

`morph.edit.regions`.

#### Constraint group 38

- Web: `{"items":{"additionalProperties":false,"properties":{"args":{"additionalProperties":true,"properties":{},"type":"object"},"as":{"maxLength":4096,"type":"string"},"name":{"maxLength":4096,"type":"string"}},"required":["name"],"type":"object"},"maxItems":1000,"minItems":1}`.
- Native: `{}`.

`api.batch.commands`.

#### Constraint group 39

- Web: `{"items":{"additionalProperties":false,"properties":{"axes":{"items":{"maxLength":4096,"type":"string"},"maxItems":3,"type":"array"},"center":{"items":{"type":"number"},"maxItems":3,"type":"array"},"controls":{"items":{"maxLength":4096,"type":"string"},"maxItems":1000000,"type":"array"}},"required":["controls","axes"],"type":"object"},"maxItems":10000}`.
- Native: `{}`.

`morph.edit.groups`.

#### Constraint group 40

- Web: `{"items":{"additionalProperties":false,"properties":{"edgeKey":{"maxLength":4096,"type":"string"},"index":{"minimum":0,"type":"integer"},"uv":{"items":{"items":{"type":"number"},"maxItems":2,"minItems":2,"type":"array"},"maxItems":1024,"type":"array"}},"type":"object"},"maxItems":200000}`.
- Native: `{}`.

`uv.set.cells`.

#### Constraint group 41

- Web: `{"items":{"additionalProperties":false,"properties":{"epoch":{"maxLength":4096,"type":"string"},"field":{"maxLength":4096,"type":"string"},"owner":{"maxLength":32,"type":"string"},"revision":{"maximum":9007199254740990,"minimum":0,"type":"integer"},"value":{}},"required":["owner","field","value","epoch","revision"],"type":"object"},"maxItems":128,"minItems":1}`.
- Native: `{}`.

`fields.write.writes`.

#### Constraint group 42

- Web: `{"items":{"additionalProperties":false,"properties":{"field":{"maxLength":128,"type":"string"},"owner":{"maxLength":32,"type":"string"}},"required":["owner","field"],"type":"object"},"maxItems":128,"minItems":1}`.
- Native: `{}`.

`fields.readBatch.reads`.

#### Constraint group 43

- Web: `{"items":{"items":{"type":"number"},"maxItems":2,"minItems":2,"type":"array"},"maxItems":1000,"minItems":2}`.
- Native: `{}`.

`mesh.edit.line`, `spline.lineCut.line`.

#### Constraint group 44

- Web: `{"items":{"items":{"type":"number"},"maxItems":2,"minItems":2,"type":"array"},"maxItems":64}`.
- Native: `{}`.

`diagnostics.pixels.points`, `render.pixels.points`.

#### Constraint group 45

- Web: `{"items":{"maxItems":2,"type":"array"},"maxItems":1000000}`.
- Native: `{}`.

`morph.edit.deltas`.

#### Constraint group 46

- Web: `{"items":{"maxLength":4096,"type":"string"},"maxItems":1000,"minItems":1}`.
- Native: `{}`.

`collab.claim.ids`, `collab.claims.ids`.

#### Constraint group 47

- Web: `{"items":{"maxLength":4096,"type":"string"},"maxItems":10000,"minItems":1}`.
- Native: `{}`.

`scene.export.ids`, `scene.saveAs.ids`, `transform.apply.ids`, `transform.set.ids`.

#### Constraint group 48

- Web: `{"items":{"maxLength":4096,"type":"string"},"maxItems":100000}`.
- Native: `{}`.

`scene.connect.ids`, `scene.group.ids`, `spline.delete.vertices`, `spline.tangents.vertices`.

#### Constraint group 49

- Web: `{"items":{"maxLength":4096,"type":"string"},"maxItems":10000}`.
- Native: `{}`.

`animation.sampleTransforms.ids`, `scene.delete.ids`, `scene.duplicate.ids`, `scene.select.ids`, `tag.read.ids`, `tag.set.ids`.

#### Constraint group 50

- Web: `{"items":{"maxLength":4096,"type":"string"},"maxItems":128}`.
- Native: `{}`.

`scene.create.inputs`.

#### Constraint group 51

- Web: `{"items":{"maxLength":4096,"type":"string"},"maxItems":200000}`.
- Native: `{}`.

`geometry.bevel.edges`, `geometry.bevel.vertices`, `mesh.edit.edges`, `spline.border.segments`, `spline.delete.segments`, `spline.lineCut.segments`, `spline.outline.segments`.

#### Constraint group 52

- Web: `{"items":{"minimum":-1,"type":"integer"},"maxItems":500000}`.
- Native: `{}`.

`mesh.replace.sourceFaces`.

#### Constraint group 53

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":100000}`.
- Native: `{}`.

`animation.capture.vertices`, `mesh.edit.vertices`.

#### Constraint group 54

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":10000}`.
- Native: `{}`.

`mesh.inspect.vertices`, `mesh.inspect.faces`.

#### Constraint group 55

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":1000}`.
- Native: `{}`.

`diagnostics.softSelection.vertices`.

#### Constraint group 56

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":1500000}`.
- Native: `{}`.

`mesh.create.indices`, `mesh.replace.indices`.

#### Constraint group 57

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":200000}`.
- Native: `{}`.

`uv.transform.cells`, `uv.unwrap.cells`.

#### Constraint group 58

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":3}`.
- Native: `{}`.

`curves.view.axes`.

#### Constraint group 59

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":500000,"minItems":1}`.
- Native: `{}`.

`material.assign.faces`, `mesh.retopologize.faces`, `view.edgeAngles.faces`.

#### Constraint group 60

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":500000}`.
- Native: `{}`.

`mesh.edit.faces`, `uv.transform.faces`, `uv.unwrap.faces`.

#### Constraint group 61

- Web: `{"items":{"minimum":0,"type":"integer"},"maxItems":64}`.
- Native: `{}`.

`diagnostics.appearance.corners`, `diagnostics.appearance.faces`, `diagnostics.mesh.cells`, `diagnostics.normals.corners`.

#### Constraint group 62

- Web: `{"items":{},"maxItems":512}`.
- Native: `{}`.

`authorData.replace.records`.

#### Constraint group 63

- Web: `{"maxItems":100000}`.
- Native: `{}`.

`scene.select.components`.

#### Constraint group 64

- Web: `{"maxItems":2,"minItems":2}`.
- Native: `{}`.

`uv.transform.translate`, `uv.transform.scale`, `uv.transform.pivot`.

#### Constraint group 65

- Web: `{"maxItems":27}`.
- Native: `{}`.

`view.set.camera`.

#### Constraint group 66

- Web: `{"maxItems":3000000}`.
- Native: `{}`.

`mesh.replace.uv`.

#### Constraint group 67

- Web: `{"maxItems":300}`.
- Native: `{}`.

`morph.importSkeleton.times`.

#### Constraint group 68

- Web: `{"maxItems":3}`.
- Native: `{}`.

`animation.key.value`.

#### Constraint group 69

- Web: `{"maxItems":4,"minItems":4}`.
- Native: `{}`.

`selection.rectangle.rect`.

#### Constraint group 70

- Web: `{"maxItems":6000000}`.
- Native: `{}`.

`uv.set.triangles`.

#### Constraint group 71

- Web: `{"maxItems":750000}`.
- Native: `{}`.

`mesh.create.vertices`, `mesh.replace.vertices`.

#### Constraint group 72

- Web: `{"maxLength":1048576}`.
- Native: `{}`.

`docs.create.text`, `docs.replace.expected`, `docs.replace.text`, `docs.search.query`, `docs.update.text`.

#### Constraint group 73

- Web: `{"maxLength":128}`.
- Native: `{}`.

`collab.request.requestId`, `collab.run.requestId`, `docs.create.version`, `docs.delete.version`, `docs.replace.version`, `docs.update.version`, `fields.read.field`.

#### Constraint group 74

- Web: `{"maxLength":188743680}`.
- Native: `{}`.

`material.texture.base64`, `morph.importSkeleton.base64`.

#### Constraint group 75

- Web: `{"maxLength":255}`.
- Native: `{}`.

`scene.file.request.name`.

#### Constraint group 76

- Web: `{"maxLength":256}`.
- Native: `{}`.

`collab.join.name`, `collab.update.name`.

#### Constraint group 77

- Web: `{"maxLength":32}`.
- Native: `{}`.

`authorData.get.owner`, `authorData.inspect.owner`, `authorData.replace.owner`, `fields.read.owner`.

#### Constraint group 78

- Web: `{"maxLength":4096}`.
- Native: `{}`.

`animation.capture.id`, `animation.inspect.id`, `animation.key.id`, `animation.key.path`, `animation.tangent.id`, `animation.trajectory.id`, `collab.claim.task`, `collab.join.task`, `collab.message.text`, `collab.run.name`, `collab.update.task`, `diagnostics.appearance.id`, `diagnostics.mesh.id`, `diagnostics.normals.id`, `diagnostics.replicas.id`, `diagnostics.softSelection.id`, `fields.readBatch.epoch`, `geometry.bevel.id`, `material.assign.id`, `material.assign.material`, `material.create.name`, `material.remove.id`, `material.remove.tag`, `material.rename.material`, `material.rename.name`, `material.texture.material`, `material.texture.url`, `material.texture.asset`, `material.texture.name`, `measure.gap.from`, `measure.gap.to`, `mesh.create.name`, `mesh.edit.id`, `mesh.edit.edge`, `mesh.inspect.id`, `mesh.replace.id`, `mesh.retopologize.id`, `mesh.toSplinePatch.id`, `morph.edit.id`, `morph.edit.name`, `morph.edit.pose`, `morph.importSkeleton.url`, `morph.importSkeleton.name`, `morph.importSkeleton.id`, `physics.configure.id`, `physics.inspect.id`, `physics.reset.id`, `physics.setMasses.id`, `physics.step.id`, `plugins.command.id`, `plugins.command.operation`, `plugins.create.plugin`, `plugins.create.type`, `plugins.describe.plugin`, `scene.catalogue.type`, `scene.convert.id`, `scene.create.type`, `scene.create.name`, `scene.create.parent`, `scene.export.name`, `scene.export.read.id`, `scene.export.release.id`, `scene.file.reload.baseVersion`, `scene.file.reload.version`, `scene.host.connect.url`, `scene.host.connect.token`, `scene.merge.url`, `scene.open.path`, `scene.open.name`, `scene.save.path`, `scene.saveAs.path`, `scene.saveAs.name`, `scene.update.id`, `scene.update.name`, `scene.update.parent`, `selection.loop.id`, `selection.loop.edge`, `shader.quadPatch.id`, `spline.border.id`, `spline.delete.id`, `spline.inspect.id`, `spline.lineCut.id`, `spline.outline.id`, `spline.rebuild.id`, `spline.replace.id`, `spline.tangents.id`, `tag.read.kind`, `tag.set.kind`, `tag.set.uid`, `uv.inspect.id`, `uv.renderTemplate.id`, `uv.renderTemplate.background`, `uv.renderTemplate.lineColor`, `uv.set.id`, `uv.transform.id`, `uv.unwrap.id`, `uv.window.id`, `view.edgeAngles.id`, `view.edgeAngles.tag`, `view.project.id`, `view.set.focus`.

#### Constraint group 79

- Web: `{"maxLength":64}`.
- Native: `{}`.

`collab.claim.session`, `collab.claims.session`, `collab.events.session`, `collab.events.stream`, `collab.leave.session`, `collab.message.session`, `collab.message.to`, `collab.release.session`, `collab.release.claim`, `collab.request.session`, `collab.run.session`, `collab.run.document`, `collab.update.session`.

#### Constraint group 80

- Web: `{"maximum":0.4,"minimum":0}`.
- Native: `{}`.

`uv.transform.padding`, `uv.unwrap.padding`.

#### Constraint group 81

- Web: `{"maximum":1,"minimum":0}`.
- Native: `{}`.

`physics.configure.damping`, `physics.configure.stiffness`, `physics.configure.bendStiffness`, `physics.configure.followStiffness`.

#### Constraint group 82

- Web: `{"maximum":100,"minimum":0}`.
- Native: `{}`.

`morph.edit.frame`.

#### Constraint group 83

- Web: `{"maximum":1000,"minimum":0}`.
- Native: `{}`.

`diagnostics.replicas.limit`.

#### Constraint group 84

- Web: `{"maximum":1000,"minimum":1}`.
- Native: `{}`.

`collab.claims.limit`, `collab.events.limit`, `collab.participants.limit`, `scene.file.changes.limit`.

#### Constraint group 85

- Web: `{"maximum":100000,"minimum":0}`.
- Native: `{}`.

`morph.importSkeleton.frameStart`.

#### Constraint group 86

- Web: `{"maximum":100000,"minimum":1}`.
- Native: `{}`.

`morph.importSkeleton.frameEnd`, `uv.inspect.maxItems`.

#### Constraint group 87

- Web: `{"maximum":1048576,"minimum":1}`.
- Native: `{}`.

`scene.export.read.length`.

#### Constraint group 88

- Web: `{"maximum":120,"minimum":1}`.
- Native: `{}`.

`diagnostics.frame.frames`.

#### Constraint group 89

- Web: `{"maximum":180,"minimum":0}`.
- Native: `{}`.

`mesh.create.creaseAngle`, `mesh.inspect.angle`, `mesh.retopologize.creaseAngle`.

#### Constraint group 90

- Web: `{"maximum":2,"minimum":0}`.
- Native: `{}`.

`transform.set.axis`.

#### Constraint group 91

- Web: `{"maximum":300,"minimum":1}`.
- Native: `{}`.

`morph.importSkeleton.samples`.

#### Constraint group 92

- Web: `{"maximum":32,"minimum":1}`.
- Native: `{}`.

`physics.configure.substeps`.

#### Constraint group 93

- Web: `{"maximum":60,"minimum":1}`.
- Native: `{}`.

`view.edgeAngles.angle`.

#### Constraint group 94

- Web: `{"maximum":600,"minimum":1}`.
- Native: `{}`.

`physics.step.steps`.

#### Constraint group 95

- Web: `{"maximum":6000,"minimum":6}`.
- Native: `{}`.

`shader.quadPatch.cells`.

#### Constraint group 96

- Web: `{"maximum":60000,"minimum":0}`.
- Native: `{}`.

`scene.file.wait.timeoutMs`.

#### Constraint group 97

- Web: `{"maximum":8192,"minimum":64}`.
- Native: `{}`.

`uv.renderTemplate.width`, `uv.renderTemplate.height`.

#### Constraint group 98

- Web: `{"maximum":86400,"minimum":1}`.
- Native: `{}`.

`collab.join.ttlSeconds`, `collab.update.ttlSeconds`.

#### Constraint group 99

- Web: `{"maximum":89,"minimum":0.5}`.
- Native: `{}`.

`mesh.retopologize.angle`.

#### Constraint group 100

- Web: `{"minimum":0}`.
- Native: `{}`.

`animation.key.frame`, `animation.seek.frame`, `animation.seek.fromFrame`, `animation.tangent.frame`, `animation.trajectory.frame`, `collab.claims.offset`, `collab.events.after`, `collab.participants.offset`, `docs.replace.start`, `docs.replace.end`, `mesh.edit.face`, `mesh.edit.vertex`, `mesh.retopologize.smooth`, `morph.importSkeleton.animation`, `morph.importSkeleton.skin`, `physics.configure.defaultMass`, `physics.setMasses.defaultMass`, `render.export.start`, `render.export.end`, `render.pixels.view`, `scene.export.read.offset`, `scene.file.changes.offset`, `scene.file.changes.cursor`, `scene.file.wait.after`, `selection.pick.view`, `view.edgeAngles.smooth`, `view.edgeAngles.deviation`, `view.set.index`, `view.window.index`.

### Native-only extensions (78; P2 exact-registry differences)

These are distinct commands present only in Native. They are reported without treating every platform extension as a lost Web feature.

- **anim:** `anim.deleteKey`, `anim.listTracks`, `anim.setFrame`, `anim.setKey`, `anim.setPropertyKey`, `anim.setRange`, `anim.toggleLoop`, `anim.togglePlay`.
- **authorData:** `authorData.remove`.
- **cad:** `cad.createBoolean`, `cad.createExtrude`, `cad.createLathe`, `cad.createSplinePatch`, `cad.createSweep`, `cad.createUnite`, `cad.setSplinePatchParams`.
- **camera:** `camera.configure`.
- **cloner:** `cloner.setSurfaceTarget`.
- **collab:** `collab.status`, `collab.sync`.
- **curvature:** `curvature.setTag`.
- **diagnostics:** `diagnostics.scene`, `diagnostics.selection`.
- **doc:** `doc.get`, `doc.redo`, `doc.set`, `doc.undo`.
- **fields:** `fields.delete`.
- **history:** `history.redo`, `history.undo`.
- **light:** `light.configure`.
- **material:** `material.delete`, `material.duplicate`, `material.update`.
- **mesh:** `mesh.toQuadSplinePatch`.
- **morph:** `morph.setInterp`, `morph.setMode`, `morph.setWeight`.
- **param:** `param.createSolid`, `param.createSpline`.
- **physics:** `physics.bindCollider`, `physics.setEnabled`.
- **plant:** `plant.create`.
- **programs:** `programs.delete`, `programs.get`, `programs.list`, `programs.run`, `programs.set`.
- **scene:** `scene.autoPivot`, `scene.clearIsolate`, `scene.clearSelection`, `scene.copy`, `scene.createCamera`, `scene.createCloner`, `scene.createFileInstance`, `scene.createGroup`, `scene.createInstance`, `scene.createLight`, `scene.createSymmetry`, `scene.createTarget`, `scene.deleteSelected`, `scene.isolate`, `scene.listMaterials`, `scene.makeEditable`, `scene.paste`, `scene.rename`, `scene.reparent`, `scene.rescale`, `scene.selectMany`, `scene.setEnabled`, `scene.setShading`, `scene.setVisible`, `scene.ungroup`.
- **spline:** `spline.create`.
- **stock:** `stock.create`.
- **transform:** `transform.commitDelta`, `transform.setLocal`, `transform.setPivot`.

### Unit/default metadata (P2)

The actual Web `app.describe` declares `millimetres; rotation degrees; screen CSS pixels`. Native `app.describe` has no `units` field. Neither Web argument schemas nor native `CommandParamSchema` contain explicit per-argument unit/default metadata; the native structure only contains name, type and required. The test reports this as an observability gap and does not infer a physical unit from a parameter name. Numerical mm/m and physics probes belong to the separate executable unit checks.

The complete machine-readable source locations and schemas are returned as `schemaDiff` by the suite. No production source was changed.

## Verification boundaries and next priorities

The final run completed all 219 checks with no blocked prerequisites. `node --check` passes, and CLI error-code checks and the discovery override controls were exercised. All production files remained unchanged. The output gate deliberately remains red until implementation work resolves or explicitly changes the relevant contracts.

The evidence covers portable CPU C++, HASH/authoring semantics, actual Web CPU schema/codec/admission/evaluation helpers, and the committed C++ WASM kernels. It does **not** cover live browser WebGPU rendering, DX12/DXR, GPU texture upload/shading, Windows execution, or a Physics simulation trajectory. PBR/Glass/SSS/environment coverage is serialization/parameter/asset coverage, not an image comparison. The schema parser validates declarations against live Native `listTools`; it does not assert that every accepted command has identical runtime behavior.

The recommended repair order is: preserve source/rest geometry and Morph indices; correct public size/physics units; preserve camera/light state and generator defaults/controls; resolve missing Scene Control/Fields API contracts; establish reproducible plant generation across toolchains; then reconcile the documented P2 schema and representation differences. Implementation changes are outside this two-file audit task.
