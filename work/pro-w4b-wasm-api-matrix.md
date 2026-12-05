# W4b — WASM API, memory, edge cases and determinism

## Recorded result

**Overall: FAIL, exit code 1.** The test completed all requested work. Ten repeated-case rows fail: nine format-to-HASH conversions generate new GUIDs and therefore violate exact byte determinism; DXF flat import publishes invalid scene bounds. No repeated-case allocator growth was observed after warmup. These failures are asserted and remain failures in the executable suite; there is no expected-failure allowlist.

Run completed **2026-12-05 20:37:24 Europe/Moscow** (2026-12-05T17:37:24.328Z), on **linux x64, Node v24.22.3**. Elapsed time: **13.258 s**, including isolated Node workers, contract checks and measurement overhead. This is a functional regression result, not a performance certification.

Base: `ed03e2d2db7b74a536278f225ab3791ff839c13f`. Branch requested and created with `git fetch origin && git checkout -B pro/w4b origin/main`. Only `tests/pro-w4b-wasm-api-matrix.mjs` and this report are task changes. The committed WASM was loaded directly; production C++, WASM sources, binaries and `index.html` were not edited or rebuilt.

| Check group | Result | Meaning |
| --- | --- | --- |
| Contract and actual browser-wrapper checks | 230 / 230 PASS | 206 static ABI/call-site checks + 24 executed wrapper checks |
| Exported function signatures | 46 / 46 PASS | 42 project functions + 4 Emscripten runtime functions |
| Repeated operations, combined gates | 88 / 98 PASS | 100 actual calls per operation in each of two fresh WASM instances |
| Operation completion | 98 / 98 PASS | All 19,600 measured operation invocations returned results |
| Semantic validation of repeated outputs | 97 / 98 PASS | DXF scene bounds fail on every call in both instances |
| Memory after warmup | 98 / 98 PASS | Live chunk bytes, arena span and linear pages; every sample checked |
| Within-instance exact determinism | 89 / 98 PASS | Calls 1 and 100 plus every intermediate result |
| Between-instance exact determinism | 89 / 98 PASS | Both endpoints and every aligned result hash |
| Edge cases and normal-cube recovery | 99 / 99 PASS | 68 geometry/SPL1 + 31 I/O/codec cases, each on two fresh instances |
| Repeated edge/recovery memory cleanup | 99 / 99 PASS | One warmup cycle, then an identical measured cycle on each instance |

## Reproduce

Use a modern Node release with WebAssembly SIMD and worker threads; this run used Node 24.22.3. No npm installation, native bridge executable, browser, GPU or external fixture download is required. The standard loader in `native/wasm/frame_wasm_loader.mjs` marshals the real binary ABI; it is not a mock implementation.

```sh
node tests/pro-w4b-wasm-api-matrix.mjs
```

The default command performs the full matrix and writes no files. Progress is written to stderr; structured JSON, including every post-call memory sample and output hash, goes to stdout. Exit code 1 is the recorded result for the defects below. To retain JSON or reproduce a smaller portion:

```sh
node tests/pro-w4b-wasm-api-matrix.mjs --json=/tmp/pro-w4b-wasm-api-matrix.json
node tests/pro-w4b-wasm-api-matrix.mjs --case="DXF"
node tests/pro-w4b-wasm-api-matrix.mjs --case="import to HASH"
node tests/pro-w4b-wasm-api-matrix.mjs --case="Unite"
```

Defaults are `--iterations=100 --warmup=10 --timeout-ms=60000`. Warmup calls are calls 1–10 of the 100, so the first/call-100 comparison includes cold execution. Each repeated case runs in an isolated Node worker and creates two distinct instances from the same unmodified compiled module. A worker timeout, trap, unknown allocator layout, validation failure or byte mismatch fails the case. An unmatched case filter also exits nonzero. Any smaller custom iteration count must be treated as a different qualification run.

## Findings

### F1 — DXF flat-scene bounds are invalid

`frame_wasm_io_import_flat(9, ...)` successfully imports the exported 1 m cube. The mesh contains 36 shading vertices, 12 triangles, independent oriented volume 1, and mesh bounds `[0,0,0]` to `[1,1,1]`. The scene header instead reports:

```text
boundsMin = [ 3.4028234663852886e+38,  3.4028234663852886e+38,  3.4028234663852886e+38]
boundsMax = [-3.4028234663852886e+38, -3.4028234663852886e+38, -3.4028234663852886e+38]
```

The invariant `Scene bounds minima must not exceed maxima` fails **100/100 calls on each of the two instances**. The output is repeatable and its memory is stable; repeatability does not make the metadata valid. A consumer using this header for scene framing or broad-phase bounds would receive an inverted empty AABB.

Source diagnosis: [`importDxfBytes`](../native/src/io/extra_io.cpp), especially its final publication near lines 2567 and 2588, copies entity/mesh counts and roots from `finalizeImportedMesh` but never copies `mr.worldBounds` to `outResult.worldBounds`; the spline branch also leaves bounds unfilled. [`wasm_core_io_api.cpp`](../native/wasm/wasm_core_io_api.cpp), lines 92–93, then copies those bounds into `WasmFlatSceneHeader`. This explains the measured header. A production repair would propagate valid combined bounds for both mesh and spline paths; no such repair is part of this test-only change.

### F2 — All nine imported-format-to-HASH byte streams vary

STL, OBJ, GLB, STEP, PLY, VTK, 3MF, SVG and DXF imports create new owner identifiers. Each of the 100 calls produced a different HASH byte stream within each instance, and the two independent instances differ as well. The first changed raw file byte between calls 1 and 100 is **offset 56**, at the first owner GUID in the global `K.all` record. Complete files, including all IDs, are compared without normalization.

