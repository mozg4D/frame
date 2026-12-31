#include "ui/scene_control_host.hpp"

#include "core/utf8_path.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/frame_ai_json.hpp"
#include "editor/author_contract.hpp"
#include "editor/scene_control_contract.hpp"
#include "io/hash_codec.hpp"

#include <dwmapi.h>
#include <objbase.h>
#include <shlwapi.h>

#if defined(FRAME_HAS_WEBVIEW2) && FRAME_HAS_WEBVIEW2
#include <WebView2.h>
#include <wrl/client.h>
#include <wrl/event.h>
#include <oleauto.h>
#endif

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <sstream>
#include <unordered_set>

namespace frame::ui {

namespace {

constexpr UINT kWmDrainToWeb   = WM_APP + 1;
constexpr UINT kWmShowState    = WM_APP + 2;
constexpr UINT kWmShutdown     = WM_APP + 3;
constexpr UINT kWmSyncOverlays = WM_APP + 4;

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

using hash::FrameValue;
using unicode::jsonEscape;

bool isSceneControl(const AuthorRecord& record) {
    return record.kind == "opaque" && record.format == "frame.scene-control";
}

bool recordIsReadySceneControl(const AuthorRecord& record) {
    if (!isSceneControl(record) || record.rawDataValue.empty()) return false;
    FrameValue data;
    if (!hash::decodeFrameValue(record.rawDataValue, data)) return false;
    const auto* start = data.findKey("start");
    if (!start || !start->isString() || start->strVal != "ready") return false;
    std::string error;
    return editor::scene_control::validateSceneControlDescriptor(data, error) ==
           editor::scene_control::ControlStatus::Ok;
}

#if defined(FRAME_HAS_WEBVIEW2) && FRAME_HAS_WEBVIEW2

constexpr wchar_t kControlShellUrl[] = L"https://frame-control.local/index.html";
constexpr wchar_t kSurfaceHostName[] = L"frameSurfaces";

// Synchronous WebView2 calls for JS register(), handle.update() and snapshot().
// The object holds no editor, HWND or WebView references. Only scalar arguments cross COM.
class SurfaceDispatch final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDispatch> {
    enum Method : DISPID { Validate = 1, Layout = 2 };
    bool active_ = true;

    static HRESULT stringResult(std::string_view s, VARIANT& out) {
        const auto w = utf8ToWide(s);
        out.vt = VT_BSTR;
        out.bstrVal = SysAllocStringLen(w.data(), static_cast<UINT>(w.size()));
        return out.bstrVal ? S_OK : E_OUTOFMEMORY;
    }

    static bool number(const VARIANT& item, double& x) {
        switch (item.vt) {
        case VT_I4: x = item.lVal; return true;
        case VT_UI4: x = item.ulVal; return true;
        case VT_R8: x = item.dblVal; return true;
        default: return false;
        }
    }

    static HRESULT apply(DISPID id, const DISPPARAMS& args, VARIANT& out) {
        using namespace editor::scene_control;
        const UINT prefix = id == Layout ? 4u : 1u;
        if (args.cArgs < prefix || (args.cArgs - prefix) % 2u || !args.rgvarg)
            return DISP_E_BADPARAMCOUNT;
        const auto arg = [&](UINT i) -> const VARIANT& { return args.rgvarg[args.cArgs - i - 1u]; };
        if (id == Validate && arg(0).vt != VT_BOOL) return DISP_E_TYPEMISMATCH;
        auto options = FrameValue::makeObject();
        options.objectVal.reserve((args.cArgs - prefix) / 2u);
        for (UINT i = prefix; i < args.cArgs; i += 2) {
            const auto& key = arg(i);
            const auto& item = arg(i + 1);
            if (key.vt != VT_BSTR || !key.bstrVal) return DISP_E_TYPEMISMATCH;
            FrameValue v;
            if (item.vt == VT_BSTR && item.bstrVal)
                v = FrameValue::makeString(wideToUtf8({item.bstrVal, SysStringLen(item.bstrVal)}));
            else if (item.vt == VT_BOOL)
                v = FrameValue::makeBool(item.boolVal != VARIANT_FALSE);
            else if (item.vt != VT_EMPTY && item.vt != VT_NULL) {
                double x;
                if (!number(item, x)) return DISP_E_TYPEMISMATCH;
                v = FrameValue::makeNumber(x);
            }
            options.objectVal.emplace_back(wideToUtf8({key.bstrVal, SysStringLen(key.bstrVal)}), std::move(v));
        }
        SurfaceConfig cfg;
        FrameValue normalized;
        std::string error;
        const bool patch = id == Validate && arg(0).boolVal != VARIANT_FALSE;
        if (validateSurfaceOptions(options, patch, cfg, normalized, error) != ControlStatus::Ok)
            return stringResult(error, out);
        const ULONG count = id == Layout ? 4u : static_cast<ULONG>(normalized.objectVal.size() * 2u);
        out.parray = SafeArrayCreateVector(VT_VARIANT, 0, count);
        if (!out.parray) return E_OUTOFMEMORY;
        out.vt = VT_ARRAY | VT_VARIANT;
        LONG index = 0;
        auto put = [&](const FrameValue& item) -> HRESULT {
            VARIANT v{};
            using K = FrameValue::Kind;
            switch (item.kind) {
            case K::String:
                if (FAILED(stringResult(item.strVal, v))) return E_OUTOFMEMORY;
                break;
            case K::Bool: v.vt = VT_BOOL; v.boolVal = item.boolVal ? VARIANT_TRUE : VARIANT_FALSE; break;
            case K::Int: case K::Double: v.vt = VT_R8; v.dblVal = item.asNumber(); break;
            case K::Null: v.vt = VT_NULL; break;
            default: return DISP_E_TYPEMISMATCH;
            }
            const HRESULT hr = SafeArrayPutElement(out.parray, &index, &v);
            VariantClear(&v);
            ++index;
            return hr;
        };
        if (id == Layout) {
            double vp[4];
            for (UINT i = 0; i < 4; ++i) if (!number(arg(i), vp[i])) return DISP_E_TYPEMISMATCH;
            const auto r = computeOverlayRect(cfg, vp[0], vp[1], vp[2], vp[3]);
            for (auto n : {r.x, r.y, r.width, r.height})
                if (FAILED(put(FrameValue::makeInt(n)))) return E_OUTOFMEMORY;
        } else {
            for (const auto& [key, item] : normalized.objectVal) {
                if (FAILED(put(FrameValue::makeString(key))) || FAILED(put(item))) return E_OUTOFMEMORY;
            }
        }
        return S_OK;
    }

public:
    void disconnect() noexcept { active_ = false; }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
        if (!count) return E_POINTER;
        *count = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return DISP_E_BADINDEX; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR* names, UINT n, LCID, DISPID* ids) override {
        if (n != 1 || !names || !*names || !ids) return DISP_E_UNKNOWNNAME;
        const std::wstring_view method = *names;
        *ids = method == L"validate" ? Validate : method == L"layout" ? Layout : DISPID_UNKNOWN;
        return *ids == DISPID_UNKNOWN ? DISP_E_UNKNOWNNAME : S_OK;
    }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID id, REFIID, LCID, WORD flags, DISPPARAMS* args, VARIANT* out,
                                     EXCEPINFO*, UINT*) override {
        if (!active_) return RPC_E_DISCONNECTED;
        if ((id != Validate && id != Layout) || !(flags & DISPATCH_METHOD)) return DISP_E_MEMBERNOTFOUND;
        if (!args || !out) return E_POINTER;
        VariantInit(out);
        HRESULT hr;
        try { hr = apply(id, *args, *out); }
        catch (...) { hr = E_OUTOFMEMORY; }
        if (FAILED(hr)) VariantClear(out);
        return hr;
    }
};

