#pragma once

#include "core/frame_value.hpp"
#include "core/types.hpp"
#include "editor/command_service.hpp"
#include "editor/history_journal.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace frame::editor::history {

// "FHB\x01" little-endian magic for portable compact binary history batches.
inline constexpr u32 kHistoryBatchMagic   = 0x01424846u;
inline constexpr u8  kHistoryBatchVersion = 1u;

enum class Status : u32 {
    Ok              = 0u,
    NoOp            = 1u,
    InvalidInput    = 2u,
    HistoryConflict = 3u,
    BudgetExceeded  = 4u,
};

enum class RecordKind : u16 {
    Selection     = 1u,
    RowOrder      = 2u,
    ParamDelta    = 3u,
    MaterialDelta = 4u,
};

struct RowOrderKey {
    Guid128 owner{};
    i32     before = 0;
    i32     after  = 0;
    bool operator==(const RowOrderKey&) const = default;
};

// SelectionEdit flags
inline constexpr u8 kSelApplyUndo       = 1u;
inline constexpr u8 kSelApplyRedo       = 2u;
inline constexpr u8 kSelHasRowKeys      = 4u;
inline constexpr u8 kSelWasCustomShift  = 3u;
inline constexpr u8 kSelWasCustomMask   = 0x18u; // 0=absent, 1=false, 2=true

struct SelectionEdit {
    u8                       modeFlags = kSelApplyUndo | kSelApplyRedo;
    std::vector<Guid128>     beforeOrdered;
    Guid128                  beforePrimary{};
    std::vector<Guid128>     afterOrdered;
    Guid128                  afterPrimary{};
    std::vector<RowOrderKey> keys;

    std::optional<bool> wasCustom() const noexcept {
        const u8 v = static_cast<u8>((modeFlags & kSelWasCustomMask) >> kSelWasCustomShift);
        if (v == 1u) return false;
        if (v == 2u) return true;
        return std::nullopt;
    }
    void setWasCustom(std::optional<bool> v) noexcept {
        modeFlags = static_cast<u8>(modeFlags & ~kSelWasCustomMask);
        if (v.has_value()) {
            modeFlags = static_cast<u8>(modeFlags | ((*v ? 2u : 1u) << kSelWasCustomShift));
        }
    }
    bool isNoOp() const noexcept;
    u64  heapBytes() const noexcept;
};

// RowOrderEdit flags
inline constexpr u8 kRowOrderBeforeCustom = 1u;
inline constexpr u8 kRowOrderAfterCustom  = 2u;
inline constexpr u8 kRowOrderHasCustom    = 4u;
inline constexpr u8 kRowOrderHasFold      = 8u;
inline constexpr u8 kRowOrderBeforeFolded = 16u;
inline constexpr u8 kRowOrderAfterFolded  = 32u;

struct RowOrderEdit {
    u8                       flags = 0u;
    std::vector<RowOrderKey> keys;
    Guid128                  foldOwner{};

    bool isNoOp() const noexcept;
    u64  heapBytes() const noexcept;
};

// ParamDeltaEdit flags
inline constexpr u32 kParamHasName       = 1u;
inline constexpr u32 kParamHasParamsFv   = 2u;
inline constexpr u32 kParamHasSplineBlob = 4u;
inline constexpr u32 kParamHasFieldEntry = 8u;
inline constexpr u32 kParamHadBeforeFld  = 16u;
inline constexpr u32 kParamHasAfterFld   = 32u;

struct ParamDeltaEdit {
    Guid128         owner{};
    u32             flags      = 0u;
    u8              beforeType = 0u;
    u8              afterType  = 0u;
    std::string     beforeName;
    std::string     afterName;
    std::vector<u8> beforeParamsFv;   // Canonical binary FrameValue bytes (zero JSON)
    std::vector<u8> afterParamsFv;
    std::vector<u8> beforeSplineBlob; // Optional binary spline/cage payload
    std::vector<u8> afterSplineBlob;
    // Typed single-field entry delta (retires Desktop fields.write HistoryCustomOp closure)
    std::string     fieldName;
    std::string     beforeFieldKind;
    std::string     afterFieldKind;
    std::string     beforeFieldStr;
    std::string     afterFieldStr;
    f64             beforeFieldNum  = 0.0;
    f64             afterFieldNum   = 0.0;
    bool            beforeFieldBool = false;
    bool            afterFieldBool  = false;

    bool isNoOp() const noexcept;
    u64  heapBytes() const noexcept;
};

enum class MaterialOpKind : u8 {
    Rename       = 1u,
    AssignBase   = 2u,
    HiddenCards  = 3u,
    NamedSurface = 4u,
};

