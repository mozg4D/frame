# Frame W3H — Visual E2E harness and release readiness

## Decision and evidence boundary

**The audited revision is not yet qualified for a standalone Windows + RTX and Web/PWA release.** There is useful positive evidence in the checked-in executable and resource tree, but there are concrete packaging/update defects and no Windows GPU execution evidence from this Linux session.

- Audited baseline: `a6b365c1505aebabcc9f8ff6a05c0c6791ab2a0a` (`origin/main` when this task began), 2026-12-05.
- Task files: `tests/pro-w3h-visual-e2e-harness.mjs` and this report. Application code, build configuration, deployed artifacts and existing tests are unchanged.
- A successful harness `--dry-run` qualifies its CPU checks and test orchestration. It does **not** qualify DX12, DXR, DLSS-RR, WebGPU, rendered pixels, cold Windows startup, DPI or performance.
- Source findings below identify the observed implementation. Historical numbers in `native/ROADMAP.md` are not new measurements or a substitute for testing the exact release bytes.

## Reproducible entry points

Run from the repository root with Node.js 24 and the existing dependencies from `npm ci` for a browser run. The dry run must not require Playwright, Chrome or a GPU.

```sh
node --check tests/pro-w3h-visual-e2e-harness.mjs
node tests/pro-w3h-visual-e2e-harness.mjs --dry-run
node tests/pro-w3h-visual-e2e-harness.mjs --mode=native
node tests/pro-w3h-visual-e2e-harness.mjs --mode=web
node tests/pro-w3h-visual-e2e-harness.mjs --mode=all
node tests/pro-w3h-visual-e2e-harness.mjs --help
```

Native and combined runs need a physical Windows RTX machine. Use the existing `native/build.cmd RelWithDebInfo` build for a development-runtime test, and independently test the checked-in release `Frame.exe`. A successful development build with adjacent DLLs is not evidence that copying only `Frame.exe` works.

For a first Windows calibration, explicitly select the three required fixtures. For the release matrix, omit all `--scene` options. Both commands below are single-line PowerShell commands, run from the repository root:

```powershell
node tests/pro-w3h-visual-e2e-harness.mjs --mode=all --scene=models/car.hash --scene=tests/scenes/october26-cube.hash --scene=tests/scenes/spline-surface-zoo.hash --out="C:/Frame results"
node tests/pro-w3h-visual-e2e-harness.mjs --mode=all --native="native/build/RelWithDebInfo/frame_native.exe" --standalone="Frame.exe" --browser="C:/Program Files/Google/Chrome/Application/chrome.exe" --out="C:/Frame results"
```

`--native` defaults to `FRAME_NATIVE_DESKTOP`, then the development executable, then root `Frame.exe`; `--standalone` independently defaults to root `Frame.exe`. Chrome defaults to `FRAME_BROWSER` or Playwright's installed Chrome channel. `--headed` shows the harness-owned browser. The browser never attaches to an existing user profile. The executable is launched with an argument array and `shell:false`, including paths containing spaces or Cyrillic.

`--timeout-ms` defaults to 180,000 for each native process and each Web load/mode/pane; cleanup has its own bounded watchdog. Heavy fixtures can require a larger value. `--frames=90` fixes native capture/benchmark length, with at least 30 allowed; benchmark averages exclude the first 15 frames. `--native-size=1440x860` declares the expected physical benchmark extent and does not resize the native window. A 200% Windows desktop can produce 2880x1720 physical pixels; declare that extent and calibrate corresponding budgets. `--web-size=1440x860` is the CSS browser window at DPR 1; the actual viewport texture extent is also recorded.

Each live invocation creates a new run directory containing `report.json`, source/fixture/executable identities, observations, command arguments, process stdout/stderr and PNGs. All normal native runs use a private `LOCALAPPDATA`/TEMP beneath that directory, including MRU and extracted resources. Each cold test uses its own additional empty bin/CWD/cache/temp directories and copies only the executable. It removes that owned temporary tree after retaining the extraction inventory and capture evidence. Timeouts and interrupts terminate owned process trees; unresolved cleanup prevents another hardware launch. Exit codes are **0 PASS, 1 FAIL, 2 BLOCKED, 130 INTERRUPTED**. An absent capability or measurement cannot become a successful fallback result.

