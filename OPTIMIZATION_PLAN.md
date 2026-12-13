# Frame Token & Codebase Optimization Plan

## Agent Execution Protocol (READ FIRST)

Trigger phrases from user: **"продолжай с оптимизацией"**, **"продолжай оптимизацию"**, **"continue optimization"**.

When triggered in a fresh chat:
1. Check `git status` to ensure a clean baseline. If unrelated uncommitted edits exist, stop and ask the user before modifying files.
2. Locate the **first unchecked (`[ ]`) Wave** below. Execute **ONLY that single Wave** in the current chat session.
3. Mandatory architectural constraints:
   - **Ignore all plugins except `atomic`** (`plugins/atomic/`). Do not modify or run test suites of other plugins (`cfd`, `3d-printer`, `mill`, `thermal`, `optics`, `rf`, `magneto`, `circuit`, `structural`, `cut`).
   - **Keep single-file runtimes intact.** Never split `index.html` or `plugins/atomic/plugin.js` into external runtime `.js` modules or sidecar files. Preserve all 35 embedded `<script>`/`<style>` isolation boundaries, HTML Player packaging (`createFrameHTMLPackage` / `frameSaveHTML`), PWA service worker (`frame-sw.js`), and popup bootstrap (`?frame-window=viewport|documentation|control|uvedit`).
   - **Preserve 100% of behavior and public contracts:** `window.frameAI`, `window.frameCore`, WebGPU buffer + paged-texture backends, HASH binary format, and `native/` (`Frame.exe` / WASM) interoperability.
4. Run **only the focused verification** specified for that Wave (DPR 1, core + Atomic only where applicable). Never run DPR 2 or non-Atomic plugin suites.
5. Upon passing verification:
   - Mark the completed Wave `[x]` in `OPTIMIZATION_PLAN.md` and append a 1–2 line summary of before/after metrics (KB, lines, file counts).
   - Commit all Wave changes (`git commit`) and push to `origin/main` (`git push origin main`), verifying remote HEAD.
   - **STOP** and report concise metrics so the user can start a fresh chat for the next Wave.

---

## Baseline Snapshot (Pre-Wave 1, commit `882da34`)

- `AGENTS.md`: `106.6 KB` (`262` lines, ~28,000 tokens injected into every chat turn)
- `plugins/AGENTS.md`: `15.6 KB` (`60` lines) | `plugins/atomic/AGENTS.md`: `5.3 KB` (`23` lines)
- Tracked `work/*.md` audit reports: `29` files (`>2.4 MB`, `work/pro-w2c-parametric-physics.md` alone is `1.26 MB`), polluting `grep`/`glob` despite `/work/` in `.gitignore`
- `tests/*.mjs`: `466` tracked `.mjs` files (`54,061` lines; `259` files <= 50 lines; `339` files < 80 lines; ~70 source-slicing tests) + `127` npm scripts in `package.json` + exact byte/SHA lock in `tests/current-source-baseline.json`
- `index.html`: `4,458.5 KB` (`46,053` lines, `87` lines > 1,500 chars including editable single-line JS functions of 3,000–16,300 chars)
- `plugins/atomic/plugin.js`: `3,825.6 KB` (`1,387` lines, containing a 3.62 MB base64 line at line 715 and a 107 KB single-line `\n`-escaped WGSL string at line 685 right in the middle of the file)

---

## Waves Checklist

