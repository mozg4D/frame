# pro/fix-io — portable I/O repair and verification

Date: 2026-12-05. Base: `origin/main` at `258bdf796db74f36435e2bad33ae18a847b524d0`.

## Result and scope

**All 306 W3A checks attributable to the permitted external-format parsers/exporters pass.** This includes the external-format negative/boundary tests, format round-trips, DXF/glTF contracts, gzip negatives, and all external-format corpus files. Compared with the same baseline build, this removes **121 unsuccessful cases, 12 parser crashes and 8 escaped allocation failures**. No assertion was edited, disabled or converted to XFAIL.

**W4B passes 230/230 ABI checks, 98/98 repeatability checks and 99/99 edge checks** on a newly compiled standalone WASM module. `frame_core_tests` passes all 24 CPU suites, 1,978,455 assertions, zero failures.

The original, unfiltered W3A/W4A suites are **not completely green**. Remaining HASH/caller defects are in files explicitly excluded from this branch. W3A also assumes successful HTML export with a missing referenced PNG; the self-contained exporter now correctly rejects that dependency failure. The exact raw totals and every remaining W3A case are recorded below rather than hidden by the scope classification.

Only nine permitted production files and this report are changed. Imported Wave 3–4 test sources, temporary probes, build files, binaries and fixtures remain outside the repository. In particular, `hash_codec.cpp`, `scene_store.*`, `frame_ai_tools.cpp`, `index.html`, existing tests and the committed `wasm/frame-core.wasm` are unchanged.

## Sources read

`AGENTS.md` and `native/AGENTS.md`, followed by these exact remote revisions:

| Wave | Revision | Report and test |
|---|---|---|
| W3A | `97cc6ca03c61f4ff9949f37db62f581115457cb1` | `work/pro-w3a-io-matrix.md`; `native/tests/pro/test_io_roundtrip_matrix.cpp` |
| W4A | `1f7009a4c39bc2a96815bab0d29fa69ca7bbd064` | `work/pro-w4a-html-player-share.md`; `tests/pro-w4a-html-player-share.mjs` |
| W4B | `184c13dcb4c81cfb61ecf0770dd77af75a7ddf35` | `work/pro-w4b-wasm-api-matrix.md`; `tests/pro-w4b-wasm-api-matrix.mjs` |

The requested `git fetch --all` and `git checkout -B pro/fix-io origin/main` were performed before implementation. Baseline native sources were copied before edits, so baseline and changed binaries use the same compiler, dependencies and actual repository fixture paths.

## Repairs

### Bounded parsing and publication

