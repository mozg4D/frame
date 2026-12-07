#include "ui/scene_control_host.hpp"

#include "core/utf8_path.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "io/hash_codec.hpp"

#include <dwmapi.h>
#include <objbase.h>
#include <shlwapi.h>

#if defined(FRAME_HAS_WEBVIEW2) && FRAME_HAS_WEBVIEW2
#include <WebView2.h>
#include <wrl/client.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace frame::ui {

namespace {

constexpr UINT kWmDrainToWeb = WM_APP + 1;
constexpr UINT kWmShowState  = WM_APP + 2;
constexpr UINT kWmShutdown   = WM_APP + 3;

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

std::string jsonEsc(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2u);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (static_cast<unsigned char>(c) < 0x20u) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += buf;
            } else {
                out.push_back(c);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

const char* entityKindToCanonicalType(EntityKind k) {
    switch (k) {
    case EntityKind::Group:       return "group";
    case EntityKind::Mesh:        return "mesh";
    case EntityKind::Instance:    return "instance";
    case EntityKind::Symmetry:    return "symmetry";
    case EntityKind::Cloner:      return "cloner";
    case EntityKind::Light:       return "infinite";
    case EntityKind::Camera:      return "render";
    case EntityKind::Target:      return "target";
    case EntityKind::Spline:      return "spline";
    case EntityKind::SplinePatch: return "spline_patch";
    case EntityKind::Extrude:     return "extrude";
    case EntityKind::Lathe:       return "lathe";
    case EntityKind::Sweep:       return "sweep";
    case EntityKind::Boolean:     return "boolean";
    case EntityKind::Unite:       return "unite";
    case EntityKind::ParamSolid:  return "cube";
    case EntityKind::ParamSpline: return "circle";
    case EntityKind::Plant:       return "tree";
    case EntityKind::StockAsset:  return "car";
    }
    return "group";
}

// Lightweight top-level JSON string/number/object extractor for WebView2 messages.
struct SimpleJson {
    enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
    bool        bVal = false;
    double      nVal = 0.0;
    std::string sVal;
    std::string rawSlice;
    std::vector<std::pair<std::string, SimpleJson>> obj;
    std::vector<SimpleJson> arr;

    const SimpleJson* get(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : obj) {
            if (k == key) return &v;
        }
        return nullptr;
    }
};

bool parseSimpleJson(std::string_view src, SimpleJson& out) {
    size_t p = 0;
    auto skipWs = [&]() {
        while (p < src.size() && (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n')) ++p;
    };
    auto parseStr = [&](std::string& dst) -> bool {
        if (p >= src.size() || src[p] != '"') return false;
        ++p;
        dst.clear();
        while (p < src.size()) {
            const char c = src[p++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= src.size()) return false;
                const char e = src[p++];
                switch (e) {
                case '"':  dst.push_back('"');  break;
                case '\\': dst.push_back('\\'); break;
                case '/':  dst.push_back('/');  break;
                case 'b':  dst.push_back('\b'); break;
                case 'f':  dst.push_back('\f'); break;
                case 'n':  dst.push_back('\n'); break;
                case 'r':  dst.push_back('\r'); break;
                case 't':  dst.push_back('\t'); break;
                case 'u': {
                    if (p + 4 > src.size()) return false;
                    unsigned code = 0;
                    for (int k = 0; k < 4; ++k) {
                        const char h = src[p++];
                        code <<= 4;
                        if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(10 + h - 'a');
                        else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(10 + h - 'A');
                        else return false;
                    }
                    if (code < 0x80u) dst.push_back(static_cast<char>(code));
                    else if (code < 0x800u) {
                        dst.push_back(static_cast<char>(0xC0u | (code >> 6)));
                        dst.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                    } else {
                        dst.push_back(static_cast<char>(0xE0u | (code >> 12)));
                        dst.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
                        dst.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                    }
                    break;
                }
                default: return false;
                }
            } else {
                dst.push_back(c);
            }
        }
        return false;
    };
    auto parseVal = [&](auto& self, SimpleJson& v, int depth) -> bool {
        if (depth > 64) return false;
        skipWs();
        if (p >= src.size()) return false;
        const size_t startPos = p;
        const char c = src[p];
        if (c == '"') {
            v.kind = SimpleJson::Kind::String;
            if (!parseStr(v.sVal)) return false;
            v.rawSlice = std::string(src.substr(startPos, p - startPos));
            return true;
        }
        if (c == '{') {
            ++p;
            v.kind = SimpleJson::Kind::Object;
            skipWs();
            if (p < src.size() && src[p] == '}') {
                ++p;
                v.rawSlice = std::string(src.substr(startPos, p - startPos));
                return true;
            }
            while (p < src.size()) {
                skipWs();
                std::string k;
                if (!parseStr(k)) return false;
                skipWs();
                if (p >= src.size() || src[p] != ':') return false;
                ++p;
                SimpleJson child{};
                if (!self(self, child, depth + 1)) return false;
                v.obj.emplace_back(std::move(k), std::move(child));
                skipWs();
                if (p < src.size() && src[p] == ',') { ++p; continue; }
                if (p < src.size() && src[p] == '}') {
                    ++p;
                    v.rawSlice = std::string(src.substr(startPos, p - startPos));
                    return true;
                }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++p;
            v.kind = SimpleJson::Kind::Array;
            skipWs();
            if (p < src.size() && src[p] == ']') {
                ++p;
                v.rawSlice = std::string(src.substr(startPos, p - startPos));
                return true;
            }
            while (p < src.size()) {
                SimpleJson child{};
                if (!self(self, child, depth + 1)) return false;
                v.arr.push_back(std::move(child));
                skipWs();
                if (p < src.size() && src[p] == ',') { ++p; continue; }
                if (p < src.size() && src[p] == ']') {
                    ++p;
                    v.rawSlice = std::string(src.substr(startPos, p - startPos));
                    return true;
                }
                return false;
            }
            return false;
        }
        if (src.substr(p, 4) == "true")  { p += 4; v.kind = SimpleJson::Kind::Bool; v.bVal = true;  v.rawSlice = "true";  return true; }
        if (src.substr(p, 5) == "false") { p += 5; v.kind = SimpleJson::Kind::Bool; v.bVal = false; v.rawSlice = "false"; return true; }
        if (src.substr(p, 4) == "null")  { p += 4; v.kind = SimpleJson::Kind::Null; v.rawSlice = "null"; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            char* endPtr = nullptr;
            std::string tmp(src.substr(p, std::min<size_t>(64u, src.size() - p)));
            v.nVal = std::strtod(tmp.c_str(), &endPtr);
            if (!endPtr || endPtr == tmp.c_str()) return false;
            p += static_cast<size_t>(endPtr - tmp.c_str());
            v.kind = SimpleJson::Kind::Number;
            v.rawSlice = std::string(src.substr(startPos, p - startPos));
            return true;
        }
        return false;
    };
    return parseVal(parseVal, out, 0);
}

bool recordIsReadySceneControl(const AuthorRecord& r, bool& outIsAnyProgram) {
    if (r.kind != "opaque" || r.format != "frame.scene-control") return false;
    outIsAnyProgram = true;
    if (!r.rawDataValue.empty()) {
        hash::FrameValue val{};
        if (hash::decodeFrameValue(r.rawDataValue, val) && val.kind == hash::FrameValue::Kind::Object) {
            if (const auto* st = val.findKey("start"); st && st->kind == hash::FrameValue::Kind::String) {
                return st->strVal == "ready";
            }
        }
    }
    if (r.payload.find("\"ready\"") != std::string::npos && r.payload.find("\"start\"") != std::string::npos) {
        return true;
    }
    return false;
}

#if defined(FRAME_HAS_WEBVIEW2) && FRAME_HAS_WEBVIEW2

// Concrete COM callback types for the exact WebView2 interfaces we use.
template <typename Fn>
class EnvCompletedHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    explicit EnvCompletedHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(ref_.fetch_add(1u) + 1u); }
    ULONG STDMETHODCALLTYPE Release() override {
        const u32 n = ref_.fetch_sub(1u) - 1u; if (n == 0u) delete this; return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override {
        return fn_(result, env);
    }
private:
    std::atomic<u32> ref_{1u};
    Fn fn_;
};

template <typename Fn>
class ControllerCompletedHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    explicit ControllerCompletedHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(ref_.fetch_add(1u) + 1u); }
    ULONG STDMETHODCALLTYPE Release() override {
        const u32 n = ref_.fetch_sub(1u) - 1u; if (n == 0u) delete this; return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* ctrl) override {
        return fn_(result, ctrl);
    }
