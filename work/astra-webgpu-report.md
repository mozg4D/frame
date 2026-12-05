# Frame WebGPU regression report

5 December 2026. The starting revision after the first rebase was `ed03e2d2db7b74a536278f225ab3791ff839c13f`. The shipped HTML and offline cache use version `2026 05 dec 20:16`.

## Release result

The 13 requested standalone browser gates passed on HTML `dd7727ac…`. Publication subsequently moved the same file-drop handler into the material subsystem and exposed its pending promise through the engine. The first complete hardware run passed 4 of 8 stages. The latest complete engineering attempt stopped during Boolean Undo. The release therefore has **partial hardware qualification**. The first full run and subsequent targeted reruns are reported separately below.

The publication HTML SHA-256 is `a64ae7ee26638a829e1db45a9f81a12c66bae3d91239f98732f1bdf72dc08b6c`. The service worker SHA-256 is `112e8857f7908435a6c2454c656a3f6dc59d6bad28a1b2e0d344975c01f816f3`. Both requested pulls with rebase finished on the same upstream revision. The shipped Native executable used in testing had SHA-256 `af6c68d3b0fc36e9f487c74d2c105ba607c72aa8961d2f990d4385c01d1a2c06`.

On those exact publication bytes, `npm run test:js:cpu` passed **136/136** with a stable source identity. The two shared suites passed **417/417 Web** and **496/496 Native CPU**. WASM/PWA and the 78-check browser texture suite passed. All four Web/Native sync checks passed, including bidirectional binary HASH interop. A second run in the temporary native build also inspected the compiled PBR and curvature WGSL (10,141 and 13,331 bytes). The 13 standalone visual results are from immediately before the final file-drop refactor.

CPU qualification initially exposed an incomplete extracted file-drop listener and an unavailable queue binding in the standalone settlement fixtures. The listener now delegates to the material subsystem's complete handler, and engine settlement reads that subsystem's pending promise. The original CPU fixtures, including the historical undecoded-image negative control, all execute unchanged. The 10k animation insertion exceeded its CPU budget once at 1,520 ms during overlapping work and passed in the serial run.

## Test machine

| Component | Observed value |
|---|---|
| System | Windows 11 Pro 10.0.22631, AMD Ryzen 7 3700X |
| GPU | NVIDIA GeForce RTX **2080 Ti**, PCI 10DE:1E04, 11,264 MiB, driver 621.40 |
| Browser | Installed Google Chrome 158.0.8127.107, DPR 1 |
| Panel page zoom | Google Chrome for Testing 156.0.8078.4, DPR 1, using the suite's extension |
| GPU evidence | WebGPU reported vendor `nvidia`, architecture `turing`, `isFallbackAdapter: false`. Frame's desktop DX12 startup independently identified the 2080 Ti. |
| Tooling | Node 24.19.0, Playwright 1.64.1 |

## Reproduced failures and fixes

The initial Web shared run passed 369 of 417 cases. All 48 failures fall into the four groups below.

| Initial failures | Cause | Change and regression evidence |
|---|---|---|
| 15 polygon cases | Replacing topology or deleting the last face changed the authored owner hash. Previously returned IDs then failed to resolve. | Keep one authored hash and store historical GPU meshes by owner and revision. Undo and Redo swap the resident geometry, including the empty state. A focused browser check exercises a live Instance and face deletion on buffer and paged storage. |
| 30 UV cases | A transform overwrote the existing GPU corner buffer. The history snapshot held the same UV reference, so Undo rolled back the preceding unwrap. | Give each changed set of Float32 corners an immutable history reference. Preserve exact corner order through Undo, Redo and a topology edit. Identity transforms avoid a history entry. |
| 1 chunked transfer case | The shared scenario addressed the export only through a top-level ID. | Select the transfer handle with `exported.transfer?.id ?? exported.id`. Checks still assemble chunks, compare every byte, reject invalid ranges and verify release. |
| 2 opaque authorData cases | The scene and object fixtures omitted the required payload envelope. | Both use `{format, version, data}` and compare the complete restored payload, including Unicode, arrays and scalar types. The stale CAS, Undo and Redo assertions remain in place. |