| Input format | Bytes, call 1 / call 100 | Distinct outputs A / B | First raw byte difference | Memory |
| --- | --- | --- | --- | --- |
| STL | 659 / 659 | 100 / 100 | 56 | PASS |
| OBJ | 664 / 664 | 100 / 100 | 56 | PASS |
| GLB | 663 / 663 | 100 / 100 | 56 | PASS |
| STEP | 671 / 671 | 100 / 100 | 56 | PASS |
| PLY | 657 / 657 | 100 / 100 | 56 | PASS |
| VTK | 657 / 657 | 100 / 100 | 56 | PASS |
| 3MF | 653 / 653 | 100 / 100 | 56 | PASS |
| SVG | 1094 / 1094 | 100 / 100 | 56 | PASS |
| DXF | 687 / 687 | 100 / 100 | 56 | PASS |

Source diagnosis: [`SceneStore::initialEntropySeed`](../native/src/scene/scene_store.cpp), line 27, combines clocks, the scene address and a store counter; `SceneStore::allocateFreshGuid`, line 113, generates fresh identities. The measured variation is consistent with that code. Fresh identity on import may be intentional product behavior, but it does not satisfy the requested literal byte-determinism contract. The tests keep it as FAIL rather than silently deleting or substituting GUIDs. Fixed-GUID HASH→HASH, HASH blocks, Share URLs and the separate geometry results are stable. The flat import checks independently validate geometry, apart from F1.

### F3 — Thirteen core exports have no call site in index.html

All 83 core API call sites resolve and have the correct argument count, but `index.html` uses 29 of the 42 project exports. The following 13 exports are available in the binary/C++ ABI but not called by that HTML. This is an integration coverage observation, not an invented missing-symbol failure; several editor operations use separate GPU/embedded paths.

- `frame_wasm_rmf_plan_header`
- `frame_wasm_rmf_plan_free`
- `frame_wasm_unite`
- `frame_wasm_isotropic_remesh`
- `frame_wasm_taubin_smooth`
- `frame_wasm_spline_patch_rmf_plan`
- `frame_wasm_param_solid_from_spl1`
- `frame_wasm_procedural_plant`
- `frame_wasm_plant_texture_png`
- `frame_wasm_io_import_flat`
- `frame_wasm_flat_scene_header`
- `frame_wasm_flat_scene_mesh`
- `frame_wasm_flat_scene_free`

### F4 — glTF JSON import is not in this WASM API

The public format enum includes ID 10 and the export switch handles `kFormatGltf`, but the import switch in [`wasm_core_io_api.cpp`](../native/wasm/wasm_core_io_api.cpp) has no glTF-JSON case. The requested nine external formats are all exercised in both directions. An additional GLTF export case passes; this report does not imply GLTF JSON import support or count it as a pass.

### F5 — Procedural PNG size comment differs from implementation

The comment in [`procedural_plants.hpp`](../native/src/geometry/procedural_plants.hpp), line 74, says 256×256. Both implementations in [`procedural_plants.cpp`](../native/src/geometry/procedural_plants.cpp), lines 282 and 314, use 128×128. This is a documentation discrepancy observed during fixture review. The suite validates PNG signature and bounded positive dimensions, rather than turning a stale comment into a new product requirement.

## Memory method and measured dynamics

All measurements are taken after a complete call and after the loader/raw adapter frees its input allocations and returned mesh/byte/scene/RMF/BVH handles. Linear memory is measured with `memory.buffer.byteLength`; it cannot shrink and alone would miss small leaks inside the initial 16 MiB. The suite therefore also performs a read-only walk of the current wasm32 dlmalloc chunk chain, separating live chunk bytes from reusable free capacity.

The observer allocates one 32-byte canary (40 bytes including allocator bookkeeping). It checks alignment, the first arena offset relative to the initialized stack, chunk sizes, PINUSE/previous-size consistency, the arena terminator and restored WASM stack pointer. Before every instance test it deliberately retains allocations of 17, 4,096 and 65,536 bytes, checks their exact live-byte/chunk increase, frees them and verifies return to baseline. It neither edits allocator metadata nor patches/rebuilds the WASM. A changed allocator layout fails measurement explicitly. The scope is the measured arena beginning at the first post-initialization allocation; static/pre-initialization storage is not reported as live application allocations.

**Observed:** every instance retained exactly **16,777,216 bytes = 256 WebAssembly pages = 16 MiB** throughout. After warmup, live bytes were **56** in 97 cases and **72** for QuadPatch BVH/topology, including the 40-byte observer allocation. Thus the measured additional retained bytes were 16 or 32 respectively; no full result mesh or scene remained allocated. This small stable remainder is consistent with persistent handle-map bucket capacity; the observer measures sizes, not C++ object identities.

Every sample from calls 11–100 was checked for any increase in live bytes, arena span or linear pages. The recorded count of post-warmup growth events is **zero**, in both instances of every case. The largest arena span after warmup was **512,896 bytes** for both Unite modes. This is arena capacity including freed reusable chunks, not live geometry, process RSS or peak memory inside an individual call. All A/B memory trajectories match for the tested deterministic inputs.

The calibration itself expands the initial measured arena span to 70,528 bytes. Table entries below are **arena bytes** at selected calls for every case whose arena expanded further; all unlisted cases stayed at 70,528 bytes. Live bytes start at 40 and reach 56 on the first successful call, or 72 for QuadPatch, then remain stable. There were no page-growth events even during warmup.

