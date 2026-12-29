# Frame cross-host verification

Use the [unified core plan](../UNIFIED_CORE_PLAN.md) for ownership, open work and acceptance criteria. The [earlier sync log](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/native/WEB_SYNC.md) and [original receipts](https://github.com/mozg4D/frame/tree/38b61e421742d13dc57330692f6a157432fa7efe/native/evidence) preserve earlier builds, benchmark methods and investigations.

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