// Chromeless surface document served at https://frame-control.local/surface.html.
// Shares the same JS browsing context with index.html via NewWindowRequested.
static constexpr std::string_view kSceneControlSurfaceHtml =
R"FRAME_SC_SURF(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Scene Control | Frame</title>
<style>
*{box-sizing:border-box}
html,body{margin:0;padding:0;width:100%;height:100%;background:#202020;color:#d6d6d6;font:14px/20px ui-monospace,Menlo,Consolas,monospace;overflow:auto}
button,input,select,textarea{font:inherit;color:inherit;background:#303030;border:1px solid #555;border-radius:4px;padding:5px 9px}
button{cursor:pointer}
button:hover:not(:disabled){background:#414141}
button:disabled{opacity:.5;cursor:default}
input[type="range"]{padding:0;background:transparent;border:0;accent-color:#8fb8ff;cursor:pointer}
[hidden]{display:none!important}
</style>
</head>
<body>
<div id="frame-surface-root" style="width:100%;min-height:100%"></div>
<script>
(() => {
  const id = new URLSearchParams(location.search).get('id');
  if (id && window.opener && typeof window.opener.__frameSurfaceReady === 'function') {
    window.opener.__frameSurfaceReady(id, window);
  }
})();
</script>
</body>
</html>
)FRAME_SC_SURF";

// Canonical Frame Scene Control HTML/JS Shell served at https://frame-control.local/index.html.
// Mirrors index.html FrameSceneControl + createSceneProgramPlans + createSceneProgramRuntime
// with bidirectional postMessage bridge to native CommandBus (window.frameAI / ctx.api / ctx.call).
static constexpr std::string_view kShellStart[] = {
R"FRAME_SC_1(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Scene Control | Frame</title>
<style>
*{box-sizing:border-box}
html,body{margin:0;padding:0;width:100%;height:100%;background:#202020;color:#d6d6d6;font:14px/20px ui-monospace,Menlo,Consolas,monospace;overflow:auto}
#frame-control-root{padding:14px 16px;min-height:100%}
#frame-control-empty{margin:0;color:#a4a4a4;line-height:20px}
#frame-control-empty[hidden],#frame-control-decl[hidden]{display:none}
#frame-control-content>section+section{margin-top:16px;padding-top:14px;border-top:1px solid #333}
h1,h2,h3{margin:0 0 10px;color:#e8e8e8;font-weight:600}
h1{font-size:16px}h2{font-size:14px}
p{margin:0 0 10px}
button,input,select,textarea{font:inherit;color:#d6d6d6;background:#303030;border:1px solid #555;border-radius:4px;padding:5px 9px}
button{cursor:pointer}
button:hover:not(:disabled){background:#414141}
button:disabled{opacity:.5;cursor:default}
input[type="range"]{padding:0;background:transparent;border:0;accent-color:#8fb8ff;cursor:pointer}
label{display:inline-flex;align-items:center;gap:6px}
.decl-prog{margin-bottom:14px}
.decl-title{color:#8fb8ff;margin:0 0 6px;font-weight:600}
.decl-row{display:flex;align-items:center;justify-content:space-between;gap:8px;margin:6px 0}
.decl-val{min-width:46px;text-align:right;color:#5ad17a}
[role="status"]{color:#a4a4a4;font-size:13px}
[role="alert"]{color:#ff7b7b}
</style>
</head>
<body>
<div id="frame-control-root">
  <p id="frame-control-empty">Scene Control runs AI-written code that can extend any part of Frame: add interfaces, tools, custom objects and behavior. Tell your AI assistant what you want and ask it to use Scene Control.</p>
  <main id="frame-control-content" aria-label="Scene Control"></main>
  <div id="frame-control-decl" hidden></div>
</div>
<script>
(() => {
'use strict';

const post = msg => window.chrome?.webview?.postMessage(JSON.stringify(msg));
const pendingNative = new Map();
let reqSerial = 0;

function unwrapCallResponse(raw) {
  let obj = raw;
  if (typeof raw === 'string') {
    try { obj = JSON.parse(raw); } catch { return { ok: true, message: raw }; }
  }
  if (!obj || typeof obj !== 'object') return obj;
  if (Array.isArray(obj.results) && Number.isInteger(obj.completed)) return obj;
  if (obj.ok === false) {
    const err = new Error(obj.message || 'Frame command failed');
    err.code = obj.code || 'COMMAND_FAILED';
    throw err;
  }
  if (Object.hasOwn(obj, 'result')) return obj.result;
  if (typeof obj.message === 'string') {
    const trimmed = obj.message.trim();
    if ((trimmed.startsWith('{') && trimmed.endsWith('}')) || (trimmed.startsWith('[') && trimmed.endsWith(']'))) {
      try {
        const parsed = JSON.parse(trimmed);
        if (parsed && typeof parsed === 'object' && !Array.isArray(parsed) && obj.guid && !parsed.hash) {
          parsed.hash = obj.guid;
        }
        return parsed;
      } catch {}
    }
  }
  return obj.guid ? { ...obj, hash: obj.guid } : obj;
}

function nativeCall(tool, args = {}) {
  const id = 'ai_' + (++reqSerial);
  return new Promise((resolve, reject) => {
    pendingNative.set(id, { resolve, reject, kind: 'call' });
    post({ type: 'aiCall', id, tool, args: args ?? {} });
  });
}

function nativeBatch(calls, { stopOnError = true, atomic = false } = {}) {
  const id = 'ai_' + (++reqSerial);
  return new Promise((resolve, reject) => {
    pendingNative.set(id, { resolve, reject, kind: 'batch' });
    post({ type: 'aiBatch', id, calls: calls || [], stopOnError: !!stopOnError, atomic: !!atomic });
  });
}

function nativeListTools() {
  const id = 'ai_' + (++reqSerial);
  return new Promise((resolve, reject) => {
    pendingNative.set(id, { resolve, reject, kind: 'listTools' });
    post({ type: 'listTools', id });
  });
}

window.frameAI = Object.freeze({
  version: 1,
  ready: Promise.resolve(),
  call: nativeCall,
  batch: nativeBatch,
  listTools: nativeListTools
});

// Panel and multi-surface integration with native windows.
const emptyEl = document.getElementById('frame-control-empty');
const contentEl = document.getElementById('frame-control-content');
const declEl = document.getElementById('frame-control-decl');
let declarativePrograms = [];
let hostMetrics = { width: 1280, height: 720, fullscreen: false, defaultWindowVisible: false, playerInline: false };
const pendingFullscreenReqs = new Map();

const FrameSceneControl = (() => {
  const host = window.chrome.webview.hostObjects.sync.frameSurfaces;
  const layoutKeys = ['anchor','x','y','right','bottom','width','height','minWidth','minHeight','maxWidth','maxHeight'];
  const {entries,makeDefaultConfig,validateOpts,computeOverlayRect,surfaceSnapshot,register,list}=createControlSurfaces({
    validateSurface(opts,isPatch) {
      const entries = host.validate(isPatch,...Object.entries(opts).flat());
      if (typeof entries === 'string') throw TypeError(entries);
      const out = {};
      for (let i = 0; i < entries.length; i += 2) out[entries[i]] = entries[i+1] ?? null;
      return out;
    },
    computeOverlayRect(cfg,vpW,vpH,autoW,autoH) {
      const rect = host.layout(vpW,vpH,autoW,autoH,...layoutKeys.flatMap(k=>[k,cfg[k]??null]));
      if (typeof rect === 'string') throw TypeError(rect);
      const [x,y,width,height] = rect;
      return {x,y,width,height};
    },
    open,focus,close,update,remove,snapshotOf,attach(entry) {
      if (entry.mode === 'auto') {
        if (effectiveDefaultOverlay()) defaultOverlayOpen = true;
        syncDefault();
      } else syncEntry(entry);
    }
  });
  const defaultMounted = new Map();
  let navigationOwners = 0, defaultMode = 'auto', defaultOverlayOpen = false, defaultOverlayWin = null, defaultOverlaySlotReady = false;
  let defaultConfig = makeDefaultConfig();
  const report = err => console.error('Scene Control panel failed', err);
)FRAME_SC_1",
R"FRAME_SC_1B(
  function serializeSurfaceCfg(id, cfg, order, modeOverride) {
    return {
      id, mode: modeOverride || cfg.mode, order: order || 0,
      anchor: cfg.anchor || 'top-left',
      x: cfg.x, y: cfg.y, right: cfg.right, bottom: cfg.bottom,
      width: cfg.width, height: cfg.height,
      minWidth: cfg.minWidth, minHeight: cfg.minHeight, maxWidth: cfg.maxWidth, maxHeight: cfg.maxHeight,
      zIndex: cfg.zIndex ?? (50 + (order || 0)),
      visible: cfg.visible !== false,
      title: cfg.title || 'Scene Control | Frame',
      resizable: cfg.resizable !== false,
      background: cfg.background || '#202020'
    };
  }

  function releaseSlot(slot) {
    if (!slot) return;
    slot.live = false;
    if (slot.ownsNavigation) { slot.ownsNavigation = false; navigationOwners = Math.max(0, navigationOwners - 1); }
    try { slot.dispose?.(); } catch (err) { report(err); }
    try { slot.root?.remove?.(); } catch {}
  }

  function syncSlotNav(slot, want) {
    if (!slot) return;
    const next = !!want;
    if (next === slot.ownsNavigation) return;
    slot.ownsNavigation = next;
    navigationOwners = Math.max(0, navigationOwners + (next ? 1 : -1));
  }

  function invokeMount(entry, win, doc, root, ownsNav) {
    const slot = { root, live: true, dispose: null, ownsNavigation: !!ownsNav };
    if (slot.ownsNavigation) navigationOwners++;
    try {
      const res = entry.mount({ window: win, document: doc, root, host: window, surface: entry.handle });
      Promise.resolve(res).then(dispose => {
        if (typeof dispose !== 'function') return;
        if (slot.live) slot.dispose = dispose;
        else try { dispose(); } catch (err) { report(err); }
      }, err => {
        if (slot.live) { root.textContent = err.message; root.setAttribute('role', 'alert'); }
        report(err);
      });
    } catch (err) {
      root.textContent = err.message;
      root.setAttribute('role', 'alert');
      report(err);
    }
    return slot;
  }

  function autoEntries() {
    const list = [];
    for (const e of entries.values()) if (e.mode === 'auto') list.push(e);
    return list;
  }

  function effectiveDefaultOverlay() {
    return defaultMode === 'overlay' || (defaultMode === 'auto' && !!hostMetrics.playerInline);
  }

  function resolvedModeOf(entry) {
    if (entry.mode === 'overlay' || entry.mode === 'window') return entry.mode;
    return effectiveDefaultOverlay() ? 'overlay' : 'window';
  }

  function snapshotOf(entry) {
    const rMode = resolvedModeOf(entry);
    const rect = rMode === 'overlay' ? computeOverlayRect(entry, hostMetrics.width, hostMetrics.height, entry.autoW || 240, entry.autoH || 120) : null;
    const isOpen = entry.mode === 'auto'
      ? (effectiveDefaultOverlay() ? (defaultOverlayOpen && defaultConfig.visible !== false) : !!hostMetrics.defaultWindowVisible)
      : (entry.mode === 'overlay' ? (!!entry.opened && entry.visible) : (!!entry.opened && !entry.closedByUser && entry.visible));
    return surfaceSnapshot(entry, rMode, isOpen, rect);
  }

  function renderDeclarative() {
    declEl.innerHTML = '';
    const autos = autoEntries();
    if (autos.length > 0 || !declarativePrograms.length) {
      declEl.hidden = true;
      return;
    }
    let any = false;
    for (const prog of declarativePrograms) {
      if (!prog.enabled || !prog.widgets?.length) continue;
      any = true;
      const box = document.createElement('div');
      box.className = 'decl-prog';
      const title = document.createElement('div');
      title.className = 'decl-title';
      title.textContent = prog.title || prog.id;
      box.append(title);
      for (const w of prog.widgets) {
        const row = document.createElement('div');
        row.className = 'decl-row';
        const lbl = document.createElement('span');
        lbl.textContent = w.label || w.id;
        row.append(lbl);
        if (w.kind === 'slider') {
          const inp = document.createElement('input');
          inp.type = 'range';
          inp.min = String(w.min ?? 0);
          inp.max = String(w.max ?? 1);
          inp.step = String(w.step > 1e-6 ? w.step : Math.max(0.01, ((w.max ?? 1) - (w.min ?? 0)) * 0.01));
          inp.value = String(w.value ?? 0);
          const val = document.createElement('span');
          val.className = 'decl-val';
          val.textContent = Number(inp.value).toFixed(2);
          inp.oninput = () => {
            val.textContent = Number(inp.value).toFixed(2);
            post({ type: 'declWidget', programId: prog.id, widgetId: w.id, kind: 'slider', value: Number(inp.value) });
          };
          row.append(inp, val);
        } else if (w.kind === 'toggle') {
          const btn = document.createElement('button');
          let state = !!w.boolVal;
          btn.textContent = state ? 'ON' : 'OFF';
          btn.onclick = () => {
            state = !state;
            btn.textContent = state ? 'ON' : 'OFF';
            post({ type: 'declWidget', programId: prog.id, widgetId: w.id, kind: 'toggle', boolVal: state });
          };
          row.append(btn);
        } else {
          const btn = document.createElement('button');
          btn.textContent = 'Run';
          btn.onclick = () => post({ type: 'declWidget', programId: prog.id, widgetId: w.id, kind: 'button', command: w.command || '' });
          row.append(btn);
        }
        box.append(row);
      }
      declEl.append(box);
    }
    declEl.hidden = !any;
  }

  function clearDefault() {
    for (const slot of defaultMounted.values()) releaseSlot(slot);
    defaultMounted.clear();
  }
)FRAME_SC_1B",
R"FRAME_SC_1C(
  function mountDefaultInto(win, doc, container, ownsNav) {
    const autos = autoEntries();
    for (const [entry, slot] of defaultMounted) {
      if (!entries.has(entry.id) || entry.mode !== 'auto') { defaultMounted.delete(entry); releaseSlot(slot); }
    }
    for (const entry of autos) {
      if (defaultMounted.has(entry)) continue;
      const section = doc.createElement('section');
      container.append(section);
      defaultMounted.set(entry, invokeMount(entry, win, doc, section, ownsNav && !entry.defaultNavigation));
    }
  }

  function syncDefault() {
    const autos = autoEntries();
    if (effectiveDefaultOverlay()) {
      if (!defaultOverlayOpen) {
        clearDefault();
        if (defaultOverlayWin) { post({ type: 'surfaceDestroy', id: '__default__' }); defaultOverlayWin = null; defaultOverlaySlotReady = false; }
        publishStatus();
        return;
      }
      post({ type: 'surfaceSync', surface: serializeSurfaceCfg('__default__', defaultConfig, 0, 'overlay') });
      if (!defaultOverlayWin) {
        defaultOverlaySlotReady = false;
        defaultOverlayWin = window.open('https://frame-control.local/surface.html?id=__default__&mode=overlay', 'frame-sc-__default__');
      } else if (defaultOverlaySlotReady) {
        try {
          const doc = defaultOverlayWin.document;
          const root = doc.getElementById('frame-surface-root') || doc.body;
          mountDefaultInto(defaultOverlayWin, doc, root, true);
        } catch {}
      }
      publishStatus();
      return;
    }
    if (defaultOverlayWin) {
      clearDefault();
      post({ type: 'surfaceDestroy', id: '__default__' });
      defaultOverlayWin = null;
      defaultOverlaySlotReady = false;
    }
    mountDefaultInto(window, document, contentEl, false);
    renderDeclarative();
    const hasDecl = !declEl.hidden;
    emptyEl.hidden = autos.length > 0 || hasDecl;
    publishStatus();
  }

  function applySurfaceRootStyling(entry, doc, root) {
    doc.title = entry.title || 'Scene Control | Frame';
    const bg = entry.background || '#202020';
    doc.documentElement.style.background = bg;
    doc.body.style.background = bg;
    if (entry.mode === 'overlay') {
      const stretchW = entry.anchor === 'stretch' || (entry.width === 'auto' && typeof entry.x === 'number' && typeof entry.right === 'number');
      const stretchH = entry.anchor === 'stretch' || (entry.height === 'auto' && typeof entry.y === 'number' && typeof entry.bottom === 'number');
      root.style.width = (entry.width === 'auto' && !stretchW) ? 'max-content' : '100%';
      root.style.height = (entry.height === 'auto' && !stretchH) ? 'max-content' : '100%';
      root.style.minHeight = (entry.height === 'auto' && !stretchH) ? '0' : '100%';
      root.style.maxWidth = Math.max(1, Math.min(typeof entry.maxWidth === 'number' ? entry.maxWidth : hostMetrics.width, hostMetrics.width)) + 'px';
      root.style.maxHeight = Math.max(1, Math.min(typeof entry.maxHeight === 'number' ? entry.maxHeight : hostMetrics.height, hostMetrics.height)) + 'px';
    } else {
      root.style.width = '100%';
      root.style.minHeight = '100%';
      root.style.height = '';
      root.style.maxWidth = '';
      root.style.maxHeight = '';
    }
  }

  function teardownSurface(entry, destroyNative = true) {
    if (entry.observer) { try { entry.observer.disconnect(); } catch {} entry.observer = null; }
    if (entry.slot) { releaseSlot(entry.slot); entry.slot = null; }
    entry.win = null;
    entry.opened = false;
    if (destroyNative) post({ type: 'surfaceDestroy', id: entry.id });
  }

  function openNativeSurface(entry) {
    entry.closedByUser = false;
    post({ type: 'surfaceSync', surface: serializeSurfaceCfg(entry.id, entry, entry.order) });
    if (!entry.opened) {
      entry.opened = true;
      const target = 'frame-sc-' + entry.id.replace(/[^A-Za-z0-9_-]/g, '_');
      entry.win = window.open('https://frame-control.local/surface.html?id=' + encodeURIComponent(entry.id) + '&mode=' + entry.mode, target);
    } else if (entry.win) {
      try {
        const doc = entry.win.document;
        const root = doc.getElementById('frame-surface-root') || doc.body;
        applySurfaceRootStyling(entry, doc, root);
      } catch {}
    }
  }

  function syncEntry(entry) {
    if (!entries.has(entry.id)) return;
    if (entry.mode === 'auto') { teardownSurface(entry, true); syncDefault(); return; }
    if (defaultMounted.has(entry)) { releaseSlot(defaultMounted.get(entry)); defaultMounted.delete(entry); syncDefault(); }
    if (entry.mode === 'overlay') {
      openNativeSurface(entry);
    } else if (entry.mode === 'window') {
      if (entry.visible) openNativeSurface(entry);
      else teardownSurface(entry, true);
    }
    publishStatus();
  }

  window.__frameSurfaceReady = (id, childWin) => {
    if (id === '__default__') {
      defaultOverlayWin = childWin;
      defaultOverlaySlotReady = true;
      try {
        const doc = childWin.document;
        const root = doc.getElementById('frame-surface-root') || doc.body;
        doc.documentElement.style.background = defaultConfig.background || '#202020';
        doc.body.style.background = defaultConfig.background || '#202020';
        clearDefault();
        mountDefaultInto(childWin, doc, root, true);
      } catch (err) { report(err); }
      publishStatus();
      return;
    }
    const entry = entries.get(id);
    if (!entry || entry.mode === 'auto') {
      post({ type: 'surfaceDestroy', id });
      return;
    }
    entry.win = childWin;
    entry.opened = true;
    try {
      const doc = childWin.document;
      const root = doc.getElementById('frame-surface-root') || doc.body;
      applySurfaceRootStyling(entry, doc, root);
      if (entry.slot) { releaseSlot(entry.slot); entry.slot = null; }
      const mountHost = doc.createElement('div');
      mountHost.setAttribute('data-surface-id', entry.id);
      root.replaceChildren(mountHost);
      entry.slot = invokeMount(entry, childWin, doc, mountHost, entry.mode === 'overlay' && entry.visible && !entry.defaultNavigation);
      if (entry.observer) { try { entry.observer.disconnect(); } catch {} entry.observer = null; }
      if (entry.mode === 'overlay' && typeof childWin.ResizeObserver === 'function') {
        const measure = () => {
          const r = root.getBoundingClientRect();
          const w = Math.max(1, Math.ceil(Math.max(r.width, root.scrollWidth || 0)));
          const h = Math.max(1, Math.ceil(Math.max(r.height, root.scrollHeight || 0)));
          if (w !== entry.autoW || h !== entry.autoH) {
            entry.autoW = w; entry.autoH = h;
            post({ type: 'surfaceMeasured', id: entry.id, width: w, height: h });
          }
        };
        entry.observer = new childWin.ResizeObserver(measure);
        entry.observer.observe(root);
        measure();
      }
    } catch (err) { report(err); }
    publishStatus();
  };

  function handleSurfaceClosedFromNative(id) {
    if (id === '__default__') {
      clearDefault();
      defaultOverlayWin = null;
      defaultOverlaySlotReady = false;
      defaultOverlayOpen = false;
      publishStatus();
      return;
    }
    const entry = entries.get(id);
    if (!entry) return;
    if (entry.observer) { try { entry.observer.disconnect(); } catch {} entry.observer = null; }
    if (entry.slot) { releaseSlot(entry.slot); entry.slot = null; }
    entry.win = null;
    entry.opened = false;
    entry.closedByUser = true;
    publishStatus();
  }

  function open(id) {
    if (id === undefined || id === null) {
      if (effectiveDefaultOverlay()) {
        defaultOverlayOpen = true;
        defaultConfig.visible = true;
        syncDefault();
        post({ type: 'defaultWindowCmd', action: 'close' });
      } else {
        post({ type: 'defaultWindowCmd', action: 'open' });
        syncDefault();
      }
      return inspect();
    }
    const entry = entries.get(id);
    if (!entry) throw Error('Unknown Scene Control surface: ' + id);
    entry.visible = true;
    if (entry.mode === 'auto') return open();
    openNativeSurface(entry);
    if (entry.mode === 'overlay' && entry.slot) syncSlotNav(entry.slot, !entry.defaultNavigation);
    post({ type: 'surfaceFocus', id: entry.id });
    publishStatus();
    return snapshotOf(entry);
  }

  function focus(id) { return open(id); }

  function close(id) {
    if (id === undefined || id === null) {
      if (effectiveDefaultOverlay()) {
        defaultOverlayOpen = false;
        syncDefault();
      } else {
        post({ type: 'defaultWindowCmd', action: 'close' });
      }
      return inspect();
    }
    const entry = entries.get(id);
    if (!entry) throw Error('Unknown Scene Control surface: ' + id);
    entry.visible = false;
    if (entry.mode === 'auto') return close();
    if (entry.mode === 'overlay') {
      if (entry.slot) syncSlotNav(entry.slot, false);
      post({ type: 'surfaceSync', surface: serializeSurfaceCfg(entry.id, entry, entry.order) });
    } else if (entry.mode === 'window') {
      teardownSurface(entry, true);
    }
    publishStatus();
    return snapshotOf(entry);
  }
)FRAME_SC_1C",
R"FRAME_SC_1D(
  function updateDefault(patch) {
    const p = validateOpts(patch, true);
    const prevEffectiveOverlay = effectiveDefaultOverlay();
    if (p.mode !== undefined) defaultMode = p.mode;
    for (const k of Object.keys(p)) if (Object.hasOwn(defaultConfig, k)) defaultConfig[k] = p[k];
    const nowOverlay = effectiveDefaultOverlay();
    if (nowOverlay !== prevEffectiveOverlay) {
      clearDefault();
      if (nowOverlay) {
        post({ type: 'defaultWindowCmd', action: 'close' });
        defaultOverlayOpen = defaultConfig.visible !== false;
      } else {
        defaultOverlayOpen = false;
        if (defaultOverlayWin) { post({ type: 'surfaceDestroy', id: '__default__' }); defaultOverlayWin = null; defaultOverlaySlotReady = false; }
      }
      syncDefault();
    } else if (nowOverlay) {
      if (defaultConfig.visible === false) defaultOverlayOpen = false;
      syncDefault();
    }
    return inspect();
  }

  function update(id, patch) {
    if (id === undefined || id === null || id === '__default__') return updateDefault(patch);
    const entry = entries.get(id);
    if (!entry) throw Error('Unknown Scene Control surface: ' + id);
    const p = validateOpts(patch, true);
    const prevMode = entry.mode;
    Object.assign(entry, p);
    if ('defaultNavigation' in p || 'visible' in p) {
      const slot = entry.slot || defaultMounted.get(entry) || null;
      const canOwnNav = entry.mode === 'overlay' || (entry.mode === 'auto' && effectiveDefaultOverlay());
      if (slot && canOwnNav) {
        const wantNav = entry.visible && (entry.mode === 'overlay' || defaultConfig.visible !== false) && !entry.defaultNavigation;
        syncSlotNav(slot, wantNav);
      }
    }
    if (entry.mode !== prevMode) {
      teardownSurface(entry, true);
      syncEntry(entry);
    } else if (entry.mode === 'overlay') {
      openNativeSurface(entry);
    } else if (entry.mode === 'window') {
      if (!entry.visible) teardownSurface(entry, true);
      else openNativeSurface(entry);
    }
    publishStatus();
    return snapshotOf(entry);
  }

  function remove(id) {
    const entry = entries.get(id);
    if (!entry) return false;
    entries.delete(id);
    if (defaultMounted.has(entry)) { releaseSlot(defaultMounted.get(entry)); defaultMounted.delete(entry); syncDefault(); }
    else teardownSurface(entry, true);
    publishStatus();
    return true;
  }

  function inspect(id) {
    if (id !== undefined && id !== null) {
      const e = entries.get(id);
      return e ? snapshotOf(e) : null;
    }
    const openState = effectiveDefaultOverlay()
      ? (defaultOverlayOpen && defaultConfig.visible !== false)
      : !!hostMetrics.defaultWindowVisible;
    return { open: openState, panels: entries.size, mode: defaultMode, fullscreen: !!hostMetrics.fullscreen, surfaces: list() };
  }

  function fullscreen(enabled) {
    if (enabled !== undefined && typeof enabled !== 'boolean') throw TypeError('fullscreen enabled must be a boolean');
    const reqId = 'fs_' + (++reqSerial);
    return new Promise((resolve, reject) => {
      pendingFullscreenReqs.set(reqId, { resolve, reject });
      post({ type: 'fullscreenReq', id: reqId, hasValue: enabled !== undefined, enabled: !!enabled });
    });
  }

  function reset() {
    for (const entry of [...entries.values()]) teardownSurface(entry, true);
    entries.clear();
    clearDefault();
    if (defaultOverlayWin) { post({ type: 'surfaceDestroy', id: '__default__' }); defaultOverlayWin = null; defaultOverlaySlotReady = false; }
    defaultOverlayOpen = false;
    defaultMode = 'auto';
    defaultConfig = makeDefaultConfig();
    syncDefault();
  }

  function setHostMetrics(m) {
    if (!m || typeof m !== 'object') return;
    if (typeof m.width === 'number' && m.width >= 1) hostMetrics.width = m.width;
    if (typeof m.height === 'number' && m.height >= 1) hostMetrics.height = m.height;
    if (typeof m.fullscreen === 'boolean') hostMetrics.fullscreen = m.fullscreen;
    if (typeof m.defaultWindowVisible === 'boolean') hostMetrics.defaultWindowVisible = m.defaultWindowVisible;
    if (typeof m.playerInline === 'boolean') hostMetrics.playerInline = m.playerInline;
    for (const entry of entries.values()) {
      if (entry.mode === 'overlay' && entry.win) {
        try {
          const doc = entry.win.document;
          const root = doc.getElementById('frame-surface-root') || doc.body;
          applySurfaceRootStyling(entry, doc, root);
        } catch {}
      }
    }
  }

  return Object.freeze({
    register, open, focus, close, update, remove, list, inspect, fullscreen, reset,
    sync: syncDefault,
    get defaultNavigation() { return navigationOwners === 0; },
    setDeclarative(list) { declarativePrograms = Array.isArray(list) ? list : []; syncDefault(); },
    setHostMetrics,
    handleSurfaceClosedFromNative
  });
})();
window.frameControl = FrameSceneControl;
)FRAME_SC_1D",
R"FRAME_SC_2(
// Synced scene document snapshot from C++
let docState = {
  token: 'init',
  ready: false,
  rootAuthorData: { version: 1, revision: 0, records: [] },
  objectAuthorData: {},
  objects: [],
  frame: 0,
  playing: false
};

const portableCore = {
  get nodes() { return docState.objects; },
  get frame() { return docState.frame; },
  get playing() { return docState.playing; },
  window,
  document,
  control: FrameSceneControl,
  resourceURL(value) {
    const raw = String(value ?? '');
    if (/^(data:|blob:)/i.test(raw)) return raw;
    if (!raw || /[\\:#]/.test(raw) || raw.startsWith('/')) throw new Error('Invalid resource path: ' + raw);
    const cleaned = raw.replace(/^(?:\.\/)+/, '');
    const parts = cleaned.split('/').filter(Boolean);
    if (!parts.length || parts.some(p => p === '.' || p === '..')) throw new Error('Resource path escapes root: ' + raw);
    return 'https://frame-assets.local/' + parts.map(p => encodeURIComponent(p)).join('/');
  },
  transaction(fn) { return typeof fn === 'function' ? fn() : undefined; },
  refresh() {},
  engine: {
    pluginLocal() { return [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]; },
    pluginSetLocal() {}
  }
};
window.frameCore = portableCore;

)FRAME_SC_2"
};
#include "frame_programs.inc"
static constexpr std::string_view kShellEnd[] = {
R"FRAME_SC_3(
// Only the document, RPC and panel adapters are WebView2-specific.
const getDocument = () => docState;
const plans = createSceneProgramPlans({
  getDocument, root: () => docState.rootAuthorData,
  descriptorError: record => record.controlDescriptorError,
  owners() {
    const groups = new Map();
    for (const o of docState.objects) {
      let a = groups.get(o.hash);
      if (!a) groups.set(o.hash, a = []);
      a.push({ ...o, authorData: docState.objectAuthorData[o.hash] });
    }
    return groups;
  }
});
const shared = createSceneProgramRuntime({
  getDocument, readPlans: plans.read, getPlan: plans.get,
  call: nativeCall, batch: nativeBatch, listTools: nativeListTools,
  getCore: () => portableCore, getControl: () => FrameSceneControl,
  onEventMask: mask => post({ type: 'eventMask', mask }),
  onStatusFlush: publishStatus
});
const runtime = window.framePrograms = Object.freeze({
  ...shared,
  status(target) {
    const value = shared.status(target);
    return target?.owner !== undefined ? value : {
      ...value, available: true, runtime: 'webview2', panels: FrameSceneControl.inspect().panels
    };
  }
});

function publishStatus() {
  try {
    post({ type: 'statusSnapshot', panels: FrameSceneControl.inspect().panels || 0, defaultNavigation: FrameSceneControl.defaultNavigation });
  } catch {}
}

window.chrome?.webview?.addEventListener('message', ev => {
  let msg = ev.data;
  if (typeof msg === 'string') { try { msg = JSON.parse(msg); } catch { return; } }
  if (!msg || typeof msg !== 'object') return;

  if (msg.type === 'aiResult') {
    const p = pendingNative.get(msg.id);
    if (!p) return;
    pendingNative.delete(msg.id);
    try {
      if (p.kind === 'listTools') p.resolve(msg.result?.tools || msg.result || []);
      else if (p.kind === 'batch') p.resolve(msg.result);
      else p.resolve(unwrapCallResponse(msg.result));
    } catch (e) { p.reject(e); }
    return;
  }

  if (msg.type === 'syncDocument') {
    const docChanged = !!msg.documentChanged || msg.token !== docState.token;
    docState = {
      token: String(msg.token ?? docState.token),
      ready: true,
      rootAuthorData: msg.rootAuthorData || { version: 1, revision: 0, records: [] },
      objectAuthorData: msg.objectAuthorData || {},
      objects: Array.isArray(msg.objects) ? msg.objects : [],
      frame: Number(msg.frame || 0),
      playing: !!msg.playing
    };
    plans.invalidate({ document: docChanged });
    if (docChanged) FrameSceneControl.reset();
    FrameSceneControl.setDeclarative(msg.declarativePrograms || []);
    runtime.reconcile();
    publishStatus();
    return;
  }

  if (msg.type === 'hostMetrics') {
    FrameSceneControl.setHostMetrics(msg);
    return;
  }

  if (msg.type === 'surfaceClosed') {
    if (typeof msg.id === 'string') FrameSceneControl.handleSurfaceClosedFromNative(msg.id);
    return;
  }

  if (msg.type === 'fullscreenResult') {
    const p = pendingFullscreenReqs.get(msg.id);
    if (p) {
      pendingFullscreenReqs.delete(msg.id);
      if (typeof msg.fullscreen === 'boolean') hostMetrics.fullscreen = msg.fullscreen;
      p.resolve({ fullscreen: !!msg.fullscreen });
    }
    return;
  }

  if (msg.type === 'sceneEvent') {
    if (msg.event) {
      docState.frame = msg.event.frame;
      docState.playing = msg.event.playing;
      void runtime.dispatchEvent(msg.event);
    }
    return;
  }

  if (msg.type === 'programCommand') {
    const { id, op, args = {} } = msg;
    Promise.resolve().then(async () => {
      if (op === 'status') return runtime.status(args);
      if (op === 'start') return runtime.start(args);
      if (op === 'stop') return runtime.stop(args);
      if (op === 'restart') return runtime.restart(args);
      if (op === 'invoke') return runtime.invoke(args);
      if (op === 'job') return runtime.poll(args);
      if (op === 'terminateContext') return runtime.terminateContext(args);
      if (op === 'beforeSave') return await runtime.runBeforeSave(args);
      if (op === 'panel' || op === 'surfaces') return runControlCommand(FrameSceneControl, op, args);
      throw new Error('Unknown program operation: ' + op);
    }).then(result => {
      post({ type: 'cmdReply', id, ok: true, result });
    }, err => {
      post({ type: 'cmdReply', id, ok: false, error: err?.message || String(err) });
    });
    return;
  }

});

post({ type: 'shellReady' });
publishStatus();
})();
</script>
</body>
</html>
)FRAME_SC_3"
};

static std::string buildSceneControlShellHtml() {
    const std::span<const std::string_view> parts[] = {kShellStart, kProgramChunks, kShellEnd};
    size_t total = 0;
    for (auto part : parts) for (auto chunk : part) total += chunk.size();
    std::string out;
    out.reserve(total);
    for (auto part : parts) for (auto chunk : part) out += chunk;
    return out;
}

struct StaWindowState;
struct NativeSurface;

struct SurfaceWndCtx {
    StaWindowState* st   = nullptr;
    NativeSurface*  surf = nullptr;
};

struct NativeSurface {
    std::string id;
    std::string mode       = "overlay"; // "overlay" | "window"
    std::string anchor     = "top-left";
    std::string title      = "Scene Control | Frame";
    std::string background = "#202020";
    bool        hasX       = false;
    bool        hasY       = false;
    bool        hasR       = false;
    bool        hasB       = false;
    f64         x          = 0.0;
    f64         y          = 0.0;
    f64         right      = 0.0;
    f64         bottom     = 0.0;
    bool        autoWidth  = true;
    bool        autoHeight = true;
    f64         width      = 240.0;
    f64         height     = 120.0;
    bool        hasMinW    = false;
    bool        hasMinH    = false;
    bool        hasMaxW    = false;
    bool        hasMaxH    = false;
    f64         minW       = 1.0;
    f64         minH       = 1.0;
    f64         maxW       = 100000.0;
    f64         maxH       = 100000.0;
    f64         autoW      = 240.0;
    f64         autoH      = 120.0;
    i64         zIndex     = 50;
    u64         order      = 0;
    bool        visible    = true;
    bool        resizable  = true;
    bool        destroying = false;
    HWND        hwnd       = nullptr;
    SurfaceWndCtx wndCtx{};
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller;
    Microsoft::WRL::ComPtr<ICoreWebView2>           webview;
};

struct StaWindowState {
    SceneControlHost* host      = nullptr;
    HWND              ownerHwnd = nullptr;
    HWND              mainHwnd  = nullptr;
    std::filesystem::path shellDir;
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> env;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller>  controller;
    Microsoft::WRL::ComPtr<ICoreWebView2>            webview;
    std::unordered_map<std::string, std::unique_ptr<NativeSurface>> surfaces;
    std::function<void()>                            drainToWeb;
    std::function<void()>                            applyShowState;
    std::function<void()>                            onHide;
    std::function<void()>                            repositionOverlays;
    std::function<void(const std::string&)>          notifySurfaceClosed;
    Microsoft::WRL::ComPtr<SurfaceDispatch> surfaceCalls;
    EventRegistrationToken navigationToken{};

    HRESULT installSurfaceCalls() {
        using namespace Microsoft::WRL;
        surfaceCalls = Make<SurfaceDispatch>();
        auto guard = Callback<ICoreWebView2NavigationStartingEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                LPWSTR url = nullptr;
                const bool local = SUCCEEDED(args->get_Uri(&url)) && url &&
                                   std::wstring_view(url) == kControlShellUrl;
                CoTaskMemFree(url);
                return local ? S_OK : args->put_Cancel(TRUE);
            });
        if (!surfaceCalls || !guard) return E_OUTOFMEMORY;
        HRESULT hr = webview->add_NavigationStarting(guard.Get(), &navigationToken);
        if (FAILED(hr)) return hr;
        VARIANT automation{};
        automation.vt = VT_DISPATCH;
        automation.pdispVal = surfaceCalls.Get();
        return webview->AddHostObjectToScript(kSurfaceHostName, &automation);
    }
    void closeShell() {
        if (surfaceCalls) {
            surfaceCalls->disconnect();
            webview->RemoveHostObjectFromScript(kSurfaceHostName);
            webview->remove_NavigationStarting(navigationToken);
            surfaceCalls.Reset();
        }
        if (controller) controller->Close();
        controller.Reset();
        webview.Reset();
        env.Reset();
    }
};

void parseHexRgb(std::string_view bg, u8& outR, u8& outG, u8& outB) {
    outR = 0x20u; outG = 0x20u; outB = 0x20u;
    if (bg.empty() || bg[0] != '#') return;
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    if (bg.size() == 4u) {
        const int r = hex(bg[1]), g = hex(bg[2]), b = hex(bg[3]);
        if (r >= 0 && g >= 0 && b >= 0) {
            outR = static_cast<u8>(r * 17);
            outG = static_cast<u8>(g * 17);
            outB = static_cast<u8>(b * 17);
        }
    } else if (bg.size() >= 7u) {
        const int r1 = hex(bg[1]), r2 = hex(bg[2]), g1 = hex(bg[3]), g2 = hex(bg[4]), b1 = hex(bg[5]), b2 = hex(bg[6]);
        if (r1 >= 0 && r2 >= 0 && g1 >= 0 && g2 >= 0 && b1 >= 0 && b2 >= 0) {
            outR = static_cast<u8>((r1 << 4) | r2);
            outG = static_cast<u8>((g1 << 4) | g2);
            outB = static_cast<u8>((b1 << 4) | b2);
        }
    }
}

std::string urlDecodeUtf8(std::string_view src) {
    std::string out;
    out.reserve(src.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < src.size(); ++i) {
        if (src[i] == '%' && i + 2u < src.size()) {
            const int hi = hex(src[i + 1u]), lo = hex(src[i + 2u]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2u;
                continue;
            }
        } else if (src[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(src[i]);
    }
    return out;
}

std::string extractQueryParamUtf8(std::string_view uri, std::string_view key) {
    const size_t q = uri.find('?');
    if (q == std::string_view::npos) return {};
    size_t pos = q + 1u;
    while (pos < uri.size()) {
        size_t amp = uri.find('&', pos);
        if (amp == std::string_view::npos) amp = uri.size();
        const std::string_view pair = uri.substr(pos, amp - pos);
        const size_t eq = pair.find('=');
        if (eq != std::string_view::npos && pair.substr(0, eq) == key) {
            return urlDecodeUtf8(pair.substr(eq + 1u));
        }
        pos = amp + 1u;
    }
    return {};
}

struct DipRect {
    f64 x = 0.0;
    f64 y = 0.0;
    f64 w = 240.0;
    f64 h = 120.0;
};

DipRect computeOverlayRectDip(const NativeSurface& s, f64 vpW, f64 vpH) {
    using namespace editor::scene_control;
    SurfaceConfig cfg{};
    cfg.flags = 0u;
    cfg.flags2 = 0u;
    if (!parseSurfaceAnchor(s.anchor, cfg.anchor)) cfg.anchor = SurfaceAnchor::TopLeft;
    if (s.hasX) cfg.flags |= kSurfHasX;
    if (s.hasY) cfg.flags |= kSurfHasY;
    if (s.hasR) cfg.flags |= kSurfHasRight;
    if (s.hasB) cfg.flags |= kSurfHasBottom;
    if (s.autoWidth) cfg.flags |= kSurfWidthAuto;
    if (s.autoHeight) cfg.flags |= kSurfHeightAuto;
    if (s.hasMinW) cfg.flags |= kSurfHasMinW;
    if (s.hasMinH) cfg.flags |= kSurfHasMinH;
    if (s.hasMaxW) cfg.flags2 |= kSurfHasMaxW;
    if (s.hasMaxH) cfg.flags2 |= kSurfHasMaxH;
    cfg.x = s.x; cfg.y = s.y; cfg.right = s.right; cfg.bottom = s.bottom;
    cfg.width = s.width; cfg.height = s.height;
    cfg.minW = s.minW; cfg.minH = s.minH; cfg.maxW = s.maxW; cfg.maxH = s.maxH;
    const OverlayRect r = computeOverlayRect(cfg, vpW, vpH, s.autoW, s.autoH);
    return {static_cast<f64>(r.x), static_cast<f64>(r.y), static_cast<f64>(r.width), static_cast<f64>(r.height)};
}

void applySurfaceConfigFromJson(const FrameValue& sj, NativeSurface& s) {
    if (const auto* v = sj.findKey("mode"); v && v->kind == FrameValue::Kind::String) s.mode = v->strVal;
    if (const auto* v = sj.findKey("anchor"); v && v->kind == FrameValue::Kind::String) s.anchor = v->strVal;
    if (const auto* v = sj.findKey("title"); v && v->kind == FrameValue::Kind::String) s.title = v->strVal;
    if (const auto* v = sj.findKey("background"); v && v->kind == FrameValue::Kind::String) s.background = v->strVal;
    if (const auto* v = sj.findKey("order"); v && v->kind == FrameValue::Kind::Double) s.order = static_cast<u64>(std::max(0.0, v->dblVal));
    if (const auto* v = sj.findKey("zIndex"); v && v->kind == FrameValue::Kind::Double) s.zIndex = std::llround(v->dblVal);
    if (const auto* v = sj.findKey("visible"); v && v->kind == FrameValue::Kind::Bool) s.visible = v->boolVal;
    if (const auto* v = sj.findKey("resizable"); v && v->kind == FrameValue::Kind::Bool) s.resizable = v->boolVal;

    auto readOptNum = [&](const char* key, bool& has, f64& dst) {
        if (const auto* v = sj.findKey(key)) {
            if (v->kind == FrameValue::Kind::Double) { has = true; dst = v->dblVal; }
            else if (v->kind == FrameValue::Kind::Null) { has = false; dst = 0.0; }
        }
    };
    readOptNum("x", s.hasX, s.x);
    readOptNum("y", s.hasY, s.y);
    readOptNum("right", s.hasR, s.right);
    readOptNum("bottom", s.hasB, s.bottom);
    readOptNum("minWidth", s.hasMinW, s.minW);
    readOptNum("minHeight", s.hasMinH, s.minH);
    readOptNum("maxWidth", s.hasMaxW, s.maxW);
    readOptNum("maxHeight", s.hasMaxH, s.maxH);

    if (const auto* v = sj.findKey("width")) {
        if (v->kind == FrameValue::Kind::Double && v->dblVal >= 1.0) { s.autoWidth = false; s.width = v->dblVal; }
        else { s.autoWidth = true; }
    }
    if (const auto* v = sj.findKey("height")) {
        if (v->kind == FrameValue::Kind::Double && v->dblVal >= 1.0) { s.autoHeight = false; s.height = v->dblVal; }
        else { s.autoHeight = true; }
    }
}

void destroyNativeSurfaceHandles(NativeSurface& surf) {
    surf.destroying = true;
    if (surf.controller) {
        surf.controller->Close();
        surf.controller.Reset();
    }
    surf.webview.Reset();
    if (surf.hwnd) {
        SetWindowLongPtrW(surf.hwnd, GWLP_USERDATA, 0);
        DestroyWindow(surf.hwnd);
        surf.hwnd = nullptr;
    }
}

LRESULT CALLBACK surfaceWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<SurfaceWndCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_SIZE:
        if (ctx && ctx->surf && ctx->surf->controller) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            ctx->surf->controller->put_Bounds(rc);
        }
        return 0;
    case WM_CLOSE:
        if (ctx && ctx->surf && ctx->st) {
            if (ctx->surf->mode == "overlay" && !ctx->surf->destroying) {
                return 0; // Chromeless overlays do not close via Alt+F4
            }
            const std::string closedId = ctx->surf->id;
            StaWindowState* st = ctx->st;
            destroyNativeSurfaceHandles(*ctx->surf);
            st->surfaces.erase(closedId);
            if (st->notifySurfaceClosed) st->notifySurfaceClosed(closedId);
        }
        return 0;
    case WM_ERASEBKGND: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        u8 r = 0x20u, g = 0x20u, b = 0x20u;
        if (ctx && ctx->surf) parseHexRgb(ctx->surf->background, r, g, b);
        HBRUSH br = CreateSolidBrush(RGB(r, g, b));
        FillRect(reinterpret_cast<HDC>(wParam), &rc, br);
        DeleteObject(br);
        return 1;
    }
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

LRESULT CALLBACK sceneControlWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<StaWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_SIZE:
        if (st && st->controller) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            st->controller->put_Bounds(rc);
        }
        return 0;
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        if (st && st->onHide) st->onHide();
        return 0;
    case kWmDrainToWeb:
        if (st && st->drainToWeb) st->drainToWeb();
        return 0;
    case kWmShowState:
        if (st && st->applyShowState) st->applyShowState();
        return 0;
    case kWmSyncOverlays:
        if (st && st->repositionOverlays) st->repositionOverlays();
        return 0;
    case kWmShutdown:
        if (st) {
            for (auto& [sid, sp] : st->surfaces) {
                (void)sid;
                if (sp) destroyNativeSurfaceHandles(*sp);
            }
            st->surfaces.clear();
            st->closeShell();
        }
        DestroyWindow(hwnd);
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH br = CreateSolidBrush(RGB(0x20, 0x20, 0x20));
        FillRect(reinterpret_cast<HDC>(wParam), &rc, br);
        DeleteObject(br);
        return 1;
    }
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

#endif // FRAME_HAS_WEBVIEW2

} // namespace

SceneControlHost::~SceneControlHost() {
    shutdown();
}

bool SceneControlHost::isCompiledWithWebView2() const {
#if defined(FRAME_HAS_WEBVIEW2) && FRAME_HAS_WEBVIEW2
    return true;
#else
    return false;
#endif
}

bool SceneControlHost::hasReadySceneControlProgram(const SceneStore& scene) {
    for (const auto& [ownerGuid, env] : scene.authorData().all()) {
        if (ownerGuid.isValid()) {
            const EntityId eid = scene.findByGuid(ownerGuid);
            if (!eid.isValid() || !scene.isAlive(eid) ||
                (scene.flags()[scene.toDense(eid)] & kEntityEnabled) == 0u) {
                continue;
            }
        }
        for (const auto& [rid, rec] : env.records) {
            (void)rid;
            if (recordIsReadySceneControl(rec)) return true;
        }
    }
    return false;
}

bool SceneControlHost::hasAnySceneControlProgram(const SceneStore& scene) {
    for (const auto& [ownerGuid, env] : scene.authorData().all()) {
        (void)ownerGuid;
        for (const auto& [rid, rec] : env.records) {
            (void)rid;
            if (isSceneControl(rec)) return true;
        }
    }
    return false;
}

std::string SceneControlHost::lastError() const {
    std::lock_guard<std::mutex> lk(stateMutex_);
    return lastError_;
}

editor::CommandResult SceneControlHost::idleStatus() const {
    using namespace editor::reply;
    auto value = object(7);
    field(value, "available", isCompiledWithWebView2());
    field(value, "runtime", "webview2");
    field(value, "ready", shellReady_.load());
    field(value, "open", windowVisible_.load());
    field(value, "panels", panelCount_.load());
    field(value, "instances", array());
    field(value, "contexts", array());
    return editor::CommandResult::data(std::move(value));
}

bool SceneControlHost::open(HWND ownerHwnd) {
    if (!isCompiledWithWebView2()) return false;
    if (!ensureThreadStarted(ownerHwnd, true)) return false;
    enqueueShowCommand(true, true);
    return true;
}

bool SceneControlHost::ensureBackgroundRuntime(HWND ownerHwnd) {
    if (!isCompiledWithWebView2()) return false;
    return ensureThreadStarted(ownerHwnd, false);
}

void SceneControlHost::closeWindow() {
    if (!threadStarted_.load(std::memory_order_acquire)) return;
    enqueueShowCommand(false, false);
}

void SceneControlHost::updateViewportMetrics(const HostViewportMetrics& metrics) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(metricsMutex_);
        if (!hasViewportMetrics_ ||
            viewportMetrics_.clientScreenX != metrics.clientScreenX ||
            viewportMetrics_.clientScreenY != metrics.clientScreenY ||
            std::abs(viewportMetrics_.vpX - metrics.vpX) > 0.5f ||
            std::abs(viewportMetrics_.vpY - metrics.vpY) > 0.5f ||
            std::abs(viewportMetrics_.vpW - metrics.vpW) > 0.5f ||
            std::abs(viewportMetrics_.vpH - metrics.vpH) > 0.5f ||
            std::abs(viewportMetrics_.dpiScale - metrics.dpiScale) > 0.001f ||
            viewportMetrics_.visible != metrics.visible ||
            viewportMetrics_.minimized != metrics.minimized ||
            viewportMetrics_.fullscreen != metrics.fullscreen) {
            viewportMetrics_ = metrics;
            hasViewportMetrics_ = true;
            changed = true;
        }
    }
    if (changed) {
        if (HWND h = hwnd_.load(std::memory_order_acquire)) {
            PostMessageW(h, kWmSyncOverlays, 0, 0);
        }
    }
}

void SceneControlHost::setPlayerInlineMode(bool inlineMode) {
    playerInlineMode_.store(inlineMode, std::memory_order_release);
    if (HWND h = hwnd_.load(std::memory_order_acquire)) {
        PostMessageW(h, kWmSyncOverlays, 0, 0);
    }
}

void SceneControlHost::setPlayerAssetsRoot(const std::filesystem::path& assetsDir,
                                           const std::filesystem::path& fallbackDir) {
    std::lock_guard<std::mutex> lk(metricsMutex_);
    playerAssetsDir_         = assetsDir;
    playerFallbackAssetsDir_ = fallbackDir;
}

void SceneControlHost::setFullscreenHandler(std::function<bool(std::optional<bool>)> handler) {
    std::lock_guard<std::mutex> lk(metricsMutex_);
    fullscreenHandler_ = std::move(handler);
}

void pumpOwnerSendMessagesIfSameThread(HWND owner) {
    if (!owner) return;
    if (GetWindowThreadProcessId(owner, nullptr) != GetCurrentThreadId()) return;
    MSG msg{};
    // Dispatch pending system messages without consuming posted input.
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
}

void SceneControlHost::shutdown() {
    if (!threadStarted_.exchange(false, std::memory_order_acq_rel)) return;
    stopRequested_.store(true, std::memory_order_seq_cst);
    if (HWND h = hwnd_.load(std::memory_order_seq_cst)) {
        PostMessageW(h, kWmShutdown, 0, 0);
    }
    if (staThread_.joinable()) {
        const HWND owner = ownerHwnd_.load(std::memory_order_acquire);
        if (owner && GetWindowThreadProcessId(owner, nullptr) == GetCurrentThreadId()) {
            HANDLE hThread = static_cast<HANDLE>(staThread_.native_handle());
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < deadline) {
                const DWORD w = MsgWaitForMultipleObjects(1u, &hThread, FALSE, 25u, QS_SENDMESSAGE);
                if (w == WAIT_OBJECT_0) break;
                pumpOwnerSendMessagesIfSameThread(owner);
            }
        }
        staThread_.join();
    }
    hwnd_.store(nullptr, std::memory_order_release);
    shellReady_.store(false, std::memory_order_release);
    windowVisible_.store(false, std::memory_order_release);
    panelCount_.store(0u, std::memory_order_release);
}

