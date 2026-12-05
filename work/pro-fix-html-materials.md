# HTML core and materials corrections

## Result and boundaries

This branch is based on **258bdf796db74f36435e2bad33ae18a847b524d0**, the fetched origin/main containing Astra's WebGPU fixes. It changes only the eight paths authorized for this task. The original W3C and W4D audit programs were extracted into /tmp and are not changed or committed.

All fourteen confirmed W3C defect families are corrected. The existing background-cache, overlay, render-route and resource-lifetime checks already passing on Astra's base remain acceptance requirements. The material changes correct the normal generator, including the small-image memory-safety defect, and the rendering discrepancies implementable in the authorized material/shader files.

**The full original W4D suite still reports failures.** Its final raw result is 535 PASS / 26 FAIL / 3 BLOCKED. Seven failures are obsolete source adapters that cannot parse the corrected implementations; nineteen are actual defects whose owning production files are outside the authorized edit set. These are enumerated below rather than represented as fixed.

Final frozen-source gates are **101/101 W3C, 85/85 shader-layout mutations, 4/4 web-sync and 136/136 JS CPU with sourceStable: true**. Release identities and evidence limits follow below.

## Baseline and audit provenance

AGENTS.md and native/AGENTS.md were read, as were both requested audit reports and test programs. The task's explicit branch and file boundaries take precedence over general repository instructions to update other documentation or push main. native/WEB_SYNC.md was read; synchronization details are recorded here because that file is outside the permitted paths.

The initial normal fetch encountered an unresolved pack delta. A retry with fetch.negotiationAlgorithm=noop fetched the remote successfully, after which the branch was reset to origin/main. No production edit preceded the initial audit executions. Complete baseline results were also reproduced from an independent git archive of 258bdf7 with the real portable bridge built on Linux.

| Original audit | Pristine Astra base | Corrected tree |
| --- | ---: | ---: |
| W3C HTML core | 82 PASS / 19 FAIL / 101 | 101 PASS / 0 FAIL / 101 |
| W4D complete | 521 PASS / 40 FAIL / 3 BLOCKED / 564 | 535 PASS / 26 FAIL / 3 BLOCKED / 564 |
| W4D presets / texture inventory | 489 PASS / 10 FAIL | 495 PASS / 4 adapter failures |
| W4D shaders | 12 PASS / 13 FAIL | 20 PASS / 3 adapter failures / 2 excluded-file defects |
| W4D executed bridge | 18 PASS / 17 FAIL / 3 BLOCKED | 18 PASS / 17 FAIL / 3 BLOCKED |
| W4D source / fixture verification | 2 PASS | 2 PASS |

The nineteen baseline W3C failures comprise eighteen behavioral witnesses across fourteen issue IDs and one extraction-anchor failure. Astra had added API members before the audit's expected object-initializer anchor. Restoring the initializer's original member order retains all Astra members and behavior; it does not change the test.

Audit branch identities:

- origin/pro/w3c: 0118dc0e7b9fe00cb20a2dfb9cefa866dac201d9.
- origin/pro/w4d: c105bf73c4b22c23d196ac2bf8fa85774e30338a.

| Unmodified temporary program | Bytes | SHA-256 |
| --- | ---: | --- |
| pro-w3c-html-core-contracts.mjs | 105040 | 6ad4a2228d318a782a9dd08f11b670b13c6e1053a83113916074a212d34a9281 |
| pro-w4d-materials-lighting-parity.mjs | 96325 | 48db4d60080bbd0eb84d500a05f5b4d0b5fd91c9f4fb54d235a642071bf568de |

## HTML corrections

