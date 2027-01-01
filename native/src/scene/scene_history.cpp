#include "scene_store_internal.hpp"
#include "editor/author_contract.hpp"
#include "editor/command_service.hpp"
#include "editor/selection.hpp"
#include "editor/history_edit.hpp"
#include "io/hash_codec.hpp"

#include <bit>
#include <cstring>
#include <type_traits>
#include <utility>

namespace frame {

using namespace store_detail;

// =============================================================================
// Unified Chronological Undo / Redo Engine
// =============================================================================

void SceneStore::publishAuthorChange(HistoryEntry* history, Guid128 owner, AuthorEnvelope next) {
    if (!history) {
        authorData_.restoreEnvelope(owner, std::move(next));
        return;
    }
    history->hasAuthor = true;
    auto& op = std::get<HistoryAuthorOp>(history->ops.emplace_back(HistoryAuthorOp{owner, std::move(next)}));
    op.hadEnvelope = authorData_.exchangeEnvelope(owner, op.alternate);
}

static u64 satAdd64(u64 a, u64 b) noexcept {
    return (UINT64_MAX - a < b) ? UINT64_MAX : a + b;
}

static const char* defaultHostLeaseLabel(HostLeaseKind kind) noexcept {
    switch (kind) {
    case HostLeaseKind::UiSnapshot:    return "UI";
    case HostLeaseKind::TransformMeta: return "Transform";
    case HostLeaseKind::PositionMeta:  return "Position";
    case HostLeaseKind::ObjectCopy:    return "Copy";
    case HostLeaseKind::GeometryGpu:   return "Geometry";
    default:                           return "Edit";
    }
}

static bool entryContainsLease(const HistoryEntry& entry, u64 leaseId) noexcept {
    if (!leaseId) return false;
    if (entry.seq == leaseId) return true;
    for (const auto& op : entry.ops) {
        if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&op); hl && hl->leaseId == leaseId) return true;
    }
    return false;
}

static bool entryHasAsyncHostLease(const HistoryEntry& entry) noexcept {
    for (const auto& op : entry.ops) {
        if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&op); hl && (hl->flags & kLeaseHasAsyncApply)) return true;
    }
    return false;
}

void SceneStore::evictHostLeases(const HistoryEntry& entry) {
    if (!hostLeases_.evictLease) return;
    for (const auto& op : entry.ops) {
        if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&op); hl && hl->leaseId != 0u) {
            hostLeases_.evictLease(hl->leaseId, hl->kind);
        }
    }
}

u64 SceneStore::computeEntryBytes(const HistoryEntry& entry) const noexcept {
    if (historyBudget_.exactHostLeaseBytes && entry.hasHostLease()) {
        return entry.hostLeaseBytes();
    }
    return entry.approxBytes();
}

void SceneStore::recomputeHistoryByteTotals() noexcept {
    u64 total = 0u, ui = 0u;
    for (const auto& e : history_.branch(true)) {
        total = satAdd64(total, computeEntryBytes(e));
        ui    = satAdd64(ui, e.uiBytes());
    }
    for (const auto& e : history_.branch(false)) {
        total = satAdd64(total, computeEntryBytes(e));
        ui    = satAdd64(ui, e.uiBytes());
    }
    for (const auto& e : history_.pending()) {
        total = satAdd64(total, computeEntryBytes(e));
        ui    = satAdd64(ui, e.uiBytes());
    }
    historyBytes_   = total;
    historyUiBytes_ = ui;
}

void SceneStore::configureHistoryBudget(const HistoryBudgetConfig& cfg) {
    historyBudget_ = cfg;
    recomputeHistoryByteTotals();
    if (!history_.recording() && !activeTransfer_.active) enforceHistoryBudget();
}

void SceneStore::setHostReservations(u64 reservedBytes, u64 externalBytes) {
    hostReservedBytes_ = reservedBytes;
    hostExternalBytes_ = externalBytes;
}

u64 SceneStore::commitHostLease(HostLeaseKind kind, u64 approxBytes, u64 uiBytes, u32 flags,
                                std::string label, Guid128 primaryOwner) {
    if (activeTransfer_.active) return 0u;
    if (history_.mark() > 9007199254740991ull) return 0u;
    const u64 leaseId = history_.mark();
    HistoryEntry entry{};
    entry.label = label.empty() ? std::string(defaultHostLeaseLabel(kind)) : std::move(label);
    entry.ops.emplace_back(HistoryHostLeaseOp{leaseId, approxBytes, uiBytes, kind, flags, primaryOwner});
    const bool recording = history_.recording();
    commitHistory(std::move(entry));
    if (!recording) {
        const auto* top = history_.head(true);
        if (!top || top->seq != leaseId) return 0u;
    }
    return leaseId;
}

bool SceneStore::updateHostLeaseBytes(u64 leaseId, u64 newApproxBytes, u64 newUiBytes,
                                      std::optional<u32> newFlags) {
    if (!leaseId) return false;
    auto updateIn = [&](std::vector<HistoryEntry>& stack) -> bool {
        for (size_t i = stack.size(); i-- > 0;) {
            for (auto& op : stack[i].ops) {
                if (auto* hl = std::get_if<HistoryHostLeaseOp>(&op); hl && hl->leaseId == leaseId) {
                    hl->approxBytes = newApproxBytes;
                    hl->uiBytes     = newUiBytes;
                    if (newFlags.has_value()) hl->flags = *newFlags;
                    return true;
                }
            }
        }
        return false;
    };
    const bool found = updateIn(history_.branch(true)) ||
                       updateIn(history_.branch(false)) ||
                       updateIn(history_.pending());
    if (!found) return false;
    recomputeHistoryByteTotals();
    if (history_.recording()) {
        if ((history_.limit > 0u && historyBytes() > history_.limit) ||
            (historyBudget_.uiLimitBytes < UINT64_MAX && satAdd64(historyUiBytes_, hostExternalBytes_) > historyBudget_.uiLimitBytes)) {
            history_.failed = true;
        }
    } else if (!activeTransfer_.active) {
        enforceHistoryBudget();
    }
    return true;
}

bool SceneStore::retireHostLeaseById(bool fromUndo, u64 leaseId) {
    if (!leaseId || history_.recording() || activeTransfer_.active) return false;
    auto& stack = history_.branch(fromUndo);
    size_t count = 0u;
    bool found = false;
    for (const auto& e : stack) {
        ++count;
        if (entryContainsLease(e, leaseId)) { found = true; break; }
    }
    if (!found) return false;
    for (size_t i = 0u; i < count; ++i) {
        evictHostLeases(stack[i]);
        adjustHistoryTextureLeases(stack[i], false);
        adjustHistoryMeshLeases(stack[i], false);
    }
    history_.retire(fromUndo, count);
    recomputeHistoryByteTotals();
    refreshHistoryTextureBytes();
    ++historyEvictionRevision_;
    return true;
}

bool SceneStore::reserveHostArchiveBytes(u64 neededBytes, bool preserveRedo, u64 pinnedLeaseId) {
    if (historyBudget_.totalLimitBytes == UINT64_MAX) return true;
    const u64 fixedBytes = satAdd64(hostReservedBytes_, hostExternalBytes_);
    if (satAdd64(fixedBytes, neededBytes) > historyBudget_.totalLimitBytes) {
        return false;
    }
    if (history_.recording()) {
        return satAdd64(historyBytes(), neededBytes) <= historyBudget_.totalLimitBytes;
    }
    if (satAdd64(historyBytes(), neededBytes) > historyBudget_.totalLimitBytes && !activeTransfer_.active) {
        enforceHistoryBudget(nullptr, neededBytes, preserveRedo, pinnedLeaseId);
    }
    return satAdd64(historyBytes(), neededBytes) <= historyBudget_.totalLimitBytes;
}

void SceneStore::finishControlGesture(u64 gesture) {
    if (controlRedo_.gesture && (!gesture || controlRedo_.gesture == gesture)) dropRedoHistory();
}

bool SceneStore::dropRedoHistory() {
    if (history_.recording() || activeTransfer_.active) return false;
    controlRedo_ = {};
    auto& redo = history_.branch(false);
    if (!redo.empty()) {
        for (const auto& e : redo) {
            evictHostLeases(e);
            adjustHistoryTextureLeases(e, false);
            adjustHistoryMeshLeases(e, false);
        }
        history_.forgetRedo();
        recomputeHistoryByteTotals();
        refreshHistoryTextureBytes();
        ++historyEvictionRevision_;
    }
    return true;
}

bool SceneStore::joinLastTwoUiLeases(u64 firstLeaseId) {
    if (!firstLeaseId || history_.recording() || activeTransfer_.active) return false;
    const size_t i = history_.since(firstLeaseId);
    auto& branch = history_.branch(true);
    if (i + 2u != branch.size() || branch[i].seq != firstLeaseId || branch[i + 1u].seq != firstLeaseId + 1u) {
        return false;
    }
    if (branch[i].ops.size() != 1u || branch[i + 1u].ops.size() != 1u) return false;
    const auto* a = std::get_if<HistoryHostLeaseOp>(&branch[i].ops.front());
    auto* b = std::get_if<HistoryHostLeaseOp>(&branch[i + 1u].ops.front());
    if (!a || !b || a->kind != HostLeaseKind::UiSnapshot || b->kind != HostLeaseKind::UiSnapshot) {
        return false;
    }
    // Keep the original before-image leaseId & byte charge; evict the superseded second lease.
    const u64 droppedLease = b->leaseId;
    b->leaseId     = a->leaseId;
    b->approxBytes = a->approxBytes;
    b->uiBytes     = a->uiBytes;
    b->flags       = a->flags;
    branch.erase(branch.end() - 2);
    if (hostLeases_.evictLease && droppedLease != 0u && droppedLease != b->leaseId) {
        hostLeases_.evictLease(droppedLease, HostLeaseKind::UiSnapshot);
    }
    recomputeHistoryByteTotals();
    return true;
}

bool SceneStore::admitHostTransfer(bool /*isUndo*/, u64 incomingUiBytes, u64 fixedBytes) const noexcept {
    const u64 totalLimit = historyBudget_.totalLimitBytes;
    if (totalLimit < UINT64_MAX && fixedBytes > totalLimit) return false;
    const u64 remTotal = (totalLimit < UINT64_MAX) ? (totalLimit - fixedBytes) : UINT64_MAX;
    const u64 capacity = std::min(historyBudget_.uiLimitBytes, remTotal);
    return editor::historyCut({1u, 1u}, {0u, 0u}, incomingUiBytes, capacity).action != editor::HistoryAction::Blocked;
}

void SceneStore::trimHostHistory(u32 keepUndo, u32 keepRedo, u64 externalBytes, u64 reservedBytes) {
    hostExternalBytes_ = externalBytes;
    hostReservedBytes_ = reservedBytes;
    if (history_.recording() || activeTransfer_.active) return;
    const u64 totalLimit = historyBudget_.totalLimitBytes;
    const u64 uiLimit    = historyBudget_.uiLimitBytes;
    for (;;) {
        const u64 curTotal   = historyBytes();
        const u64 curUi      = satAdd64(historyUiBytes_, hostExternalBytes_);
        const bool overTotal = totalLimit < UINT64_MAX && curTotal > totalLimit;
        const bool overUi    = uiLimit < UINT64_MAX && curUi > uiLimit;
        if (!overTotal && !overUi) break;
        const u64 bytesForCut = overTotal ? curTotal : curUi;
        const u64 limitForCut = overTotal ? totalLimit : uiLimit;
        const auto cut = editor::historyCut({history_.depth(true), keepUndo},
                                            {history_.depth(false), keepRedo},
                                            bytesForCut, limitForCut);
        if (cut.action == editor::HistoryAction::Keep || cut.action == editor::HistoryAction::Blocked) break;
        const bool fromUndo = (cut.action == editor::HistoryAction::RetireUndo);
        auto& stack = history_.branch(fromUndo);
        std::vector<u64> weights;
        weights.reserve(cut.available);
        for (size_t i = 0u; i < cut.available; ++i) {
            weights.push_back(overTotal ? computeEntryBytes(stack[i]) : stack[i].uiBytes());
        }
        const size_t n = editor::history::computeBudgetEvictionPrefix(
            weights, cut.available, cut.count, bytesForCut, limitForCut, historyBudget_.hysteresisDenom);
        if (n == 0u) break;
        for (size_t i = 0u; i < n; ++i) {
            evictHostLeases(stack[i]);
            adjustHistoryTextureLeases(stack[i], false);
            adjustHistoryMeshLeases(stack[i], false);
        }
        history_.retire(fromUndo, n);
        recomputeHistoryByteTotals();
        refreshHistoryTextureBytes();
        ++historyEvictionRevision_;
    }
}

bool SceneStore::cancelAtomicBatch() {
    if (!history_.recording()) return false;
    cancelTransfer();
    for (const auto& entry : history_.pending()) {
        evictHostLeases(entry);
        adjustHistoryTextureLeases(entry, false);
        adjustHistoryMeshLeases(entry, false);
    }
    history_.close();
    batchSelection_ = {};
    recomputeHistoryByteTotals();
    refreshHistoryTextureBytes();
    return true;
}

u64 SceneStore::keepRedoUiCount() const noexcept {
    for (size_t i = history_.branch(false).size(); i-- > 0;) {
        u64 n = 0u;
        for (const auto& op : history_.branch(false)[i].ops) {
            if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&op); hl && hl->kind == HostLeaseKind::UiSnapshot) ++n;
        }
        if (n) return n;
    }
    return 0u;
}

u32 SceneStore::keepRedoUiEntryCount() const noexcept {
    const auto& redo = history_.branch(false);
    u32 suffix = 0u;
    for (size_t i = redo.size(); i-- > 0;) {
        ++suffix;
        for (const auto& op : redo[i].ops) {
            if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&op); hl && hl->kind == HostLeaseKind::UiSnapshot) return suffix;
        }
    }
    return 0u;
}

void SceneStore::clearHistory() {
    controlHistory_ = {};
    controlRedo_ = {};
    controlSampleGesture_ = 0;
    controlPreview_.reset();
    if (history_.recording()) { history_.failed = true; return; }
    cancelTransfer();
    const bool hadEntries = !history_.branch(true).empty() || !history_.branch(false).empty();
    for (const auto& entry : history_.branch(true)) {
        evictHostLeases(entry);
        adjustHistoryTextureLeases(entry, false);
    }
    for (const auto& entry : history_.branch(false)) {
        evictHostLeases(entry);
        adjustHistoryTextureLeases(entry, false);
    }
    history_.clear();
    std::vector<HistoryTextureRef>{}.swap(historyTextureRefs_);
    std::unordered_map<u32, HistoryMeshSlotRefs>{}.swap(historyMeshRefs_);
    historyBytes_ = 0;
    historyUiBytes_ = 0;
    historyTextureBytes_ = 0;
    if (hadEntries) ++historyEvictionRevision_;
}

// Store both endpoints in their exact storage units. The write changes
// only translation, even if the linear frame has changed independently.
HistoryPositionOp HistoryPositionOp::capture(Guid128 owner, const SceneFrame& before, const SceneFrame& after) {
    const auto translation = [](const SceneFrame& f) {
        return Vec3d{f.values_[9], f.values_[10], f.values_[11]};
    };
    return {owner, {translation(before), translation(after)}, before.metreAxes_, after.metreAxes_};
}

bool HistoryPositionOp::apply(SceneFrame& frame, bool inverse) const {
    auto local = editor::unpackLocal(frame.values_);
    if (!editor::writePosition(local, change, inverse)) return false;
    std::copy_n(local.m + 12, 3, frame.values_.data() + 9);
    frame.metreAxes_ = inverse ? beforeMetres : afterMetres;
    return true;
}

// Moving a branch fixes the implicit origins of its groups, even if the
// move later returns to zero. Keep just the IDs first fixed by this edit.
void SceneStore::freezeGroupPivots(EntityId owner, std::vector<Guid128>& frozen) {
    if (!isAlive(owner) || (owner == frozenGroupRoot_ && frozenGroupRevision_ == structureRevision_)) return;
    const auto root = toDense(owner);
    if (kinds_[root] != EntityKind::Group) return;
    hierarchyWork_.clear();
    hierarchyWork_.push_back(root);
    for (size_t i = 0; i < hierarchyWork_.size(); ++i) {
        const auto slot = hierarchyWork_[i];
        if (kinds_[slot] == EntityKind::Group && !explicitPivots_[slot] && localPivots_[slot] == SceneFrame{}) {
            frozen.push_back(guids_[slot]);
            explicitPivots_[slot] = true;
        }
        if (kinds_[slot] != EntityKind::Cloner) {
            for (auto child : childSlotsOf(slot)) hierarchyWork_.push_back(child);
        }
    }
    frozenGroupRoot_ = owner;
    frozenGroupRevision_ = structureRevision_;
}

void SceneStore::replayGroupPivots(std::span<const Guid128> frozen, bool inverse) {
    if (inverse && !frozen.empty()) frozenGroupRoot_ = EntityId::invalid();
    for (const auto& guid : frozen) {
        const auto target = findByGuid(guid);
        if (!target.isValid()) continue;
        const auto slot = toDense(target);
        // Never overwrite an independent edit to the actual pivot.
        if (kinds_[slot] == EntityKind::Group && localPivots_[slot] == SceneFrame{}) explicitPivots_[slot] = !inverse;
    }
}

void SceneStore::replayFrozenPivots(std::span<const editor::transform::FrozenPivot> frozen, bool inverse) {
    if (inverse && !frozen.empty()) frozenGroupRoot_ = EntityId::invalid();
    for (const auto& fp : frozen) {
        const auto target = findByGuid(fp.owner);
        if (!target.isValid()) continue;
        const auto slot = toDense(target);
        // Soft conditional replay: never overwrite an independent edit to the actual pivot.
        if (kinds_[slot] == EntityKind::Group && localPivots_[slot] == fp.frame) explicitPivots_[slot] = !inverse;
    }
}

bool SceneStore::setObjectPositionMm(EntityId id, u32 axis, f64 value, bool objectSpace, bool recordUndo) {
    if (!isAlive(id)) return false;
    const u32 slot = toDense(id);
    const u32 parent = parentSlots_[slot];
    const auto reference = parent == kInvalidU32 || kinds_[parent] == EntityKind::Cloner
                             ? Mat4d::identity() : liveWorldFrame(parent).millimetres();
    const auto before = localTransforms_[slot];
    auto local = before.millimetres();
    editor::PositionChange edit{};
    const auto result = editor::placePosition(local, reference, localPivots_[slot].millimetres().translationVec(),
                                              axis, value, objectSpace, edit);
    if (result == editor::PositionResult::Invalid) return false;
    if (result == editor::PositionResult::Unchanged) return true;
    if (!editor::writePosition(local, edit, false)) return false;
    editor::PackedFrame packed{};
    if (!editor::packLocal(local, packed)) return false;
    const auto after = before.updatedMm(packed);
    setLocalTransform(id, after);
    livePoseOverridden_.erase(guids_[slot]);
    if (recordUndo) {
        HistoryEntry history{};
        history.label = "Position";
        auto op = HistoryPositionOp::capture(guids_[slot], before, after);
        freezeGroupPivots(id, op.frozenGroupPivots);
        history.ops.emplace_back(std::move(op));
        commitHistory(std::move(history));
    }
    return true;
}