- **STL:** validate binary facet counts against available bytes; reject truncated ASCII facets, invalid/nonfinite coordinates and invalid scale. Validate generated metrics before replacement. File reads check `tellg`, addressable container size and exact read length.
- **OBJ/MTL:** validate every nonempty positive/relative vertex, UV and normal index, including 64-bit values before narrowing on WASM32. Preserve legitimate omitted normal fields (`v//`, `v/vt/`) and Rhino backslash-newline continuations. Reject a dangling continuation. Preserve complete polygons rather than silently dropping invalid corners. Embedded images are written as MTL companions; unresolved path-only images retain their URI and binding instead of blocking otherwise valid export. This repairs `polygonfaces.obj`, `wallhole.obj` and the embedded-image round-trip.
- **GLB/glTF:** validate required JSON fields, integer types/counts, raw UTF-8/escaped Unicode, duplicate keys, finite values, GLB lengths/chunk order, buffer/view ranges, strides/alignment, accessor sizes, sparse indices/values and triangle/material/texture references. Legal missing-bufferView accessors remain zero initialized. Node graph validation is iterative and rejects cycles. The file importer now shares this parser, resolves multiple external/data-URI buffers and image companions, and rebases views safely. Export retains embedded images, material texture bindings and alpha/normal/AO settings. `importGltfJsonFile` moved from `extra_io.cpp` to `gltf_io.cpp` without changing its public declaration.
- **PLY:** bound header metadata, element counts and list sizes by the actual body before allocation. Consume legal unknown properties/elements. Validate finite scalars, complete records, list indices and polygon sizes in ASCII and both binary byte orders.
- **VTK:** validate POINTS, POLYGONS, TRIANGLE_STRIPS and VTK 5.1 OFFSETS/CONNECTIVITY sizes, monotonic offsets and indices in ASCII/binary input. Preserve Float64 export precision, including `opal_mound_fault.vtk`.
- **3MF:** validate ZIP directory/local headers, ranges, nonoverlapping member extents, descriptors, decoded sizes and CRC. Support bounded ZIP64 end records and per-member 64-bit extras used by both `WagonWithWheels.3mf` and `pyramids.3mf`; malformed huge claims are rejected before allocation. Check model references, component cycles and transforms. Preserve basematerial/colorgroup face colours and alpha during round-trip.
- **STEP:** validate the Part-21 envelope, nesting, references, finite points, signed/unsigned tessellation indices, count/list agreement and quantization arithmetic. Reject unsupported mapped assemblies explicitly. Read failures and allocation/length failures return false. Stage all parts before replacing or merging the scene.
- **SVG:** validate the document envelope, numerical attributes, transforms and path commands. Export the inverse XZ mapping with sufficient precision and preserve contour placement.
- **DXF:** validate complete group-code/value pairs, section/EOF structure, numeric fields, BLOCK/INSERT recursion and POLYFACE references. Honour physical `$INSUNITS` and the Frame Z-up-to-Y-up convention. Decode SPLINE degree, knots and weights; retain cubic shape through export/import. Correct HATCH ellipse axis, eccentricity and direction, and validate angular ranges before segment-count conversion. Flat import bounds now include both mesh and spline geometry.
- **gzip:** reject reserved flags, incorrect FHCRC/CRC/ISIZE, malformed deflate and trailing data. Do not reserve memory from an untrusted ISIZE claim. Enforce the caller's decoded-size limit while growing output and check all bit/match ranges.

GLB, OBJ, STEP and extended-format imports stage authoring and new mesh buffers, with an explicit existing-mesh index base for merges. Existing polygon buffers are not copied. STL validates its complete generated mesh before replacing the scene. Invalid input does not clear or partially append the open document. Native allocation/length exceptions are translated to false with diagnostics; exception handling is conditional on `__cpp_exceptions`, so `-fno-exceptions` remains supported.

An additional finite-coordinate reproduction used a triangle with 1e23 mm edges: source values were finite, but Float32 normal/bounding-sphere calculations overflowed. The shared `finiteImportMeshMetrics` and staged scene-metric checks now reject nonfinite derived normals/bounds/radii before publication. This is a representability check, not an arbitrary scene or polygon quota.

### Reproducible WASM import

`ScopedImportIdentity` hashes the source format and bytes once and derives distinct GUIDs from a per-import ordinal. A scoped thread-local context covers imported entities, materials and texture assets; it restores any outer context and retains no source data. The WASM conversion/flat-import entry points enable it for external formats. Existing HASH identities remain authored identities, and ordinary native editor imports keep fresh IDs.

The ABI also checks directly supplied memory ranges, multiplication, alignment, finite positions/transforms, I/O import/conversion scales and mesh indices before copying. Unite descriptors, selected-face arrays and SPL1 payloads receive the same checks. Existing empty-input diagnostics and ABI signatures are preserved. These changes avoid WASM traps on caller-controlled out-of-heap inputs.

### Native HTML Player

The exporter packages the pristine application scripts/styles and native HASH, the WASM runtime, no-plugin catalogues, referenced material/environment images, stock assets and declared application-relative resources. It removes the original unembedded icon/manifest head links. Resource paths are canonicalized consistently in native metadata and the browser bootstrap, including apostrophes, Unicode and equivalent URL spellings. Embedded image bytes take precedence over a stale external path.