### [x] Wave 1 — Repo De-noising & Retire Exact Byte-SHA Source Lock (Zero Runtime Touch)
**Goal:** Stop megabytes of stale audit files from polluting `grep`/`glob` and retire `tests/current-source-baseline.json` exact byte/SHA locks so subsequent doc and code edits do not fail on 1-byte SHA mismatches.
- **Completed:** Untracked 29 `work/*.md` reports (`2,454.4 KB`, preserved locally), removed 6 obsolete audit/SHA-lock files (`QA_PLAN.md`, `USER_OPERATIONS_CHECKLIST.md`, `tests/NATIVE_TEST_RESULTS.md`, `tests/current-source-baseline.{json,mjs}`, `tests/current-source-baseline-test.mjs` — `176.4 KB`), trimmed `tests/README.md` (`61.5 KB` / `270` lines -> `3.1 KB` / `42` lines), added root `.ignore`, and moved release-stamp/title/legacy-symbol checks into `tests/syntax.mjs`. Tracked repo files: `1,299 -> 1,265` (`-2,689 KB` git-indexed noise).
- **Actions:**
  1. Untrack the 29 force-added historical audit reports in `work/` (`git rm --cached work/*.md`) while keeping `/work/` in `.gitignore` so local files on disk remain untouched.
  2. Remove obsolete one-off audit/checklist markdowns from git (`QA_PLAN.md`, `USER_OPERATIONS_CHECKLIST.md`, `tests/NATIVE_TEST_RESULTS.md`, and trim or remove redundant prose in `tests/README.md` if superseded by `AGENTS.md` + `package.json`). Keep `AGENTS.md`, `plugins/**/AGENTS.md`, `native/AGENTS.md`, `native/ROADMAP.md`, `native/WEB_SYNC.md`, `tools/README.md`, `PARITY_MATRIX.md`, `wishlist.md`, and all asset/scene `LICENSE`/`README` attribution files.
  3. Add a root `.ignore` file (honored by ripgrep/`grep`/`glob`) excluding `native/build/`, `work/`, `tests/results/`, `tests/.step-reference/`, `models/*.hash`, and `wasm/*.wasm`.
  4. Replace `tests/current-source-baseline.json`, `tests/current-source-baseline.mjs`, and `tests/current-source-baseline-test.mjs` with a fast structural check inside `tests/syntax.mjs` that verifies:
     - `<meta name="frame-version" content="...">` in `index.html` matches `const VERSION='...'` in `frame-sw.js`
     - `<title>Frame</title>` presence
     - absence of removed legacy symbols (`uniteMeshes`, `prepareVolume`, `frame-volume`, `kernels/` in `frame-sw.js`)
     Update references in `package.json`, `tests/run.mjs`, `tests/comprehensive.mjs`, and any test importing `current-source-baseline.mjs` (keep `plugins/*` outside `atomic` untouched unless a core test imports it).
- **Verification:** `node tests/syntax.mjs`, `npm run test:help:cpu`, `npm run test:selection-gizmo:cpu`, `npm run test:scene-data:cpu`, and verify `grep` no longer matches `work/pro-*.md`.

---

### [x] Wave 2 — `AGENTS.md` Compression & `index.html` Script/Symbol Map (`~107 KB -> ~25 KB`)
**Goal:** Cut ~20,000+ always-on prompt tokens from every turn of every chat while preserving 100% of architectural/behavioral contracts and adding direct navigation landmarks for `index.html`.
- **Completed:** Compressed `AGENTS.md` (`106.8 KB` / `264` lines -> `28.1 KB` / `103` lines, `-73.7%`), `plugins/AGENTS.md` (`15.6 KB` / `60` lines -> `6.2 KB` / `19` lines, `-60.2%`), and `plugins/atomic/AGENTS.md` (`5.3 KB` / `23` lines -> `2.7 KB` / `9` lines, `-49.8%`) — saving `90.8 KB` (`-71.1%`, ~23,000 tokens/turn) with zero contract loss — and added the `index.html` Embedded Script & Owning-Symbol Directory plus `tools/index-map.mjs` (`97` lines).
- **Actions:**
  1. Compress root `AGENTS.md` from `~106.6 KB` down to **`~24–28 KB`**:
     - Deduplicate repeated contracts (consolidate the 4 Boolean bullets, 4 Solid+Wire/Isoparms bullets, 7 HASH bullets, and scattered selection/gizmo/replica notes into single crisp contract descriptions).
     - Strip historical bugfix postmortems, negative-history remarks ("do not restore removed X"), and low-level shader/math narration already self-evident in source code, while **retaining 100% of architectural invariants, resource/VRAM limits, coordinate/pivot rules, Undo/history caps, file/host permission rules, HTML Player contracts, and verification policy**.
     - Add a compact **`index.html` Embedded Script & Owning-Symbol Directory** (~35–45 lines listing all `<script id="...">` blocks, main module sections, `frame-native-engine` subsystems, and owning global symbols) plus a lightweight `tools/index-map.mjs` CLI script that prints current `<script>` and top-level factory line numbers on demand.
     - Keep the 1-line `OPTIMIZATION_PLAN.md` trigger note at line 3 of `AGENTS.md` until Wave 7.
  2. Compress `plugins/AGENTS.md` (`15.6 KB -> ~6 KB`) and `plugins/atomic/AGENTS.md` (`5.3 KB -> ~2.5 KB`) with zero contract loss. Do not touch other plugins' `AGENTS.md`.