| Case | Before calls | Call 1 | Call 5 | Call 10 | Call 50 | Call 100 |
| --- | --- | --- | --- | --- | --- | --- |
| Unite fast | 70528 | 512896 | 512896 | 512896 | 512896 | 512896 |
| Unite quality | 70528 | 512896 | 512896 | 512896 | 512896 | 512896 |
| QEM | 70528 | 168832 | 172928 | 172928 | 172928 | 172928 |
| Plant Oak | 70528 | 78720 | 86912 | 86912 | 86912 | 86912 |
| Plant PNG bark | 70528 | 398208 | 398208 | 398208 | 398208 | 398208 |
| Plant PNG foliage | 70528 | 398208 | 398208 | 398208 | 398208 | 398208 |
| I/O STL import to HASH | 70528 | 74624 | 74624 | 74624 | 74624 | 74624 |
| I/O OBJ import to HASH | 70528 | 74624 | 74624 | 74624 | 74624 | 74624 |
| I/O GLB import to HASH | 70528 | 78720 | 78720 | 78720 | 78720 | 78720 |
| I/O STEP import flat | 70528 | 107392 | 107392 | 107392 | 107392 | 107392 |
| I/O STEP import to HASH | 70528 | 168832 | 172928 | 172928 | 172928 | 172928 |
| I/O PLY import to HASH | 70528 | 74624 | 74624 | 74624 | 74624 | 74624 |
| I/O VTK import to HASH | 70528 | 74624 | 74624 | 74624 | 74624 | 74624 |
| I/O 3MF export | 70528 | 82816 | 82816 | 82816 | 82816 | 82816 |
| I/O 3MF import to HASH | 70528 | 78720 | 78720 | 78720 | 78720 | 78720 |
| I/O SVG import to HASH | 70528 | 95104 | 95104 | 95104 | 95104 | 95104 |
| I/O DXF import to HASH | 70528 | 78720 | 78720 | 78720 | 78720 | 78720 |
| HASH scene encode | 70528 | 74624 | 74624 | 74624 | 74624 | 74624 |
| HASH Share URL encode | 70528 | 74624 | 74624 | 74624 | 74624 | 74624 |
| HASH Share URL decode | 70528 | 74624 | 74624 | 74624 | 74624 | 74624 |
| Gzip compress | 70528 | 86912 | 86912 | 86912 | 86912 | 86912 |
| HASH block encode bytes | 70528 | 86912 | 86912 | 86912 | 86912 | 86912 |
| HASH block encode uint32 | 70528 | 99200 | 99200 | 99200 | 99200 | 99200 |
| HASH block encode float32 | 70528 | 123776 | 123776 | 123776 | 123776 | 123776 |
| HASH block encode float64 | 70528 | 78720 | 78720 | 78720 | 78720 | 78720 |
| HASH block encode text | 70528 | 74624 | 74624 | 74624 | 74624 | 74624 |

The edge suite additionally performs one edge→ordinary-cube warmup cycle and one identical measured cycle. This permits `last_error` string capacity to be retained once, then requires no retained-byte/arena/page increase in the second cycle. All 99 cases pass on both instances. This two-cycle error-path check is distinct from the 100-call repeated-operation memory qualification.

## Repeated-operation matrix

Each row represents **100 calls in instance A + 100 calls in instance B**. “Valid” includes actual operation completion and the independent output validator on all calls. “1=100” requires exact semantic payload bytes at both endpoints and one identical result throughout the sequence. “A=B” requires exact first/last bytes and equal hashes for every aligned call. Heap status includes both instances. The displayed live bytes and arena span are identical in A and B; arrows show call 10 → call 100.

### Geometry, SplinePatch, Hardware and Plant

| Case | Valid | Heap | 1=100 A/B | A=B | Live B | Arena B | Overall |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Boolean Union | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Boolean Subtract | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Boolean Intersect | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Unite fast | PASS | PASS | PASS | PASS | 56 → 56 | 512896 → 512896 | PASS |
| Unite quality | PASS | PASS | PASS | PASS | 56 → 56 | 512896 → 512896 | PASS |
| QEM | PASS | PASS | PASS | PASS | 56 → 56 | 172928 → 172928 | PASS |
| Isotropic Remesh | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Plane Slice | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Subdivide linear | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Subdivide Loop | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| SmartUV | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Taubin Smooth | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| SplinePatch evaluate cad | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| SplinePatch RMF plan cad | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| SplinePatch evaluate organic | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| SplinePatch RMF plan organic | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Hardware Bolt DIN 933 M8x25 | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Hardware Nut DIN 934 M8 | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Hardware Washer DIN 125 M8 | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Plant Oak | PASS | PASS | PASS | PASS | 56 → 56 | 86912 → 86912 | PASS |
| Plant Fern | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Plant Grass | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| Plant PNG bark | PASS | PASS | PASS | PASS | 56 → 56 | 398208 → 398208 | PASS |
| Plant PNG foliage | PASS | PASS | PASS | PASS | 56 → 56 | 398208 → 398208 | PASS |
| QuadPatch BVH and topology | PASS | PASS | PASS | PASS | 72 → 72 | 70528 → 70528 | PASS |

### Scene formats and Share URL

| Case | Valid | Heap | 1=100 A/B | A=B | Live B | Arena B | Overall |
| --- | --- | --- | --- | --- | --- | --- | --- |
| I/O STL export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O STL import flat | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O STL import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 74624 → 74624 | **FAIL** |
| I/O OBJ export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O OBJ import flat | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O OBJ import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 74624 → 74624 | **FAIL** |
| I/O GLB export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O GLB import flat | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O GLB import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 78720 → 78720 | **FAIL** |
| I/O STEP export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O STEP import flat | PASS | PASS | PASS | PASS | 56 → 56 | 107392 → 107392 | PASS |
| I/O STEP import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 172928 → 172928 | **FAIL** |
| I/O PLY export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O PLY import flat | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O PLY import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 74624 → 74624 | **FAIL** |
| I/O VTK export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O VTK import flat | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O VTK import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 74624 → 74624 | **FAIL** |
| I/O 3MF export | PASS | PASS | PASS | PASS | 56 → 56 | 82816 → 82816 | PASS |
| I/O 3MF import flat | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O 3MF import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 78720 → 78720 | **FAIL** |
| I/O SVG export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O SVG import flat | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O SVG import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 95104 → 95104 | **FAIL** |
| I/O DXF export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O DXF import flat | **FAIL** | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | **FAIL** |
| I/O DXF import to HASH | PASS | PASS | **FAIL** | **FAIL** | 56 → 56 | 78720 → 78720 | **FAIL** |
| I/O GLTF export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH scene encode | PASS | PASS | PASS | PASS | 56 → 56 | 74624 → 74624 | PASS |
| HASH scene decode raw | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH scene decode compressed | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O SVG cubic contour import | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| I/O SVG cubic contour export | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH Share URL encode | PASS | PASS | PASS | PASS | 56 → 56 | 74624 → 74624 | PASS |
| HASH Share URL decode | PASS | PASS | PASS | PASS | 56 → 56 | 74624 → 74624 | PASS |