Manifest/title strings escape quotes, backslashes, controls and markup delimiters. Missing source or resources return false with empty output and a diagnostic; the geometry-only Canvas fallback and hardcoded Windows source path are removed. Linked external instances and unavailable used/declared plugin dependencies fail explicitly rather than producing a misleading incomplete package.

A compatible overload accepts the saved `ViewportCamera*`; the existing four-argument overload remains available. The supplied 27-value native Perspective camera is passed to the HASH writer unchanged. Available scene Camera environment fields and image bytes are retained. The exporter cannot recover a global camera, independent unit or viewport state that an excluded importer/caller already discarded; those remaining W4A failures are listed below.

## Verification environment and method

Linux x86_64; GCC 14.2.0; CMake 4.5.1; Node v24.22.3; meshoptimizer v1.3 (`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`); Emscripten 7.0.3. Native CPU objects use C++23, `-O0 -g0 -ffp-contract=off`. Unchanged core/test objects from the baseline build were reused, every modified I/O translation unit was rebuilt, and the static library plus both test/bridge executables were relinked. The added header APIs do not change existing object layouts; the old HTML symbol is preserved.

The actual standalone `frame_core_io_wasm` target was compiled with the repository's `-fno-exceptions -fno-rtti`, SIMD/LTO settings and `FRAME_WASM_OPT_LEVEL=Os`. A temporary source mirror only relocates the meshoptimizer checkout; production sources are links to the current worktree. No Win32/DX12/UI dependency was added to `native/src/io/`. The rebuilt module was copied into a temporary verification root for W4B, never into the tracked WASM directory.

Heavy W3A baseline and changed runs were executed sequentially without concurrent compilers or test workloads. An earlier concurrent run killed the 10k HASH child with SIGKILL; it is not substituted for the final serial evidence below. The unmodified harness retains its 5 s negative watchdog, 512 MiB address-space budget/128 MiB RSS gate for negative tests, 90 s corpus watchdog and 3 GiB positive address-space budget. It discovered 160 real fixtures, ran 159 and skipped one over its existing 30,000,000-byte limit. No new skip/allowlist was introduced.

### Before / after

“Unsuccessful” includes assertion failures, exceptions, crashes and watchdog failures; crash counts are not added a second time.

| Gate | Before | After |
|---|---:|---:|
| `frame_core_tests` | 24 suites; 1,978,455 assertions; 0 failures | 24 suites; 1,978,455 assertions; 0 failures |
| W3A permitted external I/O | 185/306 PASS; 121 unsuccessful | 306/306 PASS; 0 unsuccessful |
| Crashes in that external I/O scope | 12 | 0 |
| Escaped allocation failures in that scope | 8 | 0 |
| W3A **full unchanged suite** | 277/423 PASS; 146 unsuccessful; 13 crashes | 389/423 PASS; 34 unsuccessful; 1 crash |
| W4B ABI | 230/230 | 230/230 |
| W4B repeatability | 88/98 | 98/98 |
| W4B edge/recovery | 99/99 | 99/99 |
| W4A native HTML assertions | 81/132 PASS; 51 FAIL | 99/132 PASS; 33 FAIL |
| W4A whole HTML subset (Web + Native) | 253/304 PASS; 51 FAIL | 271/304 PASS; 33 FAIL |
| W4A matrix including Share | 364/465 PASS; 101 FAIL | 382/465 PASS; 83 FAIL |
| W4A missing-template section, including scanner control | 1/2 PASS | 2/2 PASS |

W3A serial elapsed time: baseline **181.309 s**, changed **177.336 s**. W4B used its unchanged defaults: 100 iterations, 10 warmups and two independent module instances, including its memory/recovery assertions.

The external-I/O classification includes negative/boundary/contract cases except HASH/Share, round-trips except HASH transports/HTML, and corpus files except `.hash`. It is only a report classification of the full unfiltered run; it does not change harness verdicts.