- **Verification:** `node tests/syntax.mjs`, `node tools/index-map.mjs`, `node tests/plugin-infrastructure.mjs`, and semantic checklist audit ensuring no contract from original `AGENTS.md` was dropped.

---

### [x] Wave 3 — Decouple Brittle `index.html` Substring/Line-Slicing Tests
**Goal:** Ensure formatting and refactoring inside `index.html` never causes false failures in fragile string-slicing tests (unlocking safe code edits in Waves 6–7).
- **Completed:** Added JS-lexer-aware balanced extractor `tests/source-extract.mjs` (`19.8 KB`, `557` lines), decoupled `156` source-slicing/route-injection tests & fixtures (`tests/**/*.mjs` + `plugins/atomic/tests/display-bounds.mjs`, net `+923 / -1,377` lines across `161` existing files), and retired `tests/spline-corner-evidence-contract.mjs` + `tests/texture-dnd-source-contract.json`. Verified `143/143` core + Atomic CPU contract/perf suites pass on both current `index.html` (`46,053` lines) and stripped-indent multi-line reformatted `index.html` (`71,824` lines).
- **Actions:**
  1. Audit the ~70 tests in `tests/*.mjs` that inspect `index.html` text via `indexOf` / `slice` / `.replace` / single-line `line(start)` helpers (including `tests/pro-w3c-html-core-contracts.mjs`, `tests/baked-cloner-selection.mjs`, `tests/diagnostic-pixels-contract.mjs`, `tests/*-contract.mjs`, etc.):
     - Keep legitimate embedded-script extractors (`tests/documentation-source.mjs`, `<script id="...">` extraction) and replace brittle whitespace/single-line assumptions (`indexOf('\n', a)`, exact 4-space indentation prefixes, or `source.replace('exact,minified,code','')` synthetic negative controls) with brace-balanced function extraction, VM evaluation against real functions, or direct behavioral assertions.
     - Remove tests that only regex-grep another test file's local variable text.
- **Verification:** `node tests/syntax.mjs`, `node tests/pro-w3c-html-core-contracts.mjs`, and all modified CPU contract tests.

---

