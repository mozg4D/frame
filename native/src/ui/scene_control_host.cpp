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
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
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
                    const auto readUnit = [&](unsigned& code) {
                        if (p + 4 > src.size()) return false;
                        for (int k = 0; k < 4; ++k) {
                            const char h = src[p++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(10 + h - 'a');
                            else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(10 + h - 'A');
                            else return false;
                        }
                        return true;
                    };
                    unsigned code = 0;
                    if (!readUnit(code)) return false;
                    if (code >= 0xD800 && code <= 0xDFFF) {
                        if (code >= 0xDC00 || src.substr(p, 2) != "\\u") return false;
                        p += 2;
                        unsigned low = 0;
                        if (!readUnit(low) || low < 0xDC00 || low > 0xDFFF) return false;
                        code = 0x10000 + ((code - 0xD800) << 10) + low - 0xDC00;
                        dst.push_back(static_cast<char>(0xF0 | (code >> 18)));
                        dst.push_back(static_cast<char>(0x80 | ((code >> 12) & 63)));
                        dst.push_back(static_cast<char>(0x80 | ((code >> 6) & 63)));
                        dst.push_back(static_cast<char>(0x80 | (code & 63)));
                    } else if (code < 0x80u) dst.push_back(static_cast<char>(code));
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
            const auto [end, ec] = std::from_chars(src.data()+p, src.data()+src.size(), v.nVal);
            if (ec != std::errc{} || !std::isfinite(v.nVal)) return false;
            p = static_cast<size_t>(end - src.data());
            v.kind = SimpleJson::Kind::Number;
            v.rawSlice = std::string(src.substr(startPos, p - startPos));
            return true;
        }
        return false;
    };
    if (!parseVal(parseVal, out, 0)) return false;
    skipWs();
    return p == src.size();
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

template <typename Fn>
class NewWindowRequestedHandler final : public ICoreWebView2NewWindowRequestedEventHandler {
public:
    explicit NewWindowRequestedHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2NewWindowRequestedEventHandler) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(ref_.fetch_add(1u) + 1u); }
    ULONG STDMETHODCALLTYPE Release() override {
        const u32 n = ref_.fetch_sub(1u) - 1u; if (n == 0u) delete this; return n;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2NewWindowRequestedEventArgs* args) override {
        return fn_(sender, args);
    }
private:
    std::atomic<u32> ref_{1u};
    Fn fn_;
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

// Panel & Multi-Surface host (100% parity with index.html FrameSceneControl)
const emptyEl = document.getElementById('frame-control-empty');
const contentEl = document.getElementById('frame-control-content');
const declEl = document.getElementById('frame-control-decl');
let declarativePrograms = [];
let hostMetrics = { width: 1280, height: 720, fullscreen: false, defaultWindowVisible: false, playerInline: false };
const pendingFullscreenReqs = new Map();