### HASH blocks, prediction and gzip

| Case | Valid | Heap | 1=100 A/B | A=B | Live B | Arena B | Overall |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Gzip compress | PASS | PASS | PASS | PASS | 56 → 56 | 86912 → 86912 | PASS |
| Gzip decompress | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block encode bytes | PASS | PASS | PASS | PASS | 56 → 56 | 86912 → 86912 | PASS |
| HASH block decode bytes/raw | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode bytes/gzip | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode bytes/chosen | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block encode uint32 | PASS | PASS | PASS | PASS | 56 → 56 | 99200 → 99200 | PASS |
| HASH block decode uint32/raw | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode uint32/gzip | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode uint32/chosen | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH predict uint32 | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH restore uint32 | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode uint32/prediction | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode uint32/gzip-prediction | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block encode ids | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode ids/raw | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode ids/gzip | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode ids/chosen | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block encode float32 | PASS | PASS | PASS | PASS | 56 → 56 | 123776 → 123776 | PASS |
| HASH block decode float32/raw | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode float32/gzip | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode float32/chosen | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH predict float32 | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH restore float32 | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode float32/prediction | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode float32/gzip-prediction | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block encode float64 | PASS | PASS | PASS | PASS | 56 → 56 | 78720 → 78720 | PASS |
| HASH block decode float64/raw | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode float64/gzip | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode float64/chosen | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block encode text | PASS | PASS | PASS | PASS | 56 → 56 | 74624 → 74624 | PASS |
| HASH block decode text/raw | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode text/gzip | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode text/chosen | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block encode value | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode value/raw | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode value/gzip | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |
| HASH block decode value/chosen | PASS | PASS | PASS | PASS | 56 → 56 | 70528 → 70528 | PASS |

Fixture details: Boolean and Plane Slice use independent analytically known cube volumes. QEM receives a separately constructed 192-triangle subdivided cube and must actually simplify it; the result has 96 triangles and volume 1. Unite uses a rotated second operand at resolution 16 to exercise voxel extraction, yielding 2,588 triangles in each mode rather than only an axis-aligned-box shortcut. A curved SPL1 v4 quad exercises CAD/Organic evaluation and RMF planning. Hardware fixtures cover M8 DIN 933 bolt, DIN 934 nut and DIN 125 washer. Plant fixtures use seeded Oak, Fern and Grass; bark and foliage PNG generation is separate. Unit-cube file fixtures use a fixed GUID and the Unicode name `W4b cube / Куб Ω`; SVG additionally has a curved cubic contour.

Geometry validators check finite positions/normals/UVs, counts, index bounds, triangle metadata lengths, actual per-mesh bounds and independent oriented volume where a known solid volume is applicable. File validators check signatures/lengths and unit-cube geometry after import. HASH/gzip checks include independent Node zlib decompression. Mesh and RMF result comparisons contain copied payload arrays and scalar metadata, not allocator addresses or opaque handle IDs. The test never normalizes coordinates, signed zero, file GUIDs or clock-dependent data.

## Edge-case matrix

Each row runs on two fresh instances; each instance executes the edge twice and the normal recovery three times (initial reference plus one immediately after each edge). Recovery must exactly match the pre-edge ordinary result. The 47 expected-rejection rows require a specific matching diagnostic, not just any exception. A WASM trap never counts as a valid rejection. The other 52 rows must return valid output. Planar/one-triangle inputs to Boolean/Unite qualify input handling and recovery only; their acceptance does not certify meaningful closed-solid CSG.

