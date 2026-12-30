#include "frame_wasm_abi.hpp"

#include "core/frame_value.hpp"
#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/frame_ai_internal.hpp"
#include "editor/plugin_host.hpp"
#include "scene/scene_store.hpp"

#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace frame::editor {

// Null-safe WASM HostFileRuntime: preserves -sFILESYSTEM=0 purity while letting all 13
// FRAME_EDITOR_SOURCES translation units compile and execute natively in WebAssembly.
namespace {

class WasmHostFileRuntime final : public HostFileRuntime {
public:
    void clear() override {}
    std::string rootScenePathUtf8() const override { return {}; }
    std::string rootBaseDirUtf8() const override { return {}; }
    void setRootScenePathUtf8(std::string_view) override {}
    void noteRootDocumentEvent(std::string_view, const char*, const SceneStore&) override {}
    bool makeInstancesEditable(SceneStore&, std::vector<CanonicalMesh>&, std::span<const EntityId>, std::string& outErr) override {
        outErr = "Host file runtime unavailable in WASM";
        return false;
    }
    void syncExternalInstances(SceneStore&, std::vector<CanonicalMesh>&, std::string_view) override {}
    HostFileRefreshResult refreshLinkedParts(SceneStore&, std::vector<CanonicalMesh>*, bool) override { return {}; }
    hash::FrameValue projectChanges(const SceneStore&, size_t, size_t, std::optional<u64>) override {
        return reply::record({{"path", nullptr}, {"dirty", false}, {"externalDirty", false}, {"cursor", static_cast<u64>(0)}, {"changes", reply::array()}});
    }
    hash::FrameValue waitForProjectChange(const SceneStore&, u64 afterCursor, u64) override {
        return reply::record({{"changed", false}, {"timedOut", true}, {"cursor", afterCursor}});
    }
    void pollProjectChanges(const SceneStore&) override {}
    bool isLocalDirty(const SceneStore&) const override { return false; }
    bool isRootExternalDirty() const override { return false; }
    std::string rootBaseSignature() const override { return {}; }
    std::string rootDiskSignature() const override { return {}; }
    u64 latestWatchCursor() const override { return 0u; }
    void clearModifiedPartsAfterSync(const SceneStore&) override {}
    void refreshLocalSavedRev(const SceneStore&) override {}
    bool readFileBytes(std::string_view, std::vector<u8>&, std::string& outErr) override {
        outErr = "Host filesystem read unavailable in WASM";
        return false;
    }
    bool writeFileBytes(std::string_view, std::span<const u8>, bool, std::string& outErr) override {
        outErr = "Host filesystem write unavailable in WASM";
        return false;
    }
    bool fileExists(std::string_view) const override { return false; }
    bool loadHashFile(std::string_view, SceneStore&, std::vector<CanonicalMesh>&, bool, hash::HashImportResult&, std::string& outErr) override {
        outErr = "Host filesystem load unavailable in WASM";
        return false;
    }
    bool loadExtraFile(std::string_view, SceneStore&, std::vector<CanonicalMesh>&, bool, std::span<const u8>, std::string& outErr) override {
        outErr = "Host filesystem import unavailable in WASM";
        return false;
    }
    bool exportHtmlPlayer(const SceneStore&, std::span<const CanonicalMesh>, std::vector<u8>&, const std::string&, const ViewportCamera*, std::string& outErr) override {
        outErr = "Desktop HTML player packaging unavailable in WASM";
        return false;
    }
    bool exportExePlayer(const SceneStore&, std::span<const CanonicalMesh>, std::vector<u8>&, const std::string&, const ViewportCamera*, std::string& outErr) override {
        outErr = "Desktop EXE player packaging unavailable in WASM";
        return false;
    }
    bool loadStockAsset(const StockAssetParams&, SceneStore&, hash::LoadedStockAsset&, std::string& outErr, f64) override {
        outErr = "Desktop stock asset filesystem loader unavailable in WASM";
        return false;
    }
};

} // namespace

std::shared_ptr<HostFileRuntime> createDefaultHostFileRuntime(
    SceneStore&,
    std::vector<CanonicalMesh>*,
    HostViewportAccessor&) {
    return std::make_shared<WasmHostFileRuntime>();
}

} // namespace frame::editor

namespace {

using namespace frame;
using frame::wasm_abi::readableRange;
using frame::wasm_abi::setLastError;
using frame::wasm_abi::storeBytesResult;

struct WasmDocumentSession {
    SceneStore                                      scene;
    editor::CommandBus                              bus;
    editor::PluginHost                              plugins;
    std::shared_ptr<editor::ai_detail::FrameAiSessionState> state;

    WasmDocumentSession() : state(std::make_shared<editor::ai_detail::FrameAiSessionState>()) {
        // Single GPUDevice contract: canonicalMeshesMut_ remains nullptr (no CPU polygon mirror).
        editor::HostViewportAccessor viewport{};
        state->fileRuntime = editor::createDefaultHostFileRuntime(scene, nullptr, viewport);
        state->viewport    = std::move(viewport);
        state->plugins     = &plugins;
        // Stage U12a: register the live migrated portable command families (39 commands:
        // app.describe, api.batch, scene.catalogue, docs.*, plugins.{list,describe},
        // collab.*, authorData.*, fields.*, programs.*) while -Wl,--gc-sections keeps
        // unmigrated desktop CAD/export handlers out of the shipped WASM binary.
        editor::ai_detail::registerCoreAppAndCatalogue(bus, scene);
        editor::ai_detail::registerCoreDocumentation(bus, scene);
        editor::ai_detail::registerCorePluginsReadOnly(bus, state);
        editor::ai_detail::registerCollaborationAndData(bus, scene, nullptr, state);
    }