| Format | Before PASS | Before unsuccessful | Before crashes | After PASS | After unsuccessful | After crashes |
|---|---:|---:|---:|---:|---:|---:|
| STL | 16/19 | 3 | 0 | 19/19 | 0 | 0 |
| OBJ | 19/32 | 13 | 0 | 32/32 | 0 | 0 |
| GLB | 11/36 | 25 | 5 | 36/36 | 0 | 0 |
| GLTF | 11/26 | 15 | 5 | 26/26 | 0 | 0 |
| PLY | 25/37 | 12 | 0 | 37/37 | 0 | 0 |
| VTK | 16/24 | 8 | 0 | 24/24 | 0 | 0 |
| 3MF | 22/29 | 7 | 0 | 29/29 | 0 | 0 |
| STEP | 25/30 | 5 | 2 | 30/30 | 0 | 0 |
| DXF | 28/42 | 14 | 0 | 42/42 | 0 | 0 |
| SVG | 4/23 | 19 | 0 | 23/23 | 0 | 0 |
| GZIP | 8/8 | 0 | 0 | 8/8 | 0 | 0 |

### Additional focused probes (all in `/tmp/frame-fix-io`)

- 12 glTF sparse-accessor, Unicode/surrogate, fractional-count, overflow and atomic-rejection checks: PASS.
- 52 direct native HTML assertions and 37 bootstrap assertions: PASS. They verify the supplied camera, available environment settings, hostile title, exact binary resources, five equivalent apostrophe/Unicode path forms under `file://` and HTTPS, and explicit missing-template/asset/WASM rejection. They do not claim to repair the excluded caller's lost camera or HASH navigation boolean type.
- 25 direct WASM checks: PASS, zero traps. These cover end-of-heap/alignment/count-overflow inputs, nonfinite scales/transforms, OBJ indices above 2^32, and the four real ZIP64/Rhino OBJ compatibility files.
- Two valid ZIP64 archives, seven deliberately damaged ZIP64 records and malformed POLYFACE: PASS with diagnostics and preserved sentinel on rejection.
- HATCH ellipse orientation/ratio/direction, finite angular overflow rejection and positive PLY merge: PASS.
- 36 unit/huge-finite controls across all mesh formats plus SVG/DXF splines, including replace/merge and preservation: PASS.
- STL/OBJ/STEP loading a sparse 8 GiB + 1 byte file under a 512 MiB process address-space limit: 3/3 return false with diagnostic, no escaped exception. The sparse file is removed by the probe.
- gzip interoperability probes include empty/random/repetitive payloads and Python gzip levels 0/1/6/9, plus reserved flags/FHCRC/trailing data: PASS.

## Remaining failures and explicit boundaries

### W3A

The rich W3A HTML fixture assigns a material to the path `textures/внешняя.png` but never creates that file. Returning a successful self-contained Player in that condition would reintroduce W4A-02. All 11 original HTML cases therefore return false. In a separate temporary application root, the unchanged HTML cases were repeated with a real PNG companion supplied: **9/11 PASS**. Only face-mask tag count and light-helper visibility fail there, both in the unchanged HASH serialization path. No production fixture was added or test assertion changed to obtain this result.

The remaining non-HTML failures belong to `hash_codec.cpp`/scene authoring: malformed HASH payload/index/parent checks; face-mask tags and light-helper visibility; zero-triangle owner kind; plant material/asset accumulation; cell-tag identity; animation without global parameters; and existing large-HASH authoring/transform fidelity. These files are outside the allowed edit list. Raw final failures:

| Case | Verdict | Diagnostic |
|---|---|---|
| `roundtrip/uncompressed/face_masks` | FAIL | material tag count |
| `roundtrip/uncompressed/camera_light` | FAIL | light helper visibility lost |
| `roundtrip/compressed/face_masks` | FAIL | material tag count |
| `roundtrip/compressed/camera_light` | FAIL | light helper visibility lost |
| `roundtrip/share/face_masks` | FAIL | material tag count |
| `roundtrip/share/camera_light` | FAIL | light helper visibility lost |
| `roundtrip/html/identity_hierarchy` | FAIL | HTML Player export |
| `roundtrip/html/float64_affine_pivots` | FAIL | HTML Player export |
| `roundtrip/html/geometry_bbox_volume` | FAIL | HTML Player export |
| `roundtrip/html/crease_uv_projection` | FAIL | HTML Player export |
| `roundtrip/html/materials_textures` | FAIL | HTML Player export |
| `roundtrip/html/face_masks` | FAIL | HTML Player export |
| `roundtrip/html/spline_cells` | FAIL | HTML Player export |
| `roundtrip/html/camera_light` | FAIL | HTML Player export |
| `roundtrip/html/animation` | FAIL | HTML Player export |
| `roundtrip/html/tags` | FAIL | HTML Player export |
| `roundtrip/html/unknown_records` | FAIL | HTML Player export |
| `roundtrip/hash/zero_triangle_mesh_owner` | FAIL | zero triangle polygon owner changes kind to Group |
| `contract/hash/spline_patch_cell_material_tag_identity` | FAIL | cell material tag UID: expected=727c6abe89e02a64e54909fd8dad42a1, actual=00000000000000000000000000000000 |
| `roundtrip/hash/plant_material_asset_stability` | FAIL | initial materials=2 assets=2 textureBytes=131474; cycle=1 exportedBytes=132758 savedMaterials=2 savedAssets=2 loadedMaterials=4 loadedAssets=4 textureBytes=262948; cycle=2 exportedBytes=264713 savedMaterials=4 savedAssets=4 loadedMaterials=6 loadedAssets=6 textureBytes=394422; cycle=3 exportedBytes=396667 savedMaterials=6 savedAssets=6 loadedMaterials=8 loadedAssets=8 textureBytes=525896; HASH pla |
| `contract/hash/animation_without_global_parameters` | FAIL | initial keyframed local frame[12]: expected=0.025000000000000001, actual=0, tolerance=2e-12 |
| `negative/hash/misaligned-position-payload` | FAIL | accepted malformed input; source=native/src/io/hash_codec.cpp:567-873,1243-2659; inputBytes=243 |
| `negative/hash/index-out-of-range` | CRASH / signal 11 | Child terminated by signal 11 |
| `negative/hash/nan-uncompressed-position` | FAIL | accepted malformed input; source=native/src/io/hash_codec.cpp:567-873,1243-2659; inputBytes=242 |
| `negative/hash/inf-uncompressed-position` | FAIL | accepted malformed input; source=native/src/io/hash_codec.cpp:567-873,1243-2659; inputBytes=242 |
| `negative/hash/self-parent-cycle` | FAIL | accepted malformed input; source=native/src/io/hash_codec.cpp:567-873,1243-2659; inputBytes=284 |
| `negative/hash/two-node-parent-cycle` | FAIL | accepted malformed input; source=native/src/io/hash_codec.cpp:567-873,1243-2659; inputBytes=369 |
| `negative/hash/nan-affine-matrix` | FAIL | accepted malformed input; source=native/src/io/hash_codec.cpp:567-873,1243-2659; inputBytes=364 |
| `corpus/tests/scenes/atomic-mega.hash` | FAIL | HASH scene contract: Multiwall: local matrix[1]; Multiwall: local matrix[2]; Multiwall: local matrix[4]; Multiwall: local matrix[6]; Multiwall: local matrix[8]; Multiwall: local matrix[9]; Multiwall: evaluated world matrix[1]; Multiwall: evaluated world matrix[2]; Multiwall: evaluated world matrix[4]; Multiwall: evaluated world matrix[6]; Multiwall: evaluated world matrix[8]; Multiwall: evaluated  |
| `corpus/tests/scenes/engineering-zoo-1000.hash` | FAIL | HASH scene contract: authored material count; texture asset count |
| `corpus/tests/scenes/engineering-zoo-10k.hash` | FAIL | HASH scene contract: authored material count; texture asset count |
| `corpus/tests/scenes/forest-100m.hash` | FAIL | HASH scene contract: authored material count; texture asset count |
| `corpus/tests/scenes/stress-zoo-1000.hash` | FAIL | HASH scene contract: authored material count; texture asset count |
| `corpus/tests/scenes/stress-zoo-10k.hash` | FAIL | HASH scene contract: authored material count; texture asset count |