| Case | Expected behavior | Result | Cube recovery A/B | Second-cycle cleanup A/B |
| --- | --- | --- | --- | --- |
| Boolean Union / empty | Diagnostic rejection | PASS | PASS | PASS |
| Boolean Union / plane | Valid result | PASS | PASS | PASS |
| Boolean Union / triangle | Valid result | PASS | PASS | PASS |
| Boolean Union / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Boolean Union / scale 1e3 | Valid result | PASS | PASS | PASS |
| Boolean Subtract / empty | Diagnostic rejection | PASS | PASS | PASS |
| Boolean Subtract / plane | Valid result | PASS | PASS | PASS |
| Boolean Subtract / triangle | Valid result | PASS | PASS | PASS |
| Boolean Subtract / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Boolean Subtract / scale 1e3 | Valid result | PASS | PASS | PASS |
| Boolean Intersect / empty | Diagnostic rejection | PASS | PASS | PASS |
| Boolean Intersect / plane | Valid result | PASS | PASS | PASS |
| Boolean Intersect / triangle | Valid result | PASS | PASS | PASS |
| Boolean Intersect / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Boolean Intersect / scale 1e3 | Valid result | PASS | PASS | PASS |
| Unite fast / empty | Diagnostic rejection | PASS | PASS | PASS |
| Unite fast / plane | Valid result | PASS | PASS | PASS |
| Unite fast / triangle | Valid result | PASS | PASS | PASS |
| Unite fast / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Unite fast / scale 1e3 | Valid result | PASS | PASS | PASS |
| Unite quality / empty | Diagnostic rejection | PASS | PASS | PASS |
| Unite quality / plane | Valid result | PASS | PASS | PASS |
| Unite quality / triangle | Valid result | PASS | PASS | PASS |
| Unite quality / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Unite quality / scale 1e3 | Valid result | PASS | PASS | PASS |
| QEM / empty | Diagnostic rejection | PASS | PASS | PASS |
| QEM / plane | Valid result | PASS | PASS | PASS |
| QEM / triangle | Valid result | PASS | PASS | PASS |
| QEM / scale 1e-3 | Valid result | PASS | PASS | PASS |
| QEM / scale 1e3 | Valid result | PASS | PASS | PASS |
| Isotropic Remesh / empty | Diagnostic rejection | PASS | PASS | PASS |
| Isotropic Remesh / plane | Valid result | PASS | PASS | PASS |
| Isotropic Remesh / triangle | Valid result | PASS | PASS | PASS |
| Isotropic Remesh / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Isotropic Remesh / scale 1e3 | Valid result | PASS | PASS | PASS |
| Plane Slice / empty | Diagnostic rejection | PASS | PASS | PASS |
| Plane Slice / plane | Valid result | PASS | PASS | PASS |
| Plane Slice / triangle | Valid result | PASS | PASS | PASS |
| Plane Slice / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Plane Slice / scale 1e3 | Valid result | PASS | PASS | PASS |
| Subdivide linear / empty | Diagnostic rejection | PASS | PASS | PASS |
| Subdivide linear / plane | Valid result | PASS | PASS | PASS |
| Subdivide linear / triangle | Valid result | PASS | PASS | PASS |
| Subdivide linear / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Subdivide linear / scale 1e3 | Valid result | PASS | PASS | PASS |
| Subdivide Loop / empty | Diagnostic rejection | PASS | PASS | PASS |
| Subdivide Loop / plane | Valid result | PASS | PASS | PASS |
| Subdivide Loop / triangle | Valid result | PASS | PASS | PASS |
| Subdivide Loop / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Subdivide Loop / scale 1e3 | Valid result | PASS | PASS | PASS |
| SmartUV / empty | Diagnostic rejection | PASS | PASS | PASS |
| SmartUV / plane | Valid result | PASS | PASS | PASS |
| SmartUV / triangle | Valid result | PASS | PASS | PASS |
| SmartUV / scale 1e-3 | Valid result | PASS | PASS | PASS |
| SmartUV / scale 1e3 | Valid result | PASS | PASS | PASS |
| Taubin Smooth / empty | Diagnostic rejection | PASS | PASS | PASS |
| Taubin Smooth / plane | Valid result | PASS | PASS | PASS |
| Taubin Smooth / triangle | Valid result | PASS | PASS | PASS |
| Taubin Smooth / scale 1e-3 | Valid result | PASS | PASS | PASS |
| Taubin Smooth / scale 1e3 | Valid result | PASS | PASS | PASS |
| SplinePatch cad / scale 0.001 | Valid result | PASS | PASS | PASS |
| SplinePatch cad / scale 1000 | Valid result | PASS | PASS | PASS |
| SplinePatch organic / scale 0.001 | Valid result | PASS | PASS | PASS |
| SplinePatch organic / scale 1000 | Valid result | PASS | PASS | PASS |
| evalSplinePatch / empty | Diagnostic rejection | PASS | PASS | PASS |
| buildRmfRibbonPlan / empty | Diagnostic rejection | PASS | PASS | PASS |
| evalSplinePatch / missing cage | Diagnostic rejection | PASS | PASS | PASS |
| buildRmfRibbonPlan / missing cage | Diagnostic rejection | PASS | PASS | PASS |
| I/O HASH empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O HASH empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O STL empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O STL empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O OBJ empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O OBJ empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O GLB empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O GLB empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O STEP empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O STEP empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O PLY empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O PLY empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O VTK empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O VTK empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O 3MF empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O 3MF empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O SVG empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O SVG empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O DXF empty import and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O DXF empty convert and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| HASH truncated input and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| Gzip CRC corruption and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| Gzip decoded-size limit and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| HASH incomplete float32 record and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| HASH nonfinite float32 and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| HASH index cap and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| HASH truncated prediction and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| HASH unsupported prediction type and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O unknown format and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| I/O unsupported destination and cube recovery | Diagnostic rejection | PASS | PASS | PASS |
| Share URL malformed input and cube recovery | Diagnostic rejection | PASS | PASS | PASS |

## Complete exported-function contract

The test reads the actual WASM type/import/function/export sections and derives each project signature from every `FRAME_WASM_EXPORT` declaration in `native/wasm/*.cpp`. It independently compares the parsed export inventory with `WebAssembly.Module.exports` and the CMake `CORE_IO_EXPORTS` list. All declarations and binary API symbols are present exactly once. Pointer types map to wasm32 `i32`; float/double map to `f32`/`f64`. Runtime entries are identified separately. `memory` and `__indirect_function_table` are non-function exports and are included in inventory agreement, not incorrectly counted as C++ APIs.