### Implemented matrix and visual oracles

The audited checkout discovers **35 HASH fixtures / 62,740,493 bytes**, comprising 7 stock models and 28 test scenes. Recursive discovery automatically adds future `tests/scenes/pro-*.hash` files; none are present at this baseline. The three required fixtures are mandatory in the default discovery run. An explicitly selected subset is identified in the report and is not the full release matrix.

At this revision the plan has **280 scene-mode captures per engine** (35 x 8). Native adds 70 independent scene-background controls, 3 empty-scene captures (Solid, Render, repeated Render), 6 stress benchmarks and 2 single-file cold starts: **361 native process captures**. Web adds a separate background control for each fixture, per-pane Quad geometry/background readbacks and the same three empty-scene controls. Large engineering, forest and atomic fixtures remain in the default inventory; the harness does not silently omit them. Unsupported content must fail or be explicitly classified, rather than passing on a grid-only image.

Implementation references are the corresponding functions in `tests/pro-w3h-visual-e2e-harness.mjs`:

- `decodePng`, `imageProblems` and `diffImages` validate bounded PNG decoding, CRCs, row filters, dimensions, opacity, nonconstant imagery and suspicious corruption patterns. Empty scenes have an explicit uniform-background exception. Native empty Render must match independently cleared empty Solid and a repeated Render capture, with the expected neutral clear dominating the image.
- `overlayDifference` derives line support from an independently captured wire-only image minus its background, dilates that mask by two physical pixels and permits **zero** changed pixels outside it (channel delta threshold 4). This tests Solid + Wire/Isoparms against Solid and Render overlays against Render; it does not pretend that removing filled surfaces leaves the interior unchanged. Background controls preserve the camera, origin and grid. Native visual pairs use `--dlss-off` for repeatable progressive samples; independent Render benchmark/cold cases require actual DLSS-RR.
- `nativeCapture` validates the real API batch receipt even if the process exits 0, including layout, loaded content and empty/isolation state. `imageComparisons` checks Quad panel validity and geometry signal against a Quad background; a legitimate planar edge-on orthographic view is not required to invent visible surface area. The Web runner additionally validates four real nonoverlapping view regions, visible view indices, a shared GPU device and independent per-pane GPU readbacks.
- `webFixture` observes `console.error`, `pageerror`, failed HTTP requests, WebGPU uncaptured errors, captured error scopes and device loss. It requires the actual successful WASM response with matching SHA-256/MIME, plus `frameAI` WASM readiness, ABI 1, null error and memory. It verifies the active WebGPU adapter against CDP GPU identity, rejecting software, non-RTX and ambiguous inactive-RTX substitutions.
- Web image checks use the renderer's final GPU color texture, including render overlays, and save a separate presented viewport screenshot. Twenty-five sampled HDR texels must be finite. The runner pauses animation, temporarily selects drawable owners for framing, clears selection and pins full patch LOD so camera settling or HUD changes cannot explain line differences. An authored render sample target above 64 is capped to 64 through the API and recorded as an in-memory override; source fixtures are not saved. An enabled animated camera remains authoritative.

`runWeb` creates a fresh browser context with service workers blocked to qualify the current online asset bytes. **This is deliberately not the PWA upgrade/offline acceptance test.** The separate cache-generation checklist below remains open.

### Performance budgets and cross-engine comparison

The default absolute ceilings are provisional smoke gates, **not measured RTX regression baselines**:

| Workload | Solid GPU / CPU submit maximum (ms) | Render GPU / CPU submit maximum (ms) | Minimum post-frustum Hi-Z cull |
| --- | ---: | ---: | ---: |
| 10,000 instances | 16.67 / 16.67 | 50 / 33.34 | 0.1% |
| 100,000 instances | 33.34 / 33.34 | 100 / 50 | 0.1% |
| 500,000 instances | 66.67 / 50 | 200 / 100 | 0.1% |

Native requires finite positive timings and internally consistent instance/culling telemetry. Its RTX, DXR 1.1, mesh-shader and enhanced-barrier checks are independent of timing. Render benchmarks and cold starts require active DXR **and** active DLSS-RR; advertised support alone is insufficient. Hi-Z derivation applies only to the opaque stress population and is not applied to transparent stock-car cold tests.

