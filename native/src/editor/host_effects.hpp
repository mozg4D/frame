#pragma once

#include "core/frame_value.hpp"
#include "editor/command_bus.hpp"
#include "editor/replica_graph.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace frame::editor {

// Sentinel CommandResult::code used under -fno-exceptions when a portable handler
// suspends awaiting one or more batched HostEffectReply packets from the host runtime.
inline constexpr const char* kSuspendForHostEffects = "__HOST_EFFECTS__";

inline bool isSuspendForHostEffects(const char* code) noexcept {
    return code != nullptr && std::strcmp(code, kSuspendForHostEffects) == 0;
}

// Returns a static-lifetime canonical Frame error code literal so CommandResult::code
// never points into transient HostEffectReply storage after clearAll().
inline const char* staticErrorCode(std::string_view sv) noexcept {
    static constexpr const char* kCodes[] = {
        "AMBIGUOUS_OWNER",
        "AUTHORING_POST_SETTLE_FAILED",
        "BEFORE_SAVE_TIMEOUT",
        "BUSY",
        "CANCELLED",
        "CLONE_FAILED",
        "CONFLICT",
        "CONTEXT_TERMINATED",
        "DOCS_PENDING",
        "FILE_BRIDGE_REQUIRED",
        "FILE_CONFLICT",
        "FILE_EXISTS",
        "FILE_HOST_ALREADY_CONNECTED",
        "FILE_HOST_CONNECTION_FAILED",
        "FILE_HOST_DENIED",
        "FILE_HOST_DISCONNECTED",
        "FILE_HOST_REJECTED",
        "FILE_PERMISSION_DENIED",
        "FILE_REQUEST_STALE",
        "FILE_TARGET_REQUIRED",
        "HISTORY_BUDGET",
        "HISTORY_CONFLICT",
        "INVALID_ACTIVATION",
        "INVALID_ARGS",
        "INVALID_ARGUMENT",
        "INVALID_BINDING",
        "INVALID_CLEANUP",
        "INVALID_CONTEXT",
        "INVALID_DESCRIPTOR",
        "INVALID_HOOK",
        "INVALID_OPERATION",
        "INVALID_SOURCE",
        "INVALID_STATE",
        "INVALID_SUBSCRIPTION",
        "IO_ERROR",
        "LIMIT",
        "LIMIT_EXCEEDED",
        "MISSING_JOB",
        "MISSING_PROGRAM",
        "MISSING_SOURCE",
        "NOT_FOUND",
        "NOT_READY",
        "NOT_RUNNING",
        "NO_GEOMETRY",
        "NO_SELECTION",
        "OUT_OF_MEMORY",
        "OWNER_DISABLED",
        "PERMISSION_DENIED",
        "PROGRAM_FAILED",
        "REQUEST_ID_REUSED",
        "RESULT_NOT_JSON",
        "RUNTIME_DISPOSED",
        "SESSION_EXPIRED",
        "SOURCE_FOLDER_REQUIRED",
        "SOURCE_OUTSIDE_FOLDER",
        "STALE_FRAME",
        "STALE_INSTANCE",
        "TIMEOUT",
        "UNAVAILABLE",
        "UNAVAILABLE_PROGRAM",
        "UNKNOWN_EXPORT",
        "UNKNOWN_IMPORT",
        "UNKNOWN_TOOL",
        "UNSUPPORTED",
        "UNSUPPORTED_VERSION",
        "WORKER_FAILED",
    };
    for (const char* code : kCodes) {
        if (sv == code) return code;
    }
    return "COMMAND_FAILED";
}

namespace ai_detail {

// -----------------------------------------------------------------------------
// DirtyDiff ("FDD1"): compact post-command change summary for O(1) host sync
// -----------------------------------------------------------------------------
enum DirtyDomainBits : u32 {
    kDirtyFullReset    = 1u << 0,
    kDirtyStructure    = 1u << 1,
    kDirtyTransforms   = 1u << 2,
    kDirtyVisibility   = 1u << 3,
    kDirtySelection    = 1u << 4,
    kDirtyMaterials    = 1u << 5,
    kDirtyLights       = 1u << 6,
    kDirtyCad          = 1u << 7,
    kDirtyAnimation    = 1u << 8,
    kDirtyDocs         = 1u << 9,
    kDirtyAuthorData   = 1u << 10,
    kDirtyFields       = 1u << 11,
    kDirtyPrograms     = 1u << 12,
    kDirtyHistory      = 1u << 13,
    kDirtyView         = 1u << 14,
    kDirtyMeshMeta     = 1u << 15,
};

struct SessionRevisions {
    std::array<u64, 16> rev{};