| Audit IDs | Resulting behavior |
| --- | --- |
| W3C-N1, N2, N3 | Arabic-Indic and Persian digits are normalized; optional leading equals is removed before scalar decimal-comma normalization; the 4096-character raw-input limit applies before preprocessing. |
| W3C-N4, N6 | Numeric bounds and stepping operate in canonical units. Conversion and arithmetic are checked for finite results before publication. FrameParameters rejects invalid numeric values independently of optional field options. A valid 0.01 mm module remains 0.01 mm when displayed in metres. |
| W3C-N5 | Blur, hidden-document and lost-capture termination cancel and restore a scrub instead of committing it. Event ownership follows the input's document/window. |
| W3C-A1 | Quantized identity motion does not freeze a pivot, add history or clear Redo. Returning to the original transform restores a provisional pivot. |
| W3C-A2 | Scaled polar iteration and residual validation recover a unit gizmo basis for finite high-anisotropy matrices while retaining the authored affine transform/shear. |
| W3C-H1 | Preparing a polygon transform preserves both Redo branches. They are invalidated only after an accepted, effective edit. Cancellation and return-to-start dispose the provisional geometry record. |
| W3C-H2 | Redo and object-copy GPU readbacks reserve their RAM before the first await. Rejection, cancellation and renderer/history-epoch changes release ownership once and cannot debit a newer session. |
| W3C-H3 | Retained before/after affine snapshots, geometry frameBefore/frameAfter, morph/appearance metadata and Redo wrapper frames contribute to RAM admission. Charges survive temporary Undo/Redo stack removal and are released idempotently. |
| W3C-G1, G2 | Explicit axis-scale handles take capture priority over spline controls. The single-hard-control decision uses logical selection cardinality, including selections spanning spline owners, instead of a near-zero bounding box. |
| W3C-G3 | Automatic weld is gated on accepted, effective Move operations for splines and polygon edits. Rotate/Scale cannot silently weld an independent vertex. |

History keeps the existing 256 MiB overall RAM limit, 64 MiB UI-history limit and 100 metadata-action limit. Metadata accounting includes typed payloads plus conservative container/string storage; it is an admission estimate, not a browser heap profiler. Oversized geometry remains GPU-owned. An individually oversized metadata action is not retained beyond the history budget, while the accepted edit itself remains applied. A Redo operation rejected during preliminary admission retains its original action and discards only its provisional snapshot.

The final ownership checks additionally exercise failed readback, concurrent admission, old-session completion, retained metadata while popped, geometry/Redo frame accounting, old-epoch release and an oversized metadata action. An independent cross-owner selection witness covers two nearly coincident selected vertices in separate spline objects.

Copy archive admission/readback is prepared at the Undo operation boundary before document mutation. The existing undoObjectCopy function remains live and byte-identical (1691 bytes, SHA-256 aa4492f6d2de8ef45902a35febf03b00b2c4d7397bba84f272170b5da00bbdeb); it reuses the prepared archive for normal removal/restoration. When admission fails, preparation returns synchronously and the existing held-GPU branch takes ownership without an intervening await. The original texture-drag source contract remains unchanged.

## Normal maps and material integration

All 32 FrameNormalMaps recipe records remain unchanged and continue to match the Web records. Native now implements their actual processing stages:

- First matching tex-digits path segment, including the correct fallback for unknown or overlong first matches and custom-tex names.
- Bounded 128 by 128 alpha-aware range analysis; premultiplied-alpha resampling excludes transparent hidden RGB from visible quantiles.
- Minimum normalized range 0.02 and the shared bilateral denoise default 0.85.
- Half-float intermediate rounding corresponding to rgba16float textures.
- Morphological closing for MorphBevel, wrapped distance propagation and feature-radius bevels for the feature modes.
- Mip-gradient differences at levels 0/1/3/5 and feature microdetail, rather than a normalized sum of absolute Scharr gradients.
- OpenGL positive-Y output, including an explicit positive-Y binding for generated maps after an authored DirectX map is removed.
- Custom-image default strength 3 and a derived-normal cache key that includes the path-selected recipe.

All wrapped coordinates use a signed 64-bit double remainder. Input dimensions, actual pixel storage and strength finiteness are validated before allocation/indexing. Very large finite strength is normalized in double precision. This removes the old radius-four, dimension-two/three out-of-range access instead of retaining the unsafe blur implementation.

The CPU implementation was extracted directly from the production source and executed under ASan and UBSan: 63,970 assertions passed, including 256 tiny-image cases across all four modes, all 32 presets and sixteen additional odd/anisotropic shapes. LeakSanitizer alone was disabled because this execution environment uses ptrace.

An independent vectorized model of the Web pass equations compared 65 cases against the executed C++ generator: all passed, with a maximum one-step difference in an 8-bit channel. Cases include all presets on alpha-bearing noise and decoded library images plus custom defaults. The reference explicitly models Canvas analysis using bilinear premultiplied RGBA sampling; it does not establish browser/WIC decoder or GPU pixel identity.

## PBR, SmartGlass, SmartSSS and environment

IOR now determines dielectric IBL F0. Opaque and glass sampling share the Web GGX alpha floor of 0.0004. Thin-glass tint uses 0.35 and the rough thin-transmission direction follows the Web threshold/perturbation. Normal-map decoded Z is clamped to 0.05 in VisBuf and both DXR normal paths. Texture color and SDR environment decoding use the piecewise sRGB transfer; the separate existing HSL material conversion remains unchanged.

Closed-glass attenuation is synchronized as:

~~~text
transmittance = exp(log(max(baseColor, 0.02)) * distanceMm * 0.004)
~~~

Web uses physical millimetres; Native converts ray metres explicitly to millimetres. This also removes the former Web dependence on global scene/camera scale, so unrelated scene bounds do not alter a pane's absorption. The unused legacy helper in excluded shared/frame_pbr.slang remains untouched.

SmartSSS measures the nearest accepted wall of the original instance. The query forces candidate callbacks, rejects foreign instances and alpha-cutout texels before commitment, and does not use accept-first traversal. Thin regions use their measured exit position/normal within 2.5 mean free paths. Thick regions use a bounded six-step volumetric random walk with exit lighting and front-surface fallback. ULP-based offsets replace fixed biases that could skip the minimum 0.05 mm scattering radius.

The host provides a TLAS, so this is instance-filtered TLAS traversal. It corrects surface-selection semantics; it does not claim a dedicated BLAS-only acceleration path or its performance.

Studio directions, colors, flux, cone angles, sampling, sky/ground and four panel formulas follow Web. The material system publishes a matching prefiltered dome and an ambient-only variant when authored lights are present. Light/visibility/structure revision stamps update that choice before the material-revision fast path. Both resources are retired correctly.

Off and Image modes do not synthesize default studio lights; an absent/unusable image does not silently become Studio. Off contributes no indirect environment/tint emission. The Studio SRV tag occupies the existing binding word's high bit and is masked before both descriptor reads; no GPU constant-buffer or binding-layout ABI changes are made.

Existing AgX, shared direct-light GGX, Fresnel/TIR and shared curvature geometry kernels already passed their numerical contracts and remain unchanged. The excluded curvature display and host light capacity are described below.

## Original W4D failures retained honestly

### Seven obsolete source adapters

These assertions fail before evaluating the corrected implementation or reconstruct the old implementation from fixed syntax. No test was changed and no dead production code was added to satisfy them.

| Original check | Why the original adapter fails | Replacement evidence |
| --- | --- | --- |
| normal.generator.normal-y | Expects the former dx/dy normal expression. | Executed C++ orientation/rotation checks and independent Web equations. |
| normal.generator.alpha-analysis | Expects the old rawH range-sampling loop. | Transparent-pixel/quantile execution and independent alpha-aware reference. |
| normal.generator.small-image-wrap | Requires the removed boxBlurWrap source anchor. | ASan/UBSan execution over 1..8 by 1..8 inputs, all four modes. |
| normal.preset.path-lookup | Requires rfind and the old fixed two-digit parser. | Executed first-segment/default/long-digit/custom-path cases. |
| shader.ibl-ior | Parses a numeric literal rather than IOR-dependent F0. | Source-driven numerical IOR/metalness checks. |
| shader.glass-absorption | Requires the replaced helper call and scene-scale expression. | Logarithmic attenuation and millimetre/metre equivalence checks. |
| shader.texture-color-transfer | Parses one power exponent rather than piecewise sRGB. | Source-driven toe/breakpoint/high-range checks. |

The old small-image check remains labeled P0 in the raw report because its severity metadata is unchanged; its current failure is a missing old source anchor. The actual corrected generator passed memory-sanitized execution.

### Nineteen actual defects outside the allowed edit set

| Count | Defect / original check IDs | Owning files excluded by the task |
| ---: | --- | --- |
| 1 | shader.curvature-display: Native fixed exponential/signed display differs from Web per-tag 95% histogram/common heatmap. | native/shaders/visbuf_shade.slang and host histogram plumbing |
| 1 | shader.light-limits: 17 Web lights versus Native capacity 16. Removing only shader bounds cannot recover omitted CPU records. | native/src/scene/scene_store.cpp, native/src/render/visbuf_renderer.hpp and .cpp |
| 6 | bridge/named-slot-{opacity,emissive,roughness,metalness,normal,ao}: incorrect command-to-canonical slot mapping. | native/src/editor/frame_ai_tools.cpp |
| 3 | bridge/texture-channel, bridge/packed-orm, bridge/normal-strength-default. | Native material command/schema implementation |
| 5 | bridge/polygon-mask-explicit, bridge/polygon-mask-selection, bridge/invalid-face--1, bridge/invalid-face-2, bridge/invalid-face-0.5. | Native material assignment / command validation |
| 1 | bridge/spline-cell-mask: selected cell assignment replaces the whole object's material. | Native material assignment / scene command implementation |
| 1 | bridge/imported-mask-spline_patch: imported painted-face mask is omitted on HASH export. | native/src/io/hash_codec.cpp |
| 1 | bridge/material-update-json: advertised material argument fails bridge conversion/type validation. | native/src/editor/frame_ai_bridge.cpp and command schema |