Web defaults to 100 ms CPU p95 and 100 ms GPU. Raster GPU p95 uses five fresh timestamped frames. For converged Render, the application retains the last path-tracer GPU dispatch time: the report explicitly records `cpu-p95-presentations;gpu-last-pathtracer-dispatch`, with no claim of five independent GPU samples. Queue wall-clock duration cannot substitute for GPU timestamps. These workloads are not numerically interchangeable with native CPU submit means.

`--budgets=PATH.json` accepts the complete validated schema printed in the dry-run plan. After obtaining an accepted real hardware report, use `--baseline=PATH/report.json` for the additional relative gate (default maximum regression **25%**). It rejects dry-run/failed baselines and incompatible GPU, dimensions, fixture bytes, workload/statistic, native frame count or browser window/DPR. Without a baseline, relative performance is explicitly `UNCALIBRATED`; only absolute smoke ceilings were checked.

In `--mode=all`, `compareScenes` compares loaded owner count, GUID identity, type, hierarchy, name, visibility/enabled state and world translation (native metres converted to Web millimetres). Translation tolerance accounts for native JSON's six significant digits. Plain-mesh triangle counts must match; generated tessellation counts are reported with their differing definitions. Native `scene.inspect` limits detailed records and its summed mesh statistics to 512 owners. Larger scenes therefore carry an explicit incomplete-inventory limitation while checking the full owner count and available records. The report must not imply a complete GUID or triangle comparison beyond that limit, identical pixel colors or a meaningful Native/Web GPU speed ratio.

### Native CLI contracts which the harness must respect

The authoritative parser is `native/src/app_frame/main.cpp`, `main`, around lines 771–829; initial shading selection is around 4039–4052.

| Logical case | Native arguments | Meaning |
| --- | --- | --- |
| Solid | `--solid` | Filled raster surface, lines off. |
| Wire | `--wire` | Wire-only; filled surfaces are removed. |
| Solid + Wire | `--solid-wire` | Correct raster baseline pair for testing changes only near lines. |
| Isoparms | `--isoparms` | Native `SolidIsoparms`, not the web line-only `isoparms` mode. |
| Render | `--render` | Path-traced surface. |
| Render + Wire | `--render --render-wire` | Include `--render` so screenshot startup does not skip Streamline. |
| Render + Isoparms | `--render --render-iso` | Actual native spelling is `--render-iso`; `--render-isoparms` is not recognized. |
| Quad | `--quad --solid` | Four projections: Perspective, Top, Right, Front. |

Unknown CLI switches are silently ignored in the current parser. Passing the requested logical spelling `--render-isoparms` through unchanged would produce a false coverage claim. Comparing wire-only to Solid cannot legitimately require unchanged surface interiors. Test Solid + Wire against Solid for that property, while retaining the separate wire-only screenshot case.

`--count=0` is not an empty-scene contract: the procedural benchmark builder still creates its hero object. The empty Render case must load an actual empty HASH or clear the native scene through the real API. Rendering must be observed after the empty replacement settles.

Benchmark output (`main.cpp`, around 8029–8065) reports average GPU frame milliseconds, average CPU submit milliseconds, P1/P2 counts, occluded retests, visible meshlets, and an active DXR/denoiser footer. CPU submit time is not total application latency. For the opaque static-camera benchmark, actual Hi-Z rejection among post-frustum candidates can be derived as:

```text
100 * (OccludedRetest - P2) / (P1 + OccludedRetest)
```

The denominator must be positive and the counts internally valid. `100 * (1 - drawn / total instances)` includes frustum rejection and must not be labeled Hi-Z culling. See `native/shaders/cull_instances.slang`, the frustum return before the Hi-Z test and the occluded/P1 counters. The current effective `render.inspect` registration does not expose a complete culling or Streamline report; benchmark and startup logs are the applicable evidence.

## Static artifact checks performed in Linux

These are direct reads of the audited bytes, not Windows execution. The PE import directory was inspected with `objdump -p Frame.exe`. Its `RT_RCDATA` / ID 101 resource was parsed, all FRMB table entries decompressed, and embedded model/texture bytes compared to their repository counterparts. A bounded resource inventory followed the service-worker CORE list, web texture list, stock model variants, plugin catalogue/module/icon/declared-asset paths and icon catalogue. The shipped WASM was validated, compiled and instantiated in Node with its expected host imports.

| Artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `Frame.exe` | 11,121,152 | `0078cd7824cc592011237c53a81eef2dab19ac7b509c1817c7ec1644ae249e1a` |
| `index.html` | 4,872,977 | `89bb427ac60c6bcddede1a1cc746bbba79f1372232609ffc7af262c8fa5acdfa` |
| `wasm/frame-core.wasm` | 2,137,299 | `37b09c0b732863e696327994f594224a69b7c1f5d517ebd168a737add7da5d91` |
| `frame-sw.js` | 6,021 | `0f625e13c15fc7eaf7b86c8893d61217cc6d43120ed63dc00069cfcc54d9bd97` |
| `manifest.webmanifest` | 1,017 | `559e7983065c91ea100ff747196860c0e2407af4f26f58ae8e3ef06ce48a68be` |

Observed results:

- The shipped PE imports only Windows system libraries. No `VCRUNTIME*`, `MSVCP*`, `ucrtbase.dll` or `WinPixEventRuntime.dll` import was found. This supports CRT independence for these exact executable bytes; it does not prove that the default rebuild will have the same dependencies.
- FRMB contains **76 entries**: 35 DXIL shaders, 2 Agility DLLs, 7 HASH stock models and 32 WebP textures. The resource is 4,706,949 bytes compressed, 9,667,726 bytes uncompressed. The only embedded DLLs are `D3D12/D3D12Core.dll` and `D3D12/D3D12StateObjectCompiler.dll`.
- All **39 embedded model and texture payloads** exactly match the checked-in assets. No Streamline, plugin manifest/module, `index.html` or WASM entry exists in the bundle.
- All **84 enumerated local web resource paths** exist, including 9 service-worker CORE entries, the 32 built-in textures and all 11 plugin catalogue entries and their declared dependencies. This is a check of that explicit graph, not proof about arbitrary program-generated URLs, linked user files or every plugin execution path.
- No external runtime `<script src=...>` tag was found in the application source. Plugins still load their local ES modules dynamically.
- The WASM validates and compiles in Node, exports 48 symbols, initializes with ABI version 1 and 16,777,216 bytes of memory. Browser download MIME, adapter acquisition, worker transfer and GPU rendering remain separate checks.
- HTML and service-worker labels currently both equal `2026 05 dec 05:26`. Equality alone does not establish version coherence; the unchanged-label WASM update defect below is significant.

## Native standalone audit

### CRT and build reproducibility — release gate open

`native/CMakeLists.txt:5–8` defines `FRAME_STATIC_CRT` with default **OFF** and selects `MultiThreaded` / `MultiThreadedDebug` only when explicitly enabled. `native/build.cmd:12–16` passes no `FRAME_STATIC_CRT` setting. The default build therefore does not guarantee `/MT`, even though the audited root `Frame.exe` has no dynamic CRT import.

Before publishing a rebuilt single-file executable, configure the release build with `-DFRAME_STATIC_CRT=ON`, inspect the final PE imports including indirect bundled DLL dependencies, and preserve the build recipe and artifact hash. A developer machine with the VC runtime installed can conceal a packaging defect. The copied-executable cold test also needs a clean target installation or an import-table gate; merely changing the working directory cannot remove globally installed runtimes.

### Embedded resources and cold launch — partial positive evidence

`native/cmake/pack_bundle.py`, `main` (around 119–175), deterministically packs DXIL, the two Agility runtime DLLs, every top-level `models/*.hash` and top-level image under `textures/`. `native/src/gpu/embedded_bundle.cpp` owns resource lookup, gzip decoding, a bundle-content-derived cache key, atomic sibling-temp extraction and a fallback relaunch. `Dx12Context::loadShaderBinary` (`native/src/gpu/dx12_context.cpp:802–820`) tries disk shaders first and then `shaders/<filename>` inside the executable. Stock and texture lookup include `embeddedAssetsDir` (`main.cpp`, `findStockFile`, around 2392–2403, and texture candidates around 4061–4073).

The architecture can run with only an executable plus its self-extracted cache; the cache is a deliberate runtime dependency, not an adjacent release file. A useful cold test copies **only** the executable, supplies an unrelated empty CWD, and gives it a new temporary `LOCALAPPDATA`/TEMP root. Reusing the normal user's cache would not test extraction. Keep the test's screenshots, arguments, full logs, exit status, runtime-cache manifest and executable hash together. Do not erase the user's real cache.