    u64& operator[](size_t i) noexcept { return rev[i]; }
    u64  operator[](size_t i) const noexcept { return rev[i]; }
};

struct DirtyDiff {
    u32                   dirtyMask         = 0u;
    u32                   entityCount       = 0u;
    bool                  dirtySlotOverflow = false;
    SessionRevisions      revisions{};
    std::vector<u32>      dirtySlots;
    std::vector<u32>      createdSlots;
    std::vector<Guid128>  deletedGuids;

    void capture(SceneStore& scene, const SessionRevisions& before, const SessionRevisions& after) {
        entityCount = scene.count();
        revisions = after;
        dirtyMask = 0;
        for (u32 bit = 0; bit < std::size(revisions.rev); ++bit)
            if (after[bit] != before[bit]) dirtyMask |= 1u << bit;
        dirtySlotOverflow = scene.drainHostChanges(dirtySlots, createdSlots, deletedGuids);
    }

    void encodeFdd1(std::vector<u8>& out) const {
        auto putU32 = [&](u32 v) {
            const size_t at = out.size();
            out.resize(at + 4u);
            std::memcpy(out.data() + at, &v, 4u);
        };
        auto putU64 = [&](u64 v) {
            const size_t at = out.size();
            out.resize(at + 8u);
            std::memcpy(out.data() + at, &v, 8u);
        };
        out.reserve(out.size() + 160u + dirtySlots.size() * 4u + createdSlots.size() * 4u + deletedGuids.size() * 16u);
        out.push_back('F');
        out.push_back('D');
        out.push_back('D');
        out.push_back('1');
        putU32(dirtyMask);
        putU32(entityCount);
        out.push_back(dirtySlotOverflow ? 1u : 0u);
        out.push_back(0u);
        out.push_back(0u);
        out.push_back(0u);
        for (u64 r : revisions.rev) putU64(r);
        putU32(static_cast<u32>(dirtySlots.size()));
        if (!dirtySlots.empty()) {
            const size_t at = out.size();
            out.resize(at + dirtySlots.size() * 4u);
            std::memcpy(out.data() + at, dirtySlots.data(), dirtySlots.size() * 4u);
        }
        const bool emitDelta = ((dirtyMask & kDirtyStructure) != 0u) && ((dirtyMask & kDirtyFullReset) == 0u);
        if (emitDelta) {
            putU32(static_cast<u32>(createdSlots.size()));
            if (!createdSlots.empty()) {
                const size_t at = out.size();
                out.resize(at + createdSlots.size() * 4u);
                std::memcpy(out.data() + at, createdSlots.data(), createdSlots.size() * 4u);
            }
            putU32(static_cast<u32>(deletedGuids.size()));
            for (const auto& g : deletedGuids) {
                const size_t at = out.size();
                out.resize(at + 16u);
                g.toWireBytes(out.data() + at);
            }
        } else {
            putU32(0u);
            putU32(0u);
        }
    }
};

// -----------------------------------------------------------------------------
// HostEffect ("FDE2") & HostEffectReply ("FDR2"): zero-JSON typed GPU/IO bridge
// -----------------------------------------------------------------------------
enum class HostAccess : u8 {
    Query = 0u,
    Publish = 1u,
    Reset = 2u,
    OwnerFields = 3u,
    ViewState = 4u,
};

enum class HostNotice : u32 {
    AnimTransport           = 75u,
    ViewportSyncSelection   = 77u,
    DocsPopupNotify         = 79u,
    NotifyProgramTransform  = 81u,
};

// Compact generic HostEffect envelope: carries kind + typed binary FrameValue params
// and optional raw binary bulk payload (vertices/indices/image/file bytes) without JSON.
struct HostEffectEnvelope {
    u32              slot = 0u; // non-zero for Phase A requests, 0 for Phase B post-effects
    u32              kind = 0u; // Operation for requests, HostNotice for slot zero
    HostAccess       access = HostAccess::Query;
    hash::FrameValue params = hash::FrameValue::makeObject();
    std::vector<u8>  blob;      // optional packed typed binary payload (f32/u32/u8)
};

// Temporary host reply held only during an active suspended command and freed immediately
// on Done or Abort (Single GPUDevice contract: zero persistent CPU polygon mirror).
struct HostEffectReply {
    u32              slot = 0u;
    u32              kind = 0u; // Operation for requests, HostNotice for slot zero
    bool             ok   = false;
    std::string      errorCode;
    std::string      errorMessage;
    hash::FrameValue data = hash::FrameValue::makeNull();
    std::vector<u8>  blob; // transient readback bytes (freed on Done/Abort)
};

class HostEffectContext {
public:
    // Owned by the suspended diagnostics request. There is no geometry mirror.
    std::unique_ptr<replica::ReplicaDiagReport> replicaReport;
    struct TimedRead {
        SceneStore::TimedGraph graph;
        std::vector<u32> pivots;
    };
    std::unique_ptr<TimedRead> timedGraph;