| Export | Binary signature | Declaration / owner | Result |
| --- | --- | --- | --- |
| `frame_wasm_abi_version` | `() → i32` | `native/wasm/wasm_geometry_api.cpp:169` | PASS |
| `frame_wasm_alloc` | `(i32) → i32` | `native/wasm/wasm_geometry_api.cpp:173` | PASS |
| `frame_wasm_free` | `(i32) → void` | `native/wasm/wasm_geometry_api.cpp:177` | PASS |
| `frame_wasm_last_error_ptr` | `() → i32` | `native/wasm/wasm_geometry_api.cpp:181` | PASS |
| `frame_wasm_last_error_len` | `() → i32` | `native/wasm/wasm_geometry_api.cpp:185` | PASS |
| `frame_wasm_mesh_header` | `(i32) → i32` | `native/wasm/wasm_geometry_api.cpp:189` | PASS |
| `frame_wasm_mesh_free` | `(i32) → void` | `native/wasm/wasm_geometry_api.cpp:194` | PASS |
| `frame_wasm_bytes_ptr` | `(i32) → i32` | `native/wasm/wasm_geometry_api.cpp:198` | PASS |
| `frame_wasm_bytes_len` | `(i32) → i32` | `native/wasm/wasm_geometry_api.cpp:203` | PASS |
| `frame_wasm_bytes_free` | `(i32) → void` | `native/wasm/wasm_geometry_api.cpp:208` | PASS |
| `frame_wasm_rmf_plan_header` | `(i32) → i32` | `native/wasm/wasm_geometry_api.cpp:212` | PASS |
| `frame_wasm_rmf_plan_free` | `(i32) → void` | `native/wasm/wasm_geometry_api.cpp:217` | PASS |
| `frame_wasm_boolean` | `(i32, i32, i32, i32, i32, i32, i32, i32, i32, i32, i32, f32) → i32` | `native/wasm/wasm_geometry_api.cpp:225` | PASS |
| `frame_wasm_unite` | `(i32, i32, i32, f64, i32, i32) → i32` | `native/wasm/wasm_geometry_api.cpp:250` | PASS |
| `frame_wasm_retopo_qem` | `(i32, i32, i32, i32, i32, i32, i32, f32, f32, f64, f64, f32, i32, i32) → i32` | `native/wasm/wasm_geometry_api.cpp:285` | PASS |
| `frame_wasm_isotropic_remesh` | `(i32, i32, i32, i32, f32, i32, f32, i32) → i32` | `native/wasm/wasm_geometry_api.cpp:319` | PASS |
| `frame_wasm_subdivide` | `(i32, i32, i32, i32, i32, i32, f32) → i32` | `native/wasm/wasm_geometry_api.cpp:333` | PASS |
| `frame_wasm_taubin_smooth` | `(i32, i32, i32, i32, i32, f32, f32, i32, f32) → i32` | `native/wasm/wasm_geometry_api.cpp:347` | PASS |
| `frame_wasm_plane_slice` | `(i32, i32, i32, i32, f32, f32, f32, f32, f32, f32, i32, i32, f32) → i32` | `native/wasm/wasm_geometry_api.cpp:360` | PASS |
| `frame_wasm_spline_patch_eval` | `(i32, i32, i32, i32, f32) → i32` | `native/wasm/wasm_geometry_api.cpp:375` | PASS |
| `frame_wasm_spline_patch_rmf_plan` | `(i32, i32, i32, i32, f32) → i32` | `native/wasm/wasm_geometry_api.cpp:405` | PASS |
| `frame_wasm_param_solid_from_spl1` | `(i32, i32, f64) → i32` | `native/wasm/wasm_geometry_api.cpp:435` | PASS |
| `frame_wasm_uv_project` | `(i32, i32, i32, i32, i32, f32, f32, f32) → i32` | `native/wasm/wasm_geometry_api.cpp:461` | PASS |
| `frame_wasm_procedural_plant` | `(i32, i32, f64, f64, f64, f64, f64) → i32` | `native/wasm/wasm_geometry_api.cpp:478` | PASS |
| `frame_wasm_plant_texture_png` | `(i32, i32, f64) → i32` | `native/wasm/wasm_geometry_api.cpp:500` | PASS |
| `frame_wasm_quad_patch_bvh` | `(i32, i32, i32, i32) → i32` | `native/wasm/wasm_geometry_api.cpp:516` | PASS |
| `frame_wasm_quad_patch_bvh_bytes` | `(i32) → i32` | `native/wasm/wasm_geometry_api.cpp:532` | PASS |
| `frame_wasm_quad_patch_bvh_free` | `(i32) → void` | `native/wasm/wasm_geometry_api.cpp:554` | PASS |
| `frame_wasm_quad_patch_topo` | `(i32, i32, i32, i32, i32, i32, f32) → i32` | `native/wasm/wasm_geometry_api.cpp:558` | PASS |
| `frame_wasm_io_convert` | `(i32, i32, i32, i32, f64) → i32` | `native/wasm/wasm_core_io_api.cpp:132` | PASS |
| `frame_wasm_io_import_flat` | `(i32, i32, i32, f64) → i32` | `native/wasm/wasm_core_io_api.cpp:161` | PASS |
| `frame_wasm_flat_scene_header` | `(i32) → i32` | `native/wasm/wasm_core_io_api.cpp:207` | PASS |
| `frame_wasm_flat_scene_mesh` | `(i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:212` | PASS |
| `frame_wasm_flat_scene_free` | `(i32) → void` | `native/wasm/wasm_core_io_api.cpp:218` | PASS |
| `frame_wasm_hash_to_share_url` | `(i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:222` | PASS |
| `frame_wasm_share_url_to_hash` | `(i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:251` | PASS |
| `frame_wasm_gzip_compress` | `(i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:416` | PASS |
| `frame_wasm_gzip_decompress` | `(i32, i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:426` | PASS |
| `frame_wasm_hash_prepare_predict` | `(i32, i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:437` | PASS |
| `frame_wasm_hash_restore_predict` | `(i32, i32, i32, i32, i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:447` | PASS |
| `frame_wasm_hash_decode_block` | `(i32, i32, i32, i32, i32, i32, i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:462` | PASS |
| `frame_wasm_hash_encode_block` | `(i32, i32, i32, i32) → i32` | `native/wasm/wasm_core_io_api.cpp:549` | PASS |
| `_initialize` | `() → void` | `Emscripten runtime` | PASS |
| `setThrew` | `(i32, i32) → void` | `Emscripten runtime` | PASS |
| `_emscripten_stack_restore` | `(i32) → void` | `Emscripten runtime` | PASS |
| `emscripten_stack_get_current` | `() → i32` | `Emscripten runtime` | PASS |

## HTML wrappers and companion module ownership