Remaining packaging gaps:

- Python discovery is `QUIET` and conditional (`native/CMakeLists.txt:368–391`). Missing Python silently builds an executable without the resource bundle. A release packaging target should fail if the required bundler or mandatory entries are absent.
- Bundle build dependencies include shaders, packer and Agility DLLs, but not stock model/texture inputs (`CMakeLists.txt:382–385`). An incremental asset-only change can leave an old bundle. Require declared asset dependencies or a clean deterministic packaging step.
- `extractEntryIfNeeded` trusts an existing extracted file with matching size (`embedded_bundle.cpp:113–119`) and `ensureEmbeddedAssets` ignores individual extraction results (`335–340`). Partial/unwritable/corrupt caches require explicit fault tests; these code paths do not prove automatic recovery.
- Disk and fixed developer-folder candidates precede or supplement embedded assets (`findStockFile`, texture candidates). A passing run on a workstation containing `c:/Framge_gimini` can mask a missing asset. Compare extracted bytes and include a clean-machine test before claiming autonomy.

### Agility 621 and Unicode paths — hardware qualification required

`FRAME_EXPORT_DX12_AGILITY_SDK()` (`native/src/gpu/dx12_context.hpp`, used by `main.cpp:57`) declares version 621. With no adjacent `D3D12/`, `ensureEmbeddedAgilitySdk` extracts the DLLs under a versioned per-user cache. Newer SDK configuration support uses `CreateDeviceFactory(621, ...)`; the fallback copies/relaunches the executable beside the cached SDK and forwards command arguments, CWD and inherited handles (`embedded_bundle.cpp:181–315`).

There is a real wide-path implementation: command line acquisition uses `GetCommandLineW`, file arguments use UTF-8 conversion followed by `pathFromUtf8`, file/extraction APIs use `std::filesystem::path` and wide Win32 functions, and the fallback uses `CreateProcessW`. These are positive source checks, not a Unicode execution result.

Two boundaries still require testing:

- The executable and cache paths use fixed `MAX_PATH` buffers without complete truncation handling (`main.cpp:832–835`, `embedded_bundle.cpp:99–110`). Long-path support is not established by this task.
- The DeviceFactory path attempts a short path, then converts it with `CP_ACP` (`dx12_context.cpp:161–171`). Test a Cyrillic cache path on an English/non-Cyrillic system locale with 8.3 short names unavailable; the lossless wide command-line path does not prove this SDK-path conversion works.

At minimum run executable directory, independent CWD, input/output path and cache root through spaces + Cyrillic. Include Win10 fallback and a supported Win11 DeviceFactory path, plus two simultaneous first launches to exercise extraction. Close all test processes after the bounded timeout, including fallback children.

### Streamline and DLSS-RR — definite single-file packaging gap

`frame_deploy_runtime_dlls` (`native/CMakeLists.txt:337–362`) copies Streamline and NGX DLLs beside development executables. The packer does not embed them. `StreamlineBridge::initEarly` (`native/src/gpu/streamline_bridge.cpp:103–121`) searches exactly `pluginDir/sl.interposer.dll`, checks its signature and loads it; `main.cpp:870` supplies `exeDir`.

Consequently, a truly single-file `Frame.exe` launch has no bundled Streamline implementation and reports fallback. Progressive DXR may remain usable, but that is not a successful DLSS-RR qualification. For an advertised standalone DLSS-RR release, bundle/extract and resolve the complete signed dependency set, or explicitly distribute the required adjacent runtime files and change the single-file claim. Record detected support **and actual active denoiser**; RTX adapter identity alone is insufficient.

### DPI 100–200% — implemented, not executed here

`Win32Window::initProcessDpiAwareness` selects per-monitor-v2 awareness. `create` scales requested DIPs and uses `AdjustWindowRectExForDpi` and `GetDpiForWindow`; `WM_DPICHANGED` applies the suggested rectangle (`native/src/gpu/win32_window.cpp:17–18, 49–85, 493–501`). Main and detached UI use the observed DPI scale (`main.cpp`, `uiState.osDpiScale` / `effUiScale`).