bool SceneControlHost::ensureThreadStarted(HWND ownerHwnd, bool showInitially) {
#if defined(FRAME_HAS_WEBVIEW2) && FRAME_HAS_WEBVIEW2
    bool expected = false;
    if (threadStarted_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        stopRequested_.store(false, std::memory_order_release);
        initFailed_.store(false, std::memory_order_release);
        shellReady_.store(false, std::memory_order_release);
        staThread_ = std::thread([this, ownerHwnd, showInitially]() {
            staThreadMain(ownerHwnd, showInitially);
        });
    }
    return true;
#else
    (void)ownerHwnd;
    (void)showInitially;
    return false;
#endif
}

void SceneControlHost::enqueueToWeb(std::string jsonUtf8) {
    {
        std::lock_guard<std::mutex> lk(toWebMutex_);
        toWebQueue_.push_back(std::move(jsonUtf8));
    }
    if (HWND h = hwnd_.load(std::memory_order_acquire)) {
        PostMessageW(h, kWmDrainToWeb, 0, 0);
    }
}

void SceneControlHost::enqueueShowCommand(bool show, bool focus) {
    pendingShowState_.store(show ? (focus ? 1 : 3) : 2, std::memory_order_release);
    if (HWND h = hwnd_.load(std::memory_order_acquire)) {
        PostMessageW(h, kWmShowState, 0, 0);
    }
}