### W4A

The 18 native HTML assertions fixed here are eight zero-external-resource checks, eight plugin-catalogue checks and two required-resource-byte checks. The missing-template fallback assertion is also fixed. The remaining 33 native assertions are:

| Count | Failure | Excluded owning path |
|---:|---|---|
| 8 | Requested export name replaced with literal `Frame Scene` | `frame_ai_tools.cpp` caller |
| 8 | Saved global viewport camera already discarded / not supplied | `hash_codec.cpp`, `frame_ai_tools.cpp` caller |
| 8 | Four viewport shading values already discarded | same HASH/caller path |
| 8 | Independent display/rescale units collapsed | `hash_codec.cpp` |
| 1 | Environment `off` default and navigation boolean/string mismatch | `scene_store.hpp`, `hash_codec.cpp` |

The additional 50 Share assertions in the matrix remain outside this branch. Web routing/base64 rules and packed Share limits were not claimed as repaired. Gzip now has a **1 MiB optional-header budget**; W4A's artificial 16 MiB FCOMMENT padding fixtures exceed that parser policy, so their rejection is not evidence that the excluded Share packed-size bug is fixed. Full W4A invalid/limits/browser/GPU qualification was not claimed; the requested native `extra_io` matrix/fallback paths were run.

Documented defensive metadata limits include a 1 MiB PLY header, 64 MiB glTF JSON/implicit-accessor bound, finite bounded parser nesting/indirection and the gzip header limit. Real payload geometry remains input-proportional; no arbitrary polygon-count cap was introduced. Tests establish the listed regressions and resource boundaries, not exhaustive fuzz coverage or Windows/GPU rendering behavior.

## Reproduction

All report/test extraction and builds were outside the worktree. From the repository root, an equivalent clean CPU reproduction is:

```bash
IO_VERIFY=/tmp/frame-fix-io
mkdir -p "$IO_VERIFY"
git show origin/pro/w3a:native/tests/pro/test_io_roundtrip_matrix.cpp > "$IO_VERIFY/test_io_roundtrip_matrix.cpp"
git show origin/pro/w4a:tests/pro-w4a-html-player-share.mjs > "$IO_VERIFY/pro-w4a-html-player-share.mjs"
git show origin/pro/w4b:tests/pro-w4b-wasm-api-matrix.mjs > "$IO_VERIFY/pro-w4b-wasm-api-matrix.mjs"

cmake -S native -B "$IO_VERIFY/build-clean" -DFRAME_CPU_TESTS_ONLY=ON \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG='-O0 -g0' \
  -DFRAME_MESHOPT_DIR="$IO_VERIFY/meshoptimizer"
cmake --build "$IO_VERIFY/build-clean" --target frame_core_tests frame_core_bridge -j 1

g++ -std=c++23 -O0 -g0 -ffp-contract=off -pthread -I native/src \
  "$IO_VERIFY/test_io_roundtrip_matrix.cpp" \
  "$IO_VERIFY/build-clean/tests/libframe_test_core.a" \
  "$IO_VERIFY/build-clean/tests/meshoptimizer/libmeshoptimizer.a" \
  -o "$IO_VERIFY/build-clean/test_io_roundtrip_matrix"
"$IO_VERIFY/build-clean/frame_core_tests" --repo-root="$PWD"
"$IO_VERIFY/build-clean/test_io_roundtrip_matrix" --repo-root="$PWD" \
  --json="$IO_VERIFY/w3a-after.json"
```

