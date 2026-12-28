# Frame cross-host verification

Use the [unified core plan](../UNIFIED_CORE_PLAN.md) for ownership, open work and acceptance criteria. The [earlier sync log](https://github.com/mozg4D/frame/blob/38b61e421742d13dc57330692f6a157432fa7efe/native/WEB_SYNC.md) and [original receipts](https://github.com/mozg4D/frame/tree/38b61e421742d13dc57330692f6a157432fa7efe/native/evidence) preserve earlier builds, benchmark methods and investigations.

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