void SceneControlHost::staThreadMain(HWND ownerHwnd, bool showInitially) {
#if defined(FRAME_HAS_WEBVIEW2) && FRAME_HAS_WEBVIEW2
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool didCoInit = SUCCEEDED(coHr);

    static constexpr wchar_t kClassName[]        = L"FrameSceneControlWebView2Wnd";
    static constexpr wchar_t kSurfaceClassName[] = L"FrameSceneControlSurfaceWnd";
    static std::once_flag classRegistered;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    std::call_once(classRegistered, [hInst] {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = sceneControlWndProc;
        wc.hInstance     = hInst;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);

        WNDCLASSEXW swc{};
        swc.cbSize        = sizeof(swc);
        swc.style         = CS_HREDRAW | CS_VREDRAW;
        swc.lpfnWndProc   = surfaceWndProc;
        swc.hInstance     = hInst;
        swc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        swc.hbrBackground = nullptr;
        swc.lpszClassName = kSurfaceClassName;
        RegisterClassExW(&swc);
    });

    ownerHwnd_.store(ownerHwnd, std::memory_order_release);
    const UINT dpi = ownerHwnd ? GetDpiForWindow(ownerHwnd) : 96u;
    const int winW = MulDiv(420, static_cast<int>(dpi), 96);
    const int winH = MulDiv(520, static_cast<int>(dpi), 96);

    // The render thread can be waiting on a GPU fence. Never join its input queue
    // via Win32 ownership. Overlay placement uses the published host metrics.
    HWND hwnd = CreateWindowExW(
        0, kClassName, L"Scene Control | Frame",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, winW, winH,
        nullptr, nullptr, hInst, nullptr);
    if (!hwnd) {
        {
            std::lock_guard<std::mutex> lk(stateMutex_);
            lastError_ = "Failed to create Scene Control Win32 window";
        }
        initFailed_.store(true, std::memory_order_release);
        if (didCoInit) CoUninitialize();
        return;
    }

    // Match Frame dark titlebar chrome (#000000 caption, #cfcfcf title text)
    auto applyDarkChrome = [](HWND h) {
        const BOOL darkMode = TRUE;
        DwmSetWindowAttribute(h, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));
        const COLORREF capColor = RGB(0, 0, 0);
        const COLORREF txtColor = RGB(0xCF, 0xCF, 0xCF);
        DwmSetWindowAttribute(h, 35 /*DWMWA_CAPTION_COLOR*/, &capColor, sizeof(capColor));
        DwmSetWindowAttribute(h, 36 /*DWMWA_TEXT_COLOR*/,    &txtColor, sizeof(txtColor));
    };
    applyDarkChrome(hwnd);

    StaWindowState st{};
    st.host      = this;
    st.ownerHwnd = ownerHwnd;
    st.mainHwnd  = hwnd;

    auto readMetricsSnapshot = [this]() -> HostViewportMetrics {
        std::lock_guard<std::mutex> lk(metricsMutex_);
        if (hasViewportMetrics_) return viewportMetrics_;
        HostViewportMetrics fallback{};
        fallback.visible = (ownerHwnd_.load(std::memory_order_acquire) != nullptr);
        return fallback;
    };

    auto pushHostMetricsToWeb = [this, &readMetricsSnapshot](bool starting = false) {
        if (!starting && !shellReady_.load(std::memory_order_acquire)) return;
        const HostViewportMetrics m = readMetricsSnapshot();
        const f64 d = std::max<f64>(m.dpiScale, 0.5);
        const f64 wDip = std::max(1.0, static_cast<f64>(m.vpW) / d);
        const f64 hDip = std::max(1.0, static_cast<f64>(m.vpH) / d);
        std::ostringstream oss;
        oss << "{\"type\":\"hostMetrics\",\"width\":" << std::round(wDip)
            << ",\"height\":" << std::round(hDip)
            << ",\"fullscreen\":" << (m.fullscreen ? "true" : "false")
            << ",\"defaultWindowVisible\":" << (windowVisible_.load(std::memory_order_acquire) ? "true" : "false")
            << ",\"playerInline\":" << (playerInlineMode_.load(std::memory_order_acquire) ? "true" : "false") << "}";
        enqueueToWeb(oss.str());
    };

    st.repositionOverlays = [&st, &readMetricsSnapshot, &pushHostMetricsToWeb]() {
        const HostViewportMetrics m = readMetricsSnapshot();
        const f64 d = std::max<f64>(m.dpiScale, 0.5);
        const f64 vpWDip = std::max(1.0, static_cast<f64>(m.vpW) / d);
        const f64 vpHDip = std::max(1.0, static_cast<f64>(m.vpH) / d);

        std::vector<NativeSurface*> overlays;
        overlays.reserve(st.surfaces.size());
        for (auto& [sid, sp] : st.surfaces) {
            (void)sid;
            if (!sp || !sp->hwnd) continue;
            if (sp->mode == "overlay") overlays.push_back(sp.get());
        }
        std::sort(overlays.begin(), overlays.end(), [](const NativeSurface* a, const NativeSurface* b) {
            if (a->zIndex != b->zIndex) return a->zIndex < b->zIndex;
            return a->order < b->order;
        });

        const bool hostCanShow = (st.ownerHwnd != nullptr) && m.visible && !m.minimized && m.vpW >= 2.0f && m.vpH >= 2.0f;
        for (NativeSurface* surf : overlays) {
            const DipRect dr = computeOverlayRectDip(*surf, vpWDip, vpHDip);
            const int sx = m.clientScreenX + static_cast<int>(std::lround(static_cast<f64>(m.vpX) + dr.x * d));
            const int sy = m.clientScreenY + static_cast<int>(std::lround(static_cast<f64>(m.vpY) + dr.y * d));
            const int sw = std::max(1, static_cast<int>(std::lround(dr.w * d)));
            const int sh = std::max(1, static_cast<int>(std::lround(dr.h * d)));
            const bool show = hostCanShow && surf->visible;
            SetWindowPos(surf->hwnd, HWND_TOP, sx, sy, sw, sh,
                         SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
            if (surf->controller) {
                RECT cr{0, 0, sw, sh};
                surf->controller->put_Bounds(cr);
                surf->controller->put_IsVisible(show ? TRUE : FALSE);
            }
        }
        pushHostMetricsToWeb();
    };

    st.notifySurfaceClosed = [this](const std::string& closedId) {
        if (shellReady_.load(std::memory_order_acquire)) {
            enqueueToWeb("{\"type\":\"surfaceClosed\",\"id\":" + jsonEscape(closedId) + "}");
        }
    };

    st.onHide = [this, &pushHostMetricsToWeb]() {
        windowVisible_.store(false, std::memory_order_release);
        pushHostMetricsToWeb();
    };
    st.applyShowState = [this, hwnd, &pushHostMetricsToWeb]() {
        const int cmd = pendingShowState_.exchange(0, std::memory_order_acq_rel);
        if (cmd == 1 || cmd == 3) {
            ShowWindow(hwnd, SW_SHOW);
            if (cmd == 1) SetForegroundWindow(hwnd);
            windowVisible_.store(true, std::memory_order_release);
            pushHostMetricsToWeb();
        } else if (cmd == 2) {
            ShowWindow(hwnd, SW_HIDE);
            windowVisible_.store(false, std::memory_order_release);
            pushHostMetricsToWeb();
        }
    };
    st.drainToWeb = [this, &st]() {
        if (!st.webview || !shellReady_.load(std::memory_order_acquire)) return;
        std::deque<std::string> batch;
        {
            std::lock_guard<std::mutex> lk(toWebMutex_);
            batch.swap(toWebQueue_);
        }
        for (const auto& msg : batch) {
            const std::wstring w = utf8ToWide(msg);
            if (!w.empty()) st.webview->PostWebMessageAsJson(w.c_str());
        }
    };

    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));
    hwnd_.store(hwnd, std::memory_order_seq_cst);
    // shutdown() can race window creation, before an HWND can receive a post.
    if (stopRequested_.load(std::memory_order_seq_cst)) {
        DestroyWindow(hwnd);
        hwnd_.store(nullptr, std::memory_order_release);
        ownerHwnd_.store(nullptr, std::memory_order_release);
        if (didCoInit) CoUninitialize();
        return;
    }

    if (showInitially) {
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        windowVisible_.store(true, std::memory_order_release);
    }

    // Determine writable per-user WebView2 data folder (%LOCALAPPDATA%\Frame\WebView2)
    std::wstring userDataDir;
    wchar_t localApp[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH) > 0) {
        userDataDir = std::wstring(localApp) + L"\\Frame\\WebView2";
    } else {
        wchar_t tmpDir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmpDir);
        userDataDir = std::wstring(tmpDir) + L"FrameWebView2";
    }
    std::error_code ec;
    std::filesystem::create_directories(userDataDir, ec);
    // Reuse idle profile directories across launches. Concurrent hosts hold
    // exclusive leases so their shell files and browser state cannot collide.
    HANDLE lease = INVALID_HANDLE_VALUE;
    for (unsigned slot = 0; ; ++slot) {
        const auto path = std::filesystem::path(userDataDir) / (L"host-" + std::to_wstring(slot));
        std::filesystem::create_directories(path, ec);
        if (!ec) {
            lease = CreateFileW((path / L"session.lock").c_str(), GENERIC_WRITE, 0, nullptr,
                                OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (lease != INVALID_HANDLE_VALUE) { userDataDir = path.wstring(); break; }
            if (GetLastError() == ERROR_SHARING_VIOLATION) continue;
        }
        userDataDir += L"\\host-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetCurrentThreadId());
        break;
    }
    const std::filesystem::path shellDir = std::filesystem::path(userDataDir) / L"shell";
    std::filesystem::create_directories(shellDir, ec);
    st.shellDir = shellDir;
    const std::string shellHtml = buildSceneControlShellHtml();
    {
        std::ofstream shellOut(shellDir / L"index.html", std::ios::binary | std::ios::trunc);
        if (shellOut) {
            shellOut.write(shellHtml.data(), static_cast<std::streamsize>(shellHtml.size()));
        }
    }
    {
        std::ofstream surfOut(shellDir / L"surface.html", std::ios::binary | std::ios::trunc);
        if (surfOut) {
            surfOut.write(kSceneControlSurfaceHtml.data(), static_cast<std::streamsize>(kSceneControlSurfaceHtml.size()));
        }
    }

    auto attachAssetsHandler = [this, &st](ICoreWebView2* wv) {
        if (!wv) return;
        wv->AddWebResourceRequestedFilter(L"https://frame-assets.local/*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        EventRegistrationToken tok{};
        auto handler = Microsoft::WRL::Callback<ICoreWebView2WebResourceRequestedEventHandler>([this, &st](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
            Microsoft::WRL::ComPtr<ICoreWebView2WebResourceRequest> req;
            if (FAILED(args->get_Request(&req)) || !req || !st.env) return S_OK;
            LPWSTR uriW = nullptr;
            req->get_Uri(&uriW);
            const std::string uri = uriW ? wideToUtf8(uriW) : std::string{};
            if (uriW) CoTaskMemFree(uriW);

            constexpr std::string_view kPrefix = "https://frame-assets.local/";
            if (!uri.starts_with(kPrefix)) return S_OK;
            std::string relEnc = uri.substr(kPrefix.size());
            if (const size_t q = relEnc.find('?'); q != std::string::npos) relEnc.resize(q);
            if (const size_t h = relEnc.find('#'); h != std::string::npos) relEnc.resize(h);

            std::string relUtf8;
            relUtf8.reserve(relEnc.size());
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            bool valid = !relEnc.empty();
            for (size_t i = 0; i < relEnc.size() && valid; ++i) {
                unsigned char ch = static_cast<unsigned char>(relEnc[i]);
                if (ch == '%') {
                    if (i + 2u >= relEnc.size() || hexVal(relEnc[i + 1u]) < 0 || hexVal(relEnc[i + 2u]) < 0) { valid = false; break; }
                    ch = static_cast<unsigned char>(hexVal(relEnc[i + 1u]) * 16 + hexVal(relEnc[i + 2u]));
                    i += 2u;
                }
                if (ch < 32u || ch == '\\' || ch == ':') { valid = false; break; }
                relUtf8.push_back(static_cast<char>(ch));
            }
            const std::filesystem::path relPath = valid ? pathFromUtf8(relUtf8).lexically_normal() : std::filesystem::path{};
            if (relPath.empty() || relPath.is_absolute()) valid = false;
            if (valid) {
                for (const auto& seg : relPath) {
                    const std::string s = pathToUtf8(seg);
                    if (s == "." || s == "..") { valid = false; break; }
                }
            }

            std::filesystem::path primaryDir, fallbackDir;
            {
                std::lock_guard<std::mutex> lk(metricsMutex_);
                primaryDir  = playerAssetsDir_;
                fallbackDir = playerFallbackAssetsDir_;
            }

            std::vector<u8> bytes;
            bool found = false;
            auto tryLoadUnder = [&](const std::filesystem::path& root) -> bool {
                if (root.empty()) return false;
                std::error_code ec;
                const auto canRoot = std::filesystem::weakly_canonical(root, ec);
                if (ec) return false;
                const auto cand = std::filesystem::weakly_canonical(canRoot / relPath, ec);
                if (ec || !std::filesystem::is_regular_file(cand, ec) || ec) return false;
                const auto within = cand.lexically_relative(canRoot);
                if (within.empty() || within.is_absolute() || *within.begin() == "..") return false;
                std::ifstream f(cand, std::ios::binary | std::ios::ate);
                if (!f.is_open()) return false;
                const auto sz = f.tellg();
                if (sz < 0) return false;
                bytes.resize(static_cast<size_t>(sz));
                f.seekg(0, std::ios::beg);
                if (sz > 0) f.read(reinterpret_cast<char*>(bytes.data()), sz);
                return f.good();
            };
            if (valid) {
                found = tryLoadUnder(primaryDir) || tryLoadUnder(fallbackDir);
            }

            auto mimeForW = [](std::string low) -> std::wstring {
                for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (low.ends_with(".json")) return L"application/json";
                if (low.ends_with(".js") || low.ends_with(".mjs")) return L"text/javascript";
                if (low.ends_with(".wasm")) return L"application/wasm";
                if (low.ends_with(".svg"))  return L"image/svg+xml";
                if (low.ends_with(".png"))  return L"image/png";
                if (low.ends_with(".jpg") || low.ends_with(".jpeg")) return L"image/jpeg";
                if (low.ends_with(".webp")) return L"image/webp";
                if (low.ends_with(".txt") || low.ends_with(".csv")) return L"text/plain; charset=utf-8";
                if (low.ends_with(".html")) return L"text/html; charset=utf-8";
                if (low.ends_with(".css"))  return L"text/css; charset=utf-8";
                if (low.ends_with(".hash")) return L"application/x-frame-hash";
                return L"application/octet-stream";
            };

            if (!found) {
                Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> resp;
                if (SUCCEEDED(st.env->CreateWebResourceResponse(nullptr, 404, L"Not Found",
                                                                L"Access-Control-Allow-Origin: *\r\n", &resp)) && resp) {
                    args->put_Response(resp.Get());
                }
                return S_OK;
            }
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, std::max<size_t>(bytes.size(), 1u));
            if (hMem) {
                if (!bytes.empty()) {
                    if (void* dst = GlobalLock(hMem)) {
                        std::memcpy(dst, bytes.data(), bytes.size());
                        GlobalUnlock(hMem);
                    }
                }
                Microsoft::WRL::ComPtr<IStream> stream;
                if (SUCCEEDED(CreateStreamOnHGlobal(hMem, TRUE, &stream)) && stream) {
                    ULARGE_INTEGER uli{};
                    uli.QuadPart = bytes.size();
                    stream->SetSize(uli);
                    const std::wstring headers = L"Content-Type: " + mimeForW(relUtf8) +
                                                 L"\r\nAccess-Control-Allow-Origin: *\r\n";
                    Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> resp;
                    if (SUCCEEDED(st.env->CreateWebResourceResponse(stream.Get(), 200, L"OK", headers.c_str(), &resp)) && resp) {
                        args->put_Response(resp.Get());
                    }
                } else {
                    GlobalFree(hMem);
                }
            }
            return S_OK;
        });
        wv->add_WebResourceRequested(handler.Get(), &tok);
    };

    auto attachNewWindowHandler = std::make_shared<std::function<void(ICoreWebView2*)>>();
    *attachNewWindowHandler = [this, hInst, &st, &readMetricsSnapshot, &applyDarkChrome, attachNewWindowHandler, attachAssetsHandler](ICoreWebView2* wv) {
        if (!wv) return;
        EventRegistrationToken nwTok{};
        auto nwHandler = Microsoft::WRL::Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [this, hInst, &st, &readMetricsSnapshot, &applyDarkChrome, attachNewWindowHandler, attachAssetsHandler](
                ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                if (!args || !st.env) return S_OK;
                LPWSTR uriW = nullptr;
                args->get_Uri(&uriW);
                const std::string uri = uriW ? wideToUtf8(uriW) : "";
                if (uriW) CoTaskMemFree(uriW);
                if (!uri.starts_with("https://frame-control.local/surface.html")) return S_OK;

                const std::string sid  = extractQueryParamUtf8(uri, "id");
                const std::string mode = extractQueryParamUtf8(uri, "mode");
                if (sid.empty()) return S_OK;

                auto& up = st.surfaces[sid];
                if (!up) {
                    up = std::make_unique<NativeSurface>();
                    up->id = sid;
                }
                NativeSurface* surf = up.get();
                if (!mode.empty()) surf->mode = mode;
                if (surf->hwnd || surf->controller) {
                    destroyNativeSurfaceHandles(*surf);
                }
                surf->destroying = false;
                surf->wndCtx = {&st, surf};

                const HostViewportMetrics m = readMetricsSnapshot();
                const f64 d = std::max<f64>(m.dpiScale, 0.5);
                HWND childHwnd = nullptr;
                if (surf->mode == "overlay") {
                    const DipRect dr = computeOverlayRectDip(*surf, std::max(1.0, m.vpW / d), std::max(1.0, m.vpH / d));
                    const int sx = m.clientScreenX + static_cast<int>(std::lround(static_cast<f64>(m.vpX) + dr.x * d));
                    const int sy = m.clientScreenY + static_cast<int>(std::lround(static_cast<f64>(m.vpY) + dr.y * d));
                    const int sw = std::max(1, static_cast<int>(std::lround(dr.w * d)));
                    const int sh = std::max(1, static_cast<int>(std::lround(dr.h * d)));
                    childHwnd = CreateWindowExW(
                        WS_EX_TOOLWINDOW,
                        kSurfaceClassName,
                        L"",
                        WS_POPUP | WS_CLIPSIBLINGS,
                        sx, sy, sw, sh,
                        nullptr, nullptr, hInst, nullptr);
                } else {
                    const DWORD style = surf->resizable
                        ? WS_OVERLAPPEDWINDOW
                        : (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX);
                    const int wDip = surf->autoWidth ? 420 : static_cast<int>(std::lround(surf->width));
                    const int hDip = surf->autoHeight ? 520 : static_cast<int>(std::lround(surf->height));
                    const int pw = std::max(120, static_cast<int>(std::lround(wDip * d)));
                    const int ph = std::max(100, static_cast<int>(std::lround(hDip * d)));
                    const int px = surf->hasX ? static_cast<int>(std::lround(surf->x * d)) : CW_USEDEFAULT;
                    const int py = surf->hasY ? static_cast<int>(std::lround(surf->y * d)) : CW_USEDEFAULT;
                    const std::wstring wtitle = utf8ToWide(surf->title.empty() ? "Scene Control | Frame" : surf->title);
                    childHwnd = CreateWindowExW(
                        0,
                        kSurfaceClassName,
                        wtitle.c_str(),
                        style,
                        px, py, pw, ph,
                        nullptr, nullptr, hInst, nullptr);
                    if (childHwnd) applyDarkChrome(childHwnd);
                }
                if (!childHwnd) return S_OK;
                surf->hwnd = childHwnd;
                SetWindowLongPtrW(childHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&surf->wndCtx));

                if (st.ownerHwnd != nullptr && surf->visible) {
                    if (surf->mode == "overlay") {
                        if (m.visible && !m.minimized && m.vpW >= 2.0f && m.vpH >= 2.0f) {
                            ShowWindow(childHwnd, SW_SHOWNOACTIVATE);
                        }
                    } else {
                        ShowWindow(childHwnd, SW_SHOW);
                    }
                }

                Microsoft::WRL::ComPtr<ICoreWebView2Deferral> deferral;
                args->GetDeferral(&deferral);
                args->put_Handled(TRUE);

                Microsoft::WRL::ComPtr<ICoreWebView2NewWindowRequestedEventArgs> argsRef(args);
                auto childCtrlHandler = Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                    [this, &st, sid, childHwnd, argsRef, deferral, attachNewWindowHandler, attachAssetsHandler](
                        HRESULT chr, ICoreWebView2Controller* ctrl) -> HRESULT {
                        auto it = st.surfaces.find(sid);
                        if (FAILED(chr) || !ctrl || it == st.surfaces.end() || !it->second || it->second->hwnd != childHwnd) {
                            if (ctrl) ctrl->Close();
                            if (deferral) deferral->Complete();
                            return S_OK;
                        }
                        NativeSurface* surf = it->second.get();
                        surf->controller = ctrl;
                        ctrl->get_CoreWebView2(&surf->webview);

                        Microsoft::WRL::ComPtr<ICoreWebView2Controller2> ctrl2;
                        if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                            u8 r = 0x20u, g = 0x20u, b = 0x20u;
                            parseHexRgb(surf->background, r, g, b);
                            COREWEBVIEW2_COLOR bg{255, r, g, b};
                            ctrl2->put_DefaultBackgroundColor(bg);
                        }

                        RECT rc{};
                        GetClientRect(childHwnd, &rc);
                        ctrl->put_Bounds(rc);
                        ctrl->put_IsVisible(TRUE);

                        if (surf->webview) {
                            Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
                            if (SUCCEEDED(surf->webview->get_Settings(&settings)) && settings) {
                                settings->put_IsScriptEnabled(TRUE);
                                settings->put_IsWebMessageEnabled(TRUE);
                                settings->put_AreDefaultScriptDialogsEnabled(TRUE);
                                settings->put_IsStatusBarEnabled(FALSE);
                            }
                            Microsoft::WRL::ComPtr<ICoreWebView2_3> wv3;
                            if (SUCCEEDED(surf->webview->QueryInterface(IID_PPV_ARGS(&wv3))) && wv3) {
                                wv3->SetVirtualHostNameToFolderMapping(
                                    L"frame-control.local", st.shellDir.c_str(),
                                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
                            }
                            if (*attachNewWindowHandler) (*attachNewWindowHandler)(surf->webview.Get());
                            attachAssetsHandler(surf->webview.Get());
                            argsRef->put_NewWindow(surf->webview.Get());
                        }
                        if (deferral) deferral->Complete();
                        if (surf->mode == "overlay" && st.repositionOverlays) st.repositionOverlays();
                        return S_OK;
                    });
                st.env->CreateCoreWebView2Controller(childHwnd, childCtrlHandler.Get());
                return S_OK;
            });
        wv->add_NewWindowRequested(nwHandler.Get(), &nwTok);
    };

    auto envHandler = Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([this, hwnd, shellDir, &st, &readMetricsSnapshot, &pushHostMetricsToWeb, attachNewWindowHandler, attachAssetsHandler](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(hr) || !env) {
            std::lock_guard<std::mutex> lk(stateMutex_);
            char buf[96];
            std::snprintf(buf, sizeof(buf), "WebView2 environment init failed (0x%08lX)", static_cast<unsigned long>(hr));
            lastError_ = buf;
            initFailed_.store(true, std::memory_order_release);
            return S_OK;
        }
        st.env = env;
        auto ctrlHandler = Microsoft::WRL::Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([this, hwnd, shellDir, &st, &readMetricsSnapshot, &pushHostMetricsToWeb, attachNewWindowHandler, attachAssetsHandler](HRESULT chr, ICoreWebView2Controller* ctrl) -> HRESULT {
            if (FAILED(chr) || !ctrl) {
                std::lock_guard<std::mutex> lk(stateMutex_);
                char buf[96];
                std::snprintf(buf, sizeof(buf), "WebView2 controller init failed (0x%08lX)", static_cast<unsigned long>(chr));
                lastError_ = buf;
                initFailed_.store(true, std::memory_order_release);
                return S_OK;
            }
            st.controller = ctrl;
            ctrl->get_CoreWebView2(&st.webview);

            Microsoft::WRL::ComPtr<ICoreWebView2Controller2> ctrl2;
            if (SUCCEEDED(ctrl->QueryInterface(IID_PPV_ARGS(&ctrl2))) && ctrl2) {
                COREWEBVIEW2_COLOR bg{255, 0x20, 0x20, 0x20};
                ctrl2->put_DefaultBackgroundColor(bg);
            }

            RECT rc{};
            GetClientRect(hwnd, &rc);
            ctrl->put_Bounds(rc);
            ctrl->put_IsVisible(TRUE);

            if (st.webview) {
                Microsoft::WRL::ComPtr<ICoreWebView2Settings> settings;
                if (SUCCEEDED(st.webview->get_Settings(&settings)) && settings) {
                    settings->put_IsScriptEnabled(TRUE);
                    settings->put_IsWebMessageEnabled(TRUE);
                    settings->put_AreDefaultScriptDialogsEnabled(TRUE);
                    settings->put_IsStatusBarEnabled(FALSE);
                }

                // Map our embedded shell folder to a real HTTPS virtual host so Blob ES modules & Web Workers work 100% cleanly without DNS/TLS errors.
                Microsoft::WRL::ComPtr<ICoreWebView2_3> webview3;
                bool usedVirtualHost = false;
                if (SUCCEEDED(st.webview->QueryInterface(IID_PPV_ARGS(&webview3))) && webview3) {
                    if (SUCCEEDED(webview3->SetVirtualHostNameToFolderMapping(
                            L"frame-control.local", shellDir.c_str(),
                            COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW))) {
                        usedVirtualHost = true;
                    }
                }
                if (!usedVirtualHost) {
                    st.webview->AddWebResourceRequestedFilter(L"https://frame-control.local/*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
                    EventRegistrationToken resTok{};
                    auto resHandler = Microsoft::WRL::Callback<ICoreWebView2WebResourceRequestedEventHandler>([&st](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                        Microsoft::WRL::ComPtr<ICoreWebView2WebResourceRequest> req;
                        if (FAILED(args->get_Request(&req)) || !req) return S_OK;
                        LPWSTR uriW = nullptr;
                        req->get_Uri(&uriW);
                        const std::wstring uri = uriW ? uriW : L"";
                        if (uriW) CoTaskMemFree(uriW);
                        if (uri.starts_with(L"https://frame-control.local/")) {
                            const std::string fallbackHtml = uri.find(L"surface.html") != std::wstring::npos
                                ? std::string(kSceneControlSurfaceHtml)
                                : buildSceneControlShellHtml();
                            const size_t len = fallbackHtml.size();
                            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, len);
                            if (hMem) {
                                void* dst = GlobalLock(hMem);
                                if (dst) {
                                    std::memcpy(dst, fallbackHtml.data(), len);
                                    GlobalUnlock(hMem);
                                }
                                Microsoft::WRL::ComPtr<IStream> stream;
                                if (SUCCEEDED(CreateStreamOnHGlobal(hMem, TRUE, &stream)) && stream && st.env) {
                                    Microsoft::WRL::ComPtr<ICoreWebView2WebResourceResponse> resp;
                                    if (SUCCEEDED(st.env->CreateWebResourceResponse(
                                            stream.Get(), 200, L"OK",
                                            L"Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store",
                                            &resp)) && resp) {
                                        args->put_Response(resp.Get());
                                    }
                                } else {
                                    GlobalFree(hMem);
                                }
                            }
                        }
                        return S_OK;
                    });
                    st.webview->add_WebResourceRequested(resHandler.Get(), &resTok);
                }

                if (*attachNewWindowHandler) (*attachNewWindowHandler)(st.webview.Get());
                attachAssetsHandler(st.webview.Get());

                EventRegistrationToken msgTok{};
                auto msgHandler = Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>([this, hwnd, &st, &readMetricsSnapshot, &pushHostMetricsToWeb](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                    LPWSTR rawW = nullptr;
                    if (FAILED(args->TryGetWebMessageAsString(&rawW)) || !rawW) {
                        if (FAILED(args->get_WebMessageAsJson(&rawW)) || !rawW) return S_OK;
                    }
                    const std::string raw = wideToUtf8(rawW);
                    CoTaskMemFree(rawW);

                    FrameValue j;
                    u32 isolated = 0;
                    if (!editor::ai_protocol::JsonParser(raw).parse(j, &isolated) ||
                        j.kind != FrameValue::Kind::Object) return S_OK;
                    const FrameValue* typeJ = j.findKey("type");
                    if (!typeJ || typeJ->kind != FrameValue::Kind::String) return S_OK;
                    const std::string& type = typeJ->strVal;

                    if (type == "shellReady") {
                        // A concurrent status/start request must queue behind its document.
                        pushHostMetricsToWeb(true);
                        {
                            std::lock_guard<std::mutex> lk(stateMutex_);
                            if (!pendingSyncDocJson_.empty()) enqueueToWeb(pendingSyncDocJson_);
                            eventMask_.store(0);
                            shellReady_.store(true, std::memory_order_release);
                        }
                        PostMessageW(hwnd, kWmDrainToWeb, 0, 0);
                        return S_OK;
                    }
                    if (type == "eventMask") {
                        if (const auto* m = j.findKey("mask"); m && m->kind == FrameValue::Kind::Double &&
                            m->dblVal >= 0 && m->dblVal <= 7) eventMask_.store(static_cast<u32>(m->dblVal));
                        return S_OK;
                    }
                    if (type == "statusSnapshot") {
                        if (const auto* pn = j.findKey("panels"); pn && pn->kind == FrameValue::Kind::Double) {
                            panelCount_.store(static_cast<u32>(std::max(0.0, pn->dblVal)), std::memory_order_release);
                        }
                        if (const auto* dn = j.findKey("defaultNavigation"); dn && dn->kind == FrameValue::Kind::Bool) {
                            defaultNavigation_.store(dn->boolVal, std::memory_order_release);
                        }
                        return S_OK;
                    }
                    if (type == "surfaceSync") {
                        const auto* sj = j.findKey("surface");
                        if (!sj || sj->kind != FrameValue::Kind::Object) return S_OK;
                        const auto* idJ = sj->findKey("id");
                        if (!idJ || idJ->kind != FrameValue::Kind::String || idJ->strVal.empty()) return S_OK;
                        auto& up = st.surfaces[idJ->strVal];
                        if (!up) {
                            up = std::make_unique<NativeSurface>();
                            up->id = idJ->strVal;
                        }
                        applySurfaceConfigFromJson(*sj, *up);
                        if (up->hwnd) {
                            if (up->controller) {
                                Microsoft::WRL::ComPtr<ICoreWebView2Controller2> c2;
                                if (SUCCEEDED(up->controller->QueryInterface(IID_PPV_ARGS(&c2))) && c2) {
                                    u8 r = 0x20u, g = 0x20u, b = 0x20u;
                                    parseHexRgb(up->background, r, g, b);
                                    c2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{255, r, g, b});
                                }
                            }
                            if (up->mode == "window") {
                                SetWindowTextW(up->hwnd, utf8ToWide(up->title.empty() ? "Scene Control | Frame" : up->title).c_str());
                                const HostViewportMetrics m = readMetricsSnapshot();
                                const f64 d = std::max<f64>(m.dpiScale, 0.5);
                                UINT flags = SWP_NOZORDER;
                                if (!up->hasX || !up->hasY) flags |= SWP_NOMOVE;
                                if (up->autoWidth || up->autoHeight) flags |= SWP_NOSIZE;
                                const int px = static_cast<int>(std::lround(up->x * d));
                                const int py = static_cast<int>(std::lround(up->y * d));
                                const int pw = std::max(120, static_cast<int>(std::lround(up->width * d)));
                                const int ph = std::max(100, static_cast<int>(std::lround(up->height * d)));
                                if ((flags & (SWP_NOMOVE | SWP_NOSIZE)) != (SWP_NOMOVE | SWP_NOSIZE)) {
                                    SetWindowPos(up->hwnd, nullptr, px, py, pw, ph, flags);
                                }
                                if (st.ownerHwnd != nullptr) {
                                    ShowWindow(up->hwnd, up->visible ? SW_SHOW : SW_HIDE);
                                }
                            } else if (st.repositionOverlays) {
                                st.repositionOverlays();
                            }
                        }
                        return S_OK;
                    }
                    if (type == "surfaceMeasured") {
                        const auto* idJ = j.findKey("id");
                        const auto* wJ  = j.findKey("width");
                        const auto* hJ  = j.findKey("height");
                        if (idJ && idJ->kind == FrameValue::Kind::String &&
                            wJ && wJ->kind == FrameValue::Kind::Double &&
                            hJ && hJ->kind == FrameValue::Kind::Double) {
                            auto it = st.surfaces.find(idJ->strVal);
                            if (it != st.surfaces.end() && it->second) {
                                it->second->autoW = std::max(1.0, wJ->dblVal);
                                it->second->autoH = std::max(1.0, hJ->dblVal);
                                if (it->second->mode == "overlay" && st.repositionOverlays) {
                                    st.repositionOverlays();
                                }
                            }
                        }
                        return S_OK;
                    }
                    if (type == "surfaceDestroy") {
                        const auto* idJ = j.findKey("id");
                        if (idJ && idJ->kind == FrameValue::Kind::String) {
                            auto it = st.surfaces.find(idJ->strVal);
                            if (it != st.surfaces.end()) {
                                if (it->second) destroyNativeSurfaceHandles(*it->second);
                                st.surfaces.erase(it);
                            }
                        }
                        return S_OK;
                    }
                    if (type == "surfaceFocus") {
                        const auto* idJ = j.findKey("id");
                        if (idJ && idJ->kind == FrameValue::Kind::String && st.ownerHwnd != nullptr) {
                            auto it = st.surfaces.find(idJ->strVal);
                            if (it != st.surfaces.end() && it->second && it->second->hwnd) {
                                ShowWindow(it->second->hwnd, SW_SHOW);
                                SetForegroundWindow(it->second->hwnd);
                            }
                        }
                        return S_OK;
                    }
                    if (type == "defaultWindowCmd") {
                        const auto* aJ = j.findKey("action");
                        if (aJ && aJ->kind == FrameValue::Kind::String) {
                            if (aJ->strVal == "open" || aJ->strVal == "focus") {
                                if (st.ownerHwnd != nullptr) {
                                    ShowWindow(hwnd, SW_SHOW);
                                    SetForegroundWindow(hwnd);
                                }
                                windowVisible_.store(true, std::memory_order_release);
                                pushHostMetricsToWeb();
                            } else if (aJ->strVal == "close") {
                                ShowWindow(hwnd, SW_HIDE);
                                windowVisible_.store(false, std::memory_order_release);
                                pushHostMetricsToWeb();
                            }
                        }
                        return S_OK;
                    }
                    if (type == "cmdReply") {
                        const auto* idJ = j.findKey("id");
                        if (!idJ || idJ->kind != FrameValue::Kind::String) return S_OK;
                        const bool ok = j.findKey("ok") && j.findKey("ok")->kind == FrameValue::Kind::Bool && j.findKey("ok")->boolVal;
                        editor::CommandResult reply;
                        if (ok) {
                            auto* value = j.findKeyMut("result");
                            reply = editor::CommandResult::data(value ? std::move(*value) : FrameValue{});
                        } else {
                            const auto* error = j.findKey("error");
                            reply.message = error && error->kind == FrameValue::Kind::String ?
                                error->strVal : "Scene Control command failed";
                        }
                        {
                            std::lock_guard<std::mutex> lk(replyMutex_);
                            if (auto it = pendingReplies_.find(idJ->strVal); it != pendingReplies_.end())
                                it->second = std::move(reply);
                        }
                        replyCv_.notify_all();
                        return S_OK;
                    }
                    if (type == "aiCall" || type == "aiBatch" || type == "listTools" || type == "declWidget" || type == "fullscreenReq") {
                        PendingAiRequest req{};
                        req.kind = type;
                        if (const auto* idJ = j.findKey("id"); idJ && idJ->kind == FrameValue::Kind::String) req.id = idJ->strVal;
                        if (const auto* tJ = j.findKey("tool"); tJ && tJ->kind == FrameValue::Kind::String) req.tool = tJ->strVal;
                        const char* op = type == "aiBatch" ? "batch" : type == "aiCall" ? "call" : "listTools";
                        if (auto* v = j.findKeyMut("op")) editor::reply::assign(*v, op);
                        else editor::reply::field(j, "op", op);
                        req.payload = std::move(j);
                        req.isolated = isolated;
                        {
                            std::lock_guard<std::mutex> lk(fromWebMutex_);
                            incomingAi_.push_back(std::move(req));
                            if (incomingAi_.size() == 1) {
                                wakePipe();
                                if (HWND owner = ownerHwnd_.load(std::memory_order_acquire))
                                    PostMessageW(owner, WM_NULL, 0, 0);
                            }
                        }
                        return S_OK;
                    }
                    return S_OK;
                });
                st.webview->add_WebMessageReceived(msgHandler.Get(), &msgTok);

                if (FAILED(st.installSurfaceCalls()) || FAILED(st.webview->Navigate(kControlShellUrl))) {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    lastError_ = "Could not initialize the Scene Control surface API";
                    initFailed_.store(true, std::memory_order_release);
                }
            }
            return S_OK;
        });
        env->CreateCoreWebView2Controller(hwnd, ctrlHandler.Get());
        return S_OK;
    });

    const HRESULT envHr = CreateCoreWebView2EnvironmentWithOptions(nullptr, userDataDir.c_str(), nullptr, envHandler.Get());
    if (FAILED(envHr)) {
        {
            std::lock_guard<std::mutex> lk(stateMutex_);
            char buf[96];
            std::snprintf(buf, sizeof(buf), "CreateCoreWebView2EnvironmentWithOptions failed (0x%08lX)", static_cast<unsigned long>(envHr));
            lastError_ = buf;
        }
        initFailed_.store(true, std::memory_order_release);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    for (auto& [sid, sp] : st.surfaces) {
        (void)sid;
        if (sp) destroyNativeSurfaceHandles(*sp);
    }
    st.surfaces.clear();
    st.closeShell();
    if (lease != INVALID_HANDLE_VALUE) CloseHandle(lease);
    hwnd_.store(nullptr, std::memory_order_release);
    ownerHwnd_.store(nullptr, std::memory_order_release);
    windowVisible_.store(false, std::memory_order_release);
    if (didCoInit) CoUninitialize();
#else
    (void)ownerHwnd;
    (void)showInitially;
#endif
}

