#include "frame_wasm_abi.hpp"

#include "core/frame_value.hpp"
#include "editor/author_contract.hpp"
#include "editor/collab_contract.hpp"
#include "editor/command_bus.hpp"
#include "editor/command_service.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/frame_ai_internal.hpp"
#include "editor/history_edit.hpp"
#include "editor/host_effects.hpp"
#include "editor/plugin_host.hpp"
#include "scene/scene_store.hpp"

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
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
    std::vector<u64>                                pendingEvictions;
    SceneStore                                      scene;
    SceneClipboard                                  clipboard;
    editor::CommandBus                              bus;
    editor::PluginHost                              plugins;
    editor::ai_detail::HostEffectContext            effectCtx;
    editor::ai_detail::BatchSession                 batchSession;
    std::shared_ptr<editor::ai_detail::FrameAiSessionState> state;
    std::vector<std::pair<Guid128, Guid128>>        lastOwnersSnapshot;
    u32                                             lastOwnersEntityCount = 0u;
    bool                                            hasOwnersSnapshot = false;
    bool                                            hasSyncedStamp = false;

    struct ActiveExec {
        bool                                active      = false;
        u32                                 execId      = 0u;
        u32                                 rounds      = 0u;
        u32                                 heldTicket  = 0u;
        std::string                         cmdName;
        hash::FrameValue                    argsVal     = hash::FrameValue::makeObject();
        editor::ai_detail::SessionRevisions beforeRevs{};
    };
    ActiveExec                                      exec{};
    u32                                             nextExecId = 1u;
    editor::ai_detail::SessionRevisions             batchBeforeRevs{};

    ~WasmDocumentSession() {
        abortActiveExec();
        batchSession.abort();
        scene.setHostLeaseCallbacks({});
    }

    WasmDocumentSession() : state(std::make_shared<editor::ai_detail::FrameAiSessionState>()) {
        // Single GPUDevice contract: canonicalMeshesMut_ remains nullptr (no CPU polygon mirror).
        editor::HostViewportAccessor viewport{};
        state->hostAppName    = "Frame Web";
        state->hostEngineName = "WebGPU WGSL C++23";
        state->effects        = &effectCtx;
        state->fileRuntime    = editor::createDefaultHostFileRuntime(scene, nullptr, viewport);
        state->plugins        = &plugins;
        scene.setDeltaTracking(true);
        scene.setHostLeaseCallbacks({
            {},
            [this](u64 leaseId, HostLeaseKind) { pendingEvictions.push_back(leaseId); },
            {}
        });
        // U14b Wave 0/1: register the complete canonical 153-command C++23 CommandBus suite
        // on one live portable SceneStore (canonicalMeshesMut_ == nullptr).
        editor::registerCoreSceneCommands(bus, scene, &clipboard, nullptr, &plugins, std::move(viewport), state);
        // Host collaboration wrapper owns async command lifecycle observation via CollabObserveCommand (op=7),
        // preventing duplicate events across resumable Round-1/Round-2 HostEffect dispatch.
        bus.observeApiCommand = {};
    }

    editor::ai_detail::SessionRevisions captureRevisions() const {
        editor::ai_detail::SessionRevisions r{};
        r[0]  = scene.documentGeneration();
        r[1]  = scene.structureRevision();
        r[2]  = scene.transformRevision();
        r[3]  = scene.visibilityRevision();
        r[4]  = scene.selectionRevision() ^ (state->componentSelectionRevision << 32u);
        r[5]  = scene.materialRevision() ^ (scene.meshPaletteRevision() << 32u);
        r[6]  = scene.lightRevision();
        r[7]  = scene.cadGeneratorRevision();
        r[8]  = scene.animation().revision() ^ (state->timelineRevision << 32u);
        r[9]  = scene.documentation().revision();
        r[10] = scene.authorData().globalCasGeneration();
        r[11] = scene.fields().revision();
        r[12] = scene.programs().revision();
        r[13] = scene.undoMark().seq ^ (scene.historyReplayRevision() << 32u);
        r[14] = state->viewRevision;
        r[15] = scene.hostMeshMetaRevision();
        return r;
    }

    void abortActiveExec() {
        if (!exec.active) return;
        if (exec.heldTicket != 0u) {
            bus.service.close(exec.heldTicket);
            exec.heldTicket = 0u;
        }
        effectCtx.clearAll();
        exec.active = false;
        exec.execId = 0u;
        exec.rounds = 0u;
        exec.cmdName.clear();
        exec.argsVal = hash::FrameValue::makeObject();
    }

    void reset() {
        abortActiveExec();
        batchSession.abort();
        clipboard.clear();
        scene.clear();
        state->collabPayloads.clear();
        state->hostAmbiguousGuids.clear();
        state->hostExtraAuthorAllocated.clear();
        state->hostDocStampOverride.reset();
        state->hostNowMsOverride.reset();
        state->hostImportReport.reset();
        state->hasHostImportReport = false;
        state->clearExportHandles();
        state->componentSelectionRevision = 1u;
        state->viewRevision               = 1u;
        state->timelineRevision           = 1u;
        lastOwnersSnapshot.clear();
        lastOwnersEntityCount = 0u;
        hasOwnersSnapshot = false;
        hasSyncedStamp = false;
        state->collabDocId = scene.allocateFreshGuid().toHex();
        state->collabDocEpoch = state->collabDocId;
        state->collabStore.reset(scene.allocateFreshGuid().toHex(),
            editor::collab::DocumentStamp{state->collabDocId, state->collabDocEpoch, 0u, true});
    }

    editor::collab::DocumentStamp effectiveDocStamp() const {
        if (state->hostDocStampOverride.has_value()) {
            const auto& s = *state->hostDocStampOverride;
            state->collabDocId = s.id;
            state->collabDocEpoch = s.epoch;
            state->fieldCasGeneration = s.revision;
            return s;
        }
        return editor::collab::DocumentStamp{state->collabDocId, state->collabDocEpoch, state->fieldCasGeneration, true};
    }

    i64 effectiveNowMs() const {
        if (state->hostNowMsOverride.has_value()) return *state->hostNowMsOverride;
        return 0;
    }

    void pruneEvicted(const std::vector<editor::collab::RetainedKey>& evicted) {
        for (const auto& k : evicted) {
            state->collabPayloads.erase(editor::ai_detail::collabPayloadKey(k.sessionId, k.requestId));
        }
    }
};

constexpr u32 kMaxDocumentSessions = 1024u;
std::unordered_map<u32, std::unique_ptr<WasmDocumentSession>> gDocSessions;
u32 gNextDocSessionId = 1u;
u32 gDefaultDocSessionId = 0u;

WasmDocumentSession* defaultWasmDocumentSession() {
    if (gDefaultDocSessionId != 0u) {
        if (auto it = gDocSessions.find(gDefaultDocSessionId); it != gDocSessions.end()) return it->second.get();
        gDefaultDocSessionId = 0u;
    }
    if (gDocSessions.size() >= kMaxDocumentSessions) return nullptr;
    const u32 id = gNextDocSessionId++;
    if (id == 0u) return nullptr;
    auto [it, _] = gDocSessions.emplace(id, std::make_unique<WasmDocumentSession>());
    gDefaultDocSessionId = id;
    return it->second.get();
}

void appendU16(std::vector<u8>& out, u16 v) {
    const size_t at = out.size();
    out.resize(at + 2u);
    std::memcpy(out.data() + at, &v, 2u);
}

void appendU32(std::vector<u8>& out, u32 v) {
    const size_t at = out.size();
    out.resize(at + 4u);
    std::memcpy(out.data() + at, &v, 4u);
}

void appendU64(std::vector<u8>& out, u64 v) {
    const size_t at = out.size();
    out.resize(at + 8u);
    std::memcpy(out.data() + at, &v, 8u);
}

void appendF64(std::vector<u8>& out, f64 v) {
    const size_t at = out.size();
    out.resize(at + 8u);
    std::memcpy(out.data() + at, &v, 8u);
}

void appendI32(std::vector<u8>& out, i32 v) {
    const size_t at = out.size();
    out.resize(at + 4u);
    std::memcpy(out.data() + at, &v, 4u);
}

void appendRaw(std::vector<u8>& out, const void* src, size_t n) {
    if (!n) return;
    const size_t at = out.size();
    out.resize(at + n);
    std::memcpy(out.data() + at, src, n);
}

void appendPadAlign(std::vector<u8>& out, size_t align) {
    while (out.size() % align) out.push_back(0u);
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

// Numeric normalization lives in portable core/frame_value.cpp (hash::normalizeNumericKindsToDouble).
} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_default_v1() {
    auto* doc = defaultWasmDocumentSession();
    return doc ? gDefaultDocSessionId : 0u;
}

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
    if (handle == gDefaultDocSessionId) gDefaultDocSessionId = 0u;
    return gDocSessions.erase(handle) > 0u ? 1u : 0u;
}

