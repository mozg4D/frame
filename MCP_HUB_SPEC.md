# Frame Universal MCP Hub Architecture (`frame-hub.exe`)

> **Goal:** Any user downloads a portable `Frame.exe` to **any folder** (e.g. `Downloads\Frame (11).exe`), double-clicks it, and immediately works with their live 3D scenes from **Antigravity, Claude Code, Codex, Cursor, or VS Code** — with **zero Node.js/Python dependencies**, **zero manual JSON editing**, **zero confirmation popups**, **full unification of Native (`Frame.exe`) + Browser PWA (`https://mozg4d.github.io/frame/`)**, **multiple simultaneous windows/tabs with different projects**, and **100% survival across native DX12 crashes**.

---

## 1. Architecture Overview (Option 2: Embedded Pure-C++ `frame-hub.exe`)

```text
  Antigravity / Claude Code / Codex / Cursor / VS Code
                        │
        MCP stdio (spawned from fixed path)
        %LOCALAPPDATA%\Frame\frame-hub.exe
                        │
                        ▼
        ┌──────────────────────────────────────┐
        │   Local Hub (pure C++23, ~200 KB)    │  ← No DX12, no geometry, never crashes when GUI crashes
        │   127.0.0.1:38450 (leader election)  │    Serves: POST /mcp, GET /health, WS /attach
        │   Fallback discovery: hub.json       │    Extra stdio instances proxy transparently to leader
        └─────────┬──────────────────┬─────────┘
                  │ WS /attach       │ WS /attach
         ┌────────▼────────┐  ┌──────▼─────────────────────┐
         │ Frame.exe (GUI) │  │ Browser PWA                │
         │ Window #1, #2…  │  │ https://mozg4d.github.io/  │
         │ (Win DX12)      │  │ Tab #1, Tab #2…            │
         └─────────────────┘  └────────────────────────────┘
```

### Why this solves every constraint simultaneously
1. **Works from ANY portable `Frame.exe` path:** On launch, `Frame.exe` unpacks the tiny embedded `frame-hub.exe` (via the existing `FRMB` RCDATA bundle in `native/cmake/pack_bundle.py` + `native/src/gpu/embedded_bundle.cpp`) into the stable per-user path `%LOCALAPPDATA%\Frame\frame-hub.exe` and auto-registers that stable path once in installed AI clients. Future downloads (`Frame (12).exe`, `D:\Frame\Frame.exe`, etc.) keep working forever without touching client configs again.
2. **Zero Node.js / Python / runtime bloat:** `frame-hub.exe` is pure C++23 linked only against Windows system DLLs (`ws2_32.lib`, `bcrypt.lib`).
3. **Survives native DX12 crashes:** Because `frame-hub.exe` has zero DX12/GPU/scene code, the MCP session in Antigravity / Claude Code / Codex stays alive when `Frame.exe` crashes and restarts; the restarted `Frame.exe` re-attaches to `ws://127.0.0.1:38450/attach` in ~100 ms.
4. **Works in any launch order & PWA-only mode:** If the user opens the AI chat *before* opening `Frame.exe` — or uses **only** the browser PWA (`https://mozg4d.github.io/frame/`) — the chat spawns `frame-hub.exe`, which immediately binds `127.0.0.1:38450` and accepts WebSocket `/attach` connections from any browser tab or native window.
5. **Multiple AI chats + multiple Native & PWA projects simultaneously:**
   - The first `frame-hub.exe` binds `127.0.0.1:38450` as **Leader**.
   - Any second `frame-hub.exe` spawned by another AI chat (e.g. Claude Code + Antigravity open at once) detects `WSAEADDRINUSE` and transparently forwards its `stdio` MCP JSON-RPC requests to `POST http://127.0.0.1:38450/mcp`!
   - Multiple `Frame.exe` windows and browser PWA tabs can all attach to `ws://127.0.0.1:38450/attach` at the same time with different `.hash` projects.

---