private:
    std::atomic<u32> ref_{1u};
    Fn fn_;
};

template <typename Fn>
class WebMessageHandler final : public ICoreWebView2WebMessageReceivedEventHandler {
public:
    explicit WebMessageHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2WebMessageReceivedEventHandler) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(ref_.fetch_add(1u) + 1u); }
    ULONG STDMETHODCALLTYPE Release() override {
        const u32 n = ref_.fetch_sub(1u) - 1u; if (n == 0u) delete this; return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        return fn_(sender, args);
    }
private:
    std::atomic<u32> ref_{1u};
    Fn fn_;
};

template <typename Fn>
class WebResourceHandler final : public ICoreWebView2WebResourceRequestedEventHandler {
public:
    explicit WebResourceHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2WebResourceRequestedEventHandler) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(ref_.fetch_add(1u) + 1u); }
    ULONG STDMETHODCALLTYPE Release() override {
        const u32 n = ref_.fetch_sub(1u) - 1u; if (n == 0u) delete this; return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2WebResourceRequestedEventArgs* args) override {
        return fn_(sender, args);
    }
private:
    std::atomic<u32> ref_{1u};
    Fn fn_;
};

// Canonical Frame Scene Control HTML/JS Shell served at https://frame-control.local/index.html.
// Mirrors index.html FrameSceneControl + createSceneProgramPlans + createSceneProgramRuntime
// with bidirectional postMessage bridge to native CommandBus (window.frameAI / ctx.api / ctx.call).
static constexpr std::string_view kSceneControlShellChunks[] = {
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
  if (obj.ok === false) {
    const err = new Error(obj.message || 'Frame command failed');
    err.code = obj.code || 'COMMAND_FAILED';
    throw err;
  }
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

function nativeBatch(calls, { stopOnError = true } = {}) {
  const id = 'ai_' + (++reqSerial);
  return new Promise((resolve, reject) => {
    pendingNative.set(id, { resolve, reject, kind: 'batch' });
    post({ type: 'aiBatch', id, calls: calls || [], stopOnError: !!stopOnError });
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

function frameValueKey(input) {
  const parts = [], active = new Set();
  const number = v => 'n' + (Object.is(v, -0) ? '-0' : v) + ';';
  function visit(v, depth) {
    if (depth > 128) throw Error('Value key depth limit');
    if (v === null) { parts.push('z'); return; }
    const type = typeof v;
    if (type === 'undefined') { parts.push('u'); return; }
    if (type === 'boolean') { parts.push(v ? 't' : 'f'); return; }
    if (type === 'number') { parts.push(number(v)); return; }
    if (type === 'string') { parts.push('s' + v.length + ':' + v); return; }
    if (type !== 'object' || active.has(v)) throw Error('Invalid value key');
    active.add(v);
    if (Array.isArray(v)) {
      parts.push('a' + v.length + '[');
      for (let i = 0; i < v.length; i++) visit(v[i], depth + 1);
      parts.push(']');
    } else {
      const keys = Object.keys(v).sort();
      parts.push('o' + keys.length + '{');
      for (const k of keys) { parts.push('k' + k.length + ':' + k); visit(v[k], depth + 1); }
      parts.push('}');
    }
    active.delete(v);
  }
  visit(input, 0);
  return parts.join('');
}

// Panel host (100% parity with index.html FrameSceneControl)
const emptyEl = document.getElementById('frame-control-empty');
const contentEl = document.getElementById('frame-control-content');
const declEl = document.getElementById('frame-control-decl');
let declarativePrograms = [];

const FrameSceneControl = (() => {
  const panels = new Set(), mounted = new Map();
  const report = err => console.error('Scene Control panel failed', err);
  function release(slot) {
    slot.live = false;
    try { slot.dispose?.(); } catch (err) { report(err); }
    slot.root.remove();
  }
  function renderDeclarative() {
    declEl.innerHTML = '';
    if (panels.size > 0 || !declarativePrograms.length) {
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
  function sync() {
    for (const [panel, slot] of mounted) {
      if (!panels.has(panel)) { mounted.delete(panel); release(slot); }
    }
    for (const panel of panels) {
      if (mounted.has(panel)) continue;
      const section = document.createElement('section');
      const slot = { root: section, live: true, dispose: null };
      contentEl.append(section);
      mounted.set(panel, slot);
      try {
        const res = panel({ window, document, root: section, host: window });
        Promise.resolve(res).then(dispose => {
          if (typeof dispose !== 'function') return;
          if (slot.live) slot.dispose = dispose;
          else try { dispose(); } catch (err) { report(err); }
        }, err => {
          if (slot.live) { section.textContent = err.message; section.setAttribute('role', 'alert'); }
          report(err);
        });
      } catch (err) {
        section.textContent = err.message;
        section.setAttribute('role', 'alert');
        report(err);
      }
    }
    renderDeclarative();
    const hasDecl = !declEl.hidden;
    emptyEl.hidden = panels.size > 0 || hasDecl;
    publishStatus();
  }
  function register(mount, { defaultNavigation = true } = {}) {
    if (typeof defaultNavigation !== 'boolean') throw TypeError('defaultNavigation must be a boolean');
    if (typeof mount !== 'function') throw TypeError('Scene Control register expects a function receiving {window,document,root,host}.');
    const panel = context => mount(context);
    panels.add(panel);
    sync();
    let live = true;
    return () => { if (!live) return; live = false; panels.delete(panel); sync(); };
  }
  function reset() {
    panels.clear();
    sync();
  }
  function inspect() { return { open: true, panels: panels.size }; }
  return Object.freeze({ register, inspect, reset, sync, setDeclarative(list) { declarativePrograms = Array.isArray(list) ? list : []; sync(); } });
})();
window.frameControl = FrameSceneControl;
)FRAME_SC_1",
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
  transaction(fn) { return typeof fn === 'function' ? fn() : undefined; },
  refresh() {},
  engine: {
    pluginLocal() { return [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]; },
    pluginSetLocal() {}
  }
};
window.frameCore = portableCore;

// Plan parser matching index.html createSceneProgramPlans
const plans = (() => {
  const format = 'frame.scene-control', ident = /^[a-f0-9]{32}$/, aliasRe = /^[A-Za-z_$][\w$.-]{0,127}$/, ctxRe = /^(main|worker:[A-Za-z0-9_.-]{1,64})$/;
  let cached = null, versions = new Map();
  const err = (code, msg) => { throw Object.assign(new Error(msg), { code }); };
  const shape = (v, keys) => { if (!v || typeof v !== 'object' || Array.isArray(v) || Object.keys(v).some(k => !keys.includes(k))) err('INVALID_DESCRIPTOR', 'Unexpected program descriptor properties'); };
  function read() {
    if (cached) return cached;
    if (!docState.ready) return [];
    const recordsByOwner = new Map();
    recordsByOwner.set('scene', new Map((docState.rootAuthorData?.records || []).map(r => [r.id, r])));
    for (const [ownerHash, env] of Object.entries(docState.objectAuthorData || {})) {
      recordsByOwner.set(ownerHash, new Map((env?.records || []).map(r => [r.id, r])));
    }
    const objByHash = new Map((docState.objects || []).map(o => [o.hash, o]));
    const used = new Set();
    function record(ref) {
      if (!ref || ref.kind !== 'record' || ref.unresolved) err('MISSING_SOURCE', 'A resolved typed record reference is required');
      const m = recordsByOwner.get(ref.owner);
      const r = m?.get(ref.id);
      if (!r) err('MISSING_SOURCE', 'Referenced author record is missing');
      return r;
    }
    function source(ref) {
      const r = record(ref);
      if (r.kind !== 'source' || r.payload?.language !== 'javascript') err('INVALID_SOURCE', 'A JavaScript source record is required');
      const key = ref.owner + ':' + ref.id, old = versions.get(key);
      used.add(key);
      if (!old || old.revision !== r.revision || old.text !== r.payload.text) {
        versions.set(key, { revision: r.revision, text: r.payload.text, token: crypto.randomUUID() });
      }
      return { owner: ref.owner, id: ref.id, revision: r.revision, name: r.name, text: r.payload.text, signature: versions.get(key).token };
    }
    function refAt(r, idx) {
      if (!Number.isSafeInteger(idx) || idx < 0 || idx >= (r.refs || []).length) err('INVALID_DESCRIPTOR', 'Program reference index is out of range');
      return r.refs[idx];
    }
    function binding(ref) {
      if (ref?.kind === 'record') {
        const b = record(ref);
        if (b.kind !== 'binding') err('INVALID_BINDING', 'Binding alias must reference an object, field or binding record');
        ref = refAt(b, b.payload.target);
      }
      if (!['object', 'field'].includes(ref?.kind)) err('INVALID_BINDING', 'Binding alias requires a typed object or field reference');
      return { ...ref };
    }
    function table(v, resolve) {
      if (v === undefined) return {};
      if (!v || typeof v !== 'object' || Array.isArray(v) || Object.keys(v).length > 128) err('INVALID_DESCRIPTOR', 'Program alias table is invalid');
      return Object.fromEntries(Object.entries(v).map(([name, index]) => {
        if (!aliasRe.test(name) || ['__proto__', 'prototype', 'constructor'].includes(name)) err('INVALID_DESCRIPTOR', 'Invalid program alias');
        return [name, resolve(index)];
      }));
    }
    const list = [];
    function visit(ownerNs, recs) {
      for (const r of recs || []) {
        if (r.kind !== 'opaque' || r.payload?.format !== format) continue;
        const plan = { owner: ownerNs, id: r.id, name: r.name, revision: r.revision, availability: 'available', signature: '', source: null, imports: {}, bindings: {}, params: {}, context: 'main', start: 'manual' };
        try {
          if (r.payload.version !== 1) err('UNSUPPORTED_VERSION', 'Unsupported Scene Control descriptor version');
          const d = r.payload.data;
          shape(d, ['source', 'context', 'start', 'imports', 'bindings', 'params']);
          const selectedContext = d.context === undefined ? 'main' : d.context;
          if (typeof selectedContext !== 'string' || !ctxRe.test(selectedContext) || (d.start !== undefined && !['manual', 'ready'].includes(d.start))) {
            err('INVALID_DESCRIPTOR', 'Invalid program context or startup mode');
          }
          if (d.params !== undefined && (!d.params || typeof d.params !== 'object' || Array.isArray(d.params))) {
            err('INVALID_DESCRIPTOR', 'Program params must be a JSON object');
          }
          plan.context = selectedContext;
          plan.start = d.start || 'manual';
          plan.source = source(refAt(r, d.source));
          plan.imports = table(d.imports, i => source(refAt(r, i)));
          plan.bindings = table(d.bindings, i => binding(refAt(r, i)));
          plan.params = d.params || {};
          plan.signature = frameValueKey([r.id, r.revision, r.refs, d, plan.bindings, plan.source.signature, Object.entries(plan.imports).map(([k, v]) => [k, v.signature])]);
          if (ownerNs !== 'scene' && objByHash.get(ownerNs)?.enabled === false) {
            plan.availability = 'disabled';
            plan.error = { code: 'OWNER_DISABLED', message: 'The program owner is disabled' };
          }
        } catch (e) {
          plan.availability = 'unavailable';
          plan.error = { code: e.code || 'INVALID_DESCRIPTOR', message: e.message };
          plan.signature = frameValueKey([r.id, r.revision, r.refs, r.payload]);
        }
        list.push(plan);
      }
    }
    visit('scene', docState.rootAuthorData?.records);
    for (const [ownerHash, env] of Object.entries(docState.objectAuthorData || {})) {
      if (ident.test(ownerHash)) visit(ownerHash, env?.records);
    }
    for (const k of versions.keys()) if (!used.has(k)) versions.delete(k);
    cached = list;
    return list;
  }
  return Object.freeze({
    read,
    get({ owner, id }) { return read().find(p => p.owner === owner && p.id === id) || null; },
    invalidate({ document: resetDoc = false } = {}) { cached = null; if (resetDoc) versions = new Map(); }
  });
})();
)FRAME_SC_2",
R"FRAME_SC_3(
// Full Scene Program Runtime (main + named Worker realms)
const runtime = (() => {
  const LIMITS = Object.freeze({ jobs: 128, resultBytes: 65536 });
  const instances = new Map(), workers = new Map(), jobs = new Map();
  let documentToken = docState.token, serial = 0, jobSerial = 0;
  const clock = () => performance.now();
  const makeErr = (code, msg) => Object.assign(new Error(msg), { code });
  const problem = e => ({ code: typeof e?.code === 'string' ? e.code : 'PROGRAM_FAILED', message: String(e?.message || e).slice(0, 4096) });
  const keyOf = p => frameValueKey([p.owner, p.id]);
  const available = plan => plan && plan.availability === 'available';
  const statusOf = i => ({ owner: i.owner, id: i.id, name: i.name, context: i.context, generation: i.generation, state: i.state, desired: i.desired, signature: i.signatureTag, startedAt: i.startedAt || null, updatedAt: i.updatedAt, error: i.error || null, reason: i.reason || null });
  function publish(i, state, reason = null, err = null) {
    i.state = state; i.reason = reason; i.error = err ? problem(err) : null; i.updatedAt = clock();
    publishStatus();
  }
  function guard(i, requireReady = true) {
    if (!i.live || instances.get(i.key) !== i || docState.token !== i.documentToken) throw makeErr('STALE_INSTANCE', 'Scene program belongs to an inactive document or activation');
    if (!docState.ready) { if (requireReady) throw makeErr('NOT_READY', 'Native document is temporarily unavailable'); return true; }
    const live = plans.get({ owner: i.owner, id: i.id });
    if (!available(live) || live.signature !== i.signature) throw makeErr('STALE_INSTANCE', 'Scene program descriptor or dependency changed');
    return true;
  }
  function createRealm(host) {
    const modules = new Map(), active = new Map();
    const fail = (code, message) => Object.assign(new Error(message), { code });
    const summarize = e => ({ code: typeof e?.code === 'string' ? e.code : 'PROGRAM_FAILED', message: String(e?.message || e).slice(0, 4096) });
    function moduleFor(source) {
      const key = frameValueKey([source.owner, source.id, source.revision, source.text]);
      if (modules.has(key)) return modules.get(key);
      let url;
      const promise = Promise.resolve().then(() => {
        url = URL.createObjectURL(new Blob([source.text], { type: 'text/javascript' }));
        return import(url);
      }).catch(e => { if (modules.get(key) === promise) modules.delete(key); throw e; })
        .finally(() => { if (url) URL.revokeObjectURL(url); });
      modules.set(key, promise);
      return promise;
    }
    function assertLive(i) { if (!i.live || active.get(i.key) !== i) throw fail('STALE_INSTANCE', 'Scene program activation has stopped'); host.guard(i.key); }
    function cleanOne(i, fn) { try { Promise.resolve(fn()).catch(e => host.diagnostic(i.key, 'cleanup', summarize(e))); } catch (e) { host.diagnostic(i.key, 'cleanup', summarize(e)); } }
    function cleanup(i, fn) {
      if (typeof fn !== 'function') throw fail('INVALID_CLEANUP', 'cleanup expects a function');
      if (!i.live) { cleanOne(i, fn); return () => {}; }
      try { assertLive(i); } catch (e) { cleanOne(i, fn); throw e; }
      i.cleanups.add(fn);
      return () => i.cleanups.delete(fn);
    }
    function contextFor(i, plan) {
      const resources = {
        listen(target, type, fn, options) { assertLive(i); target.addEventListener(type, fn, options); cleanup(i, () => target.removeEventListener(type, fn, options)); return fn; },
        timeout(fn, ms, ...args) { assertLive(i); let forget = () => {}; const id = setTimeout(() => { forget(); try { assertLive(i); Promise.resolve(fn(...args)).catch(e => host.diagnostic(i.key, 'callback', summarize(e))); } catch (e) { host.diagnostic(i.key, 'callback', summarize(e)); } }, ms); forget = cleanup(i, () => clearTimeout(id)); return id; },
        interval(fn, ms, ...args) { assertLive(i); const id = setInterval(() => { try { assertLive(i); Promise.resolve(fn(...args)).catch(e => host.diagnostic(i.key, 'callback', summarize(e))); } catch (e) { host.diagnostic(i.key, 'callback', summarize(e)); } }, ms); cleanup(i, () => clearInterval(id)); return id; },
        animationFrame(fn) { assertLive(i); if (typeof requestAnimationFrame !== 'function') throw fail('UNAVAILABLE', 'requestAnimationFrame is unavailable'); let forget = () => {}; const id = requestAnimationFrame(t => { forget(); try { assertLive(i); Promise.resolve(fn(t)).catch(e => host.diagnostic(i.key, 'callback', summarize(e))); } catch (e) { host.diagnostic(i.key, 'callback', summarize(e)); } }); forget = cleanup(i, () => cancelAnimationFrame(id)); return id; },
        dom(node) { assertLive(i); cleanup(i, () => node.remove()); return node; },
        objectURL(blob) { assertLive(i); const u = URL.createObjectURL(blob); cleanup(i, () => URL.revokeObjectURL(u)); return u; }
      };
      const callFn = (name, args = {}) => { assertLive(i); return host.call(i.key, name, args); };
      const listFn = () => { assertLive(i); return host.listTools(i.key); };
      const batchFn = (calls, opts) => { assertLive(i); return host.batch ? host.batch(i.key, calls, opts) : nativeBatch(calls, opts); };
      const apiObj = Object.freeze({ call: callFn, listTools: listFn, batch: batchFn });
      const ctx = {
        owner: plan.owner, id: plan.id, name: plan.name, context: plan.context,
        params: structuredClone(plan.params || {}), bindings: structuredClone(plan.bindings || {}),
        signal: i.controller.signal, cleanup: fn => cleanup(i, fn), resources,
        import: alias => { assertLive(i); if (!Object.hasOwn(plan.imports || {}, alias)) throw fail('UNKNOWN_IMPORT', 'Unknown internal source alias: ' + alias); return moduleFor(plan.imports[alias]); },
        call: callFn, listTools: listFn, frame: apiObj, api: apiObj
      };
      if (host.getControl) {
        ctx.control = Object.freeze({
          register: (mount, options) => { assertLive(i); const unreg = host.getControl().register(mount, options); cleanup(i, unreg); return unreg; }
        });
      }
      if (host.getCore) Object.defineProperty(ctx, 'core', { enumerable: true, get() { assertLive(i); return host.getCore(i.key); } });
      return Object.freeze(ctx);
    }
    async function start(key, plan) {
      const i = { key, live: true, cleanups: new Set(), controller: new AbortController(), namespace: null, hooks: null };
      active.set(key, i);
      try {
        const ns = await moduleFor(plan.source);
        assertLive(i);
        i.namespace = ns;
        const hooks = typeof ns.activate === 'function' ? await ns.activate(contextFor(i, plan)) : null;
        if (hooks !== null && hooks !== undefined && (typeof hooks !== 'object' || Array.isArray(hooks))) throw fail('INVALID_ACTIVATION', 'activate(ctx) must return an object or nothing');
        i.hooks = hooks || {};
        if (typeof i.hooks.dispose === 'function') cleanup(i, () => i.hooks.dispose());
        assertLive(i);
        return { exports: [...new Set([...Object.keys(ns).filter(k => k !== 'activate' && typeof ns[k] === 'function'), ...Object.keys(i.hooks.exports || {}).filter(k => typeof i.hooks.exports[k] === 'function')])].slice(0, 256) };
      } catch (e) { stop(key); throw e; }
    }
    function stop(key) {
      const i = active.get(key);
      if (!i) return;
      i.live = false; active.delete(key); i.controller.abort();
      for (const fn of i.cleanups) { i.cleanups.delete(fn); cleanOne(i, fn); }
      i.hooks = null; i.namespace = null;
    }
    async function invoke(key, method, args) {
      const i = active.get(key);
      if (!i) throw fail('NOT_RUNNING', 'Scene program is not active');
      assertLive(i);
      const fn = Object.hasOwn(i.hooks?.exports || {}, method) ? i.hooks.exports[method] : (method !== 'activate' && Object.hasOwn(i.namespace || {}, method) ? i.namespace[method] : null);
      if (typeof fn !== 'function') throw fail('UNKNOWN_EXPORT', 'Unknown callable export: ' + method);
      const val = await fn.apply(i.hooks, args || []);
      assertLive(i);
      return val;
    }
    return { start, stop, invoke, stats: () => ({ modules: modules.size, activations: active.size }) };
  }
  const main = createRealm({
    guard: key => { const i = [...instances.values()].find(v => v.realmKey === key); if (!i) throw makeErr('STALE_INSTANCE', 'Activation stopped'); guard(i, false); },
    call: (key, name, args) => { const i = [...instances.values()].find(v => v.realmKey === key); if (!i) throw makeErr('STALE_INSTANCE', 'Activation stopped'); guard(i); return nativeCall(name, args); },
    batch: (key, calls, opts) => { const i = [...instances.values()].find(v => v.realmKey === key); if (!i) throw makeErr('STALE_INSTANCE', 'Activation stopped'); guard(i); return nativeBatch(calls, opts); },
    listTools: () => nativeListTools(),
    getControl: () => FrameSceneControl,
    getCore: key => { const i = [...instances.values()].find(v => v.realmKey === key); if (!i) throw makeErr('STALE_INSTANCE', 'Activation stopped'); guard(i, false); return portableCore; },
    diagnostic: (_key, phase, err) => console.error('Scene program diagnostic', phase, err)
  });

  function workerBootstrap(realmFactory) {
    const requests = new Map(), alive = new Set(); let ser = 0;
    const prob = e => ({ code: typeof e?.code === 'string' ? e.code : 'PROGRAM_FAILED', message: String(e?.message || e).slice(0, 4096) });
    function rpc(key, type, payload) {
      if (!alive.has(key)) return Promise.reject(Object.assign(new Error('Activation stopped'), { code: 'STALE_INSTANCE' }));
      const id = ++ser;
      return new Promise((resolve, reject) => { requests.set(id, { resolve, reject }); postMessage({ type, id, key, ...payload }); });
    }
    const realm = realmFactory({
      guard: key => { if (!alive.has(key)) throw Object.assign(new Error('Activation stopped'), { code: 'STALE_INSTANCE' }); },
      call: (key, name, args) => rpc(key, 'api', { name, args }),
      batch: (key, calls, opts) => rpc(key, 'batch', { calls, opts }),
      listTools: key => rpc(key, 'tools', {}),
      diagnostic: (key, phase, error) => postMessage({ type: 'diagnostic', key, phase, error })
    });
    onmessage = ev => {
      const m = ev.data;
      if (m.type === 'response') { const r = requests.get(m.id); if (!r) return; requests.delete(m.id); m.error ? r.reject(Object.assign(new Error(m.error.message), { code: m.error.code })) : r.resolve(m.value); return; }
      if (m.type !== 'request') return;
      (async () => {
        try {
          let value;
          if (m.operation === 'start') { alive.add(m.key); try { value = await realm.start(m.key, m.plan); } catch (e) { alive.delete(m.key); throw e; } }
          else if (m.operation === 'stop') { alive.delete(m.key); realm.stop(m.key); value = { stopped: true }; }
          else if (m.operation === 'invoke') value = await realm.invoke(m.key, m.method, m.args);
          else throw Object.assign(new Error('Unknown Worker operation'), { code: 'INVALID_OPERATION' });
          postMessage({ type: 'result', id: m.id, value });
        } catch (e) { postMessage({ type: 'result', id: m.id, error: prob(e) }); }
      })();
    };
  }
  function createWorker(context) {
    const src = frameValueKey.toString() + ';(' + workerBootstrap.toString() + ')(' + createRealm.toString() + ');';
    const url = URL.createObjectURL(new Blob([src], { type: 'text/javascript' }));
    const worker = new Worker(url, { type: 'module', name: context });
    const w = { context, worker, url, requests: new Map(), serial: 0, live: true };
    workers.set(context, w);
    worker.onmessage = ev => {
      if (!w.live) return;
      const m = ev.data;
      if (m.type === 'result') { const r = w.requests.get(m.id); if (!r) return; w.requests.delete(m.id); m.error ? r.reject(Object.assign(new Error(m.error.message), { code: m.error.code })) : r.resolve(m.value); return; }
      if (m.type === 'api' || m.type === 'batch' || m.type === 'tools') {
        const i = [...instances.values()].find(v => v.realmKey === m.key && v.context === context);
        Promise.resolve().then(() => { if (!i) throw makeErr('STALE_INSTANCE', 'Activation stopped'); guard(i); return m.type === 'api' ? nativeCall(m.name, m.args) : m.type === 'batch' ? nativeBatch(m.calls, m.opts) : nativeListTools(); })
          .then(value => { if (w.live) worker.postMessage({ type: 'response', id: m.id, value }); }, e => { if (w.live) worker.postMessage({ type: 'response', id: m.id, error: problem(e) }); });
      }
    };
    worker.onerror = ev => { ev.preventDefault?.(); terminate(context, 'worker-error', makeErr('WORKER_FAILED', ev.message || 'Worker failed')); };
    return w;
  }
  function wReq(w, payload) {
    if (!w.live) return Promise.reject(makeErr('CONTEXT_TERMINATED', 'Worker terminated'));
    const id = ++w.serial;
    return new Promise((resolve, reject) => { w.requests.set(id, { resolve, reject }); w.worker.postMessage({ type: 'request', id, ...payload }); });
  }
  function terminate(context, reason, err = null) {
)FRAME_SC_3",
R"FRAME_SC_4(    const w = workers.get(context), affected = [];
    for (const i of instances.values()) if (i.context === context && i.live) { i.live = false; publish(i, err ? 'error' : 'stopped', reason, err); affected.push({ owner: i.owner, id: i.id }); }
    if (w) { w.live = false; workers.delete(context); w.worker.terminate(); URL.revokeObjectURL(w.url); for (const r of w.requests.values()) r.reject(err || makeErr('CONTEXT_TERMINATED', 'Worker stopped')); w.requests.clear(); }
    return affected;
  }
  function retire(i, reason) {
    if (!i.live) return Promise.resolve({ affected: [] });
    i.live = false; publish(i, 'stopping', reason);
    return new Promise(resolve => setTimeout(() => {
      if (i.context === 'main') { main.stop(i.realmKey); publish(i, 'stopped', reason); resolve({ affected: [{ owner: i.owner, id: i.id }] }); return; }
      const w = workers.get(i.context);
      if (!w) { publish(i, 'stopped', reason); resolve({ affected: [{ owner: i.owner, id: i.id }] }); return; }
      wReq(w, { operation: 'stop', key: i.realmKey }).finally(() => {
        if (workers.get(i.context) === w && ![...instances.values()].some(p => p.live && p.context === i.context)) terminate(i.context, 'last-instance-stopped');
        publish(i, 'stopped', reason);
        resolve({ affected: [{ owner: i.owner, id: i.id }] });
      });
    }, 0));
  }
  function makeJob(op, i, run) {
    const id = 'native-job-' + (++jobSerial);
    const j = { jobId: id, operation: op, state: 'queued', createdAt: clock(), startedAt: null, finishedAt: null };
    jobs.set(id, j);
    if (jobs.size > LIMITS.jobs) jobs.delete(jobs.keys().next().value);
    setTimeout(() => {
      j.state = 'running'; j.startedAt = clock();
      Promise.resolve().then(run).then(val => { j.result = val === undefined ? null : val; j.state = 'completed'; }, e => { j.error = problem(e); j.state = 'error'; })
        .finally(() => { j.finishedAt = clock(); publishStatus(); });
    }, 0);
    return { jobId: id, operation: op, state: 'queued', owner: i?.owner || null, id: i?.id || null };
  }
  function prepare(plan) {
    const key = keyOf(plan);
    const i = { key, owner: plan.owner, id: plan.id, name: plan.name || '', context: plan.context, signature: plan.signature, generation: ++serial, documentToken: docState.token, desired: true, live: true, state: 'queued', updatedAt: clock(), signatureTag: String(plan.signature.length) };
    i.realmKey = key + ':' + i.generation;
    instances.set(key, i);
    return i;
  }
  async function launch(i, plan) {
    try {
      guard(i); publish(i, 'starting');
      const res = i.context === 'main' ? await main.start(i.realmKey, plan) : await wReq(workers.get(i.context) || createWorker(i.context), { operation: 'start', key: i.realmKey, plan });
      guard(i, false); i.startedAt = clock(); publish(i, 'running');
      return { ...statusOf(i), exports: res.exports };
    } catch (e) {
      if (i.live) { i.live = false; publish(i, 'error', 'activation-failed', e); if (i.context === 'main') main.stop(i.realmKey); }
      throw e;
    }
  }
  function start(target) {
    const p = plans.get(target);
    if (!p) throw makeErr('MISSING_PROGRAM', 'Scene program descriptor does not exist');
    if (!available(p)) throw makeErr('UNAVAILABLE_PROGRAM', 'Scene program unavailable: ' + JSON.stringify(p.error || p.availability));
    const old = instances.get(keyOf(p));
    if (old?.live && old.signature === p.signature) return makeJob('start', old, () => statusOf(old));
    if (old?.live) void retire(old, 'restart');
    const i = prepare(p);
    return makeJob('start', i, () => launch(i, p));
  }
  function stop(target) {
    const i = instances.get(keyOf(target));
    if (!i) throw makeErr('MISSING_PROGRAM', 'Scene program is not running');
    i.desired = false;
    const p = retire(i, 'explicit-stop');
    return makeJob('stop', null, async () => ({ context: i.context, ...await p }));
  }
  function restart(target) {
    const p = plans.get(target);
    if (!p) throw makeErr('MISSING_PROGRAM', 'Scene program descriptor does not exist');
    const old = instances.get(keyOf(p));
    if (old?.live) void retire(old, 'explicit-restart');
    const i = prepare(p);
    return makeJob('restart', i, () => launch(i, p));
  }
  function invoke(target) {
    const i = instances.get(keyOf(target));
    if (!i || i.state !== 'running') throw makeErr('NOT_RUNNING', 'Scene program is not running');
    guard(i);
    return makeJob('invoke', i, () => i.context === 'main' ? main.invoke(i.realmKey, target.method, target.args || []) : wReq(workers.get(i.context), { operation: 'invoke', key: i.realmKey, method: target.method, args: target.args || [] }));
  }
  function poll({ jobId }) {
    const j = jobs.get(jobId);
    if (!j) throw makeErr('MISSING_JOB', 'Scene program job does not exist');
    return j;
  }
  function terminateContext({ context }) {
    if (typeof context !== 'string' || !context.startsWith('worker:')) throw makeErr('INVALID_CONTEXT', 'Named Worker context required');
    const affected = terminate(context, 'explicit-termination');
    return makeJob('terminateContext', null, () => ({ context, affected }));
  }
  function reconcile(documentChanged) {
    if (documentChanged || docState.token !== documentToken) {
      for (const ctx of [...workers.keys()]) terminate(ctx, 'document-changed');
      for (const i of instances.values()) if (i.context === 'main') { i.live = false; main.stop(i.realmKey); }
      instances.clear();
      FrameSceneControl.reset();
      documentToken = docState.token;
    }
    if (!docState.ready) { publishStatus(); return; }
    const allPlans = plans.read(), byKey = new Map(allPlans.map(p => [keyOf(p), p])), toStart = [];
    for (const [k, i] of instances) {
      const p = byKey.get(k);
      if (!p) { void retire(i, 'descriptor-removed'); instances.delete(k); continue; }
      if (i.live && (!available(p) || p.signature !== i.signature)) {
        void retire(i, 'descriptor-changed');
        if (available(p)) toStart.push(p);
      }
    }
    for (const p of toStart) { try { start(p); } catch (e) { console.error(e); } }
    for (const p of allPlans) {
      if (p.start === 'ready' && available(p) && !instances.has(keyOf(p))) {
        try { start(p); } catch (e) { console.error(e); }
      }
    }
    publishStatus();
  }
  function status(target) {
    if (target?.owner !== undefined && target?.id !== undefined) {
      const i = instances.get(keyOf(target)), p = plans.get(target);
      return i ? statusOf(i) : p ? { owner: p.owner, id: p.id, name: p.name, context: p.context, state: 'idle', availability: p.availability, error: p.error || null } : null;
    }
    return {
      available: true,
      runtime: 'webview2',
      ready: !!docState.ready,
      panels: FrameSceneControl.inspect().panels,
      instances: [...instances.values()].map(statusOf),
      contexts: [...workers.values()].map(w => ({ context: w.context, pendingRequests: w.requests.size })),
      main: main.stats()
    };
  }
  return Object.freeze({ start, stop, restart, invoke, poll, terminateContext, reconcile, status });
})();
window.framePrograms = runtime;

function publishStatus() {
  try {
    const st = runtime.status();
    post({ type: 'statusSnapshot', panels: st.panels || 0, status: st });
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
    FrameSceneControl.setDeclarative(msg.declarativePrograms || []);
    runtime.reconcile(docChanged);
    return;
  }

  if (msg.type === 'programCommand') {
    const { id, op, args = {} } = msg;
    Promise.resolve().then(() => {
      if (op === 'status') return runtime.status(args);
      if (op === 'start') return runtime.start(args);
      if (op === 'stop') return runtime.stop(args);
      if (op === 'restart') return runtime.restart(args);
      if (op === 'invoke') return runtime.invoke(args);
      if (op === 'job') return runtime.poll(args);
      if (op === 'terminateContext') return runtime.terminateContext(args);
      throw new Error('Unknown program operation: ' + op);
    }).then(result => {
      post({ type: 'cmdReply', id, ok: true, result });
    }, err => {
      post({ type: 'cmdReply', id, ok: false, error: err?.message || String(err) });
    });
    return;
  }

  if (msg.type === 'diagEval') {
    const { id, expr } = msg;
    Promise.resolve().then(() => (0, eval)('(' + expr + ')')).then(result => {
      post({ type: 'cmdReply', id, ok: true, result: result === undefined ? null : result });
    }, err => {
      post({ type: 'cmdReply', id, ok: false, error: err?.message || String(err) });
    });
  }
});

post({ type: 'shellReady' });
publishStatus();
})();
</script>
</body>
</html>
)FRAME_SC_4"
};