void SceneControlHost::syncDocument(const SceneStore& scene,
                                    u64 documentToken,
                                    bool documentChanged) {
    if (!isCompiledWithWebView2()) return;

    // WebView2 is the protocol boundary. Read the same typed envelopes as
    // HASH and avoid a nested command while the caller owns the command bus.
    auto envelope = [](const AuthorEnvelope* env) {
        std::string json;
        if (env) {
            auto value = editor::author::authorEnvelopeValue(*env);
            // Only the WebView2 message carries these errors. HASH and author records stay untouched.
            if (auto* records = value.findKeyMut("records")) {
                for (auto& record : records->arrayVal) {
                    const auto* payload = record.findKey("payload");
                    const auto* format = payload ? payload->findKey("format") : nullptr;
                    if (!format || format->strVal != "frame.scene-control") continue;
                    const auto* data = payload->findKey("data");
                    std::string error;
                    if (data && editor::scene_control::validateSceneControlDescriptor(*data, error) !=
                                editor::scene_control::ControlStatus::Ok)
                        record.set("controlDescriptorError", FrameValue::makeString(error));
                }
            }
            if (editor::author::appendFrameValueJson(value, json, true)) return json;
        }
        return std::string{R"({"version":1,"revision":0,"records":[]})"};
    };

    std::ostringstream oss;
    oss << "{\"type\":\"syncDocument\",\"token\":" << jsonEscape("doc-" + std::to_string(documentToken))
        << ",\"documentChanged\":" << (documentChanged ? "true" : "false")
        << ",\"frame\":" << scene.animation().timeline().currentFrame
        << ",\"playing\":" << (scene.animation().timeline().playing ? "true" : "false")
        << ",\"rootAuthorData\":" << envelope(scene.authorData().find({}))
        << ",\"objectAuthorData\":{";

    bool firstObjAd = true;
    for (const auto& [ownerGuid, env] : scene.authorData().all()) {
        if (!ownerGuid.isValid()) continue; // root already emitted
        const EntityId eid = scene.findByGuid(ownerGuid);
        if (!eid.isValid() || !scene.isAlive(eid)) continue;
        if (env.records.empty() && env.retired.empty()) continue;
        const std::string hex = ownerGuid.toHex();
        if (!firstObjAd) oss << ",";
        firstObjAd = false;
        oss << jsonEscape(hex) << ":" << envelope(&env);
    }
    oss << "},\"objects\":[";

    const u32 lim = scene.count();
    for (u32 i = 0; i < lim; ++i) {
        if (i > 0u) oss << ",";
        const u32 pSlot = scene.parentSlots()[i];
        const std::string parentHex = (pSlot != kInvalidU32 && pSlot < scene.count()) ? scene.guids()[pSlot].toHex() : "";
        oss << "{\"hash\":" << jsonEscape(scene.guids()[i].toHex())
            << ",\"name\":" << jsonEscape(scene.names()[i])
            << ",\"type\":" << jsonEscape(editor::canonicalObjectType(scene, scene.entityIds()[i]))
            << ",\"parent\":" << (parentHex.empty() ? "null" : jsonEscape(parentHex))
            << ",\"visible\":" << ((scene.flags()[i] & kEntityVisible) ? "true" : "false")
            << ",\"enabled\":" << ((scene.flags()[i] & kEntityEnabled) ? "true" : "false") << "}";
    }
    oss << "],\"declarativePrograms\":[";
    const auto& progs = scene.programs().all();
    for (size_t pi = 0; pi < progs.size(); ++pi) {
        if (pi > 0u) oss << ",";
        const auto& p = progs[pi];
        oss << "{\"id\":" << jsonEscape(p.id)
            << ",\"title\":" << jsonEscape(p.title)
            << ",\"enabled\":" << (p.enabled ? "true" : "false")
            << ",\"widgets\":[";
        auto jsonNum = [](f64 v) -> f64 { return std::isfinite(v) ? v : 0.0; };
        for (size_t wi = 0; wi < p.widgets.size(); ++wi) {
            if (wi > 0u) oss << ",";
            const auto& w = p.widgets[wi];
            oss << "{\"id\":" << jsonEscape(w.id)
                << ",\"kind\":" << jsonEscape(w.kind)
                << ",\"label\":" << jsonEscape(w.label)
                << ",\"min\":" << jsonNum(w.minVal)
                << ",\"max\":" << jsonNum(w.maxVal)
                << ",\"step\":" << jsonNum(w.step)
                << ",\"value\":" << jsonNum(w.value)
                << ",\"boolVal\":" << (w.boolVal ? "true" : "false")
                << ",\"command\":" << jsonEscape(w.command) << "}";
        }
        oss << "]}";
    }
    oss << "]}";

    std::lock_guard<std::mutex> lk(stateMutex_);
    pendingSyncDocJson_ = std::move(oss).str();
    if (shellReady_.load(std::memory_order_acquire)) enqueueToWeb(pendingSyncDocJson_);
}