struct MaterialDeltaEdit {
    MaterialOpKind           opKind = MaterialOpKind::Rename;
    Guid128                  targetGuid{};      // Material UID (Rename) or Owner GUID (AssignBase/NamedSurface)
    std::string              beforeName;        // Old material name (Rename) or surface name (NamedSurface)
    std::string              afterName;         // New material name (Rename)
    Guid128                  beforeMatUid{};    // AssignBase
    Guid128                  afterMatUid{};     // AssignBase
    u32                      beforeMatIdx = kInvalidU32;
    u32                      afterMatIdx  = kInvalidU32;
    bool                     hideBefore = false;
    bool                     hideAfter  = false;
    std::vector<Guid128>     cardTextureUids;   // HiddenCards texture asset GUIDs (also feeds textureLeases)
    bool                     hadSurfaceBefore = false;
    bool                     hasSurfaceAfter  = false;
    std::vector<u32>         beforeCells;
    std::vector<u32>         afterCells;
    std::vector<std::string> beforeCellKeys;
    std::vector<std::string> afterCellKeys;

    bool isNoOp() const noexcept;
    u64  heapBytes() const noexcept;
};

using HistoryRecord = std::variant<SelectionEdit, RowOrderEdit, ParamDeltaEdit, MaterialDeltaEdit>;

struct HistoryBatch {
    std::vector<HistoryRecord> records;

    bool empty() const noexcept { return records.empty(); }
    u64  heapBytes() const noexcept;
};

// Validate, strip no-ops and normalize a HistoryBatch.
// Returns Status::NoOp when all records are no-ops so callers preserve Redo.
Status planHistoryBatch(const HistoryBatch& input, HistoryBatch& out);

bool encodeHistoryBatch(const HistoryBatch& batch, std::vector<u8>& out);
bool decodeHistoryBatch(std::span<const u8> bytes, HistoryBatch& out);

// Live observation for validating ParamDeltaEdit before applying Undo/Redo.
struct LiveParamState {
    bool             exists = false;
    u8               type   = 0u;
    std::string_view name;
};

struct ParamTarget {
    Guid128                  owner{};
    u32                      flags      = 0u;
    u8                       targetType = 0u;
    std::string_view         name;
    std::span<const u8>      paramsFv;
    std::span<const u8>      splineBlob;
    bool                     hasField = false;
    std::string_view         fieldName;
    std::string_view         fieldKind;
    std::string_view         fieldStr;
    f64                      fieldNum  = 0.0;
    bool                     fieldBool = false;
};

Status resolveParamDelta(const ParamDeltaEdit& edit, const LiveParamState& live, bool inverse, ParamTarget& out);

struct LiveMaterialState {
    bool             exists = false;
    std::string_view name;
};

struct MaterialTarget {
    MaterialOpKind                   opKind = MaterialOpKind::Rename;
    Guid128                          targetGuid{};
    std::string_view                 name;
    Guid128                          matUid{};
    u32                              matIdx = kInvalidU32;
    bool                             hidden = false;
    std::span<const Guid128>         cardTextureUids;
    bool                             hasSurface = false;
    std::span<const u32>             cells;
    std::span<const std::string>     cellKeys;
};

Status resolveMaterialDelta(const MaterialDeltaEdit& edit, const LiveMaterialState& live, bool inverse, MaterialTarget& out);

// =============================================================================
// Portable Byte-Budget Eviction & Unified Transaction Ledger (JournalLedger)
// =============================================================================

enum class HistoryStorage : u32 {
    Ui        = 1u,
    Transform = 2u,
    Position  = 3u,
    Copy      = 4u,
    Geometry  = 5u,
    Atomic    = 6u,
};

struct BudgetPolicy {
    u64 totalLimit      = UINT64_MAX;
    u64 uiLimit         = UINT64_MAX;
    u64 uiSlotOverhead  = 192u;
    u64 hysteresisDenom = 0u; // 0 = exact (PWA), 128 = Desktop hysteresis
};

struct LedgerOp {
    u64            id      = 0u;
    HistoryStorage storage = HistoryStorage::Ui;
    u64            bytes   = 0u;
};

struct LedgerEntry {
    u64                   seq = 0u;
    std::vector<LedgerOp> ops;
    bool                  atomic     = false;
    u64                   totalBytes = 0u;
    u64                   uiBytes    = 0u;

    HistoryStorage label() const noexcept {
        if (atomic) return HistoryStorage::Atomic;
        return ops.empty() ? HistoryStorage::Ui : ops.front().storage;
    }
};

struct EvictionCut {
    bool fromUndo   = true;
    u64  throughSeq = 0u;
    u32  count      = 0u;
};