static std::string buildSceneControlShellHtml() {
    size_t total = 0u;
    for (const auto& c : kSceneControlShellChunks) total += c.size();
    std::string out;
    out.reserve(total);
    for (const auto& c : kSceneControlShellChunks) out.append(c.data(), c.size());
    return out;
}

struct StaWindowState {
    SceneControlHost* host = nullptr;
    Microsoft::WRL::ComPtr<ICoreWebView2Environment> env;
    Microsoft::WRL::ComPtr<ICoreWebView2Controller>  controller;
    Microsoft::WRL::ComPtr<ICoreWebView2>            webview;
    std::function<void()>                            drainToWeb;
    std::function<void()>                            applyShowState;
    std::function<void()>                            onHide;
};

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
    case kWmShutdown:
        if (st && st->controller) {
            st->controller->Close();
            st->controller.Reset();
            st->webview.Reset();
            st->env.Reset();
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
        (void)ownerGuid;
        for (const auto& [rid, rec] : env.records) {
            (void)rid;
            bool any = false;
            if (recordIsReadySceneControl(rec, any)) return true;
        }
    }
    return false;
}

bool SceneControlHost::hasAnySceneControlProgram(const SceneStore& scene) {
    for (const auto& [ownerGuid, env] : scene.authorData().all()) {
        (void)ownerGuid;
        for (const auto& [rid, rec] : env.records) {
            (void)rid;
            bool any = false;
            recordIsReadySceneControl(rec, any);
            if (any) return true;
        }
    }
    return false;
}