bool SceneStore::appendTransformBatch(HistoryEntry& history, const TransformDeltaEntry& entry, bool freezePivots) {
    using namespace editor::transform;
    if (entry.items.empty()) return false;
    std::vector<TransformRequest> reqs;
    reqs.reserve(entry.items.size());
    for (const auto& item : entry.items) {
        if (!item.finite()) return false;
        Guid128 g = item.guid;
        if (!g.isValid() && isAlive(item.id)) g = guids_[handles_.toDense(item.id)];
        if (!g.isValid()) return false;
        TransformRequest r{};
        r.owner = g;
        if (item.affectsPivot) {
            r.mask               = Pivot;
            r.beforePivotPresent = true;
            r.afterPivotPresent  = true;
            r.beforePivot        = item.beforePivot;
            r.afterPivot         = item.afterPivot;
        } else {
            r.mask        = Local;
            r.beforeLocal = item.beforeLocal;
            r.afterLocal  = item.afterLocal;
        }
        reqs.push_back(r);
    }

    TransformBatch planned;
    if (planTransformBatch(reqs, {}, planned) != BatchPlanStatus::Ok) return false;
    if (planned.empty()) return false;

    std::vector<Guid128> frozenGuids = entry.frozenGroupPivots;
    if (freezePivots) {
        for (const auto& edit : planned.edits) {
            if ((edit.mask & Local) && !(edit.mask & Pivot)) {
                const EntityId id = findByGuid(edit.owner);
                if (id.isValid()) freezeGroupPivots(id, frozenGuids);
            }
        }
    }
    if (!frozenGuids.empty()) {
        std::vector<FrozenPivot> frozen;
        frozen.reserve(frozenGuids.size());
        for (const auto& fg : frozenGuids) {
            if (fg.isValid()) frozen.push_back(FrozenPivot{fg, false, SceneFrame{}});
        }
        if (planTransformBatch(reqs, frozen, planned) != BatchPlanStatus::Ok || planned.empty()) return false;
    }
    for (const auto& edit : planned.edits) {
        if (edit.mask & Local) livePoseOverridden_.erase(edit.owner);
    }
    history.ops.emplace_back(std::move(planned));
    return true;
}

void SceneStore::applyLivePose(EntityId id, const SceneFrame& local) {
    const auto slot = handles_.toDense(id);
    const auto guid = guids_[slot];
    if (controlPreview_) {
        const auto& before = localTransforms_[slot];
        if (before != local) controlPreview_->items.push_back({id, before, local});
    } else if (guid.isValid()) {
        livePoseOverridden_.insert(guid);
    }
    setLocalTransform(id, local);
}

void SceneStore::endControlPreview(std::vector<u8>* hostPayload) {
    if (!controlPreview_) return;
    auto preview = std::move(*controlPreview_);
    controlPreview_.reset();
    HistoryEntry entry{};
    if (!appendTransformBatch(entry, preview, false)) return;
    if (hostPayload) {
        editor::transform::encodeTransformBatch(
            std::get<editor::transform::TransformBatch>(entry.ops.front()), *hostPayload);
    } else {
        entry.label = "Scene Control";
        commitHistory(std::move(entry));
    }
}

void SceneStore::commitTransformDelta(TransformDeltaEntry&& entry) {
    if (entry.items.empty()) return;
    HistoryEntry h{};
    h.label = entry.items[0].affectsPivot ? "Pivot" : "Transform";
    if (!appendTransformBatch(h, entry, true)) return;
    commitHistory(std::move(h));
}

void SceneStore::commitHistory(HistoryEntry&& entry) {
    if (entry.ops.empty()) return;
    prepareHistoryTextureLeases(entry);
    const u64 entryTotal = computeEntryBytes(entry);
    const u64 entryUi    = entry.uiBytes();
    // Retain every staged inverse, including the edit that first exceeded
    // the batch budget. The dispatcher will replay it before releasing it.
    if (!history_.recording() &&
        ((historyBudget_.totalLimitBytes < UINT64_MAX && entryTotal > historyBudget_.totalLimitBytes) ||
         (historyBudget_.uiLimitBytes < UINT64_MAX && entryUi > historyBudget_.uiLimitBytes))) {
        // The edit itself has already succeeded. An unrecordable edit is a
        // history barrier, never permission to exceed the hard memory cap or
        // replay older entries across a state we cannot restore.
        clearHistory();
        evictHostLeases(entry);
        entry = {};
        return;
    }
    // A branch may still need an image referenced by the discarded Redo
    // records. Publish the new lease before releasing the old one.
    adjustHistoryTextureLeases(entry, true);
    adjustHistoryMeshLeases(entry, true);
    publishHistory(std::move(entry));
}

void SceneStore::publishHistory(HistoryEntry&& entry) {
    historyBytes_   = satAdd64(historyBytes_, computeEntryBytes(entry));
    historyUiBytes_ = satAdd64(historyUiBytes_, entry.uiBytes());
    const bool hold = controlSampleGesture_ && !history_.recording() && history_.depth(false);
    const auto seq = history_.append(std::move(entry), [&](const auto& discarded) {
        for (const auto& e : discarded) {
            const u64 eb = computeEntryBytes(e);
            const u64 eu = e.uiBytes();
            historyBytes_   = historyBytes_ > eb ? historyBytes_ - eb : 0u;
            historyUiBytes_ = historyUiBytes_ > eu ? historyUiBytes_ - eu : 0u;
            evictHostLeases(e);
            adjustHistoryTextureLeases(e, false);
            adjustHistoryMeshLeases(e, false);
        }
        ++historyEvictionRevision_;
    }, hold);
    if (hold && !controlRedo_.gesture) controlRedo_ = {controlSampleGesture_, seq};
    if (!history_.recording() && !hold) controlRedo_ = {};
    refreshHistoryTextureBytes();
    enforceHistoryBudget();
}

// A slider can emit several commands per input, including a pose and a
// separate follower. Fold only two *complete* adjacent copies of the same
// sequence of absolute writes. A partial repeat remains fully replayable.
namespace {
using LocalBatch = editor::transform::TransformBatch;
using SplineChange = MetaBeforeAfter<SplineNodeData>;

bool sameControlSpline(const SplineNodeData& a, const SplineNodeData& b) {
    const auto number = [](f64 x, f64 y) { return std::bit_cast<u64>(x) == std::bit_cast<u64>(y); };
    const auto point = [&](Vec3d p, Vec3d q) { return number(p.x,q.x) && number(p.y,q.y) && number(p.z,q.z); };
    const auto& x = a.cage;
    const auto& y = b.cage;
    return a.isSurfacePatch == b.isSurfacePatch && a.patchMode == b.patchMode && a.subdiv == b.subdiv &&
        a.autoLod == b.autoLod && number(a.approxAngleDeg,b.approxAngleDeg) &&
        x.version == y.version && x.nextId == y.nextId && number(x.approxAngle,y.approxAngle) &&
        std::ranges::equal(x.vertices, y.vertices, [&](const SplineVertex& p, const SplineVertex& q) {
            return p.id == q.id && point(p.pos,q.pos);
        }) &&
        std::ranges::equal(x.segments, y.segments, [&](const SplineSegment& p, const SplineSegment& q) {
            return p.id == q.id && p.a == q.a && p.b == q.b && point(p.ha,q.ha) && point(p.hb,q.hb) &&
                p.sequence == q.sequence && p.soft == q.soft && p.hasSoft == q.hasSoft &&
                p.boundary == q.boundary && p.hasBoundary == q.hasBoundary &&
                p.approxAngle.has_value() == q.approxAngle.has_value() &&
                (!p.approxAngle || number(*p.approxAngle,*q.approxAngle));
        }) &&
        std::ranges::equal(x.sequences, y.sequences, [](const SplineSequence& p, const SplineSequence& q) {
            return p.id == q.id && p.first == q.first && p.closed == q.closed && p.segments == q.segments;
        }) &&
        std::ranges::equal(x.freeHandles, y.freeHandles, [&](const SplineFreeHandle& p, const SplineFreeHandle& q) {
            return p.vertex == q.vertex && point(p.in,q.in) && point(p.out,q.out);
        }) &&
        std::ranges::equal(x.sourceCells, y.sourceCells, [](const SplineCell& p, const SplineCell& q) {
            return p.gridKind == q.gridKind && p.hasPlanar == q.hasPlanar && p.planar == q.planar &&
                std::ranges::equal(p.loops, q.loops, [](const auto& left, const auto& right) {
                    return std::ranges::equal(left, right, [](const SplineCellEdgeRef& l, const SplineCellEdgeRef& r) {
                        return l.edge == r.edge && l.reversed == r.reversed;
                    });
                });
        });
}

// A wrapper containing selection, hierarchy or any other metadata cannot be
// replaced by a plain history batch. Keep it intact in the ordered journal.
std::vector<u8>* controlPayload(std::span<const u8> snapshot, hash::FrameValue& root) {
    if (!hash::readParametersSnapshot(snapshot, root) || !root.isObject() || root.objectVal.size() != 1) return nullptr;
    auto& [key, data] = root.objectVal.front();
    if (key != "historyBatch" || data.kind != hash::FrameValue::Kind::TypedBytes || data.typedVal.arrayKind != 0)
        return nullptr;
    return &data.typedVal.bytes;
}

struct ControlFold {
    // Repeating the same channel twice in one period needs its intermediate
    // preconditions. A local frame and a spline on the same owner are independent.
    // A follower can enter or leave the moving set at any point in the
    // drag. The first occurrence fixes slot order. Observe the chain of local
    // preconditions before replacing either entry or evicting a host lease.
    struct Slot { size_t group, index; };
    static constexpr size_t added = SIZE_MAX;
    std::unordered_map<Guid128, Slot, Guid128Hash> locals;
    std::unordered_set<Guid128, Guid128Hash> shapes;
    bool changed = false;
    bool returnedLocal = false;

    static bool equal(const SceneFrame& a, const SceneFrame& b) {
        return a.metreAxes() == b.metreAxes() &&
            std::memcmp(a.rawValues().data(), b.rawValues().data(), sizeof(editor::PackedFrame)) == 0;
    }

    bool transforms(const LocalBatch& first, const LocalBatch& last) {
        if (!last.frozenPivots.empty() || first.edits.empty() || last.edits.empty()) return false;
        const size_t group = locals.size();
        for (size_t i = 0; i < first.edits.size(); ++i) {
            const auto& a = first.edits[i];
            if (a.mask != editor::transform::Local || !locals.emplace(a.owner, Slot{group, i}).second)
                return false;
        }
        size_t count = first.edits.size();
        for (const auto& b : last.edits) {
            if (b.mask != editor::transform::Local) return false;
            const auto [it, fresh] = locals.try_emplace(b.owner, Slot{group, added});
            if (fresh) { ++count; continue; }
            const Slot slot = it->second;
            if (slot.group != group || slot.index == added) return false;
            const auto& a = first.edits[slot.index];
            if (!equal(a.afterLocal, b.beforeLocal)) return false;
            if (equal(a.beforeLocal, b.afterLocal)) {
                if (!first.frozenPivots.empty()) return false;
                --count;
            }
        }
        if (count) changed = true;
        else returnedLocal = true;
        // An empty batch may disappear with the whole gesture, never alone
        // when there are other commands that rely on its position.
        return !returnedLocal || !changed;
    }

    void finishTransform(LocalBatch& first, const LocalBatch& last) const {
        for (const auto& b : last.edits) {
            const size_t i = locals.find(b.owner)->second.index;
            if (i == added) first.edits.push_back(b);
            else first.edits[i].afterLocal = b.afterLocal;
        }
        std::erase_if(first.edits, [](const auto& e) { return equal(e.beforeLocal, e.afterLocal); });
    }

    bool spline(const HistoryOp& a, const HistoryOp& b) {
        const auto* l = std::get_if<HistoryEntityMetaOp>(&a);
        const auto* r = std::get_if<HistoryEntityMetaOp>(&b);
        if (!l || !r || l->field != EntityMetaField::SplineData || r->field != l->field ||
            l->entityGuid != r->entityGuid || !shapes.insert(l->entityGuid).second) return false;
        const auto* first = std::get_if<SplineChange>(&l->payload);
        const auto* last = std::get_if<SplineChange>(&r->payload);
        if (!first || !last || !sameControlSpline(first->after, last->before)) return false;
        if (!changed) changed = !sameControlSpline(first->before, last->after);
        return true;
    }

    bool join(HostLeaseKind kind, SceneStore::ControlLeasePair& pair) {
        using namespace editor::history;
        if (kind == HostLeaseKind::TransformMeta) {
            LocalBatch a, b;
            if (!decodeTransformBatch(pair.first, a) || !decodeTransformBatch(pair.last, b) || !transforms(a, b))
                return false;
            if (returnedLocal) return true;
            finishTransform(a, b);
            return encodeTransformBatch(a, pair.combined);
        }
        hash::FrameValue left, right;
        auto* first = controlPayload(pair.first, left);
        const auto* last = controlPayload(pair.last, right);
        HistoryBatch a, b;
        if (!first || !last || !decodeHistoryBatch(*first, a) || !decodeHistoryBatch(*last, b) ||
            a.records.empty() || a.records.size() != b.records.size()) return false;
        for (size_t i = 0; i < a.records.size(); ++i) {
            auto* x = std::get_if<ParamDeltaEdit>(&a.records[i]);
            auto* y = std::get_if<ParamDeltaEdit>(&b.records[i]);
            if (!x || !y || !(x->flags & kParamHasParamsFv) ||
                (x->flags & ~(kParamHasParamsFv | kParamHasSplineBlob | kParamHasName)) ||
                x->flags != y->flags || x->owner != y->owner || !shapes.insert(x->owner).second ||
                x->beforeType != x->afterType || y->beforeType != y->afterType || x->afterType != y->beforeType ||
                x->afterName != y->beforeName || x->afterParamsFv != y->beforeParamsFv ||
                x->afterSplineBlob != y->beforeSplineBlob) return false;
            x->afterName = std::move(y->afterName);
            x->afterParamsFv = std::move(y->afterParamsFv);
            x->afterSplineBlob = std::move(y->afterSplineBlob);
            if (!changed) changed = !x->isNoOp();
        }
        // Return the complete HASH snapshot. Its encoded length can cross
        // a varint boundary independently of the raw FHB1 payload length.
        std::vector<u8> encoded;
        return encodeHistoryBatch(a, *first) && hash::encodeFrameValue(left, encoded) &&
            hash::appendHashRecord(pair.combined, hash::K::parameters, hash::RecordType::Value, encoded, false);
    }
};
} // namespace

SceneStore::ControlSample SceneStore::recordControlSample(u64 gesture, UndoMark first,
                                                          std::vector<ControlLeasePair>* leases) {
    controlSampleGesture_ = 0;
    auto& undo = history_.branch(true);
    if (!gesture || !first.seq || history_.recording() || activeTransfer_.active || historyReplay_ ||
        undo.empty() || undo.back().seq < first.seq) return ControlSample::Recorded;
    if (undo.back().seq != first.seq) {
        // A non-atomic API call can issue more than one independent edit.
        // Group only the completed suffix whose first sequence survived.
        const auto start = history_.since(first.seq);
        if (start >= undo.size() || undo[start].seq != first.seq) return ControlSample::Recorded;
        coalesceUndoEntriesSince(start, "Scene Control");
        if (undo.empty() || undo.back().seq != first.seq) return ControlSample::Recorded;
    }
    auto& src = undo.back();
    const size_t n = undo.size();
    if (n < 2 || controlHistory_.gesture != gesture || controlHistory_.replay != historyReplayRevision_ ||
        controlHistory_.seq != undo[n - 2].seq || controlHistory_.next != first.seq) {
        controlHistory_ = {gesture, src.seq, historyReplayRevision_, history_.mark(), src.ops.size(), 0};
        return ControlSample::Recorded;
    }
    auto& dst = undo[n - 2];
    const size_t total = dst.ops.size() + src.ops.size();
    auto period = controlHistory_.period;
    // Look for the first sample width at the next possible start. An
    // unsuccessful complete comparison consumes a doubling of the prefix.
    // Partial samples cost only their append, even on heterogeneous input.
    if (period && total - period > period) period = 0;
    if (!period && src.ops.size() == controlHistory_.firstWidth) period = dst.ops.size();
    auto append = [&] {
        coalesceUndoEntriesSince(n - 2, "Scene Control");
        controlHistory_.period = period;
        controlHistory_.next = history_.mark();
        return ControlSample::Recorded;
    };
    if (!period || total - period != period) return append();
    const size_t width = period;
    period = 0;
    if (dst.hasAuthor || src.hasAuthor || !dst.textureLeases.empty() || !src.textureLeases.empty())
        return append();
    auto next = [&](size_t i) -> HistoryOp& {
        const size_t j = i + width;
        return j < dst.ops.size() ? dst.ops[j] : src.ops[j - dst.ops.size()];
    };
    // Only the journal knows the exact previous sequence and the replay
    // barrier. Ask the host for those payloads, never for a guessed ID range.
    const bool request = leases && leases->empty();
    if (leases && !request && leases->size() != width) return append();
    ControlFold fold;
    for (size_t i = 0; i < width; ++i) {
        const auto& a = dst.ops[i];
        const auto& b = next(i);
        if (leases) {
            const auto* l = std::get_if<HistoryHostLeaseOp>(&a);
            const auto* r = std::get_if<HistoryHostLeaseOp>(&b);
            if (!l || !r || l->kind != r->kind ||
                (l->kind != HostLeaseKind::UiSnapshot && l->kind != HostLeaseKind::TransformMeta) ||
                l->flags != kLeaseHasAsyncApply || r->flags != l->flags) return append();
            if (request) {
                auto& pair = leases->emplace_back();
                pair.retained = l->leaseId;
                pair.next = r->leaseId;
            } else {
                auto& pair = (*leases)[i];
                if (pair.retained != l->leaseId || pair.next != r->leaseId || pair.first.size() > l->approxBytes ||
                    pair.last.size() > r->approxBytes || !fold.join(l->kind, pair)) return append();
            }
        } else if (const auto* x = std::get_if<LocalBatch>(&a)) {
            const auto* y = std::get_if<LocalBatch>(&b);
            if (!y || !fold.transforms(*x, *y)) return append();
        } else if (!fold.spline(a,b)) {
            return append();
        }
    }
    if (request) return ControlSample::NeedLeases;
    if (fold.changed && fold.returnedLocal) return append();

    const u64 oldBytes = computeEntryBytes(dst) + computeEntryBytes(src);
    const u64 oldUi = dst.uiBytes() + src.uiBytes();
    historyBytes_ -= oldBytes;
    historyUiBytes_ -= oldUi;
    if (!fold.changed) {
        evictHostLeases(src);
        evictHostLeases(dst);
        if (controlRedo_.gesture == gesture && controlRedo_.seq == dst.seq) controlRedo_ = {};
        undo.resize(n - 2);
        controlHistory_ = {};
        return ControlSample::Recorded;
    }
    for (size_t i = 0; i < width; ++i) {
        if (leases) {
            auto& lease = std::get<HistoryHostLeaseOp>(dst.ops[i]);
            const auto& pair = (*leases)[i];
            lease.approxBytes = lease.approxBytes - pair.first.size() + pair.combined.size();
            if (lease.kind == HostLeaseKind::UiSnapshot) lease.uiBytes = lease.approxBytes;
            const auto& discarded = std::get<HistoryHostLeaseOp>(next(i));
            if (hostLeases_.evictLease) hostLeases_.evictLease(discarded.leaseId, discarded.kind);
        } else if (auto* x = std::get_if<LocalBatch>(&dst.ops[i])) {
            fold.finishTransform(*x, std::get<LocalBatch>(next(i)));
        } else {
            auto after = [](HistoryOp& op) -> SplineNodeData& {
                return std::get<SplineChange>(std::get<HistoryEntityMetaOp>(op).payload).after;
            };
            after(dst.ops[i]) = std::move(after(next(i)));
        }
    }
    dst.ops.resize(width);
    undo.pop_back();
    historyBytes_ = satAdd64(historyBytes_, computeEntryBytes(dst));
    historyUiBytes_ = satAdd64(historyUiBytes_, dst.uiBytes());
    controlHistory_.period = width;
    controlHistory_.next = history_.mark();
    return ControlSample::Replaced;
}

