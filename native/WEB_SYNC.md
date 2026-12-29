# Frame cross-host verification

Use the [unified core plan](../UNIFIED_CORE_PLAN.md) for ownership, open work and acceptance criteria. The [earlier sync log](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/native/WEB_SYNC.md) and [original receipts](https://github.com/mozg4D/frame/tree/38b61e421742d13dc57330692f6a157432fa7efe/native/evidence) preserve earlier builds, benchmark methods and investigations.

## U4f Unified object property mutations and typed history

[Evidence](evidence/U4f.json) · Version `2026 29 dec 20:30` · Core `346383ec7eb67e43303f52689f808183f8b262be73b9e610bab77ea2274c595f`

- [Portable property editing and binary journal codec](src/editor/property_edit.cpp) (`planPropertyEdits`, `validPropertyEdit`, `resolvePropertyEdit`, `finishPropertyPaint`, `encodePropertyBatch`/`decodePropertyBatch`) replace the mask-only `projectProperties` stub, `frame_wasm_properties_v1`, JS `framePropertySnapshot` object snapshots, side-effect desktop `EntityMetaField::{Name,Visible,Enabled}` replay, custom-closure `fields.write` metadata replay and ad-hoc paint deduplication across `scene.update`, `fields.write`, `edit.history`, Browser inline rename, Browser flag-paint, Camera creation/enable and Scene Control programs.
- Duplicate owners coalesce in request order before resolving competing Camera `Enable` ownership via per-owner activation sequence (`enabledOrder`), so turning off a later camera (e.g. `A on`, `B on`, `B off` with enabled peer `C`) never leaves two cameras enabled simultaneously; reversing owners, re-enabling an earlier camera and cancelling all newly enabled cameras all preserve single-camera ownership and no-op Redo retention. Both hosts validate UTF-8 names (rejecting NUL bytes, malformed UTF-8 and JS lone surrogates while keeping empty `""` valid), reject stale live states cleanly on Undo/Redo without mutating or popping stacks, and project `PropertyBatch` across compound atomic `api.batch` transactions including `meta.copy` `o.flags` and hardware `shapeEdit` auto-renames.
- Interactive Browser `Visible`/`Enable` paint now routes through shared `frame_wasm_property_paint_v1` (`finishTreePaint` on Web and `finishPropertyPaint` on Desktop), fixing Web Escape/`pointercancel`/blur rollback so cancelled paint gestures restore every touched row and displaced camera without pushing Undo or discarding Redo.
- Focused checks passed 3,900 assertions across 5 native CPU suites (`SharedPwaCore` 607, `CoreSceneHistoryGeneratorsAndCommands` 435, `PortableUngroup` 2,653, `EditorCoreGizmoCommandBus` 33, `U3uSharedFieldsContract` 172), 247 `wasm-contract-matrix` checks, 761 `scene-control-ai-cpu` checks, 47 inventory unit tests, 6 `viewport-gizmo-browser` checks (`objectReveal` + Browser Enable paint Escape/commit), 5 `web-sync-contract` checks and 16 `syntax` checks. Cross-host shared contracts passed `properties/unified-metadata-and-history` (35 assertions on CPU, DX12 and WebGPU), `fields` (134), `mesh/winding` (71), `materials/mask-` (37) and `transform/affine-inverse-scale` (5) on both DX12 and WebGPU.
- Both live registries expose 153 commands (4 documented native argument extensions, 0 `readOnlyHint` differences), with 72 single-implementation decisions (+1), 241 retired duplicate paths (+6), 426 shared routes (+3) and 39 partial operations still open (`scene.update`, `fields.write` and `edit.history` retain parameter, field-bag and general history-payload host adapters). Shipped sizes vs U4e: `wasm/frame-core.wasm` 5,391,107 bytes (+16,162; 324 `frame_wasm_*` exports, +2 net), `Frame.exe` 25,051,310 bytes (+22,710), `Frame.html` 9,063,993 bytes (+11,995), `index.html` 4,248,033 bytes (+11,226) and `frame-sw.js` 6,106 bytes (0); desktop C++ source shrank by 189 bytes while common C++ grew by 17,994 bytes.

Using the U4b assembly and protocol on the same RTX 2080 Ti at DPR 1, ten warm alternating bolt edits (`DIN 912` <-> `DIN 7985 H`) took a median of 4.40 ms on Windows DX12 (min 3.59, max 4.71) and 54.46 ms in the PWA WebGPU (min 48.83, max 80.41). Including the additional `diagnostics.frame` wait took 6.97 and 84.58 ms. Median frame costs during updates were 2.17 ms CPU and 1.52 ms GPU on Windows (idle 1.73 / 1.47 ms) and 10.70 ms CPU and 2.76 ms GPU in the PWA (idle 10.70 / 2.74 ms). Undo and Redo restored 876 and 340 triangles on both hosts. Ten warm `name` + `visible` edits on the Instance-source MGN9H bolt took a median of 1.76 ms edit / 1.72 ms Undo / 1.83 ms Redo on Windows DX12 (4,232 bytes/step, 0-byte delta after Redo) and 118.60 / 117.06 / 119.31 ms in the PWA WebGPU (300 bytes/step, 0-byte delta after Redo). Physical input and DPR 2 remain unverified.

## U4e Affine inverse, camera ownership, numeric scrubbing and instanced GLB

[Paired delivery](https://github.com/mozg4D/frame/tree/1265de60239f497c7e1a35589527510c88399143) · [Evidence](evidence/U4e.json) · Version `2026 29 dec 18:35` · Core `37a847abe83ca8bcb1a04b4c4f18f7cb7f9f3218e351842ad3e488d9d9477a9b`

- [Balanced Float64 affine inversion](src/core/math.hpp) uses two-sided power-of-two scaling to invert representable ill-scaled affines and reject singular or non-finite inverses without arbitrary determinant thresholds. Both hosts share `Mat4d::tryInverseAffine` (PWA via `frame_wasm_inverse_affine_v1`) across `transform.set`, `transform.apply` and `transform.setLiveBatch`. Hardware checks passed `transform/affine-inverse-scale` on DX12 and WebGPU alongside 21 affine contract checks and 247 WASM matrix checks.
- [Target/Camera parent placement](src/scene/scene_hierarchy.cpp) and [competing Camera Enable ownership](src/scene/scene_properties.cpp) keep live preview, Escape rollback, `scene.create`, `scene.update` and Undo/Redo atomic while preserving existing Redo on rejected updates. Both hosts passed 75 `targetDependencies` checks, 33 `cameraHorizon` checks and 567 `SharedPwaCore` assertions.
- [Numeric input and 6-DIP scrubbing](src/editor/numeric_scrub.cpp) retire `numericPrecision12` and the 32-byte v1 scrub ABI in favor of `frame_wasm_numeric_scrub_step_v2`, `frame_wasm_numeric_step_v1` and `frame_wasm_numeric_edit_v1`. Both editors preserve typed Float64 values, remove artificial step and magnitude caps, quantize off-grid integer and precision starts, commit active typed entry before label scrubs and show exact values for step edits hidden by compact display. Checks passed 34 CPU display assertions, 25 numeric contract assertions, 154 WebGPU browser assertions and 33 native gizmo bus assertions.
- [GLB projection](src/io/gltf_channels.hpp) (`frame_wasm_glb_project`) and instanced GLB export share local UV projection and preserve authored UVs and placement across hosts (`materials/texture-glb` 9 checks, `uv/exact-explicit-corners` 5, `mesh/winding` 71, `materials/mask-` 37 on both DX12 and WebGPU). In the PWA renderer, retaining `navigationAtlas` across `lodOnly` auto-LOD transitions, caching descriptor metadata and per-frame material lookups, and deferring unused `lineProof` and dense `GPURenderBundle` builds reduced CPU frame cost without changing face IDs, selection or reveal (`navigation-atlas-cpu` 19, `performance-cpu` 32, `objectReveal` 4, `creationSanityCPU` 80).
- Focused native suites passed 3,688 assertions across 4 suites (`EditorCoreGizmoCommandBus`, `CoreSceneHistoryGeneratorsAndCommands`, `SharedPwaCore`, `PortableUngroup`), and inventory checks passed 46 unit tests plus `report.py --check`. Both live registries expose 153 commands (4 documented native argument extensions), with 71 single-implementation decisions (+1), 235 retired paths (+5) and 39 partial operations still open. Shipped sizes vs U4d: `wasm/frame-core.wasm` 5,374,945 bytes (+5,546; 322 `frame_wasm_*` exports, +4), `Frame.exe` 25,028,600 bytes (+13,014), `Frame.html` 9,051,998 bytes (+5,376), `index.html` 4,236,807 bytes (+5,269) and `frame-sw.js` 6,106 bytes (0); desktop C++ source shrank by 2,396 bytes.

Using the U4b assembly and protocol on the same RTX 2080 Ti at DPR 1, ten warm alternating bolt edits took a median of 4.47 ms on Windows DX12 (min 3.70, max 5.74) and 55.61 ms in the PWA WebGPU (min 51.15, max 63.67). Including the additional `diagnostics.frame` wait took 7.45 and 84.09 ms. Median frame costs during updates were 2.23 ms CPU and 1.52 ms GPU on Windows (idle 1.74 / 1.47 ms) and 11.50 ms CPU and 2.75 ms GPU in the PWA (idle 11.30 / 2.75 ms). Undo and Redo restored 876 and 340 triangles on both hosts. Physical input and DPR 2 remain unverified.

## U4d Stock, expressions and mesh export

[Paired delivery](https://github.com/mozg4D/frame/tree/561eadd7caa8b467d881d3c587d1b52f521a63d7) · [Evidence](evidence/U4d.json) · Version `2026 29 dec 16:57` · Core `dbb5df9b9a116e88a55ac30a30569c734bf39f10b98200fd460e584eaf3e77a7`

- Stock discovery follows group and Instance paths in [one traversal](src/editor/ungroup.cpp). It retains authored order and visits each stock owner once. The shared stock and clearance cases passed on both hosts. The matrix includes a hierarchy of 100,003 rows.
- [Numeric expressions](src/core/pure_math.cpp) share the iterative parser with formulas. The two grammars keep their own operators, variable lookup and precedence. Tests cover 100,000 nested parentheses, a small nonzero divisor and invalid suffixes.
- Both hosts emit [binary STL records](src/io/mesh_io.cpp) from transformed coordinates. On 1,024 reflected occurrences, the browser read the same source once on Buffer and twice on PagedTexture. Output matched byte for byte. One GPU trial per backend took 7.9 and 8.9 ms, down from 2,369 and 5,110 ms. Host headers remain distinct.
- [Patch UV statistics](src/geometry/uv_tools.cpp) preserve Float64 loops and subtract a local reference before forming areas. The GLB writer uses the visible material set and accounts for authored and projected UVs separately. A desktop selection of four bolts kept 1,360 triangles and one material in 56,004 bytes, down from 599,388 bytes. The loader borrows the BIN section until handoff.
- The WebGPU navigation atlas reuses verified slots when a part replacement and a view LOD change share a draw. A further edit invalidates the candidate. Browser navigation and reveal passed 44 checks. Simulated copies and owner ranges passed 19 more.
- The focused native run covered 2,063 assertions across 13 suites. The shipped WASM is 5,369,399 bytes, up 4,520 from U4c.

Using the U4b assembly and protocol, the ten warm bolt edits took a median of 4.55 ms on Windows and 57.46 ms in the PWA. Including the additional frame took 7.32 and 84.49 ms. Median frame costs were 2.32 ms CPU and 1.51 ms GPU on Windows, 12.65 ms CPU and 2.74 ms GPU in the PWA. Undo and Redo restored 876 and 340 triangles in both. These are command and queue timings.

## U4c Surface planning and imports

[Paired delivery](https://github.com/mozg4D/frame/tree/85a08850853ce78a1da914f52539030224621a3c) · [Evidence](evidence/U4c.json) · Version `2026 29 dec 16:03` · Core `52740593a46c22de6d24d44e1d8ef8f21a4a56f96d9d065d9efb1b48b166f239`

- The glTF worker keeps one C++ document across external resource discovery and decode. Cancellation releases it. Shared decoding covers data URIs, sparse accessors and vertex lookup. Host adapters still own file access. Repeated prepare, cancel and finish paths ran 1,500 times without growing the WASM heap.
- CAD twist refinement and Organic digons use requested quality and available memory. The planner checks allocations before constructing a grid. WebGPU keeps navigation atlas ranges across compatible changes and skips unused tails on draws. Shape dispatch coalesces identical primitive requests during load.
- Shared texture-slot rules cover packed channels and linked alpha. Reassigning a map checks all other material properties before reuse. An imported material named Default keeps its identity. A broken image leaves the assignment intact.
- Scene Doc projects [C++ edit rules](src/scene/documentation.hpp) into the detached editor. Both hosts group adjacent typing and forward or backward deletion separately. History retains small edits by memory charge and always keeps the latest patch. Native keyboard input applies a known range directly. The window still owns IME, selections and remote patch transformation.
- Focused checks include 513 document steps in each direction, UTF-8 boundaries, six expanded creation cases, 51 import comparisons and SHA verification of the generated document policy. The shipped WASM is 5,364,879 bytes, down 13,348 bytes from U4b.

On the U4b assembly and protocol, the ten alternating bolt edits took a median of 4.56 ms on Windows and 58.44 ms in the PWA. Adding a fresh frame brought these to 7.22 and 90.42 ms. During updates, median frame times were 2.27 ms CPU and 1.52 ms GPU on Windows and 12.10 ms CPU and 2.75 ms GPU in the PWA. Both returned 876 and 340 triangles after Undo and Redo. In six paired WASM import trials the large STL took 147.74 ms against 152.69 ms in U4b. The MetalRoughSpheres GLB used 94,371,840 bytes of WASM memory against 106,430,464.

## U4b Shared document operations

[Paired delivery](https://github.com/mozg4D/frame/tree/1ded5db87cc5b6db3b608e2940d8701da0d0929a) · [Evidence](evidence/U4b.json) · Version `2026 29 dec 15:37` · Core `0ff57a2d512e04a87642ac085f1f180bc2a6bb80e9570409494db78d7c811c1c`

### Ownership

* The shared hierarchy planner computes generator placement, source frames, ordering and adoption in batches. A generator at 300 mm taking an input at 120 mm retains its authored origin on both hosts. Input world frames survive Undo and Redo. In a WASM microbenchmark with 1,000 inputs and 128 shared ancestors, placement took 2.56 ms compared with 176.8 ms before batching. The single-input case with one ancestor grew from 5 to 11 microseconds.
* Both browsers project hierarchy order, visibility and focus through C++. Selection reveals the active row, opening ancestors and scrolling into view on a repeated click. The journal retires entries by retained bytes on both branches. UI snapshots and GPU leases still belong to their respective hosts.
* FrameValue wire operations come from [one definition](src/core/frame_value_wire.hpp) including the pre-WASM and worker readers. Container traversal, string interning and allocation remain local. Native commands bind typed results and references, retaining requested paths for later batch operations. Public JSON, HASH and external program envelopes are unchanged.
* Scene Control panels, event routing and command adapters reuse the same embedded scripts. WebView2 and browser windows retain their own startup and transport. HASH camera modes, units and field of view round-trip across hosts. Checked expansion and resource budgets replace fixed counts for affected geometry, animation, author data, programs, palette slots and file paths.
* Geometry uses common incidence and orientation decisions. Consistently wound surfaces and reversed faces now shade alike in the winding regression. Authored bump remains visible. Studio lighting, material slot lookup and GPU upload reuse address dark surfaces, masked parts and large assemblies. WebGPU packs draw uniforms into pages. DX12 replaces changed mesh ranges and invalidates acceleration structures on geometry changes.

### Checks

The release check runs `native/build-pair.cmd`, the shared command matrix and the live registry and link audit. Targeted cases include `generator/input-frames`, `generator/long-bevel`, `mesh/winding`, `materials/mask-`, `programs/events`, `animation/expanded-`, `objectReveal` and cross-host history. Separate checks exercised 504 chronological edits, 65,540 hierarchy rows, high material slots, deep metadata, a 2,001-pose inverse solve and reflected clearance. A small colored material sample still differed by up to 4/255 between path tracers. Neutral fallback after removal matched on the sampled pixels.

On a private 1,339-object assembly (562 Instances, 42 bolts), both hosts reported all bounds and zero build errors. An M3 x 10 edit alternated DIN 912 and DIN 7985 H through `scene.update`. The table gives medians of ten alternations after two warm-ups on the same RTX 2080 Ti, in milliseconds. The round trip adds a fresh `diagnostics.frame` call and queue waits. Neither time measures display presentation. Undo and Redo restored 876 and 340 triangles.

| Host | Update | With extra frame | Frame CPU | Frame GPU | Idle CPU | Idle GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows DX12 | 4.35 | 6.94 | 2.25 | 1.52 | 1.74 | 1.47 |
| PWA WebGPU, DPR 1 | 62.23 | 99.54 | 12.70 | 2.74 | 11.90 | 2.72 |

The inventory identifies 67 shared decisions, 37 operations with additional host logic and eight adapter categories. Both live registries expose the same 153 command names. Keep the four native parameter extensions documented in the plan.

The previous WASM weighed 5,310,394 bytes. This version adds 67,833 bytes to reach 5,378,227 bytes. These measurements cover the targeted release, without a claim of complete document ownership, general pixel equivalence, physical input coverage, or fresh 100M-triangle results.

## U4a Triangle reduction and DX12 meshlets

[Paired delivery](https://github.com/mozg4D/frame/tree/39d60c1280ef88a827e57e770f75e5a97a24005c) · [Evidence](evidence/U4a.json) · Version `2026 29 dec 02:45` · Core `1371a6a9e35a6e44713b322e45cffb6e73014a9e1a82338b1b87bceb4a63b8b2`

[Triangle reduction](src/geometry/retopology.cpp) reuses the editor's quadric error calculation. Both the small Solid silhouette and the initial Quad Patch surface retain original vertices during reduction. The patch solver then fits the cage against the full source BVH. Its cell count is a target. In a 64-cell Organic conversion the 32-segment cylinder produced 64 cells and the 128 × 24 torus knot produced 98. Collapses that would fold triangles or break connectivity can leave a denser cage. Regenerating a tag can change the fitted cage.

[DX12 packing](src/geometry/canonical_mesh.cpp) and Unite share [triangle adjacency](src/geometry/triangle_rings.hpp). Each exact triangle carries its source ID, corner order, edge flags, curvature mask and material slot. Previously two faces with identical indices could resolve to the same ID. The desktop can append up to two meshlets for a small Solid proxy. WebGPU keeps indexed drawing and Fast Patch LOD. The browser has no mesh shader packing step or live Quad Patch tag solver. This change adds no browser API, polygon copy or document field.

[The preceding build](https://github.com/mozg4D/frame/tree/3e91c591271a746a80dd19b78397029e345b12ec) required an external checkout for three CMake targets and the portable CI job. All three now build from Frame geometry sources. The final desktop map contains the reducer and packer. The WASM linker removes these unused entry points. Both runtimes use the shared adjacency in Unite.

Five CPU suites passed 75,339 assertions. A separate check with random seed 7303 exercised 71,019 triangles in 300 meshes with coincident faces, split rows and degenerate triangles. With 64 requested cells and Organic subdivision 4, mean sampled distance from the torus knot to its fitted surface fell from 7.07% to 5.52% of the source bounding sphere diameter. The corresponding cylinder sample fell from 0.16% to 0.13%. These centroid samples do not bound the maximum surface error.

The paired release tests passed on an RTX 2080 Ti at DPR 1, including hardware WebGPU and DX12, reciprocal HASH, Undo and Redo, Unite, command contracts, Atomic and standalone export. The DX12 in-place mesh and Unite tests passed 69 assertions. **Open DX12 issue.** In `Phase4WorklistPaging`, SolidIsoparms and SolidWire each differed from the single-page pass on 53 pixels with a maximum channel difference of 5 against a tolerance of 1. Both packers reproduced this with the same renderer. Removing the glass instances eliminated the pixel difference in both controls. Picking matched in every mode. Physical input and DPR 2 remain unverified.

Both live registries still expose 153 commands with the four previously recorded argument differences. All 280 Frame exports remain. The verified EXE shrank by 50,230 bytes, WASM grew by 352 bytes and the standalone HTML grew by 12 bytes. No shell size change.

| Local CPU measurement | Previous | U4a |
| --- | ---: | ---: |
| Build meshlets and silhouette, 256 × 256 plane | 179.41 ms | 97.20 ms |
| Build meshlets and silhouette, 384 × 192 sphere | 275.45 ms | 151.14 ms |
| Quad Patch topology, torus knot | 4.02 ms | 4.96 ms |
| Peak process working set in the CPU comparison | 50.13 MiB | 39.02 MiB |

MSVC release medians followed one warm-up and seven plane and sphere samples or 17 torus knot samples per build. The knot retained 40 base triangles and yielded 98 cells. The previous counts were 13 and 35. Its topology step took longer. Peak working set includes the comparison process and all fixtures.

| DX12 Solid with LOD at 1440 × 860 | Previous CPU submit / GPU frame | U4a CPU submit / GPU frame |
| --- | ---: | ---: |
| 500,000 objects, 90 frames | 0.847 / 0.803 ms | 0.815 / 0.770 ms |
| [Forest](../tests/scenes/forest-100m.hash), 60 static frames | 1.267 / 1.228 ms | 1.114 / 1.074 ms |

These are the medians of three runs per binary with the order reversed for the middle pair. The forest loaded 60,026 instances. Distant foliage keeps entire disconnected pieces at the bounds and favors larger surface area per vertex for the rest. The oak used two groups and 92 triangles from 1,668. The previous proxy used three groups and 55 triangles. The scene went from 180,076 to 120,051 visible groups. These timings describe the two measured views.

## U3bh cleanup

[Paired delivery](https://github.com/mozg4D/frame/tree/9a49e448b9863ab160a0f92c26146f5744743aff) · [Evidence](evidence/U3bh-cleanup.json) · Version `2026 29 dec 01:23` · Core `67496b89e23fa24d9f1b508310c639395db0f21040c05d846a0cd83233483096`

Native transform set and apply share measurement, validation and Undo records. Both JS hosts use the loader's spline report decoder. The loader writes static and swept clearance packets through one helper. The two live registries still expose 153 commands each with four known argument differences. The link maps match the shipped EXE code and WASM. All 280 Frame exports remain.

The desktop matched U3bh across 38 transform steps including 12 history steps. Sixteen focused native suites passed 8,501 assertions. On an RTX 2080 Ti at DPR 1, hardware checks covered Fast Patch, camera rendering, file operations, animation, materials, Atomic and standalone export from both hosts. Across 55 frames in `perspectiveClippingBrowser` and `splinePaletteBrowser`, median CPU and GPU times were 0.90 and 0.021 ms. These small fixtures establish no large-scene speedup. Physical input and DPR 2 remain unverified.

The four frozen zoo fixtures match U3bh byte for byte. See [scene recipes](../tests/scenes/README.md#local-inputs-and-generated-scenes) for the shared image records and separate generated outputs.

## U3bh Typed command input and document replies

[Paired delivery](https://github.com/mozg4D/frame/tree/1a997a825361f956163e033f379ed053b910ee0b) · [Evidence](evidence/U3bh.json) · Source `33676a34` · Version `2026 28 dec 21:01` · Core `a5f59db744dd092fa42d75c632e92ad42e59640ae9369b8426c2a65de5661e10`

The desktop decodes external requests into FrameValue once. Plugins and nested commands borrow input. Seven Scene Doc handlers bind typed results, including isolated UTF-16 units in batch references. Material parameters and analytic collider coordinates survive edits, history and HASH. Convert authored millimetres only in solver scratch. Other handlers still parse replies. Both hosts retain document writers.

The release includes Windows idle and hover changes through `c61f2d63`. Both EXEs passed 15 idle intervals with zero measured GPU time. Check positive feedback within 500 ms by polling GPU counters after one input. The old test sampled once near 140 ms and failed on both builds. Hardware checks used a private Windows desktop and headless WebGPU on RTX 2080 Ti, DPR 1. Physical input and DPR 2 remain unverified.

Against U3bg, median desktop time for an attributed 4,096-number edit fell from 23.55 to 4.41 ms, retries from 12.92 to 1.84 ms. Initial browser medians were 4.65 and 4.95 ms. Four more launches per build gave 4.80 and 4.70 ms. Eight browser calls removed eight JSON encodes and reduced sampled allocations from about 18.8 to 13.5 MB. Sampled private memory ranged from 550 to 619 MiB in the initial browser comparison and 439 to 455 MiB on desktop.

Byte changes since U3bg were +1,693 application JS, +541 common C++, −2,638 desktop C++, +4,864 headers, unchanged WASM adapter and WASM size, +880 standalone HTML and +6,782 EXE. The Windows fixes account for 3,584 of those EXE bytes. See [the plan](../UNIFIED_CORE_PLAN.md) for remaining ownership work.

## Windows idle and pointer checks

After the release build, run `python tests/native-idle.py` at DPR 1 on a private desktop. The test covers idle intervals after Save and file polling, Hub inspection, hover, selection, playback, zoom and Render. Changed highlights must still produce feedback. The [Windows measurements](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/native/WEB_SYNC.md#2026-12-28--windows-pointer-motion) record the earlier and updated GPU work.

## Shared file and shader contracts

- Use [hash_codec.hpp](src/io/hash_codec.hpp) and `FrameHash` in [index.html](../index.html) for record types, flags, property keys and chunk sizes. Each little-endian header contains a 16-bit encoding, a 16-byte XOR address and a 64-bit payload length. Preserve Float64 authored frames and binary FrameValue data. Verify both transfer directions with [web-sync-contract](../tests/web-sync-contract.mjs) and the [release pair](../tests/runtime-pair.mjs).
- Edit shared shader sources under [shaders/shared](shaders/shared). Update the embedded WGSL with `node tools/sync-slang-wgsl.mjs --write` and verify it with `node tools/sync-slang-wgsl.mjs --check`. The hardware rendering checks remain separate.