std::string SceneControlHost::lastError() const {
    std::lock_guard<std::mutex> lk(stateMutex_);
    return lastError_;
}

std::string SceneControlHost::cachedStatusJson() const {
    std::lock_guard<std::mutex> lk(stateMutex_);
    if (!cachedStatusJson_.empty()) return cachedStatusJson_;
    std::ostringstream oss;
    oss << "{\"available\":" << (isCompiledWithWebView2() ? "true" : "false")
        << ",\"runtime\":\"webview2\",\"ready\":" << (shellReady_.load() ? "true" : "false")
        << ",\"open\":" << (windowVisible_.load() ? "true" : "false")
        << ",\"panels\":" << panelCount_.load()
        << ",\"instances\":[],\"contexts\":[]}";
    return oss.str();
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

void SceneControlHost::shutdown() {
    if (!threadStarted_.exchange(false, std::memory_order_acq_rel)) return;
    stopRequested_.store(true, std::memory_order_release);
    if (HWND h = hwnd_.load(std::memory_order_acquire)) {
        PostMessageW(h, kWmShutdown, 0, 0);
    }
    if (staThread_.joinable()) staThread_.join();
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

    static constexpr wchar_t kClassName[] = L"FrameSceneControlWebView2Wnd";
    static std::atomic<bool> classRegistered{false};
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!classRegistered.exchange(true)) {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = sceneControlWndProc;
        wc.hInstance     = hInst;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
    }

    const UINT dpi = ownerHwnd ? GetDpiForWindow(ownerHwnd) : 96u;
    const int winW = MulDiv(420, static_cast<int>(dpi), 96);
    const int winH = MulDiv(520, static_cast<int>(dpi), 96);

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
    const BOOL darkMode = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));
    const COLORREF capColor = RGB(0, 0, 0);
    const COLORREF txtColor = RGB(0xCF, 0xCF, 0xCF);
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &capColor, sizeof(capColor));
    DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/,    &txtColor, sizeof(txtColor));

    StaWindowState st{};
    st.host = this;
    st.onHide = [this]() {
        windowVisible_.store(false, std::memory_order_release);
    };
    st.applyShowState = [this, hwnd]() {
        const int cmd = pendingShowState_.exchange(0, std::memory_order_acq_rel);
        if (cmd == 1 || cmd == 3) {
            ShowWindow(hwnd, SW_SHOW);
            if (cmd == 1) SetForegroundWindow(hwnd);
            windowVisible_.store(true, std::memory_order_release);
        } else if (cmd == 2) {
            ShowWindow(hwnd, SW_HIDE);
            windowVisible_.store(false, std::memory_order_release);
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
    hwnd_.store(hwnd, std::memory_order_release);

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
    const std::filesystem::path shellDir = std::filesystem::path(userDataDir) / L"shell";
    std::filesystem::create_directories(shellDir, ec);
    const std::string shellHtml = buildSceneControlShellHtml();
    {
        std::ofstream shellOut(shellDir / L"index.html", std::ios::binary | std::ios::trunc);
        if (shellOut) {
            shellOut.write(shellHtml.data(), static_cast<std::streamsize>(shellHtml.size()));
        }
    }

    auto* envHandler = new EnvCompletedHandler([this, hwnd, shellDir, &st](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(hr) || !env) {
            std::lock_guard<std::mutex> lk(stateMutex_);
            char buf[96];
            std::snprintf(buf, sizeof(buf), "WebView2 environment init failed (0x%08lX)", static_cast<unsigned long>(hr));
            lastError_ = buf;
            initFailed_.store(true, std::memory_order_release);
            return S_OK;
        }
        st.env = env;
        auto* ctrlHandler = new ControllerCompletedHandler([this, hwnd, shellDir, &st](HRESULT chr, ICoreWebView2Controller* ctrl) -> HRESULT {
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
                    auto* resHandler = new WebResourceHandler([&st](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                        Microsoft::WRL::ComPtr<ICoreWebView2WebResourceRequest> req;
                        if (FAILED(args->get_Request(&req)) || !req) return S_OK;
                        LPWSTR uriW = nullptr;
                        req->get_Uri(&uriW);
                        const std::wstring uri = uriW ? uriW : L"";
                        if (uriW) CoTaskMemFree(uriW);
                        if (uri.starts_with(L"https://frame-control.local/")) {
                            const std::string fallbackHtml = buildSceneControlShellHtml();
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
                    st.webview->add_WebResourceRequested(resHandler, &resTok);
                    resHandler->Release();
                }

                EventRegistrationToken msgTok{};
                auto* msgHandler = new WebMessageHandler([this, hwnd](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                    LPWSTR rawW = nullptr;
                    if (FAILED(args->TryGetWebMessageAsString(&rawW)) || !rawW) {
                        if (FAILED(args->get_WebMessageAsJson(&rawW)) || !rawW) return S_OK;
                    }
                    const std::string raw = wideToUtf8(rawW);
                    CoTaskMemFree(rawW);

                    SimpleJson j{};
                    if (!parseSimpleJson(raw, j) || j.kind != SimpleJson::Kind::Object) return S_OK;
                    const SimpleJson* typeJ = j.get("type");
                    if (!typeJ || typeJ->kind != SimpleJson::Kind::String) return S_OK;
                    const std::string& type = typeJ->sVal;

                    if (type == "shellReady") {
                        shellReady_.store(true, std::memory_order_release);
                        std::string syncMsg;
                        {
                            std::lock_guard<std::mutex> lk(stateMutex_);
                            syncMsg = pendingSyncDocJson_;
                        }
                        if (!syncMsg.empty()) enqueueToWeb(std::move(syncMsg));
                        PostMessageW(hwnd, kWmDrainToWeb, 0, 0);
                        return S_OK;
                    }
                    if (type == "statusSnapshot") {
                        if (const auto* pn = j.get("panels"); pn && pn->kind == SimpleJson::Kind::Number) {
                            panelCount_.store(static_cast<u32>(std::max(0.0, pn->nVal)), std::memory_order_release);
                        }
                        if (const auto* sj = j.get("status")) {
                            std::lock_guard<std::mutex> lk(stateMutex_);
                            cachedStatusJson_ = sj->rawSlice;
                        }
                        return S_OK;
                    }
                    if (type == "cmdReply") {
                        const auto* idJ = j.get("id");
                        if (!idJ || idJ->kind != SimpleJson::Kind::String) return S_OK;
                        const bool ok = j.get("ok") && j.get("ok")->kind == SimpleJson::Kind::Bool && j.get("ok")->bVal;
                        std::string payload;
                        if (ok) {
                            payload = j.get("result") ? j.get("result")->rawSlice : "null";
                        } else {
                            payload = (j.get("error") && j.get("error")->kind == SimpleJson::Kind::String)
                                          ? j.get("error")->sVal
                                          : "Scene Control command failed";
                        }
                        {
                            std::lock_guard<std::mutex> lk(replyMutex_);
                            auto it = pendingReplies_.find(idJ->sVal);
                            if (it != pendingReplies_.end()) {
                                it->second.ok          = ok;
                                it->second.payloadJson = std::move(payload);
                                it->second.done        = true;
                            }
                        }
                        replyCv_.notify_all();
                        return S_OK;
                    }
                    if (type == "aiCall" || type == "aiBatch" || type == "listTools" || type == "declWidget") {
                        PendingAiRequest req{};
                        req.kind = type;
                        if (const auto* idJ = j.get("id"); idJ && idJ->kind == SimpleJson::Kind::String) req.id = idJ->sVal;
                        if (const auto* tJ = j.get("tool"); tJ && tJ->kind == SimpleJson::Kind::String) req.tool = tJ->sVal;
                        req.payloadJson = raw;
                        {
                            std::lock_guard<std::mutex> lk(fromWebMutex_);
                            incomingAi_.push_back(std::move(req));
                        }
                        return S_OK;
                    }
                    return S_OK;
                });
                st.webview->add_WebMessageReceived(msgHandler, &msgTok);
                msgHandler->Release();

                st.webview->Navigate(L"https://frame-control.local/index.html");
            }
            return S_OK;
        });
        env->CreateCoreWebView2Controller(hwnd, ctrlHandler);
        ctrlHandler->Release();
        return S_OK;
    });

    const HRESULT envHr = CreateCoreWebView2EnvironmentWithOptions(nullptr, userDataDir.c_str(), nullptr, envHandler);
    envHandler->Release();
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

    if (st.controller) {
        st.controller->Close();
        st.controller.Reset();
    }
    st.webview.Reset();
    st.env.Reset();
    hwnd_.store(nullptr, std::memory_order_release);
    windowVisible_.store(false, std::memory_order_release);
    if (didCoInit) CoUninitialize();
#else
    (void)ownerHwnd;
    (void)showInitially;
#endif
}

void SceneControlHost::syncDocument(editor::CommandBus& bus,
                                    const SceneStore& scene,
                                    u64 documentToken,
                                    bool documentChanged) {
    if (!isCompiledWithWebView2()) return;

    auto readOwnerDataJson = [&](const std::string& ownerTok) -> std::string {
        const auto res = bus.dispatch("authorData.get", {{"owner", ownerTok}});
        if (!res.ok) return "{\"version\":1,\"revision\":0,\"records\":[]}";
        SimpleJson envJ{};
        if (parseSimpleJson(res.message, envJ)) {
            if (const auto* d = envJ.get("data")) return d->rawSlice;
        }
        return "{\"version\":1,\"revision\":0,\"records\":[]}";
    };

    std::ostringstream oss;
    oss << "{\"type\":\"syncDocument\",\"token\":" << jsonEsc("doc-" + std::to_string(documentToken))
        << ",\"documentChanged\":" << (documentChanged ? "true" : "false")
        << ",\"frame\":" << scene.animation().timeline().currentFrame
        << ",\"playing\":" << (scene.animation().timeline().playing ? "true" : "false")
        << ",\"rootAuthorData\":" << readOwnerDataJson("scene")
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
        oss << jsonEsc(hex) << ":" << readOwnerDataJson(hex);
    }
    oss << "},\"objects\":[";

    const u32 lim = std::min<u32>(scene.count(), 2048u);
    for (u32 i = 0; i < lim; ++i) {
        if (i > 0u) oss << ",";
        const u32 pSlot = scene.parentSlots()[i];
        const std::string parentHex = (pSlot != kInvalidU32 && pSlot < scene.count()) ? scene.guids()[pSlot].toHex() : "";
        oss << "{\"hash\":" << jsonEsc(scene.guids()[i].toHex())
            << ",\"name\":" << jsonEsc(scene.names()[i])
            << ",\"type\":" << jsonEsc(entityKindToCanonicalType(scene.kinds()[i]))
            << ",\"parent\":" << (parentHex.empty() ? "null" : jsonEsc(parentHex))
            << ",\"visible\":" << ((scene.flags()[i] & kEntityVisible) ? "true" : "false")
            << ",\"enabled\":" << ((scene.flags()[i] & kEntityEnabled) ? "true" : "false") << "}";
    }
    oss << "],\"declarativePrograms\":[";
    const auto& progs = scene.programs().all();
    for (size_t pi = 0; pi < progs.size(); ++pi) {
        if (pi > 0u) oss << ",";
        const auto& p = progs[pi];
        oss << "{\"id\":" << jsonEsc(p.id)
            << ",\"title\":" << jsonEsc(p.title)
            << ",\"enabled\":" << (p.enabled ? "true" : "false")
            << ",\"widgets\":[";
        for (size_t wi = 0; wi < p.widgets.size(); ++wi) {
            if (wi > 0u) oss << ",";
            const auto& w = p.widgets[wi];
            oss << "{\"id\":" << jsonEsc(w.id)
                << ",\"kind\":" << jsonEsc(w.kind)
                << ",\"label\":" << jsonEsc(w.label)
                << ",\"min\":" << w.minVal
                << ",\"max\":" << w.maxVal
                << ",\"step\":" << w.step
                << ",\"value\":" << w.value
                << ",\"boolVal\":" << (w.boolVal ? "true" : "false")
                << ",\"command\":" << jsonEsc(w.command) << "}";
        }
        oss << "]}";
    }
    oss << "]}";

    std::string jsonStr = oss.str();
    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        pendingSyncDocJson_ = jsonStr;
    }
    if (shellReady_.load(std::memory_order_acquire)) {
        enqueueToWeb(std::move(jsonStr));
    }
}