### [x] Wave 4 — Test Suite Consolidation (`466 -> ~35–45` Suites) & Quiet CLI Output
**Goal:** Cut `tests/*.mjs` file count by ~85–90%, simplify `package.json` scripts (`127 -> ~30`), reduce redundant browser startups, and keep test stdout compact for LLM context.
- **Completed:** Consolidated top-level `tests/*.mjs` from `451 -> 49` files (`-89.1%`, `-89.5%` vs `466` baseline: `41` domain/runner/WASM suites + `8` shared extractors/helpers; `54,684 -> 31,906` lines, `-41.7%`; `5,658.8 KB -> 3,809.3 KB`), removed `20` dead `tests/*-layer.json` files (`-668.3 KB`), consolidated `tests/fetch-*.mjs` into `tests/scenes/fetch-corpora.mjs`, simplified `package.json` scripts (`125 -> 37`, `-70.4%`), updated `AGENTS.md` Change-Impact map, and added shared Playwright page reuse (`resetBrowserPage`) + quiet `PASS <suite> (<N> checks, <ms> ms)` CLI output in `tests/test-policy.mjs`. Verified `node tests/syntax.mjs` (`16` checks), `npm run test:js:cpu` (`3,878` checks), and `npm test -- --headless` (`12,220` checks, DPR 1, core + Atomic).
- **Actions:**
  1. Consolidate the ~340 tiny one-off ticket scripts (`october23-*`, `october24-*`, `benchy-*`, `removed-volume.mjs`, 17 `documentation-*`, 14 `file-*`, 35 `spline-*`, 27 `scene-*`, 18 `hash-*`, etc.) into clean domain suites (`*-cpu.mjs` and `*-browser.mjs`): e.g. `hash`, `file-io`, `documentation`, `popup-windows`, `spline-surfaces`, `polygon-tools`, `boolean`, `unite`, `replicas-instances`, `viewport-gizmo`, `camera-lines`, `materials-uv`, `animation-morph`, `scene-control-ai`, `html-player`, `plugins-core`.
     - Preserve all fixtures/scenes under `tests/scenes/` and `tests/fixtures/`.
     - Keep `native/` and `wasm` test entry points (`native-shared.mjs`, `web-shared.mjs`, `wasm-*.mjs`, `comprehensive.mjs`) working.
     - Ignore non-Atomic plugin `tests/` directories.
  2. Share a single Playwright browser/page session across checks within each consolidated `*-browser.mjs` domain suite where safe (resetting via `scene.new` instead of cold-starting Chromium per micro-test).
  3. Add a tiny shared test-output helper: print `PASS <suite> (<N> checks, <ms> ms)` on success instead of multi-hundred-line JSON dumps; print full failure diagnostics on error or `--json` / `--verbose` (preserving `tests/results/*.json` file writes where expected by `run.mjs` / `comprehensive.mjs`).
  4. Clean up `package.json` scripts and update the Change-Impact table in `AGENTS.md`.
- **Verification:** `node tests/syntax.mjs`, `npm run test:js:cpu` (or consolidated CPU runner), and `npm test` (core + Atomic at DPR 1).

---

### [x] Wave 5 — `plugins/atomic/` Layout, Multi-line WGSL & Test Cleanup
**Goal:** Eliminate megabyte/100KB single-line hazards in the middle of `plugins/atomic/plugin.js` and streamline Atomic code & tests without altering NEP4/ZBL physics.
- **Completed:** Isolated the 3.62 MB `NEP89_MODEL_GZIP_BASE64` payload at the bottom of `plugins/atomic/plugin.js` (`3,825.6 KB` / `1,386` lines -> `3,864.0 KB` / `6,860` lines; all editable JS & multi-line WGSL in lines `1..6,859`, max editable line `117` chars, 100% token-exact WGSL/weights + factored GPU buffer/compute/record helpers) and consolidated `plugins/atomic/tests/` (`20 -> 8` files, `-60.0%`; `1,077 -> 3,999` multi-line lines, `145.2 KB -> 165.0 KB` with quiet CLI output). Verified `node tests/syntax.mjs` (`16` checks), `npm run test:atomic:bounds:cpu` (`36` checks), `npm run test:atomic` (`182` checks), and `npm run test:plugins` (`479` checks).
- **Actions:**
  1. Move the 3.62 MB base64 NEP89-1 payload (`loadModel`) to the very bottom of `plugins/atomic/plugin.js` below `// === BINARY WEIGHTS BELOW: DO NOT READ ===` so all editable code resides in lines `1..~2200`.
  2. Expand the 107 KB single-line `\n`-escaped `GPU_SHADER` and 10.5 KB `CHARGE_SHADER` into clean multi-line WGSL template literals; format `ELEMENTS` and long single-line methods (~100–110 chars/line); factor minor repeated UI/buffer helpers inside `plugin.js` while keeping all runtime code in `plugin.js` (no sidecar files).
  3. Streamline `plugins/atomic/tests/` micro-files while keeping `plugins/atomic/tests/index.mjs` (`pluginChecks`), `run.mjs`, `comparison.mjs`, `performance.mjs`, and `nep-reference.json` contracts intact.