JavaScript expressions are dynamically typed; static analysis here proves symbol existence and positional argument count, not a universal JS type theorem. For the actual main `FrameWasmCore` IIFE, 24 additional execution checks use `node:vm`, an in-memory fetch of the exact committed WASM, real instances and decorated exports that record forwarded arguments. They compare browser outputs with the standard loader and verify explicit option ordering, transformed operands, selected-face parameters, UV modes, BVH release, I/O scale, HASH finite/max-index options and gzip limit recovery. The HASH worker call sites are inspected statically; its message transport and GPU consumers are not executed.

| Executed browser-wrapper check | Result |
| --- | --- |
| Boolean defaults | PASS |
| Boolean transformed operands and opcode/crease | PASS |
| QEM default options | PASS |
| QEM selected faces and all options | PASS |
| Subdivide smooth=false | PASS |
| Subdivide smooth=true | PASS |
| Plane Slice discard=false | PASS |
| Plane Slice discard=true | PASS |
| SplinePatch cad | PASS |
| SplinePatch organic | PASS |
| UV projection 0 | PASS |
| UV projection 1 | PASS |
| UV projection 2 | PASS |
| UV projection 3 | PASS |
| UV projection 4 | PASS |
| UV projection 5 | PASS |
| UV projection 6 | PASS |
| UV projection 7 | PASS |
| QuadPatch BVH/topology lifecycle | PASS |
| I/O converter format and unit scale | PASS |
| gzip compress/decompress and cap | PASS |
| HASH prediction/block codec type=3 | PASS |
| HASH prediction/block codec type=5 | PASS |
| Share URL encode/decode | PASS |

The 83 `frame_wasm_*` calls are grouped below by the 29 referenced symbols. All recorded occurrences are checked; repeated calls on the same line are counted separately.

| Core symbol | Calls | index.html lines | Result |
| --- | --- | --- | --- |
| `frame_wasm_abi_version` | 1 | 29743 | PASS |
| `frame_wasm_alloc` | 8 | 29637, 29677, 29688, 29700, 42667, 42714, 42730, 42758 | PASS |
| `frame_wasm_boolean` | 1 | 29750 | PASS |
| `frame_wasm_bytes_free` | 2 | 29644, 42668 | PASS |
| `frame_wasm_bytes_len` | 2 | 29643, 42668 | PASS |
| `frame_wasm_bytes_ptr` | 2 | 29643, 42668 | PASS |
| `frame_wasm_free` | 39 | 29674, 29685, 29697, 29706, 29751, 29759, 29765, 29771, 29777, 29787, 29797, 29803, 29809, 29815, 29821, 29823, 29824, 42725, 42740, 42763, 42769 | PASS |
| `frame_wasm_gzip_compress` | 1 | 29823 | PASS |
| `frame_wasm_gzip_decompress` | 1 | 29824 | PASS |
| `frame_wasm_hash_decode_block` | 2 | 29694, 42719 | PASS |
| `frame_wasm_hash_encode_block` | 2 | 29703, 42760 | PASS |
| `frame_wasm_hash_prepare_predict` | 2 | 29673, 42769 | PASS |
| `frame_wasm_hash_restore_predict` | 2 | 29682, 42734 | PASS |
| `frame_wasm_hash_to_share_url` | 1 | 29814 | PASS |
| `frame_wasm_io_convert` | 1 | 29808 | PASS |
| `frame_wasm_last_error_len` | 2 | 29634, 42666 | PASS |
| `frame_wasm_last_error_ptr` | 2 | 29634, 42666 | PASS |
| `frame_wasm_mesh_free` | 1 | 29667 | PASS |
| `frame_wasm_mesh_header` | 1 | 29666 | PASS |
| `frame_wasm_plane_slice` | 1 | 29770 | PASS |
| `frame_wasm_quad_patch_bvh` | 1 | 29783 | PASS |
| `frame_wasm_quad_patch_bvh_bytes` | 1 | 29785 | PASS |
| `frame_wasm_quad_patch_bvh_free` | 1 | 29790 | PASS |
| `frame_wasm_quad_patch_topo` | 1 | 29796 | PASS |
| `frame_wasm_retopo_qem` | 1 | 29758 | PASS |
| `frame_wasm_share_url_to_hash` | 1 | 29820 | PASS |
| `frame_wasm_spline_patch_eval` | 1 | 29776 | PASS |
| `frame_wasm_subdivide` | 1 | 29764 | PASS |
| `frame_wasm_uv_project` | 1 | 29802 | PASS |

The two core `_initialize()` calls also match. All 12 `WebAssembly.*(...)` construction/validation sites are assigned to their real binary owner:

| index.html line | Operation | Owner |
| --- | --- | --- |
| 23358 | validate | embedded affine/STL SIMD |
| 23358 | Instance | embedded affine/STL SIMD |
| 23358 | Module | embedded affine/STL SIMD |
| 27435 | instantiate | embedded frame-unite-wasm worker |
| 29719 | compileStreaming | wasm/frame-core.wasm main wrapper |
| 29721 | compile | wasm/frame-core.wasm main wrapper |
| 29722 | instantiate | wasm/frame-core.wasm main wrapper |
| 29835 | compile | embedded frame-unite-wasm compiler |
| 30688 | validate | embedded affine/STL SIMD import worker |
| 30689 | Instance | embedded affine/STL SIMD import worker |
| 30689 | Module | embedded affine/STL SIMD import worker |
| 42651 | Instance | wasm/frame-core.wasm HASH worker |

The affine/STL SIMD blob is 2,013 bytes and appears identically in two locations. The separate Unite blob is 272,441 bytes. Both validate as WASM; their symbols are checked against their own binary, never against `frame-core.wasm`. All **55 companion-module call sites** pass symbol/arity checks. Three-element spread arguments in Unite are interpreted according to its explicit coordinate/dimension protocol. This is not a GPU execution claim.