The Node wave tests resolve their root and helpers relative to `tests/`. Their unchanged copies ran in `/tmp/frame-fix-io/verification/tests`, alongside links to the repository's existing helpers and assets. `verification/wasm` is a real temporary directory containing the rebuilt module, not a symlink into the tracked WASM directory:

```bash
node /tmp/frame-fix-io/verification/tests/pro-w4a-html-player-share.mjs \
  --section=matrix --bridge=/tmp/frame-fix-io/build/frame_core_bridge \
  --report=/tmp/frame-fix-io/w4a-after.json
node /tmp/frame-fix-io/verification/tests/pro-w4a-html-player-share.mjs \
  --section=fallback --bridge=/tmp/frame-fix-io/build/frame_core_bridge \
  --report=/tmp/frame-fix-io/w4a-fallback-after.json
node /tmp/frame-fix-io/verification/tests/pro-w4b-wasm-api-matrix.mjs \
  --json=/tmp/frame-fix-io/w4b-after.json
```

Actual standalone build target: `frame_core_io_wasm`, configured from `/tmp/frame-fix-io/wasm-source/native/wasm` with the Emscripten toolchain and `-DFRAME_WASM_OPT_LEVEL=Os`. Its final artifact is `/tmp/frame-fix-io/build-wasm/frame_core_io_wasm.wasm`, SHA-256 **`4e5acde1312516e9a0cf9b10b2d4f9f3443a3c7869b91b60ef50363f9e29bf96`**. The tracked browser WASM binary was intentionally not updated because it is outside the permitted paths; deployment must rebuild it from these sources in the owning branch.

### Evidence identity

Unchanged extracted test sources:

| File | SHA-256 |
|---|---|
| `test_io_roundtrip_matrix.cpp` | `404a37415662cc4dd0006fe12fd0bb79bf6b6bf9cd0e64f1b73554d1f97b511a` |
| `pro-w4a-html-player-share.mjs` | `ffd340435b4e49d55ad03a06c84c14663d30c95a62fe7ea110d1e3d9fd70a87c` |
| `pro-w4b-wasm-api-matrix.mjs` | `3a36ac1f587df93e3e4a2d4c10c34e2c6a31398f5d313e3b185679dc6ae2de6f` |

Verified production source digests (the report itself is excluded):

| File | SHA-256 |
|---|---|
| `native/src/io/mesh_io.hpp` | `a51ca7fcb5a6dd17ac82e8e56dedebc8a6e05b30a7ea901524c7d7cb4c9a5888` |
| `native/src/io/mesh_io.cpp` | `723a11c4ac0d082330b1a456207935f505991f4656e19d4c6c701449588ab1cc` |
| `native/src/io/gltf_io.cpp` | `3153aa359564cb2f6b81dd6c951f92cd256e184c2a0746257f1012b9e5a3fb64` |
| `native/src/io/step_io.cpp` | `fb88e66960c90c31e3324e4c45e068a9fee5702fc5d23f2cc38d14652c533c85` |
| `native/src/io/extra_io.hpp` | `90bf8d3c345c6e873641ba7c6a2617ab611d14a63d244486df15ea91e384cccb` |
| `native/src/io/extra_io.cpp` | `71530f363ec6ebac98a38853380299f9ec8ba1531a6182250775101b17363f3c` |
| `native/src/io/gzip_codec.cpp` | `6521ccc7d58fa270b70c1bb4af00f572d61b4cbe39ff633be5bb2d053d90f52b` |
| `native/wasm/wasm_geometry_api.cpp` | `c71240a497d390d3d534568914827602145755f5724dd9bec30086a77c2a58b9` |
| `native/wasm/wasm_core_io_api.cpp` | `c49b6dce6c635c5d3fe64842b0737112307741ee6378440addb58168099b2a5e` |

`git diff --check` passes. The committed file set is restricted to the permitted source files above and `work/pro-fix-io.md`.