The separate camera gate repeatedly reached its 15 s first-image deadline on the starting revision. A fresh browser profile timed the trace pipeline at 16,514 ms. The auxiliary kernels were ready in under 0.3 s. The three direct-light sampling branches contained separate copies of the BSDF and shadow traversal. They now calculate the sampled direction, radiance, density and shadow distance for one common evaluation. The matching cold pipeline took 8,880 ms, a 46% reduction. The uninstrumented camera gate reached the first image in 7,383 ms on the first successful rerun. Optical materials and camera image checks exercise the resulting shading.

Chrome Stable did not load the panel gate's unpacked zoom extension. Running the same test and assertions in Google Chrome for Testing exercised real page zoom (`pageZoomTested: true`).

## P1 native parity defect

`scene.export` returns the transfer ID at **`transfer.id` on Web** and **`id` on Native**. The Web result had the keys `name, format, bytes, sha256, base64, transfer`, with `id, url, chunkBytes` inside `transfer`. The Native CPU bridge returned `id, handle, format, bytes, sha256, base64`. A client using the Web contract cannot address a native export by the same path. The shared test accepts both envelopes to exercise chunk integrity and lease release on both engines. Aligning the Native response is a separate P1 fix.

## Standalone browser gates

| Gate | Result on the 2080 Ti |
|---|---|
| Web shared | 417/417 cases, 2,631 assertions. No validation or uncaptured WebGPU errors. |
| WASM/PWA | Startup, API discovery, HASH round trip, unique patch fixture, geometry operations and SVG physical units passed. |
| Surface wire stability / pan | 35/35 and 52/52 checks. Buffer and texture storage, occlusion and camera invariance passed. |
| Plain polygon lines / spline depth | 65/65 and 114/114 checks. |
| Camera path tracer / optical materials | 41/41 and 15/15 checks. First image 6,416 ms on the release rerun. Backlit Oak GPU time 10.52 ms. |
| Quad Patch Shader / retopology | 10/10 and 14/14 checks. Retopology includes two-backend history coverage. |
| Morph, skeleton and physics / selection gizmo | 7/7 and 109/109 checks. |
| Transform background / panel layout | 18/18 and 54/54 checks. Twenty pointer steps took 371 ms. |
| Project files | 12 passes. Real concurrent saves, conflict recovery, missing-file recovery and ordinary browser file handles were exercised. |

Across the standalone runs, Chrome logged five HTTP 400 console entries from the local file host. The server returned one `FILE_CONFLICT` for a stale save, one rejection of a concurrent writer and three missing-file rejections during intentional removal of `printer.hash`. The test verified that the losing draft and open model survived and recovered. The browser reported zero uncaught JavaScript exceptions in those runs.

The spline-depth fixture rendered at 744 × 760 physical pixels. Medians of five timestamped diagnostic frames were 2.295 ms GPU / 0.200 ms CPU in Solid + Isoparms, 2.364 / 0.300 ms in Solid + Wire, and 0.231 / 0.300 ms in Solid.

## First full hardware profile

The standard Chrome profile exercised all plugins at DPR 1 against HTML SHA-256 `9ca036471ab08c551114d02fd1202544271be4640a124bcf3fbca3b13753d6d7`. It completed 168 stages and recorded 11,679 checks in 27 min 16 s. Ten stages failed. The shared GPU device stayed live with a clear validation scope and no uncaptured errors or uncaught JavaScript exceptions.