| Companion owner | Symbol | Calls | index.html lines | Result |
| --- | --- | --- | --- | --- |
| affine/STL SIMD | `affine` | 1 | 23362 | PASS |
| affine/STL SIMD | `stl` | 1 | 30697 | PASS |
| frame-unite-wasm | `_initialize` | 1 | 27436 | PASS |
| frame-unite-wasm | `accept_filter_tile` | 3 | 27493, 27526, 27536 | PASS |
| frame-unite-wasm | `begin_filter` | 2 | 27469, 27509 | PASS |
| frame-unite-wasm | `begin_surface` | 2 | 27134, 27392 | PASS |
| frame-unite-wasm | `begin_volume` | 1 | 27454 | PASS |
| frame-unite-wasm | `contour_slab` | 1 | 27314 | PASS |
| frame-unite-wasm | `contour_volume` | 1 | 27408 | PASS |
| frame-unite-wasm | `end_surface` | 3 | 27175, 27383, 27428 | PASS |
| frame-unite-wasm | `end_volume` | 1 | 27453 | PASS |
| frame-unite-wasm | `exact_perimeters` | 1 | 27324 | PASS |
| frame-unite-wasm | `faceted_perimeters` | 1 | 27405 | PASS |
| frame-unite-wasm | `filter_tile` | 1 | 27483 | PASS |
| frame-unite-wasm | `finish_filter` | 2 | 27499, 27540 | PASS |
| frame-unite-wasm | `finish_surface` | 1 | 27377 | PASS |
| frame-unite-wasm | `free` | 15 | 27147, 27316, 27325, 27372, 27383, 27406, 27416, 27463, 27497, 27527, 27537 | PASS |
| frame-unite-wasm | `malloc` | 1 | 27328 | PASS |
| frame-unite-wasm | `perimeter_counts` | 1 | 27377 | PASS |
| frame-unite-wasm | `prepare` | 1 | 27352 | PASS |
| frame-unite-wasm | `refine_contour` | 2 | 27145, 27414 | PASS |
| frame-unite-wasm | `resize_surface` | 2 | 27136, 27394 | PASS |
| frame-unite-wasm | `surface_counts` | 1 | 27377 | PASS |
| frame-unite-wasm | `surface_indices` | 3 | 27138, 27380, 27396 | PASS |
| frame-unite-wasm | `surface_vertices` | 3 | 27137, 27379, 27395 | PASS |
| frame-unite-wasm | `volume_bytes` | 2 | 27172, 27423 | PASS |
| frame-unite-wasm | `volume_slab` | 1 | 27462 | PASS |

## Qualification boundaries

- This tests the exact committed CPU WASM, ABI declarations and selected executed JS wrappers. Matching signatures do not prove that the binary was rebuilt from the current C++ implementation. Source fingerprints below make the tested identities explicit.
- No DX12, WebGPU rendering, viewport interaction, GPU RMF evaluation, full browser worker transport or Windows EXE behavior is qualified by this run.
- The geometry fixtures are intentionally compact. Stable memory for 100 identical operations is measured evidence for these cases, not a proof of leak freedom for arbitrary models, out-of-memory paths, longer sessions or every Plant/Hardware preset.
- The allocator observer is specific to the validated shipped wasm32 chunk layout; unsupported future layouts fail visibly and require an observer update or a proper public statistics API. Its numbers exclude JavaScript copies, process RSS and static/pre-initialize storage. It reports retained bytes and capacity after calls, not allocation peaks inside C++ kernels.
- Export success alone does not assert preservation of every authoring feature across lossy formats. SVG produces spline entities, and the suite does not fabricate triangulated SVG geometry.
- Fresh GUIDs can be correct for scene insertion while conflicting with byte-identical conversion requirements. Changing that contract or the GUID policy requires a separate product decision; this suite records the current behavior without weakening the requested check.

## Source identity

SHA-256 values were collected during the recorded run. The test-file hash identifies the exact suite used; this report was generated afterward from its structured measurements.

| Path | SHA-256 |
| --- | --- |
| `AGENTS.md` | `f4821394007ada89c5f0b6d381ae7bcf915a13ac79bfd5ed67856d3c66bd342e` |
| `native/AGENTS.md` | `58c5bf9e8ee5b2e9a20eadcdd732564e05394c8687dd9909809a2c2660f9ef9a` |
| `index.html` | `89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa` |
| `native/wasm/wasm_geometry_api.cpp` | `927b396e46870b122a75bc112c98418fff8bae150b2bc524a38de6731a73f659` |
| `native/wasm/wasm_core_io_api.cpp` | `1ac642b349243fc0094ef8b373f4edae74411f71bbe99233549a74e8f0081d48` |
| `native/wasm/frame_wasm_abi.hpp` | `8e0e10432ef45e41de462feae84f582fc15706452c590138dd61b8916e56879b` |
| `native/wasm/frame_wasm_loader.mjs` | `96760e46141298b67457d1eb44c4e6ad8890dde45b24827b7024b3aa2ccdc1d3` |
| `native/wasm/CMakeLists.txt` | `2441935c4e735d949043917c7d9cacb72c9aabb53df324274b3b9858bb8bb92b` |
| `native/src/scene/scene_store.cpp` | `12f1ef196a5f50192a9b3d1c837e95ec8e9c005ff7f95ab4affdf11b79857c27` |
| `native/src/io/extra_io.cpp` | `691aaf2afce9ceabb85b6d0370792cdacf4b816b7266b4e79cb04b50494920fb` |
| `wasm/frame-core.wasm` | `37b09c0b732863e696327994f594224a69b7c1f5d517ebd168a737add7da5d91` |
| `tests/pro-w4b-wasm-api-matrix.mjs` | `3a36ac1f587df93e3e4a2d4c10c34e2c6a31398f5d313e3b185679dc6ae2de6f` |

Additional validation: `node --check tests/pro-w4b-wasm-api-matrix.mjs` passed. The full command completed with exit code 1 for the ten findings listed above; no case timed out and no worker/allocator fatal error occurred. `git diff --check` is used before commit. No production fix or unrelated file is included.