## 2. Security Model (Zero Clicks, Safe by Default)

No confirmation popups or manual tokens are required, enforced via strict loopback + `Origin` guards:
- Bound strictly to **`127.0.0.1`** (never `0.0.0.0`).
- **`POST /mcp` (Streamable HTTP MCP):** rejects any request containing a browser `Origin:` header (`403 Forbidden`), blocking cross-site CSRF from arbitrary web pages; also validates `Host` is `127.0.0.1:*` or `localhost:*`.
- **`GET /attach` (WebSocket target bridge):** accepts empty `Origin` (native `Frame.exe` clients) OR explicit allowlist `https://mozg4d.github.io`, `http://localhost:*`, `http://127.0.0.1:*` (PWA / local dev). Moreover, `/attach` clients can only *execute* commands dispatched by the Hub, never issue commands to other targets.
- **Stateless HTTP sessions:** `POST /mcp` accepts any `Mcp-Session-Id` seamlessly (no `404 Session not found` after restarts).

---

## 3. Target Discovery & Multi-Project Routing

Each attached `Frame.exe` window or PWA tab registers via WebSocket `hello` and updates on focus/file changes:

```json
{
  "type": "hello",
  "kind": "native",
  "name": "meltus8.hash",
  "file": "C:\\melttus\\meltus8.hash",
  "pid": 25320,
  "focused": true,
  "version": "0.1.0"
}
```

### Target Selection Rules
Every MCP tool accepts an optional `target` string (matches `targetId`, `name`, exact `file`, or substring like `"native"` / `"pwa"` / `"meltus8"`).
If `target` is omitted:
1. If 1 target is connected → selected automatically.
2. If multiple targets are connected → selects the most recently focused target (and includes a short hint listing other connected targets when ambiguous).
3. If 0 targets are connected → returns a clear actionable message (`No Frame window or browser tab is connected to ws://127.0.0.1:38450/attach. Open Frame.exe or https://mozg4d.github.io/frame/.`).

---

## 4. Curated MCP Tool Surface (Token-Efficient)

Exposing all `frameAI` commands directly in `tools/list` wastes ~15–25k tokens per turn. Instead, `frame-hub.exe` exposes **14 focused tools** (~2k tokens total) plus full access to every `frameAI` command:

At [the audit baseline](UNIFIED_CORE_PLAN.md#baseline), both hosts expose the same 153 command names. Each session supplies its own schemas, validation and results. The Hub forwards requests to the selected session and can filter the returned list by keyword. See U10 in the [unified core plan](UNIFIED_CORE_PLAN.md#execution-order) for the work required to share the registry and handlers.

| MCP Tool | Maps to `frameAI` | Purpose |
| :--- | :--- | :--- |
| `frame_targets` | Hub-local | List all connected Native `Frame.exe` windows & PWA browser tabs |
| `frame_tools_search` | `listTools` + filter | Search schemas of all `frameAI` tools by keyword (`spline`, `uv`, `physics`, `render`, …) |
| `frame_call` | `call` | Call any `frameAI` tool by canonical name (`tool`, `args`) |
| `frame_batch` | `batch` | Forward `calls` and `stopOnError`. Use `{name,args}` items on both hosts pending schema alignment. |
| `scene_inspect` | `scene.inspect` | Read scene hierarchy, bounds, transforms, materials, build errors |
| `scene_create` | `scene.create` | Create primitives, splines, groups, lights, generators, bolts/nuts/washers |
| `scene_update` | `scene.update` | Update object metadata / parameters |
| `scene_delete` | `scene.delete` | Delete objects by ID |
| `transform_apply` | `transform.apply` | Set world Position / Rotation / Size in one Undo step |
| `measure_gap` | `measure.gap` | Measure signed separation along a world direction |
| `docs_get` | `docs.get` | Read scene documentation (`Doc`) |
| `docs_update` | `docs.update` | Replace scene documentation at expected version |
| `scene_save` | `scene.save` | Save `.hash` document to disk |
| `view_screenshot` | `render.export` / `view.screenshot` | Capture viewport image and return native MCP `image` content (`base64`) |

- **MCP `initialize.instructions`** & **Resource `frame://guide`**: embeds core Frame CAD invariants (mm units, Y-up, `spline.replace` v2 schema, `+90°` `orientEmptySpline` pivot on new splines, `transform.apply` world pivot behavior, centered `Cloner`, prefer `Extrude`/`Spline Patch` over raw meshes).

---

## 5. Wire Protocol Between Hub & Attached Targets (`WS /attach`)

Text WebSocket frames (UTF-8 JSON):

### Target → Hub
- **Register:** `{"type":"hello","kind":"native"|"pwa","name":"...","file":"...","pid":123,"focused":true}`
- **State update (focus/file/save):** `{"type":"update","name":"...","file":"...","focused":true}`
- **Command reply:** `{"type":"response","id":"req_1","ok":true,"result":{...}}` or `{"type":"response","id":"req_1","ok":false,"error":"..."}`

### Hub → Target
- **Dispatch `frameAI` request:**
  ```json
  { "type": "request", "id": "req_1", "payload": { "op": "call", "tool": "scene.inspect", "args": {} } }
  ```
  The native adapter uses `executeFrameAiJson`. The web adapter calls `window.frameAI`. The Hub currently describes batch items with `tool` and forwards them unchanged. The PWA requires `name`, while native also accepts `tool`. Native batch items can carry JSON in a message string where browser results are structured. Test both transports before relying on common output.

---

## 6. Auto-Registration Into AI Clients (Zero Manual Config)

`frame-hub.exe --install-mcp` (called automatically once by `Frame.exe` on startup after extracting `%LOCALAPPDATA%\Frame\frame-hub.exe`) detects installed AI clients and idempotently adds `"frame"` without disturbing existing servers (atomic write via `.tmp` + `.bak` backup):

1. **Antigravity:** `%USERPROFILE%\.gemini\config\mcp_config.json` → `mcpServers.frame`
2. **Claude Code:** `%USERPROFILE%\.claude.json` → `mcpServers.frame`
3. **Cursor:** `%USERPROFILE%\.cursor\mcp.json` → `mcpServers.frame`
4. **Codex:** `%USERPROFILE%\.codex\config.toml` → `[mcp_servers.frame]`

Only configs whose parent directory already exists on the machine are updated.

---

## 7. Historical implementation checks

The following observations belong to earlier builds. Record current qualification in [the sync log](native/WEB_SYNC.md) against the candidate commit.

### Phase 1 — `frame-hub.exe` Pure-C++23 MCP Server + Loopback WS Hub + Auto-Registrar
- [x] `native/src/mcp_hub/mcp_json.hpp` — self-contained C++23 JSON DOM parser/serializer (zero external deps)
- [x] `native/src/mcp_hub/mcp_register.hpp` — idempotent atomic auto-registration for Antigravity, Claude Code, Cursor, Codex
- [x] `native/src/mcp_hub/ws_hub.hpp` — WinSock2 + CNG SHA-1 loopback HTTP (`POST /mcp`, `GET /health`) + RFC 6455 WebSocket Hub (`GET /attach`) + secondary stdio→HTTP proxy
- [x] `native/src/mcp_hub/main.cpp` — `frame-hub.exe` entry point (`stdio` MCP, `--daemon`, `--install-mcp`, curated 14-tool surface, `frame://guide` resource, `initialize.instructions`)
- [x] `native/CMakeLists.txt` — `frame_hub` executable target (`frame-hub.exe`), built and smoke-tested

### Phase 2 — Native `Frame.exe` Integration
- [x] **Embed & extract `frame-hub.exe`:**
  - Added `--hub-exe $<TARGET_FILE:frame_hub>` to `native/cmake/pack_bundle.py --mode=base` (storing `bin/frame-hub.exe` in `FRMB` RCDATA) and added `frame_hub` dependency to `frame_bundle_gen` in `native/CMakeLists.txt`.
  - Added `ensureEmbeddedMcpHub()` in `native/src/gpu/embedded_bundle.hpp/.cpp`: extracts `bin/frame-hub.exe` (or copies dev sibling `frame-hub.exe`) to `%LOCALAPPDATA%\Frame\frame-hub.exe` (skips if size+hash match; tolerates locked running hub cleanly) and runs `frame-hub.exe --install-mcp` silently (`CREATE_NO_WINDOW | DETACHED_PROCESS`).
- [x] **Background WS `/attach` client in `Frame.exe` (`native/src/app_frame/mcp_bridge_client.hpp/.cpp`):**
  - Background thread connects to `ws://127.0.0.1:<port>/attach` (reads `%LOCALAPPDATA%\Frame\hub.json`, falls back to `38450`, auto-reconnects every 1.5s).
  - Sends `hello` (`kind: "native"`, current `.hash` path/name, PID, window focus) and `update` on focus / file open / save.
  - Dispatches incoming `{"type":"request","id":...,"payload":...}` to a thread-safe queue drained on the **main UI/DX12 thread** in `main.cpp` (with full hierarchy/CAD/GPU mesh refresh).
  - Added `view.screenshot` handler returning PNG base64 from `renderer.readbackColorRgbaSync(...)` so `view_screenshot` returns native MCP `image` (`image/png`) directly.
- [ ] Verify common gesture admission and `BUSY` behavior. Route atomic batches through the shared transaction service. The direct `api.batch` option is `atomic`. The shortcut currently omits it. See U0 and U10.

### Phase 3 — Browser PWA Integration (`index.html`)
- [x] Added silent auto-connect bridge in `index.html` right after `window.frameAI = Object.freeze(...)`:
  - Connects `new WebSocket('ws://127.0.0.1:38450/attach')` with exponential backoff (`1.5s → 5s`, silent when no Hub is running).
  - Sends `hello` (`kind: "pwa"`, document name, `document.hasFocus()`) and `update` on `focus`/`blur`/interval.
  - Dispatches incoming `request.payload` to `window.frameAI.listTools()` / `window.frameAI.call(tool, args)` / `window.frameAI.batch(calls, {continueOnError: stopOnError === false})`, plus `view.screenshot` via `canvas.toDataURL('image/jpeg', 0.85)`, and replies with `{"type":"response","id":...}`.
  - *(Note: `ws_hub.hpp` sets `Access-Control-Allow-Private-Network: true` on HTTP responses for Chromium Private Network Access.)*

### Phase 4 — End-to-End Qualification
- [x] Built `frame-hub.exe` (`456 KB`, pure C++23 static `/MT`, 0 warnings) and `frame_native.exe` (`21.17 MB`, with embedded `frame-hub.exe`) cleanly on MSVC 19.51 / C++23.
- [x] Verified E2E: `frame-hub.exe` (`stdio`) + live `frame_native.exe --open=meltus8.hash` + simultaneous PWA `/attach` client:
  - `frame_targets` lists both `native` and `pwa` simultaneously.
  - `frame_tools_search("spline")` returns 36 matching native CAD tools.
  - `scene_inspect` routes accurately to both `native` (`meltus8.hash`) and `pwa` by `target`.
  - `view_screenshot` returns a real `1440x860` DX12 viewport PNG as native MCP `image` content.
  - Killing `Frame.exe` preserves the live MCP Hub session and attached PWA target.
  - Confirmed automatic extraction to `%LOCALAPPDATA%\Frame\frame-hub.exe` and valid auto-registration in `%USERPROFILE%\.gemini\config\mcp_config.json`.
- [ ] Smoke-test live browser PWA page (`https://mozg4d.github.io/frame/` or local HTTP server) in Chrome alongside `Frame.exe` and verify zero PNA/mixed-content blocks.