void SceneStore::coalesceUndoEntriesSince(UndoMark mark, std::string label) {
    coalesceUndoEntriesSince(history_.since(mark.seq), std::move(label));
}

void SceneStore::coalesceUndoEntriesSince(size_t startDepth, std::string label) {
    auto& undo = history_.branch(true);
    if (history_.recording() || startDepth >= undo.size() || undo.size() - startDepth < 2u) return;
    auto& dst = undo[startDepth];
    // Appending by move keeps each transferred payload. A reserve can
    // instead copy the retained prefix if an alternative has a throwing
    // move constructor, changing capacities of its nested allocations.
    const bool exact = historyBudget_.exactHostLeaseBytes;
    bool host = false;
    size_t ops = 0, textures = 0;
    for (size_t i = startDepth; i < undo.size(); ++i) {
        const auto& entry = undo[i];
        ops += entry.ops.size();
        textures += entry.textureLeases.size();
        host |= exact && entry.hasHostLease();
    }
    const bool remeasure = !host && ops > dst.ops.capacity() &&
                           !std::is_nothrow_move_constructible_v<HistoryOp>;
    const auto charge = [remeasure](const HistoryEntry& e) {
        return remeasure ? e.approxBytes() : e.storageBytes();
    };
    u64 removed = 0;
    for (size_t i = startDepth; i < undo.size(); ++i) {
        const auto& entry = undo[i];
        if (!host) removed += charge(entry);
        else if (!entry.hasHostLease()) removed += entry.approxBytes();
    }
    auto reserve = [](auto& rows, size_t count) {
        const size_t capacity = rows.capacity();
        if (count > capacity)
            rows.reserve(std::max(count, capacity + std::min(capacity / 2, rows.max_size() - capacity)));
    };
    reserve(dst.ops, ops);
    reserve(dst.textureLeases, textures);
    dst.label = std::move(label);
    for (size_t i = startDepth + 1; i < undo.size(); ++i) {
        auto& src = undo[i];
        dst.hasAuthor |= src.hasAuthor;
        dst.ops.insert(dst.ops.end(), std::make_move_iterator(src.ops.begin()), std::make_move_iterator(src.ops.end()));
        dst.textureLeases.insert(dst.textureLeases.end(), src.textureLeases.begin(), src.textureLeases.end());
    }
    undo.resize(startDepth + 1);
    historyBytes_ = satAdd64(historyBytes_ - removed, host ? 0u : charge(dst));
    enforceHistoryBudget();
}

bool SceneStore::beginAtomicBatch(size_t calls, u64 byteLimit) {
    if (history_.recording() || historyReplay_ || activeTransfer_.active) return false;
    const auto limit = std::min(byteLimit, historyBudget_.totalLimitBytes);
    const auto used = historyBytes();
    if (limit < UINT64_MAX && (used > limit || (!historyBudget_.exactHostLeaseBytes && calls > (limit - used) / sizeof(HistoryEntry)))) return false;
    if (historyBudget_.uiLimitBytes < UINT64_MAX && satAdd64(historyUiBytes_, hostExternalBytes_) > historyBudget_.uiLimitBytes) return false;
    HistorySelection selection;
#if defined(__cpp_exceptions)
    try {
#endif
        const auto selected = selectionOrder();
        const u64 selReserve = historyBudget_.exactHostLeaseBytes ? 0u : (selected.size() * sizeof(Guid128));
        if (limit < UINT64_MAX && selReserve > (limit - used - calls * sizeof(HistoryEntry))) return false;
        selection.ordered.reserve(selected.size());
        for (const auto id : selected) selection.ordered.push_back(guids_[handles_.toDense(id)]);
        if (isAlive(primarySelected_)) selection.primary = guids_[handles_.toDense(primarySelected_)];
        const u64 reserveUsed = historyBudget_.exactHostLeaseBytes
            ? std::min(used, limit)
            : satAdd64(used, selection.ordered.capacity() * sizeof(Guid128));
        const size_t reserveCalls = historyBudget_.exactHostLeaseBytes ? 0u : calls;
        if (!history_.begin(reserveCalls, limit, reserveUsed)) return false;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
#endif
    batchSelection_ = std::move(selection);
    return true;
}

bool SceneStore::commitAtomicBatch() {
    if (!history_.recording() || history_.failed) return false;
    auto& entries = history_.pending();
    if (entries.empty()) { history_.close(); batchSelection_ = {}; return true; }

    HistoryEntry combined;
    combined.label = "Atomic Batch";
    size_t ops = 0, leases = 0;
    u64 stagedBytes = 0;
    u64 stagedUi = 0;
    for (const auto& entry : entries) {
        ops += entry.ops.size();
        combined.hasAuthor |= entry.hasAuthor;
        leases += entry.textureLeases.size();
        stagedBytes = satAdd64(stagedBytes, computeEntryBytes(entry));
        stagedUi    = satAdd64(stagedUi, entry.uiBytes());
    }
    if (historyBudget_.uiLimitBytes < UINT64_MAX && satAdd64(historyUiBytes_, hostExternalBytes_) > historyBudget_.uiLimitBytes) return false;
    // Reserve all merge scratch before moving any inverse. A single entry
    // transfers its vectors directly. The old Redo branch is still live.
    const u64 scratch = (historyBudget_.exactHostLeaseBytes || entries.size() == 1)
        ? 0u : ops * sizeof(HistoryOp) + leases * sizeof(Guid128);
    const u64 commitUsed = historyBudget_.exactHostLeaseBytes
        ? std::min(historyBytes(), history_.limit) : historyBytes();
#if defined(__cpp_exceptions)
    try {
#endif
        if (history_.limit < UINT64_MAX && (historyBytes() > history_.limit || scratch > history_.limit - historyBytes())) {
            return false;
        }
        if (!history_.prepareCommit(commitUsed, scratch)) return false;
        if (entries.size() > 1) {
            combined.ops.reserve(ops);
            combined.textureLeases.reserve(leases);
        }
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
#endif
    if (entries.size() == 1) {
        combined.textureLeases = std::move(entries.front().textureLeases);
    } else {
        for (auto& entry : entries) {
            combined.textureLeases.insert(combined.textureLeases.end(), entry.textureLeases.begin(), entry.textureLeases.end());
        }
        // Transfer every lease (including repeated owners) with its reference
        // count. No image can be freed between staging and publication.
    }
    historyBytes_   = historyBytes_ > stagedBytes ? historyBytes_ - stagedBytes : 0u;
    historyUiBytes_ = historyUiBytes_ > stagedUi ? historyUiBytes_ - stagedUi : 0u;
    history_.combine(combined);
    batchSelection_ = {};
    publishHistory(std::move(combined));
    return true;
}

bool SceneStore::rollbackAtomicBatch() {
    if (!history_.recording()) return false;
    const auto res = beginAtomicRollback();
    return res.kind == TransferStepResult::Kind::Done;
}

void SceneStore::enforceHistoryBudget(const std::vector<HistoryEntry>* protectedBranch,
                                      u64 extraNeededBytes,
                                      bool protectRedo,
                                      u64 pinnedLeaseId) {
    if (history_.recording()) {
        if ((history_.limit > 0u && satAdd64(historyBytes(), extraNeededBytes) > history_.limit) ||
            (historyBudget_.uiLimitBytes < UINT64_MAX && satAdd64(historyUiBytes_, hostExternalBytes_) > historyBudget_.uiLimitBytes)) {
            history_.failed = true;
        }
        return;
    }
    const u64 totalLimit = historyBudget_.totalLimitBytes;
    const u64 uiLimit    = historyBudget_.uiLimitBytes;
    // Include unused stack capacity and both branches. Prefer releasing empty
    // slots before discarding another chronological action.
    if (!historyBudget_.exactHostLeaseBytes && totalLimit < UINT64_MAX && satAdd64(historyBytes(), extraNeededBytes) > totalLimit) {
        history_.branch(true).shrink_to_fit();
        history_.branch(false).shrink_to_fit();
        historyTextureRefs_.shrink_to_fit();
    }
    for (;;) {
        const u64 curTotal   = satAdd64(historyBytes(), extraNeededBytes);
        const u64 curUi      = satAdd64(historyUiBytes_, hostExternalBytes_);
        const bool overTotal = totalLimit < UINT64_MAX && curTotal > totalLimit;
        const bool overUi    = uiLimit < UINT64_MAX && curUi > uiLimit;
        if (!overTotal && !overUi) break;

        size_t keepUndo = (protectedBranch == &history_.branch(true)) ? 1u : 0u;
        size_t keepRedo = (protectedBranch == &history_.branch(false)) ? 1u : 0u;
        if (protectRedo) keepRedo = history_.depth(false);
        if (pinnedLeaseId != 0u) {
            const auto pinSuffix = [&](const std::vector<HistoryEntry>& branch, size_t& keep) {
                for (size_t i = 0u; i < branch.size(); ++i) {
                    if (entryContainsLease(branch[i], pinnedLeaseId)) {
                        keep = std::max(keep, branch.size() - i);
                        break;
                    }
                }
            };
            pinSuffix(history_.branch(true), keepUndo);
            pinSuffix(history_.branch(false), keepRedo);
        }

        const u64 bytesForCut = overTotal ? curTotal : curUi;
        const u64 limitForCut = overTotal ? totalLimit : uiLimit;
        const auto cut = editor::historyCut({history_.depth(true), keepUndo},
                                            {history_.depth(false), keepRedo},
                                            bytesForCut, limitForCut);
        using enum editor::HistoryAction;
        if (cut.action == Keep) break;
        if (cut.action == Blocked) {
            // Never cannibalize a just-transferred Undo/Redo entry (C-16) or caller-protected reserve.
            if (!protectedBranch && extraNeededBytes == 0u && !protectRedo && pinnedLeaseId == 0u && !overUi) clearHistory();
            break;
        }
        const bool fromUndo = (cut.action == RetireUndo);
        auto& stack = history_.branch(fromUndo);
        size_t n = 0;
        if (historyTextureRefs_.empty() || !overTotal) {
            std::vector<u64> weights;
            weights.reserve(cut.available);
            for (size_t i = 0; i < cut.available; ++i) {
                weights.push_back(overTotal ? computeEntryBytes(stack[i]) : stack[i].uiBytes());
            }
            n = editor::history::computeBudgetEvictionPrefix(weights, cut.available, cut.count,
                                                             bytesForCut, limitForCut, historyBudget_.hysteresisDenom);
            for (size_t i = 0; i < n; ++i) {
                const auto& victim = stack[i];
                const u64 vb = computeEntryBytes(victim);
                const u64 vu = victim.uiBytes();
                historyBytes_   = historyBytes_ > vb ? historyBytes_ - vb : 0u;
                historyUiBytes_ = historyUiBytes_ > vu ? historyUiBytes_ - vu : 0u;
                evictHostLeases(victim);
                adjustHistoryTextureLeases(victim, false);
                adjustHistoryMeshLeases(victim, false);
            }
        } else {
            // The linked texture charge can fall as an entry releases its last
            // lease. Recheck the actual resident cost while freeing one prefix.
            const auto target = historyBudget_.hysteresisDenom > 0u
                ? (totalLimit - totalLimit / historyBudget_.hysteresisDenom) : totalLimit;
            do {
                const auto& victim = stack[n++];
                const u64 vb = computeEntryBytes(victim);
                const u64 vu = victim.uiBytes();
                historyBytes_   = historyBytes_ > vb ? historyBytes_ - vb : 0u;
                historyUiBytes_ = historyUiBytes_ > vu ? historyUiBytes_ - vu : 0u;
                evictHostLeases(victim);
                adjustHistoryTextureLeases(victim, false);
                adjustHistoryMeshLeases(victim, false);
                if (!victim.textureLeases.empty()) refreshHistoryTextureBytes();
            } while (n < cut.count || (n < cut.available && satAdd64(historyBytes(), extraNeededBytes) > target &&
                     (satAdd64(historyBytes(), extraNeededBytes) > totalLimit || n + 1 < cut.available)));
        }
        if (n == 0u) break;
        history_.retire(fromUndo, n);
        if (!historyBudget_.exactHostLeaseBytes && satAdd64(historyBytes(), extraNeededBytes) > totalLimit) stack.shrink_to_fit();
        if (historyMeshRefs_.empty()) std::unordered_map<u32, HistoryMeshSlotRefs>{}.swap(historyMeshRefs_);
        refreshHistoryTextureBytes();
        ++historyEvictionRevision_;
    }
}

void SceneStore::adjustHistoryMeshEntityRef(u32 mi, Guid128 ownerGuid, bool retain) {
    if (mi == kInvalidU32) return;
    if (retain) {
        auto& s = historyMeshRefs_[mi];
        ++s.totalEntityRefs;
        if (s.multiGuids.ptr) {
            (*s.multiGuids.ptr)[ownerGuid] += 1u;
        } else if (s.singleCount == 0u) {
            s.singleGuid = ownerGuid;
            s.singleCount = 1u;
        } else if (s.singleGuid == ownerGuid) {
            ++s.singleCount;
        } else {
            s.multiGuids.ptr = std::make_unique<std::unordered_map<Guid128, u32, Guid128Hash>>();
            s.multiGuids.ptr->emplace(s.singleGuid, s.singleCount);
            (*s.multiGuids.ptr)[ownerGuid] += 1u;
            s.singleGuid = Guid128{};
            s.singleCount = 0u;
        }
    } else {
        auto it = historyMeshRefs_.find(mi);
        if (it == historyMeshRefs_.end()) return;
        auto& s = it->second;
        if (s.totalEntityRefs > 0u) --s.totalEntityRefs;
        if (s.multiGuids.ptr) {
            auto git = s.multiGuids.ptr->find(ownerGuid);
            if (git != s.multiGuids.ptr->end()) {
                if (git->second > 1u) --git->second;
                else s.multiGuids.ptr->erase(git);
            }
            if (s.multiGuids.ptr->size() == 1u) {
                const auto only = *s.multiGuids.ptr->begin();
                s.singleGuid = only.first;
                s.singleCount = only.second;
                s.multiGuids.ptr.reset();
            } else if (s.multiGuids.ptr->empty()) {
                s.multiGuids.ptr.reset();
                s.singleGuid = Guid128{};
                s.singleCount = 0u;
            }
        } else if (s.singleGuid == ownerGuid && s.singleCount > 0u) {
            --s.singleCount;
            if (s.singleCount == 0u) s.singleGuid = Guid128{};
        }
        if (s.totalEntityRefs == 0u && s.customLeaseRefs == 0u) {
            historyMeshRefs_.erase(it);
        }
    }
}

void SceneStore::adjustHistoryMeshCustomRef(u32 mi, bool retain) {
    if (mi == kInvalidU32) return;
    if (retain) {
        ++historyMeshRefs_[mi].customLeaseRefs;
    } else {
        auto it = historyMeshRefs_.find(mi);
        if (it == historyMeshRefs_.end()) return;
        if (it->second.customLeaseRefs > 0u) --it->second.customLeaseRefs;
        if (it->second.totalEntityRefs == 0u && it->second.customLeaseRefs == 0u) {
            historyMeshRefs_.erase(it);
        }
    }
}

void SceneStore::adjustHistoryMeshLeases(const HistoryEntry& entry, bool retain) {
    for (const auto& op : entry.ops) {
        std::visit([&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, HistoryEntityCreateOp> || std::is_same_v<T, HistoryEntityDeleteOp>) {
                if (item.snap.meshIndex != kInvalidU32) {
                    adjustHistoryMeshEntityRef(item.snap.meshIndex, item.snap.guid, retain);
                }
            } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                for (const auto& rec : item.records) {
                    if (rec.meshIndex != kInvalidU32) {
                        adjustHistoryMeshEntityRef(rec.meshIndex, rec.guid, retain);
                    }
                }
            } else if constexpr (std::is_same_v<T, HistoryLocalizeOp>) {
                if (item.displayMesh != kInvalidU32) adjustHistoryMeshEntityRef(item.displayMesh, item.owner, retain);
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                if (const auto* mb = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                    if (mb->before.meshIndex != kInvalidU32) {
                        adjustHistoryMeshEntityRef(mb->before.meshIndex, item.entityGuid, retain);
                    }
                    if (mb->after.meshIndex != kInvalidU32) {
                        adjustHistoryMeshEntityRef(mb->after.meshIndex, item.entityGuid, retain);
                    }
                }
            } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
                for (u32 mi : item.meshLeases) {
                    if (mi != kInvalidU32) adjustHistoryMeshCustomRef(mi, retain);
                }
            }
        }, op);
    }
}

