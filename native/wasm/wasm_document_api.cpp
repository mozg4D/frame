#include "frame_wasm_abi.hpp"

#include "core/frame_value.hpp"
#include "editor/author_contract.hpp"
#include "editor/collab_contract.hpp"
#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/frame_ai_internal.hpp"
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
    SceneStore                                      scene;
    editor::CommandBus                              bus;
    editor::PluginHost                              plugins;
    std::shared_ptr<editor::ai_detail::FrameAiSessionState> state;
    std::vector<std::pair<Guid128, Guid128>>        lastOwnersSnapshot;
    u32                                             lastOwnersEntityCount = 0u;
    bool                                            hasOwnersSnapshot = false;
    bool                                            hasSyncedStamp = false;

    WasmDocumentSession() : state(std::make_shared<editor::ai_detail::FrameAiSessionState>()) {
        // Single GPUDevice contract: canonicalMeshesMut_ remains nullptr (no CPU polygon mirror).
        editor::HostViewportAccessor viewport{};
        state->fileRuntime = editor::createDefaultHostFileRuntime(scene, nullptr, viewport);
        state->viewport    = std::move(viewport);
        state->plugins     = &plugins;
        // Stage U13a: live portable CommandBus session owning app.describe, api.batch,
        // scene.catalogue, docs.*, plugins.{list,describe}, collab.*, authorData.*,
        // fields.* and programs.* while -Wl,--gc-sections strips unmigrated desktop handlers.
        editor::ai_detail::registerCoreAppAndCatalogue(bus, scene);
        editor::ai_detail::registerCoreDocumentation(bus, scene, state);
        editor::ai_detail::registerCorePluginsReadOnly(bus, state);
        editor::ai_detail::registerCollaborationAndData(bus, scene, nullptr, state);
    }

    void reset() {
        scene.clear();
        state->collabPayloads.clear();
        state->hostAmbiguousGuids.clear();
        state->hostExtraAuthorAllocated.clear();
        state->hostDocStampOverride.reset();
        state->hostNowMsOverride.reset();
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
        normalizeJsNumericArgs(scopeVal);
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

    default:
        setLastError("frame_wasm_doc_session_host_v1: unsupported op");
        return 0u;
    }
}