Acceptance still needs real 100%, 125%, 150%, 175% and 200% Windows display scaling, movement between mixed-DPI monitors, resize/minimize/restore, quad splitters, popup/tool windows, field editing, selection and gizmo hit regions. PNG dimensions must be evaluated in physical pixels. Browser `deviceScaleFactor` is not a substitute for the Win32 path. The default web matrix stays DPR 1; optional high-DPI evidence must be explicitly identified.

### Crash resistance and diagnostics — bounded smoke coverage only

Hardware capability checks return an error for missing DX12 mesh-shader/enhanced-barrier support, with startup diagnostics and a dialog (`dx12_context.cpp:241–319`, `main.cpp:873–898`). Software adapters are excluded. DRED breadcrumbs/page faults are enabled, and debug-layer messages can be routed to stderr (`dx12_context.cpp:212–219, 322–338`).

The implementation still aborts on checked failed HRESULTs and missing shaders (`checkHr`, `loadShaderBinary`). The inspected desktop entry has no top-level exception handler or device-lost recovery path. Startup dialogs can block unattended capture, which is why the harness needs a watchdog and process-tree cleanup. A capture that exits normally does not prove resilience to VRAM exhaustion, GPU reset, invalid user assets, write-denied cache, sleep/wake or driver removal. Those are release checks for any broad crash-resistance claim, with the original error preserved instead of accepting a fallback frame.

### Broader standalone feature dependencies

Two source findings limit a claim that the one-file build includes all web product functionality:

- `PluginHost::discover` searches `<id>/manifest.json` (`native/src/editor/plugin_host.cpp:216–230`); the checked-in web catalogue lists 11 `<id>/plugin.json` files. Native discovery also depends on external plugin directories (`main.cpp:950–954`), and the executable bundle has none. Do not treat the web catalogue as an embedded/native-executable plugin implementation.
- `exportSceneToHtmlPlayerBytes` searches CWD-relative `index.html` and a fixed developer path (`native/src/io/extra_io.cpp:2796–2808`). When absent it falls back to a simplified sampled-polygon canvas (`2932` onward), rather than the complete Frame WebGPU Player. Neither the HTML shell nor its runtime resources are in FRMB. Qualify or fix this before advertising full standalone HTML Player parity; an ordinary scene screenshot will not expose it.

## Web / GitHub Pages audit

### Files, relative paths and WASM — local graph passes, deployment open

The root document is approximately 4.65 MiB uncompressed; WASM is approximately 2.04 MiB. Relative `./` manifest/icon links, `wasm/frame-core.wasm`, `plugins/` and `textures/` support a project subpath rather than requiring a site-root deployment. The manifest uses `id`, `scope` and `start_url` equal to `./`. Plugin resolution validates origin and containment under `plugins/` (`index.html`, `FramePlugins.local`/`manifest`/`catalogue`, around 20065–20076). The bounded 84-path inventory above has no missing files.

`FrameWasmCore.init` fetches the actual binary, uses streaming compilation for `application/wasm`, falls back to array-buffer compilation, instantiates expected imports and exposes readiness/error/ABI/memory/counters through diagnostics (`index.html:29605–29750`). Because load failures are caught and returned as `false`, zero console errors alone does not establish WASM availability: assert `diagnostics.frame.wasm.ready`, ABI 1, null error, positive memory and observed network/body identity.

Before release, verify the live project URL serves these exact bytes with suitable MIME, status, compression and cache behavior, including the download link to `Frame.exe`. This session has not fetched or published the live Pages deployment. Local file existence and a localhost server do not certify deployed paths or response headers. Include first load, reload under service-worker control and project-subpath URLs in the Windows acceptance run.

### PWA cache generation — release blocker

`frame-sw.js` caches WASM in CORE and uses cache-first resource handling. It checks matching HTML/version labels before completing a shell install and preserves the previous coherent shell on a failed install. The application defers reload while work is dirty or file operations are pending (`index.html`, final PWA block around 49526–49556). These are appropriate intended policies; `tests/pwa.mjs` and `tests/wasm-pwa-browser.mjs` contain existing browser regressions.