void SceneControlHost::notifySceneEvent(const SceneStore& scene,
                                        const std::string& type,
                                        const std::string& reason,
                                        const std::string& historyAction,
                                        const std::vector<std::string>& changedHashes) {
    if (!isCompiledWithWebView2() || !shellReady_.load(std::memory_order_acquire)) return;

    const u64 rev = ++eventRevision_;
    const u32 bit = type == "history" ? 1u : type == "frame" ? 2u : 4u;
    if ((eventMask_.load() & bit) == 0u) return;

    using editor::ai_detail::appendJsonFrame;
    using editor::ai_detail::appendJsonNumber;
    const auto& timeline = scene.animation().timeline();
    std::string out = "{\"type\":\"sceneEvent\",\"event\":{\"type\":" + jsonEscape(type) +
        ",\"reason\":" + jsonEscape(reason.empty() ? type : reason) +
        ",\"revision\":" + std::to_string(rev) + ",\"frame\":" + std::to_string(timeline.currentFrame) +
        ",\"playing\":" + (timeline.playing ? "true" : "false") +
        ",\"history\":" + (historyAction.empty() ? "null" : jsonEscape(historyAction)) + ",\"objects\":[";
    std::vector<u32> slots;
    if (!changedHashes.empty()) {
        std::unordered_set<std::string_view> wanted(changedHashes.begin(), changedHashes.end());
        for (u32 i = 0; i < scene.count(); ++i)
            if (wanted.contains(scene.guids()[i].toHex())) slots.push_back(i);
    }
    const size_t n = changedHashes.empty() ? scene.count() : slots.size();
    const auto slot = [&](size_t k) { return changedHashes.empty() ? static_cast<u32>(k) : slots[k]; };
    out.reserve(out.size() + n * 320);
    for (size_t k = 0; k < n; ++k) {
        if (k) out += ',';
        out += '"';
        out += scene.guids()[slot(k)].toHex();
        out += '"';
    }
    out += "],\"poses\":{";
    for (size_t k = 0; k < n; ++k) {
        if (k) out += ',';
        const u32 i = slot(k);
        const Mat4d world = scene.liveWorldFrame(i).millimetres();
        out += '"';
        out += scene.guids()[i].toHex();
        out += "\":{\"pos\":[";
        for (int j = 12; j < 15; ++j) {
            if (j != 12) out += ',';
            appendJsonNumber(out, world.m[j]);
        }
        out += "],\"matrix\":";
        appendJsonFrame(out, scene.localFrames()[i].millimetres(), 3);
        out += ",\"pivot\":";
        appendJsonFrame(out, scene.pivotFrames()[i].millimetres(), 3);
        out += ",\"worldMatrix\":";
        appendJsonFrame(out, world, 4);
        out += '}';
    }
    out += "},\"fields\":[]}}";
    enqueueToWeb(std::move(out));
}