const FrameSceneControl = (() => {
  const MODES = ['auto', 'overlay', 'window'];
  const ANCHORS = ['top-left', 'top-center', 'top-right', 'center-left', 'center', 'center-right', 'bottom-left', 'bottom-center', 'bottom-right', 'stretch'];
  const ID_RE = /^[A-Za-z0-9_.:-]{1,128}$/, BG_BAD = /[;{}<>]/;
  const entries = new Map(), defaultMounted = new Map();
  let seq = 0, navigationOwners = 0, defaultMode = 'auto', defaultOverlayOpen = false, defaultOverlayWin = null, defaultOverlaySlotReady = false;
  function defaultConfigDefaults() {
    return { anchor: 'top-left', x: 16, y: 16, right: null, bottom: null, width: 360, height: 480, minWidth: null, minHeight: null, maxWidth: null, maxHeight: null, zIndex: 50, visible: true, title: 'Scene Control | Frame', resizable: true, background: '#202020' };
  }
  let defaultConfig = defaultConfigDefaults();
  const report = err => console.error('Scene Control panel failed', err);

  function validateOpts(raw, isPatch = false) {
    if (raw === undefined || raw === null) return {};
    if (typeof raw !== 'object' || Array.isArray(raw)) throw TypeError('Scene Control surface options must be an object');
    const out = {};
    if ('id' in raw && raw.id !== undefined) {
      if (isPatch) throw TypeError('Surface id cannot be changed');
      if (typeof raw.id !== 'string' || !ID_RE.test(raw.id)) throw TypeError('Invalid Scene Control surface id');
      out.id = raw.id;
    }
    if ('defaultNavigation' in raw && raw.defaultNavigation !== undefined) {
      if (typeof raw.defaultNavigation !== 'boolean') throw TypeError('defaultNavigation must be a boolean');
      out.defaultNavigation = raw.defaultNavigation;
    }
    if ('mode' in raw && raw.mode !== undefined) {
      if (!MODES.includes(raw.mode)) throw TypeError('mode must be auto, overlay or window');
      out.mode = raw.mode;
    }
    if ('anchor' in raw && raw.anchor !== undefined) {
      if (!ANCHORS.includes(raw.anchor)) throw TypeError('Invalid surface anchor: ' + raw.anchor);
      out.anchor = raw.anchor;
    }
    for (const k of ['x', 'y', 'right', 'bottom']) {
      if (k in raw && raw[k] !== undefined) {
        if (raw[k] === null) out[k] = null;
        else if (typeof raw[k] === 'number' && Number.isFinite(raw[k])) out[k] = raw[k];
        else throw TypeError(k + ' must be a finite number');
      }
    }
    for (const k of ['width', 'height']) {
      if (k in raw && raw[k] !== undefined) {
        if (raw[k] === null || raw[k] === 'auto') out[k] = 'auto';
        else if (typeof raw[k] === 'number' && Number.isFinite(raw[k]) && raw[k] >= 1) out[k] = raw[k];
        else throw TypeError(k + ' must be "auto" or a positive finite number');
      }
    }
    for (const k of ['minWidth', 'minHeight', 'maxWidth', 'maxHeight']) {
      if (k in raw && raw[k] !== undefined) {
        if (raw[k] === null) out[k] = null;
        else if (typeof raw[k] === 'number' && Number.isFinite(raw[k]) && raw[k] >= 1) out[k] = raw[k];
        else throw TypeError(k + ' must be a positive finite number');
      }
    }
    if ('zIndex' in raw && raw.zIndex !== undefined) {
      if (raw.zIndex === null) out.zIndex = null;
      else if (typeof raw.zIndex === 'number' && Number.isInteger(raw.zIndex) && raw.zIndex >= -1000 && raw.zIndex <= 10000) out.zIndex = raw.zIndex;
      else throw TypeError('zIndex must be an integer between -1000 and 10000');
    }
    if ('visible' in raw && raw.visible !== undefined) {
      if (typeof raw.visible !== 'boolean') throw TypeError('visible must be a boolean');
      out.visible = raw.visible;
    }
    if ('resizable' in raw && raw.resizable !== undefined) {
      if (typeof raw.resizable !== 'boolean') throw TypeError('resizable must be a boolean');
      out.resizable = raw.resizable;
    }
    if ('title' in raw && raw.title !== undefined) {
      if (typeof raw.title !== 'string' || raw.title.length > 128) throw TypeError('title must be a string up to 128 characters');
      out.title = raw.title;
    }
    if ('background' in raw && raw.background !== undefined) {
      if (typeof raw.background !== 'string' || raw.background.length > 64 || BG_BAD.test(raw.background)) throw TypeError('Invalid background color');
      out.background = raw.background;
    }
    return out;
  }

  function computeOverlayRect(cfg, vpW, vpH, autoW, autoH) {
    const anchor = cfg.anchor || 'top-left';
    const hasX = typeof cfg.x === 'number', hasY = typeof cfg.y === 'number', hasR = typeof cfg.right === 'number', hasB = typeof cfg.bottom === 'number';
    const xOff = hasX ? cfg.x : 0, yOff = hasY ? cfg.y : 0;
    let w;
    if (anchor === 'stretch' || (cfg.width === 'auto' && hasX && hasR)) w = Math.max(1, vpW - xOff - (hasR ? cfg.right : 0));
    else w = cfg.width === 'auto' ? Math.max(1, autoW || 240) : cfg.width;
    if (typeof cfg.minWidth === 'number') w = Math.max(w, cfg.minWidth);
    if (typeof cfg.maxWidth === 'number') w = Math.min(w, cfg.maxWidth);
    w = Math.max(1, Math.min(w, Math.max(1, vpW)));
    let h;
    if (anchor === 'stretch' || (cfg.height === 'auto' && hasY && hasB)) h = Math.max(1, vpH - yOff - (hasB ? cfg.bottom : 0));
    else h = cfg.height === 'auto' ? Math.max(1, autoH || 120) : cfg.height;
    if (typeof cfg.minHeight === 'number') h = Math.max(h, cfg.minHeight);
    if (typeof cfg.maxHeight === 'number') h = Math.min(h, cfg.maxHeight);
    h = Math.max(1, Math.min(h, Math.max(1, vpH)));
    let left;
    if (anchor.endsWith('-right')) left = vpW - w - (hasR ? cfg.right : xOff);
    else if (anchor === 'center' || anchor.endsWith('-center')) left = Math.round((vpW - w) / 2) + xOff;
    else left = xOff;
    let top;
    if (anchor.startsWith('bottom-')) top = vpH - h - (hasB ? cfg.bottom : yOff);
    else if (anchor === 'center' || anchor.startsWith('center-')) top = Math.round((vpH - h) / 2) + yOff;
    else top = yOff;
    left = Math.max(0, Math.min(left, Math.max(0, vpW - w)));
    top = Math.max(0, Math.min(top, Math.max(0, vpH - h)));
    return { x: Math.round(left), y: Math.round(top), width: Math.round(w), height: Math.round(h) };
  }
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
    return {
      id: entry.id, mode: entry.mode, resolvedMode: rMode, open: isOpen, visible: entry.visible,
      anchor: entry.anchor, x: entry.x, y: entry.y, right: entry.right, bottom: entry.bottom,
      width: entry.width, height: entry.height,
      minWidth: entry.minWidth, minHeight: entry.minHeight, maxWidth: entry.maxWidth, maxHeight: entry.maxHeight,
      zIndex: entry.zIndex ?? (50 + entry.order), title: entry.title, resizable: entry.resizable,
      background: entry.background, defaultNavigation: entry.defaultNavigation,
      computedRect: rect
    };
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
    for (const k of ['anchor', 'x', 'y', 'right', 'bottom', 'width', 'height', 'minWidth', 'minHeight', 'maxWidth', 'maxHeight', 'zIndex', 'visible', 'title', 'resizable', 'background']) {
      if (k in p) defaultConfig[k] = p[k];
    }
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
    for (const k of ['mode', 'anchor', 'x', 'y', 'right', 'bottom', 'width', 'height', 'minWidth', 'minHeight', 'maxWidth', 'maxHeight', 'zIndex', 'visible', 'title', 'resizable', 'background', 'defaultNavigation']) {
      if (k in p) entry[k] = p[k];
    }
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

  function register(mount, options = {}) {
    if (typeof mount !== 'function') throw TypeError('Scene Control register expects a function receiving {window,document,root,host}.');
    const opts = validateOpts(options, false);
    const id = opts.id || ('surface-' + (++seq));
    if (entries.has(id)) throw Error('Scene Control surface id already exists: ' + id);
    const order = ++seq;
    const entry = {
      id, order, mount,
      mode: opts.mode || 'auto',
      anchor: opts.anchor || 'top-left',
      x: opts.x ?? null, y: opts.y ?? null, right: opts.right ?? null, bottom: opts.bottom ?? null,
      width: opts.width ?? 'auto', height: opts.height ?? 'auto',
      minWidth: opts.minWidth ?? null, minHeight: opts.minHeight ?? null, maxWidth: opts.maxWidth ?? null, maxHeight: opts.maxHeight ?? null,
      zIndex: opts.zIndex ?? null,
      visible: opts.visible !== undefined ? opts.visible : true,
      title: opts.title || 'Scene Control | Frame',
      resizable: opts.resizable !== undefined ? opts.resizable : true,
      background: opts.background || '#202020',
      defaultNavigation: opts.defaultNavigation !== undefined ? opts.defaultNavigation : true,
      win: null, slot: null, observer: null, opened: false, closedByUser: false, autoW: 0, autoH: 0, handle: null
    };
    let live = true;
    const unregister = () => { if (!live) return; live = false; remove(id); };
    const handle = Object.assign(unregister, {
      id,
      update: patch => update(id, patch),
      open: () => open(id),
      focus: () => focus(id),
      close: () => close(id),
      show: () => update(id, { visible: true }),
      hide: () => update(id, { visible: false }),
      inspect: () => entries.has(id) ? snapshotOf(entry) : null,
      dispose: unregister
    });
    entry.handle = handle;
    entries.set(id, entry);
    if (entry.mode === 'auto') {
      if (effectiveDefaultOverlay()) defaultOverlayOpen = true;
      syncDefault();
    } else {
      syncEntry(entry);
    }
    return handle;
  }

  function list() {
    const out = [];
    for (const e of entries.values()) out.push(snapshotOf(e));
    return out;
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
    defaultConfig = defaultConfigDefaults();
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
    const objsByHash = new Map();
    for (const o of docState.objects || []) {
      if (!objsByHash.has(o.hash)) objsByHash.set(o.hash, []);
      objsByHash.get(o.hash).push(o);
    }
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
    function visit(ownerNs, recs, ownerObj = null) {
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
          if (ownerNs !== 'scene' && ownerObj?.enabled === false) {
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
      if (!ident.test(ownerHash)) continue;
      const matches = objsByHash.get(ownerHash) || [];
      if (matches.length === 1) {
        visit(ownerHash, env?.records, matches[0]);
      } else {
        const isAmb = matches.length > 1;
        for (const r of env?.records || []) {
          if (r.kind !== 'opaque' || r.payload?.format !== format) continue;
          list.push({
            owner: ownerHash, id: r.id, name: r.name, revision: r.revision,
            availability: 'unavailable',
            signature: (isAmb ? 'ambiguous:' : 'missing:') + r.id,
            error: isAmb
              ? { code: 'AMBIGUOUS_OWNER', message: 'Program owner is not unique' }
              : { code: 'MISSING_OWNER', message: 'Program owner does not exist in scene' },
            context: 'main', start: 'manual', source: null, imports: {}, bindings: {}, params: {}
          });
        }
      }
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
      const subscribeFn = (filterOrFn, maybeFn) => {
        assertLive(i);
        const fn = typeof filterOrFn === 'function' ? filterOrFn : maybeFn;
        const filter = typeof filterOrFn === 'function' ? {} : (filterOrFn && typeof filterOrFn === 'object' ? filterOrFn : {});
        if (typeof fn !== 'function') throw fail('INVALID_SUBSCRIPTION', 'subscribe expects a callback function');
        const entry = { filter, fn };
        i.subscriptions.add(entry);
        const off = () => i.subscriptions.delete(entry);
        cleanup(i, off);
        return off;
      };
      const addHook = (bucket, fn) => {
        assertLive(i);
        if (typeof fn !== 'function') throw fail('INVALID_HOOK', 'lifecycle hook expects a function');
        bucket.add(fn);
        const off = () => bucket.delete(fn);
        cleanup(i, off);
        return off;
      };
      const lifecycle = Object.freeze({
        onHistory: fn => addHook(i.lifecycle.onHistory, fn),
        onBeforeSave: fn => addHook(i.lifecycle.onBeforeSave, fn),
        onFrame: fn => addHook(i.lifecycle.onFrame, fn)
      });
      const ctx = {
        owner: plan.owner, id: plan.id, name: plan.name, context: plan.context,
        params: structuredClone(plan.params || {}), bindings: structuredClone(plan.bindings || {}),
        signal: i.controller.signal, cleanup: fn => cleanup(i, fn), resources, subscribe: subscribeFn, lifecycle,
        import: alias => { assertLive(i); if (!Object.hasOwn(plan.imports || {}, alias)) throw fail('UNKNOWN_IMPORT', 'Unknown internal source alias: ' + alias); return moduleFor(plan.imports[alias]); },
        call: callFn, listTools: listFn, frame: apiObj, api: apiObj
      };
      if (host.getControl) {
        ctx.control = Object.freeze({
          register: (mount, options) => { assertLive(i); const unreg = host.getControl().register(mount, options); cleanup(i, unreg); return unreg; },
          open: id => { assertLive(i); return host.getControl().open(id); },
          close: id => { assertLive(i); return host.getControl().close(id); },
          focus: id => { assertLive(i); return host.getControl().focus(id); },
          update: (id, patch) => { assertLive(i); return host.getControl().update(id, patch); },
          remove: id => { assertLive(i); return host.getControl().remove(id); },
          list: () => { assertLive(i); return host.getControl().list(); },
          inspect: id => { assertLive(i); return host.getControl().inspect(id); },
          fullscreen: enabled => { assertLive(i); return host.getControl().fullscreen(enabled); }
        });
      }
      if (host.getCore) Object.defineProperty(ctx, 'core', { enumerable: true, get() { assertLive(i); return host.getCore(i.key); } });
      return Object.freeze(ctx);
    }
    async function start(key, plan) {
      const i = { key, live: true, cleanups: new Set(), subscriptions: new Set(), lifecycle: { onHistory: new Set(), onBeforeSave: new Set(), onFrame: new Set() }, controller: new AbortController(), namespace: null, hooks: null };
      active.set(key, i);
      try {
        const ns = await moduleFor(plan.source);
        assertLive(i);
        i.namespace = ns;
        const hooks = typeof ns.activate === 'function' ? await ns.activate(contextFor(i, plan)) : null;
        if (hooks !== null && hooks !== undefined && (typeof hooks !== 'object' || Array.isArray(hooks))) throw fail('INVALID_ACTIVATION', 'activate(ctx) must return an object or nothing');
        i.hooks = hooks || {};
        if (typeof i.hooks.dispose === 'function') cleanup(i, () => i.hooks.dispose());
        if (typeof i.hooks.onHistory === 'function') i.lifecycle.onHistory.add(i.hooks.onHistory);
        if (typeof i.hooks.onBeforeSave === 'function') i.lifecycle.onBeforeSave.add(i.hooks.onBeforeSave);
        if (typeof i.hooks.onFrame === 'function') i.lifecycle.onFrame.add(i.hooks.onFrame);
        assertLive(i);
        return { exports: [...new Set([...Object.keys(ns).filter(k => k !== 'activate' && typeof ns[k] === 'function'), ...Object.keys(i.hooks.exports || {}).filter(k => typeof i.hooks.exports[k] === 'function')])].slice(0, 256) };)FRAME_SC_3",
R"FRAME_SC_3B(
      } catch (e) { stop(key); throw e; }
    }
    function stop(key) {
      const i = active.get(key);
      if (!i) return;
      i.live = false; active.delete(key);
      i.subscriptions.clear(); i.lifecycle.onHistory.clear(); i.lifecycle.onBeforeSave.clear(); i.lifecycle.onFrame.clear();
      i.controller.abort();
      for (const fn of i.cleanups) { i.cleanups.delete(fn); cleanOne(i, fn); }
      i.hooks = null; i.namespace = null;
    }
    function matchesSubscription(filter, ev) {
      if (!filter || typeof filter !== 'object') return true;
      if (Array.isArray(filter.events) && filter.events.length && !filter.events.includes(ev.type)) return false;
      if (filter.objects && filter.objects !== 'all') {
        const wanted = Array.isArray(filter.objects) ? filter.objects : [filter.objects];
        const ids = Array.isArray(ev.objects) ? ev.objects : [];
        if (!ids.some(id => wanted.includes(id))) return false;
      }
      if (filter.fields && filter.fields !== 'all') {
        const wanted = Array.isArray(filter.fields) ? filter.fields : [filter.fields];
        const fs = Array.isArray(ev.fields) ? ev.fields : [];
        if (!fs.some(f => wanted.includes(f?.name) || wanted.includes(f?.owner + ':' + f?.name))) return false;
      }
      return true;
    }
    async function dispatchEvent(key, payload) {
      const targets = key ? [active.get(key)].filter(Boolean) : [...active.values()];
      for (const i of targets) {
        if (!i.live) continue;
        const ev = structuredClone(payload);
        for (const sub of [...i.subscriptions]) {
          if (!i.live) break;
          if (!matchesSubscription(sub.filter, ev)) continue;
          try { await Promise.resolve(sub.fn(ev)); } catch (e) { host.diagnostic(i.key, 'subscription', summarize(e)); }
        }
        if (ev.type === 'history' && i.lifecycle.onHistory.size) {
          for (const fn of [...i.lifecycle.onHistory]) {
            if (!i.live) break;
            try { await Promise.resolve(fn({ action: ev.history || ev.reason || 'undo', objects: ev.objects, poses: ev.poses, frame: ev.frame, playing: ev.playing, revision: ev.revision })); }
            catch (e) { host.diagnostic(i.key, 'onHistory', summarize(e)); }
          }
        }
        if (ev.type === 'frame' && i.lifecycle.onFrame.size) {
          for (const fn of [...i.lifecycle.onFrame]) {
            if (!i.live) break;
            try { await Promise.resolve(fn({ frame: ev.frame, playing: ev.playing, objects: ev.objects, poses: ev.poses, revision: ev.revision })); }
            catch (e) { host.diagnostic(i.key, 'onFrame', summarize(e)); }
          }
        }
      }
      return { delivered: targets.length };
    }
    async function runBeforeSave(key, detail) {
      const targets = key ? [active.get(key)].filter(Boolean) : [...active.values()];
      let ran = 0;
      for (const i of targets) {
        if (!i.live || !i.lifecycle.onBeforeSave.size) continue;
        for (const fn of [...i.lifecycle.onBeforeSave]) {
          if (!i.live) break;
          ran++;
          try {
            await Promise.race([
              Promise.resolve(fn(structuredClone(detail || {}))),
              new Promise((_, rej) => setTimeout(() => rej(fail('BEFORE_SAVE_TIMEOUT', 'onBeforeSave hook exceeded 5000ms budget')), 5000))
            ]);
          } catch (e) { host.diagnostic(i.key, 'onBeforeSave', summarize(e)); }
        }
      }
      return { ran };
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
    return { start, stop, invoke, dispatchEvent, runBeforeSave, stats: () => ({ modules: modules.size, activations: active.size }) };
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
          else if (m.operation === 'event') value = await realm.dispatchEvent(m.key || null, m.payload);
          else if (m.operation === 'beforeSave') value = await realm.runBeforeSave(m.key || null, m.detail);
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
)FRAME_SC_3B",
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
  async function dispatchEvent(payload) {
    const runningList = [...instances.values()].filter(i => i.live && i.state === 'running');
    if (!runningList.length) return { delivered: 0 };
    const tasks = [];
    if (runningList.some(i => i.context === 'main')) {
      tasks.push(main.dispatchEvent(null, payload).catch(e => console.error('Scene event error', e)));
    }
    const workerContexts = new Set(runningList.filter(i => i.context !== 'main').map(i => i.context));
    for (const ctx of workerContexts) {
      const w = workers.get(ctx);
      if (w?.live) tasks.push(wReq(w, { operation: 'event', payload }).catch(e => console.error('Worker scene event error', e)));
    }
    await Promise.allSettled(tasks);
    return { delivered: runningList.length };
  }
  async function runBeforeSave(detail) {
    const runningList = [...instances.values()].filter(i => i.live && i.state === 'running');
    if (!runningList.length) return { ran: 0 };
    let ran = 0;
    if (runningList.some(i => i.context === 'main')) {
      const r = await main.runBeforeSave(null, detail).catch(e => { console.error('onBeforeSave error', e); return { ran: 0 }; });
      ran += r?.ran || 0;
    }
    const workerContexts = new Set(runningList.filter(i => i.context !== 'main').map(i => i.context));
    for (const ctx of workerContexts) {
      const w = workers.get(ctx);
      if (w?.live) {
        const r = await wReq(w, { operation: 'beforeSave', detail }).catch(e => { console.error('Worker onBeforeSave error', e); return { ran: 0 }; });
        ran += r?.ran || 0;
      }
    }
    return { ran };
  }
  return Object.freeze({ start, stop, restart, invoke, poll, terminateContext, reconcile, status, dispatchEvent, runBeforeSave });
})();
window.framePrograms = runtime;

function publishStatus() {
  try {
    const st = runtime.status();
    post({ type: 'statusSnapshot', panels: st.panels || 0, defaultNavigation: FrameSceneControl.defaultNavigation, status: st });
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
    if (msg.event) void runtime.dispatchEvent(msg.event);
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
      if (op === 'panel') {
        const patch = {};
        for (const k of ['mode','anchor','x','y','right','bottom','width','height','minWidth','minHeight','maxWidth','maxHeight','zIndex','visible','title','resizable','background']) {
          if (args[k] !== undefined) patch[k] = args[k];
        }
        const act = args.action || 'inspect';
        if (args.id !== undefined) {
          if (Object.keys(patch).length) FrameSceneControl.update(args.id, patch);
          if (act === 'inspect') return FrameSceneControl.inspect(args.id);
          if (act === 'close') return FrameSceneControl.close(args.id);
          if (act === 'open' || act === 'focus') return FrameSceneControl.open(args.id);
          throw new Error('Invalid Scene Control panel action: ' + act);
        }
        if (Object.keys(patch).length) FrameSceneControl.update(null, patch);
        if (act === 'inspect') return FrameSceneControl.inspect();
        if (act === 'close') return FrameSceneControl.close();
        if (act === 'open' || act === 'focus') return FrameSceneControl.open();
        throw new Error('Invalid Scene Control panel action: ' + act);
      }
      if (op === 'surfaces') {
        const act = args.action || 'list';
        if (act === 'list') return { fullscreen: !!hostMetrics.fullscreen, surfaces: FrameSceneControl.list() };
        if (act === 'fullscreen') return await FrameSceneControl.fullscreen(args.enabled);
        if (act === 'inspect') return args.id !== undefined ? FrameSceneControl.inspect(args.id) : FrameSceneControl.inspect();
        if (!args.id) throw new Error('Surface id is required for action: ' + act);
        if (act === 'open') return FrameSceneControl.open(args.id);
        if (act === 'focus') return FrameSceneControl.focus(args.id);
        if (act === 'close') return FrameSceneControl.close(args.id);
        if (act === 'remove') return { id: args.id, removed: FrameSceneControl.remove(args.id) };
        if (act === 'update') {
          const patch = {};
          for (const k of ['mode','anchor','x','y','right','bottom','width','height','minWidth','minHeight','maxWidth','maxHeight','zIndex','visible','title','resizable','background']) {
            if (args[k] !== undefined) patch[k] = args[k];
          }
          return FrameSceneControl.update(args.id, patch);
        }
        throw new Error('Unsupported surface action: ' + act);
      }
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
    i32         zIndex     = 50;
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
    const f64 xOff = s.hasX ? s.x : 0.0;
    const f64 yOff = s.hasY ? s.y : 0.0;
    f64 w = 240.0;
    if (s.anchor == "stretch" || (s.autoWidth && s.hasX && s.hasR)) {
        w = std::max(1.0, vpW - xOff - (s.hasR ? s.right : 0.0));
    } else {
        w = s.autoWidth ? std::max(1.0, s.autoW > 0.0 ? s.autoW : 240.0) : s.width;
    }
    if (s.hasMinW) w = std::max(w, s.minW);
    if (s.hasMaxW) w = std::min(w, s.maxW);
    w = std::max(1.0, std::min(w, std::max(1.0, vpW)));

    f64 h = 120.0;
    if (s.anchor == "stretch" || (s.autoHeight && s.hasY && s.hasB)) {
        h = std::max(1.0, vpH - yOff - (s.hasB ? s.bottom : 0.0));
    } else {
        h = s.autoHeight ? std::max(1.0, s.autoH > 0.0 ? s.autoH : 120.0) : s.height;
    }
    if (s.hasMinH) h = std::max(h, s.minH);
    if (s.hasMaxH) h = std::min(h, s.maxH);
    h = std::max(1.0, std::min(h, std::max(1.0, vpH)));

    f64 left = xOff;
    if (s.anchor.ends_with("-right")) {
        left = vpW - w - (s.hasR ? s.right : xOff);
    } else if (s.anchor == "center" || s.anchor.ends_with("-center")) {
        left = std::round((vpW - w) * 0.5) + xOff;
    }

    f64 top = yOff;
    if (s.anchor.starts_with("bottom-")) {
        top = vpH - h - (s.hasB ? s.bottom : yOff);
    } else if (s.anchor == "center" || s.anchor.starts_with("center-")) {
        top = std::round((vpH - h) * 0.5) + yOff;
    }

    left = std::max(0.0, std::min(left, std::max(0.0, vpW - w)));
    top  = std::max(0.0, std::min(top,  std::max(0.0, vpH - h)));
    return {std::round(left), std::round(top), std::round(w), std::round(h)};
}

void applySurfaceConfigFromJson(const SimpleJson& sj, NativeSurface& s) {
    if (const auto* v = sj.get("mode"); v && v->kind == SimpleJson::Kind::String) s.mode = v->sVal;
    if (const auto* v = sj.get("anchor"); v && v->kind == SimpleJson::Kind::String) s.anchor = v->sVal;
    if (const auto* v = sj.get("title"); v && v->kind == SimpleJson::Kind::String) s.title = v->sVal;
    if (const auto* v = sj.get("background"); v && v->kind == SimpleJson::Kind::String) s.background = v->sVal;
    if (const auto* v = sj.get("order"); v && v->kind == SimpleJson::Kind::Number) s.order = static_cast<u64>(std::max(0.0, v->nVal));
    if (const auto* v = sj.get("zIndex"); v && v->kind == SimpleJson::Kind::Number) s.zIndex = static_cast<i32>(std::llround(v->nVal));
    if (const auto* v = sj.get("visible"); v && v->kind == SimpleJson::Kind::Bool) s.visible = v->bVal;
    if (const auto* v = sj.get("resizable"); v && v->kind == SimpleJson::Kind::Bool) s.resizable = v->bVal;

    auto readOptNum = [&](const char* key, bool& has, f64& dst) {
        if (const auto* v = sj.get(key)) {
            if (v->kind == SimpleJson::Kind::Number) { has = true; dst = v->nVal; }
            else if (v->kind == SimpleJson::Kind::Null) { has = false; dst = 0.0; }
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

    if (const auto* v = sj.get("width")) {
        if (v->kind == SimpleJson::Kind::Number && v->nVal >= 1.0) { s.autoWidth = false; s.width = v->nVal; }
        else { s.autoWidth = true; }
    }
    if (const auto* v = sj.get("height")) {
        if (v->kind == SimpleJson::Kind::Number && v->nVal >= 1.0) { s.autoHeight = false; s.height = v->nVal; }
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
            if (st->controller) {
                st->controller->Close();
                st->controller.Reset();
                st->webview.Reset();
                st->env.Reset();
            }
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

    auto pushHostMetricsToWeb = [this, &readMetricsSnapshot]() {
        if (!shellReady_.load(std::memory_order_acquire)) return;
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
            enqueueToWeb("{\"type\":\"surfaceClosed\",\"id\":" + jsonEsc(closedId) + "}");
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
        auto* handler = new WebResourceHandler([this, &st](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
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
        wv->add_WebResourceRequested(handler, &tok);
        handler->Release();
    };

    auto attachNewWindowHandler = std::make_shared<std::function<void(ICoreWebView2*)>>();
    *attachNewWindowHandler = [this, hInst, &st, &readMetricsSnapshot, &applyDarkChrome, attachNewWindowHandler, attachAssetsHandler](ICoreWebView2* wv) {
        if (!wv) return;
        EventRegistrationToken nwTok{};
        auto* nwHandler = new NewWindowRequestedHandler(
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
                auto* childCtrlHandler = new ControllerCompletedHandler(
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
                st.env->CreateCoreWebView2Controller(childHwnd, childCtrlHandler);
                childCtrlHandler->Release();
                return S_OK;
            });
        wv->add_NewWindowRequested(nwHandler, &nwTok);
        nwHandler->Release();
    };

    auto* envHandler = new EnvCompletedHandler([this, hwnd, shellDir, &st, &readMetricsSnapshot, &pushHostMetricsToWeb, attachNewWindowHandler, attachAssetsHandler](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(hr) || !env) {
            std::lock_guard<std::mutex> lk(stateMutex_);
            char buf[96];
            std::snprintf(buf, sizeof(buf), "WebView2 environment init failed (0x%08lX)", static_cast<unsigned long>(hr));
            lastError_ = buf;
            initFailed_.store(true, std::memory_order_release);
            return S_OK;
        }
        st.env = env;
        auto* ctrlHandler = new ControllerCompletedHandler([this, hwnd, shellDir, &st, &readMetricsSnapshot, &pushHostMetricsToWeb, attachNewWindowHandler, attachAssetsHandler](HRESULT chr, ICoreWebView2Controller* ctrl) -> HRESULT {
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
                    st.webview->add_WebResourceRequested(resHandler, &resTok);
                    resHandler->Release();
                }

                if (*attachNewWindowHandler) (*attachNewWindowHandler)(st.webview.Get());
                attachAssetsHandler(st.webview.Get());

                EventRegistrationToken msgTok{};
                auto* msgHandler = new WebMessageHandler([this, hwnd, &st, &readMetricsSnapshot, &pushHostMetricsToWeb](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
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
                        pushHostMetricsToWeb();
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
                        if (const auto* dn = j.get("defaultNavigation"); dn && dn->kind == SimpleJson::Kind::Bool) {
                            defaultNavigation_.store(dn->bVal, std::memory_order_release);
                        }
                        if (const auto* sj = j.get("status")) {
                            std::lock_guard<std::mutex> lk(stateMutex_);
                            cachedStatusJson_ = sj->rawSlice;
                        }
                        return S_OK;
                    }
                    if (type == "surfaceSync") {
                        const auto* sj = j.get("surface");
                        if (!sj || sj->kind != SimpleJson::Kind::Object) return S_OK;
                        const auto* idJ = sj->get("id");
                        if (!idJ || idJ->kind != SimpleJson::Kind::String || idJ->sVal.empty()) return S_OK;
                        auto& up = st.surfaces[idJ->sVal];
                        if (!up) {
                            up = std::make_unique<NativeSurface>();
                            up->id = idJ->sVal;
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
                        const auto* idJ = j.get("id");
                        const auto* wJ  = j.get("width");
                        const auto* hJ  = j.get("height");
                        if (idJ && idJ->kind == SimpleJson::Kind::String &&
                            wJ && wJ->kind == SimpleJson::Kind::Number &&
                            hJ && hJ->kind == SimpleJson::Kind::Number) {
                            auto it = st.surfaces.find(idJ->sVal);
                            if (it != st.surfaces.end() && it->second) {
                                it->second->autoW = std::max(1.0, wJ->nVal);
                                it->second->autoH = std::max(1.0, hJ->nVal);
                                if (it->second->mode == "overlay" && st.repositionOverlays) {
                                    st.repositionOverlays();
                                }
                            }
                        }
                        return S_OK;
                    }
                    if (type == "surfaceDestroy") {
                        const auto* idJ = j.get("id");
                        if (idJ && idJ->kind == SimpleJson::Kind::String) {
                            auto it = st.surfaces.find(idJ->sVal);
                            if (it != st.surfaces.end()) {
                                if (it->second) destroyNativeSurfaceHandles(*it->second);
                                st.surfaces.erase(it);
                            }
                        }
                        return S_OK;
                    }
                    if (type == "surfaceFocus") {
                        const auto* idJ = j.get("id");
                        if (idJ && idJ->kind == SimpleJson::Kind::String && st.ownerHwnd != nullptr) {
                            auto it = st.surfaces.find(idJ->sVal);
                            if (it != st.surfaces.end() && it->second && it->second->hwnd) {
                                ShowWindow(it->second->hwnd, SW_SHOW);
                                SetForegroundWindow(it->second->hwnd);
                            }
                        }
                        return S_OK;
                    }
                    if (type == "defaultWindowCmd") {
                        const auto* aJ = j.get("action");
                        if (aJ && aJ->kind == SimpleJson::Kind::String) {
                            if (aJ->sVal == "open" || aJ->sVal == "focus") {
                                if (st.ownerHwnd != nullptr) {
                                    ShowWindow(hwnd, SW_SHOW);
                                    SetForegroundWindow(hwnd);
                                }
                                windowVisible_.store(true, std::memory_order_release);
                                pushHostMetricsToWeb();
                            } else if (aJ->sVal == "close") {
                                ShowWindow(hwnd, SW_HIDE);
                                windowVisible_.store(false, std::memory_order_release);
                                pushHostMetricsToWeb();
                            }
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
                    if (type == "aiCall" || type == "aiBatch" || type == "listTools" || type == "declWidget" || type == "fullscreenReq") {
                        PendingAiRequest req{};
                        req.kind = type;
                        if (const auto* idJ = j.get("id"); idJ && idJ->kind == SimpleJson::Kind::String) req.id = idJ->sVal;
                        if (const auto* tJ = j.get("tool"); tJ && tJ->kind == SimpleJson::Kind::String) req.tool = tJ->sVal;
                        req.payloadJson = raw;
                        {
                            std::lock_guard<std::mutex> lk(fromWebMutex_);
                            incomingAi_.push_back(std::move(req));
                            if (incomingAi_.size() == 1) {
                                if (HWND owner = ownerHwnd_.load(std::memory_order_acquire))
                                    PostMessageW(owner, WM_NULL, 0, 0);
                            }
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

    for (auto& [sid, sp] : st.surfaces) {
        (void)sid;
        if (sp) destroyNativeSurfaceHandles(*sp);
    }
    st.surfaces.clear();
    if (st.controller) {
        st.controller->Close();
        st.controller.Reset();
    }
    st.webview.Reset();
    st.env.Reset();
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

    const u32 lim = scene.count();
    for (u32 i = 0; i < lim; ++i) {
        if (i > 0u) oss << ",";
        const u32 pSlot = scene.parentSlots()[i];
        const std::string parentHex = (pSlot != kInvalidU32 && pSlot < scene.count()) ? scene.guids()[pSlot].toHex() : "";
        oss << "{\"hash\":" << jsonEsc(scene.guids()[i].toHex())
            << ",\"name\":" << jsonEsc(scene.names()[i])
            << ",\"type\":" << jsonEsc(editor::canonicalObjectType(scene, scene.entityIds()[i]))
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
        auto jsonNum = [](f64 v) -> f64 { return std::isfinite(v) ? v : 0.0; };
        for (size_t wi = 0; wi < p.widgets.size(); ++wi) {
            if (wi > 0u) oss << ",";
            const auto& w = p.widgets[wi];
            oss << "{\"id\":" << jsonEsc(w.id)
                << ",\"kind\":" << jsonEsc(w.kind)
                << ",\"label\":" << jsonEsc(w.label)
                << ",\"min\":" << jsonNum(w.minVal)
                << ",\"max\":" << jsonNum(w.maxVal)
                << ",\"step\":" << jsonNum(w.step)
                << ",\"value\":" << jsonNum(w.value)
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

void SceneControlHost::notifySceneEvent(const SceneStore& scene,
                                        const std::string& type,
                                        const std::string& reason,
                                        const std::string& historyAction,
                                        const std::vector<std::string>& changedHashes) {
    if (!isCompiledWithWebView2() || !shellReady_.load(std::memory_order_acquire)) return;

    static std::atomic<u64> sEventRev{0ull};
    const u64 rev = sEventRev.fetch_add(1ull, std::memory_order_relaxed) + 1ull;

    std::unordered_set<std::string> filterSet(changedHashes.begin(), changedHashes.end());
    const bool useFilter = !filterSet.empty();

    std::ostringstream oss;
    oss << "{\"type\":\"sceneEvent\",\"event\":{\"type\":" << jsonEsc(type)
        << ",\"reason\":" << jsonEsc(reason.empty() ? type : reason)
        << ",\"revision\":" << rev
        << ",\"frame\":" << scene.animation().timeline().currentFrame
        << ",\"playing\":" << (scene.animation().timeline().playing ? "true" : "false")
        << ",\"history\":" << (historyAction.empty() ? "null" : jsonEsc(historyAction))
        << ",\"objects\":[";

    std::vector<u32> includedSlots;
    const u32 n = scene.count();
    includedSlots.reserve(useFilter ? filterSet.size() : n);
    bool firstObj = true;
    for (u32 i = 0; i < n; ++i) {
        const std::string hex = scene.guids()[i].toHex();
        if (useFilter && !filterSet.count(hex)) continue;
        if (!firstObj) oss << ",";
        firstObj = false;
        oss << jsonEsc(hex);
        includedSlots.push_back(i);
    }

    oss.precision(std::numeric_limits<f64>::max_digits10);
    auto emitMat12Mm = [&](const Mat4d& m) {
        oss << "[" << m.m[0] << "," << m.m[1] << "," << m.m[2] << ","
            << m.m[4] << "," << m.m[5] << "," << m.m[6] << ","
            << m.m[8] << "," << m.m[9] << "," << m.m[10] << ","
            << m.m[12] << "," << m.m[13] << "," << m.m[14] << "]";
    };
    auto emitMat16Mm = [&](const Mat4d& m) {
        oss << "[" << m.m[0] << "," << m.m[1] << "," << m.m[2] << ",0,"
            << m.m[4] << "," << m.m[5] << "," << m.m[6] << ",0,"
            << m.m[8] << "," << m.m[9] << "," << m.m[10] << ",0,"
            << m.m[12] << "," << m.m[13] << "," << m.m[14] << ",1]";
    };

    oss << "],\"poses\":{";
    for (size_t k = 0; k < includedSlots.size(); ++k) {
        if (k > 0u) oss << ",";
        const u32 i = includedSlots[k];
        const Mat4d world = scene.liveWorldFrame(i).millimetres();
        const Vec3d wp = world.translationVec();
        oss << jsonEsc(scene.guids()[i].toHex()) << ":{\"pos\":["
            << wp.x << "," << wp.y << "," << wp.z << "],\"matrix\":";
        emitMat12Mm(scene.localFrames()[i].millimetres());
        oss << ",\"pivot\":";
        emitMat12Mm(scene.pivotFrames()[i].millimetres());
        oss << ",\"worldMatrix\":";
        emitMat16Mm(world);
        oss << "}";
    }
    oss << "},\"fields\":[]}}";
    enqueueToWeb(oss.str());
}

bool SceneControlHost::runBeforeSave(editor::CommandBus& bus,
                                     SceneStore& scene,
                                     const std::string& format,
                                     u32 timeoutMs,
                                     const std::function<void(const std::string& toolName)>& onToolExecuted) {
    if (!isCompiledWithWebView2() || !isStarted() || !shellReady_.load(std::memory_order_acquire)) return true;
    std::ostringstream args;
    args << "{\"format\":" << jsonEsc(format.empty() ? "hash" : format)
         << ",\"frame\":" << scene.animation().timeline().currentFrame
         << ",\"playing\":" << (scene.animation().timeline().playing ? "true" : "false") << "}";
    std::string outJson;
    return callRuntimeCommand("beforeSave", args.str(), bus, scene, outJson, timeoutMs, onToolExecuted);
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
    for (const auto& req : work) {
        if (req.kind == "fullscreenReq") {
            bool fsState = false;
            std::optional<bool> desired;
            SimpleJson j{};
            if (parseSimpleJson(req.payloadJson, j)) {
                const auto* hv = j.get("hasValue");
                const auto* en = j.get("enabled");
                if (hv && hv->kind == SimpleJson::Kind::Bool && hv->bVal && en && en->kind == SimpleJson::Kind::Bool) {
                    desired = en->bVal;
                }
            }
            std::function<bool(std::optional<bool>)> fn;
            {
                std::lock_guard<std::mutex> lk(metricsMutex_);
                fn = fullscreenHandler_;
                fsState = viewportMetrics_.fullscreen;
            }
            if (fn) fsState = fn(desired);
            enqueueToWeb("{\"type\":\"fullscreenResult\",\"id\":" + jsonEsc(req.id) +
                         ",\"fullscreen\":" + (fsState ? "true" : "false") + "}");
            continue;
        }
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
                const bool atomic = (j.get("atomic") && j.get("atomic")->kind == SimpleJson::Kind::Bool && j.get("atomic")->bVal);
                bridgeReq = "{\"op\":\"batch\",\"calls\":" + callsRaw +
                            ",\"stopOnError\":" + (stopOnErr ? "true" : "false") +
                            ",\"atomic\":" + (atomic ? "true" : "false") + "}";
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
        if (req.kind == "aiBatch" || (req.kind == "aiCall" && !editor::isReadOnlyToolName(req.tool)))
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
