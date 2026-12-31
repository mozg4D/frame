#pragma once

#include "core/frame_value.hpp"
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
// HostEffect ("FDE1") & HostEffectReply ("FDR1"): zero-JSON typed GPU/IO bridge
// -----------------------------------------------------------------------------
enum class HostEffectKind : u8 {
    // Phase A: Request/Response (suspends handler via kSuspendForHostEffects)
    MeshReadback            = 1u,
    GpuBoundsReduce         = 2u,
    GpuRayPick              = 3u,
    GpuMarqueePick          = 4u,
    GpuVisibleOnlyDepth     = 5u,
    ImageDecode             = 6u,
    StockAssetLoad          = 7u,
    MeshCreateUpload        = 8u,
    MeshReplaceUpload       = 9u,
    MeshEditKernel          = 10u,
    MeshTransformComponents = 11u,
    UvBufferOp              = 12u,
    MorphPolygonOp          = 13u,
    SurfaceCdfSample        = 14u,
    SceneFileIo             = 15u,
    RenderRuntimeOp         = 16u,
    ProgramRuntimeOp        = 17u,
    PluginRuntimeOp         = 18u,
    ViewWindowOp            = 19u,

    // Phase B: Fire-and-Forget Post-Effects (returned alongside Done)
    CadPublish              = 64u,
    MeshCloneCow            = 65u,
    MeshPaletteRemap        = 66u,
    MeshCompactPaletteSlot  = 67u,
    MeshApplyMaterialTags   = 68u,
    MeshClearDirectSlots    = 69u,
    MeshStashRestoreTriSlots = 70u,
    MeshSetCreaseAngle      = 71u,
    MeshSelectionInvert     = 72u,
    ClipboardMeshLease      = 73u,
    AnimEvaluatePointDeforms = 74u,
    AnimTransport           = 75u,
    ViewApply               = 76u,
    ViewportSyncSelection   = 77u,
    CurvesViewUpdate        = 78u,
    DocsPopupNotify         = 79u,
    RefreshLinkedParts      = 80u,
    NotifyProgramTransform  = 81u,
};

// Compact generic HostEffect envelope: carries kind + typed binary FrameValue params
// and optional raw binary bulk payload (vertices/indices/image/file bytes) without JSON.
struct HostEffectEnvelope {
    u32              slot = 0u; // non-zero for Phase A requests, 0 for Phase B post-effects
    HostEffectKind   kind = HostEffectKind::CadPublish;
    hash::FrameValue params = hash::FrameValue::makeObject();
    std::vector<u8>  blob;      // optional packed typed binary payload (f32/u32/u8)
};

// Temporary host reply held only during an active suspended command and freed immediately
// on Done or Abort (Single GPUDevice contract: zero persistent CPU polygon mirror).
struct HostEffectReply {
    u32              slot = 0u;
    HostEffectKind   kind = HostEffectKind::MeshReadback;
    bool             ok   = false;
    std::string      errorCode;
    std::string      errorMessage;
    hash::FrameValue data = hash::FrameValue::makeNull();
    std::vector<u8>  blob; // transient readback bytes (freed on Done/Abort)
};

class HostEffectContext {
public:
    static constexpr u32 kMaxExecRounds = 8u;

    void beginRound() {
        nextSlot_ = 1u;
        pendingRequests_.clear();
    }

    u32 nextRequestSlot() noexcept { return nextSlot_++; }

    const HostEffectReply* replyFor(u32 slot) const noexcept {
        auto it = replies_.find(slot);
        return it != replies_.end() ? &it->second : nullptr;
    }

    void queueRequest(u32 slot, HostEffectKind kind, hash::FrameValue params = hash::FrameValue::makeObject(),
                      std::vector<u8> blob = {}) {
        pendingRequests_.push_back(HostEffectEnvelope{slot, kind, std::move(params), std::move(blob)});
    }

    void emitPostEffect(HostEffectKind kind, hash::FrameValue params = hash::FrameValue::makeObject(),
                        std::vector<u8> blob = {}) {
        postEffects_.push_back(HostEffectEnvelope{0u, kind, std::move(params), std::move(blob)});
    }

    void storeReply(HostEffectReply reply) {
        const u32 s = reply.slot;
        replies_[s] = std::move(reply);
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
    }

    // Clears per-step request/reply state between batch steps while keeping accumulated postEffects_.
    void clearStepState() {
        nextSlot_ = 1u;
        pendingRequests_.clear();
        replies_.clear();
    }

    void clearPostEffects() {
        postEffects_.clear();
    }

    static void encodeEnvelopeListFde1(std::span<const HostEffectEnvelope> items, std::vector<u8>& out) {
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
        out.push_back('1');
        putU32(static_cast<u32>(items.size()));
        std::vector<u8> fvBuf;
        for (const auto& item : items) {
            putU32(item.slot);
            out.push_back(static_cast<u8>(item.kind));
            fvBuf.clear();
            hash::encodeFrameValue(item.params, fvBuf);
            putBytes(fvBuf);
            putBytes(item.blob);
        }
    }

    static bool decodeRepliesFdr1(std::span<const u8> raw, u32& outExecId, std::vector<HostEffectReply>& outReplies) {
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
        auto readStr = [&](std::string& s, size_t maxN = 1024u * 1024u) -> bool {
            u32 n = 0u;
            if (!readU32(n) || n > maxN || !rem(n)) return false;
            s.assign(reinterpret_cast<const char*>(raw.data() + pos), n);
            pos += n;
            return true;
        };
        auto readBytes = [&](std::span<const u8>& b, size_t maxN = 256u * 1024u * 1024u) -> bool {
            u32 n = 0u;
            if (!readU32(n) || n > maxN || !rem(n)) return false;
            b = raw.subspan(pos, n);
            pos += n;
            return true;
        };

        if (!rem(4u) || std::memcmp(raw.data(), "FDR1", 4u) != 0) return false;
        pos += 4u;
        u32 count = 0u;
        if (!readU32(outExecId) || !readU32(count) || count > 4096u) return false;
        outReplies.reserve(count);
        for (u32 i = 0u; i < count; ++i) {
            HostEffectReply rep{};
            u8 kindRaw = 0u, okRaw = 0u, hasData = 0u;
            std::span<const u8> fvBytes, blobBytes;
            if (!readU32(rep.slot) || !readU8(kindRaw) || !readU8(okRaw) ||
                !readStr(rep.errorCode, 256u) || !readStr(rep.errorMessage, 16384u) ||
                !readU8(hasData) || !readBytes(fvBytes) || !readBytes(blobBytes)) {
                return false;
            }
            rep.kind = static_cast<HostEffectKind>(kindRaw);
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
    u32                                        nextSlot_ = 1u;
    std::vector<HostEffectEnvelope>            pendingRequests_;
    std::vector<HostEffectEnvelope>            postEffects_;
    std::unordered_map<u32, HostEffectReply>   replies_;
};

} // namespace ai_detail
} // namespace frame::editor