- **Verification:** `npm run test:atomic` and `npm run test:atomic:bounds:cpu`.

---

### [x] Wave 6 — `index.html` De-minification of Giant Single-Line Code & Binary Isolation (Zero Logic Changes)
**Goal:** Unpack the ~85 editable JS lines >1,500 chars (up to 16.3 KB on a single line!) in `index.html` so `grep` and `edit` consume 10x–20x fewer input/output tokens.
- **Completed:** Unpacked `3,744` dense JS lines across all JS `<script>` blocks in `index.html` with 100% token & Babel-AST parity (`4,458.5 KB` / `46,053` lines -> `5,035.6 KB` / `92,567` lines; unpackable JS code lines `>250` chars: `2,471 -> 0`; total lines `>1,500` chars: `87 -> 9`, `>1,000` chars: `205 -> 15`, `>300` chars: `2,066 -> 230`), bracketed all 4 binary payloads (`frame-spline-font`, `frame-unite-wasm`, and 2 inline base64 WASM strings) with `BINARY PAYLOAD: DO NOT READ` comments, refreshed `AGENTS.md` landmarks via `node tools/index-map.mjs`, synced `frame-version` / `frame-sw.js` `VERSION`, and fixed `DevToolsActivePort` `ws://` CDP connection + process cleanup in `tests/popup-packaging.mjs`. Verified `node tests/syntax.mjs` (`16` checks), `node tests/pro-w3c-html-core-contracts.mjs` (`101` checks), `npm run test:js:cpu` (`3,878` checks), `node tests/popup-packaging.mjs --headless` (`362` checks), `npm run test:html-player` (`136` checks), and `npm test -- --headless` (`12,220` checks, DPR 1, core + Atomic).
- **Actions:**
  1. Pure structural formatting pass across `index.html` JS `<script>` blocks (zero semantic/behavioral changes):
     - Format dense single-line JS functions (>250–300 chars/line, including `frame-spline-kernel`, authoring validators, `window.frameAI` `call`, UI action renderers, and `frame-native-engine` one-liners) into readable multi-line code (~100–115 chars/line).
     - Keep embedded binary payloads (`frame-unite-wasm`, `frame-spline-font`, and inline base64 WASM strings) on isolated single lines bracketed by `/* BINARY PAYLOAD: DO NOT READ */` / `<!-- BINARY PAYLOAD -->` comments.
     - Refresh `AGENTS.md` landmarks via `node tools/index-map.mjs`.
  2. Keep `<meta name="frame-version">` and `frame-sw.js` `VERSION` coherent.
- **Verification:** `node tests/syntax.mjs`, `node tests/popup-packaging.mjs`, `npm run test:html-player`, `node tests/pro-w3c-html-core-contracts.mjs`, and `npm test` (core + Atomic at DPR 1).

---

### [ ] Wave 7 — `index.html` Boilerplate Slimming, Final Verification & Plan Cleanup
**Goal:** Trim redundant/overspecified JS boilerplate inside `index.html` script scopes, run full default core + Atomic verification, and remove temporary planning scaffolding.
- **Actions:**
  1. Within each existing `<script>` boundary in `index.html` (never crossing worker/popup boundaries):
     - Factor repeated `window.frameAI` schema/validation helpers, repetitive DOM/Attributes row builders, and duplicate local math/resource helpers.
     - Remove provably dead branches while preserving all HASH binary readers (including `FrameSpline.restore` legacy key migration), both GPU geometry backends, HTML Player export, and `frameCore` / `frameAI` APIs.
  2. Remove `OPTIMIZATION_PLAN.md` and the temporary 1-line trigger note at the top of `AGENTS.md`, refresh `node tools/index-map.mjs` landmarks in `AGENTS.md`, and include final cumulative token/size reduction stats in the commit message and final response.
- **Verification:** `node tests/syntax.mjs`, `node tests/popup-packaging.mjs`, `npm run test:html-player`, `npm run test:polygon-tools`, `npm run test:camera-output`, and `npm test` (core + Atomic at DPR 1).