bool SceneControlHost::runBeforeSave(editor::CommandBus& bus,
                                     SceneStore& scene,
                                     const std::string& format,
                                     u32 timeoutMs,
                                     const std::function<void(const std::string& toolName)>& onToolExecuted) {
    if (!isCompiledWithWebView2() || !isStarted() || !shellReady_.load(std::memory_order_acquire)) return true;
    std::ostringstream args;
    args << "{\"format\":" << jsonEscape(format.empty() ? "hash" : format)
         << ",\"frame\":" << scene.animation().timeline().currentFrame
         << ",\"playing\":" << (scene.animation().timeline().playing ? "true" : "false") << "}";
    return requestRuntime("beforeSave", args.str(), bus, scene, timeoutMs, onToolExecuted).ok;
}

bool SceneControlHost::pump(editor::CommandBus& bus,
                            SceneStore& scene,
                            const std::function<void(const std::string& toolName)>& onToolExecuted) {
    pumpOwnerSendMessagesIfSameThread(ownerHwnd_.load(std::memory_order_acquire));
    std::deque<PendingAiRequest> work;
    {
        std::lock_guard<std::mutex> lk(fromWebMutex_);
        work.swap(incomingAi_);
    }
    if (work.empty()) return false;

    bool mutated = false;
    for (auto& req : work) {
        const auto& j = req.payload;
        if (req.kind == "fullscreenReq") {
            bool fsState = false;
            std::optional<bool> desired;
            {
                const auto* hv = j.findKey("hasValue");
                const auto* en = j.findKey("enabled");
                if (hv && hv->kind == FrameValue::Kind::Bool && hv->boolVal && en && en->kind == FrameValue::Kind::Bool) {
                    desired = en->boolVal;
                }
            }
            std::function<bool(std::optional<bool>)> fn;
            {
                std::lock_guard<std::mutex> lk(metricsMutex_);
                fn = fullscreenHandler_;
                fsState = viewportMetrics_.fullscreen;
            }
            if (fn) fsState = fn(desired);
            enqueueToWeb("{\"type\":\"fullscreenResult\",\"id\":" + jsonEscape(req.id) +
                         ",\"fullscreen\":" + (fsState ? "true" : "false") + "}");
            continue;
        }
        if (req.kind == "declWidget") {
            {
                const auto* pid = j.findKey("programId");
                const auto* wid = j.findKey("widgetId");
                if (pid && wid && pid->kind == FrameValue::Kind::String && wid->kind == FrameValue::Kind::String) {
                    if (SceneControlProgram* prog = scene.programs().get(pid->strVal)) {
                        const SceneControlProgram before = *prog;
                        for (auto& w : prog->widgets) {
                            if (w.id != wid->strVal) continue;
                            if (w.kind == "slider" && j.findKey("value") && j.findKey("value")->kind == FrameValue::Kind::Double) {
                                w.value = std::clamp(j.findKey("value")->dblVal, w.minVal, w.maxVal);
                                scene.evaluateSceneControlProgramWithUndo(*prog, "Scene Control Widget", &before);
                                mutated = true;
                            } else if (w.kind == "toggle" && j.findKey("boolVal") && j.findKey("boolVal")->kind == FrameValue::Kind::Bool) {
                                w.boolVal = j.findKey("boolVal")->boolVal;
                                scene.evaluateSceneControlProgramWithUndo(*prog, "Scene Control Widget", &before);
                                mutated = true;
                            } else if (w.kind == "button" && !w.command.empty() && bus.hasCommand(w.command)) {
                                bus.dispatch(w.command);
                                mutated = true;
                            }
                            break;
                        }
                    }
                }
            }
            continue;
        }

        const std::string respJson = editor::executeFrameAiRequest(req.payload, req.isolated, bus, scene);
        if (req.kind == "aiBatch" || (req.kind == "aiCall" && !editor::isReadOnlyToolName(req.tool)))
            mutated = true;
        if (onToolExecuted) onToolExecuted(req.tool.empty() ? req.kind : req.tool);

        std::string reply = "{\"type\":\"aiResult\",\"id\":" + jsonEscape(req.id) + ",\"result\":" + respJson + "}";
        enqueueToWeb(std::move(reply));
    }
    return mutated;
}