// Single shared CommandService per live WasmDocumentSession (no split-brain tickets
// between direct commands, gestures, edit.history and api.batch).
FRAME_WASM_EXPORT uint32_t frame_wasm_command_open_v1(uint32_t op, uint32_t count, uint32_t flags) {
    if (flags & ~15u) return 0u;
    auto* doc = defaultWasmDocumentSession();
    return doc ? doc->bus.service.open(static_cast<editor::Operation>(op), count,
                                       flags & 1u, flags & 2u, flags & 4u, flags & 8u) : 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_command_step_v1(uint32_t ticket, uint32_t success) {
    if (success > 1u) return 0u;
    auto* doc = defaultWasmDocumentSession();
    return doc ? static_cast<uint32_t>(doc->bus.service.step(ticket, success != 0u)) : 0u;
}

FRAME_WASM_EXPORT uint64_t frame_wasm_command_close_v2(uint32_t ticket, uint32_t restored) {
    auto* doc = defaultWasmDocumentSession();
    if (!doc || !doc->bus.service.owns(ticket)) return 0u;
    const auto receipt = doc->bus.service.receipt(ticket, restored == 1u);
    doc->bus.service.close(ticket);
    return (static_cast<uint64_t>(receipt.failedIndex + 1) << 32) | receipt.completed;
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
        hash::normalizeNumericKindsToDouble(argsVal);
    }

    auto& doc = *it->second;
    // Synchronous single-shot dispatch_v1 cannot suspend for HostEffects; keep effects unbound during dispatch_v1.
    struct ScopedDisableEffects {
        editor::ai_detail::HostEffectContext*& slot;
        editor::ai_detail::HostEffectContext*  prev;
        explicit ScopedDisableEffects(editor::ai_detail::HostEffectContext*& s) : slot(s), prev(s) { slot = nullptr; }
        ~ScopedDisableEffects() { slot = prev; }
    } noEffects{doc.state->effects};
    std::shared_ptr<editor::reply::Data> capture;
    editor::LocalCallStatus local{};
    local.capture = &capture;
    local.ticket  = doc.bus.service.activeTicket();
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

namespace {

struct HostByteReader {
    const u8* ptr = nullptr;
    size_t    len = 0u;
    size_t    pos = 0u;

    bool rem(size_t n) const noexcept { return n <= (len - pos); }
    bool u8v(u8& out) noexcept {
        if (!rem(1u)) return false;
        out = ptr[pos++];
        return true;
    }
    bool u32v(u32& out) noexcept {
        if (!rem(4u)) return false;
        std::memcpy(&out, ptr + pos, 4u);
        pos += 4u;
        return true;
    }
    bool i32v(i32& out) noexcept {
        if (!rem(4u)) return false;
        std::memcpy(&out, ptr + pos, 4u);
        pos += 4u;
        return true;
    }
    bool u64v(u64& out) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&out, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool f64v(f64& out) noexcept {
        if (!rem(8u)) return false;
        std::memcpy(&out, ptr + pos, 8u);
        pos += 8u;
        return true;
    }
    bool safeI64(i64& out) noexcept {
        f64 v = 0.0;
        if (!f64v(v)) return false;
        if (!std::isfinite(v) || std::trunc(v) != v || v < -9007199254740991.0 || v > 9007199254740991.0) {
            return false;
        }
        out = static_cast<i64>(v);
        return true;
    }
    bool str(std::string& out, size_t maxBytes = 16u * 1024u * 1024u) {
        u32 n = 0u;
        if (!u32v(n) || n > maxBytes || !rem(n)) return false;
        out.assign(reinterpret_cast<const char*>(ptr + pos), n);
        pos += n;
        return true;
    }
    bool bytes(std::span<const u8>& out, size_t maxBytes = 32u * 1024u * 1024u) noexcept {
        u32 n = 0u;
        if (!u32v(n) || n > maxBytes || !rem(n)) return false;
        out = std::span<const u8>(ptr + pos, n);
        pos += n;
        return true;
    }
};

std::vector<u8> makeHostHeader(bool ok, std::string_view errCode = {}, std::string_view errMsg = {}) {
    std::vector<u8> out;
    out.reserve(64u + errCode.size() + errMsg.size());
    out.push_back('F');
    out.push_back('D');
    out.push_back('H');
    out.push_back('1');
    out.push_back(ok ? 1u : 0u);
    appendStr(out, ok ? std::string_view{} : errCode);
    appendStr(out, ok ? std::string_view{} : errMsg);
    return out;
}

} // namespace

// Multiplexed host-synchronization and async-collab bridge for WasmDocumentSession.
// Ops:
//   0 = SyncStamp            (id, epoch, revision, ready, nowMs)
//   1 = SyncOwners           (count, [hash, parentHash]*)
//   2 = SyncDocLoad          (FrameValue string text -> FrameValue {version, revision, text})
//   3 = SyncAuthorScope      (FrameValue {present, absent, ambiguous, envelopes, allocations})
//   4 = CollabBeginRun       (sid, reqId, name, keyBytes, hasDoc, docPin, hasExp, expEpoch, expRev)
//   5 = CollabCheckQueuedRun (sid, initialDocId, hasExp, started, expEpoch, expRev)
//   6 = CollabFinishRun      (sid, reqId, ok, errCode, errMsg, errCompleted, payBytes, hasPayload, payloadFv)
//   7 = CollabObserveCommand (phase, name, sid, reqId, errCode, targets[])
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_host_v1(
    uint32_t handle, uint32_t op, uint32_t ptr, uint32_t len) {
    setLastError({});
    auto it = gDocSessions.find(handle);
    if (it == gDocSessions.end()) {
        setLastError("frame_wasm_doc_session_host_v1: invalid session handle");
        return 0u;
    }
    const auto* raw = reinterpret_cast<const u8*>(static_cast<uintptr_t>(ptr));
    if (len > 0u && (!raw || !readableRange(raw, len, 1u))) {
        setLastError("frame_wasm_doc_session_host_v1: unreadable payload");
        return 0u;
    }
    auto& doc = *it->second;
    HostByteReader r{raw, len, 0u};

    switch (op) {
    case 0u: { // SyncStamp
        std::string id, epoch;
        f64 revD = 0.0, nowD = 0.0;
        u8 ready = 1u;
        if (!r.str(id, 4096u) || !r.str(epoch, 4096u) || !r.f64v(revD) || !r.u8v(ready) || !r.f64v(nowD) || r.pos != r.len) {
            setLastError("SyncStamp: malformed payload");
            return 0u;
        }
        const u64 rev = (std::isfinite(revD) && revD >= 0.0 && revD <= 9007199254740991.0)
            ? static_cast<u64>(revD) : 0ull;
        const i64 nowMs = (std::isfinite(nowD) && nowD >= -9007199254740991.0 && nowD <= 9007199254740991.0)
            ? static_cast<i64>(nowD) : 0ll;
        const editor::collab::DocumentStamp stamp{id, epoch, rev, ready != 0u};
        doc.state->hostDocStampOverride = stamp;
        doc.state->hostNowMsOverride = nowMs;
        doc.state->collabDocId = id;
        doc.state->collabDocEpoch = epoch;
        doc.state->fieldCasGeneration = rev;
        if (!doc.hasSyncedStamp) {
            doc.hasSyncedStamp = true;
            doc.state->collabStore.reset(doc.state->collabStore.streamId(), stamp);
        }
        return storeBytesResult(makeHostHeader(true));
    }

    case 1u: { // SyncOwners
        u32 count = 0u;
        if (!r.u32v(count) || count > 2000000u) {
            setLastError("SyncOwners: invalid owner count");
            return 0u;
        }
        std::vector<std::pair<Guid128, Guid128>> next;
        next.reserve(count);
        std::unordered_set<Guid128, Guid128Hash> seen;
        std::unordered_set<Guid128, Guid128Hash> ambig;
        seen.reserve(count);
        for (u32 i = 0u; i < count; ++i) {
            std::string hStr, pStr;
            if (!r.str(hStr, 256u) || !r.str(pStr, 256u)) {
                setLastError("SyncOwners: malformed owner row");
                return 0u;
            }
            const auto hg = Guid128::fromHex(hStr);
            if (!hg || !hg->isValid()) continue;
            if (!seen.insert(*hg).second) {
                ambig.insert(*hg);
                continue;
            }
            Guid128 pg{};
            if (!pStr.empty()) {
                if (const auto parsed = Guid128::fromHex(pStr); parsed && parsed->isValid()) pg = *parsed;
            }
            next.emplace_back(*hg, pg);
        }
        if (r.pos != r.len) {
            setLastError("SyncOwners: trailing bytes");
            return 0u;
        }
        doc.state->hostAmbiguousGuids = std::move(ambig);
        if (doc.hasOwnersSnapshot && doc.lastOwnersEntityCount == doc.scene.count() && next == doc.lastOwnersSnapshot) {
            return storeBytesResult(makeHostHeader(true));
        }

        // Destroy removed entities without clearing documentation or surviving author data.
        std::vector<EntityId> toRemove;
        const u32 curN = doc.scene.count();
        for (u32 i = 0u; i < curN; ++i) {
            if (!seen.contains(doc.scene.guids()[i])) {
                toRemove.push_back(doc.scene.entityIds()[i]);
            }
        }
        for (EntityId eid : toRemove) {
            if (doc.scene.isAlive(eid)) doc.scene.destroyEntity(eid, false);
        }
        // Create missing entities.
        for (const auto& [hg, _] : next) {
            if (!doc.scene.isAlive(doc.scene.findByGuid(hg))) {
                EntityCreateDesc desc{};
                desc.kind = EntityKind::Group;
                desc.guid = hg;
                (void)doc.scene.createEntity(desc);
            }
        }
        // Reconcile parent links (cycle-safe, no Undo).
        for (const auto& [hg, pg] : next) {
            const EntityId eid = doc.scene.findByGuid(hg);
            if (!doc.scene.isAlive(eid)) continue;
            const EntityId wantParent = pg.isValid() ? doc.scene.findByGuid(pg) : EntityId::invalid();
            const EntityId curParent = doc.scene.parentOf(eid);
            if (curParent != wantParent) {
                (void)doc.scene.reparentEntity(eid, doc.scene.isAlive(wantParent) ? wantParent : EntityId::invalid(), false, false);
            }
        }
        doc.lastOwnersSnapshot = std::move(next);
        doc.lastOwnersEntityCount = doc.scene.count();
        doc.hasOwnersSnapshot = true;
        return storeBytesResult(makeHostHeader(true));
    }

    case 2u: { // SyncDocLoad
        std::span<const u8> fvBytes;
        if (!r.bytes(fvBytes) || r.pos != r.len) {
            setLastError("SyncDocLoad: malformed payload");
            return 0u;
        }
        hash::FrameValue textVal{};
        if (!hash::decodeFrameValue(fvBytes, textVal) || textVal.kind != hash::FrameValue::Kind::String) {
            setLastError("SyncDocLoad: expected FrameValue string");
            return 0u;
        }
        doc.scene.documentation().loadFromHash(std::move(textVal.strVal));
        const auto& d = doc.scene.documentation();
        auto obj = editor::reply::object(3);
        editor::reply::field(obj, "version", d.versionToken());
        editor::reply::field(obj, "revision", d.revision());
        editor::reply::field(obj, "text", d.text());
        std::vector<u8> fvOut;
        hash::encodeFrameValue(obj, fvOut);
        auto out = makeHostHeader(true);
        appendBytes(out, fvOut);
        return storeBytesResult(std::move(out));
    }

    case 3u: { // SyncAuthorScope
        std::span<const u8> fvBytes;
        if (!r.bytes(fvBytes) || r.pos != r.len) {
            setLastError("SyncAuthorScope: malformed payload");
            return 0u;
        }
        hash::FrameValue scopeVal{};
        if (!hash::decodeFrameValue(fvBytes, scopeVal) || scopeVal.kind != hash::FrameValue::Kind::Object) {
            setLastError("SyncAuthorScope: expected FrameValue object");
            return 0u;
        }
        hash::normalizeNumericKindsToDouble(scopeVal);
        bool touchedEntities = false;

        if (const auto* amb = scopeVal.findKey("ambiguous"); amb && amb->kind == hash::FrameValue::Kind::Array) {
            doc.state->hostAmbiguousGuids.clear();
            for (const auto& el : amb->arrayVal) {
                if (el.kind == hash::FrameValue::Kind::String) {
                    if (const auto g = Guid128::fromHex(el.strVal); g && g->isValid()) {
                        doc.state->hostAmbiguousGuids.insert(*g);
                    }
                }
            }
        }
        if (const auto* abs = scopeVal.findKey("absent"); abs && abs->kind == hash::FrameValue::Kind::Array) {
            for (const auto& el : abs->arrayVal) {
                if (el.kind != hash::FrameValue::Kind::String) continue;
                const auto g = Guid128::fromHex(el.strVal);
                if (!g || !g->isValid()) continue;
                const EntityId eid = doc.scene.findByGuid(*g);
                if (doc.scene.isAlive(eid)) {
                    doc.scene.destroyEntity(eid, false);
                    touchedEntities = true;
                }
            }
        }
        if (const auto* pres = scopeVal.findKey("present"); pres && pres->kind == hash::FrameValue::Kind::Array) {
            for (const auto& el : pres->arrayVal) {
                if (el.kind != hash::FrameValue::Kind::String) continue;
                const auto g = Guid128::fromHex(el.strVal);
                if (!g || !g->isValid()) continue;
                if (!doc.scene.isAlive(doc.scene.findByGuid(*g))) {
                    EntityCreateDesc desc{};
                    desc.kind = EntityKind::Group;
                    desc.guid = *g;
                    (void)doc.scene.createEntity(desc);
                    touchedEntities = true;
                }
            }
        }
        if (touchedEntities) doc.hasOwnersSnapshot = false;

        if (const auto* envs = scopeVal.findKey("envelopes"); envs && envs->kind == hash::FrameValue::Kind::Array) {
            for (const auto& pair : envs->arrayVal) {
                if (pair.kind != hash::FrameValue::Kind::Array || pair.arrayVal.size() != 2u) continue;
                if (pair.arrayVal[0].kind != hash::FrameValue::Kind::String) continue;
                const auto& tok = pair.arrayVal[0].strVal;
                Guid128 guid{};
                if (tok != "scene") {
                    const auto parsed = Guid128::fromHex(tok);
                    if (!parsed || !parsed->isValid()) continue;
                    guid = *parsed;
                }
                const auto& envVal = pair.arrayVal[1];
                if (envVal.kind == hash::FrameValue::Kind::Null || envVal.kind == hash::FrameValue::Kind::Undefined) {
                    doc.scene.authorData().discardOwner(guid);
                } else if (envVal.kind == hash::FrameValue::Kind::Object) {
                    doc.scene.authorData().discardOwner(guid);
                    doc.scene.authorData().restoreEnvelope(guid, editor::author::authorEnvelopeFromValue(envVal));
                }
            }
        }
        doc.state->hostExtraAuthorAllocated.clear();
        if (const auto* allocs = scopeVal.findKey("allocations"); allocs && allocs->kind == hash::FrameValue::Kind::Array) {
            for (const auto& pair : allocs->arrayVal) {
                if (pair.kind != hash::FrameValue::Kind::Array || pair.arrayVal.size() != 2u) continue;
                if (pair.arrayVal[0].kind != hash::FrameValue::Kind::String ||
                    pair.arrayVal[1].kind != hash::FrameValue::Kind::Array) continue;
                const auto& tok = pair.arrayVal[0].strVal;
                Guid128 guid{};
                if (tok != "scene") {
                    const auto parsed = Guid128::fromHex(tok);
                    if (!parsed || !parsed->isValid()) continue;
                    guid = *parsed;
                }
                auto& dst = doc.state->hostExtraAuthorAllocated[guid];
                for (const auto& idEl : pair.arrayVal[1].arrayVal) {
                    if (idEl.kind == hash::FrameValue::Kind::String) dst.push_back(idEl.strVal);
                }
            }
        }
        return storeBytesResult(makeHostHeader(true));
    }

    case 4u: { // CollabBeginRun
        std::string sid, reqId, name, docPin, expEpoch;
        std::span<const u8> keyBytes;
        u8 hasDoc = 0u, hasExp = 0u;
        f64 expRevD = 0.0;
        if (!r.str(sid, 256u) || !r.str(reqId, 65536u) || !r.str(name, 256u) ||
            !r.bytes(keyBytes, 16u * 1024u * 1024u) || !r.u8v(hasDoc) || !r.str(docPin, 256u) ||
            !r.u8v(hasExp) || !r.str(expEpoch, 256u) || !r.f64v(expRevD) || r.pos != r.len) {
            setLastError("CollabBeginRun: malformed payload");
            return 0u;
        }
        i64 expRev = 0;
        if (hasExp != 0u) {
            if (!std::isfinite(expRevD) || std::trunc(expRevD) != expRevD ||
                expRevD < 0.0 || expRevD > 9007199254740991.0) {
                return storeBytesResult(makeHostHeader(
                    false, "INVALID_ARGUMENT", "expected requires string epoch and non-negative safe integer revision"));
            }
            expRev = static_cast<i64>(expRevD);
        }
        editor::collab::BeginRunResult beg{};
        std::string err;
        std::vector<editor::collab::RetainedKey> evicted;
        const auto st = doc.state->collabStore.beginRun(
            doc.effectiveDocStamp(), sid, reqId, name, keyBytes,
            hasDoc != 0u, docPin, hasExp != 0u, expEpoch, expRev,
            doc.effectiveNowMs(), beg, err, &evicted);
        doc.pruneEvicted(evicted);
        if (st != editor::collab::Status::Ok) {
            return storeBytesResult(makeHostHeader(false, editor::collab::statusErrorCode(st), err));
        }
        auto out = makeHostHeader(true);
        out.push_back(static_cast<u8>(beg.kind));
        appendStr(out, beg.initialDocumentId);
        out.push_back(beg.stale ? 1u : 0u);
        if (beg.kind == editor::collab::BeginRunKind::ReplayReceipt) {
            std::shared_ptr<editor::reply::Data> cached;
            if (auto pit = doc.state->collabPayloads.find(editor::ai_detail::collabPayloadKey(sid, reqId));
                pit != doc.state->collabPayloads.end()) {
                cached = pit->second;
            }
            auto recRes = editor::ai_detail::formatCollabReceipt(beg.receipt, sid, reqId, cached, true, false);
            std::vector<u8> fvOut;
            if (recRes.value) hash::encodeFrameValue(recRes.value->take(), fvOut);
            out.push_back(1u);
            appendBytes(out, fvOut);
        } else {
            out.push_back(0u);
            appendU32(out, 0u);
        }
        return storeBytesResult(std::move(out));
    }

    case 5u: { // CollabCheckQueuedRun
        std::string sid, initDoc, expEpoch;
        u8 hasExp = 0u, started = 0u;
        f64 expRevD = 0.0;
        if (!r.str(sid, 256u) || !r.str(initDoc, 256u) || !r.u8v(hasExp) || !r.u8v(started) ||
            !r.str(expEpoch, 256u) || !r.f64v(expRevD) || r.pos != r.len) {
            setLastError("CollabCheckQueuedRun: malformed payload");
            return 0u;
        }
        i64 expRev = 0;
        if (hasExp != 0u) {
            if (!std::isfinite(expRevD) || std::trunc(expRevD) != expRevD ||
                expRevD < 0.0 || expRevD > 9007199254740991.0) {
                return storeBytesResult(makeHostHeader(
                    false, "INVALID_ARGUMENT", "expected requires string epoch and non-negative safe integer revision"));
            }
            expRev = static_cast<i64>(expRevD);
        }
        std::string err;
        std::vector<editor::collab::RetainedKey> evicted;
        const auto st = doc.state->collabStore.checkQueuedRun(
            doc.effectiveDocStamp(), sid, initDoc, hasExp != 0u, expEpoch, expRev,
            started != 0u, doc.effectiveNowMs(), err, &evicted);
        doc.pruneEvicted(evicted);
        if (st != editor::collab::Status::Ok) {
            return storeBytesResult(makeHostHeader(false, editor::collab::statusErrorCode(st), err));
        }
        return storeBytesResult(makeHostHeader(true));
    }

    case 6u: { // CollabFinishRun
        std::string sid, reqId, errCode, errMsg;
        u8 runOk = 0u, errCompleted = 0u, hasPayload = 0u;
        f64 payBytesD = 0.0;
        std::span<const u8> payloadFv;
        if (!r.str(sid, 256u) || !r.str(reqId, 65536u) || !r.u8v(runOk) ||
            !r.str(errCode, 256u) || !r.str(errMsg, 1024u * 1024u) || !r.u8v(errCompleted) ||
            !r.f64v(payBytesD) || !r.u8v(hasPayload) || !r.bytes(payloadFv, 32u * 1024u * 1024u) ||
            r.pos != r.len) {
            setLastError("CollabFinishRun: malformed payload");
            return 0u;
        }
        const size_t payBytes = (std::isfinite(payBytesD) && payBytesD >= 0.0 && payBytesD <= 9007199254740991.0)
            ? static_cast<size_t>(payBytesD) : (editor::collab::kHistoryBytes + 1u);
        std::shared_ptr<editor::reply::Data> payloadPtr;
        if (hasPayload != 0u && !payloadFv.empty()) {
            hash::FrameValue decoded{};
            if (!hash::decodeFrameValue(payloadFv, decoded)) {
                setLastError("CollabFinishRun: corrupt FrameValue payload");
                return 0u;
            }
            payloadPtr = std::make_shared<editor::reply::Data>(std::move(decoded));
        }
        std::vector<editor::collab::RetainedKey> evicted;
        bool retained = false;
        const auto rec = doc.state->collabStore.finishRun(
            doc.effectiveDocStamp(), sid, reqId, runOk != 0u, errCode, errMsg,
            errCompleted != 0u, payBytes, doc.effectiveNowMs(), &evicted, &retained);
        if (retained && payloadPtr && (runOk != 0u || errCompleted != 0u)) {
            doc.state->collabPayloads[editor::ai_detail::collabPayloadKey(sid, reqId)] = payloadPtr;
        }
        doc.pruneEvicted(evicted);
        auto callerRes = editor::ai_detail::formatCollabReceipt(rec, sid, reqId, payloadPtr, true, true);
        std::vector<u8> fvOut;
        if (callerRes.value) hash::encodeFrameValue(callerRes.value->take(), fvOut);
        auto out = makeHostHeader(true);
        out.push_back(retained ? 1u : 0u);
        appendBytes(out, fvOut);
        return storeBytesResult(std::move(out));
    }

    case 7u: { // CollabObserveCommand
        u8 phase = 0u;
        std::string cmdName, sid, reqId, errCode;
        u32 targetCount = 0u;
        if (!r.u8v(phase) || phase > 2u || !r.str(cmdName, 256u) || !r.str(sid, 256u) ||
            !r.str(reqId, 65536u) || !r.str(errCode, 256u) || !r.u32v(targetCount) ||
            targetCount > 1000000u) {
            setLastError("CollabObserveCommand: malformed payload");
            return 0u;
        }
        std::vector<std::string> targets;
        targets.reserve(targetCount);
        for (u32 i = 0u; i < targetCount; ++i) {
            std::string t;
            if (!r.str(t, 1024u * 1024u)) {
                setLastError("CollabObserveCommand: malformed target");
                return 0u;
            }
            targets.push_back(std::move(t));
        }
        if (r.pos != r.len) {
            setLastError("CollabObserveCommand: trailing bytes");
            return 0u;
        }
        std::vector<std::string_view> views;
        views.reserve(targets.size());
        for (const auto& t : targets) views.push_back(t);
        std::vector<editor::collab::RetainedKey> evicted;
        doc.state->collabStore.observeCommand(
            doc.effectiveDocStamp(), static_cast<editor::collab::CommandPhase>(phase),
            cmdName, sid, reqId, views, errCode, doc.effectiveNowMs(), &evicted);
        doc.pruneEvicted(evicted);
        return storeBytesResult(makeHostHeader(true));
    }

    case 8u: { // SyncImportReport (u8 hasReport + bytes reportFv)
        u8 hasRep = 0u;
        std::span<const u8> repFv;
        if (!r.u8v(hasRep) || !r.bytes(repFv, 16u * 1024u * 1024u) || r.pos != r.len) {
            setLastError("SyncImportReport: malformed payload");
            return 0u;
        }
        doc.state->hasHostImportReport = true;
        if (hasRep == 0u || repFv.empty()) {
            doc.state->hostImportReport.reset();
        } else {
            hash::FrameValue val{};
            if (!hash::decodeFrameValue(repFv, val)) {
                setLastError("SyncImportReport: corrupt FrameValue");
                return 0u;
            }
            hash::normalizeNumericKindsToDouble(val);
            doc.state->hostImportReport = std::move(val);
        }
        return storeBytesResult(makeHostHeader(true));
    }

    case 9u: { // ReadProjection (WASM -> Web O(|dirty|) incremental binary projection "FDP1")
        u32 domainMask = 0u, flags = 0u, slotCount = 0u;
        if (!r.u32v(domainMask) || !r.u32v(flags) || !r.u32v(slotCount) || slotCount > 2000000u) {
            setLastError("ReadProjection: malformed header");
            return 0u;
        }
        const bool allSlots = (flags & 1u) != 0u;
        std::vector<u32> slots;
        if (!allSlots) {
            slots.reserve(slotCount);
            std::unordered_set<u32> seen;
            for (u32 i = 0u; i < slotCount; ++i) {
                u32 s = 0u;
                if (!r.u32v(s)) { setLastError("ReadProjection: truncated slot list"); return 0u; }
                if (s < doc.scene.count() && seen.insert(s).second) slots.push_back(s);
            }
        } else {
            for (u32 i = 0u; i < slotCount; ++i) {
                u32 dummy = 0u;
                if (!r.u32v(dummy)) { setLastError("ReadProjection: truncated slot list"); return 0u; }
            }
            slots.resize(doc.scene.count());
            for (u32 i = 0u; i < doc.scene.count(); ++i) slots[i] = i;
        }
        if (r.pos != r.len) { setLastError("ReadProjection: trailing bytes"); return 0u; }

        auto out = makeHostHeader(true);
        out.push_back('F'); out.push_back('D'); out.push_back('P'); out.push_back('1');
        appendU32(out, domainMask);
        appendU32(out, doc.scene.count());
        appendU32(out, static_cast<u32>(slots.size()));

        for (u32 sl : slots) {
            const EntityId eid = doc.scene.entityIds()[sl];
            appendU32(out, sl);
            u8 gbuf[16];
            doc.scene.guids()[sl].toWireBytes(gbuf);
            appendRaw(out, gbuf, 16u);
            const auto loc = doc.scene.localFrames()[sl].packedMm();
            appendRaw(out, loc.data(), sizeof(loc));
            out.push_back(static_cast<u8>(doc.scene.localFrames()[sl].metreAxes()));
            const auto piv = doc.scene.pivotFrames()[sl].packedMm();
            appendRaw(out, piv.data(), sizeof(piv));
            out.push_back(doc.scene.hasExplicitPivot(sl) ? 1u : 0u);
            out.push_back(doc.scene.isFolded(eid) ? 1u : 0u);
            appendStr(out, doc.scene.names()[sl]);
            if (const auto* err = doc.scene.entityError(eid); err && !err->empty()) {
                out.push_back(1u);
                appendStr(out, *err);
            } else {
                out.push_back(0u);
            }
            if ((flags & 2u) != 0u) {
                const auto descFv = editor::entityValue(doc.scene, nullptr, eid, false);
                std::vector<u8> fvBytes;
                hash::encodeFrameValue(descFv, fvBytes);
                out.push_back(1u);
                appendBytes(out, fvBytes);
            } else {
                out.push_back(0u);
            }
        }

        if (domainMask & editor::ai_detail::kDirtySelection) {
            u8 gbuf[16]{};
            if (const EntityId p = doc.scene.selectedEntity(); p.isValid() && doc.scene.isAlive(p)) {
                doc.scene.guids()[doc.scene.toDense(p)].toWireBytes(gbuf);
            }
            appendRaw(out, gbuf, 16u);
            appendStr(out, doc.state->selectionMode);
            appendStr(out, doc.state->selectionScope);
            appendU32(out, static_cast<u32>(doc.state->selectedComponents.size()));
            for (const auto& c : doc.state->selectedComponents) appendStr(out, c);
            out.push_back(doc.state->softSelEnabled ? 1u : 0u);
            appendF64(out, doc.state->softSelRadius);
            appendStr(out, doc.state->softSelFalloff);
            out.push_back(doc.scene.isIsolated() ? 1u : 0u);
            const auto soloRoots = doc.scene.soloState().roots();
            appendU32(out, static_cast<u32>(soloRoots.size()));
            for (const auto& g : soloRoots) { g.toWireBytes(gbuf); appendRaw(out, gbuf, 16u); }
        }
        if (domainMask & editor::ai_detail::kDirtyMaterials) {
            const auto& mats = doc.scene.materials();
            appendU32(out, static_cast<u32>(mats.size()));
            for (u32 i = 0u; i < static_cast<u32>(mats.size()); ++i) {
                const auto& m = mats[i];
                u8 gbuf[16];
                m.uid.toWireBytes(gbuf);
                appendRaw(out, gbuf, 16u);
                appendStr(out, m.name);
                const u8 mfl = (doc.scene.isDefaultMaterial(i) ? 1u : 0u) | (m.isRuntimeExternal ? 2u : 0u);
                out.push_back(mfl);
                const f64 sc[15] = {m.h, m.s, m.l, m.emm, m.rough, m.metal, m.opac, m.bump,
                    m.alphaCutoff, m.aoStrength, m.heightBump, m.normalY, m.ior, m.sss, m.sssRadius};
                appendRaw(out, sc, sizeof(sc));
                const u32 iv[5] = {m.opacityChannel, m.roughChannel, m.metalChannel, m.aoChannel, m.alphaMode};
                appendRaw(out, iv, sizeof(iv));
                appendRaw(out, m.mapAssets.data(), sizeof(m.mapAssets));
                for (const auto& mg : m.mapGuids) { mg.toWireBytes(gbuf); appendRaw(out, gbuf, 16u); }
            }
        }
        if (domainMask & editor::ai_detail::kDirtyAnimation) {
            const auto& tl = doc.scene.animation().timeline();
            const f64 vals[4] = {tl.fps, tl.startFrame, tl.endFrame, tl.currentFrame};
            appendRaw(out, vals, sizeof(vals));
            const u8 tfl = (tl.playing ? 1u : 0u) | (tl.loop ? 2u : 0u) | (tl.autoKey ? 4u : 0u);
            out.push_back(tfl);
        }
        if (domainMask & editor::ai_detail::kDirtyDocs) {
            const auto& d = doc.scene.documentation();
            appendStr(out, d.versionToken());
            appendU64(out, d.revision());
            const bool incText = (flags & 16u) != 0u;
            out.push_back(incText ? 1u : 0u);
            if (incText) appendStr(out, d.text());
        }
        if (domainMask & editor::ai_detail::kDirtyView) {
            out.push_back(static_cast<u8>(doc.state->activeViewIndex));
            out.push_back(doc.state->activeViewSingle ? 1u : 0u);
            out.push_back(doc.scene.savedShadingMode());
            for (u8 i = 0u; i < 4u; ++i) out.push_back(doc.scene.savedViewShading(i));
            appendU32(out, doc.state->activeViewW);
            appendU32(out, doc.state->activeViewH);
            const u8 vfl = (doc.state->pivotEdit ? 1u : 0u) | (doc.state->snapEnabled ? 2u : 0u) |
                           (doc.state->quantizeEnabled ? 4u : 0u) | (doc.state->uvProjection ? 8u : 0u) |
                           (doc.state->curvesVisible ? 16u : 0u) | (doc.state->uvWindowOpen ? 32u : 0u);
            out.push_back(vfl);
            out.push_back(doc.state->coordSpace == "object" ? 1u : 0u);
            out.push_back(doc.state->curvesMode == "3d" ? 2u : (doc.state->curvesMode == "2d" ? 1u : 0u));
            appendU32(out, static_cast<u32>(doc.state->curvesAxes.size()));
            for (u32 ax : doc.state->curvesAxes) appendU32(out, ax);
            const auto camRec = hash::cameraRecord(doc.scene, doc.state->perspective());
            const auto camVals = camRec.values();
            appendU32(out, static_cast<u32>(camVals.size()));
            for (f64 v : camVals) appendF64(out, v);
            const Vec3d org = doc.scene.gpuOrigin();
            appendF64(out, org.x); appendF64(out, org.y); appendF64(out, org.z);
        }
        return storeBytesResult(std::move(out));
    }

    case 10u: { // SyncWebState (Web -> WASM fast binary sync; NEVER resets CollabStore)
        u32 sectionMask = 0u, flags = 0u;
        if (!r.u32v(sectionMask) || !r.u32v(flags)) {
            setLastError("SyncWebState: malformed header");
            return 0u;
        }
        const bool clearBefore = (flags & 1u) != 0u;
        if (clearBefore) {
            doc.scene.clear();
            doc.hasOwnersSnapshot = false;
            doc.lastOwnersSnapshot.clear();
            doc.lastOwnersEntityCount = 0u;
        }
        if (sectionMask & 1u) { // kSyncView (O(1) fast path!)
            u8 idx = 0u, single = 1u, savedShade = 2u, vfl = 0u, coords = 0u, cMode = 0u;
            u8 viewShades[4]{2u, 4u, 4u, 4u};
            u32 vw = 1440u, vh = 860u, cAxCnt = 0u, camLen = 0u;
            if (!r.u8v(idx) || !r.u8v(single) || !r.u8v(savedShade) || !r.rem(4u)) {
                setLastError("SyncWebState: truncated view header"); return 0u;
            }
            std::memcpy(viewShades, r.ptr + r.pos, 4u); r.pos += 4u;
            if (!r.u32v(vw) || !r.u32v(vh) || !r.u8v(vfl) || !r.u8v(coords) || !r.u8v(cMode) || !r.u32v(cAxCnt) || cAxCnt > 16u) {
                setLastError("SyncWebState: truncated view flags"); return 0u;
            }
            std::vector<u32> cAxes(cAxCnt);
            for (u32 i = 0u; i < cAxCnt; ++i) {
                if (!r.u32v(cAxes[i])) { setLastError("SyncWebState: truncated curves axes"); return 0u; }
            }
            if (!r.u32v(camLen) || camLen > 64u || !r.rem(static_cast<size_t>(camLen) * 8u)) {
                setLastError("SyncWebState: truncated camera array"); return 0u;
            }
            std::vector<f64> cam(camLen);
            if (camLen > 0u) {
                std::memcpy(cam.data(), r.ptr + r.pos, static_cast<size_t>(camLen) * 8u);
                r.pos += static_cast<size_t>(camLen) * 8u;
            }
            doc.state->activeViewIndex  = std::min<u32>(idx, 3u);
            doc.state->activeViewSingle = (single != 0u);
            doc.state->activeViewW      = std::max(vw, 1u);
            doc.state->activeViewH      = std::max(vh, 1u);
            doc.state->pivotEdit        = (vfl & 1u) != 0u;
            doc.state->snapEnabled      = (vfl & 2u) != 0u;
            doc.state->quantizeEnabled  = (vfl & 4u) != 0u;
            doc.state->uvProjection     = (vfl & 8u) != 0u;
            doc.state->curvesVisible    = (vfl & 16u) != 0u;
            doc.state->uvWindowOpen     = (vfl & 32u) != 0u;
            doc.state->coordSpace       = (coords == 1u) ? "object" : "world";
            doc.state->curvesMode       = (cMode == 2u) ? "3d" : (cMode == 1u ? "2d" : "time");
            doc.state->curvesAxes       = std::move(cAxes);
            doc.scene.setSavedActiveViewIndex(static_cast<u8>(doc.state->activeViewIndex));
            doc.scene.setSavedSingleView(doc.state->activeViewSingle);
            doc.scene.setSavedShadingMode(savedShade);
            for (u8 i = 0u; i < 4u; ++i) doc.scene.setSavedViewShading(i, viewShades[i]);
            if (cam.size() >= 12u) {
                doc.scene.setSavedHashCamera(cam);
                (void)doc.state->viewCams[0].fromHashCameraArray(cam);
                if (cam.size() >= 23u) {
                    for (u32 vi = 1u; vi < 4u; ++vi) {
                        ViewportCamera::applyHashOrthoView(cam, vi, doc.state->viewCams[vi]);
                    }
                }
            }
            doc.state->activeViewCam = doc.state->viewCams[doc.state->activeViewIndex];
            doc.state->activeViewCam.updateMatrices(
                static_cast<f32>(doc.state->activeViewW) / static_cast<f32>(doc.state->activeViewH),
                doc.scene.gpuOrigin());
            doc.state->viewCams[doc.state->activeViewIndex] = doc.state->activeViewCam;
            if ((flags & 4u) != 0u) {
                u32 detCnt = 0u;
                if (!r.u32v(detCnt) || detCnt > 128u) { setLastError("SyncWebState: invalid detached count"); return 0u; }
                std::vector<std::pair<u32, u8>> detList;
                detList.reserve(detCnt);
                for (u32 i = 0u; i < detCnt; ++i) {
                    u32 dIdx = 0u;
                    u8 dKind = 0u;
                    if (!r.u32v(dIdx) || !r.u8v(dKind)) { setLastError("SyncWebState: truncated detached view"); return 0u; }
                    detList.emplace_back(dIdx, static_cast<u8>(dKind & 3u));
                }
                doc.state->windowRegistry.syncDetached(detList, idx);
            }
        }
        if (sectionMask & 128u) { // kSyncSceneSettings
            u8 du = 0u, ru = 0u;
            f64 ox = 0.0, oy = 0.0, oz = 0.0;
            if (!r.u8v(du) || !r.u8v(ru) || !r.f64v(ox) || !r.f64v(oy) || !r.f64v(oz)) {
                setLastError("SyncWebState: truncated scene settings"); return 0u;
            }
            doc.scene.setSavedDisplayUnit(du);
            doc.scene.setSavedRescaleUnit(ru);
            doc.scene.setGpuOrigin({ox, oy, oz});
        }
        if (sectionMask & 16u) { // kSyncMaterials
            u32 matCnt = 0u;
            if (!r.u32v(matCnt) || matCnt > 131072u) { setLastError("SyncWebState: invalid material count"); return 0u; }
            std::vector<MaterialRecord> nextMats;
            nextMats.reserve(matCnt);
            for (u32 i = 0u; i < matCnt; ++i) {
                if (!r.rem(16u)) { setLastError("SyncWebState: truncated material uid"); return 0u; }
                MaterialRecord m{};
                m.uid = Guid128::fromWireBytes(r.ptr + r.pos); r.pos += 16u;
                u8 mfl = 0u;
                if (!r.str(m.name, 4096u) || !r.u8v(mfl) || !r.rem(15u * 8u + 5u * 4u)) {
                    setLastError("SyncWebState: truncated material fields"); return 0u;
                }
                m.isRuntimeExternal = (mfl & 2u) != 0u;
                f64 sc[15]; std::memcpy(sc, r.ptr + r.pos, sizeof(sc)); r.pos += sizeof(sc);
                u32 iv[5]; std::memcpy(iv, r.ptr + r.pos, sizeof(iv)); r.pos += sizeof(iv);
                m.h = sc[0]; m.s = sc[1]; m.l = sc[2]; m.emm = sc[3]; m.rough = sc[4];
                m.metal = sc[5]; m.opac = sc[6]; m.bump = sc[7]; m.alphaCutoff = sc[8];
                m.aoStrength = sc[9]; m.heightBump = sc[10]; m.normalY = sc[11];
                m.ior = sc[12]; m.sss = sc[13]; m.sssRadius = sc[14];
                m.opacityChannel = iv[0]; m.roughChannel = iv[1]; m.metalChannel = iv[2];
                m.aoChannel = iv[3]; m.alphaMode = iv[4];
                nextMats.push_back(std::move(m));
            }
            if (!nextMats.empty()) {
                for (u32 i = 0u; i < static_cast<u32>(nextMats.size()); ++i) {
                    if (i < doc.scene.materials().size()) doc.scene.updateMaterial(i, nextMats[i]);
                    else (void)doc.scene.addMaterial(nextMats[i]);
                }
            }
        }
        bool touchedEntities = false;
        if (sectionMask & (4u | 8u)) { // kSyncEntitiesDelta | kSyncEntitiesFull
            u32 delCnt = 0u, upsCnt = 0u;
            if (!r.u32v(delCnt) || delCnt > 2000000u || !r.rem(static_cast<size_t>(delCnt) * 16u)) {
                setLastError("SyncWebState: invalid delete list"); return 0u;
            }
            for (u32 i = 0u; i < delCnt; ++i) {
                const Guid128 g = Guid128::fromWireBytes(r.ptr + r.pos); r.pos += 16u;
                if (const EntityId eid = doc.scene.findByGuid(g); eid.isValid() && doc.scene.isAlive(eid)) {
                    doc.scene.destroyEntity(eid, false);
                    touchedEntities = true;
                }
            }
            if (!r.u32v(upsCnt) || upsCnt > 2000000u) {
                setLastError("SyncWebState: invalid upsert count"); return 0u;
            }
            std::vector<std::pair<EntityId, Guid128>> pendingParents;
            pendingParents.reserve(upsCnt);
            for (u32 i = 0u; i < upsCnt; ++i) {
                if (!r.rem(32u)) { setLastError("SyncWebState: truncated entity header"); return 0u; }
                const Guid128 g = Guid128::fromWireBytes(r.ptr + r.pos); r.pos += 16u;
                const Guid128 pg = Guid128::fromWireBytes(r.ptr + r.pos); r.pos += 16u;
                u8 kindU = 0u, fl = 0u, folded = 0u, hasPiv = 0u;
                i32 sibOrd = 0;
                u32 meshIdx = kInvalidU32, matId = kInvalidU32;
                f32 sph[4]{};
                editor::PackedFrame loc{}, piv{};
                std::string name;
                if (!r.u8v(kindU) || !r.i32v(sibOrd) || !r.u8v(fl) || !r.u8v(folded) || !r.u8v(hasPiv) ||
                    !r.u32v(meshIdx) || !r.u32v(matId) || !r.rem(16u + 96u + 96u)) {
                    setLastError("SyncWebState: truncated entity body"); return 0u;
                }
                std::memcpy(sph, r.ptr + r.pos, 16u); r.pos += 16u;
                std::memcpy(loc.data(), r.ptr + r.pos, 96u); r.pos += 96u;
                std::memcpy(piv.data(), r.ptr + r.pos, 96u); r.pos += 96u;
                if (!r.str(name, 4096u)) { setLastError("SyncWebState: truncated entity name"); return 0u; }

                EntityId eid = g.isValid() ? doc.scene.findByGuid(g) : EntityId::invalid();
                const BoundingSphere4f bSph{sph[0], sph[1], sph[2], sph[3]};
                if (!eid.isValid() || !doc.scene.isAlive(eid)) {
                    EntityCreateDesc desc{};
                    desc.name            = std::move(name);
                    desc.kind            = static_cast<EntityKind>(kindU);
                    desc.flags           = fl;
                    desc.guid            = g;
                    desc.local           = SceneFrame::fromMm(loc);
                    desc.pivot           = hasPiv ? SceneFrame::fromMm(piv) : SceneFrame{};
                    desc.hasExplicitPivot = (hasPiv != 0u);
                    desc.siblingOrder    = sibOrd;
                    desc.meshIndex       = meshIdx;
                    desc.materialId      = matId;
                    desc.localSphere     = bSph;
                    eid = doc.scene.createEntity(desc);
                } else {
                    if (doc.scene.names()[doc.scene.toDense(eid)] != name) doc.scene.setName(eid, name);
                    doc.scene.setVisible(eid, (fl & kEntityVisible) != 0u);
                    doc.scene.setEnabled(eid, (fl & kEntityEnabled) != 0u);
                    doc.scene.setLocalTransform(eid, SceneFrame::fromMm(loc));
                    if (hasPiv) doc.scene.setLocalPivot(eid, SceneFrame::fromMm(piv));
                    if (doc.scene.meshIndices()[doc.scene.toDense(eid)] != meshIdx) {
                        doc.scene.setMeshIndex(eid, meshIdx, bSph);
                    }
                    if (doc.scene.materialIds()[doc.scene.toDense(eid)] != matId) {
                        doc.scene.setEntityMaterial(eid, matId);
                    }
                }
                if (eid.isValid()) {
                    doc.scene.setFolded(eid, folded != 0u);
                    pendingParents.emplace_back(eid, pg);
                    touchedEntities = true;
                }
            }
            for (const auto& [eid, pg] : pendingParents) {
                const EntityId par = pg.isValid() ? doc.scene.findByGuid(pg) : EntityId::invalid();
                if (doc.scene.parentOf(eid) != par && par != eid) {
                    (void)doc.scene.reparentEntity(eid, par, false, false);
                }
            }
            if (touchedEntities || clearBefore) {
                JobSystem jobs(1);
                doc.scene.evaluateHierarchy(jobs);
                doc.hasOwnersSnapshot = false;
                std::vector<u32> tmpSlots;
                bool tmpOv = false;
                doc.scene.drainDirtyEntitySlots(tmpSlots, tmpOv);
            }
        }
        if (sectionMask & 2u) { // kSyncSelection
            u32 selCnt = 0u, compCnt = 0u, soloCnt = 0u;
            if (!r.u32v(selCnt) || selCnt > 2000000u || !r.rem(static_cast<size_t>(selCnt + 1u) * 16u)) {
                setLastError("SyncWebState: invalid selection list"); return 0u;
            }
            std::vector<EntityId> selIds;
            selIds.reserve(selCnt);
            for (u32 i = 0u; i < selCnt; ++i) {
                const Guid128 g = Guid128::fromWireBytes(r.ptr + r.pos); r.pos += 16u;
                if (const EntityId eid = doc.scene.findByGuid(g); eid.isValid() && doc.scene.isAlive(eid)) selIds.push_back(eid);
            }
            const Guid128 primG = Guid128::fromWireBytes(r.ptr + r.pos); r.pos += 16u;
            const EntityId primId = primG.isValid() ? doc.scene.findByGuid(primG) : EntityId::invalid();
            doc.scene.setSelectionWithPrimary(selIds, primId.isValid() ? primId : (selIds.empty() ? EntityId::invalid() : selIds.front()));
            std::string mode, scope, falloff;
            u8 softEn = 0u, soloOn = 0u;
            f64 softRad = 100.0;
            if (!r.str(mode, 64u) || !r.str(scope, 64u) || !r.u32v(compCnt) || compCnt > 2000000u) {
                setLastError("SyncWebState: truncated component selection"); return 0u;
            }
            std::vector<std::string> comps;
            comps.reserve(compCnt);
            for (u32 i = 0u; i < compCnt; ++i) {
                std::string c;
                if (!r.str(c, 256u)) { setLastError("SyncWebState: truncated component token"); return 0u; }
                comps.push_back(std::move(c));
            }
            if (!r.u8v(softEn) || !r.f64v(softRad) || !r.str(falloff, 64u) || !r.u8v(soloOn) || !r.u32v(soloCnt) ||
                soloCnt > 2000000u || !r.rem(static_cast<size_t>(soloCnt) * 16u)) {
                setLastError("SyncWebState: truncated soft/solo selection"); return 0u;
            }
            std::vector<EntityId> soloIds;
            soloIds.reserve(soloCnt);
            for (u32 i = 0u; i < soloCnt; ++i) {
                const Guid128 g = Guid128::fromWireBytes(r.ptr + r.pos); r.pos += 16u;
                if (const EntityId eid = doc.scene.findByGuid(g); eid.isValid() && doc.scene.isAlive(eid)) soloIds.push_back(eid);
            }
            doc.state->selectionMode      = mode.empty() ? "object" : mode;
            doc.state->selectionScope     = scope.empty() ? "objects" : scope;
            doc.state->selectedComponents = std::move(comps);
            doc.state->softSelEnabled     = (softEn != 0u);
            doc.state->softSelRadius      = softRad;
            if (!falloff.empty()) doc.state->softSelFalloff = std::move(falloff);
            (void)doc.scene.setSolo(soloOn != 0u, soloIds);
        }
        if (sectionMask & 32u) { // kSyncAnimation
            f64 tl[4]{};
            u8 tfl = 0u;
            if (!r.rem(sizeof(tl) + 1u)) { setLastError("SyncWebState: truncated animation"); return 0u; }
            std::memcpy(tl, r.ptr + r.pos, sizeof(tl)); r.pos += sizeof(tl);
            (void)r.u8v(tfl);
            auto& anim = doc.scene.animation().timeline();
            if (std::isfinite(tl[0]) && tl[0] > 0.0) anim.fps = tl[0];
            if (std::isfinite(tl[1])) anim.startFrame = tl[1];
            if (std::isfinite(tl[2])) anim.endFrame = tl[2];
            if (std::isfinite(tl[3])) anim.currentFrame = tl[3];
            anim.playing = (tfl & 1u) != 0u;
            anim.loop    = (tfl & 2u) != 0u;
            anim.autoKey = (tfl & 4u) != 0u;
        }
        if (sectionMask & 64u) { // kSyncDocs
            std::string docText;
            if (!r.str(docText, 32u * 1024u * 1024u)) { setLastError("SyncWebState: truncated doc text"); return 0u; }
            doc.scene.documentation().loadFromHash(std::move(docText));
        }
        if (r.pos != r.len) {
            setLastError("SyncWebState: trailing bytes");
            return 0u;
        }
        // Drain dirty/delta buffers when syncing non-view domains so next exec DirtyDiff has zero echo.
        if (sectionMask != 1u || clearBefore) {
            std::vector<u32> ds;
            std::vector<Guid128> dd;
            bool ov = false;
            doc.scene.drainDirtyEntitySlots(ds, ov);
            doc.scene.drainStructureDelta(ds, dd, ov);
        }
        auto out = makeHostHeader(true);
        appendU32(out, doc.scene.count());
        appendU64(out, doc.scene.structureRevision());
        appendU64(out, doc.scene.transformRevision());
        return storeBytesResult(std::move(out));
    }

    default:
        setLastError("frame_wasm_doc_session_host_v1: unsupported op");
        return 0u;
    }
}

namespace {

void appendLeaseOp(std::vector<u8>& out, const HistoryHostLeaseOp& hl) {
    appendU64(out, hl.leaseId);
    appendU64(out, hl.approxBytes);
    appendU64(out, hl.uiBytes);
    appendU32(out, static_cast<u32>(hl.kind));
    appendU32(out, hl.flags);
}

bool readLeaseOp(HostByteReader& r, HistoryHostLeaseOp& hl) noexcept {
    u32 kindU = 0u;
    if (!r.u64v(hl.leaseId) || !r.u64v(hl.approxBytes) || !r.u64v(hl.uiBytes) ||
        !r.u32v(kindU) || !r.u32v(hl.flags)) return false;
    hl.kind = static_cast<HostLeaseKind>(kindU);
    return true;
}

void appendTransferStep(std::vector<u8>& out, const TransferStepResult& tr) {
    out.push_back(static_cast<u8>(tr.kind));
    out.push_back(tr.isUndo ? 1u : 0u);
    out.push_back(tr.isRollback ? 1u : 0u);
    out.push_back(tr.isRecovery ? 1u : 0u);
    out.push_back(tr.isGroup ? 1u : 0u);
    appendU64(out, tr.serial);
    appendU32(out, tr.stepIndex);
    appendU32(out, tr.totalSteps);
    appendLeaseOp(out, tr.lease);
    appendStr(out, tr.error);
    appendU32(out, static_cast<u32>(tr.groupLeases.size()));
    for (const auto& gl : tr.groupLeases) appendLeaseOp(out, gl);
}

void appendPendingEvictions(std::vector<u8>& out, WasmDocumentSession& doc) {
    appendU32(out, static_cast<u32>(doc.pendingEvictions.size()));
    for (u64 id : doc.pendingEvictions) appendU64(out, id);
    doc.pendingEvictions.clear();
}

std::vector<u8> makeHistoryHeader(bool ok, std::string_view errCode = {}, std::string_view errMsg = {}) {
    std::vector<u8> out;
    out.reserve(96u + errCode.size() + errMsg.size());
    out.push_back('F');
    out.push_back('H');
    out.push_back('S');
    out.push_back('1');
    out.push_back(ok ? 1u : 0u);
    appendStr(out, ok ? std::string_view{} : errCode);
    appendStr(out, ok ? std::string_view{} : errMsg);
    return out;
}

std::vector<u8> makeBatchHeader(bool ok, std::string_view errCode = {}, std::string_view errMsg = {}) {
    std::vector<u8> out;
    out.reserve(96u + errCode.size() + errMsg.size());
    out.push_back('F');
    out.push_back('B');
    out.push_back('S');
    out.push_back('1');
    out.push_back(ok ? 1u : 0u);
    appendStr(out, ok ? std::string_view{} : errCode);
    appendStr(out, ok ? std::string_view{} : errMsg);
    return out;
}

bool packHistoryBatchFhb1(u32 kind, std::span<const u8> inSpan, std::vector<u8>& out, std::string& outErr) {
    out.clear();
    if (inSpan.empty()) { outErr = "Invalid history pack buffer"; return false; }
    editor::history::HistoryBatch decoded{};
    if (kind == 0u) {
        if (!editor::history::decodeHistoryBatch(inSpan, decoded)) {
            outErr = "Invalid history batch container";
            return false;
        }
    } else if (kind >= 1u && kind <= 4u) {
        if (inSpan.size() < 4u) { outErr = "Truncated history record"; return false; }
        u16 flags = 0u, pad = 0u;
        std::memcpy(&flags, inSpan.data(), 2u);
        std::memcpy(&pad, inSpan.data() + 2u, 2u);
        if (pad != 0u) { outErr = "Invalid history record padding"; return false; }
        const u32 bodyLen = static_cast<u32>(inSpan.size() - 4u);
        std::vector<u8> wrapped;
        wrapped.reserve(24u + ((bodyLen + 7u) & ~7u));
        appendU32(wrapped, editor::history::kHistoryBatchMagic);
        appendU32(wrapped, static_cast<u32>(editor::history::kHistoryBatchVersion) | (1u << (7u + kind)));
        appendU32(wrapped, 1u);
        appendU32(wrapped, 0u);
        appendU16(wrapped, static_cast<u16>(kind));
        appendU16(wrapped, flags);
        appendU32(wrapped, bodyLen);
        appendRaw(wrapped, inSpan.data() + 4u, bodyLen);
        appendPadAlign(wrapped, 8u);
        if (!editor::history::decodeHistoryBatch(wrapped, decoded)) {
            outErr = "Invalid history record payload";
            return false;
        }
    } else {
        outErr = "Unknown history record kind";
        return false;
    }

    editor::history::HistoryBatch planned{};
    const auto st = editor::history::planHistoryBatch(decoded, planned);
    if (st == editor::history::Status::NoOp) return true;
    if (st != editor::history::Status::Ok) {
        outErr = editor::history::statusMessage(st);
        return false;
    }
    if (!editor::history::encodeHistoryBatch(planned, out)) {
        outErr = "Failed to encode history batch";
        return false;
    }
    return true;
}

bool replayHistoryBatchFhb1(std::span<const u8> inSpan, bool inv, std::vector<u8>& out, std::string& outErr) {
    out.clear();
    if (inSpan.size() < 8u) { outErr = "Invalid history replay input"; return false; }
    const u8* inPtr = inSpan.data();
    const size_t inBytes = inSpan.size();
    size_t off = 0u;
    auto rdU8 = [&](u8& v) { if (off + 1u > inBytes) return false; v = inPtr[off++]; return true; };
    auto rdU32 = [&](u32& v) { if (off + 4u > inBytes) return false; std::memcpy(&v, inPtr + off, 4u); off += 4u; return true; };
    u32 blobLen = 0u, obsCount = 0u;
    if (!rdU32(blobLen) || !rdU32(obsCount) || blobLen > inBytes - off) {
        outErr = "Invalid history replay header";
        return false;
    }
    editor::history::HistoryBatch batch{};
    if (!editor::history::decodeHistoryBatch({inPtr + off, blobLen}, batch)) {
        outErr = "Invalid history batch blob";
        return false;
    }
    off += blobLen;
    while (off % 8u) {
        if (off >= inBytes || inPtr[off] != 0u) { outErr = "Invalid history replay alignment"; return false; }
        ++off;
    }

    struct ObsEntry {
        u8 kind = 0u;
        bool exists = false;
        u8 type = 0u;
        Guid128 guid{};
        std::string name;
    };
    if (static_cast<u64>(obsCount) * 24u > static_cast<u64>(inBytes - off)) {
        outErr = "Invalid history observation count";
        return false;
    }
    std::vector<ObsEntry> obs;
    obs.reserve(obsCount);
    for (u32 i = 0u; i < obsCount; ++i) {
        u8 okind = 0u, exists = 0u, otype = 0u, pad = 0u;
        u32 nlen = 0u;
        if (!rdU8(okind) || !rdU8(exists) || !rdU8(otype) || !rdU8(pad) ||
            pad != 0u || exists > 1u || !rdU32(nlen) || 16u > inBytes - off) {
            outErr = "Invalid history observation header";
            return false;
        }
        ObsEntry e{};
        e.kind = okind;
        e.exists = (exists != 0u);
        e.type = otype;
        e.guid = Guid128::fromWireBytes(inPtr + off);
        off += 16u;
        if (nlen > inBytes - off) { outErr = "Truncated history observation name"; return false; }
        e.name.assign(reinterpret_cast<const char*>(inPtr + off), nlen);
        off += nlen;
        while (off % 4u) {
            if (off >= inBytes || inPtr[off] != 0u) { outErr = "Invalid history observation padding"; return false; }
            ++off;
        }
        obs.push_back(std::move(e));
    }
    if (off != inBytes) { outErr = "Trailing bytes in history replay input"; return false; }

    auto findObs = [&](u8 kind, Guid128 guid) -> ObsEntry* {
        for (auto& e : obs) if (e.kind == kind && e.guid == guid) return &e;
        return nullptr;
    };

    out.reserve(64u + blobLen);
    appendU32(out, static_cast<u32>(batch.records.size()));
    appendU32(out, 0u);

    for (size_t idx = 0u; idx < batch.records.size(); ++idx) {
        const size_t ri = inv ? (batch.records.size() - 1u - idx) : idx;
        const auto& rec = batch.records[ri];
        u16 rkind = 0u;
        u16 rflags = 0u;
        std::vector<u8> body;

        if (const auto* se = std::get_if<editor::history::SelectionEdit>(&rec)) {
            rkind = static_cast<u16>(editor::history::RecordKind::Selection);
            const bool apply = inv ? ((se->modeFlags & editor::history::kSelApplyUndo) != 0u)
                                   : ((se->modeFlags & editor::history::kSelApplyRedo) != 0u);
            const auto& ordered = inv ? se->beforeOrdered : se->afterOrdered;
            const Guid128 primary = inv ? se->beforePrimary : se->afterPrimary;
            const u8 customMode = static_cast<u8>((se->modeFlags & editor::history::kSelWasCustomMask) >>
                                                  editor::history::kSelWasCustomShift);
            body.push_back(apply ? 1u : 0u);
            body.push_back(customMode);
            appendU16(body, 0u);
            appendU32(body, static_cast<u32>(ordered.size()));
            appendU32(body, static_cast<u32>(se->keys.size()));
            u8 gbuf[16];
            primary.toWireBytes(gbuf);
            appendRaw(body, gbuf, 16u);
            for (const auto& g : ordered) { g.toWireBytes(gbuf); appendRaw(body, gbuf, 16u); }
            for (const auto& k : se->keys) {
                k.owner.toWireBytes(gbuf);
                appendRaw(body, gbuf, 16u);
                appendI32(body, inv ? k.before : k.after);
            }
        } else if (const auto* ro = std::get_if<editor::history::RowOrderEdit>(&rec)) {
            rkind = static_cast<u16>(editor::history::RecordKind::RowOrder);
            u8 tf = 0u;
            if (ro->flags & editor::history::kRowOrderHasCustom) {
                tf |= 1u;
                const bool cv = inv ? ((ro->flags & editor::history::kRowOrderBeforeCustom) != 0u)
                                    : ((ro->flags & editor::history::kRowOrderAfterCustom) != 0u);
                if (cv) tf |= 2u;
            }
            if (ro->flags & editor::history::kRowOrderHasFold) {
                tf |= 4u;
                const bool fv = inv ? ((ro->flags & editor::history::kRowOrderBeforeFolded) != 0u)
                                    : ((ro->flags & editor::history::kRowOrderAfterFolded) != 0u);
                if (fv) tf |= 8u;
            }
            body.push_back(tf);
            body.push_back(0u);
            appendU16(body, 0u);
            appendU32(body, static_cast<u32>(ro->keys.size()));
            u8 gbuf[16];
            ro->foldOwner.toWireBytes(gbuf);
            appendRaw(body, gbuf, 16u);
            for (const auto& k : ro->keys) {
                k.owner.toWireBytes(gbuf);
                appendRaw(body, gbuf, 16u);
                appendI32(body, inv ? k.before : k.after);
            }
        } else if (const auto* pe = std::get_if<editor::history::ParamDeltaEdit>(&rec)) {
            rkind = static_cast<u16>(editor::history::RecordKind::ParamDelta);
            ObsEntry* ob = findObs(1u, pe->owner);
            editor::history::LiveParamState live{};
            if (ob) { live.exists = ob->exists; live.type = ob->type; live.name = ob->name; }
            editor::history::ParamTarget tgt{};
            const auto st = editor::history::resolveParamDelta(*pe, live, inv, tgt);
            if (st != editor::history::Status::Ok) { outErr = editor::history::statusMessage(st); return false; }
            if (ob) {
                ob->type = tgt.targetType;
                if (tgt.flags & editor::history::kParamHasName) ob->name.assign(tgt.name);
            }
            u8 gbuf[16];
            tgt.owner.toWireBytes(gbuf);
            appendRaw(body, gbuf, 16u);
            appendU32(body, tgt.flags);
            body.push_back(tgt.targetType);
            body.push_back(tgt.hasField ? 1u : 0u);
            appendU16(body, 0u);
            appendU32(body, static_cast<u32>(tgt.name.size()));
            appendU32(body, static_cast<u32>(tgt.paramsFv.size()));
            appendU32(body, static_cast<u32>(tgt.splineBlob.size()));
            appendRaw(body, tgt.name.data(), tgt.name.size());
            appendRaw(body, tgt.paramsFv.data(), tgt.paramsFv.size());
            appendRaw(body, tgt.splineBlob.data(), tgt.splineBlob.size());
            if (tgt.flags & editor::history::kParamHasFieldEntry) {
                appendU32(body, static_cast<u32>(tgt.fieldName.size()));
                appendRaw(body, tgt.fieldName.data(), tgt.fieldName.size());
                if (tgt.hasField) {
                    appendU32(body, static_cast<u32>(tgt.fieldKind.size()));
                    appendU32(body, static_cast<u32>(tgt.fieldStr.size()));
                    appendF64(body, tgt.fieldNum);
                    body.push_back(tgt.fieldBool ? 1u : 0u);
                    appendRaw(body, tgt.fieldKind.data(), tgt.fieldKind.size());
                    appendRaw(body, tgt.fieldStr.data(), tgt.fieldStr.size());
                }
            }
        } else if (const auto* me = std::get_if<editor::history::MaterialDeltaEdit>(&rec)) {
            rkind = static_cast<u16>(editor::history::RecordKind::MaterialDelta);
            rflags = static_cast<u16>(me->opKind);
            ObsEntry* ob = findObs(2u, me->targetGuid);
            editor::history::LiveMaterialState live{};
            if (ob) { live.exists = ob->exists; live.name = ob->name; }
            editor::history::MaterialTarget tgt{};
            const auto st = editor::history::resolveMaterialDelta(*me, live, inv, tgt);
            if (st != editor::history::Status::Ok) { outErr = editor::history::statusMessage(st); return false; }
            if (ob && tgt.opKind == editor::history::MaterialOpKind::Rename) ob->name.assign(tgt.name);
            u8 gbuf[16];
            body.push_back(static_cast<u8>(tgt.opKind));
            body.push_back((tgt.opKind == editor::history::MaterialOpKind::HiddenCards ? (tgt.hidden ? 1u : 0u)
                           : (tgt.hasSurface ? 1u : 0u)));
            appendU16(body, 0u);
            tgt.targetGuid.toWireBytes(gbuf);
            appendRaw(body, gbuf, 16u);
            switch (tgt.opKind) {
            case editor::history::MaterialOpKind::Rename:
                appendU32(body, static_cast<u32>(tgt.name.size()));
                appendRaw(body, tgt.name.data(), tgt.name.size());
                break;
            case editor::history::MaterialOpKind::AssignBase:
                tgt.matUid.toWireBytes(gbuf);
                appendRaw(body, gbuf, 16u);
                appendU32(body, tgt.matIdx);
                break;
            case editor::history::MaterialOpKind::HiddenCards:
                appendU32(body, static_cast<u32>(tgt.cardTextureUids.size()));
                for (const auto& g : tgt.cardTextureUids) { g.toWireBytes(gbuf); appendRaw(body, gbuf, 16u); }
                break;
            case editor::history::MaterialOpKind::NamedSurface:
                appendU32(body, static_cast<u32>(tgt.name.size()));
                appendU32(body, static_cast<u32>(tgt.cells.size()));
                appendU32(body, static_cast<u32>(tgt.cellKeys.size()));
                appendRaw(body, tgt.name.data(), tgt.name.size());
                for (u32 c : tgt.cells) appendU32(body, c);
                for (const auto& ck : tgt.cellKeys) { appendU32(body, static_cast<u32>(ck.size())); appendRaw(body, ck.data(), ck.size()); }
                break;
            }
        }
        appendU16(out, rkind);
        appendU16(out, rflags);
        appendU32(out, static_cast<u32>(body.size()));
        appendRaw(out, body.data(), body.size());
        appendPadAlign(out, 8u);
    }
    return true;
}

void appendBatchStepResult(std::vector<u8>& out,
                           const editor::ai_detail::BatchStepResult& res,
                           const WasmDocumentSession* doc = nullptr) {
    out.push_back(static_cast<u8>(res.kind));
    appendU32(out, res.index);
    appendStr(out, res.name);
    out.push_back(res.hasRefBinding ? 1u : 0u);
    appendU32(out, res.admission);
    out.push_back(res.atomic ? 1u : 0u);
    out.push_back(res.allOk ? 1u : 0u);
    out.push_back(res.reservationFailed ? 1u : 0u);
    appendStr(out, res.errorCode);
    appendStr(out, res.errorMessage);
    if (res.kind == editor::ai_detail::BatchStepResult::Kind::InvokeHost) {
        std::vector<u8> fv;
        hash::encodeFrameValue(res.resolvedArgs, fv);
        appendBytes(out, fv);
    } else if (res.kind == editor::ai_detail::BatchStepResult::Kind::Done) {
        std::vector<u8> fv;
        hash::encodeFrameValue(res.receipt, fv);
        appendBytes(out, fv);
    } else if (res.kind == editor::ai_detail::BatchStepResult::Kind::NeedHostEffects && doc != nullptr) {
        std::vector<u8> fde1Req;
        editor::ai_detail::HostEffectContext::encodeEnvelopeListFde1(doc->effectCtx.pendingRequests(), fde1Req);
        appendBytes(out, fde1Req);
    } else {
        appendU32(out, 0u);
    }
    if (res.kind == editor::ai_detail::BatchStepResult::Kind::NeedRollback) {
        out.push_back(1u);
        appendTransferStep(out, res.rollbackStep);
    } else {
        out.push_back(0u);
    }
}

void appendBatchTrailingDiff(std::vector<u8>& out, WasmDocumentSession& doc,
                             const editor::ai_detail::BatchStepResult& res) {
    if (res.kind == editor::ai_detail::BatchStepResult::Kind::Rejected ||
        res.kind == editor::ai_detail::BatchStepResult::Kind::NeedHostEffects) {
        return;
    }
    if (doc.scene.hasDirtyTransforms()) {
        JobSystem jobs(1);
        doc.scene.evaluateHierarchy(jobs);
    }
    const auto afterRevs = doc.captureRevisions();
    editor::ai_detail::DirtyDiff diff{};
    diff.entityCount = doc.scene.count();
    diff.revisions   = afterRevs;
    for (u32 bit = 0u; bit < 16u; ++bit) {
        if (afterRevs[bit] != doc.batchBeforeRevs[bit]) diff.dirtyMask |= (1u << bit);
    }
    bool structOverflow = false;
    doc.scene.drainDirtyEntitySlots(diff.dirtySlots, diff.dirtySlotOverflow);
    doc.scene.drainStructureDelta(diff.createdSlots, diff.deletedGuids, structOverflow);
    if (structOverflow) diff.dirtySlotOverflow = true;
    doc.batchBeforeRevs = afterRevs;

    std::vector<u8> fde1Post;
    editor::ai_detail::HostEffectContext::encodeEnvelopeListFde1(doc.effectCtx.postEffects(), fde1Post);
    std::vector<u8> fdd1;
    diff.encodeFdd1(fdd1);
    doc.effectCtx.clearPostEffects();
    if (res.kind == editor::ai_detail::BatchStepResult::Kind::Done) {
        doc.effectCtx.clearAll();
    }
    appendBytes(out, fde1Post);
    appendBytes(out, fdd1);
}

} // namespace

// Unified zero-JSON SceneStore::HistoryJournal<HistoryEntry> & HistoryHostLeaseOp ABI.
// Every response packet begins with "FHS1" + ok + errCode + errMsg and ends with
// u32 evictedCount + u64[evictedCount] drained from WasmDocumentSession::pendingEvictions.
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_history_v1(
    uint32_t handle, uint32_t op, uint32_t ptr, uint32_t len) {
    setLastError({});
    auto it = gDocSessions.find(handle);
    if (it == gDocSessions.end()) {
        setLastError("frame_wasm_doc_session_history_v1: invalid session handle");
        return 0u;
    }
    const auto* raw = reinterpret_cast<const u8*>(static_cast<uintptr_t>(ptr));
    if (len > 0u && (!raw || !readableRange(raw, len, 1u))) {
        setLastError("frame_wasm_doc_session_history_v1: unreadable payload");
        return 0u;
    }
    auto& doc = *it->second;
    HostByteReader r{raw, len, 0u};

    switch (op) {
    case 0u: { // ConfigureBudget
        HistoryBudgetConfig cfg{};
        u8 exact = 1u;
        if (!r.u64v(cfg.totalLimitBytes) || !r.u64v(cfg.uiLimitBytes) ||
            !r.u64v(cfg.uiSlotOverhead) || !r.u64v(cfg.hysteresisDenom) ||
            !r.u8v(exact) || r.pos != r.len) {
            setLastError("ConfigureBudget: malformed payload");
            return 0u;
        }
        cfg.exactHostLeaseBytes = (exact != 0u);
        doc.scene.configureHistoryBudget(cfg);
        auto out = makeHistoryHeader(true);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 1u: { // SetReservations
        u64 resB = 0u, extB = 0u;
        if (!r.u64v(resB) || !r.u64v(extB) || r.pos != r.len) {
            setLastError("SetReservations: malformed payload");
            return 0u;
        }
        doc.scene.setHostReservations(resB, extB);
        auto out = makeHistoryHeader(true);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 2u: { // Status
        if (r.pos != r.len) { setLastError("Status: unexpected payload"); return 0u; }
        auto out = makeHistoryHeader(true);
        appendU64(out, doc.scene.undoDepth());
        appendU64(out, doc.scene.redoDepth());
        appendStr(out, doc.scene.lastUndoLabel());
        appendStr(out, doc.scene.lastRedoLabel());
        appendU64(out, doc.scene.historyBytes());
        appendU64(out, doc.scene.historyUiBytes());
        appendU64(out, doc.scene.historyBudgetConfig().totalLimitBytes);
        appendU64(out, doc.scene.historyBudgetConfig().uiLimitBytes);
        appendU64(out, doc.scene.historyLastSerial());
        appendU64(out, doc.scene.historyPendingCount());
        out.push_back(doc.scene.inAtomicBatch() ? 1u : 0u);
        out.push_back(doc.scene.atomicBatchFailed() ? 1u : 0u);
        appendU64(out, doc.scene.keepRedoUiCount());
        appendU32(out, doc.scene.keepRedoUiEntryCount());
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 3u: { // CommitLease
        u32 kindU = 0u, flags = 0u;
        u64 approxB = 0u, uiB = 0u;
        std::string label;
        if (!r.u32v(kindU) || !r.u64v(approxB) || !r.u64v(uiB) || !r.u32v(flags) ||
            !r.str(label, 256u) || r.pos != r.len ||
            kindU < static_cast<u32>(HostLeaseKind::UiSnapshot) ||
            kindU > static_cast<u32>(HostLeaseKind::GeometryGpu)) {
            setLastError("CommitLease: malformed payload");
            return 0u;
        }
        const u64 leaseId = doc.scene.commitHostLease(
            static_cast<HostLeaseKind>(kindU), approxB, uiB, flags, std::move(label));
        auto out = makeHistoryHeader(true);
        appendU64(out, leaseId);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 4u: { // UpdateLeaseBytes
        u64 leaseId = 0u, approxB = 0u, uiB = 0u;
        u8 hasFlags = 0u;
        u32 flags = 0u;
        if (!r.u64v(leaseId) || !r.u64v(approxB) || !r.u64v(uiB) ||
            !r.u8v(hasFlags) || !r.u32v(flags) || r.pos != r.len) {
            setLastError("UpdateLeaseBytes: malformed payload");
            return 0u;
        }
        const bool ok = doc.scene.updateHostLeaseBytes(
            leaseId, approxB, uiB, hasFlags ? std::optional<u32>(flags) : std::nullopt);
        auto out = makeHistoryHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 5u: { // RetireLease
        u8 fromUndo = 1u;
        u64 leaseId = 0u;
        if (!r.u8v(fromUndo) || fromUndo > 1u || !r.u64v(leaseId) || r.pos != r.len) {
            setLastError("RetireLease: malformed payload");
            return 0u;
        }
        const bool ok = doc.scene.retireHostLeaseById(fromUndo != 0u, leaseId);
        auto out = makeHistoryHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 6u: { // ReserveArchive
        u64 neededB = 0u, pinnedId = 0u;
        u8 preserveRedo = 0u;
        if (!r.u64v(neededB) || !r.u8v(preserveRedo) || preserveRedo > 1u ||
            !r.u64v(pinnedId) || r.pos != r.len) {
            setLastError("ReserveArchive: malformed payload");
            return 0u;
        }
        const bool fits = doc.scene.reserveHostArchiveBytes(neededB, preserveRedo != 0u, pinnedId);
        auto out = makeHistoryHeader(true);
        out.push_back(fits ? 1u : 0u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 7u: { // DropRedo
        if (r.pos != r.len) { setLastError("DropRedo: unexpected payload"); return 0u; }
        const bool ok = doc.scene.dropRedoHistory();
        auto out = makeHistoryHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 8u: { // Clear
        if (r.pos != r.len) { setLastError("Clear: unexpected payload"); return 0u; }
        doc.scene.clearHistory();
        auto out = makeHistoryHeader(true);
        out.push_back(1u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 9u: { // JoinUiLeases
        u64 firstId = 0u;
        if (!r.u64v(firstId) || r.pos != r.len) {
            setLastError("JoinUiLeases: malformed payload");
            return 0u;
        }
        const bool ok = doc.scene.joinLastTwoUiLeases(firstId);
        auto out = makeHistoryHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 10u: { // Trim
        u32 keepU = 0u, keepR = 0u;
        u64 extB = 0u, resB = 0u;
        if (!r.u32v(keepU) || !r.u32v(keepR) || !r.u64v(extB) || !r.u64v(resB) || r.pos != r.len) {
            setLastError("Trim: malformed payload");
            return 0u;
        }
        doc.scene.trimHostHistory(keepU, keepR, extB, resB);
        auto out = makeHistoryHeader(true);
        out.push_back(1u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 11u: { // AdmitTransfer
        u8 isUndo = 1u;
        u64 incomingUi = 0u, fixedB = 0u;
        if (!r.u8v(isUndo) || isUndo > 1u || !r.u64v(incomingUi) || !r.u64v(fixedB) || r.pos != r.len) {
            setLastError("AdmitTransfer: malformed payload");
            return 0u;
        }
        const bool ok = doc.scene.admitHostTransfer(isUndo != 0u, incomingUi, fixedB);
        auto out = makeHistoryHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 12u: { // BeginTransfer
        u8 isUndo = 1u;
        if (!r.u8v(isUndo) || isUndo > 1u || r.pos != r.len) {
            setLastError("BeginTransfer: malformed payload");
            return 0u;
        }
        const auto tr = doc.scene.beginTransfer(isUndo != 0u);
        auto out = makeHistoryHeader(true);
        appendTransferStep(out, tr);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 13u: { // StepTransfer
        u8 hostOk = 1u, hasUpd = 0u;
        HistoryHostLeaseOp upd{};
        std::string hostErr;
        if (!r.u8v(hostOk) || hostOk > 1u || !r.u8v(hasUpd) || hasUpd > 1u ||
            (hasUpd && !readLeaseOp(r, upd)) || !r.str(hostErr, 65536u) || r.pos != r.len) {
            setLastError("StepTransfer: malformed payload");
            return 0u;
        }
        const auto tr = doc.scene.stepTransfer(
            hostOk != 0u, hasUpd ? std::optional<HistoryHostLeaseOp>(upd) : std::nullopt, std::move(hostErr));
        auto out = makeHistoryHeader(true);
        appendTransferStep(out, tr);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 14u: { // CancelTransfer
        if (r.pos != r.len) { setLastError("CancelTransfer: unexpected payload"); return 0u; }
        doc.scene.cancelTransfer();
        auto out = makeHistoryHeader(true);
        out.push_back(1u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 15u: { // PackHistoryBatch
        u32 kind = 0u;
        std::span<const u8> body;
        if (!r.u32v(kind) || !r.bytes(body, 64u * 1024u * 1024u) || r.pos != r.len) {
            setLastError("PackHistoryBatch: malformed payload");
            return 0u;
        }
        std::vector<u8> packed;
        std::string err;
        if (!packHistoryBatchFhb1(kind, body, packed, err)) {
            auto out = makeHistoryHeader(false, "INVALID_ARGUMENT", err);
            appendPendingEvictions(out, doc);
            return storeBytesResult(std::move(out));
        }
        auto out = makeHistoryHeader(true);
        appendBytes(out, packed);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 16u: { // ReplayHistoryBatch
        u8 inv = 0u;
        std::span<const u8> body;
        if (!r.u8v(inv) || inv > 1u || !r.bytes(body, 64u * 1024u * 1024u) || r.pos != r.len) {
            setLastError("ReplayHistoryBatch: malformed payload");
            return 0u;
        }
        std::vector<u8> resolved;
        std::string err;
        if (!replayHistoryBatchFhb1(body, inv != 0u, resolved, err)) {
            auto out = makeHistoryHeader(false, "HISTORY_CONFLICT", err);
            appendPendingEvictions(out, doc);
            return storeBytesResult(std::move(out));
        }
        auto out = makeHistoryHeader(true);
        appendBytes(out, resolved);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 17u: { // BeginAtomic
        u32 calls = 0u;
        u64 extraReserve = 0u;
        if (!r.u32v(calls) || !r.u64v(extraReserve) || r.pos != r.len) {
            setLastError("BeginAtomic: malformed payload");
            return 0u;
        }
        const u64 limit = doc.scene.historyBudgetConfig().totalLimitBytes;
        const bool room = (limit == UINT64_MAX) || (extraReserve <= limit && doc.scene.historyBytes() <= limit - extraReserve);
        const bool ok = (calls > 0u) && room && doc.scene.beginAtomicBatch(calls, limit);
        auto out = makeHistoryHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 18u: { // CommitAtomic
        u64 scratch = 0u;
        if (r.pos < r.len && (!r.u64v(scratch) || r.pos != r.len)) {
            setLastError("CommitAtomic: malformed payload");
            return 0u;
        }
        const u64 pendCount = doc.scene.historyPendingCount();
        const u64 limit = doc.scene.historyBudgetConfig().totalLimitBytes;
        const bool room = (limit == UINT64_MAX) || (scratch <= limit && doc.scene.historyBytes() <= limit - scratch);
        const bool ok = room && doc.scene.commitAtomicBatch();
        auto out = makeHistoryHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendU64(out, pendCount);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 19u: { // BeginAtomicRollback
        if (r.pos != r.len) { setLastError("BeginAtomicRollback: unexpected payload"); return 0u; }
        const auto tr = doc.scene.beginAtomicRollback();
        auto out = makeHistoryHeader(true);
        appendTransferStep(out, tr);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 20u: { // CancelAtomic
        if (r.pos != r.len) { setLastError("CancelAtomic: unexpected payload"); return 0u; }
        const bool ok = doc.scene.cancelAtomicBatch();
        auto out = makeHistoryHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 21u: { // MarkAtomicFailed
        if (r.pos != r.len) { setLastError("MarkAtomicFailed: unexpected payload"); return 0u; }
        doc.scene.markAtomicBatchFailed();
        auto out = makeHistoryHeader(true);
        out.push_back(1u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 22u: { // PeekBranchLeases
        u8 branchKind = 1u; // 1=undo, 0=redo, 2=pending
        if (!r.u8v(branchKind) || branchKind > 2u || r.pos != r.len) {
            setLastError("PeekBranchLeases: malformed payload");
            return 0u;
        }
        const auto& vec = (branchKind == 2u) ? doc.scene.historyPending()
                                             : doc.scene.historyBranch(branchKind == 1u);
        struct Row { u64 leaseId; u32 kind; u64 approx; u64 ui; u64 seq; };
        std::vector<Row> rows;
        for (const auto& e : vec) {
            for (const auto& opv : e.ops) {
                if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&opv)) {
                    rows.push_back({hl->leaseId, static_cast<u32>(hl->kind), hl->approxBytes, hl->uiBytes, e.seq});
                }
            }
        }
        auto out = makeHistoryHeader(true);
        appendU32(out, static_cast<u32>(rows.size()));
        for (const auto& row : rows) {
            appendU64(out, row.leaseId);
            appendU32(out, row.kind);
            appendU64(out, row.approx);
            appendU64(out, row.ui);
            appendU64(out, row.seq);
        }
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    default:
        setLastError("frame_wasm_doc_session_history_v1: unsupported op");
        return 0u;
    }
}

// Unified zero-JSON BatchSession ABI for WasmDocumentSession.
// Response packet begins with "FBS1" + ok + errCode + errMsg and ends with pending evictions.
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_batch_v1(
    uint32_t handle, uint32_t op, uint32_t ptr, uint32_t len) {
    setLastError({});
    auto it = gDocSessions.find(handle);
    if (it == gDocSessions.end()) {
        setLastError("frame_wasm_doc_session_batch_v1: invalid session handle");
        return 0u;
    }
    const auto* raw = reinterpret_cast<const u8*>(static_cast<uintptr_t>(ptr));
    if (len > 0u && (!raw || !readableRange(raw, len, 1u))) {
        setLastError("frame_wasm_doc_session_batch_v1: unreadable payload");
        return 0u;
    }
    auto& doc = *it->second;
    HostByteReader r{raw, len, 0u};

    switch (op) {
    case 0u: { // Begin
        u8 stopOnError = 1u, atomic = 0u, hostSteps = 1u;
        std::span<const u8> cmdsFv;
        if (!r.u8v(stopOnError) || !r.u8v(atomic) || !r.u8v(hostSteps) ||
            !r.bytes(cmdsFv, 32u * 1024u * 1024u)) {
            setLastError("BatchBegin: malformed payload");
            return 0u;
        }
        std::shared_ptr<std::unordered_set<std::string>> forceHostSet;
        if (r.pos < r.len) {
            u32 forceCount = 0u;
            if (!r.u32v(forceCount) || forceCount > 512u) {
                setLastError("BatchBegin: invalid forceHost count");
                return 0u;
            }
            if (forceCount > 0u) {
                forceHostSet = std::make_shared<std::unordered_set<std::string>>();
                forceHostSet->reserve(forceCount);
                for (u32 i = 0u; i < forceCount; ++i) {
                    std::string nm;
                    if (!r.str(nm, 256u)) {
                        setLastError("BatchBegin: malformed forceHost name");
                        return 0u;
                    }
                    forceHostSet->insert(std::move(nm));
                }
            }
        }
        if (r.pos != r.len) {
            setLastError("BatchBegin: trailing bytes");
            return 0u;
        }
        hash::FrameValue cmds{};
        if (!cmdsFv.empty()) {
            if (!hash::decodeFrameValue(cmdsFv, cmds)) {
                setLastError("BatchBegin: corrupt FrameValue commands");
                return 0u;
            }
            hash::normalizeNumericKindsToDouble(cmds);
        }
        doc.effectCtx.clearAll();
        {
            std::vector<u32> discardSlots;
            std::vector<Guid128> discardDel;
            bool discardOv = false;
            doc.scene.drainDirtyEntitySlots(discardSlots, discardOv);
            doc.scene.drainStructureDelta(discardSlots, discardDel, discardOv);
        }
        doc.batchBeforeRevs = doc.captureRevisions();
        std::function<bool(std::string_view)> forceFn;
        if (forceHostSet && !forceHostSet->empty()) {
            forceFn = [forceHostSet](std::string_view name) {
                return forceHostSet->contains(std::string(name));
            };
        }
        const auto res = doc.batchSession.begin(
            std::move(cmds), stopOnError != 0u, atomic != 0u, doc.bus, doc.scene, false,
            hostSteps != 0u, &doc.effectCtx, std::move(forceFn));
        auto out = makeBatchHeader(true);
        appendBatchStepResult(out, res, &doc);
        appendPendingEvictions(out, doc);
        appendBatchTrailingDiff(out, doc, res);
        return storeBytesResult(std::move(out));
    }
    case 1u: { // StepHostReply
        u8 replyOk = 0u, errComp = 0u, hasErrRec = 0u;
        std::span<const u8> resFv, errRecFv;
        std::string errCode, errMsg;
        if (!r.u8v(replyOk) || !r.bytes(resFv, 32u * 1024u * 1024u) ||
            !r.str(errCode, 256u) || !r.str(errMsg, 1024u * 1024u) ||
            !r.u8v(errComp) || !r.u8v(hasErrRec) ||
            !r.bytes(errRecFv, 32u * 1024u * 1024u) || r.pos != r.len) {
            setLastError("BatchStepHostReply: malformed payload");
            return 0u;
        }
        editor::ai_detail::BatchHostReply rep{};
        rep.ok             = (replyOk != 0u);
        rep.errorCode      = std::move(errCode);
        rep.errorMessage   = std::move(errMsg);
        rep.errorCompleted = (errComp != 0u);
        rep.hasErrorReceipt = (hasErrRec != 0u);
        if (!resFv.empty()) {
            if (!hash::decodeFrameValue(resFv, rep.result)) {
                setLastError("BatchStepHostReply: corrupt result FrameValue");
                return 0u;
            }
            hash::normalizeNumericKindsToDouble(rep.result);
        }
        if (rep.hasErrorReceipt && !errRecFv.empty()) {
            if (!hash::decodeFrameValue(errRecFv, rep.errorReceipt)) {
                setLastError("BatchStepHostReply: corrupt error receipt FrameValue");
                return 0u;
            }
            hash::normalizeNumericKindsToDouble(rep.errorReceipt);
        }
        const auto res = doc.batchSession.stepHostReply(rep);
        auto out = makeBatchHeader(true);
        appendBatchStepResult(out, res, &doc);
        appendPendingEvictions(out, doc);
        appendBatchTrailingDiff(out, doc, res);
        return storeBytesResult(std::move(out));
    }
    case 2u: { // StepRollback
        u8 hostOk = 1u;
        std::string hostErr;
        if (!r.u8v(hostOk) || !r.str(hostErr, 65536u) || r.pos != r.len) {
            setLastError("BatchStepRollback: malformed payload");
            return 0u;
        }
        const auto res = doc.batchSession.stepRollback(hostOk != 0u, std::move(hostErr));
        auto out = makeBatchHeader(true);
        appendBatchStepResult(out, res, &doc);
        appendPendingEvictions(out, doc);
        appendBatchTrailingDiff(out, doc, res);
        return storeBytesResult(std::move(out));
    }
    case 3u: { // Abort
        if (r.pos != r.len) { setLastError("BatchAbort: unexpected payload"); return 0u; }
        doc.batchSession.abort();
        doc.effectCtx.clearAll();
        auto out = makeBatchHeader(true);
        out.push_back(1u);
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 4u: { // CheckPreflight (stateless validation on a scratch BatchSession without opening a live ticket)
        u8 atomic = 0u;
        std::span<const u8> cmdsFv;
        if (!r.u8v(atomic) || !r.bytes(cmdsFv, 32u * 1024u * 1024u) || r.pos != r.len) {
            setLastError("BatchCheckPreflight: malformed payload");
            return 0u;
        }
        hash::FrameValue cmds{};
        if (!cmdsFv.empty()) {
            if (!hash::decodeFrameValue(cmdsFv, cmds)) {
                setLastError("BatchCheckPreflight: corrupt FrameValue commands");
                return 0u;
            }
            hash::normalizeNumericKindsToDouble(cmds);
        }
        // Run preflight via a temporary BatchSession on a lightweight scratch bus/scene
        // so live session tickets and history remain untouched.
        SceneStore scratchScene;
        editor::CommandBus scratchBus;
        editor::ai_detail::BatchSession scratchBatch;
        const auto res = scratchBatch.begin(std::move(cmds), true, atomic != 0u, scratchBus, scratchScene, false, true);
        const bool ok = (res.kind != editor::ai_detail::BatchStepResult::Kind::Rejected);
        scratchBatch.abort();
        auto out = makeBatchHeader(true);
        out.push_back(ok ? 1u : 0u);
        appendStr(out, ok ? std::string_view{} : std::string_view(res.errorMessage));
        appendPendingEvictions(out, doc);
        return storeBytesResult(std::move(out));
    }
    case 5u: { // ResumeHostEffects (FDR1 packet)
        u32 execId = 0u;
        std::vector<editor::ai_detail::HostEffectReply> replies;
        if (!editor::ai_detail::HostEffectContext::decodeRepliesFdr1(std::span<const u8>(raw, len), execId, replies)) {
            setLastError("BatchResumeHostEffects: malformed FDR1 payload");
            return 0u;
        }
        for (auto& rep : replies) doc.effectCtx.storeReply(std::move(rep));
        const auto res = doc.batchSession.resumeHostEffects();
        auto out = makeBatchHeader(true);
        appendBatchStepResult(out, res, &doc);
        appendPendingEvictions(out, doc);
        appendBatchTrailingDiff(out, doc, res);
        return storeBytesResult(std::move(out));
    }
    default:
        setLastError("frame_wasm_doc_session_batch_v1: unsupported op");
        return 0u;
    }
}

namespace {

struct alignas(8) WasmSceneViewsHeader {
    u32 entityCount;
    u32 selectedCount;
    u32 meshMetaCount;
    u32 sceneFrameStrideBytes;
    u32 entityIdsPtr;
    u32 guidsPtr;
    u32 kindsPtr;
    u32 parentSlotsPtr;
    u32 flagsPtr;
    u32 meshIndicesPtr;
    u32 materialIdsPtr;
    u32 worldFramesPtr;
    u32 localSpheresPtr;
    u32 siblingOrdersPtr;
    u32 selectedListPtr;
    u32 hostMeshMetaPtr;
    u64 structureRevision;
    u64 transformRevision;
};
static_assert(sizeof(WasmSceneViewsHeader) == 80);
static_assert(std::is_trivially_copyable_v<WasmSceneViewsHeader>);

u32 ptrToWasmU32(const void* p) noexcept {
    return static_cast<u32>(reinterpret_cast<uintptr_t>(p));
}

std::vector<u8> encodeFds2Done(WasmDocumentSession& doc,
                               bool ok,
                               std::string_view errCode,
                               std::string_view errMsg,
                               const std::shared_ptr<editor::reply::Data>& capture,
                               const editor::ai_detail::SessionRevisions& beforeRevs) {
    // Evaluate dirty hierarchy transforms once before projecting DirtyDiff.
    if (doc.scene.hasDirtyTransforms()) {
        JobSystem jobs(1);
        doc.scene.evaluateHierarchy(jobs);
    }

    const auto afterRevs = doc.captureRevisions();
    editor::ai_detail::DirtyDiff diff{};
    diff.entityCount = doc.scene.count();
    diff.revisions   = afterRevs;
    for (u32 bit = 0u; bit < 16u; ++bit) {
        if (afterRevs[bit] != beforeRevs[bit]) diff.dirtyMask |= (1u << bit);
    }
    bool structOverflow = false;
    doc.scene.drainDirtyEntitySlots(diff.dirtySlots, diff.dirtySlotOverflow);
    doc.scene.drainStructureDelta(diff.createdSlots, diff.deletedGuids, structOverflow);
    if (structOverflow) diff.dirtySlotOverflow = true;

    std::vector<u8> fde1Post;
    editor::ai_detail::HostEffectContext::encodeEnvelopeListFde1(doc.effectCtx.postEffects(), fde1Post);
    std::vector<u8> fdd1;
    diff.encodeFdd1(fdd1);
    doc.effectCtx.clearAll();

    std::vector<u8> out;
    out.reserve(256u + fde1Post.size() + fdd1.size());
    out.push_back('F');
    out.push_back('D');
    out.push_back('S');
    out.push_back('2');
    out.push_back(0u); // StepStatus::Done
    appendU32(out, 0u); // execId = 0
    out.push_back(ok ? 1u : 0u);
    appendStr(out, ok ? std::string_view{} : errCode);
    appendStr(out, ok ? std::string_view{} : errMsg);
    if (capture) {
        std::vector<u8> fvOut;
        hash::encodeFrameValue(capture->take(), fvOut);
        out.push_back(1u);
        appendBytes(out, fvOut);
    } else {
        out.push_back(0u);
        appendU32(out, 0u);
    }
    appendBytes(out, fde1Post);
    appendBytes(out, fdd1);
    appendPendingEvictions(out, doc);
    return out;
}

std::vector<u8> encodeFds2NeedHostEffects(WasmDocumentSession& doc, u32 execId) {
    std::vector<u8> fde1Req;
    editor::ai_detail::HostEffectContext::encodeEnvelopeListFde1(doc.effectCtx.pendingRequests(), fde1Req);
    std::vector<u8> out;
    out.reserve(32u + fde1Req.size());
    out.push_back('F');
    out.push_back('D');
    out.push_back('S');
    out.push_back('2');
    out.push_back(1u); // StepStatus::NeedHostEffects
    appendU32(out, execId);
    appendBytes(out, fde1Req);
    return out;
}

std::vector<u8> encodeFds2Aborted(WasmDocumentSession& doc) {
    std::vector<u8> out;
    out.reserve(16u);
    out.push_back('F');
    out.push_back('D');
    out.push_back('S');
    out.push_back('2');
    out.push_back(2u); // StepStatus::Aborted
    appendU32(out, 0u);
    appendPendingEvictions(out, doc);
    return out;
}

std::vector<u8> runActiveExecRound(WasmDocumentSession& doc) {
    auto& ex = doc.exec;
    ++ex.rounds;
    if (ex.rounds > editor::ai_detail::HostEffectContext::kMaxExecRounds) {
        const auto beforeRevs = ex.beforeRevs;
        doc.abortActiveExec();
        return encodeFds2Done(doc, false, "COMMAND_FAILED", "Host effect round limit exceeded", nullptr, beforeRevs);
    }

    doc.effectCtx.beginRound();
    std::shared_ptr<editor::reply::Data> capture;
    editor::LocalCallStatus local{};
    local.capture = &capture;
    local.ticket  = ex.heldTicket != 0u ? ex.heldTicket : doc.bus.service.activeTicket();
    (void)editor::ai_detail::executeCommand(ex.cmdName, &ex.argsVal, doc.bus, doc.scene, &local);

    if (!local.ok && editor::isSuspendForHostEffects(local.errorCode) && doc.effectCtx.hasPendingRequests()) {
        return encodeFds2NeedHostEffects(doc, ex.execId);
    }

    const bool ok = local.ok;
    const std::string errCode = ok ? std::string{} : std::string(local.errorCode ? local.errorCode : "COMMAND_FAILED");
    const std::string errMsg  = ok ? std::string{} : local.errorMessage;
    const auto beforeRevs = ex.beforeRevs;
    if (ex.heldTicket != 0u) {
        doc.bus.service.step(ex.heldTicket, ok);
        doc.bus.service.close(ex.heldTicket);
        ex.heldTicket = 0u;
    }
    ex.active = false;
    ex.execId = 0u;
    ex.rounds = 0u;
    ex.cmdName.clear();
    ex.argsVal = hash::FrameValue::makeObject();
    return encodeFds2Done(doc, ok, errCode, errMsg, capture, beforeRevs);
}

} // namespace

// Resumable -fno-exceptions stepped command execution ABI with HostEffectQueue & DirtyDiff.
// Ops:
//   0 = Begin  (str cmdName + bytes argsFrameValue -> FDS2)
//   1 = Resume (FDR1 packet: execId + replies[] -> FDS2)
//   2 = Abort  (u32 execId -> FDS2 Aborted)
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_exec_v1(
    uint32_t handle, uint32_t op, uint32_t ptr, uint32_t len) {
    setLastError({});
    auto it = gDocSessions.find(handle);
    if (it == gDocSessions.end()) {
        setLastError("frame_wasm_doc_session_exec_v1: invalid session handle");
        return 0u;
    }
    const auto* raw = reinterpret_cast<const u8*>(static_cast<uintptr_t>(ptr));
    if (len > 0u && (!raw || !readableRange(raw, len, 1u))) {
        setLastError("frame_wasm_doc_session_exec_v1: unreadable payload");
        return 0u;
    }
    auto& doc = *it->second;
    HostByteReader r{raw, len, 0u};

    switch (op) {
    case 0u: { // Begin
        std::string cmdName;
        std::span<const u8> argsFv;
        if (!r.str(cmdName, 256u) || cmdName.empty() || !r.bytes(argsFv, 32u * 1024u * 1024u) || r.pos != r.len) {
            setLastError("ExecBegin: malformed payload");
            return 0u;
        }
        hash::FrameValue argsVal = hash::FrameValue::makeObject();
        if (!argsFv.empty()) {
            if (!hash::decodeFrameValue(argsFv, argsVal)) {
                setLastError("ExecBegin: corrupt FrameValue args");
                return 0u;
            }
            hash::normalizeNumericKindsToDouble(argsVal);
        }
        if (doc.exec.active) {
            const auto revs = doc.captureRevisions();
            return storeBytesResult(encodeFds2Done(doc, false, "BUSY", editor::CommandService::busyMessage, nullptr, revs));
        }
        doc.effectCtx.clearAll();
        {
            std::vector<u32> discardSlots;
            std::vector<Guid128> discardDel;
            bool discardOv = false;
            doc.scene.drainDirtyEntitySlots(discardSlots, discardOv);
            doc.scene.drainStructureDelta(discardSlots, discardDel, discardOv);
        }

        // Open a held CommandService ticket once for managed commands when not already inside a batch ticket.
        u32 heldTicket = 0u;
        const auto* spec = editor::publicCommand(cmdName);
        const bool managed = spec && !spec->has(editor::command::Coordination) && spec->operation != editor::Operation::Batch;
        if (managed && doc.bus.service.activeTicket() == 0u) {
            bool closeView = false;
            if (spec->has(editor::command::CloseView) && argsVal.kind == hash::FrameValue::Kind::Object) {
                if (const auto* act = argsVal.findKey("action"); act && act->kind == hash::FrameValue::Kind::String && act->strVal == "close") {
                    closeView = true;
                }
            }
            heldTicket = doc.bus.service.open(spec->operation, 1u, false, false, doc.bus.busy(), closeView);
            if (heldTicket == 0u) {
                const auto revs = doc.captureRevisions();
                return storeBytesResult(encodeFds2Done(doc, false, "BUSY", editor::CommandService::busyMessage, nullptr, revs));
            }
        }

        doc.exec.active      = true;
        doc.exec.execId      = doc.nextExecId++;
        if (doc.exec.execId == 0u) doc.exec.execId = doc.nextExecId++;
        doc.exec.rounds      = 0u;
        doc.exec.heldTicket  = heldTicket;
        doc.exec.cmdName     = std::move(cmdName);
        doc.exec.argsVal     = std::move(argsVal);
        doc.exec.beforeRevs  = doc.captureRevisions();
        return storeBytesResult(runActiveExecRound(doc));
    }

    case 1u: { // Resume
        u32 execId = 0u;
        std::vector<editor::ai_detail::HostEffectReply> replies;
        if (!editor::ai_detail::HostEffectContext::decodeRepliesFdr1(std::span<const u8>(raw, len), execId, replies)) {
            setLastError("ExecResume: malformed FDR1 payload");
            return 0u;
        }
        if (!doc.exec.active || doc.exec.execId != execId) {
            setLastError("ExecResume: no matching suspended execution");
            return 0u;
        }
        for (auto& rep : replies) doc.effectCtx.storeReply(std::move(rep));
        return storeBytesResult(runActiveExecRound(doc));
    }

    case 2u: { // Abort
        u32 execId = 0u;
        if (len >= 4u) {
            if (!r.u32v(execId) || r.pos != r.len) {
                setLastError("ExecAbort: malformed payload");
                return 0u;
            }
        }
        if (doc.exec.active && (execId == 0u || doc.exec.execId == execId)) {
            doc.abortActiveExec();
        }
        return storeBytesResult(encodeFds2Aborted(doc));
    }

    default:
        setLastError("frame_wasm_doc_session_exec_v1: unsupported op");
        return 0u;
    }
}

// Batch-sync host GPU mesh metadata (88B POD HostMeshMeta + optional localOrigin + palette)
// into SceneStore without storing any vertex or index mirror in WASM RAM.
// Ops:
//   0 = UpsertBatch (u32 count + [u32 meshIndex, HostMeshMeta(88B), u8 hasOrigin, (f64[3])?, u32 palCount, u32[palCount]]*)
//   1 = ReleaseBatch (u32 count + u32[count])
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_mesh_meta_v1(
    uint32_t handle, uint32_t op, uint32_t ptr, uint32_t len) {
    setLastError({});
    auto it = gDocSessions.find(handle);
    if (it == gDocSessions.end()) {
        setLastError("frame_wasm_doc_session_mesh_meta_v1: invalid session handle");
        return 0u;
    }
    const auto* raw = reinterpret_cast<const u8*>(static_cast<uintptr_t>(ptr));
    if (len > 0u && (!raw || !readableRange(raw, len, 1u))) {
        setLastError("frame_wasm_doc_session_mesh_meta_v1: unreadable payload");
        return 0u;
    }
    auto& doc = *it->second;
    HostByteReader r{raw, len, 0u};

    if (op == 0u) {
        u32 count = 0u;
        if (!r.u32v(count) || count > 262144u) {
            setLastError("MeshMetaUpsert: invalid count");
            return 0u;
        }
        std::vector<u32> assignedSlots;
        assignedSlots.reserve(count);
        for (u32 i = 0u; i < count; ++i) {
            u32 meshIndex = kInvalidU32;
            if (!r.u32v(meshIndex) || !r.rem(sizeof(HostMeshMeta))) {
                setLastError("MeshMetaUpsert: truncated meta record");
                return 0u;
            }
            HostMeshMeta meta{};
            std::memcpy(&meta, r.ptr + r.pos, sizeof(HostMeshMeta));
            r.pos += sizeof(HostMeshMeta);
            u8 hasOrigin = 0u;
            Vec3d origin{0.0, 0.0, 0.0};
            if (!r.u8v(hasOrigin)) {
                setLastError("MeshMetaUpsert: truncated origin flag");
                return 0u;
            }
            if (hasOrigin != 0u) {
                if (!r.f64v(origin.x) || !r.f64v(origin.y) || !r.f64v(origin.z)) {
                    setLastError("MeshMetaUpsert: truncated localOrigin");
                    return 0u;
                }
            }
            u32 palCount = 0u;
            if (!r.u32v(palCount) || palCount > 65536u || !r.rem(static_cast<size_t>(palCount) * 4u)) {
                setLastError("MeshMetaUpsert: invalid palette");
                return 0u;
            }
            std::vector<u32> palette(palCount);
            if (palCount > 0u) {
                std::memcpy(palette.data(), r.ptr + r.pos, static_cast<size_t>(palCount) * 4u);
                r.pos += static_cast<size_t>(palCount) * 4u;
            }
            if (meshIndex == kInvalidU32) {
                meshIndex = doc.scene.allocHostMeshSlot(meta, palette, hasOrigin ? &origin : nullptr);
            } else {
                doc.scene.setHostMeshMeta(meshIndex, meta, hasOrigin ? &origin : nullptr);
                doc.scene.setHostMeshPalette(meshIndex, std::move(palette));
            }
            assignedSlots.push_back(meshIndex);
        }
        if (r.pos != r.len) {
            setLastError("MeshMetaUpsert: trailing bytes");
            return 0u;
        }
        std::vector<u8> out;
        out.reserve(12u + assignedSlots.size() * 4u);
        out.push_back('F'); out.push_back('D'); out.push_back('M'); out.push_back('1');
        appendU32(out, static_cast<u32>(assignedSlots.size()));
        if (!assignedSlots.empty()) appendRaw(out, assignedSlots.data(), assignedSlots.size() * 4u);
        return storeBytesResult(std::move(out));
    }

    if (op == 1u) {
        u32 count = 0u;
        if (!r.u32v(count) || count > 262144u || !r.rem(static_cast<size_t>(count) * 4u) ||
            r.pos + static_cast<size_t>(count) * 4u != r.len) {
            setLastError("MeshMetaRelease: invalid payload");
            return 0u;
        }
        for (u32 i = 0u; i < count; ++i) {
            u32 mi = kInvalidU32;
            (void)r.u32v(mi);
            doc.scene.releaseHostMeshSlot(mi);
        }
        std::vector<u8> out{'F', 'D', 'M', '1', 0u, 0u, 0u, 0u};
        return storeBytesResult(std::move(out));
    }

    setLastError("frame_wasm_doc_session_mesh_meta_v1: unsupported op");
    return 0u;
}

// Writes 80-byte zero-copy linear-memory typed-array view header into caller memory.
FRAME_WASM_EXPORT uint32_t frame_wasm_doc_session_views_v1(uint32_t handle, uint32_t outHeaderPtr) {
    setLastError({});
    auto it = gDocSessions.find(handle);
    if (it == gDocSessions.end()) {
        setLastError("frame_wasm_doc_session_views_v1: invalid session handle");
        return 0u;
    }
    auto* dst = reinterpret_cast<WasmSceneViewsHeader*>(static_cast<uintptr_t>(outHeaderPtr));
    if (!dst || !readableRange(dst, sizeof(WasmSceneViewsHeader), 8u)) {
        setLastError("frame_wasm_doc_session_views_v1: invalid outHeaderPtr");
        return 0u;
    }
    const auto& s = it->second->scene;
    WasmSceneViewsHeader hdr{};
    hdr.entityCount           = s.count();
    hdr.selectedCount         = static_cast<u32>(s.selectionOrder().size());
    hdr.meshMetaCount         = static_cast<u32>(s.hostMeshMetas().size());
    hdr.sceneFrameStrideBytes = static_cast<u32>(sizeof(SceneFrame));
    hdr.entityIdsPtr          = s.entityIds().empty()     ? 0u : ptrToWasmU32(s.entityIds().data());
    hdr.guidsPtr              = s.guids().empty()         ? 0u : ptrToWasmU32(s.guids().data());
    hdr.kindsPtr              = s.kinds().empty()         ? 0u : ptrToWasmU32(s.kinds().data());
    hdr.parentSlotsPtr        = s.parentSlots().empty()   ? 0u : ptrToWasmU32(s.parentSlots().data());
    hdr.flagsPtr              = s.flags().empty()         ? 0u : ptrToWasmU32(s.flags().data());
    hdr.meshIndicesPtr        = s.meshIndices().empty()   ? 0u : ptrToWasmU32(s.meshIndices().data());
    hdr.materialIdsPtr        = s.materialIds().empty()   ? 0u : ptrToWasmU32(s.materialIds().data());
    hdr.worldFramesPtr        = s.worldFrames().empty()   ? 0u : ptrToWasmU32(s.worldFrames().data());
    hdr.localSpheresPtr       = s.localSpheres().empty()  ? 0u : ptrToWasmU32(s.localSpheres().data());
    hdr.siblingOrdersPtr      = s.siblingOrders().empty() ? 0u : ptrToWasmU32(s.siblingOrders().data());
    hdr.selectedListPtr       = s.selectionOrder().empty()? 0u : ptrToWasmU32(s.selectionOrder().data());
    hdr.hostMeshMetaPtr       = s.hostMeshMetas().empty() ? 0u : ptrToWasmU32(s.hostMeshMetas().data());
    hdr.structureRevision     = s.structureRevision();
    hdr.transformRevision     = s.transformRevision();
    std::memcpy(dst, &hdr, sizeof(hdr));
    return 1u;
}