void SceneStore::collectLiveMeshSlots(u32 slotCount, std::vector<u8>& outLiveMask) const {
    outLiveMask.assign(slotCount, 0u);
    if (slotCount == 0u) return;
    const size_t limit = std::min<size_t>(slotCount, liveMeshRefCounts_.size());
    for (size_t i = 0u; i < limit; ++i) {
        if (liveMeshRefCounts_[i] > 0u) outLiveMask[i] = 1u;
    }
}

void SceneStore::collectReferencedMeshSlots(u32 slotCount, std::vector<u8>& outReferencedMask) const {
    collectLiveMeshSlots(slotCount, outReferencedMask);
    if (slotCount == 0u) return;
    for (const auto& [mi, refs] : historyMeshRefs_) {
        (void)refs;
        if (mi < slotCount) outReferencedMask[mi] = 1u;
    }
}

bool SceneStore::isMeshSlotReferencedAnywhere(u32 meshIdx) const {
    return meshIdx != kInvalidU32 &&
           ((meshIdx < liveMeshRefCounts_.size() && liveMeshRefCounts_[meshIdx] > 0u) ||
            historyMeshRefs_.contains(meshIdx));
}

bool SceneStore::isMeshSlotShared(EntityId owner, u32 meshIdx, bool includeCustomLeases) const {
    if (meshIdx == kInvalidU32) return false;
    const u32 slot = (owner.isValid() && isAlive(owner)) ? handles_.toDense(owner) : kInvalidU32;
    const u32 liveCount = (meshIdx < liveMeshRefCounts_.size()) ? liveMeshRefCounts_[meshIdx] : 0u;
    const bool ownerHolds = (slot != kInvalidU32 && meshIndices_[slot] == meshIdx);
    if (liveCount > (ownerHolds ? 1u : 0u)) return true;
    const Guid128 ownerGuid = (slot != kInvalidU32) ? guids_[slot] : Guid128{};
    return isMeshSlotReferencedInHistory(meshIdx, ownerGuid, includeCustomLeases);
}

bool SceneStore::isMeshSlotReferencedInHistory(u32 meshIdx, Guid128 ignoreSameEntityGuid, bool includeCustomLeases) const {
    if (meshIdx == kInvalidU32) return false;
    const auto it = historyMeshRefs_.find(meshIdx);
    if (it == historyMeshRefs_.end()) return false;
    const auto& s = it->second;
    if (includeCustomLeases && s.customLeaseRefs > 0u) return true;
    if (s.totalEntityRefs == 0u) return false;
    if (!ignoreSameEntityGuid.isValid()) return true;
    if (s.multiGuids.ptr) return true;
    return s.singleGuid != ignoreSameEntityGuid;
}

u32 SceneStore::reclaimUnreferencedMeshes(std::vector<CanonicalMesh>& meshes, std::vector<u32>* outFreeSlots) const {
    std::vector<u8> refMask;
    const u32 n = static_cast<u32>(meshes.size());
    collectReferencedMeshSlots(n, refMask);
    u32 reclaimed = 0u;
    for (u32 i = 0; i < n; ++i) {
        if (refMask[i] == 0u) {
            // An empty interior slot can still retain cleared arrays or auxiliary channels.
            if (!meshes[i].name.empty() || canonicalMeshHeapBytes(meshes[i]) != 0u) {
                // Assigning an empty string can keep the old name allocation.
                std::string{}.swap(meshes[i].name);
                meshes[i] = CanonicalMesh{};
                ++reclaimed;
            }
        }
    }
    u32 newSize = n;
    while (newSize > 0u && refMask[newSize - 1u] == 0u) {
        --newSize;
    }
    if (newSize < n) {
        meshes.resize(newSize);
        refMask.resize(newSize);
    }
    if (outFreeSlots) {
        outFreeSlots->clear();
        for (u32 idx = newSize; idx > 0u; --idx) {
            if (refMask[idx - 1u] == 0u) outFreeSlots->push_back(idx - 1u);
        }
    }
    return reclaimed;
}

HistorySelection SceneStore::captureSelection() const {
    HistorySelection result{};
    result.ordered.reserve(selectionOrder().size());
    const auto primary = selectedEntity();
    for (const auto id : selectionOrder()) {
        result.ordered.push_back(guids_[handles_.toDense(id)]);
        if (id == primary) result.primary = result.ordered.back();
    }
    return result;
}

bool SceneStore::restoreSelection(const HistorySelection& saved) {
    std::vector<EntityId> restored(saved.ordered.size());
    EntityId primary;
    if (!editor::writeSelection({saved.ordered, saved.primary}, std::span(restored), primary,
                                EntityId::invalid(), [&](Guid128 id, u32) { return findByGuid(id); })) return false;
    setSelectionWithPrimary(restored, primary);
    return true;
}

bool SceneStore::exchangeSelection(HistorySelection& saved) {
    // Rollback discards staged entries and needs no Redo snapshot.
    if (history_.recording()) return restoreSelection(saved);
    auto live = captureSelection();
    if (!restoreSelection(saved)) return false;
    saved = std::move(live);
    return true;
}

namespace {

// Resolve each dependency at the point where replay consumes it. A group
// can be created, edited and removed within the same entry. Only changed
// links need scratch storage. Ordinary position edits allocate none.
class ReplayProjection {
    const SceneStore& scene;
    using Link = std::optional<Guid128>; // absent entity, root or parent
    struct Projected { Link parent; bool group; };
    std::optional<std::unordered_map<Guid128, Projected, Guid128Hash>> links;
    std::optional<std::unordered_map<Guid128, bool, Guid128Hash>>        materialPresence;
    std::optional<std::unordered_map<Guid128, std::string, Guid128Hash>> materialNames;
    size_t materialCount;
    u64 inverseBytes;
    size_t selected;
    std::optional<std::unordered_map<Guid128, u64, Guid128Hash>> authorSizes;

    void stashMesh(const HistoryEntityCreateOp& item) {
        const auto* meshes = scene.canonicalMeshes();
        if (!meshes) return;
        auto index = item.snap.meshIndex;
        if (index == kInvalidU32) {
            const auto id = scene.findByGuid(item.snap.guid);
            if (!id.isValid()) return;
            index = scene.meshIndices()[scene.toDense(id)];
        }
        if (index >= meshes->size()) return;
        const auto& mesh = (*meshes)[index];
        if (mesh.materialPalette.empty()) return;
        const auto grow = [&]<class T>(const std::vector<T>& saved, size_t count) {
            if (count > saved.capacity()) inverseBytes += (count - saved.capacity()) * sizeof(T);
        };
        grow(item.stashedMeshPaletteGuids, mesh.materialPalette.size());
        const auto& saved = item.stashedMeshTriMats;
        const auto capacity = saved.wide() == mesh.triMaterialIds.wide() ? saved.heapBytes() : 0u;
        if (mesh.triMaterialIds.byteSize() > capacity) inverseBytes += mesh.triMaterialIds.byteSize() - capacity;
    }

    // The same owner can be rebound several times in one atomic edit.
    // Project just its Object GUID. A file binding has no Object endpoint.
    std::optional<std::unordered_map<Guid128, Link, Guid128Hash>> sources;
    struct ProjectedProps {
        u32 flags = 0;
        std::string name;
    };
    std::optional<std::unordered_map<Guid128, ProjectedProps, Guid128Hash>> props;
    void projectProperty(Guid128 owner, u8 entityFlags, std::string_view name) {
        if (!props) return;
        const u32 f = ((entityFlags & kEntityVisible) ? editor::property::Visible : 0u) |
                      ((entityFlags & kEntityEnabled) ? editor::property::Enabled : 0u);
        props->insert_or_assign(owner, ProjectedProps{f, std::string(name)});
    }
    bool propertyBatch(const editor::property::PropertyBatch& batch, bool undo) {
        if (batch.edits.empty()) return false;
        for (const auto& edit : batch.edits) {
            if (!link(edit.owner)) return false;
            editor::property::PropertyTarget target{};
            if (props) {
                auto it = props->find(edit.owner);
                if (it == props->end()) {
                    const auto id = scene.findByGuid(edit.owner);
                    if (!id.isValid()) return false;
                    const u32 sl = scene.toDense(id);
                    const u32 f = ((scene.flags()[sl] & kEntityVisible) ? editor::property::Visible : 0u) |
                                  ((scene.flags()[sl] & kEntityEnabled) ? editor::property::Enabled : 0u);
                    it = props->emplace(edit.owner, ProjectedProps{f, scene.names()[sl]}).first;
                }
                if (!editor::property::resolvePropertyEdit(edit, {it->second.flags, it->second.name}, undo, target))
                    return false;
                const u32 fm = target.mask & editor::property::kFlagMask;
                it->second.flags = (it->second.flags & ~fm) | (target.flags & fm);
                if (target.mask & editor::property::Name) it->second.name.assign(target.name);
            } else {
                const auto id = scene.findByGuid(edit.owner);
                if (!id.isValid()) return false;
                const u32 sl = scene.toDense(id);
                const u32 f = ((scene.flags()[sl] & kEntityVisible) ? editor::property::Visible : 0u) |
                              ((scene.flags()[sl] & kEntityEnabled) ? editor::property::Enabled : 0u);
                if (!editor::property::resolvePropertyEdit(edit, {f, scene.names()[sl]}, undo, target))
                    return false;
            }
        }
        return true;
    }
    struct ProjectedTransform {
        SceneFrame local{};
        SceneFrame pivot{};
    };
    std::optional<std::unordered_map<Guid128, ProjectedTransform, Guid128Hash>> transforms;
    void projectTransform(Guid128 owner, const SceneFrame& local, const SceneFrame& pivot) {
        if (transforms) transforms->insert_or_assign(owner, ProjectedTransform{local, pivot});
    }
    void projectLocal(Guid128 owner, const SceneFrame& local) {
        if (!transforms) return;
        auto it = transforms->find(owner);
        if (it != transforms->end()) {
            it->second.local = local;
        } else {
            const auto id = scene.findByGuid(owner);
            const SceneFrame piv = id.isValid() ? scene.pivotFrames()[scene.toDense(id)] : SceneFrame{};
            transforms->emplace(owner, ProjectedTransform{local, piv});
        }
    }
    bool transformBatch(const editor::transform::TransformBatch& batch, bool undo) {
        using namespace editor::transform;
        if (batch.edits.empty()) return false;
        for (const auto& edit : batch.edits) {
            if (!link(edit.owner)) return false;
            TransformTarget target{};
            if (transforms) {
                auto it = transforms->find(edit.owner);
                if (it == transforms->end()) {
                    const auto id = scene.findByGuid(edit.owner);
                    if (!id.isValid()) return false;
                    const u32 sl = scene.toDense(id);
                    it = transforms->emplace(edit.owner, ProjectedTransform{scene.localFrames()[sl], scene.pivotFrames()[sl]}).first;
                }
                const u32 liveFlags = (scene.isCameraNavigated(edit.owner) ||
                                       scene.animation().entityTrackFingerprint(edit.owner) != 0u ||
                                       scene.isLivePoseOverridden(edit.owner))
                                      ? AllowLocalDrift : 0u;
                const TransformState cur{liveFlags, true, false, it->second.local, it->second.pivot, {1,0,0,0,1,0,0,0,1,0,0,0}};
                if (!resolveTransformEdit(edit, cur, undo, target)) return false;
                if (target.mask & Local) it->second.local = target.local;
                if (target.mask & Pivot) it->second.pivot = target.pivot;
            } else {
                const auto id = scene.findByGuid(edit.owner);
                if (!id.isValid()) return false;
                const u32 sl = scene.toDense(id);
                const u32 liveFlags = (scene.isCameraNavigated(edit.owner) ||
                                       scene.animation().entityTrackFingerprint(edit.owner) != 0u ||
                                       scene.isLivePoseOverridden(edit.owner))
                                      ? AllowLocalDrift : 0u;
                const TransformState cur{liveFlags, true, false, scene.localFrames()[sl], scene.pivotFrames()[sl], {1,0,0,0,1,0,0,0,1,0,0,0}};
                if (!resolveTransformEdit(edit, cur, undo, target)) return false;
            }
        }
        return true;
    }
    void projectSource(Guid128 owner, const InstanceParams& p) {
        if (sources) (*sources)[owner] = p.externalFile.empty() ? Link{p.sourceGuid} : Link{};
    }
    bool binding(const editor::InstanceBinding& edit, bool undo) {
        if (!link(edit.owner) || (edit.before.isValid() && !link(edit.before)) ||
            (edit.after.isValid() && !link(edit.after))) return false;
        if (!sources || !sources->contains(edit.owner)) {
            const auto id = scene.findByGuid(edit.owner);
            const auto* params = id.isValid() ? scene.instanceParams(id) : nullptr;
            if (!params) return false;
            if (!sources) {
                const auto* target = params->externalFile.empty()
                    ? editor::instanceTarget(edit, params->sourceGuid, undo) : nullptr;
                return target && (!target->isValid() || scene.isInstanceLinkValid(id, scene.findByGuid(*target)));
            }
            projectSource(edit.owner, *params);
        }
        auto& current = sources->at(edit.owner);
        const auto* next = current ? editor::instanceTarget(edit, *current, undo) : nullptr;
        if (!next) return false;
        current = *next;
        return true;
    }

    Link link(Guid128 guid) const {
        if (links) {
            const auto it = links->find(guid);
            if (it != links->end()) return it->second.parent;
        }
        const auto id = scene.findByGuid(guid);
        if (!id.isValid()) return {};
        const auto p = scene.parentSlots()[scene.toDense(id)];
        return p == kInvalidU32 ? Guid128{} : scene.guids()[p];
    }
    bool group(Guid128 guid) const {
        if (links) {
            const auto it = links->find(guid);
            if (it != links->end()) return it->second.group;
        }
        const auto id = scene.findByGuid(guid);
        return id.isValid() && scene.kinds()[scene.toDense(id)] == EntityKind::Group;
    }
    void write(Guid128 guid, Link parent, bool isGroup = false) {
        if (!links) links.emplace();
        links->insert_or_assign(guid, Projected{parent, isGroup});
    }
    bool lifetime(Guid128 guid, Guid128 parent, bool restore, bool isGroup = false) {
        auto current = link(guid);
        const bool present = !parent.isValid() || link(parent).has_value();
        if (!editor::writeOwnerLink(current, {guid, parent}, present, restore)) return false;
        write(guid, current, restore && isGroup);
        return true;
    }
    bool lifetime(const EntitySnapshot& snap, bool restore) {
        if (restore && snap.hasInstance) projectSource(snap.guid, snap.instanceParams);
        if (restore) projectProperty(snap.guid, snap.flags, snap.name);
        else if (props) props->erase(snap.guid);
        if (restore) projectTransform(snap.guid, snap.local, snap.pivot);
        else if (transforms) transforms->erase(snap.guid);
        const bool isGroup = snap.kind == EntityKind::Group;
        if (isGroup && !restore && !group(snap.guid)) return false;
        if (snap.groupPayload) {
            if (restore && (!snap.local.finite() || !snap.pivot.finite())) return false;
            if (!restore) {
                const auto id = scene.findByGuid(snap.guid);
                if (id.isValid() && (!scene.localFrames()[scene.toDense(id)].finite() ||
                                     !scene.pivotFrames()[scene.toDense(id)].finite())) return false;
            }
        }
        return lifetime(snap.guid, snap.parentGuid, restore, isGroup);
    }
    bool move(Guid128 guid, Guid128 parent) {
        if (!link(guid)) return false;
        // A stale destination can still exist but now lie below the child.
        for (auto p = parent; p.isValid();) {
            if (p == guid) return false;
            const auto next = link(p);
            if (!next) return false;
            p = *next;
        }
        write(guid, parent, group(guid));
        return true;
    }
    bool selection(const HistorySelection& saved, bool exchange = false) {
        if (exchange) inverseBytes = inverseBytes - vectorHeapBytes(saved.ordered) + selected * sizeof(Guid128);
        selected = saved.ordered.size();
        u32 ordinal;
        if (!editor::selectionFocus({saved.ordered, saved.primary}, ordinal)) return false;
        for (const auto guid : saved.ordered) if (!link(guid)) return false;
        return true;
    }

public:
    u64 bytes() const { return inverseBytes; }
    ReplayProjection(const SceneStore& source, std::span<const HistoryOp> ops, u64 bytes)
        : scene(source), materialCount(source.materials().size()), inverseBytes(bytes),
          selected(source.selectionOrder().size()) {
        if (ops.size() > 1 && std::any_of(ops.begin(), ops.end(), [](const HistoryOp& op) {
            return std::holds_alternative<editor::InstanceBinding>(op);
        })) sources.emplace();
        if (ops.size() > 1 && std::any_of(ops.begin(), ops.end(), [](const HistoryOp& op) {
            return std::holds_alternative<editor::property::PropertyBatch>(op);
        })) props.emplace();
        if (ops.size() > 1 && std::any_of(ops.begin(), ops.end(), [](const HistoryOp& op) {
            return std::holds_alternative<editor::transform::TransformBatch>(op);
        })) transforms.emplace();
    }