    // Both single and batched writes read the live row only after resolving
    // previous steps. This request has no scene, history or observer effects.
    void readOwnerFields(u32 slot, Guid128 owner) {
        pendingRequests_.push_back({slot, static_cast<u32>(bus_->activeCommand()->operation),
                                    HostAccess::OwnerFields, hash::FrameValue::makeString(owner.toHex()), {}});
    }

    // Only the requested detached instance is probed. Unrelated windows
    // never need to be enumerated or copied during a view change.
    void readViewState(u32 slot, i64 targetIndex) {
        pendingRequests_.push_back({slot, static_cast<u32>(bus_->activeCommand()->operation),
                                    HostAccess::ViewState, hash::FrameValue::makeInt(targetIndex), {}});
    }

    void beginRound(const CommandBus& bus) {
        bus_ = &bus;
        nextSlot_ = 1u;
        pendingRequests_.clear();
    }

    u32 nextRequestSlot() noexcept { return nextSlot_++; }

    HostEffectReply* replyFor(u32 slot) noexcept {
        auto it = replies_.find(slot);
        return it != replies_.end() ? &it->second : nullptr;
    }

    void queueRequest(u32 slot, hash::FrameValue params = hash::FrameValue::makeObject(),
                      std::vector<u8> blob = {}) {
        const auto& entry = *bus_->activeCommand();
        const auto op = entry.operation;
        const bool change = entry.has(command::PublishesScene) &&
            !(op == Operation::History && params.getString("action") == "status") &&
            !(op == Operation::MorphImportSkeleton && params.getBool("inspectOnly")) &&
            !((op == Operation::PhysicsConfigure || op == Operation::PhysicsSetMasses) && !params.findKey("config"));
        const auto access = !change ? HostAccess::Query :
            entry.has(command::ResetDocument) ? HostAccess::Reset : HostAccess::Publish;
        pendingRequests_.push_back(HostEffectEnvelope{slot, static_cast<u32>(op), access, std::move(params), std::move(blob)});
    }

    void emitPostEffect(HostNotice kind, hash::FrameValue params = hash::FrameValue::makeObject(),
                        std::vector<u8> blob = {}) {
        postEffects_.push_back(HostEffectEnvelope{0u, static_cast<u32>(kind), HostAccess::Query, std::move(params), std::move(blob)});
    }

    // A resume consumes the whole pending set exactly once, in any order.
    // No reply from a malformed packet becomes visible to the next round.
    bool acceptReplies(std::vector<HostEffectReply> replies) {
        if (pendingRequests_.empty() || replies.size() != pendingRequests_.size()) return false;
        if (replies.size() == 1u) {
            const auto slot = replies.front().slot;
            if (slot != pendingRequests_.front().slot || replies.front().kind != pendingRequests_.front().kind ||
                !replies_.try_emplace(slot, std::move(replies.front())).second) return false;
        } else {
            decltype(replies_) incoming;
            incoming.reserve(replies.size());
            for (auto& reply : replies) {
                const auto slot = reply.slot;
                if (replies_.contains(slot) || !incoming.try_emplace(slot, std::move(reply)).second) return false;
            }
            for (const auto& request : pendingRequests_) {
                const auto it = incoming.find(request.slot);
                if (it == incoming.end() || it->second.kind != request.kind) return false;
            }
            replies_.merge(incoming);
        }
        pendingRequests_.clear();
        return true;
    }

    bool hasPendingRequests() const noexcept { return !pendingRequests_.empty(); }
    const std::vector<HostEffectEnvelope>& pendingRequests() const noexcept { return pendingRequests_; }
    const std::vector<HostEffectEnvelope>& postEffects() const noexcept { return postEffects_; }