Three additional original checks remain BLOCKED: bridge/auto-split, bridge/auto-rejoin and bridge/cleanup-deduplicate. Their actual core/UI operations have no callable audited CommandBus/JSON adapter. Manual duplicate/reassign tests cannot replace them. They require a separate authorized host/UI change or a real UI qualification run.

## Linux verification and reproduction

Runtime: Linux x86_64, Node v24.22.3, GCC 14.2.0. Temporary files, builds, harnesses and logs are under /tmp/frame-fix-html-materials; the pristine archived sources are under /tmp/frame-fix-html-materials-base. No audit test or supplemental harness is committed.

The portable native core bridge and test executable were built with FRAME_CPU_TESTS_ONLY=ON, Release, and the supplied meshoptimizer source. The build excludes the Windows material/DX12 host; normal-generation verification uses the actual extracted portable functions.

~~~sh
git show origin/pro/w3c:tests/pro-w3c-html-core-contracts.mjs > /tmp/frame-fix-html-materials/tests/pro-w3c-html-core-contracts.mjs
git show origin/pro/w4d:tests/pro-w4d-materials-lighting-parity.mjs > /tmp/frame-fix-html-materials/tests/pro-w4d-materials-lighting-parity.mjs

node /tmp/frame-fix-html-materials/tests/pro-w3c-html-core-contracts.mjs
node /tmp/frame-fix-html-materials/tests/pro-w4d-materials-lighting-parity.mjs --bridge=/tmp/frame-fix-html-materials/build/frame_core_bridge --json=/tmp/frame-fix-html-materials/reports/w4d-final.json
node tests/pro-shader-layout-contract.mjs --mutation-test
FRAME_NATIVE_TESTS=/tmp/frame-fix-html-materials/build/frame_core_tests node tests/web-sync-contract.mjs
npm run test:js:cpu
~~~

The temporary test directory contains symlinks to unchanged repository test dependencies and top-level source entries. Texture assets are copied rather than directory-symlinked because the original W4D inventory verifies real paths. This preserves the original programs' relative-path behavior without adding them to the checkout.

### Final gate results

| Required command | Final result | Evidence file under /tmp/frame-fix-html-materials/reports |
| --- | --- | --- |
| pro-w3c-html-core-contracts.mjs | **101 / 101 PASS** | w3c-final.log |
| pro-w4d-materials-lighting-parity.mjs with real bridge | **535 PASS / 26 FAIL / 3 BLOCKED**; unchanged original program, classification above | w4d-final.json and .log |
| pro-shader-layout-contract.mjs --mutation-test | **85 / 85 PASS** | shader-layout-final.log |
| web-sync-contract.mjs | **4 / 4 PASS**: both floating-origin contracts, shared Slang constants and actual bidirectional HASH interoperability | web-sync-final.log |
| npm run test:js:cpu | **136 / 136 stages PASS; sourceStable: true**; fullProfile true, no omitted/failed/blocked stages | js-cpu-final.json and .log |

The full JS CPU run completed in 116.519 seconds. Its initial and final source-tree SHA-256 are both 01b8028b41d88dbbbd5384f525689b1c8cc8b7af1a39ccce58080989959fd3a0. Tests ran against the final source bytes before commit; committing does not alter those runtime bytes.

An earlier diagnostic full run reported 134/136: the exact copy-function source binding and a wall-clock animation budget under concurrent mutation-test load failed. Copy preparation was moved to the real operation boundary while retaining the protected function, and the final full CPU run was executed without competing test processes. No contract, assertion, timing threshold, negative control or test selection was relaxed.

The isolated animation check also passed all 33 assertions: insertion with 10000 polygon PLA tracks took 1091.256 ms and rollback 918.249 ms, each below its 1500 ms budget. These are CPU measurements, not GPU rendering benchmarks.


### Supplemental verification

- Actual extracted normal generator: 63,970 ASan/UBSan assertions PASS.
- Actual environment binding/set-mode methods with GPU-residency boundary stubs: 41 assertions PASS.
- Independent Web-equation/C++ normal comparison: 65 cases PASS; maximum 8-bit channel error 1.
- Actual extracted history orchestration: ten ownership/admission scenarios PASS, including successful copy-archive transfer, synchronous GPU-only fallback and old-epoch cancellation.
- Cross-owner spline-selection witness: four checks PASS, including removal of a second owner selection, a live 1e-14 tangent and display retirement.
- Source-driven shader supplemental test: eight groups PASS, 188 numerical assertions plus traversal/branch contracts.
- Slang 2026.23.1 plus DXC compiled nine actual DXIL SM 6.6 entries, column-major, O3: nine PASS, zero warnings/errors. Final csDxrPathTrace output is 104216 bytes, SHA-256 46b3d98e980a01e6ee06cee4dfad5bda53324922891380a9a967d92edd6973f6.

