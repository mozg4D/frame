# Frame Automated Tests

## Default Policy

- Default scope is **core + Atomic at DPR 1** with visible stage progress and elapsed times.
- DPR 2 (`FRAME_DPR=2` or `--dpr2`) and non-Atomic plugin suites (`--plugins=<id,...>` or `--plugins=all`) are opt-in and require an explicit user request.
- Hardware WebGPU is mandatory for browser suites (no software-GPU fallback). Browser suites launch an isolated localhost server and Chromium context (`--headless` opts into headless mode; `FRAME_BROWSER` selects an alternate Chromium executable). Native pointer-lock tests always run headless so they do not capture the host OS pointer.
- Excluded stages or missing optional heavy local fixtures are reported as `skipped`, never counted as passed.

## Primary Commands

See `package.json` for focused domain scripts and [NATIVE_TESTING.md](NATIVE_TESTING.md) for portable C++, WASM, and Windows/DX12 lanes.

```powershell
npm run test:syntax        # Parse index.html script blocks + frame-sw.js and verify release stamp
npm run test:js:cpu        # Portable JS CPU & shipped WASM contract suites
npm test                   # Standard core + Atomic browser & CPU gate (DPR 1)
npm run test:stress        # Longer GPU frame-timing sample at DPR 1
npm run test:all           # Includes git-ignored large local fixtures (100M-tri HASH, 1.57M-tri STL)
npm run test:performance   # Standalone 100M-triangle shading/navigation benchmark
npm run test:atomic        # Atomic plugin physics & WebGPU suite
```

## Reports & Artifacts

- `tests/results/progress.json`: active stage heartbeat while buffered suites run.
- `tests/results/latest.json` (replaces the previous report): `index.html` SHA-256, stage assertions, load/operation latencies, CPU/GPU frame distributions, and WebGPU validation/error scopes.
- `tests/comprehensive.mjs` reuses the report directory for its scope. Preserve any run needed for comparison before starting the next run.\n- Embedded browser runner: serve the repo root and open `/tests/index.html` to run the shared `window.frameAI` suite (`tests/suite.js`) inside an iframe.

## Fixtures, Corpora & Adapters

- Doc, UV, and popup helper CPU tests extract embedded code from `index.html` via `tests/documentation-source.mjs`.
- Downloaded geometry corpora (`tests/scenes/ply/`, `obj-import/`, `print-formats/`, `svg/`, `step/`, `dxf/`) use `-text` in `.gitattributes` to preserve exact bytes and upstream license notices; refresh scripts are `tests/scenes/fetch-corpora.mjs` and `tests/step-reference.py`.
- See the [scene recipes and input requirements](scenes/README.md). The 10k zoo, 100M-triangle and material gallery tests reuse generated files under `tests/results/`. Keep the original release benchmark and STL inputs in `tests/scenes/`. The release import adapter in `file-io-browser.mjs` writes only a working copy.
- Shared C++23 WASM core (including Unite and Boolean kernels) rebuilds via `native\build-wasm.cmd` (or paired `npm run build:pair`).

## Extending Tests

1. Prefer behavioral assertions via `window.frameAI` (`tests/suite.js` or focused browser modules) and real Playwright input over brittle source-text mirrors.
2. Include completed-operation latency budgets for new interactive/geometry operations and CPU/GPU frame timings for rendering paths.
3. Record deterministic test scenes and their provenance in `tests/scenes/README.md`.