    bool accept(const HistoryOp& op, bool undo) {
        return std::visit([&](const auto& item) -> bool {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
                if (!lifetime(item.snap, !undo)) return false;
                if (undo) stashMesh(item);
                if (!undo && !item.prunedPlantMaterials.empty()) {
                    for (const auto& pm : item.prunedPlantMaterials) {
                        if (pm.record.uid.isValid()) {
                            if (!materialPresence) materialPresence.emplace();
                            const bool exists = materialPresence->contains(pm.record.uid)
                                ? (*materialPresence)[pm.record.uid]
                                : (scene.findMaterialByGuid(pm.record.uid) != kInvalidU32);
                            if (!exists) {
                                (*materialPresence)[pm.record.uid] = true;
                                if (!materialNames) materialNames.emplace();
                                (*materialNames)[pm.record.uid] = pm.record.name;
                                ++materialCount;
                            }
                        } else {
                            ++materialCount;
                        }
                    }
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
                if (!lifetime(item.snap, undo)) return false;
                for (size_t ci = 0; ci < item.detachedChildren.size(); ++ci) {
                    const auto child = item.detachedChildren[ci];
                    if (!move(child, undo ? item.snap.guid : Guid128{})) return false;
                    if (undo && ci < item.detachedChildLocals.size()) projectLocal(child, item.detachedChildLocals[ci]);
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
                for (const auto& rec : item.records) {
                    if (!lifetime(rec.guid, {}, undo)) return false;
                    if (undo) {
                        projectProperty(rec.guid, rec.flags, "");
                        projectTransform(rec.guid, rec.local, SceneFrame{});
                    } else {
                        if (props) props->erase(rec.guid);
                        if (transforms) transforms->erase(rec.guid);
                    }
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
                const auto current = link(item.edit.owner);
                const auto* next = current ? editor::parentTarget(item.edit, *current, undo) : nullptr;
                if (!next || (item.selection && !selection(*item.selection, true)) ||
                    !move(item.edit.owner, next->parent)) return false;
                projectLocal(item.edit.owner, next->local);
                return true;
            } else if constexpr (std::is_same_v<T, HistoryRowsOp>) {
                if (!selection(item.selection, true)) return false;
                if (item.expandedOwner.isValid() && !link(item.expandedOwner)) return false;
                if (item.placements.empty()) return false;
                for (const auto& p : item.placements)
                    if (!link(p.owner) || (p.neighbor.isValid() && !link(p.neighbor))) return false;
                return true;
            } else if constexpr (std::is_same_v<T, HistoryPositionOp>) {
                if (!link(item.owner) || !editor::validPosition(undo ? item.change.before : item.change.after)) return false;
                if (transforms) {
                    SceneFrame cur{};
                    if (auto it = transforms->find(item.owner); it != transforms->end()) cur = it->second.local;
                    else if (const auto id = scene.findByGuid(item.owner); id.isValid()) cur = scene.localFrames()[scene.toDense(id)];
                    if (!item.apply(cur, undo)) return false;
                    projectLocal(item.owner, cur);
                }
                return true;
            } else if constexpr (std::is_same_v<T, editor::transform::TransformBatch>) {
                return transformBatch(item, undo);
            } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
                if (const auto* p = std::get_if<MetaBeforeAfter<InstanceParams>>(&item.payload))
                    projectSource(item.entityGuid, undo ? p->before : p->after);
                return link(item.entityGuid).has_value();
            } else if constexpr (std::is_same_v<T, editor::InstanceBinding>) {
                return binding(item, undo);
            } else if constexpr (std::is_same_v<T, editor::property::PropertyBatch>) {
                return propertyBatch(item, undo);
            } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
                auto hasMat = [&](Guid128 uid) -> bool {
                    if (!uid.isValid()) return false;
                    if (materialPresence) {
                        if (auto it = materialPresence->find(uid); it != materialPresence->end()) return it->second;
                    }
                    return scene.findMaterialByGuid(uid) != kInvalidU32;
                };
                if (!item.isAdd) {
                    const bool okMat = (item.afterMat.uid.isValid() && hasMat(item.afterMat.uid)) ||
                                       (item.beforeMat.uid.isValid() && hasMat(item.beforeMat.uid)) ||
                                       item.materialIndex < materialCount;
                    if (okMat) {
                        const auto& targetMat = undo ? item.beforeMat : item.afterMat;
                        if (targetMat.uid.isValid()) {
                            if (!materialNames) materialNames.emplace();
                            (*materialNames)[targetMat.uid] = targetMat.name;
                        }
                    }
                    return okMat;
                }
                if (undo) {
                    if (!materialCount) return false;
                    if (item.afterMat.uid.isValid()) {
                        if (!hasMat(item.afterMat.uid)) return false;
                        if (!materialPresence) materialPresence.emplace();
                        (*materialPresence)[item.afterMat.uid] = false;
                        if (materialNames) materialNames->erase(item.afterMat.uid);
                    } else if (item.materialIndex >= materialCount) {
                        return false;
                    }
                    --materialCount;
                } else {
                    if (item.afterMat.uid.isValid()) {
                        if (hasMat(item.afterMat.uid)) return false;
                        if (!materialPresence) materialPresence.emplace();
                        (*materialPresence)[item.afterMat.uid] = true;
                        if (!materialNames) materialNames.emplace();
                        (*materialNames)[item.afterMat.uid] = item.afterMat.name;
                    }
                    ++materialCount;
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryMaterialPruneOp>) {
                const auto& nextMats = undo ? item.beforeMats : item.afterMats;
                if (!materialPresence) materialPresence.emplace();
                if (!materialNames) materialNames.emplace();
                for (const auto& m : item.beforeMats) {
                    if (m.uid.isValid()) (*materialPresence)[m.uid] = false;
                }
                for (const auto& m : item.afterMats) {
                    if (m.uid.isValid()) (*materialPresence)[m.uid] = false;
                }
                for (const auto& m : nextMats) {
                    if (m.uid.isValid()) {
                        (*materialPresence)[m.uid] = true;
                        (*materialNames)[m.uid] = m.name;
                    }
                }
                materialCount = nextMats.size();
                return true;
            } else if constexpr (std::is_same_v<T, editor::history::SelectionEdit>) {
                for (const auto& key : item.keys) if (!link(key.owner)) return false;
                const bool apply = undo ? ((item.modeFlags & editor::history::kSelApplyUndo) != 0u)
                                        : ((item.modeFlags & editor::history::kSelApplyRedo) != 0u);
                if (!apply) return true;
                const HistorySelection sel{undo ? item.beforeOrdered : item.afterOrdered,
                                           undo ? item.beforePrimary : item.afterPrimary};
                return selection(sel);
            } else if constexpr (std::is_same_v<T, editor::history::RowOrderEdit>) {
                for (const auto& key : item.keys) if (!link(key.owner)) return false;
                if ((item.flags & editor::history::kRowOrderHasFold) &&
                    item.foldOwner.isValid() && !link(item.foldOwner)) return false;
                return true;
            } else if constexpr (std::is_same_v<T, editor::history::ParamDeltaEdit>) {
                if (!link(item.owner)) return false;
                return true;
            } else if constexpr (std::is_same_v<T, editor::history::MaterialDeltaEdit>) {
                using K = editor::history::MaterialOpKind;
                if (item.opKind == K::Rename) {
                    if (!item.targetGuid.isValid()) return false;
                    bool exists = false;
                    std::string_view curName;
                    if (materialPresence && materialPresence->contains(item.targetGuid)) {
                        exists = (*materialPresence)[item.targetGuid];
                        if (exists && materialNames && materialNames->contains(item.targetGuid)) {
                            curName = (*materialNames)[item.targetGuid];
                        } else if (exists) {
                            const u32 idx = scene.findMaterialByGuid(item.targetGuid);
                            if (idx != kInvalidU32) curName = scene.materials()[idx].name;
                        }
                    } else {
                        const u32 idx = scene.findMaterialByGuid(item.targetGuid);
                        if (idx != kInvalidU32) { exists = true; curName = scene.materials()[idx].name; }
                    }
                    editor::history::MaterialTarget tgt{};
                    if (editor::history::resolveMaterialDelta(item, {exists, curName}, undo, tgt) != editor::history::Status::Ok) {
                        return false;
                    }
                    if (!materialNames) materialNames.emplace();
                    (*materialNames)[item.targetGuid] = std::string(tgt.name);
                    return true;
                }
                if (item.opKind == K::AssignBase || item.opKind == K::NamedSurface) {
                    return link(item.targetGuid).has_value();
                }
                return true;
            } else if constexpr (std::is_same_v<T, HistoryLocalizeOp>) {
                if (undo) projectSource(item.owner, item.source);
                return link(item.owner).has_value() && (!undo || selection(item.before));
            } else if constexpr (std::is_same_v<T, HistorySelectionOp>) {
                for (const auto& key : item.keys) if (!link(key.guid)) return false;
                return selection(undo ? item.before : item.after);
            } else if constexpr (std::is_same_v<T, HistoryMotionOp>) {
                for (auto owner : item.owners) if (!link(owner)) return false;
                return true;
            } else if constexpr (std::is_same_v<T, HistoryAuthorOp>) {
                // The first swap saves the live envelope. Later edits to the
                // same owner save the preceding projection, never another copy.
                if (!authorSizes) authorSizes.emplace();
                auto [slot, first] = authorSizes->try_emplace(item.owner, 0);
                if (first) {
                    if (const auto* live = scene.authorData().find(item.owner))
                        slot->second = authorEnvelopeHeapBytes(*live);
                }
                const auto next = authorEnvelopeHeapBytes(item.alternate);
                inverseBytes = inverseBytes - next + std::exchange(slot->second, next);
                return !item.owner.isValid() || link(item.owner).has_value();
            } else if constexpr (std::is_same_v<T, HistoryHostLeaseOp>) {
                return scene.preflightHostLease(item, undo);
            } else {
                static_assert(std::is_same_v<T, HistoryCustomOp>);
                // Some selection callbacks are intentionally Undo-only.
                return bool(item.sceneUndoFn) || bool(item.undoFn);
            }
        }, op);
    }
};

} // namespace

// Capture just the active parameter type. Gestures and commands publish the
// same history records, including changes to an automatically assigned name.
static void visitAttributes(const SceneStore& scene, EntityId id, auto&& read) {
    using Field = EntityMetaField;
    switch (scene.kinds()[scene.toDense(id)]) {
    case EntityKind::Light:       read(Field::LightParams, scene.lightParams(id)); break;
    case EntityKind::Cloner:      read(Field::ClonerParams, scene.clonerParams(id)); break;
    case EntityKind::Extrude:     read(Field::ExtrudeParams, scene.extrudeParams(id)); break;
    case EntityKind::Lathe:       read(Field::LatheParams, scene.latheParams(id)); break;
    case EntityKind::Sweep:       read(Field::SweepParams, scene.sweepParams(id)); break;
    case EntityKind::Unite:       read(Field::UniteParams, scene.uniteParams(id)); break;
    case EntityKind::Boolean:     read(Field::BooleanParams, scene.booleanParams(id)); break;
    case EntityKind::Symmetry:    read(Field::SymmetryParams, scene.symmetryParams(id)); break;
    case EntityKind::Camera:      read(Field::CameraParams, scene.cameraParams(id)); break;
    case EntityKind::SplinePatch:
    case EntityKind::Spline:
        if (const auto* p = scene.splinePatchParams(id)) read(Field::SplinePatchParams, p);
        else read(Field::SplineData, scene.splineData(id));
        break;
    case EntityKind::ParamSolid:  read(Field::ParamSolidDesc, scene.paramSolidDesc(id)); break;
    case EntityKind::ParamSpline: read(Field::ParamSplineDesc, scene.paramSplineDesc(id)); break;
    case EntityKind::Plant:       read(Field::PlantParams, scene.plantParams(id)); break;
    case EntityKind::StockAsset:  read(Field::StockAssetParams, scene.stockAssetParams(id)); break;
    case EntityKind::Instance:    read(Field::InstanceParams, scene.instanceParams(id)); break;
    case EntityKind::Target:      read(Field::TargetParams, scene.targetParams(id)); break;
    default: break;
    }
}

std::vector<SceneStore::AttributeEdit> SceneStore::beginAttributes(std::span<const EntityId> ids) const {
    std::vector<AttributeEdit> edits;
    edits.reserve(ids.size());
    for (const auto id : ids) {
        if (!isAlive(id)) continue;
        const auto slot = toDense(id);
        visitAttributes(*this, id, [&]<class T>(EntityMetaField field, const T* p) {
            if (p) edits.push_back({names_[slot], HistoryEntityMetaOp::make(guids_[slot], field, *p, T{})});
        });
    }
    return edits;
}

void SceneStore::finishAttributes(std::vector<AttributeEdit>& edits, const char* label) {
    HistoryEntry entry{};
    for (auto& [name, edit] : edits) {
        const auto guid = edit.entityGuid;
        const auto id = findByGuid(guid);
        if (!isAlive(id)) continue;
        const auto& current = names_[toDense(id)];
        if (name != current) {
            if (label) {
                editor::property::PropertyBatch nameBatch;
                const editor::property::PropertyRequest req{guid, 0u, editor::property::Name, 0u, name, current};
                if (editor::property::planPropertyEdits({&req, 1}, nameBatch) == editor::property::PlanStatus::Ok && !nameBatch.empty())
                    entry.ops.emplace_back(std::move(nameBatch));
            } else setName(id, std::move(name));
        }
        visitAttributes(*this, id, [&]<class T>(EntityMetaField field, const T* p) {
            auto* values = std::get_if<MetaBeforeAfter<T>>(&edit.payload);
            if (!p || !values || field != edit.field) return;
            if constexpr (requires { values->before == *p; }) if (values->before == *p) return;
            if (label) {
                values->after = *p;
                entry.ops.emplace_back(std::move(edit));
            } else {
                HistoryOp op = std::move(edit);
                applyHistoryOp(op, true, false);
            }
        });
    }
    edits.clear();
    if (!entry.ops.empty()) {
        entry.label = label;
        commitHistory(std::move(entry));
    }
}

bool SceneStore::applyHistoryOp(HistoryOp& op, bool isUndo, bool unchanged) {
    bool ok = true;
    std::visit([&](auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, editor::transform::TransformBatch>) {
            using namespace editor::transform;
            std::vector<std::pair<EntityId, TransformTarget>> resolved;
            resolved.reserve(item.edits.size());
            for (const auto& edit : item.edits) {
                const auto targetId = findByGuid(edit.owner);
                if (!targetId.isValid()) { ok = false; break; }
                const u32 sl = handles_.toDense(targetId);
                const u32 liveFlags = (isCameraNavigated(edit.owner) ||
                                       animation_.entityTrackFingerprint(edit.owner) != 0u ||
                                       isLivePoseOverridden(edit.owner))
                                      ? AllowLocalDrift : 0u;
                const TransformState cur{liveFlags, true, false, localTransforms_[sl], localPivots_[sl], {1,0,0,0,1,0,0,0,1,0,0,0}};
                TransformTarget tgt{};
                if (!resolveTransformEdit(edit, cur, isUndo, tgt)) { ok = false; break; }
                resolved.emplace_back(targetId, tgt);
            }
            if (ok) {
                for (const auto& [targetId, tgt] : resolved) {
                    if (tgt.mask & Pivot) setLocalPivot(targetId, tgt.pivot);
                    if (tgt.mask & Local) {
                        setLocalTransform(targetId, tgt.local);
                        livePoseOverridden_.erase(tgt.owner);
                    }
                }
                replayFrozenPivots(item.frozenPivots, isUndo);
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityCreateOp>) {
            // replayHistory batches entity removals for the whole transaction.
            if (isUndo) { ok = false; return; }
            if (!item.prunedPlantMaterials.empty()) {
                for (size_t pi = item.prunedPlantMaterials.size(); pi-- > 0;) {
                    const auto& pm = item.prunedPlantMaterials[pi];
                    if (!pm.record.uid.isValid() || findMaterialByGuid(pm.record.uid) == kInvalidU32) {
                        insertMaterialAtAndRemap(pm.originalIndex, pm.record);
                    }
                }
                item.prunedPlantMaterials.clear();
            }
            EntityId restored = findByGuid(item.snap.guid);
            if (!restored.isValid()) {
                restored = restoreEntitySnapshot(item.snap);
                if (!restored.isValid()) ok = false;
            }
            if (restored.isValid()) {
                if (item.hasStashedPlantBinding) {
                    PlantMaterialBinding restoredBind = item.stashedPlantBinding;
                    restoredBind.barkMatId    = item.stashedBarkMatGuid.isValid() ? findMaterialByGuid(item.stashedBarkMatGuid) : kInvalidU32;
                    restoredBind.foliageMatId = item.stashedFoliageMatGuid.isValid() ? findMaterialByGuid(item.stashedFoliageMatGuid) : kInvalidU32;
                    if (restoredBind.barkMatId != kInvalidU32 || restoredBind.foliageMatId != kInvalidU32) {
                        plantMatBindings_[restored.raw] = std::move(restoredBind);
                    }
                }
                if (!item.stashedMeshPaletteGuids.empty() && canonicalMeshesMut_ &&
                    item.snap.meshIndex < canonicalMeshesMut_->size()) {
                    auto& cm = (*canonicalMeshesMut_)[item.snap.meshIndex];
                    cm.materialPalette.resize(item.stashedMeshPaletteGuids.size());
                    for (size_t pi = 0; pi < item.stashedMeshPaletteGuids.size(); ++pi) {
                        const Guid128& pg = item.stashedMeshPaletteGuids[pi];
                        const u32 resolved = pg.isValid() ? findMaterialByGuid(pg) : kInvalidU32;
                        cm.materialPalette[pi] = (resolved != kInvalidU32) ? resolved : 0u;
                    }
                    if (!item.stashedMeshTriMats.empty()) cm.triMaterialIds = item.stashedMeshTriMats;
                    ++meshPaletteRevision_;
                }
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityDeleteOp>) {
            if (!isUndo) { ok = false; return; }
            EntityId restored = findByGuid(item.snap.guid);
            if (!restored.isValid()) restored = restoreEntitySnapshot(item.snap);
            if (!restored.isValid()) ok = false;
            if (restored.isValid()) {
                const u32 rSlot = handles_.toDense(restored);
                for (size_t childIndex = 0; childIndex < item.detachedChildren.size(); ++childIndex) {
                    const Guid128 cGuid = item.detachedChildren[childIndex];
                    EntityId cid = findByGuid(cGuid);
                    if (cid.isValid() && !isAncestorOf(cid, restored)) {
                        const u32 cs = handles_.toDense(cid);
                        parentSlots_[cs] = rSlot;
                        // Exact authored locals are authoritative. Older
                        // external history producers can still omit them.
                        localTransforms_[cs] = childIndex < item.detachedChildLocals.size()
                                                   ? item.detachedChildLocals[childIndex]
                                                   : (kinds_[rSlot] == EntityKind::Cloner)
                                                   ? worldTransforms_[cs]
                                                   : SceneFrame::fromMm(Mat4d::mulAffine(Mat4d::inverseAffine(worldTransforms_[rSlot].millimetres()), worldTransforms_[cs].millimetres()));
                    }
                }
                depthOrderDirty_      = true;
                allTransformsDirty_   = true;
                fullGpuUploadPending_ = true;
                ++structureRevision_; ++cadStructureRevision_;
                ++transformRevision_;
            }
        } else if constexpr (std::is_same_v<T, HistoryBatchDeleteOp>) {
            if (isUndo) {
                restoreCompactMeshBatch(item.records);
                if (history_.recording()) for (const auto& rec : item.records) if (!findByGuid(rec.guid).isValid()) ok = false;
            } else {
                std::vector<EntityId> toKill;
                toKill.reserve(item.records.size());
                for (const auto& rec : item.records) {
                    const EntityId id = findByGuid(rec.guid);
                    if (id.isValid()) toKill.push_back(id);
                }
                if (!toKill.empty()) destroyEntitiesBatch(toKill);
            }
        } else if constexpr (std::is_same_v<T, editor::InstanceBinding>) {
            const auto id = findByGuid(item.owner);
            const auto* current = id.isValid() ? instanceParams(id) : nullptr;
            const auto* next = current && current->externalFile.empty()
                ? editor::instanceTarget(item, current->sourceGuid, isUndo) : nullptr;
            if (!next) { ok = false; return; }
            setInstanceParams(id, InstanceParams{*next, {}}, false);
        } else if constexpr (std::is_same_v<T, HistoryPositionOp>) {
            const auto target = findByGuid(item.owner);
            if (!target.isValid()) { ok = false; return; }
            auto local = localTransforms_[toDense(target)];
            if (!item.apply(local, isUndo)) { ok = false; return; }
            setLocalTransform(target, local);
            replayGroupPivots(item.frozenGroupPivots, isUndo);
        } else if constexpr (std::is_same_v<T, HistoryRowsOp>) {
            ok = exchangeRows(item, isUndo, unchanged);
        } else if constexpr (std::is_same_v<T, HistoryReparentOp>) {
            const auto id = findByGuid(item.edit.owner);
            if (!id.isValid()) { ok = false; return; }
            if (item.selection && !exchangeSelection(*item.selection)) { ok = false; return; }
            ok = installParentFrame(handles_.toDense(id), item.edit, isUndo, true);
        } else if constexpr (std::is_same_v<T, editor::property::PropertyBatch>) {
            for (const auto& edit : item.edits) {
                const EntityId id = findByGuid(edit.owner);
                if (!id.isValid()) { ok = false; return; }
                const u32 slot = handles_.toDense(id);
                const u32 liveFlags = ((flags_[slot] & kEntityVisible) ? editor::property::Visible : 0u) |
                                      ((flags_[slot] & kEntityEnabled) ? editor::property::Enabled : 0u);
                editor::property::PropertyTarget target{};
                if (!editor::property::resolvePropertyEdit(edit, {liveFlags, names_[slot]}, isUndo, target)) {
                    ok = false;
                    return;
                }
                if (target.mask & editor::property::Name) setName(id, std::string(target.name));
                if (target.mask & editor::property::Visible) setVisible(id, (target.flags & editor::property::Visible) != 0u);
                if (target.mask & editor::property::Enabled) publishEnabled(slot, (target.flags & editor::property::Enabled) != 0u);
            }
        } else if constexpr (std::is_same_v<T, HistoryEntityMetaOp>) {
            EntityId id = findByGuid(item.entityGuid);
            if (!id.isValid()) { ok = false; return; }
            switch (item.field) {
            case EntityMetaField::MaterialId:
                if (const auto* p = std::get_if<MetaBeforeAfter<u32>>(&item.payload)) setEntityMaterial(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::Color:
                if (const auto* p = std::get_if<MetaBeforeAfter<u32>>(&item.payload)) setColor(id, isUndo ? p->before : p->after);
                break;
            case EntityMetaField::MeshIndex:
                if (const auto* p = std::get_if<MetaBeforeAfter<MetaMeshBinding>>(&item.payload)) {
                    const MetaMeshBinding& mb = isUndo ? p->before : p->after;
                    setMeshIndex(id, mb.meshIndex, mb.sphere);
                }
                break;
            case EntityMetaField::InstanceParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<InstanceParams>>(&item.payload)) setInstanceParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SymmetryParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<SymmetryParams>>(&item.payload)) setSymmetryParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ClonerParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<ClonerParams>>(&item.payload)) setClonerParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::LightParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<LightParams>>(&item.payload)) setLightParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SplineData:
                if (const auto* p = std::get_if<MetaBeforeAfter<SplineNodeData>>(&item.payload)) setSplineData(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ExtrudeParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::ExtrudeParams>>(&item.payload)) setExtrudeParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::LatheParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::LatheParams>>(&item.payload)) setLatheParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SweepParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::SweepParams>>(&item.payload)) setSweepParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::BooleanParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<BooleanParams>>(&item.payload)) setBooleanParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::SplinePatchParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<SplinePatchParams>>(&item.payload)) setSplinePatchParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::TargetParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<TargetParams>>(&item.payload)) setTargetParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::CameraParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<CameraParams>>(&item.payload)) setCameraParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::UniteParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<cad::UniteParams>>(&item.payload)) setUniteParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ParamSolidDesc:
                if (const auto* p = std::get_if<MetaBeforeAfter<parametric::ParamSolidDesc>>(&item.payload)) setParamSolidDesc(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::ParamSplineDesc:
                if (const auto* p = std::get_if<MetaBeforeAfter<parametric::ParamSplineDesc>>(&item.payload)) setParamSplineDesc(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::PlantParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<plants::PlantParams>>(&item.payload)) setPlantParams(id, isUndo ? p->before : p->after, false);
                break;
            case EntityMetaField::StockAssetParams:
                if (const auto* p = std::get_if<MetaBeforeAfter<StockAssetParams>>(&item.payload)) {
                    const auto& stock = isUndo ? p->before : p->after;
                    if (stock.kind == "car") applyStockCarColorPreset(id, stock.preset, false);
                    else setStockAssetParams(id, stock, false);
                }
                break;
            }
        } else if constexpr (std::is_same_v<T, HistoryMaterialOp>) {
            if (item.isAdd) {
                if (isUndo) {
                    const u32 idx = item.afterMat.uid.isValid()
                        ? findMaterialByGuid(item.afterMat.uid)
                        : (item.materialIndex < materials_.size() ? item.materialIndex : kInvalidU32);
                    if (idx < materials_.size()) {
                        eraseMaterialAtAndRemap(idx);
                    } else ok = false;
                } else {
                    if (!item.afterMat.uid.isValid() || findMaterialByGuid(item.afterMat.uid) == kInvalidU32) {
                        insertMaterialAtAndRemap(item.materialIndex, item.afterMat);
                    }
                }
            } else {
                const bool hasGuid = item.afterMat.uid.isValid() || item.beforeMat.uid.isValid();
                u32 idx = item.afterMat.uid.isValid() ? findMaterialByGuid(item.afterMat.uid) : kInvalidU32;
                if (idx == kInvalidU32 && item.beforeMat.uid.isValid()) idx = findMaterialByGuid(item.beforeMat.uid);
                if (idx == kInvalidU32 && !hasGuid) idx = item.materialIndex;
                if (idx < materials_.size()) {
                    updateMaterial(idx, isUndo ? item.beforeMat : item.afterMat);
                } else ok = false;
            }
        } else if constexpr (std::is_same_v<T, HistoryMaterialPruneOp>) {
            ok = applyMaterialPrune(item, isUndo);
        } else if constexpr (std::is_same_v<T, editor::history::SelectionEdit>) {
            const bool apply = isUndo ? ((item.modeFlags & editor::history::kSelApplyUndo) != 0u)
                                      : ((item.modeFlags & editor::history::kSelApplyRedo) != 0u);
            if (apply) {
                const HistorySelection sel{isUndo ? item.beforeOrdered : item.afterOrdered,
                                           isUndo ? item.beforePrimary : item.afterPrimary};
                ok = restoreSelection(sel);
            }
            if (ok && !item.keys.empty()) {
                for (const auto& k : item.keys) {
                    const EntityId eid = findByGuid(k.owner);
                    if (eid.isValid()) {
                        const i32 ord = isUndo ? k.before : k.after;
                        siblingOrders_[handles_.toDense(eid)] = ord;
                        noteSiblingOrder(ord);
                    }
                }
                if (const auto custom = item.wasCustom(); custom.has_value()) {
                    hasCustomSiblingOrder_ = isUndo ? *custom : true;
                }
                ++structureRevision_;
            }
        } else if constexpr (std::is_same_v<T, editor::history::RowOrderEdit>) {
            for (const auto& k : item.keys) {
                const EntityId eid = findByGuid(k.owner);
                if (eid.isValid()) {
                    const i32 ord = isUndo ? k.before : k.after;
                    siblingOrders_[handles_.toDense(eid)] = ord;
                    noteSiblingOrder(ord);
                }
            }
            if (item.flags & editor::history::kRowOrderHasCustom) {
                hasCustomSiblingOrder_ = isUndo ? ((item.flags & editor::history::kRowOrderBeforeCustom) != 0u)
                                                : ((item.flags & editor::history::kRowOrderAfterCustom) != 0u);
            }
            if ((item.flags & editor::history::kRowOrderHasFold) && item.foldOwner.isValid()) {
                if (const EntityId eid = findByGuid(item.foldOwner); eid.isValid()) {
                    folded_[handles_.toDense(eid)] = isUndo ? ((item.flags & editor::history::kRowOrderBeforeFolded) != 0u)
                                                            : ((item.flags & editor::history::kRowOrderAfterFolded) != 0u);
                }
            }
            ++structureRevision_;
            if (hasCadGenerators()) ++cadGeneratorRevision_;
            if (!targetParams_.empty()) {
                allTransformsDirty_ = true;
                ++transformRevision_;
            }
            fullGpuUploadPending_ = true;
        } else if constexpr (std::is_same_v<T, editor::history::ParamDeltaEdit>) {
            if (item.flags & editor::history::kParamHasFieldEntry) {
                const bool hasField = isUndo ? ((item.flags & editor::history::kParamHadBeforeFld) != 0u)
                                             : ((item.flags & editor::history::kParamHasAfterFld) != 0u);
                if (hasField) {
                    FrameFieldEntry fe{};
                    fe.name    = item.fieldName;
                    fe.kind    = isUndo ? item.beforeFieldKind : item.afterFieldKind;
                    fe.strVal  = isUndo ? item.beforeFieldStr  : item.afterFieldStr;
                    fe.numVal  = isUndo ? item.beforeFieldNum  : item.afterFieldNum;
                    fe.boolVal = isUndo ? item.beforeFieldBool : item.afterFieldBool;
                    fields_.write(item.owner, std::move(fe));
                } else {
                    fields_.remove(item.owner, item.fieldName);
                }
            }
            if (item.flags & editor::history::kParamHasName) {
                if (const EntityId eid = findByGuid(item.owner); eid.isValid()) {
                    names_[handles_.toDense(eid)] = isUndo ? item.beforeName : item.afterName;
                    ++structureRevision_;
                } else {
                    ok = false;
                }
            }
        } else if constexpr (std::is_same_v<T, editor::history::MaterialDeltaEdit>) {
            using K = editor::history::MaterialOpKind;
            switch (item.opKind) {
            case K::Rename: {
                const u32 idx = findMaterialByGuid(item.targetGuid);
                if (idx < materials_.size() && !isDefaultMaterial(idx)) {
                    materials_[idx].name = isUndo ? item.beforeName : item.afterName;
                    ++materialRevision_;
                } else {
                    ok = false;
                }
                break;
            }
            case K::AssignBase: {
                const EntityId eid = findByGuid(item.targetGuid);
                if (eid.isValid() && isAlive(eid)) {
                    const Guid128 muid = isUndo ? item.beforeMatUid : item.afterMatUid;
                    const u32 fallback = isUndo ? item.beforeMatIdx : item.afterMatIdx;
                    const u32 resolved = muid.isValid() ? findMaterialByGuid(muid) : fallback;
                    setEntityMaterial(eid, (resolved < materials_.size()) ? resolved : kInvalidU32);
                } else {
                    ok = false;
                }
                break;
            }
            case K::HiddenCards: {
                const bool hide = isUndo ? item.hideBefore : item.hideAfter;
                for (const Guid128& g : item.cardTextureUids) {
                    if (hide) hiddenTextureCards_.insert(g);
                    else hiddenTextureCards_.erase(g);
                }
                for (auto& material : materials_) resolveMaterialTextureGuids(material);
                ++materialRevision_;
                break;
            }
            case K::NamedSurface: {
                const EntityId eid = findByGuid(item.targetGuid);
                if (eid.isValid() && isAlive(eid)) {
                    const bool hasSurf = isUndo ? item.hadSurfaceBefore : item.hasSurfaceAfter;
                    auto& surfs = namedSurfaces_[eid.raw];
                    auto it = std::find_if(surfs.begin(), surfs.end(),
                        [&](const NamedSurfaceDef& s) { return s.name == item.beforeName; });
                    if (!hasSurf) {
                        if (it != surfs.end()) surfs.erase(it);
                    } else {
                        NamedSurfaceDef ns{};
                        ns.name        = item.beforeName;
                        ns.cellIndices = isUndo ? item.beforeCells : item.afterCells;
                        ns.cellKeys    = isUndo ? item.beforeCellKeys : item.afterCellKeys;
                        if (it != surfs.end()) *it = std::move(ns);
                        else surfs.push_back(std::move(ns));
                    }
                    ++materialRevision_;
                    fullGpuUploadPending_ = true;
                } else {
                    ok = false;
                }
                break;
            }
            }
        } else if constexpr (std::is_same_v<T, HistoryLocalizeOp>) {
            ok = applyInstanceLocalization(item, isUndo);
        } else if constexpr (std::is_same_v<T, HistorySelectionOp>) {
            ok = restoreSelection(isUndo ? item.before : item.after);
            if (ok && item.wasCustom.has_value()) writeRowKeys(item.keys, *item.wasCustom, isUndo);
        } else if constexpr (std::is_same_v<T, HistoryMotionOp>) {
            item.exchange(animation_, item.create != isUndo);
        } else if constexpr (std::is_same_v<T, HistoryAuthorOp>) {
            // Only committed actions retire the newly allocated identities.
            if (!history_.recording()) editor::author::exchangeAuthorHistory(authorData_, item.owner, item.alternate);
            else if (item.hadEnvelope) authorData_.exchangeEnvelope(item.owner, item.alternate);
            else authorData_.discardOwner(item.owner);
        } else if constexpr (std::is_same_v<T, HistoryCustomOp>) {
            if (isUndo) {
                if (item.sceneUndoFn) item.sceneUndoFn(*this);
                else if (item.undoFn) item.undoFn();
                else ok = false;
            } else {
                if (item.sceneRedoFn) item.sceneRedoFn(*this);
                else if (item.redoFn) item.redoFn();
            }
            if (!item.textureLeases.empty()) {
                for (auto& material : materials_) resolveMaterialTextureGuids(material);
            }
        } else if constexpr (std::is_same_v<T, HistoryHostLeaseOp>) {
            if (hostLeases_.applyLease) ok = hostLeases_.applyLease(item, isUndo, history_.recording());
            else ok = false;
        }
    }, op);
    return ok;
}