struct LedgerPlanStep {
    u64 id   = 0u;
    u8  lane = 0u; // 0=ui, 1=metadata, 2=geometry
};

struct LedgerStatus {
    u64 undoDepth    = 0u;
    u64 redoDepth    = 0u;
    u32 lastUndo     = 0u;
    u32 lastRedo     = 0u;
    u64 undoBytes    = 0u;
    u64 redoBytes    = 0u;
    u64 pendingBytes = 0u;
    u64 uiBytes      = 0u;
    u64 totalLimit   = UINT64_MAX;
    u64 uiLimit      = UINT64_MAX;
    bool failed      = false;
};

// Shared prefix-eviction length computation used by both Desktop SceneStore::enforceHistoryBudget
// and WASM JournalLedger::trim (respecting minCount, available cap and optional hysteresis).
size_t computeBudgetEvictionPrefix(std::span<const u64> entryBytes,
                                   size_t available,
                                   size_t minCount,
                                   u64 currentTotal,
                                   u64 limit,
                                   u64 hysteresisDenom) noexcept;

class JournalLedger {
    HistoryJournal<LedgerEntry> journal_{1u};
    BudgetPolicy policy_{};
    u64 undoTotalBytes_    = 0u;
    u64 redoTotalBytes_    = 0u;
    u64 pendingTotalBytes_ = 0u;
    u64 undoUiBytes_       = 0u;
    u64 redoUiBytes_       = 0u;
    u64 pendingUiBytes_    = 0u;
    u64 reservedBytes_     = 0u;
    u64 externalBytes_     = 0u;

    void recomputeTotals() noexcept;

public:
    void configure(const BudgetPolicy& policy) noexcept { policy_ = policy; }
    const BudgetPolicy& policy() const noexcept { return policy_; }

    void setReservations(u64 reservedBytes, u64 externalBytes) noexcept {
        reservedBytes_ = reservedBytes;
        externalBytes_ = externalBytes;
    }

    bool recording() const noexcept { return journal_.recording(); }
    bool failed() const noexcept { return journal_.failed; }
    u64  lastSerial() const noexcept { return journal_.mark() - 1u; }
    LedgerStatus status() const noexcept;

    // Appends one op to pending (when recording) or undo (dropping redo).
    // Returns 0 on failure / serial overflow.
    u64 record(HistoryStorage storage, u64 bytes = 0u);

    bool beginAtomic(u32 calls, u64 extraReserve = 0u);
    // Returns committed op count (0 if empty batch), or -1 on error/budget overflow.
    int64_t commitAtomic(u64 scratchBytes = 0u);
    int64_t pendingCount() const noexcept { return journal_.recording() ? static_cast<int64_t>(journal_.pending().size()) : -1; }
    bool cancelAtomic();
    void clear();

    // Plans Undo/Redo or atomic rollback/recovery. Returns false on stale/invalid request.
    bool plan(bool back, size_t recover, std::vector<LedgerPlanStep>& outSteps, u64& outSerial, u64& outGroup);
    bool admitTransfer(bool back, u64 incomingUiBytes, u64 fixedBytes) const noexcept;
    bool complete(bool back, u64 serial);

    // Retires prefix containing `id` on branch `back`; returns retired boundary serial or 0 on miss.
    u64  retireById(bool back, u64 id);
    bool joinSnapshots(u64 id);
    u64  keepRedoUiCount() const noexcept;
    u32  keepRedoEntryCount() const noexcept;
    bool dropRedo();
    bool updateEntryBytes(bool back, u64 seq, u64 newTotalBytes, u64 newUiBytes);

    // Computes and applies byte-budget evictions across undo then redo while honoring protected suffixes.
    void trim(u32 keepUndo, u32 keepRedo, u64 externalBytes, u64 reservedBytes, std::vector<EvictionCut>& outCuts);
};

// =============================================================================
// Portable Batch FrameValue Path Resolver
// =============================================================================

struct FrameValueRowView {
    std::function<const hash::FrameValue*(const hash::FrameValue*)> resolve;
    std::function<bool(const hash::FrameValue*, std::string_view key, hash::FrameValue& out)> readObjectKey;
    std::function<bool(const hash::FrameValue*, size_t index, hash::FrameValue& out)> readArrayItem;
};

const hash::FrameValue* resolveCompiledPath(const hash::FrameValue& root,
                                            std::string_view fullRef,
                                            std::span<const BatchPathSegment> segments,
                                            hash::FrameValue& scratch,
                                            const FrameValueRowView* lazyRows = nullptr);

const char* statusMessage(Status st) noexcept;
const char* statusCode(Status st) noexcept;

} // namespace frame::editor::history