However, Git history shows the latest `index.html` **and** `frame-sw.js` change at `987439c5474e3f06d5c80257eeb5a7a6116943b1`. WASM changed subsequently at `32235a4` and `a6b365c` without changing either file. The diff from `987439c` to this baseline contains no HTML/SW change but changes WASM from 2,062,335 to 2,137,299 bytes. The earlier WASM SHA-256 was `f36a4f91af37fc750cf21462fab24d416b1b20f4b47ea026bd3ea43838a8701f`, different from the audited artifact.

An existing installation with the same worker/version can therefore retain the earlier cached WASM after the new binary is deployed. Matching current labels alone does not catch that failure. **Bump the paired HTML/SW release generation whenever the shipped WASM or cached runtime changes, then exercise an upgrade from the prior installed cache.** Verify both the loaded module identity and behavior, preserve unsaved scenes and reject deliberately mixed releases. This is a concrete release blocker, not just a missing GPU measurement.

### Offline and CSP scope

CORE installation includes the shell, WASM, manifest and icons. Plugin icons receive a best-effort warmup; plugin modules, stock models and textures are cached on use (`frame-sw.js`, `install` and `fetch`). An untouched plugin/texture/model is not promised to work on a first offline request. The source comment about ordinary model files must not be mistaken for an exclusion: the actual resource allowlist includes `models/`. Root `Frame.exe` is outside that cache allowlist and is not an offline-download guarantee.

There is no top-level editor CSP meta policy in the shipped document. The CSP string at `index.html:16471` is emitted for exported Players: it permits inline/blob code and local embedded data but blocks external network connects. These are different surfaces. Any future editor CSP must account for its inline scripts/styles, blob workers/modules and WASM compilation. Lack of a new editor policy is hardening work, not evidence that the current localhost/Pages app fails to run. The live server's response headers have not been checked here.

For offline acceptance, first populate an isolated browser profile online, confirm service-worker control and the expected generation, disconnect network, then reopen the shell and the explicitly cached scene/assets. Separately exercise a fresh offline profile and uncached resources, checking that failure is explicit and existing work remains intact. Do not report the normal online visual matrix as an offline test.

## Release blockers versus polish

### Blockers for the requested full release claims

- [ ] **B1 — Coherent Web update:** fix the unchanged-generation WASM cache issue and pass an upgrade test from `987439c`'s installed cache to the candidate bytes.
- [ ] **B2 — Standalone DLSS-RR packaging:** provide and resolve the full signed Streamline/NGX runtime in the chosen distribution; require an actual active RR result on supported RTX hardware.
- [ ] **B3 — Reproducible standalone build:** make `/MT` and the embedded bundle required for the release target, include asset dependencies, and verify final import/resource tables. The current root executable's static evidence is positive but the default recipe does not guarantee it.
- [ ] **B4 — Hardware evidence:** run native and web scene matrices on the exact candidate executable, HTML and WASM, with zero validation/page errors, valid viewport captures, empty Render, overlay locality, quad panels and 10k/100k/500k budgets. No missing capability or missing result may be counted as a pass.
- [ ] **B5 — Cold Windows launch:** copy only the release executable into a new directory, start from a separate empty CWD and fresh test cache, include spaces/Cyrillic, verify embedded stock/textures, exit cleanly, and repeat on the required Windows fallback path. Independently validate a clean system without developer-directory assistance or preinstalled optional runtime assumptions.
- [ ] **B6 — Deployed-byte verification:** fetch the actual Pages shell, SW, WASM and executable; compare identities and check MIME/status/cache behavior under the real project subpath.
- [ ] **B7 — Scope-dependent feature parity:** if the release advertises native plugin and full HTML Player parity, resolve the native plugin manifest/runtime gap and the CWD-dependent Player exporter. Otherwise state those feature limits accurately in the release scope.

### Acceptance work that cannot be replaced by this dry run

- [ ] DPI 100–200%, mixed-monitor movement, detached windows, native hit testing and resize/minimize/restore.
- [ ] GPU device loss, memory pressure, interrupted/unwritable cache extraction, simultaneous cold launches and malformed input followed by a valid load.
- [ ] Stable hardware performance baselines at a recorded resolution, DPI, GPU/driver and denoiser setting; separate first-load latency, warm CPU submit and GPU timings.
- [ ] PWA fresh/previously-cached offline states and rollback from a deliberately incomplete release.

### Polish after the above gates