    void reset() {
        scene.clear();
        state->collabPayloads.clear();
    }
};

constexpr u32 kMaxDocumentSessions = 64u;
std::unordered_map<u32, std::unique_ptr<WasmDocumentSession>> gDocSessions;
u32 gNextDocSessionId = 1u;

void appendU32(std::vector<u8>& out, u32 v) {
    const size_t at = out.size();
    out.resize(at + 4u);
    std::memcpy(out.data() + at, &v, 4u);
}

void appendStr(std::vector<u8>& out, std::string_view s) {
    appendU32(out, static_cast<u32>(s.size()));
    if (!s.empty()) {
        const size_t at = out.size();
        out.resize(at + s.size());
        std::memcpy(out.data() + at, s.data(), s.size());
    }
}

void appendBytes(std::vector<u8>& out, std::span<const u8> b) {
    appendU32(out, static_cast<u32>(b.size()));
    if (!b.empty()) {
        const size_t at = out.size();
        out.resize(at + b.size());
        std::memcpy(out.data() + at, b.data(), b.size());
    }
}

// JS FrameValue encodes small safe integers as wire Kind::Int, whereas the
// JSON boundary always produces Kind::Double. Normalize lossless Int leaves
// once at ingress so every CommandBus handler sees one uniform numeric kind.
void normalizeJsNumericArgs(hash::FrameValue& v) {
    if (v.kind == hash::FrameValue::Kind::Int &&
        v.intVal >= -9007199254740992ll && v.intVal <= 9007199254740992ll) {
        v.dblVal = static_cast<f64>(v.intVal);
        v.kind = hash::FrameValue::Kind::Double;
        return;
    }
    if (v.kind == hash::FrameValue::Kind::Array) {
        for (auto& el : v.arrayVal) normalizeJsNumericArgs(el);
    } else if (v.kind == hash::FrameValue::Kind::Object) {
        for (auto& [_, el] : v.objectVal) normalizeJsNumericArgs(el);
    }
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_create_v1() {
    if (gDocSessions.size() >= kMaxDocumentSessions) {
        setLastError("frame_wasm_doc_session_create_v1: session limit reached");
        return 0u;
    }
    const u32 id = gNextDocSessionId++;
    if (id == 0u) return 0u;
    gDocSessions.emplace(id, std::make_unique<WasmDocumentSession>());
    return id;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_destroy_v1(uint32_t handle) {
    return gDocSessions.erase(handle) > 0u ? 1u : 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_reset_v1(uint32_t handle) {
    auto it = gDocSessions.find(handle);
    if (it == gDocSessions.end()) {
        setLastError("frame_wasm_doc_session_reset_v1: invalid session handle");
        return 0u;
    }
    it->second->reset();
    return 1u;
}

// Zero-JSON typed binary FrameValue command dispatch directly into the live portable
// SceneStore + CommandBus + FrameAiSessionState inside WASM.
// Output packet: "FDS1" (4) + u8 ok + str errorCode + str message + u8 hasData + bytes FrameValue.
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_dispatch_v1(
    uint32_t handle,
    uint32_t cmdPtr, uint32_t cmdLen,
    uint32_t argsFvPtr, uint32_t argsFvLen) {
    auto it = gDocSessions.find(handle);
    if (it == gDocSessions.end()) {
        setLastError("frame_wasm_doc_session_dispatch_v1: invalid session handle");
        return 0u;
    }
    const auto* cmdChars = reinterpret_cast<const char*>(static_cast<uintptr_t>(cmdPtr));
    if (cmdLen == 0u || cmdLen > 256u || !readableRange(cmdChars, cmdLen, 1u)) {
        setLastError("frame_wasm_doc_session_dispatch_v1: invalid command name");
        return 0u;
    }
    std::string cmdName(cmdChars, cmdLen);
    hash::FrameValue argsVal = hash::FrameValue::makeObject();
    if (argsFvLen > 0u) {
        const auto* fvBytes = reinterpret_cast<const u8*>(static_cast<uintptr_t>(argsFvPtr));
        if (!readableRange(fvBytes, argsFvLen, 1u)) {
            setLastError("frame_wasm_doc_session_dispatch_v1: unreadable FrameValue args");
            return 0u;
        }
        if (!hash::decodeFrameValue(std::span<const u8>(fvBytes, argsFvLen), argsVal)) {
            setLastError("frame_wasm_doc_session_dispatch_v1: corrupt FrameValue args");
            return 0u;
        }
        normalizeJsNumericArgs(argsVal);
    }

    auto& doc = *it->second;
    std::shared_ptr<editor::reply::Data> capture;
    editor::LocalCallStatus local{};
    local.capture = &capture;
    (void)editor::ai_detail::executeCommand(cmdName, &argsVal, doc.bus, doc.scene, &local);

    std::vector<u8> out;
    out.reserve(128u);
    out.push_back('F');
    out.push_back('D');
    out.push_back('S');
    out.push_back('1');
    out.push_back(local.ok ? 1u : 0u);
    appendStr(out, local.ok ? std::string_view{} : std::string_view(local.errorCode ? local.errorCode : "COMMAND_FAILED"));
    appendStr(out, local.errorMessage);
    if (capture) {
        std::vector<u8> fvOut;
        hash::encodeFrameValue(capture->take(), fvOut);
        out.push_back(1u);
        appendBytes(out, fvOut);
    } else {
        out.push_back(0u);
        appendU32(out, 0u);
    }
    return storeBytesResult(std::move(out));
}