bool SceneControlHost::waitUntilReady(u32 timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (initFailed_.load(std::memory_order_acquire)) return false;
        if (shellReady_.load(std::memory_order_acquire)) return true;
        pumpOwnerSendMessagesIfSameThread(ownerHwnd_.load(std::memory_order_acquire));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return shellReady_.load(std::memory_order_acquire);
}

// Only the WebView2 boundary needs JSON. Borrow nested arguments and preserve
// null, omitted keys and full precision when passing options to the shared JS.
editor::CommandResult SceneControlHost::requestCommand(std::string_view op, const editor::CommandArgs& args,
        editor::CommandBus& bus, SceneStore& scene, u32 timeoutMs,
        const std::function<void(const std::string&)>& onToolExecuted) {
    std::string request = "{";
    if (op != "status" || (args.contains("id") && args.contains("owner"))) {
        for (const auto& [key, value] : args) {
            if (request.size() > 1) request += ',';
            request += jsonEscape(key);
            request += ':';
            bool valid = std::visit([&](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, editor::CommandValue>) {
                    return editor::author::appendFrameValueJson(v.get(), request, true);
                } else if constexpr (std::is_same_v<T, std::monostate>) {
                    request += "null";
                    return true;
                } else if constexpr (std::is_same_v<T, std::string>) {
                    request += jsonEscape(v);
                    return true;
                } else if constexpr (std::is_arithmetic_v<T>) {
                    if (!std::isfinite(static_cast<double>(v))) return false;
                    hash::FrameValue scalar;
                    editor::reply::assign(scalar, v);
                    return editor::author::appendFrameValueJson(scalar, request, true);
                } else return false;
            }, value);
            if (!valid) return {false, "Invalid Scene Control argument: " + key, {}, "INVALID_ARGUMENT"};
        }
    }
    if (op == "invoke" && !args.contains("args")) request += ",\"args\":[]";
    request += '}';
    return requestRuntime(std::string(op), request, bus, scene, timeoutMs, onToolExecuted);
}

editor::CommandResult SceneControlHost::requestRuntime(const std::string& op, const std::string& argsJson,
    editor::CommandBus& bus, SceneStore& scene, u32 timeoutMs,
    const std::function<void(const std::string&)>& onToolExecuted) {
    if (!waitUntilReady(timeoutMs))
        return {false, lastError().empty() ? "WebView2 Scene Control runtime did not become ready" : lastError()};

    const std::string id = "cmd_" + std::to_string(nextCmdId_.fetch_add(1ull, std::memory_order_relaxed));
    {
        std::lock_guard<std::mutex> lk(replyMutex_);
        pendingReplies_.try_emplace(id);
    }
    enqueueToWeb("{\"type\":\"programCommand\",\"id\":" + jsonEscape(id) + ",\"op\":" + jsonEscape(op) +
                     ",\"args\":" + (argsJson.empty() ? "{}" : argsJson) + "}");

    // An exported method returns a receipt before awaiting its own editor calls.
    // Leave those calls in the FIFO until the enclosing API ticket has closed.
    const bool drain = !bus.service.blocked(false) || op == "beforeSave";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (drain) pump(bus, scene, onToolExecuted);
        else pumpOwnerSendMessagesIfSameThread(ownerHwnd_.load(std::memory_order_acquire));
        std::unique_lock<std::mutex> lk(replyMutex_);
        auto it = pendingReplies_.find(id);
        if (it != pendingReplies_.end() && it->second) {
            auto reply = std::move(*it->second);
            pendingReplies_.erase(it);
            return reply;
        }
        replyCv_.wait_for(lk, std::chrono::milliseconds(5));
    }
    std::lock_guard<std::mutex> lk(replyMutex_);
    pendingReplies_.erase(id);
    return {false, "Scene Control command timed out: " + op};
}

} // namespace frame::ui