| Stage | First failing observation |
|---|---|
| `cameraRelativeDepthCPU` | The shader-source checks counted a projection expression inside an Optics comment and failed to identify both Cut shader modules. |
| `uniteQualityGpu` | The stock sphere at resolution 512, 5 mm smoothing, Fast, took 9,743 ms against 4,000 ms. Filtering took 2,704 ms. All 2,435,180 triangles passed the watertightness, edge and vertex-link audit. The original HTML took 9,234 ms with the same topology. |
| `cameraHashBrowser` | Two otherwise identical drags started from different picks. The first pivot was on the grid (Y = 0), the second on the cube (Y = 10 mm). |
| `axisConsistency` | A cold Camera image export took 12,613 ms against 12,000 ms. |
| `splineModeling` | The first Printer call returned in 228 ms. Its 26 asynchronous pipelines became ready in 1,098 ms against 1,000 ms. |
| `pluginWarningModes` | A real lens-helper draw used the core Optics pipeline. The assertion looked for the retired callback's debug label. |
| `pluginInfrastructure` | A common rigid rotation of the CNC and its tagged stock retired Mill's computed solid. The owner-local capture key distinguished rounded `-0` from `0`. |
| `materialInteraction` | After assigning the green material, sampled wire pixels had RGB `(50,78,85)` and the storage allocation was the expected 4 bytes per pixel. |
| `cameraPathTracer` | With realtime navigation disabled, the previous camera signature remained observable for a frame after middle-pan release. |
| `importPerformance` | The `74c23020…` fixture reopened with 1,000 owners and 548 curved-finger triangles. The fixture check compared 10,010,890 normalized triangles to its frozen expectation of 10,020,280. |

Chrome also received nine HTTP 404 responses for `.mtl` references in the upstream OBJ geometry fixtures. Five companion files exist at their pinned upstream revision. The remaining OBJ references and the browser's recovery are accounted for separately from GPU validation. The negative file-host authorization and offline icon-catalogue scenarios deliberately reject one request each.

## Stress profile and isolated reproductions

The first all-plugin stress run completed 160 of 168 stages and recorded 11,765 checks. The standard run completed 158 of 168. Both kept the original GPUDevice, returned a clear validation scope and reported zero uncaptured GPU or JavaScript exceptions. The complete hardware runner passed 4 of 8 stages. DX12, the desktop shared API, the physical WebGPU adapter and the Web shared API passed. Both Web profiles, polygon gestures and the legacy desktop suite failed.

| Observation | Independent check and correction |
|---|---|
| Polygon Undo after a weld and Line Cut | The authored polygon revision survived the weld. The native in-place topology publication discarded the renderer's matching revision. Preserving that revision lets keyboard Undo recover the exact pre-cut buffers and selection. The complete polygon gesture suite exercises both storage backends, camera navigation and history. |
| An image drop overwrote a later material choice | Delaying the result of a genuine GPU pick reproduced the overwrite. Accepted image drops now commit in invocation order, and later authoring waits for their assignments. Decode and shelf insertion can still proceed independently. A real Chrome regression checks the picked owner, last material and one-step Undo and Redo. |
| Rigid motion invalidated Mill | A second common rotation changed a rounded zero's sign in the capture signature and the Mill hierarchy signature. The core now composes frames below the common ancestor and retains each occurrence transform. Rounded zero uses one representation. The same geometry job remains ready through common rotations and translation. |
| Printer creation | The cold all-plugin test reproduced a 1,045 ms readiness time alone. Warning and occlusion pipelines now read the active viewport projection from the existing uniform. Peak pipeline count fell from 26 to 14. The same test measured 938 ms to readiness, 147 ms for the first creation and 89 ms for repeat creation. |
| Camera and Optics | Navigation that displays the raster view invalidates the previous traced image for that view. With a held GPU pick, the orbit test waits for the real press anchor and verifies the native screen point. The Optics warning test observes the registered GPU pipeline and checks the exact lens geometry sent in six modes. |
| OBJ material libraries | Five original MTL files from upstream commit `dc8490c825c382d2d58b5bd87ecacc74790ead27` loaded with HTTP 200. The box's two identical materials share one PBR resource and retain the correct 8/4-face masks. Three absent libraries generated exactly one verified HTTP 404 each and imported usable geometry. The model without assigned faces skips its unused library request. The 12 OBJ files also passed the independent vertex digest, triangle, UV and timing checks. |
| Frozen 1,000-owner fixture | Replayed the same fixture with the published November renderer `cd4ec06`, the independent December CAD renderer `2e159ae`, and the tested renderer. All 1,000 per-owner rows on December and the current renderer matched. The current stock meshes have 3,594 and 1,744 triangles. Normalizing the measured 10,012,474 triangles to the original stock gives 10,010,890. The Boolean has 364 vertices, 744 triangles and signed volume 209,819.064 mm³. Its exact position and index digests match the independent December run. |
| Other timing failures | The 12,613 ms axis/camera export passed in stress at 9,701 ms and passed independently. The 1.5 s cross-tab clipboard handshake once expired after a parametric copy in stress. The same mobile workflow passed all 37 isolated checks. |