bool SceneControlHost::pump(editor::CommandBus& bus,
                            SceneStore& scene,
                            const std::function<void(const std::string& toolName)>& onToolExecuted) {
    std::deque<PendingAiRequest> work;
    {
        std::lock_guard<std::mutex> lk(fromWebMutex_);
        work.swap(incomingAi_);
    }
    if (work.empty()) return false;

    bool mutated = false;
    for (const auto& req : work) {
        if (req.kind == "declWidget") {
            SimpleJson j{};
            if (parseSimpleJson(req.payloadJson, j)) {
                const auto* pid = j.get("programId");
                const auto* wid = j.get("widgetId");
                if (pid && wid && pid->kind == SimpleJson::Kind::String && wid->kind == SimpleJson::Kind::String) {
                    if (SceneControlProgram* prog = scene.programs().get(pid->sVal)) {
                        const SceneControlProgram before = *prog;
                        for (auto& w : prog->widgets) {
                            if (w.id != wid->sVal) continue;
                            if (w.kind == "slider" && j.get("value") && j.get("value")->kind == SimpleJson::Kind::Number) {
                                w.value = std::clamp(j.get("value")->nVal, w.minVal, w.maxVal);
                                scene.evaluateSceneControlProgramWithUndo(*prog, "Scene Control Widget", &before);
                                mutated = true;
                            } else if (w.kind == "toggle" && j.get("boolVal") && j.get("boolVal")->kind == SimpleJson::Kind::Bool) {
                                w.boolVal = j.get("boolVal")->bVal;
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

        std::string bridgeReq;
        if (req.kind == "listTools") {
            bridgeReq = "{\"op\":\"listTools\"}";
        } else if (req.kind == "aiBatch") {
            SimpleJson j{};
            if (parseSimpleJson(req.payloadJson, j)) {
                const std::string callsRaw = j.get("calls") ? j.get("calls")->rawSlice : "[]";
                const bool stopOnErr = !(j.get("stopOnError") && j.get("stopOnError")->kind == SimpleJson::Kind::Bool && !j.get("stopOnError")->bVal);
                bridgeReq = "{\"op\":\"batch\",\"calls\":" + callsRaw + ",\"stopOnError\":" + (stopOnErr ? "true" : "false") + "}";
            } else {
                bridgeReq = "{\"op\":\"batch\",\"calls\":[]}";
            }
        } else {
            SimpleJson j{};
            if (parseSimpleJson(req.payloadJson, j)) {
                const std::string argsRaw = (j.get("args") && j.get("args")->kind == SimpleJson::Kind::Object) ? j.get("args")->rawSlice : "{}";
                bridgeReq = "{\"op\":\"call\",\"tool\":" + jsonEsc(req.tool) + ",\"args\":" + argsRaw + "}";
            } else {
                bridgeReq = "{\"op\":\"call\",\"tool\":" + jsonEsc(req.tool) + ",\"args\":{}}";
            }
        }

        const std::string respJson = editor::executeFrameAiJson(bridgeReq, bus, scene);
        mutated = true;
        if (onToolExecuted) onToolExecuted(req.tool.empty() ? req.kind : req.tool);

        std::string reply = "{\"type\":\"aiResult\",\"id\":" + jsonEsc(req.id) + ",\"result\":" + respJson + "}";
        enqueueToWeb(std::move(reply));
    }
    return mutated;
}

bool SceneControlHost::waitUntilReady(editor::CommandBus& bus,
                                      SceneStore& scene,
                                      u32 timeoutMs,
                                      const std::function<void(const std::string& toolName)>& onToolExecuted) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (initFailed_.load(std::memory_order_acquire)) return false;
        pump(bus, scene, onToolExecuted);
        if (shellReady_.load(std::memory_order_acquire)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return shellReady_.load(std::memory_order_acquire);
}

bool SceneControlHost::callRuntimeCommand(const std::string& op,
                                          const std::string& argsJson,
                                          editor::CommandBus& bus,
                                          SceneStore& scene,
                                          std::string& outJson,
                                          u32 timeoutMs,
                                          const std::function<void(const std::string& toolName)>& onToolExecuted) {
    if (!waitUntilReady(bus, scene, timeoutMs, onToolExecuted)) {
        outJson = lastError().empty() ? "WebView2 Scene Control runtime did not become ready" : lastError();
        return false;
    }

    const std::string id = "cmd_" + std::to_string(nextCmdId_.fetch_add(1ull, std::memory_order_relaxed));
    {
        std::lock_guard<std::mutex> lk(replyMutex_);
        pendingReplies_[id] = PendingRuntimeReply{};
    }

    const std::string argsObj = argsJson.empty() ? "{}" : argsJson;
    enqueueToWeb("{\"type\":\"programCommand\",\"id\":" + jsonEsc(id) + ",\"op\":" + jsonEsc(op) + ",\"args\":" + argsObj + "}");

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        pump(bus, scene, onToolExecuted);
        std::unique_lock<std::mutex> lk(replyMutex_);
        auto it = pendingReplies_.find(id);
        if (it != pendingReplies_.end() && it->second.done) {
            const bool ok = it->second.ok;
            outJson = std::move(it->second.payloadJson);
            pendingReplies_.erase(it);
            return ok;
        }
        replyCv_.wait_for(lk, std::chrono::milliseconds(5));
    }

    {
        std::lock_guard<std::mutex> lk(replyMutex_);
        pendingReplies_.erase(id);
    }
    outJson = "Scene Control command timed out: " + op;
    return false;
}

bool SceneControlHost::evalDiagnosticJson(const std::string& jsExpr,
                                          editor::CommandBus& bus,
                                          SceneStore& scene,
                                          std::string& outJson,
                                          u32 timeoutMs,
                                          const std::function<void(const std::string& toolName)>& onToolExecuted) {
    if (!waitUntilReady(bus, scene, timeoutMs, onToolExecuted)) {
        outJson = "WebView2 runtime not ready";
        return false;
    }
    const std::string id = "diag_" + std::to_string(nextCmdId_.fetch_add(1ull, std::memory_order_relaxed));
    {
        std::lock_guard<std::mutex> lk(replyMutex_);
        pendingReplies_[id] = PendingRuntimeReply{};
    }
    enqueueToWeb("{\"type\":\"diagEval\",\"id\":" + jsonEsc(id) + ",\"expr\":" + jsonEsc(jsExpr) + "}");

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        pump(bus, scene, onToolExecuted);
        std::unique_lock<std::mutex> lk(replyMutex_);
        auto it = pendingReplies_.find(id);
        if (it != pendingReplies_.end() && it->second.done) {
            const bool ok = it->second.ok;
            outJson = std::move(it->second.payloadJson);
            pendingReplies_.erase(it);
            return ok;
        }
        replyCv_.wait_for(lk, std::chrono::milliseconds(5));
    }
    {
        std::lock_guard<std::mutex> lk(replyMutex_);
        pendingReplies_.erase(id);
    }
    outJson = "diagEval timed out";
    return false;
}

} // namespace frame::ui