bool SceneStore::applyMaterialPrune(const HistoryMaterialPruneOp& op, bool isUndo) {
    const auto& nextMats       = isUndo ? op.beforeMats : op.afterMats;
    const auto& nextEntMats    = isUndo ? op.beforeEntMats : op.afterEntMats;
    const auto& nextTags       = isUndo ? op.beforeTags : op.afterTags;
    const auto& nextPlantBinds = isUndo ? op.beforePlantBinds : op.afterPlantBinds;
    const auto& nextPals       = isUndo ? op.beforePals : op.afterPals;

    std::vector<Guid128> prevMatUids;
    prevMatUids.reserve(materials_.size());
    for (const auto& m : materials_) prevMatUids.push_back(m.uid);
    const auto extRemap = replaceMaterialsPreservingExternal(nextMats);
    std::unordered_set<u32> touchedSlots;
    for (const Guid128& tg : op.newlyHiddenTex) {
        if (isUndo) hiddenTextureCards_.erase(tg);
        else hiddenTextureCards_.insert(tg);
    }
    for (const auto& [g, mid] : nextEntMats) {
        if (EntityId eid = findByGuid(g); eid.isValid()) {
            const u32 s = handles_.toDense(eid);
            materialIds_[s] = mid;
            touchedSlots.insert(s);
        }
    }
    if (!extRemap.empty()) {
        for (u32 i = 0; i < count(); ++i) {
            if (touchedSlots.contains(i)) continue;
            if (auto it = extRemap.find(materialIds_[i]); it != extRemap.end()) {
                materialIds_[i] = it->second;
                markDirtySlot(i);
            }
        }
    }
    std::unordered_set<u32> touchedTags;
    for (const auto& [g, tgs] : nextTags) {
        if (EntityId eid = findByGuid(g); eid.isValid()) {
            materialTags_[eid.raw] = tgs;
            touchedTags.insert(eid.raw);
        }
    }
    if (!extRemap.empty()) {
        for (auto& [rawId, tgs] : materialTags_) {
            if (touchedTags.contains(rawId)) continue;
            for (auto& tg : tgs) {
                if (auto it = extRemap.find(tg.materialId); it != extRemap.end()) tg.materialId = it->second;
            }
        }
    }
    for (const auto& [g, bind] : nextPlantBinds) {
        if (EntityId eid = findByGuid(g); eid.isValid()) plantMatBindings_[eid.raw] = bind;
    }
    std::unordered_set<u32> restoredMeshes;
    if (canonicalMeshesMut_) {
        bool palChanged = false;
        for (const auto& [mi, pal] : nextPals) {
            if (mi < canonicalMeshesMut_->size()) {
                (*canonicalMeshesMut_)[mi].materialPalette = pal;
                restoredMeshes.insert(mi);
                palChanged = true;
            }
        }
        for (u32 mi = 0; mi < static_cast<u32>(canonicalMeshesMut_->size()); ++mi) {
            if (restoredMeshes.contains(mi)) continue;
            auto& pal = (*canonicalMeshesMut_)[mi].materialPalette;
            if (pal.empty()) continue;
            for (u32& pm : pal) {
                if (pm < prevMatUids.size() && prevMatUids[pm].isValid()) {
                    const u32 resolved = findMaterialByGuid(prevMatUids[pm]);
                    const u32 nextM = (resolved != kInvalidU32) ? resolved : 0u;
                    if (nextM != pm) { pm = nextM; palChanged = true; }
                } else if (pm >= materials_.size()) {
                    pm = 0u; palChanged = true;
                }
            }
            restoredMeshes.insert(mi);
        }
        if (palChanged) ++meshPaletteRevision_;
    } else if (!nextPals.empty() || !hostMeshPalettes_.empty()) {
        bool palChanged = false;
        for (const auto& [mi, pal] : nextPals) {
            hostMeshPalettes_[mi] = pal;
            restoredMeshes.insert(mi);
            palChanged = true;
        }
        for (auto& [mi, pal] : hostMeshPalettes_) {
            if (restoredMeshes.contains(mi) || pal.empty()) continue;
            for (u32& pm : pal) {
                if (pm < prevMatUids.size() && prevMatUids[pm].isValid()) {
                    const u32 resolved = findMaterialByGuid(prevMatUids[pm]);
                    const u32 nextM = (resolved != kInvalidU32) ? resolved : 0u;
                    if (nextM != pm) { pm = nextM; palChanged = true; }
                } else if (pm >= materials_.size()) {
                    pm = 0u; palChanged = true;
                }
            }
            restoredMeshes.insert(mi);
        }
        if (palChanged) ++meshPaletteRevision_;
    }
    if (!extRemap.empty()) remapExternalMaterialReferences(extRemap, &restoredMeshes);
    for (auto& material : materials_) resolveMaterialTextureGuids(material);
    ++materialRevision_;
    fullGpuUploadPending_ = true;
    return true;
}