## Engineering scene on RTX 2080 Ti

The 10,000-owner HASH contains 21,248,467 bytes. Its SHA-256 is `c8b49faaae86ef6fe3e5db47b902a526c4012258cb1127d6e211ea394b4a9e13`. Static CPU and GPU figures are medians of 16 frames. Navigation FPS divides the number of distinct frame IDs presented in three gestures by their combined elapsed wall time. These measurements include input and presentation. Each row represents a single run.

| HTML | Shading | Static CPU ms | Static GPU ms | Orbit FPS | Pan FPS | Zoom FPS |
|---|---|---:|---:|---:|---:|---:|
| Starting revision | Solid | 81.90 | 8.06 | 11.33 | 9.60 | 8.10 |
| Starting revision | Solid + Isoparms | 101.55 | 16.66 | 8.19 | 9.80 | 8.66 |
| First repaired build | Solid | 93.20 | 8.67 | 14.04 | 10.91 | 6.28 |
| First repaired build | Solid + Isoparms | 90.45 | 16.45 | 12.64 | 7.60 | 7.10 |

Cold scene load took 35.16 s at the starting revision and 39.40 s in the first repaired run. An independent, instrumented root Move compared actual GPUBuffer references before and after the operation. It observed 6,023 geometry owners, 9,391 occurrences, 52 owners switching displayed buffers, zero changed canonical position/index pairs, and zero occurrence-count mismatches. Replica source chains lead to the full patch tier. The benchmark now compares both buffer identities for every occurrence and consumes each match exactly once. It also detects added or removed owners on whole-scene operations.

The subsequent full engineering attempt used HTML `42ac04912a5d063b2df1095dd7a5a46916fb63e8e9a03cccd173f682472d65fa`. Cold load took 35.73 s. All canonical position and index identity checks preceding Boolean Undo passed. Several FPS measurements move in opposite directions between runs. Differences across these single samples do not establish an overall navigation speedup.

| Shading | Static CPU ms | Static GPU ms | Orbit FPS | Pan FPS | Zoom FPS |
|---|---:|---:|---:|---:|---:|
| Solid | 78.55 | 7.90 | 14.36 | 10.51 | 8.02 |
| Solid + Isoparms | 81.80 | 17.59 | 12.33 | 8.48 | 7.70 |

After 108 checks the engineering runner reported `BUSY` from the gesture guard while settling Boolean-operand Undo. A separate 10,000-owner run of all three Boolean-operand transforms plus native gizmo and history passed 15/15 checks. The full sequence remains open.

## Final hardware observations