    // Immediately releases all temporary GPU readback buffers (zero persistent CPU polygon mirror).
    void clearAll() {
        nextSlot_ = 1u;
        pendingRequests_.clear();
        pendingRequests_.shrink_to_fit();
        postEffects_.clear();
        postEffects_.shrink_to_fit();
        replies_.clear();
        replicaReport.reset();
        timedGraph.reset();
    }

    // Clears per-step request/reply state between batch steps while keeping accumulated postEffects_.
    void clearStepState() {
        nextSlot_ = 1u;
        pendingRequests_.clear();
        replies_.clear();
        replicaReport.reset();
        timedGraph.reset();
    }

    void clearPostEffects() {
        postEffects_.clear();
    }

    static void encodeEnvelopeListFde2(std::span<const HostEffectEnvelope> items, std::vector<u8>& out) {
        auto putU32 = [&](u32 v) {
            const size_t at = out.size();
            out.resize(at + 4u);
            std::memcpy(out.data() + at, &v, 4u);
        };
        auto putBytes = [&](std::span<const u8> b) {
            putU32(static_cast<u32>(b.size()));
            if (!b.empty()) {
                const size_t at = out.size();
                out.resize(at + b.size());
                std::memcpy(out.data() + at, b.data(), b.size());
            }
        };
        out.push_back('F');
        out.push_back('D');
        out.push_back('E');
        out.push_back('2');
        putU32(static_cast<u32>(items.size()));
        std::vector<u8> fvBuf;
        for (const auto& item : items) {
            putU32(item.slot);
            putU32(item.kind);
            out.push_back(static_cast<u8>(item.access));
            fvBuf.clear();
            hash::encodeFrameValue(item.params, fvBuf);
            putBytes(fvBuf);
            putBytes(item.blob);
        }
    }

    static bool decodeRepliesFdr2(std::span<const u8> raw, u32& outExecId, std::vector<HostEffectReply>& outReplies) {
        outReplies.clear();
        size_t pos = 0u;
        auto rem = [&](size_t n) { return n <= (raw.size() - pos); };
        auto readU8 = [&](u8& v) -> bool {
            if (!rem(1u)) return false;
            v = raw[pos++];
            return true;
        };
        auto readU32 = [&](u32& v) -> bool {
            if (!rem(4u)) return false;
            std::memcpy(&v, raw.data() + pos, 4u);
            pos += 4u;
            return true;
        };
        auto readStr = [&](std::string& s) -> bool {
            u32 n = 0u;
            if (!readU32(n) || !rem(n)) return false;
            s.assign(reinterpret_cast<const char*>(raw.data() + pos), n);
            pos += n;
            return true;
        };
        auto readBytes = [&](std::span<const u8>& b) -> bool {
            u32 n = 0u;
            if (!readU32(n) || !rem(n)) return false;
            b = raw.subspan(pos, n);
            pos += n;
            return true;
        };

        if (!rem(4u) || std::memcmp(raw.data(), "FDR2", 4u) != 0) return false;
        pos += 4u;
        u32 count = 0u;
        if (!readU32(outExecId) || !readU32(count) || count > (raw.size() - pos) / 26u) return false;
        outReplies.reserve(count);
        for (u32 i = 0u; i < count; ++i) {
            HostEffectReply rep{};
            u8 okRaw = 0u, hasData = 0u;
            std::span<const u8> fvBytes, blobBytes;
            if (!readU32(rep.slot) || !readU32(rep.kind) || !rep.kind || !readU8(okRaw) ||
                !readStr(rep.errorCode) || !readStr(rep.errorMessage) ||
                !readU8(hasData) || !readBytes(fvBytes) || !readBytes(blobBytes)) {
                return false;
            }
            if (!rep.slot || okRaw > 1u || hasData > 1u || (hasData != 0u) == fvBytes.empty()) return false;
            rep.ok   = (okRaw != 0u);
            if (hasData != 0u && !fvBytes.empty()) {
                if (!hash::decodeFrameValue(fvBytes, rep.data)) return false;
                hash::normalizeNumericKindsToDouble(rep.data);
            }
            if (!blobBytes.empty()) {
                rep.blob.assign(blobBytes.begin(), blobBytes.end());
            }
            outReplies.push_back(std::move(rep));
        }
        return pos == raw.size();
    }

private:
    const CommandBus*                         bus_ = nullptr;
    u32                                       nextSlot_ = 1u;
    std::vector<HostEffectEnvelope>            pendingRequests_;
    std::vector<HostEffectEnvelope>            postEffects_;
    std::unordered_map<u32, HostEffectReply>   replies_;
};

} // namespace ai_detail
} // namespace frame::editor