Compiled entries: csDxrPathTrace, msMeshletEmit, psVisBuf, msMeshletEmitFiltered, psVisBufFiltered, psVisBufCutout, psVisBufWboit, csVisBufShade and csWboitComposite.

~~~sh
python3 /tmp/frame-fix-html-materials/extract-normal-tests.py
g++ -std=c++23 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Werror -I native/src /tmp/frame-fix-html-materials/material-normal-test.cpp -o /tmp/frame-fix-html-materials/material-normal-test
ASAN_OPTIONS=detect_leaks=0 /tmp/frame-fix-html-materials/material-normal-test

python3 /tmp/frame-fix-html-materials/extract-material-env-tests.py
g++ -std=c++23 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Werror -I native/src /tmp/frame-fix-html-materials/material-env-test.cpp -o /tmp/frame-fix-html-materials/material-env-test
ASAN_OPTIONS=detect_leaks=0 /tmp/frame-fix-html-materials/material-env-test

g++ -std=c++23 -O2 -Wall -Wextra -Werror -I native/src /tmp/frame-fix-html-materials/material-normal-test.cpp -o /tmp/frame-fix-html-materials/material-normal-test-release
python3 /tmp/frame-fix-html-materials/normal-web-reference.py
node /tmp/frame-fix-html-materials/tests/history-extra.mjs
node /tmp/frame-fix-html-materials/tests/shader-fixes-extra.mjs

LD_LIBRARY_PATH=/tmp/frame-fix-html-materials/dxc/lib /tmp/frame-fix-html-materials/slang-2026.23.1/bin/slangc native/shaders/dxr_pathtrace.slang -target dxil -profile cs_6_6 -entry csDxrPathTrace -matrix-layout-column-major -I native/shaders -O3 -o /tmp/frame-fix-html-materials/reports/dxr-fixed.dxil
~~~

The other eight entry/file/profile combinations follow native/CMakeLists.txt. Compiler and supplemental reports remain temporary; the production corrections and this summary are the committed deliverables.

### Qualification limits

No real WebGPU/DX12/DXR render, GPU pixels, PSO creation, Windows WIC decode or hardware performance run was executed. CPU contracts, sanitizer execution, independent numerical models and real DXIL compilation provide distinct evidence and are not presented as rendered parity. Nonconfirmed risks in the audits are not relabeled as proven defects.

## Release and source identities

Matching HTML meta / service-worker cache / baseline version: **2026 05 dec 22:55**.

The existing 253 baseline entries retain their original ordering; all entries other than HTML/worker retain their identities. The HTML/worker entries are refreshed, and the four modified native sources are added to the materials-lighting scope. The baseline does not hash itself or this report.

| Runtime source | Bytes | SHA-256 |
| --- | ---: | --- |
| index.html | 4886064 | 9b6518313f32e9ebf1d6ff9eb71051bd6a4dc64fc1839d2da330ab56bc441d1d |
| frame-sw.js | 6021 | c0ebadb9ce09960d4aae10f1048335c479835e8154bde0141fc5cb100cc749b9 |
| native/src/render/material_system.hpp | 6074 | 98e99d586d87644eaeb7ad838e43fd4a2957b7fdfe58354aa7a759510ceab96a |
| native/src/render/material_system.cpp | 59613 | e8a1c8c05a53e78d169ea3dc3aba85d5ebef6d195bd097908369e9e77d4c16ef |
| native/shaders/visbuf_lighting.slang | 9346 | cfeeb18d9605cb3c73d6afabeef9e4971025d14cd4d3bee4cbf2bee6163b8016 |
| native/shaders/dxr_pathtrace.slang | 53890 | 8543348a983838b9c85ea775be36191a273ec0363af1b614b6a5635c96bfffbf |

The commit includes exactly index.html, frame-sw.js, tests/current-source-baseline.json, native/src/render/material_system.hpp, native/src/render/material_system.cpp, native/shaders/visbuf_lighting.slang, native/shaders/dxr_pathtrace.slang and work/pro-fix-html-materials.md. No test program, compiled binary or unrelated file is staged.