- The final standalone Web shared run passed 417/417 with 2,631 assertions. WASM/PWA passed all six groups. All 13 listed visual/modeling browser gates passed. The Camera reached its first image in 7,016 ms. The two-backend polygon gesture suite passed 61 checks. The camera HASH gate passed 47 checks. The texture slot test passed 78 checks, including a delayed real pick followed by a newer material assignment.
- The Mill exact intersection shader now shares its dyadic predicate calls across contact cases. Cold compilation of the intersection kernel fell from 87.5–87.8 s to 2.38–2.67 s. The exact solid-certificate fixture completed in 16.13 s against a 30 s limit and passed all 21 checks on buffer and texture storage. The broader Mill suite recorded 258 checks and stopped when the GPU CAD patch evaluator returned `SOURCE_EVALUATOR_UNKNOWN` for the generated cube. Mill cannot qualify its authored machining envelope in this case. Independent samples of a curved open patch found native-to-continuous distance maxima of 0.10431 mm at 60 degrees and 0.001677 mm at 5 degrees. A source-wide conservative envelope remains unproved.
- Unite now accumulates each ray's winding and first/last crossing on the GPU. Empty rays return early. Closed rays scan their crossing interval and the adjacent proximity sample. Open rays retain both directional winding votes. The change costs 3.23 MB at resolution 512. The 2,435,180-triangle mesh retained its full position SHA-256 `727f58be797ceb0a143debdae92a998ce829720b5ed4e526ae3931dfe92e5b3f` and index SHA-256 `42ca365e13336f28e83b8c4fc59667d0fae7b5f90a2980c6bbb9c19071e8e0e5`. Paired builds took 9,792 and 6,691 ms. A second pair after the Chrome profile change took 12,639 and 9,383 ms. The final uninstrumented quality gate measured **8,876 ms against 4,000 ms**, including 3,099 ms filtering. Its independent audit found zero bad edges, zero bad vertex links and positive volume.
- The driver exposed one executable, `chrome.exe`, in the Google Chrome application profile. NVIDIA DRS initially reported no explicit power mode there. Selecting “Prefer maximum performance” and reopening the settings session returned a current-profile DWORD of 1 for `PREFERRED_PSTATE_ID`. This setting was left enabled at the user's request. All 179 samples from a new Chrome run still reported P8, 300 MHz graphics and 405 MHz memory, including at 100% GPU utilization. The Chrome flag `--force-high-performance-gpu` had also produced P8 on this machine. These observations leave the cause of the clock limit open. [NVIDIA driver settings](https://docs.nvidia.com/nvapi/group__drsapi.html) · [NVIDIA clock and utilization counters](https://docs.nvidia.com/deploy/nvidia-smi/index.html).
- The independent OBJ and frozen 1,000-owner import gates passed 61 and 53 checks. The full hardware profiles predate the final fixes. Their remaining qualification gaps include Unite timing, the generated Mill source envelope, the engineering Undo sequence and the shipped desktop legacy API. The full 56-minute aggregate was not repeated on the publication bytes.

## Native cross-checks

The CPU bridge passed 496/496 shared cases with 2,981 assertions. The shipped `Frame.exe` also passed the shared profile through its desktop transport. Its separate legacy profile failed 41 of 70 result entries, including enclosing group failures. The failures cover discovery and missing response fields, primitive conversion, hierarchy and spline selection, welds on both backends, lights, STL bounds, patch cell counts, view state, Boolean reports and provenance, recognition, picking and camera export. Two legacy checks call browser DOM methods against the desktop transport.

The DX12 test executable was absent from the checkout. The unmodified Native test target was built in a temporary directory from the starting Git revision, with Agility 1.621.0, Slang 2026.23.1 and Streamline 2.14.16. The available Visual Studio 2022 Preview compiler was MSVC 19.38.33145.0. The repository documents 19.44 as its pinned release compiler. The resulting `frame_tests.exe` passed 31 suites with 1,978,093 assertions, zero failures and zero blocked suites, including the 500k hardware workload. Its SHA-256 was `6e2120de3dee3226686275ad913e2bf3fdd654afb3d0f174bfe75a23195955dd`. The DX12 debug layer printed its feature-query deprecation notice and process-exit live-object summary.