- [ ] Add discoverable CLI help and reject unknown mode switches; align `--render-iso` naming with the public logical mode name.
- [ ] Improve long-path handling and SDK Unicode conversion beyond the tested short-path envelope.
- [ ] Validate cached extraction content rather than only size, surface every asset extraction failure, and retain actionable post-mortem device-loss data.
- [ ] Preserve build provenance and package hashes automatically; expose direct machine-readable culling/denoiser telemetry so logs need less interpretation.
- [ ] Consider editor CSP hardening and startup payload/compression improvements with measured impact, without breaking workers, embedded tools or offline compatibility.

## Limits of image-based qualification

PNG channels are integer values; they cannot contain IEEE NaN. Pixel checks can detect a blank frame, a suspicious constant/garbage pattern, missing content, a failed background clear or changes outside a justified line mask. They cannot prove that no shader intermediate ever became NaN or that an arbitrary attractive image is geometrically correct. Combine them with finite runtime diagnostics, validation errors and the existing targeted line/occlusion tests.

The existing `tests/surface-wire-stability-browser.mjs`, `tests/plain-polygon-lines-browser.mjs` and `tests/polygon-line-mask.mjs` test actual geometry/camera/line relationships on the real renderer, including occluders and both storage paths. Preserve their meaning; a broad product-scene matrix supplements them. A high-level histogram or Native/Web color difference is not equivalent to their exact edge/occlusion assertions.

Native and Web have different raster/path-trace implementations. Key metrics should be compared only with matching definitions, units, scene readiness and camera conditions. Record both raw values and justified tolerances. An unavailable metric is unavailable evidence, never a fabricated zero. Quad checking needs four individually valid view regions and layout evidence; four arbitrary crops of one full-screen image do not prove quad mode.

Web projection applicability uses conservative world-axis-aligned bounds projected into the current camera axes. A specially rotated planar surface can be exactly edge-on while those bounds still predict an area; that can produce a strict scene-signal failure requiring inspection of the saved pane/background pair. It does not silently qualify missing geometry. This geometric limit and the sampled HDR limit must accompany any hardware qualification claim.

## Harness validation results

Executed on Linux with **Node v24.22.3**, 2026-12-05:

| Command | Exit | Observed result |
| --- | ---: | --- |
| `node --check tests/pro-w3h-visual-e2e-harness.mjs` | 0 | Syntax passes. |
| `node tests/pro-w3h-visual-e2e-harness.mjs --dry-run` | 0 | **31 self-checks PASS**; 35-fixture launch plan; `hardwareQualification: NOT_RUN`. |
| `node tests/pro-w3h-visual-e2e-harness.mjs --mode=native --scene=tests/scenes/october26-cube.hash --out=/tmp/pro-w3h-platform-gates` | 2 | Correctly **BLOCKED** before Windows/GPU launch; JSON report written. |
| `node tests/pro-w3h-visual-e2e-harness.mjs --mode=web --scene=tests/scenes/october26-cube.hash --out=/tmp/pro-w3h-platform-gates` | 2 | Correctly **BLOCKED** before Chrome/GPU launch; JSON report written. |

The dry run exercises actual CPU code paths with both passing and deliberately failing inputs: CLI/native-argument contracts, budget validation, ten RGB/RGBA/filter PNG round trips, malformed CRC/filter/size/inflate data, flat/transparent/corrupt imagery, independent line masks and off-line changes, empty-background/Quad controls, missing/NaN/inconsistent telemetry, failed API receipts with exit 0, timestamp provenance and stale frame IDs, active RTX identity, projection applicability, Quad layout, native/Web metadata parity and baseline compatibility. It also starts a real local HTTP server to check the checked-in WASM bytes/MIME and traversal/missing-resource handling, spawns real Node child processes to check Unicode arguments/CWD/nonzero exits, tests timeout cleanup and verifies private native environment isolation. These are infrastructure checks using explicit synthetic data where a GPU would otherwise be necessary.

Windows DX12/DXR/DLSS-RR, WebGPU pixels, full matrix runtime, cold Windows startup, performance budgets and DPI remain **NOT RUN**. The current single-file executable is expected to expose the documented missing-Streamline release gate when cold RR is required; that must not be hidden by weakening the harness. No application fix, live deployment, binary rebuild or hardware qualification is claimed in this two-file change.