bool SceneStore::undo() {
    return transferHistory(true);
}
bool SceneStore::redo() {
    return transferHistory(false);
}

void SceneStore::cancelTransfer() {
    if (!activeTransfer_.active) return;
    if (!activeTransfer_.isRollback) {
        auto& branch = history_.branch(activeTransfer_.isUndo);
        if (!branch.empty() && branch.back().seq == activeTransfer_.serial) {
            auto& entry = branch.back();
            for (size_t i = activeTransfer_.leaseSwaps.size(); i-- > 0;) {
                const auto& sw = activeTransfer_.leaseSwaps[i];
                if (sw.opIdx < entry.ops.size()) {
                    if (auto* hl = std::get_if<HistoryHostLeaseOp>(&entry.ops[sw.opIdx])) {
                        if (sw.newLeaseId != 0u && sw.newLeaseId != sw.original.leaseId && hostLeases_.evictLease) {
                            hostLeases_.evictLease(sw.newLeaseId, hl->kind);
                        }
                        *hl = sw.original;
                    }
                }
            }
        }
    }
    activeTransfer_.reset();
    recomputeHistoryByteTotals();
}

void SceneStore::finishActiveTransferSuccess() {
    const bool isUndo = activeTransfer_.isUndo;
    const u64  serial = activeTransfer_.serial;
    auto& entry = history_.branch(isUndo).back();
    if (hostLeases_.evictLease) {
        for (const auto& sw : activeTransfer_.leaseSwaps) {
            if (sw.original.leaseId != 0u && sw.newLeaseId != sw.original.leaseId) {
                hostLeases_.evictLease(sw.original.leaseId, sw.original.kind);
            }
        }
    }
    prepareHistoryTextureLeases(entry);
    if (entry.textureLeases != activeTransfer_.oldTextureLeases) {
        adjustHistoryTextureLeases(entry, true);
        HistoryEntry releaseTmp{};
        releaseTmp.textureLeases = std::move(activeTransfer_.oldTextureLeases);
        adjustHistoryTextureLeases(releaseTmp, false);
    }
    for (const auto& [cg, worldM] : activeTransfer_.preservedNavCamWorlds) {
        const EntityId cid = findByGuid(cg);
        if (!cid.isValid() || !isAlive(cid)) continue;
        const EntityId pId = parentOf(cid);
        Mat4d desiredLocal = worldM;
        if (pId.isValid() && isAlive(pId) && kinds_[handles_.toDense(pId)] != EntityKind::Cloner) {
            desiredLocal = Mat4d::mulAffine(Mat4d::inverseAffine(computeLiveWorldTransform(handles_.toDense(pId))), worldM);
        }
        setLocalTransform(cid, desiredLocal);
    }
    if (animation_.hasTracks()) {
        std::unordered_set<Guid128, Guid128Hash> skipGuids = activeManualAnimOverrideGuids();
        for (const auto& [cg, _] : activeTransfer_.preservedNavCamWorlds) skipGuids.insert(cg);
        animation_.evaluateIntoScene(*this, animation_.timeline().currentFrame, &skipGuids);
    }
    if (activeTransfer_.orderPtr) activeTransfer_.orderPtr->placementRevision = structureRevision_;
    activeTransfer_.reset();
    recomputeHistoryByteTotals();
    history_.reserveInverse(isUndo);
    (void)history_.complete(isUndo, serial);
    refreshHistoryTextureBytes();
    enforceHistoryBudget(&history_.branch(!isUndo));
    lastHistoryReplayAction_ = isUndo ? "undo" : "redo";
    ++historyReplayRevision_;
}

TransferStepResult SceneStore::finishActiveRollback(bool restored) {
    if (!history_.recording()) {
        activeTransfer_.reset();
        return {TransferStepResult::Kind::Empty};
    }
    std::vector<EntityId> selected(batchSelection_.ordered.size());
    EntityId focus;
    if (editor::writeSelection({batchSelection_.ordered, batchSelection_.primary}, std::span(selected), focus,
                               EntityId::invalid(), [&](Guid128 id, u32) { return findByGuid(id); })) {
        setSelectionWithPrimary(selected, focus);
    } else {
        restored = false;
    }
    for (const auto& entry : history_.pending()) {
        evictHostLeases(entry);
        adjustHistoryTextureLeases(entry, false);
        adjustHistoryMeshLeases(entry, false);
    }
    // A rejected sample consumes serials without publishing an edit. Only a
    // fully restored, immediately adjacent batch can continue the gesture.
    if (!restored) controlHistory_ = {};
    else if (!history_.pending().empty() && controlHistory_.next == history_.pending().front().seq)
        controlHistory_.next = history_.mark();
    history_.close();
    batchSelection_ = {};
    activeTransfer_.reset();
    recomputeHistoryByteTotals();
    refreshHistoryTextureBytes();
    TransferStepResult out{};
    out.kind       = restored ? TransferStepResult::Kind::Done : TransferStepResult::Kind::Conflict;
    out.isUndo     = true;
    out.isRollback = true;
    if (!restored) out.error = "Atomic rollback incomplete";
    return out;
}

TransferStepResult SceneStore::advanceActiveTransfer() {
    if (!activeTransfer_.active) return {TransferStepResult::Kind::Empty};
    auto getOp = [&](const ActiveTransfer::StepRef& sr) -> HistoryOp& {
        if (activeTransfer_.isRollback) return history_.pending()[sr.entryIdx].ops[sr.opIdx];
        return history_.branch(activeTransfer_.isUndo).back().ops[sr.opIdx];
    };

    if (activeTransfer_.isRecovery) {
        while (activeTransfer_.recoveryIndex > 0u) {
            const size_t stepPos = --activeTransfer_.recoveryIndex;
            const auto& sr = activeTransfer_.steps[stepPos];
            auto& op = getOp(sr);
            if (auto* hl = std::get_if<HistoryHostLeaseOp>(&op)) {
                HistoryHostLeaseOp restoredLease = *hl;
                for (size_t si = activeTransfer_.leaseSwaps.size(); si-- > 0;) {
                    if (activeTransfer_.leaseSwaps[si].entryIdx == sr.entryIdx &&
                        activeTransfer_.leaseSwaps[si].opIdx == sr.opIdx) {
                        const auto sw = activeTransfer_.leaseSwaps[si];
                        activeTransfer_.leaseSwaps.erase(activeTransfer_.leaseSwaps.begin() + static_cast<ptrdiff_t>(si));
                        if (sw.newLeaseId != 0u && sw.newLeaseId != sw.original.leaseId && hostLeases_.evictLease) {
                            hostLeases_.evictLease(sw.newLeaseId, hl->kind);
                        }
                        *hl = sw.original;
                        restoredLease = sw.original;
                        break;
                    }
                }
                if (hl->flags & kLeaseHasAsyncApply) {
                    TransferStepResult r{};
                    r.kind       = TransferStepResult::Kind::NeedHostLease;
                    r.lease      = restoredLease;
                    r.isUndo     = !activeTransfer_.isUndo;
                    r.isRollback = false;
                    r.isRecovery = true;
                    r.isGroup    = activeTransfer_.isGroup;
                    r.serial     = activeTransfer_.serial;
                    r.stepIndex  = static_cast<u32>(stepPos);
                    r.totalSteps = static_cast<u32>(activeTransfer_.steps.size());
                    return r;
                }
                if (hostLeases_.applyLease) (void)hostLeases_.applyLease(*hl, !activeTransfer_.isUndo, false);
            } else {
                ScopedHistoryReplay replay(historyReplay_);
                (void)applyHistoryOp(op, !activeTransfer_.isUndo, false);
            }
        }
        TransferStepResult out{};
        out.kind       = activeTransfer_.failKind;
        out.isUndo     = activeTransfer_.isUndo;
        out.isRecovery = true;
        out.serial     = activeTransfer_.serial;
        out.error      = std::move(activeTransfer_.failError);
        activeTransfer_.reset();
        recomputeHistoryByteTotals();
        return out;
    }

    while (activeTransfer_.cursor < activeTransfer_.steps.size()) {
        const size_t stepPos = activeTransfer_.cursor;
        const auto& sr = activeTransfer_.steps[stepPos];
        auto& op = getOp(sr);
        if (auto* hl = std::get_if<HistoryHostLeaseOp>(&op); hl && (hl->flags & kLeaseHasAsyncApply)) {
            TransferStepResult r{};
            r.kind       = TransferStepResult::Kind::NeedHostLease;
            r.lease      = *hl;
            r.isUndo     = activeTransfer_.isUndo;
            r.isRollback = activeTransfer_.isRollback;
            r.isRecovery = false;
            r.isGroup    = activeTransfer_.isGroup;
            r.serial     = activeTransfer_.serial;
            r.stepIndex  = static_cast<u32>(stepPos);
            r.totalSteps = static_cast<u32>(activeTransfer_.steps.size());
            return r;
        }
        bool ok = true;
        {
            ScopedHistoryReplay replay(historyReplay_);
            ok = applyHistoryOp(op, activeTransfer_.isUndo, activeTransfer_.orderUnchanged);
        }
        if (!ok) {
            if (activeTransfer_.isRollback) {
                activeTransfer_.rollbackOk = false;
                ++activeTransfer_.cursor;
                ++activeTransfer_.appliedCount;
                continue;
            }
            activeTransfer_.failKind  = TransferStepResult::Kind::Conflict;
            activeTransfer_.failError = "History no longer matches this document";
            if (activeTransfer_.appliedCount > 0u) {
                activeTransfer_.isRecovery    = true;
                activeTransfer_.recoveryIndex = activeTransfer_.appliedCount;
                return advanceActiveTransfer();
            }
            activeTransfer_.reset();
            return {TransferStepResult::Kind::Conflict, {}, {}, activeTransfer_.isUndo, false, false, false, 0u, 0u, 0u,
                    "History no longer matches this document"};
        }
        ++activeTransfer_.cursor;
        ++activeTransfer_.appliedCount;
    }

    if (activeTransfer_.isRollback) {
        return finishActiveRollback(activeTransfer_.rollbackOk);
    }
    const bool wasUndo = activeTransfer_.isUndo;
    const u64  ser     = activeTransfer_.serial;
    const bool wasGrp  = activeTransfer_.isGroup;
    const u32  tot     = static_cast<u32>(activeTransfer_.steps.size());
    finishActiveTransferSuccess();
    TransferStepResult done{};
    done.kind       = TransferStepResult::Kind::Done;
    done.isUndo     = wasUndo;
    done.isGroup    = wasGrp;
    done.serial     = ser;
    done.stepIndex  = tot;
    done.totalSteps = tot;
    return done;
}

TransferStepResult SceneStore::beginTransfer(bool isUndo) {
    if (historyReplay_ || activeTransfer_.active) {
        return {TransferStepResult::Kind::Conflict, {}, {}, isUndo, false, false, false, 0u, 0u, 0u, "History transfer busy"};
    }
    finishControlGesture();
    const auto replay = history_.plan(isUndo);
    if (!replay.count) return {TransferStepResult::Kind::Empty, {}, {}, isUndo};
    auto& entry = history_.branch(isUndo).back();
    const u64 beforeBytes = computeEntryBytes(entry);
#if defined(__cpp_exceptions)
    try {
#endif
        ReplayProjection projection(*this, entry.ops, beforeBytes);
        for (size_t i = 0; i < replay.count; ++i) {
            if (!projection.accept(entry.ops[replay.index(i)], replay.undo)) {
                return {TransferStepResult::Kind::Conflict, {}, {}, isUndo, false, false, false, entry.seq, 0u, 0u,
                        "History no longer matches this document"};
            }
        }
        if (historyBudget_.totalLimitBytes < UINT64_MAX &&
            editor::historyCut({1, 1}, {}, projection.bytes(), historyBudget_.totalLimitBytes).action ==
                editor::HistoryAction::Blocked) {
            return {TransferStepResult::Kind::BudgetExceeded, {}, {}, isUndo, false, false, false, entry.seq, 0u, 0u,
                    "The complete history inverse exceeds the RAM budget."};
        }
        if (!entryHasAsyncHostLease(entry)) history_.reserveInverse(isUndo);
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        return {TransferStepResult::Kind::BudgetExceeded, {}, {}, isUndo, false, false, false, entry.seq, 0u, 0u,
                "Out of memory reserving history inverse"};
    }
#endif

    // Fast synchronous path when no async host leases are present (100% Desktop + pure-native WASM entries).
    if (!entryHasAsyncHostLease(entry)) {
        std::vector<Guid128> oldLeases = entry.textureLeases;
        if (!replayHistory(entry, replay)) {
            return {TransferStepResult::Kind::Conflict, {}, {}, isUndo, false, false, false, entry.seq, 0u, 0u,
                    "History replay failed"};
        }
        prepareHistoryTextureLeases(entry);
        if (entry.textureLeases != oldLeases) {
            adjustHistoryTextureLeases(entry, true);
            HistoryEntry releaseTmp{};
            releaseTmp.textureLeases = std::move(oldLeases);
            adjustHistoryTextureLeases(releaseTmp, false);
        }
        const u64 afterBytes = computeEntryBytes(entry);
        historyBytes_ = historyBytes_ > beforeBytes ? (historyBytes_ - beforeBytes) : 0u;
        historyBytes_ = satAdd64(historyBytes_, afterBytes);
        if (!history_.complete(isUndo, entry.seq)) {
            return {TransferStepResult::Kind::Conflict, {}, {}, isUndo, false, false, false, entry.seq, 0u, 0u,
                    "History commit failed"};
        }
        recomputeHistoryByteTotals();
        refreshHistoryTextureBytes();
        enforceHistoryBudget(&history_.branch(!isUndo));
        lastHistoryReplayAction_ = isUndo ? "undo" : "redo";
        ++historyReplayRevision_;
        TransferStepResult done{};
        done.kind       = TransferStepResult::Kind::Done;
        done.isUndo     = isUndo;
        done.isGroup    = entry.ops.size() > 1u;
        done.serial     = entry.seq;
        done.stepIndex  = static_cast<u32>(replay.count);
        done.totalSteps = static_cast<u32>(replay.count);
        return done;
    }

    // Stepped asynchronous path for entries containing async WebGPU/DOM host leases.
    activeTransfer_.reset();
    activeTransfer_.active           = true;
    activeTransfer_.isUndo           = isUndo;
    activeTransfer_.isRollback       = false;
    activeTransfer_.isRecovery       = false;
    activeTransfer_.isGroup          = entry.ops.size() > 1u;
    activeTransfer_.serial           = entry.seq;
    activeTransfer_.beforeBytes      = beforeBytes;
    activeTransfer_.beforeUiBytes    = entry.uiBytes();
    activeTransfer_.oldTextureLeases = entry.textureLeases;
    activeTransfer_.steps.reserve(replay.count);
    for (size_t i = 0u; i < replay.count; ++i) {
        activeTransfer_.steps.push_back({0u, replay.index(i)});
    }
    for (auto& op : entry.ops) {
        if (auto* item = std::get_if<HistoryRowsOp>(&op)) {
            if (item->stepCount == entry.ops.size() && item->placementRevision == structureRevision_) {
                activeTransfer_.orderPtr = item;
                activeTransfer_.orderUnchanged = true;
            }
            break;
        }
    }
    auto res = advanceActiveTransfer();
    res.groupLeases.reserve(replay.count);
    for (size_t i = 0u; i < replay.count; ++i) {
        if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&entry.ops[replay.index(i)])) {
            res.groupLeases.push_back(*hl);
        }
    }
    return res;
}

TransferStepResult SceneStore::beginAtomicRollback() {
    if (!history_.recording() || activeTransfer_.active) {
        return {TransferStepResult::Kind::Empty, {}, {}, true, true};
    }
    bool anyAsync = false;
    for (const auto& entry : history_.pending()) {
        if (entryHasAsyncHostLease(entry)) { anyAsync = true; break; }
    }
    if (!anyAsync) {
        bool restored = true;
        const auto rollback = history_.rollback();
        for (size_t i = 0; i < rollback.count; ++i) {
            auto& entry = history_.pending()[rollback.index(i)];
            if (!replayHistory(entry, editor::replayOrder(entry.ops.size(), true))) restored = false;
        }
        return finishActiveRollback(restored);
    }

    activeTransfer_.reset();
    activeTransfer_.active     = true;
    activeTransfer_.isUndo     = true;
    activeTransfer_.isRollback = true;
    activeTransfer_.isRecovery = false;
    activeTransfer_.isGroup    = true;
    activeTransfer_.rollbackOk = true;
    activeTransfer_.serial     = history_.pending().empty() ? 0u : history_.pending().front().seq;
    const auto rollback = history_.rollback();
    std::vector<HistoryHostLeaseOp> groupLeases;
    for (size_t i = 0u; i < rollback.count; ++i) {
        const size_t eIdx = rollback.index(i);
        const auto& entry = history_.pending()[eIdx];
        const auto ord = editor::replayOrder(entry.ops.size(), true);
        for (size_t j = 0u; j < ord.count; ++j) {
            const size_t opIdx = ord.index(j);
            activeTransfer_.steps.push_back({eIdx, opIdx});
            if (const auto* hl = std::get_if<HistoryHostLeaseOp>(&entry.ops[opIdx])) {
                groupLeases.push_back(*hl);
            }
        }
    }
    auto res = advanceActiveTransfer();
    res.groupLeases = std::move(groupLeases);
    return res;
}

