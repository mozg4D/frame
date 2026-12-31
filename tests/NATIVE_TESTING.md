# Frame test environments

Run commands from the repository root with Node.js 22 or later and the pinned dependencies from `npm ci`. Follow [test scope and hardware policy](README.md). Use the affected suites at DPR 1 with core and Atomic. Run broad tests, other plugins and DPR 2 only when requested.

## Choosing a test

| What changed | First checks | What still needs hardware |
| --- | --- | --- |
| Embedded scripts and service worker | `node tests/syntax.mjs`, `node tests/runtime-pair.mjs --web-only` | Startup, update, offline use and user actions |
| C++ layout, geometry, file formats or history | Select the owning native suite and JS CPU case. Run `npm run test:wasm:matrix` or `npm run test:wasm:accel` for a changed browser interface | Rendering, picking, published buffers and real input |
| Commands and transactions | [Command catalogue](../native/src/editor/command_catalog.cpp), `node tests/command-contract.mjs` on a fresh pair | Live editor state, cancellation and replay in both hosts |
| Shader or render changes | `node tools/sync-slang-wgsl.mjs --check` and the relevant numerical contracts | DX12 and WebGPU pixels and timing on a physical adapter |
| Windows input and Browser | `node tests/viewport-gizmo-browser.mjs --headless --only=buttonRelease,objectEnable,objectBrowserMarquee` | Native input on an isolated desktop, see [host checks](../native/WEB_SYNC.md) |
| Popups and editor packaging | `node tests/documentation-cpu.mjs`, `node tools/standalone-editor.mjs --check` | `node tests/popup-packaging.mjs --headless`, `node tests/standalone-editor.mjs --binary=Frame.exe` |

Use `--only=<stage,...>` on suites that expose a stage list. Confirm that the report contains the requested stages. The browser suites start an isolated server and Chromium context. Set `FRAME_BROWSER` to an alternate Chromium executable when needed. Keep hardware probes separate from compiler and benchmark workloads.

## Portable C++ and Windows

See [native CPU tests and coverage](../native/tests/README.md) for compiler requirements, the build receipt, selecting the exact bridge and running gcov.

```sh
python3 native/tests/build_cpu.py --build-dir native/build/cpu
native/build/cpu/frame_core_tests --list
native/build/cpu/frame_core_tests --suite=SharedPwaCore
node tests/native-shared.mjs --binary=native/build/cpu/frame_core_bridge
```

On Windows use the corresponding Python launcher and the `.exe` filenames. For a development desktop build use the bundled toolchain.

```powershell
native\build.cmd RelWithDebInfo
$build = 'native/build/RelWithDebInfo'
& "$build/frame_tests.exe" --list
& "$build/frame_tests.exe" --suite=SurfaceCoverage
node tests/native-shared.mjs --desktop --binary="$build/frame_native.exe"
```

The portable bridge exercises command handling without a window. Desktop mode starts the editor with `--ai-pipe`. Check adapter output, startup diagnostics, the command receipt and the shutdown acknowledgment. A skipped or missing adapter leaves the GPU claim open. Keep plugin-specific checks separate from the core.

## Release pair

Build the optimized WASM and the Windows release from one source tree using `npm run build:pair`. This runs [the pair](runtime-pair.mjs), checks the command catalogue, packages the editor and checks the standalone application. See [build inputs and ownership](../UNIFIED_CORE_PLAN.md). The root `Frame.exe` and `Frame.html` are generated release files. Keep them out of Git.

For focused reruns use the matching executable. With `--binary` omitted, the pair runner uses the root `Frame.exe`.

| Pair option | Scope |
| --- | --- |
| `--web-only` | Embedded module, digest and source identity |
| `--artifacts-only` | Also checks the native exporter against the current shell |
| `--inventory-only` | Both live tool catalogues and explicit ungroup behavior |
| `--history-only` | Atomic history, interruption and document interchange |
| `--author-only` | Authoring and field interchange. Use `--only` for a named subset |
| `--operations-only` | Modeling, file interchange, offline Player, export, rendering and geometry operations |
| `--views-only` | Detached DX12 and WebGPU views, quad layout, focus, close and placement reuse |
| `--replicas-only` | Direct and batched occurrence reports, page boundaries, totals and transforms |
| `--camera-only` | Camera HDR exchange on hardware DXR |

For mutations compare the initial document, all published values, failed requests, Undo, Redo and the next edit. Check explicit and implicit selection, generator inputs, parent order and identifiers. Exchange binary HASH in both directions. Command schema parity alone cannot demonstrate that a shared handler performed the edit.

## Source and link inventory

Use Node, Python 3.11 or later and the pinned parsing dependencies. The current receipt is in [native/evidence/current.json](../native/evidence/current.json). Source-only verification compares the parsed checkout against that receipt.

```powershell
python -m venv native/build/inventory-env
$py = 'native/build/inventory-env/Scripts/python.exe'
& $py -m pip install -r tools/inventory/requirements.txt
& $py tools/inventory/test_inventory.py
& $py tools/inventory/report.py --source-only
```

Use maps from the exact release build. Refresh the registries after any change to the pair.

```powershell
node tests/runtime-pair.mjs --inventory-only
& $py tools/inventory/report.py --desktop native/build/ReleaseStandalone --wasm native/out/wasm-speed --check
```

For a new candidate omit `--check`, inspect the reports in `tests/results/unified-core/`, then update only the reviewed summary in `native/evidence/current.json`. Verify again with `--check` and `--source-only`. MSVC can fold helpers or change PE layout on relink. Inspect `links.sameCode` before attributing map symbols to release bytes. A pending call site requires review. An absent symbol alone does not prove dead code.

For release comparisons use the actual earlier artifacts in a separate directory. Set `FRAME_BASELINE_DIR` for `node tests/ungroup-baseline.mjs` and `node tests/ungroup-budget.mjs`. Compare identical actions, fixture hashes, render settings and device data. Report cold startup, steady-state CPU, GPU and presentation timings separately. Record allocation peaks and compressed and raw sizes.

## CI and reports

[The workflow](../.github/workflows/frame-tests.yml) builds the portable targets with coverage, checks the committed WASM against the sources, runs the CPU suites and publishes evidence. The optional Windows hardware job requires a configured physical GPU runner. Check each job status independently.

`node tests/comprehensive.mjs` accepts `--scope=js-cpu|native|cpu|hardware|all` and `--only=<id,prefix,...>`. Dependencies run with selected stages. Logs under `tests/results/comprehensive/<scope>/` are replaced on rerun. Preserve the inputs and evidence needed for comparison first. Exit codes are 0 for pass, 1 for failure and 2 for blocked. Native standalone tests return 77 for an unavailable scope.