TransferStepResult SceneStore::stepTransfer(bool hostOk,
                                            std::optional<HistoryHostLeaseOp> updatedLease,
                                            std::string hostError) {
    if (!activeTransfer_.active) {
        return {TransferStepResult::Kind::Empty};
    }
    if (activeTransfer_.isRecovery) {
        return advanceActiveTransfer();
    }
    if (activeTransfer_.cursor >= activeTransfer_.steps.size()) {
        return advanceActiveTransfer();
    }
    const size_t stepPos = activeTransfer_.cursor;
    const auto& sr = activeTransfer_.steps[stepPos];
    auto& op = activeTransfer_.isRollback
        ? history_.pending()[sr.entryIdx].ops[sr.opIdx]
        : history_.branch(activeTransfer_.isUndo).back().ops[sr.opIdx];
    auto* hl = std::get_if<HistoryHostLeaseOp>(&op);
    if (!hl) {
        return advanceActiveTransfer();
    }

    if (!hostOk) {
        if (activeTransfer_.isRollback) {
            activeTransfer_.rollbackOk = false;
            ++activeTransfer_.cursor;
            ++activeTransfer_.appliedCount;
            return advanceActiveTransfer();
        }
        activeTransfer_.failKind  = TransferStepResult::Kind::Conflict;
        activeTransfer_.failError = hostError.empty() ? "Host history replay failed" : std::move(hostError);
        if (activeTransfer_.appliedCount > 0u) {
            activeTransfer_.isRecovery    = true;
            activeTransfer_.recoveryIndex = activeTransfer_.appliedCount;
            return advanceActiveTransfer();
        }
        TransferStepResult out{};
        out.kind   = activeTransfer_.failKind;
        out.isUndo = activeTransfer_.isUndo;
        out.serial = activeTransfer_.serial;
        out.error  = std::move(activeTransfer_.failError);
        activeTransfer_.reset();
        return out;
    }

    if (!activeTransfer_.isRollback && updatedLease.has_value()) {
        if (updatedLease->uiBytes > 0u) {
            const u64 nextStagedUi = satAdd64(activeTransfer_.stagedUiBytes, updatedLease->uiBytes);
            const u64 fixedBytes   = satAdd64(hostReservedBytes_, hostExternalBytes_);
            if (!admitHostTransfer(activeTransfer_.isUndo, nextStagedUi, fixedBytes)) {
                if (updatedLease->leaseId != 0u && updatedLease->leaseId != hl->leaseId && hostLeases_.evictLease) {
                    hostLeases_.evictLease(updatedLease->leaseId, updatedLease->kind);
                }
                activeTransfer_.failKind  = TransferStepResult::Kind::BudgetExceeded;
                activeTransfer_.failError = "The complete history inverse exceeds the RAM budget.";
                if (activeTransfer_.appliedCount > 0u) {
                    activeTransfer_.isRecovery    = true;
                    activeTransfer_.recoveryIndex = activeTransfer_.appliedCount;
                    return advanceActiveTransfer();
                }
                TransferStepResult out{};
                out.kind   = activeTransfer_.failKind;
                out.isUndo = activeTransfer_.isUndo;
                out.serial = activeTransfer_.serial;
                out.error  = std::move(activeTransfer_.failError);
                activeTransfer_.reset();
                return out;
            }
            activeTransfer_.stagedUiBytes = nextStagedUi;
        }
        activeTransfer_.leaseSwaps.push_back({sr.entryIdx, sr.opIdx, *hl, updatedLease->leaseId});
        *hl = *updatedLease;
    }

    ++activeTransfer_.cursor;
    ++activeTransfer_.appliedCount;
    return advanceActiveTransfer();
}

bool SceneStore::transferHistory(bool isUndo) {
    const auto res = beginTransfer(isUndo);
    return res.kind == TransferStepResult::Kind::Done;
}

bool SceneStore::replayHistory(HistoryEntry& entry, editor::ReplayOrder steps) {
    const bool isUndo = steps.undo;
    bool restored = true;
    // Compare before the entry's own parent and lifetime writes. A
    // combined transaction can have several different sets of live rows.
    // Only reuse the sparse projection for the complete original edit.
    HistoryRowsOp* order = nullptr;
    for (auto& op : entry.ops) if (auto* item = std::get_if<HistoryRowsOp>(&op)) {
        if (item->stepCount == entry.ops.size() && item->placementRevision == structureRevision_) order = item;
        break;
    }
    // Preserve navigated Camera world frames across non-authored-camera hierarchy/reparent/object-copy Undo
    // (AGENTS.md:57,58: navigated cameras keep their frames; newly restored copied cameras keep authored placement)
    std::vector<std::pair<Guid128, Mat4d>> preservedNavCamWorlds;
    if (!cameraNavRevisions_.empty()) {
        for (const auto& [cg, rev] : cameraNavRevisions_) {
            if (rev == 0u) continue;
            const EntityId cid = findByGuid(cg);
            if (!cid.isValid() || !isAlive(cid)) continue;
            // Collect camera and its transform-inheriting ancestor chain (Cloner children ignore Cloner transform).
            std::vector<Guid128> chainGuids;
            chainGuids.push_back(cg);
            u32 curSlot = handles_.toDense(cid);
            for (u32 depth = 0; curSlot != kInvalidU32 && depth < count(); ++depth) {
                const u32 pSlot = parentSlots_[curSlot];
                if (pSlot == kInvalidU32 || kinds_[pSlot] == EntityKind::Cloner) break;
                chainGuids.push_back(guids_[pSlot]);
                curSlot = pSlot;
            }
            const auto inChainGuid = [&](Guid128 g) {
                return std::find(chainGuids.begin(), chainGuids.end(), g) != chainGuids.end();
            };
            // Only preserve if this history entry is NOT an explicit authored transform on this camera or its ancestors.
            bool explicitCameraTransform = false;
            for (const auto& op : entry.ops) {
                if (const auto* tb = std::get_if<editor::transform::TransformBatch>(&op)) {
                    for (const auto& ed : tb->edits) {
                        if ((ed.mask & editor::transform::Local) && inChainGuid(ed.owner)) { explicitCameraTransform = true; break; }
                    }
                } else if (const auto* po = std::get_if<HistoryPositionOp>(&op)) {
                    if (inChainGuid(po->owner)) explicitCameraTransform = true;
                } else if (const auto* rep = std::get_if<HistoryReparentOp>(&op)) {
                    if (inChainGuid(rep->edit.owner)) explicitCameraTransform = true;
                }
                if (explicitCameraTransform) break;
            }
            if (!explicitCameraTransform) {
                preservedNavCamWorlds.emplace_back(cg, computeLiveWorldTransform(handles_.toDense(cid)));
            }
        }
    }
    {
        ScopedHistoryReplay replay(historyReplay_);
        std::unordered_set<Guid128, Guid128Hash> entryAddedMatGuids;
        if (isUndo) {
            for (const auto& op : entry.ops) {
                if (const auto* mop = std::get_if<HistoryMaterialOp>(&op);
                    mop && mop->isAdd && mop->afterMat.uid.isValid()) {
                    entryAddedMatGuids.insert(mop->afterMat.uid);
                }
            }
        }
        std::vector<EntityId> pendingDestroy;
        struct PendingPlantCreatePrune {
            HistoryEntityCreateOp* createOp = nullptr;
            Guid128                matGuid{};
        };
        std::vector<PendingPlantCreatePrune> pendingCreatePlantMats;
        auto flushPendingDestroy = [&]() {
            if (pendingDestroy.empty()) return;
            destroyEntitiesBatch(pendingDestroy);
            pendingDestroy.clear();
            if (!pendingCreatePlantMats.empty()) {
                for (const auto& pm : pendingCreatePlantMats) {
                    const u32 idx = findMaterialByGuid(pm.matGuid);
                    if (idx < materials_.size() && !isDefaultMaterial(idx) && !isMaterialReferencedLive(idx)) {
                        if (!history_.recording() && pm.createOp) {
                            MaterialRecord rec = materials_[idx];
                            captureMaterialTextureGuids(rec);
                            pm.createOp->prunedPlantMaterials.push_back(StashedPlantMaterial{idx, std::move(rec)});
                        }
                        eraseMaterialAtAndRemap(idx);
                    }
                }
                pendingCreatePlantMats.clear();
            }
        };
        for (size_t i = 0; i < steps.count; ++i) {
            auto& op = entry.ops[steps.index(i)];
            auto* create = std::get_if<HistoryEntityCreateOp>(&op);
            auto* remove = std::get_if<HistoryEntityDeleteOp>(&op);
            auto* snap = create ? &create->snap : remove ? &remove->snap : nullptr;
            const bool erase = isUndo ? create != nullptr : remove != nullptr;
            if (!erase) flushPendingDestroy();
            // Stack transfers have already projected the complete entry.
            // Atomic rollback consumes its private entries directly. Resolve
            // the same row transition here without allocating another journal.
            if (history_.recording() && snap) {
                const auto id = findByGuid(snap->guid);
                std::optional<Guid128> live;
                if (isAlive(id)) {
                    const auto parent = parentOf(id);
                    live = isAlive(parent) ? guids_[toDense(parent)] : Guid128{};
                }
                const bool parent = !snap->parentGuid.isValid() || isAlive(findByGuid(snap->parentGuid));
                if (!editor::writeOwnerLink(live, {snap->guid, snap->parentGuid}, parent, !erase)) {
                    restored = false;
                    continue;
                }
            }
            if (erase) {
                const EntityId id = findByGuid(snap->guid);
                if (!id.isValid() || (snap->groupPayload && !history_.recording() &&
                    !saveGroupPayload(*snap, handles_.toDense(id), true))) restored = false;
                else {
                    if (isUndo && create != nullptr) {
                        // Atomic rollback removes unpublished copies. Regular Undo keeps their IDs.
                        if (history_.recording() && snap->hasAuthorData) authorData_.discardOwner(snap->guid);
                        const u32 slot = handles_.toDense(id);
                        if (!history_.recording()) {
                            create->prunedPlantMaterials.clear();
                            if (create->snap.meshIndex == kInvalidU32 && meshIndices_[slot] != kInvalidU32) {
                                create->snap.meshIndex = meshIndices_[slot];
                                create->snap.localSphere = localSpheres_[slot];
                                adjustHistoryMeshEntityRef(create->snap.meshIndex, create->snap.guid, true);
                            }
                            if (canonicalMeshesMut_ && create->snap.meshIndex < canonicalMeshesMut_->size()) {
                                const auto& cm = (*canonicalMeshesMut_)[create->snap.meshIndex];
                                if (!cm.materialPalette.empty()) {
                                    create->stashedMeshPaletteGuids.clear();
                                    create->stashedMeshPaletteGuids.reserve(cm.materialPalette.size());
                                    for (u32 pm : cm.materialPalette) {
                                        create->stashedMeshPaletteGuids.push_back(pm < materials_.size() ? materials_[pm].uid : Guid128{});
                                    }
                                    create->stashedMeshTriMats = cm.triMaterialIds;
                                }
                            }
                        }
                        if (auto pit = plantMatBindings_.find(id.raw); pit != plantMatBindings_.end()) {
                            if (!history_.recording()) {
                                create->hasStashedPlantBinding = true;
                                create->stashedPlantBinding    = pit->second;
                                create->stashedBarkMatGuid     = (pit->second.barkMatId < materials_.size()) ? materials_[pit->second.barkMatId].uid : Guid128{};
                                create->stashedFoliageMatGuid  = (pit->second.foliageMatId < materials_.size()) ? materials_[pit->second.foliageMatId].uid : Guid128{};
                            }
                            const auto notePlantMat = [&](u32 mid) {
                                if (mid < materials_.size() && !isDefaultMaterial(mid)) {
                                    const Guid128 u = materials_[mid].uid;
                                    // If a HistoryMaterialOp{isAdd=true} in the same entry owns this
                                    // material, let that op erase/re-insert it (prevents double-prune
                                    // deadlock on Paste Plant -> Undo, C-114 / C55-01).
                                    if (!u.isValid() || entryAddedMatGuids.contains(u)) return;
                                    auto it = std::find_if(pendingCreatePlantMats.begin(), pendingCreatePlantMats.end(),
                                        [&](const PendingPlantCreatePrune& p) { return p.matGuid == u; });
                                    if (it != pendingCreatePlantMats.end()) {
                                        // Undo iterates in reverse order, so updating createOp attaches
                                        // shared pruned materials to the EARLIEST Plant op in forward Redo order.
                                        it->createOp = create;
                                    } else {
                                        pendingCreatePlantMats.push_back(PendingPlantCreatePrune{create, u});
                                    }
                                }
                            };
                            notePlantMat(pit->second.barkMatId);
                            notePlantMat(pit->second.foliageMatId);
                        }
                    }
                    pendingDestroy.push_back(id);
                }
            } else {
                if (!applyHistoryOp(op, isUndo, order != nullptr)) restored = false;
            }
        }
        flushPendingDestroy();
    }
    for (const auto& [cg, worldM] : preservedNavCamWorlds) {
        const EntityId cid = findByGuid(cg);
        if (!cid.isValid() || !isAlive(cid)) continue;
        const EntityId pId = parentOf(cid);
        Mat4d desiredLocal = worldM;
        if (pId.isValid() && isAlive(pId) && kinds_[handles_.toDense(pId)] != EntityKind::Cloner) {
            desiredLocal = Mat4d::mulAffine(Mat4d::inverseAffine(computeLiveWorldTransform(handles_.toDense(pId))), worldM);
        }
        setLocalTransform(cid, desiredLocal);
    }
    if (animation_.hasTracks()) {
        std::unordered_set<Guid128, Guid128Hash> skipGuids = activeManualAnimOverrideGuids();
        for (const auto& [cg, _] : preservedNavCamWorlds) skipGuids.insert(cg);
        auto noteTransformReplay = [&](Guid128 g) {
            if (!g.isValid()) return;
            skipGuids.insert(g);
            manualAnimOverrideRev_[g] = animation_.entityTrackFingerprint(g);
        };
        for (const auto& op : entry.ops) {
            if (const auto* tb = std::get_if<editor::transform::TransformBatch>(&op)) {
                for (const auto& ed : tb->edits) {
                    if ((ed.mask & editor::transform::Local) && ed.owner.isValid()) noteTransformReplay(ed.owner);
                }
            } else if (const auto* po = std::get_if<HistoryPositionOp>(&op)) {
                if (po->owner.isValid()) noteTransformReplay(po->owner);
            } else if (const auto* rep = std::get_if<HistoryReparentOp>(&op)) {
                if (rep->edit.owner.isValid()) noteTransformReplay(rep->edit.owner);
            }
        }
        animation_.evaluateIntoScene(*this, animation_.timeline().currentFrame, &skipGuids);
    }
    if (order && restored) order->placementRevision = structureRevision_;
    return restored;
}

// =============================================================================
// Selection Queries
// =============================================================================

std::vector<EntityId> SceneStore::selectedEntities() const {
    std::vector<EntityId> out;
    if (selectedCount_ == 0) return out;
    const u32 n = count();
    if (!selectedList_.empty() && selectedList_.size() <= (n / 16u) + 16u) {
        out.reserve(selectedList_.size());
        for (EntityId sid : selectedList_) {
            const u32 s = handles_.toDense(sid);
            if (s != kInvalidU32 && (flags_[s] & kEntitySelected)) out.push_back(sid);
        }
        if (out.size() > 1u) {
            std::sort(out.begin(), out.end(), [&](EntityId a, EntityId b) {
                return handles_.toDense(a) < handles_.toDense(b);
            });
        }
        return out;
    }
    out.reserve(selectedCount_);
    for (u32 i = 0; i < n; ++i) {
        if (flags_[i] & kEntitySelected) out.push_back(entityIds_[i]);
    }
    return out;
}

std::vector<EntityId> SceneStore::distinctRoots(std::vector<EntityId> ids, bool transform) const {
    if (ids.size() < 2) {
        if (!ids.empty() && !isAlive(ids.front())) ids.clear();
        return ids;
    }
    auto slot = [&](EntityId id) { return handles_.toDense(id); };
    const u32 n = count();
    auto parent = [&](u32 i) {
        const u32 p = parentSlots_[i];
        return p >= n || (transform && kinds_[p] == EntityKind::Cloner) ? kInvalidU32 : p;
    };
    auto compact = [&](auto marks) {
        ids.resize(editor::compactRoots(std::span(ids), marks, slot, parent));
    };
    // A small edit in a large document only touches the selected ancestry.
    if (ids.size() < n / 32u) compact(std::unordered_map<u32, u8>{});
    else compact(std::vector<u8>(n));
    return ids;
}

std::vector<EntityId> SceneStore::selectedRoots() const {
    return distinctRoots(selectedEntities(), false);
}

const std::vector<EntityId>& SceneStore::selectedRootsCached() const {
    if (selectedRootsCacheSelRev_ != selectionRevision_ ||
        selectedRootsCacheStructRev_ != structureRevision_) {
        selectedRootsCache_          = selectedRoots();
        selectedRootsCacheSelRev_    = selectionRevision_;
        selectedRootsCacheStructRev_ = structureRevision_;
    }
    return selectedRootsCache_;
}

std::vector<EntityId> SceneStore::selectedTransformRoots() const {
    return distinctRoots(selectedEntities(), true);
}

const std::vector<EntityId>& SceneStore::selectedTransformRootsCached() const {
    if (selectedTransformRootsCacheSelRev_ != selectionRevision_ ||
        selectedTransformRootsCacheStructRev_ != structureRevision_) {
        selectedTransformRootsCache_          = selectedTransformRoots();
        selectedTransformRootsCacheSelRev_    = selectionRevision_;
        selectedTransformRootsCacheStructRev_ = structureRevision_;
    }
    return selectedTransformRootsCache_;
}

EntityId SceneStore::firstEnabledCamera() const {
    if (cameraParams_.empty()) return EntityId::invalid();
    u32 bestSlot = kInvalidU32;
    EntityId bestId = EntityId::invalid();
    for (const auto& [rawId, _] : cameraParams_) {
        const EntityId cid{rawId};
        const u32 slot = handles_.toDense(cid);
        if (slot != kInvalidU32 && kinds_[slot] == EntityKind::Camera &&
            isSlotEnabledEffective(slot) && slot < bestSlot) {
            bestSlot = slot;
            bestId   = cid;
        }
    }
    return bestId;
}

void SceneStore::collectHelperSlots(std::vector<u32>& outSlots) const {
    outSlots.clear();
    const size_t approx = lightParams_.size() + cameraParams_.size() + targetParams_.size();
    if (approx == 0u) return;
    outSlots.reserve(approx);
    auto pushFrom = [&](const auto& map, EntityKind expectedKind) {
        for (const auto& [rawId, _] : map) {
            const u32 slot = handles_.toDense(EntityId{rawId});
            if (slot != kInvalidU32 && kinds_[slot] == expectedKind) {
                outSlots.push_back(slot);
            }
        }
    };
    pushFrom(lightParams_,  EntityKind::Light);
    pushFrom(cameraParams_, EntityKind::Camera);
    pushFrom(targetParams_, EntityKind::Target);
    if (outSlots.size() > 1u) {
        std::sort(outSlots.begin(), outSlots.end());
        outSlots.erase(std::unique(outSlots.begin(), outSlots.end()), outSlots.end());
    }
}

EntityId SceneStore::findByGuid(Guid128 guid) const {
    auto it = guidMap_.find(guid);
    return it != guidMap_.end() ? it->second : EntityId::invalid();
}

} // namespace frame
