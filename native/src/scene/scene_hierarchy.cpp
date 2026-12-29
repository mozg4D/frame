#include "scene_store_internal.hpp"
#include "core/expansion_budget.hpp"
#include "editor/author_contract.hpp"
#include "editor/delete_edit.hpp"
#include "editor/copy_edit.hpp"
#include "editor/convert_edit.hpp"
#include "editor/rescale.hpp"
#include "editor/ungroup.hpp"

#include <cstring>

namespace frame {

using namespace store_detail;

// =============================================================================
// Hierarchy, Snapshots, Group, Ungroup, Duplicate, Delete, Rescale, AutoPivot
// =============================================================================

bool SceneStore::selectObjectRows(std::span<const EntityId> requested, bool toggle) {
    if (toggle && requested.size() != 1) return false;
    std::vector<editor::SelectionRow> rows;
    rows.reserve(requested.size() + (toggle ? selectedList_.size() : 0));
    for (const auto id : requested) {
        if (!isAlive(id)) return false;
        rows.push_back({toDense(id), siblingOrderOf(id)});
    }
    if (toggle) for (const auto id : selectedList_) rows.push_back({toDense(id), siblingOrderOf(id)});
    const auto plan = editor::orderSelection(rows, toggle);
    std::vector<EntityId> ordered;
    ordered.reserve(plan.count);
    for (u32 i = 0; i < plan.count; ++i) ordered.push_back(entityIds_[rows[i].slot]);
    setSelectionWithPrimary(ordered, plan.count ? entityIds_[plan.primary] : EntityId::invalid());
    return true;
}

EntityId SceneStore::parentOf(EntityId id) const {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return EntityId::invalid();
    const u32 p = parentSlots_[slot];
    return (p != kInvalidU32 && p < entityIds_.size()) ? entityIds_[p] : EntityId::invalid();
}

std::vector<EntityId> SceneStore::childrenOf(EntityId id) const {
    std::vector<EntityId> out;
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return out;
    const auto children = childSlotsOf(slot);
    out.reserve(children.size());
    for (u32 child : children) out.push_back(entityIds_[child]);
    return out;
}

i32 SceneStore::siblingOrderOf(EntityId id) const {
    const u32 s = handles_.toDense(id);
    return (s != kInvalidU32 && s < siblingOrders_.size()) ? siblingOrders_[s] : 0;
}

std::vector<u32> SceneStore::orderedRootSlots() const {
    std::vector<u32> roots;
    for (u32 s = 0; s < count(); ++s) if (parentSlots_[s] == kInvalidU32) roots.push_back(s);
    const auto before = [&](u32 a, u32 b) {
        return siblingOrders_[a] != siblingOrders_[b] ? siblingOrders_[a] < siblingOrders_[b] : a < b;
    };
    if (!std::is_sorted(roots.begin(), roots.end(), before)) std::sort(roots.begin(), roots.end(), before);
    return roots;
}

std::vector<u32> SceneStore::orderedSlots() const {
    auto pending = orderedRootSlots();
    if (pending.size() == count()) return pending;
    std::reverse(pending.begin(), pending.end());
    std::vector<u32> out;
    out.reserve(count());
    while (!pending.empty()) {
        const u32 slot = pending.back();
        pending.pop_back();
        out.push_back(slot);
        const auto children = childSlotsOf(slot);
        pending.insert(pending.end(), children.rbegin(), children.rend());
    }
    // Each object has at most one parent. Cycles are unreachable from roots.
    if (out.size() != count()) {
        std::vector<bool> seen(count());
        for (u32 slot : out) seen[slot] = true;
        for (u32 i = 0; i < count(); ++i) if (!seen[i]) out.push_back(i);
    }
    return out;
}

// A document's flat authoring order differs from a Browser traversal. An
// object can precede its parent. Never infer either order from recycled IDs.
SceneStore::AuthoredOrder SceneStore::authoredOrder() const {
    AuthoredOrder order{count(), false, {}};
    if (std::is_sorted(siblingOrders_.begin(), siblingOrders_.end())) return order;
    // Equal keys keep increasing physical slot order even on a descending run.
    if (std::adjacent_find(siblingOrders_.begin(), siblingOrders_.end(),
                           [](i32 a, i32 b) { return a <= b; }) == siblingOrders_.end()) {
        order.reverse = true;
        return order;
    }
    order.slots.resize(count());
    for (u32 i = 0; i < count(); ++i) order.slots[i] = i;
    const auto before = [&](u32 a, u32 b) {
        return siblingOrders_[a] != siblingOrders_[b] ? siblingOrders_[a] < siblingOrders_[b] : a < b;
    };
    std::sort(order.slots.begin(), order.slots.end(), before);
    return order;
}

std::vector<u32> SceneStore::authoredSlots() const {
    auto order = authoredOrder();
    if (!order.slots.empty()) return std::move(order.slots);
    std::vector<u32> result(order.size);
    for (u32 i = 0; i < order.size; ++i) result[i] = order[i];
    return result;
}

std::vector<Guid128> SceneStore::orderedGuids() const {
    std::vector<Guid128> out;
    out.reserve(count());
    for (u32 slot : orderedSlots()) out.push_back(guids_[slot]);
    return out;
}

bool SceneStore::reorderEntityRelativeTo(EntityId id, EntityId targetSibling, bool placeAfter, bool recordUndo) {
    if (!isAlive(id) || !isAlive(targetSibling) || id == targetSibling) return false;
    if (isAncestorOf(id, targetSibling)) return false;

    const EntityId targetParent = parentOf(targetSibling);
    const EntityId oldParent    = parentOf(id);

    const u32 slot = handles_.toDense(id);
    const Guid128 eGuid = guids_[slot];
    const Guid128 oldPGuid = oldParent.isValid() ? guids_[handles_.toDense(oldParent)] : Guid128{};
    const Guid128 newPGuid = targetParent.isValid() ? guids_[handles_.toDense(targetParent)] : Guid128{};
    const auto beforeLocal = localTransforms_[slot];
    const i32 movedBeforeOrder = siblingOrders_[slot];
    const bool wasCustom = hasCustomSiblingOrder_;

    bool reparented = false;
    if (oldParent != targetParent) {
        if (!reparentEntity(id, targetParent, true, false)) return false;
        reparented = true;
    }

    // Splice `id` into the global flat authoring order relative to `targetSibling`
    // without colliding keys across distinct parents (B-06 / C-08).
    auto flat = authoredSlots();
    const u32 movedSlot  = handles_.toDense(id);
    const u32 targetSlot = handles_.toDense(targetSibling);
    flat.erase(std::remove(flat.begin(), flat.end(), movedSlot), flat.end());
    auto posIt = std::find(flat.begin(), flat.end(), targetSlot);
    if (posIt == flat.end()) return false;
    if (placeAfter) {
        ++posIt;
        // Skip contiguous descendants of targetSibling so moved row follows its subtree in flat order.
        while (posIt != flat.end() && isAncestorOf(targetSibling, entityIds_[*posIt])) ++posIt;
    }
    flat.insert(posIt, movedSlot);

    std::vector<std::pair<Guid128, i32>> beforeOrders;
    std::vector<std::pair<Guid128, i32>> afterOrders;
    int64_t last = kInvalidSiblingOrder;
    const size_t totalRows = flat.size();
    for (size_t i = 0; i < totalRows; ++i) {
        const u32 ss = flat[i];
        const i32 oldOrd = (ss == movedSlot) ? movedBeforeOrder : siblingOrders_[ss];
        const int64_t upper = INT32_MAX - 16LL - static_cast<int64_t>(totalRows - i - 1u);
        const int64_t preferred = (ss == movedSlot)
            ? (i > 0u ? last + 1 : static_cast<int64_t>(firstSiblingOrder_) - 1)
            : static_cast<int64_t>(oldOrd);
        last = std::clamp(preferred, last + 1, upper);
        const i32 newOrd = static_cast<i32>(last);
        if (newOrd != oldOrd) {
            beforeOrders.emplace_back(guids_[ss], oldOrd);
            afterOrders.emplace_back(guids_[ss], newOrd);
            siblingOrders_[ss] = newOrd;
            noteSiblingOrder(newOrd);
        }
    }
    if (last >= nextSiblingOrder_) nextSiblingOrder_ = static_cast<i32>(last + 16);
    hasCustomSiblingOrder_ = true;
    ++structureRevision_; ++cadStructureRevision_;
    if (hasCadGenerators()) ++cadGeneratorRevision_;
    if (!targetParams_.empty()) {
        allTransformsDirty_ = true;
        ++transformRevision_;
    }
    fullGpuUploadPending_ = true;

    if (recordUndo) {
        HistoryEntry h{};
        h.label = reparented ? "Reparent & Reorder" : "Reorder";
        if (reparented) {
            h.ops.push_back(HistoryReparentOp{eGuid, oldPGuid, newPGuid, beforeLocal, localTransforms_[handles_.toDense(id)]});
        }
        HistoryCustomOp cop{};
        cop.approxBytes = vectorHeapBytes(beforeOrders) + vectorHeapBytes(afterOrders);
        auto undoFn = [b = std::move(beforeOrders), wasCustom](SceneStore& self) {
            for (const auto& [g, ord] : b) {
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid()) {
                    self.siblingOrders_[self.handles_.toDense(eid)] = ord;
                    self.noteSiblingOrder(ord);
                }
            }
            self.hasCustomSiblingOrder_ = wasCustom;
            ++self.structureRevision_;
            if (self.hasCadGenerators()) ++self.cadGeneratorRevision_;
            if (!self.targetParams_.empty()) {
                self.allTransformsDirty_ = true;
                ++self.transformRevision_;
            }
            self.fullGpuUploadPending_ = true;
        };
        auto redoFn = [a = std::move(afterOrders)](SceneStore& self) {
            for (const auto& [g, ord] : a) {
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid()) {
                    self.siblingOrders_[self.handles_.toDense(eid)] = ord;
                    self.noteSiblingOrder(ord);
                }
            }
            self.hasCustomSiblingOrder_ = true;
            ++self.structureRevision_;
            if (self.hasCadGenerators()) ++self.cadGeneratorRevision_;
            if (!self.targetParams_.empty()) {
                self.allTransformsDirty_ = true;
                ++self.transformRevision_;
            }
            self.fullGpuUploadPending_ = true;
        };
        cop.approxBytes += sizeof(undoFn) + sizeof(redoFn) + 64u; // Callable bodies and conservative type-erasure control storage.
        cop.sceneUndoFn = std::move(undoFn);
        cop.sceneRedoFn = std::move(redoFn);
        h.ops.push_back(std::move(cop));
        commitHistory(std::move(h));
    }
    return true;
}

void SceneStore::visitSubtree(EntityId root, const std::function<bool(EntityId, u32)>& descend) const {
    if (!isAlive(root)) return;
    std::vector<u32> stack;
    u32 slot = handles_.toDense(root);
    // Every live slot has just one parent. A valid walk visits a slot once.
    for (u32 remaining = count(); remaining; --remaining) {
        if (descend(entityIds_[slot], slot)) {
            const auto kids = childSlotsOf(slot);
            if (!kids.empty()) {
                for (size_t k = kids.size(); k-- > 1;) stack.push_back(kids[k]);
                slot = kids.front();
                continue;
            }
        }
        if (stack.empty()) break;
        slot = stack.back();
        stack.pop_back();
    }
}

std::vector<EntityId> SceneStore::subtreeOf(EntityId root) const {
    std::vector<EntityId> out;
    visitSubtree(root, [&](EntityId id, u32) { out.push_back(id); return true; });
    return out;
}

// Bind only the dependencies of Target edits, parent moves or evaluation.
// An invalid owner with a proposed reference is a pending Target creation.
// Unrelated rows do not need scratch. A parent's path is shared by all its
// children and remains finite even when the proposed edit would cycle.
bool SceneStore::readTargetGraph(TargetGraph& graph, bool evaluate, EntityId owner, EntityId parent,
                                 std::optional<Guid128> reference, const std::unordered_set<u32>* adopted) const {
    using Row = editor::TargetRow;
    if ((owner.isValid() && !isAlive(owner)) || (parent.isValid() && !isAlive(parent))) return false;
    auto& rows = graph.rows;
    auto& owners = graph.owners;
    std::unordered_map<u32, u32> slots;
    auto slot = [&](EntityId id) {
        const auto [it, fresh] = slots.try_emplace(id.raw, static_cast<u32>(owners.size()));
        if (fresh) {
            owners.push_back(id);
            const bool target = !id.isValid() || kinds_[handles_.toDense(id)] == EntityKind::Target;
            rows.push_back({Row::none, target ? Row::unbound : Row::none});
        }
        return it->second;
    };
    if (graph.camera.isValid()) slot(graph.camera);
    auto bind = [&](EntityId target, EntityId object) {
        const auto i = slot(target);
        const auto j = slot(object);
        rows[i].object = j;
    };
    if (reference && reference->isValid()) {
        const auto object = findByGuid(*reference);
        if (!isAlive(object)) return false;
        bind(owner, object);
    }
    // Include enabled Targets once in flat authoring order. Exclude
    // disabled bindings from evaluation while still checking them on edit.
    std::vector<u32> targets;
    for (const auto& [raw, value] : targetParams_) {
        const EntityId target{raw};
        if ((target == owner && reference) || !value.targetGuid.isValid() || !isAlive(target)) continue;
        if (evaluate) {
            const auto index = handles_.toDense(target);
            if ((flags_[index] & kEntityEnabled) != 0) targets.push_back(index);
        } else {
            const auto object = findByGuid(value.targetGuid);
            if (isAlive(object)) bind(target, object);
        }
    }
    if (evaluate) {
        std::sort(targets.begin(), targets.end(), [&](u32 a, u32 b) {
            return siblingOrders_[a] != siblingOrders_[b] ? siblingOrders_[a] < siblingOrders_[b] : a < b;
        });
        for (const u32 index : targets) {
            const auto target = entityIds_[index];
            const auto object = findByGuid(targetParams_.at(target.raw).targetGuid);
            if (isAlive(object)) bind(target, object);
        }
    }
    // Bind active locators first. Query order must not choose a different
    // winner when several Targets point at the same owner.
    graph.requestedRows.reserve(graph.requested.size());
    for (EntityId id : graph.requested) {
        if (!isAlive(id)) return false;
        graph.requestedRows.push_back(slot(id));
    }
    if (rows.empty()) return true;
    for (size_t i = 0; i < owners.size(); ++i) {
        const bool moved = owners[i] == owner || (adopted && adopted->contains(owners[i].raw));
        const auto next = moved ? parent : parentOf(owners[i]);
        if (next.isValid() && !(evaluate && kinds_[handles_.toDense(next)] == EntityKind::Cloner)) {
            const auto index = slot(next);
            rows[i].parent = index;
        }
    }
    return true;
}

bool SceneStore::validTargetGraph(EntityId owner, EntityId parent, std::optional<Guid128> reference) const {
    TargetGraph graph;
    if (!readTargetGraph(graph, false, owner, parent, reference)) return false;
    return graph.rows.empty() || editor::validTargetLinks(graph.rows);
}

bool SceneStore::isTargetLinkValid(EntityId target, EntityId object) const {
    if (!isAlive(target)) return false;
    if (!object.isValid()) return true;
    return isAlive(object) && validTargetGraph(target, parentOf(target), guids_[handles_.toDense(object)]);
}

bool SceneStore::wouldReparentCreateTargetCycle(EntityId id, EntityId newParent) const {
    return !targetParams_.empty() && !validTargetGraph(id, newParent, std::nullopt);
}

bool SceneStore::validReplicaGraph(std::span<const EntityId> roots, EntityId parent,
                                   std::optional<EntityId> replacement, const EntityCreateDesc* pending) const {
    using R = editor::ReplicaRow;
    if ((parent.isValid() && !isAlive(parent)) || (replacement && replacement->isValid() && !isAlive(*replacement)))
        return false;
    if (replacement && (roots.size() > 1 || pending)) return false;
    const bool creating = pending || (roots.empty() && replacement);
    const bool cloner = pending && pending->kind == EntityKind::Cloner;
    const auto target = cloner ? pending->clonerParams.targetGuid : Guid128{};
    if (target.isValid() && !isAlive(findByGuid(target))) return false;
    if (!target.isValid() && (!replacement || !replacement->isValid()) &&
        (instanceParams_.empty() && clonerParams_.empty())) return true;
    if (creating && roots.empty() && (!parent.isValid() || (!target.isValid() && !replacement))) return true;

    // Materialize only the proposed destination path, adopted branches and
    // reachable references. Existing sibling slots are read without copying.
    std::vector<R> rows;
    std::vector<u32> slots;
    std::unordered_map<u32, u32> index;
    const auto add = [&](u32 s) {
        const auto [entry, fresh] = index.try_emplace(s, static_cast<u32>(slots.size()));
        if (fresh) {
            slots.push_back(s);
            rows.emplace_back();
        }
        return entry->second;
    };
    const auto destination = parent.isValid() ? handles_.toDense(parent) : kInvalidU32;
    for (auto s = destination; s != kInvalidU32; s = parentSlots_[s]) {
        if (index.contains(s)) return false;
        add(s);
    }
    const auto ancestors = slots.size();
    const auto placement = creating ? add(kInvalidU32) : R::none;
    for (auto id : roots) {
        if (!isAlive(id)) return false;
        add(handles_.toDense(id));
    }
    const u32 changed = !replacement ? R::none : creating ? placement : index.at(handles_.toDense(roots.front()));
    for (u32 i = 0; i < slots.size(); ++i) {
        const auto s = slots[i];
        EntityId source = EntityId::invalid();
        if (i == changed) {
            source = *replacement;
            rows[i].flags = R::Bound;
        } else if (s == kInvalidU32) {
            if (target.isValid()) source = findByGuid(target);
            if (cloner && pending->clonerParams.mode == ClonerMode::Surface)
                rows[i].flags = R::Bound | R::Independent;
        } else if (const auto* ip = instanceParams(entityIds_[s])) {
            if (ip->sourceGuid.isValid()) source = findByGuid(ip->sourceGuid);
            rows[i].flags = R::Independent;
        } else if (const auto* cp = clonerParams(entityIds_[s])) {
            if (cp->targetGuid.isValid()) source = findByGuid(cp->targetGuid);
            if (cp->mode == ClonerMode::Surface) rows[i].flags = R::Independent;
        }
        if (isAlive(source)) {
            const auto j = add(handles_.toDense(source));
            rows[i].source = j;
        }
        if (s != kInvalidU32 && i >= ancestors)
            for (auto child : childSlotsOf(s)) add(child);
    }
    for (u32 i = 0; i < slots.size(); ++i) {
        if (slots[i] == kInvalidU32) continue;
        const auto p = parentSlots_[slots[i]];
        if (p != kInvalidU32)
            if (auto it = index.find(p); it != index.end()) rows[i].parent = it->second;
    }
    const auto into = destination == kInvalidU32 ? R::none : index.at(destination);
    if (creating) rows[placement].parent = into;
    for (auto id : roots) {
        const auto s = handles_.toDense(id);
        auto& row = rows[index.at(s)];
        row.parent = creating ? placement : into;
        if (creating || parentSlots_[s] != destination) row.flags |= R::Moved;
    }
    return editor::validReplicaLinks(rows);
}

bool SceneStore::isInstanceLinkValid(EntityId owner, EntityId source, std::optional<EntityId> proposedParent) const {
    if (!source.isValid()) return true;
    if (owner.isValid() && !isAlive(owner)) return false;
    const auto parent = proposedParent.value_or(owner.isValid() ? parentOf(owner) : EntityId::invalid());
    return validReplicaGraph({&owner, owner.isValid() ? 1u : 0u}, parent, source);
}

bool SceneStore::wouldReparentCreateInstanceCycle(EntityId id, EntityId newParent) const {
    return isAlive(id) && newParent.isValid() && !validReplicaGraph({&id, 1}, newParent);
}

bool SceneStore::freezeTargetsForRemovedEntities(std::span<const EntityId> removedIds,
                                                 TransformDeltaEntry& outDelta) const {
    if (removedIds.empty() || targetParams_.empty()) return true;
    const u32 n = count();
    std::vector<u8> removed(n, 0u);
    for (EntityId id : removedIds) {
        const u32 s = handles_.toDense(id);
        if (s < n) removed[s] = 1u;
    }
    return freezeDeletedTargets(removedIds, removed, outDelta);
}

void SceneStore::writeRowKeys(std::span<const HistoryRowsOp::Key> keys, bool wasCustom, bool inverse) {
    for (const auto& key : keys) {
        const auto slot = handles_.toDense(findByGuid(key.guid));
        if (slot == kInvalidU32) continue;
        siblingOrders_[slot] = inverse ? key.before : key.after;
        noteSiblingOrder(siblingOrders_[slot]);
    }
    hasCustomSiblingOrder_ = !inverse || wasCustom;
    if (keys.empty()) return;
    ++structureRevision_; ++cadStructureRevision_;
    if (hasCadGenerators()) ++cadGeneratorRevision_;
    if (!targetParams_.empty()) {
        allTransformsDirty_ = true;
        ++transformRevision_;
    }
    fullGpuUploadPending_ = true;
}

static bool earlierGuid(Guid128 a, Guid128 b) {
    return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo;
}

// Group edits and Browser drops have order dependencies even when no parent changed.
// Resolve all GUIDs against the current flat order. Previously assigned
// keys are hints for preserving exact gaps across an ordinary exchange.
bool SceneStore::exchangeRows(HistoryRowsOp& saved, bool inverse, bool unchanged) {
    const auto earlier = [&](u32 a, u32 b) {
        return siblingOrders_[a] != siblingOrders_[b] ? siblingOrders_[a] < siblingOrders_[b] : a < b;
    };
    std::vector<u32> slots;
    if (unchanged) {
        // Include both sides of every run and all shifted keys. No other
        // row can split a run while the flat order revision is unchanged.
        slots.reserve(saved.placements.size() * 3 + saved.keys.size());
        const auto append = [&](Guid128 id) {
            if (id.isValid()) slots.push_back(handles_.toDense(findByGuid(id)));
        };
        for (const auto& p : saved.placements) {
            append(p.owner);
            append(p.neighbor);
            append(p.opposite);
        }
        for (const auto& k : saved.keys) append(k.guid);
        if (std::find(slots.begin(), slots.end(), kInvalidU32) != slots.end()) return false;
        std::sort(slots.begin(), slots.end(), earlier);
        slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    } else slots = authoredSlots();
    const auto size = static_cast<u32>(slots.size());
    const auto position = [&](Guid128 id) {
        const u32 s = handles_.toDense(findByGuid(id));
        if (s == kInvalidU32) return kInvalidU32;
        const auto it = std::lower_bound(slots.begin(), slots.end(), s, earlier);
        return it != slots.end() && *it == s ? static_cast<u32>(it - slots.begin()) : kInvalidU32;
    };
    std::vector<editor::RowWrite> writes;
    writes.reserve(saved.placements.size());
    const auto groups = saved.insert ? std::span<const Guid128>(&saved.placements.front().owner, 1) :
        std::span<const Guid128>(saved.retired);
    const auto affectedGroup = [&](Guid128 id) {
        return std::binary_search(groups.begin(), groups.end(), id, earlierGuid);
    };
    const bool erase = saved.insert == inverse;
    for (const auto& p : saved.placements) {
        if (erase && affectedGroup(p.owner)) continue;
        const auto owner = position(p.owner);
        u32 next = p.neighbor.isValid() ? position(p.neighbor) : editor::noParent;
        if (p.neighbor.isValid() && next == kInvalidU32) return false;
        if (saved.insert && !p.neighbor.isValid() && size > 1) next = owner == 0 ? 1u : 0u;
        writes.push_back({owner, next, 0});
    }
    // Lifetime records remove these slots later. Put them in a trailing
    // run so the inverse skips them when finding each surviving neighbor.
    if (erase) for (const auto id : groups) writes.push_back({position(id), editor::noParent, 0});
    if (writes.size() != saved.placements.size() || groups.size() > size) return false;
    std::vector<editor::RowPlacement> prior(writes.size());
    if (!editor::writeRowOrder(writes, prior, size)) return false;

    std::unordered_map<u32, i32> hints;
    hints.reserve(saved.keys.size());
    for (const auto& key : saved.keys) {
        const auto slot = handles_.toDense(findByGuid(key.guid));
        if (slot != kInvalidU32) hints.emplace(slot, inverse ? key.before : key.after);
    }
    HistoryRowsOp resolved{};
    resolved.wasCustom = saved.wasCustom;
    int64_t last = kInvalidSiblingOrder;
    size_t removed = 0, placed = 0;
    u32 read = 0;
    const auto survivors = size - (erase ? static_cast<u32>(groups.size()) : 0u);
    for (u32 i = 0; i < survivors; ++i) {
        while (removed < prior.size() && prior[removed].row == read) {
            ++removed;
            ++read;
        }
        const u32 source = placed < writes.size() && writes[placed].destination == i ?
            writes[placed++].source : read++;
        const u32 slot = slots[source];
        const auto hint = hints.find(slot);
        const i32 old = siblingOrders_[slot];
        const int64_t preferred = hint == hints.end() ? old : hint->second;
        const int64_t upper = INT32_MAX - 16LL - (survivors - i - 1);
        last = std::clamp(preferred, last + 1, upper);
        if (last != preferred) resolved.wasCustom = true;
        if (old != last) {
            const auto key = static_cast<i32>(last);
            resolved.keys.push_back({guids_[slot], inverse ? key : old, inverse ? old : key});
        }
    }
    if (!exchangeSelection(saved.selection)) return false;
    if (saved.expandedOwner.isValid()) {
        const auto target = findByGuid(saved.expandedOwner);
        const bool current = isFolded(target);
        setFolded(target, saved.folded);
        saved.folded = current;
    }
    // A new group always returns to the same anchor. For promotion the
    // two sets of neighbors form the next sparse projection together,
    // regardless of how the owners changed their relative order.
    if (!saved.insert) for (size_t i = 0; i < prior.size(); ++i) {
        const auto p = prior[i];
        const auto opposite = unchanged ? saved.placements[i].neighbor : Guid128{};
        const auto owner = guids_[slots[p.row]];
        const auto neighbor = p.neighbor == editor::noParent || (inverse && affectedGroup(owner)) ?
            Guid128{} : guids_[slots[p.neighbor]];
        saved.placements[i] = {owner, neighbor, opposite};
    }
    if (last >= nextSiblingOrder_) nextSiblingOrder_ = static_cast<i32>(last + 16);
    writeRowKeys(resolved, inverse);
    return true;
}

struct SceneStore::CopyPlacement {
    struct Member {
        u32 slot = kInvalidU32;
        u32 root = kInvalidU32;
        i32 order = kInvalidSiblingOrder;
        u8  destFlags = 0u;
        bool overrideLocal = false;
        SceneFrame destLocal{};
    };
    std::vector<Member> members; // parent-first, with independent authored keys
    u32 roots = 0;
    bool isDrop = false;
    Guid128 parent{};
    HistorySelectionOp selection;
};

// An aimed owner or a horizon-corrected Camera supplies a resolved world
// frame. All other rows stay local so the planner can cancel common paths.
// A dirty edit evaluates only the requested drivers, without sampling keys.
struct SceneStore::HierarchyFrames {
    const SceneStore& scene;
    std::unordered_map<u32, u32> aimed;
    std::vector<EntityId> pending;
    std::vector<TimedTransform> samples;

    explicit HierarchyFrames(const SceneStore& source) : scene(source) {
        for (const auto& [raw, params] : scene.targetParams_) {
            const auto target = scene.handles_.toDense(EntityId{raw});
            if (target == kInvalidU32 || !(scene.flags_[target] & kEntityEnabled) || !params.targetGuid.isValid()) continue;
            const auto owner = scene.handles_.toDense(scene.findByGuid(params.targetGuid));
            if (owner != kInvalidU32) aimed.try_emplace(owner, kInvalidU32);
        }
    }

    editor::HierarchyBasis basis(u32 slot) {
        using Basis = editor::HierarchyBasis;
        const auto kind = scene.kinds_[slot];
        const bool cloner = kind == EntityKind::Cloner;
        if (kind != EntityKind::Camera && !aimed.contains(slot)) return cloner ? Basis::Cloner : Basis::Local;
        if (scene.hasDirtyTransforms()) {
            auto& index = aimed.try_emplace(slot, kInvalidU32).first->second;
            if (index == kInvalidU32) {
                index = static_cast<u32>(pending.size());
                pending.push_back(scene.entityIds_[slot]);
            }
        }
        return cloner ? Basis::WorldCloner : Basis::World;
    }

    bool resolve() {
        if (pending.size() != samples.size()) samples = scene.queryWorldTransforms(pending, std::nullopt);
        return samples.size() == pending.size();
    }

    const SceneFrame& world(u32 slot) const {
        return samples.empty() ? scene.worldTransforms_[slot] : samples[aimed.at(slot)].world;
    }

    bool read(std::span<const u32> slots, const editor::HierarchyWrite& first,
              std::span<editor::HierarchyPose> poses) {
        for (u32 i = 0; i < slots.size(); ++i) poses[i].basis = basis(slots[i]);
        if (!resolve()) return false;
        for (u32 i = 0; i < slots.size(); ++i) {
            const u32 s = slots[i];
            poses[i].local = (poses[i].basis >= editor::HierarchyBasis::World ? world(s) : scene.localTransforms_[s]).packedMm();
        }
        if (first.node == editor::newGroup && first.anchor != editor::noParent)
            poses.back().local = scene.localTransforms_[slots[first.anchor]].packedMm();
        return true;
    }

    bool parent(u32 slot, u32 newParentSlot, SceneFrame& afterLocal);
};

bool SceneStore::reparentOrReorderRootsWithUndo(std::span<const EntityId> roots, EntityId target,
                                                int zone, bool copyMode) {
    using editor::RowRole;
    if (roots.empty() || (zone != 2 && !isAlive(target))) return false;
    for (EntityId id : roots) {
        if (!isAlive(id)) return false;
    }
    HierarchyFrames frames(*this);
    const auto slots = authoredSlots();
    if (copyMode) {
        std::vector<editor::copy::SceneNode> nodes;
        std::vector<editor::copy::ObjectRef> refs;
        fillCopySceneInput(nodes, refs);
        for (u32 s = 0; s < count(); ++s) {
            if (frames.basis(s) >= editor::HierarchyBasis::World) nodes[s].resolvedWorld = 1u;
        }
        if (!frames.resolve()) return false;
        for (u32 s = 0; s < count(); ++s) {
            if (nodes[s].resolvedWorld) nodes[s].local = frames.world(s).packedMm();
        }
        std::vector<u32> requestedSlots;
        requestedSlots.reserve(roots.size());
        for (EntityId id : roots) requestedSlots.push_back(handles_.toDense(id));
        const u32 targetSlot = (zone == 2) ? kInvalidU32 : handles_.toDense(target);
        editor::copy::CopyPlan plan{};
        if (editor::copy::planCopyDrop(nodes, refs, requestedSlots, targetSlot, zone, {}, plan) !=
            editor::copy::Status::Ok) {
            return false;
        }
        const u32 added = static_cast<u32>(plan.members.size());
        CopyPlacement copy;
        copy.isDrop = true;
        copy.roots = static_cast<u32>(plan.selectedMemberIdx.size());
        copy.members.resize(added);
        copy.selection.before = captureSelection();
        copy.selection.wasCustom = hasCustomSiblingOrder_;
        for (u32 mi = 0; mi < added; ++mi) {
            const auto& pm = plan.members[mi];
            auto& member = copy.members[mi];
            member.slot = pm.sourceSlot;
            member.root = pm.rootOrdinal;
            member.destFlags = pm.destFlags;
            member.overrideLocal = pm.overrideLocal;
            if (pm.overrideLocal) {
                member.destLocal = localTransforms_[pm.sourceSlot].updatedMm(pm.destLocal);
            }
            if (pm.rootOrdinal == 0u) copy.parent = pm.destParent;
        }

        // Give snapshots their final keys even if a child precedes its parent
        // on disk. Only the shifted originals need separate history writes.
        const u32 total = count() + added;
        int64_t last = kInvalidSiblingOrder;
        for (u32 i = 0, src = 0, branch = 0; i < total; ++i) {
            const bool insert = i >= plan.cut && i < plan.cut + added;
            const u32 memberIdx = insert ? plan.authoredMembers[branch++] : 0u;
            const u32 s = insert ? plan.members[memberIdx].sourceSlot : slots[src++];
            const auto old = siblingOrders_[s];
            const int64_t preferred = !insert ? old : i ? last + 1 :
                static_cast<int64_t>(firstSiblingOrder_) - added;
            const int64_t upper = INT32_MAX - 16LL - (total - i - 1);
            last = std::clamp(preferred, last + 1, upper);
            if (insert) copy.members[memberIdx].order = static_cast<i32>(last);
            else if (old != last) copy.selection.keys.push_back({guids_[s], old, static_cast<i32>(last)});
        }
        if (duplicatePlanned(copy, true, nullptr, nullptr).empty()) return false;
        if (last >= nextSiblingOrder_) nextSiblingOrder_ = static_cast<i32>(last + 16);
        return true;
    }

    std::vector<u32> index(count());
    for (u32 i = 0; i < count(); ++i) index[slots[i]] = i;
    std::vector<editor::MoveRow> rows;
    rows.reserve(count());
    for (u32 s : slots) {
        const u32 parent = parentSlots_[s];
        rows.push_back({parent == kInvalidU32 ? editor::noParent : index[parent], RowRole::Still});
    }
    for (EntityId id : roots) {
        rows[index[handles_.toDense(id)]].role = RowRole::Requested;
    }
    const auto at = zone == 2 ? editor::noParent : index[handles_.toDense(target)];
    const auto entity = [&](u32 i) {
        return i == editor::noParent ? EntityId::invalid() : entityIds_[slots[i]];
    };
    const auto guid = [&](EntityId id) {
        return id.isValid() ? guids_[handles_.toDense(id)] : Guid128{};
    };

    // The viewport's cached roots are in dense storage order. Selection
    // order survives a slot swap and is independent of the clicked row.
    for (const auto id : selectionOrder()) {
        auto& row = rows[index[handles_.toDense(id)]];
        if (row.role != RowRole::Requested) continue;
        row.role = RowRole::Primary;
        break;
    }
    if (!editor::moveRows(rows, at, zone)) return false;
    EntityId focus = EntityId::invalid(), destination = EntityId::invalid();
    std::vector<EntityId> adopted;
    for (u32 i = 0; i < count(); ++i) {
        if (rows[i].role == RowRole::Primary) focus = entity(i);
        if (!rows[i].root()) continue;
        const auto id = entity(i), parent = entity(rows[i].parent);
        if (wouldReparentCreateTargetCycle(id, parent)) return false;
        if (parent != parentOf(id)) {
            destination = parent;
            adopted.push_back(id);
        }
    }
    if (destination.isValid() && !validReplicaGraph(adopted, destination)) return false;

    // Preserve unrelated keys. If a gap is full, shift successors only
    // until the next free key. Record changes by stable identity for replay.
    HistoryRowsOp state{};
    state.wasCustom = hasCustomSiblingOrder_;
    // Capture the original neighbor for every displaced row, including
    // descendants. Only stable identities survive this call.
    std::vector<editor::RowWrite> moved;
    for (u32 i = 0; i < rows.size(); ++i)
        if (rows[i].role != RowRole::Still) moved.push_back({i, editor::noParent, 0});
    std::vector<editor::RowPlacement> prior(moved.size());
    if (!editor::writeRowOrder(moved, prior, count())) return false;
    state.placements.reserve(prior.size());
    // The forward splice places every moving row in a single run.
    const auto tail = std::find_if(rows.rbegin(), rows.rend(), [&](const auto& row) {
        return rows[row.source].role != RowRole::Still;
    });
    const auto following = tail == rows.rbegin() ? Guid128{} : guid(entity((tail - 1)->source));
    for (const auto& p : prior)
        state.placements.push_back({guid(entity(p.row)), guid(entity(p.neighbor)), following});
    int64_t last = kInvalidSiblingOrder;
    for (u32 i = 0; i < count(); ++i) {
        const u32 source = rows[i].source;
        const u32 s = slots[source];
        const auto old = siblingOrders_[s];
        const int64_t upper = INT32_MAX - 16LL - (count() - i - 1);
        const int64_t preferred = rows[source].role == RowRole::Still ? old :
            (i ? last + 1 : static_cast<int64_t>(firstSiblingOrder_) - static_cast<int64_t>(count()));
        last = std::clamp(preferred, last + 1, upper);
        if (old != last) state.keys.push_back({guids_[s], old, static_cast<i32>(last)});
    }
    state.selection = captureSelection();
    HistoryEntry hist{};
    hist.label = (zone == 0 || zone == 2) ? "Reparent" : "Reorder";
    hist.ops.reserve(roots.size() + 1);
    for (u32 i = 0; i < count(); ++i) {
        if (!rows[i].root()) continue;
        const auto id = entity(i), before = parentOf(id), after = entity(rows[i].parent);
        if (before == after) continue;
        const auto slot = slots[i];
        SceneFrame local{};
        if (!frames.parent(slot, after.isValid() ? handles_.toDense(after) : kInvalidU32, local)) return false;
        hist.ops.push_back(HistoryReparentOp{guid(id), guid(before), guid(after), localTransforms_[slot], local});
    }
    // A failed inverse or an overflowing local on any root rejects the entire
    // drop, including row keys. Every entry above still refers to the same scene.
    for (const auto& op : hist.ops) {
        const auto& edit = std::get<HistoryReparentOp>(op).edit;
        if (!installParentFrame(handles_.toDense(findByGuid(edit.owner)), edit, false)) return false;
    }
    if (last >= nextSiblingOrder_) nextSiblingOrder_ = static_cast<i32>(last + 16);
    writeRowKeys(state, false);
    if (zone != 2 && setFolded(target, false)) {
        state.expandedOwner = guid(target);
        state.folded = true;
    }
    state.placementRevision = structureRevision_;
    state.stepCount = hist.ops.size() + 1;
    if (primarySelected_ != focus && (flags_[handles_.toDense(focus)] & kEntitySelected)) {
        primarySelected_ = focus;
        ++selectionRevision_;
    }
    hist.ops.push_back(std::move(state));
    commitHistory(std::move(hist));
    return true;
}

bool SceneStore::isAncestorOf(EntityId candidateAncestor, EntityId node) const {
    if (!candidateAncestor.isValid() || !node.isValid()) return false;
    if (!isAlive(candidateAncestor) || !isAlive(node)) return false;
    if (candidateAncestor == node) return true;
    const u32 ancSlot = handles_.toDense(candidateAncestor);
    u32 cur = parentSlots_[handles_.toDense(node)];
    u32 guard = 0;
    while (cur != kInvalidU32 && cur < entityIds_.size() && guard++ < count()) {
        if (cur == ancSlot) return true;
        cur = parentSlots_[cur];
    }
    return false;
}

EntitySnapshot SceneStore::snapshotEntity(EntityId id) const {
    EntitySnapshot snap{};
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return snap;
    snap.guid        = guids_[slot];
    snap.parentGuid  = (parentSlots_[slot] != kInvalidU32 && parentSlots_[slot] < guids_.size())
                           ? guids_[parentSlots_[slot]]
                           : Guid128{};
    snap.name        = names_[slot];
    snap.kind        = kinds_[slot];
    snap.local       = localTransforms_[slot];
    snap.pivot       = localPivots_[slot];
    snap.meshIndex   = meshIndices_[slot];
    snap.materialId  = materialIds_[slot];
    snap.localSphere = localSpheres_[slot];
    snap.colorRgba8  = colorRgba8_[slot];
    snap.roughness8  = roughness8_[slot];
    snap.metallic8   = metallic8_[slot];
    snap.matType      = matTypes_[slot];
    snap.flags        = flags_[slot];
    snap.folded       = folded_[slot];
    snap.hasExplicitPivot = explicitPivots_[slot];
    snap.siblingOrder = siblingOrders_[slot];
    if (auto it = instanceParams_.find(id.raw); it != instanceParams_.end()) {
        snap.hasInstance = true; snap.instanceParams = it->second;
    }
    if (auto it = symmetryParams_.find(id.raw); it != symmetryParams_.end()) {
        snap.hasSymmetry = true; snap.symmetryParams = it->second;
    }
    if (auto it = clonerParams_.find(id.raw); it != clonerParams_.end()) {
        snap.hasCloner = true; snap.clonerParams = it->second;
    }
    if (auto it = lightParams_.find(id.raw); it != lightParams_.end()) {
        snap.hasLight = true; snap.lightParams = it->second;
    }
    if (auto it = splineData_.find(id.raw); it != splineData_.end()) {
        snap.hasSpline = true; snap.splineData = it->second;
    }
    if (auto it = extrudeParams_.find(id.raw); it != extrudeParams_.end()) {
        snap.hasExtrude = true; snap.extrudeParams = it->second;
    }
    if (auto it = latheParams_.find(id.raw); it != latheParams_.end()) {
        snap.hasLathe = true; snap.latheParams = it->second;
    }
    if (auto it = sweepParams_.find(id.raw); it != sweepParams_.end()) {
        snap.hasSweep = true; snap.sweepParams = it->second;
    }
    if (auto it = booleanParams_.find(id.raw); it != booleanParams_.end()) {
        snap.hasBoolean = true; snap.booleanParams = it->second;
    }
    if (auto it = cameraParams_.find(id.raw); it != cameraParams_.end()) {
        snap.hasCamera = true; snap.cameraParams = it->second;
    }
    if (auto it = splinePatchParams_.find(id.raw); it != splinePatchParams_.end()) {
        snap.hasSplinePatch = true; snap.splinePatchParams = it->second;
    }
    if (auto it = targetParams_.find(id.raw); it != targetParams_.end()) {
        snap.hasTarget = true; snap.targetParams = it->second;
    }
    if (auto it = uniteParams_.find(id.raw); it != uniteParams_.end()) {
        snap.hasUnite = true; snap.uniteParams = it->second;
    }
    if (auto it = paramSolidDescs_.find(id.raw); it != paramSolidDescs_.end()) {
        snap.hasParamSolid = true; snap.paramSolidDesc = it->second;
    }
    if (auto it = paramSplineDescs_.find(id.raw); it != paramSplineDescs_.end()) {
        snap.hasParamSpline = true; snap.paramSplineDesc = it->second;
    }
    if (auto it = plantParams_.find(id.raw); it != plantParams_.end()) {
        snap.hasPlant = true; snap.plantParams = it->second;
    }
    if (auto it = plantMatBindings_.find(id.raw); it != plantMatBindings_.end()) {
        snap.hasPlantMatBinding = true; snap.plantMatBinding = it->second;
    }
    if (auto it = stockAssetParams_.find(id.raw); it != stockAssetParams_.end()) {
        snap.hasStockAsset = true; snap.stockAssetParams = it->second;
    }
    if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) {
        snap.materialTags = it->second;
    }
    if (auto it = namedSurfaces_.find(id.raw); it != namedSurfaces_.end()) {
        snap.namedSurfaces = it->second;
    }
    if (auto it = morphTags_.find(id.raw); it != morphTags_.end()) {
        snap.hasMorphTag = true; snap.morphTag = it->second;
    }
    if (auto it = physicsTags_.find(id.raw); it != physicsTags_.end()) {
        snap.hasPhysicsTag = true; snap.physicsTag = it->second;
    }
    if (auto it = curvatureTags_.find(id.raw); it != curvatureTags_.end()) {
        snap.curvatureTags = it->second;
    }
    if (auto it = quadPatchTags_.find(id.raw); it != quadPatchTags_.end()) {
        snap.hasQuadPatchTag = true; snap.quadPatchTag = it->second;
    }
    if (const auto* env = authorData_.find(snap.guid)) {
        snap.hasAuthorData = true; snap.authorEnvelope = *env;
    }
    snap.fields = fields_.list(snap.guid);
    if (auto it = opaqueObjectParams_.find(id.raw); it != opaqueObjectParams_.end()) {
        snap.opaqueObjectParams = it->second;
    }
    return snap;
}

static u8 ownerFlags(u8 flags, const editor::OwnerPayload& payload) {
    return static_cast<u8>((flags & ~(kEntityVisible | kEntityEnabled)) |
                           (payload.visible ? kEntityVisible : 0) | (payload.enabled ? kEntityEnabled : 0));
}

static void installOwnerPayload(EntityCreateDesc& row, const editor::OwnerPayload& payload) {
    row.name = payload.name;
    row.local = payload.local;
    row.pivot = payload.pivot;
    row.hasExplicitPivot = payload.hasPivot;
    row.flags = ownerFlags(row.flags, payload);
}

bool SceneStore::saveGroupPayload(EntitySnapshot& snap, u32 slot, bool transfer) {
    const u8 flags = flags_[slot];
    editor::OwnerPayload saved;
    if (!editor::writeOwnerPayload(saved, {names_[slot], localTransforms_[slot], localPivots_[slot],
            (flags & kEntityVisible) != 0, (flags & kEntityEnabled) != 0, true,
            explicitPivots_[slot] || localPivots_[slot] != SceneFrame{}},
            editor::OwnerTransfer::Capture)) return false;
    if (transfer) {
        // The row is about to be destroyed. Give it the old allocation
        // even when the replacement name fits in the inline buffer.
        snap.name.swap(names_[slot]);
    }
    snap.local = saved.local;
    snap.pivot = saved.pivot;
    snap.hasExplicitPivot = saved.hasPivot;
    snap.flags = ownerFlags(snap.flags, saved);
    snap.folded = folded_[slot];
    snap.groupPayload = true;
    return true;
}

EntityId SceneStore::restoreEntitySnapshot(const EntitySnapshot& snap) {
    EntityCreateDesc d{};
    d.guid        = snap.guid;
    d.kind        = snap.kind;
    d.parent      = snap.parentGuid.isValid() ? findByGuid(snap.parentGuid) : EntityId::invalid();
    d.flags       = static_cast<u8>(snap.flags & ~kEntityHovered);
    d.folded      = snap.folded;
    d.hasExplicitPivot = snap.hasExplicitPivot;
    if (snap.groupPayload) {
        editor::OwnerPayload payload;
        if (snap.kind != EntityKind::Group || !editor::writeOwnerPayload(payload,
            {snap.name, snap.local, snap.pivot, (snap.flags & kEntityVisible) != 0,
             (snap.flags & kEntityEnabled) != 0, true, snap.hasExplicitPivot}, editor::OwnerTransfer::Restore)) return EntityId::invalid();
        installOwnerPayload(d, payload);
    } else {
        d.name = snap.name;
        d.local = snap.local;
        d.pivot = snap.pivot;
    }
    d.meshIndex   = snap.meshIndex;
    d.materialId  = snap.materialId;
    d.localSphere = snap.localSphere;
    d.colorRgba8  = snap.colorRgba8;
    d.roughness8  = snap.roughness8;
    d.metallic8   = snap.metallic8;
    d.matType      = snap.matType;
    d.siblingOrder = snap.siblingOrder;
    if (snap.hasInstance)    d.instanceParams    = snap.instanceParams;
    if (snap.hasSymmetry)    d.symmetryParams    = snap.symmetryParams;
    if (snap.hasCloner)      d.clonerParams      = snap.clonerParams;
    if (snap.hasLight)       d.lightParams       = snap.lightParams;
    if (snap.hasCamera)      d.cameraParams      = snap.cameraParams;
    if (snap.hasSpline)      d.splineData        = snap.splineData;
    if (snap.hasSplinePatch) d.splinePatchParams = snap.splinePatchParams;
    if (snap.hasTarget)      d.targetParams      = snap.targetParams;
    if (snap.hasExtrude)     d.extrudeParams     = snap.extrudeParams;
    if (snap.hasLathe)       d.latheParams       = snap.latheParams;
    if (snap.hasSweep)       d.sweepParams       = snap.sweepParams;
    if (snap.hasBoolean)     d.booleanParams     = snap.booleanParams;
    if (snap.hasUnite)       d.uniteParams       = snap.uniteParams;
    if (snap.hasParamSolid)  d.paramSolidDesc    = snap.paramSolidDesc;
    if (snap.hasParamSpline) d.paramSplineDesc   = snap.paramSplineDesc;
    if (snap.hasPlant)       d.plantParams       = snap.plantParams;
    if (snap.hasStockAsset)  d.stockAssetParams  = snap.stockAssetParams;
    const EntityId restored = createEntity(d);
    if (restored.isValid()) {
        if (snap.hasPlantMatBinding)    plantMatBindings_[restored.raw] = snap.plantMatBinding;
        if (!snap.materialTags.empty()) materialTags_[restored.raw] = snap.materialTags;
        if (!snap.namedSurfaces.empty()) namedSurfaces_[restored.raw] = snap.namedSurfaces;
        if (snap.hasMorphTag)           morphTags_[restored.raw] = snap.morphTag;
        if (snap.hasPhysicsTag)         physicsTags_[restored.raw] = snap.physicsTag;
        if (!snap.curvatureTags.empty()) curvatureTags_[restored.raw] = snap.curvatureTags;
        if (snap.hasQuadPatchTag)       quadPatchTags_[restored.raw] = snap.quadPatchTag;
        if (snap.hasAuthorData || authorData_.hasReservations(snap.guid))
            authorData_.restoreEnvelope(snap.guid, snap.authorEnvelope);
        if (!snap.fields.empty())       fields_.restoreOwnerFields(snap.guid, snap.fields);
        if (!snap.opaqueObjectParams.empty()) {
            opaqueObjectParams_[restored.raw] = snap.opaqueObjectParams;
        }
    }
    return restored;
}

void SceneStore::restoreCompactMeshBatch(std::span<const CompactMeshDeleteRecord> records) {
    if (records.empty()) return;
    const size_t addCount = records.size();
    const size_t newCap   = entityIds_.size() + addCount;
    entityIds_.reserve(newCap);
    guids_.reserve(newCap);
    kinds_.reserve(newCap);
    parentSlots_.reserve(newCap);
    depths_.reserve(newCap);
    localTransforms_.reserve(newCap);
    localPivots_.reserve(newCap);
    worldTransforms_.reserve(newCap);
    localSpheres_.reserve(newCap);
    meshIndices_.reserve(newCap);
    materialIds_.reserve(newCap);
    colorRgba8_.reserve(newCap);
    roughness8_.reserve(newCap);
    metallic8_.reserve(newCap);
    matTypes_.reserve(newCap);
    flags_.reserve(newCap);
    folded_.reserve(newCap);
    explicitPivots_.reserve(newCap);
    dirtyTransform_.reserve(newCap);
    dirtyGpu_.reserve(newCap);
    names_.reserve(newCap);
    siblingOrders_.reserve(newCap);
    guidMap_.reserve(guidMap_.size() + addCount);

    bool restoredAny = false;
    for (const auto& rec : records) {
        if (rec.guid.isValid() && guidMap_.contains(rec.guid)) continue;
        const u32 slot = static_cast<u32>(entityIds_.size());
        const EntityId id = handles_.allocate(slot);
        const Guid128 guid = rec.guid.isValid() ? rec.guid : allocateFreshGuid();
        if (authorData_.hasReservations(guid)) authorData_.restoreEnvelope(guid, {});

        entityIds_.push_back(id);
        guids_.push_back(guid);
        kinds_.push_back(EntityKind::Mesh);
        parentSlots_.push_back(kInvalidU32);
        depths_.push_back(0u);
        localTransforms_.push_back(rec.local);
        localPivots_.emplace_back();
        worldTransforms_.push_back(rec.local);
        localSpheres_.push_back(rec.localSphere);
        meshIndices_.push_back(rec.meshIndex);
        adjustLiveMeshRef(rec.meshIndex, +1);
        if (canonicalMeshesMut_ && rec.meshIndex < canonicalMeshesMut_->size() &&
            (*canonicalMeshesMut_)[rec.meshIndex].hasLocalOrigin()) {
            entityMeshLocalOrigin_[id.raw] = (*canonicalMeshesMut_)[rec.meshIndex].localOrigin;
        }
        materialIds_.push_back(rec.materialId);
        colorRgba8_.push_back(rec.colorRgba8);
        roughness8_.push_back(rec.roughness8);
        metallic8_.push_back(rec.metallic8);
        matTypes_.push_back(rec.matType);
        flags_.push_back(static_cast<u8>(rec.flags & ~(kEntitySelected | kEntityHovered)));
        folded_.push_back(rec.folded);
        explicitPivots_.push_back(false);
        dirtyTransform_.push_back(1u);
        dirtyGpu_.push_back(1u);
        names_.emplace_back();
        i32 assignedOrder = rec.siblingOrder;
        if (assignedOrder == kInvalidSiblingOrder) {
            assignedOrder = nextSiblingOrder_;
            nextSiblingOrder_ += 16;
        } else if (assignedOrder >= nextSiblingOrder_) {
            nextSiblingOrder_ = assignedOrder + 16;
        }
        noteSiblingOrder(assignedOrder);
        siblingOrders_.push_back(assignedOrder);
        guidMap_.emplace(guid, id);
        restoredAny = true;
    }

    if (restoredAny) {
        depthOrderDirty_      = true;
        allTransformsDirty_   = true;
        fullGpuUploadPending_ = true;
        ++structureRevision_; ++cadStructureRevision_;
        ++transformRevision_;
    }
}

bool SceneStore::HierarchyFrames::parent(u32 slot, u32 newParentSlot, SceneFrame& afterLocal) {
    std::vector<editor::ParentFrame> path;
    const auto append = [&](u32 at, bool owner) {
        const auto start = path.size();
        while (at != kInvalidU32) {
            if (at >= scene.count() || path.size() - start >= scene.count()) return false;
            const bool cut = !owner && scene.kinds_[at] == EntityKind::Cloner;
            const bool absolute = cut || basis(at) >= editor::HierarchyBasis::World;
            path.push_back({at, absolute, cut ? SceneFrame{}.packedMm() : scene.localTransforms_[at].packedMm()});
            owner = false;
            at = scene.parentSlots_[at];
        }
        return true;
    };
    if (!append(slot, true)) return false;
    const auto split = path.size();
    if (!append(newParentSlot, false) || !resolve()) return false;
    for (auto& row : path)
        if (row.absolute && (row.slot == slot || scene.kinds_[row.slot] != EntityKind::Cloner))
            row.local = world(row.slot).packedMm();
    const std::span<const editor::ParentFrame> rows(path);
    editor::ParentChange change{};
    if (editor::changeParent(rows.first(split), rows.subspan(split), change) != editor::ParentResult::Changed)
        return false;
    afterLocal = scene.localTransforms_[slot].updatedMm(change.local);
    return true;
}

bool SceneStore::installParentFrame(u32 slot, const editor::ParentEdit& edit, bool inverse, bool deferWorld) {
    if (slot >= count() || guids_[slot] != edit.owner) return false;
    const auto old = parentSlots_[slot];
    editor::ParentState state{old == kInvalidU32 ? Guid128{} : guids_[old], {}};
    if (!editor::writeParent(state, edit, inverse)) return false;
    const u32 parent = state.parent.isValid() ? handles_.toDense(findByGuid(state.parent)) : kInvalidU32;
    if (state.parent.isValid() && parent == kInvalidU32) return false;
    publishParentFrame(slot, parent, state.local, deferWorld);
    return true;
}

void SceneStore::publishParentFrame(u32 slot, u32 parent, const SceneFrame& local, bool deferWorld,
                                    const SceneFrame* parentWorld) {
    parentSlots_[slot] = parent;
    localTransforms_[slot] = local;
    // Replay and promotion publish many links before evaluating the tree.
    if (!deferWorld)
        worldTransforms_[slot] = parent != kInvalidU32 && kinds_[parent] != EntityKind::Cloner
            ? SceneFrame::compose(parentWorld ? *parentWorld : liveWorldFrame(parent), local) : local;
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_; ++cadStructureRevision_;
    ++transformRevision_;
}

EntityId SceneStore::createGeneratorWithInputs(const EntityCreateDesc& desc, std::span<const EntityId> inputs,
                                               HistoryEntry& history) {
    const auto parent = desc.parent;
    if ((parent.isValid() && !isAlive(parent)) || !history.ops.empty()) return {};
    const auto destination = parent.isValid() ? handles_.toDense(parent) : kInvalidU32;
    std::unordered_set<u32> adopted;
    if (inputs.size() > 1) adopted.reserve(inputs.size());
    for (auto id : inputs)
        if (!isAlive(id) || (inputs.size() > 1 && !adopted.insert(id.raw).second)) return {};
    if (!validReplicaGraph(inputs, parent, {}, &desc)) return {};
    if (parent.isValid() && !inputs.empty() && !targetParams_.empty()) {
        // The pending owner is not a Target. Its only dependency is its parent.
        TargetGraph graph;
        if (!readTargetGraph(graph, false, inputs.front(), parent, {}, &adopted) ||
            (!graph.rows.empty() && !editor::validTargetLinks(graph.rows))) return {};
    }

    // Project each ancestor once. The common planner visits explicitly moved
    // descendants before it overwrites the local frame of their ancestors.
    history.ops.reserve(inputs.size() + 2);
    history.ops.emplace_back(HistoryEntityCreateOp{});
    if (!inputs.empty()) {
        using namespace editor;
        std::vector<HierarchyRow> rows;
        std::vector<u32> slots;
        std::vector<HierarchyWrite> writes;
        if (!projectHierarchy(HierarchyOp::Adopt, inputs, destination, rows, slots, writes)) return {};
        std::vector<HierarchyPose> poses(rows.size() + 1);
        if (desc.kind == EntityKind::Cloner) poses.back().basis = HierarchyBasis::Cloner;
        if (!HierarchyFrames(*this).read(slots, writes.front(), poses)) return {};
        if (!editor::placeHierarchy(rows, writes, poses)) return {};
        for (size_t i = 1; i < writes.size(); ++i) {
            const auto at = writes[i].node, slot = slots[at], prior = parentSlots_[slot];
            history.ops.emplace_back(HistoryReparentOp{guids_[slot], prior == kInvalidU32 ? Guid128{} : guids_[prior],
                {}, localTransforms_[slot], poses[at].marked == HierarchyPose::unchanged
                    ? localTransforms_[slot] : localTransforms_[slot].updatedMm(poses[at].local)});
        }
    }

    const auto owner = createEntity(desc, Insert::Front);
    const auto ownerSlot = handles_.toDense(owner);
    std::get<HistoryEntityCreateOp>(history.ops.front()).snap = snapshotEntity(owner);
    const auto world = liveWorldFrame(ownerSlot);
    for (size_t i = 1; i < history.ops.size(); ++i) {
        auto& edit = std::get<HistoryReparentOp>(history.ops[i]).edit;
        edit.after.parent = guids_[ownerSlot];
        publishParentFrame(handles_.toDense(findByGuid(edit.owner)), ownerSlot, edit.after.local, false, &world);
    }
    return owner;
}

bool SceneStore::updateTargetPlacement(EntityId id, EntityId parent, Guid128 reference, HistoryEntry& entry) {
    const auto* current = targetParams(id);
    if (!current || !isAlive(id)) return false;
    const auto before = *current;
    const bool moved = parent != parentOf(id);
    if (before.targetGuid == reference)
        return !moved || reparentEntity(id, parent, true, true, &entry);
    if (!validTargetGraph(id, parent, reference)) return false;

    // Publish only after both the proposed constraints and the affine have
    // passed validation. Replay detaches the old reference before moving
    // and restores the new one afterwards, in either direction.
    const auto owner = guids_[handles_.toDense(id)];
    const TargetParams after{reference}, empty{};
    const auto start = entry.ops.size();
    const auto edit = [&](TargetParams a, TargetParams b) {
        return HistoryEntityMetaOp::make<TargetParams>(owner, EntityMetaField::TargetParams, a, b);
    };
    if (moved && !applyParentChange(id, parent, true, true, &entry)) return false;
    if (moved && before.targetGuid.isValid())
        entry.ops.insert(entry.ops.begin() + start, edit(before, empty));
    if (!moved || reference.isValid())
        entry.ops.emplace_back(edit(moved ? empty : before, after));
    installTargetParams(id, after);
    return true;
}

bool SceneStore::reparentEntity(EntityId id, EntityId newParent, bool preserveWorldFrame, bool recordUndo,
                                HistoryEntry* transaction, std::optional<Guid128> pendingSource) {
    if (wouldReparentCreateTargetCycle(id, newParent)) return false;
    std::optional<EntityId> replacement;
    if (pendingSource) {
        if (!transaction || !recordUndo || (!instanceParams_.contains(id.raw) && !clonerParams_.contains(id.raw))) return false;
        replacement = pendingSource->isValid() ? findByGuid(*pendingSource) : EntityId::invalid();
        if (pendingSource->isValid() && !isAlive(*replacement)) return false;
    }
    return applyParentChange(id, newParent, preserveWorldFrame, recordUndo, transaction, replacement);
}

bool SceneStore::applyParentChange(EntityId id, EntityId newParent, bool preserveWorldFrame, bool recordUndo,
                                   HistoryEntry* transaction, std::optional<EntityId> replacement) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    if (newParent.isValid()) {
        if (!isAlive(newParent)) return false;
        if (!preserveWorldFrame && (id == newParent || isAncestorOf(id, newParent))) return false;
    }
    if ((newParent.isValid() || replacement) && !validReplicaGraph({&id, 1}, newParent, replacement)) return false;

    const u32 oldParentSlot = parentSlots_[slot];
    const u32 newParentSlot = newParent.isValid() ? handles_.toDense(newParent) : kInvalidU32;
    if (oldParentSlot == newParentSlot) return false;

    const Guid128 entityGuid    = guids_[slot];
    const Guid128 oldParentGuid = (oldParentSlot != kInvalidU32) ? guids_[oldParentSlot] : Guid128{};
    const Guid128 newParentGuid = (newParentSlot != kInvalidU32) ? guids_[newParentSlot] : Guid128{};
    const auto   beforeLocal   = localTransforms_[slot];

    auto afterLocal = beforeLocal;
    if (preserveWorldFrame && !HierarchyFrames(*this).parent(slot, newParentSlot, afterLocal)) return false;
    HistoryReparentOp op{entityGuid, oldParentGuid, newParentGuid, beforeLocal, afterLocal};
    if (transaction) op.selection = captureSelection();
    if (!installParentFrame(slot, op.edit, false)) return false;
    if (recordUndo) {
        if (transaction) transaction->ops.emplace_back(std::move(op));
        else {
            HistoryEntry h{};
            h.label = "Reparent";
            h.ops.emplace_back(std::move(op));
            commitHistory(std::move(h));
        }
    }
    return true;
}

EntityId SceneStore::createHierarchyOwner(EntityKind kind, EntityId parent, std::string_view name, Guid128 reference) {
    if (reference.isValid() && (kind != EntityKind::Target ||
        !validTargetGraph(EntityId::invalid(), parent, reference))) return EntityId::invalid();
    const auto context = parent.isValid() ? std::span<const EntityId>(&parent, 1) : std::span<const EntityId>{};
    return applyHierarchy(editor::HierarchyOp::Create, context, name, true, kind, reference) ? selectedEntity() : EntityId::invalid();
}

EntityId SceneStore::groupSelected(const std::string& name, bool recordUndo) {
    return group(selectionOrder(), name, recordUndo);
}

EntityId SceneStore::group(std::span<const EntityId> ids, const std::string& name, bool recordUndo) {
    return applyHierarchy(editor::HierarchyOp::Group, ids, name, recordUndo) ? selectedEntity() : EntityId::invalid();
}

u32 SceneStore::ungroup(std::span<const EntityId> ids, bool recordUndo) {
    return applyHierarchy(editor::HierarchyOp::Ungroup, ids, {}, recordUndo);
}

// Keep the next untouched row of each affected run without sorting the
// whole store. Project only the affected rows and their first successors.
// Multiple promoted children share the successor of their removed parent.
static bool capturePromotion(HistoryRowsOp& state, std::span<const editor::HierarchyWrite> writes,
                             std::span<const u32> slots, std::span<const i32> keys, std::span<const Guid128> ids) {
    const auto earlier = [&](u32 a, u32 b) { return keys[a] != keys[b] ? keys[a] < keys[b] : a < b; };
    std::vector<u32> affected;
    affected.reserve(writes.size());
    for (const auto& w : writes) {
        affected.push_back(slots[w.node]);
        if (w.removes()) state.retired.push_back(ids[slots[w.node]]);
    }
    std::sort(state.retired.begin(), state.retired.end(), earlierGuid);
    std::sort(affected.begin(), affected.end(), earlier);
    std::vector<u32> next(affected.size(), kInvalidU32);
    const i32 firstKey = keys[affected.front()], lastKey = keys[affected.back()];
    int64_t upper = static_cast<int64_t>(INT32_MAX) + 1;
    for (u32 i = 0; i < keys.size(); ++i) {
        // Scan in dense slot order. At equal keys the first candidate
        // wins, so later slots at or above its key cannot improve it.
        const i32 key = keys[i];
        if (key < firstKey || key >= upper) continue;
        if (key > lastKey) {
            upper = key;
            next.back() = i;
            continue;
        }
        const auto it = std::lower_bound(affected.begin(), affected.end(), i, earlier);
        if (it == affected.begin() || (it != affected.end() && *it == i)) continue;
        if (it == affected.end()) upper = key;
        auto& target = next[static_cast<size_t>(it - affected.begin() - 1)];
        if (target == kInvalidU32 || earlier(i, target)) target = i;
    }
    std::vector<u32> projection, source(affected.size());
    projection.reserve(affected.size() * 2);
    for (size_t i = 0; i < affected.size(); ++i) {
        source[i] = static_cast<u32>(projection.size());
        projection.push_back(affected[i]);
        if (next[i] != kInvalidU32) projection.push_back(next[i]);
    }
    std::vector<editor::RowWrite> moved;
    moved.reserve(affected.size());
    for (u32 pos : source) moved.push_back({pos, editor::noParent, 0});
    std::vector<editor::RowPlacement> inverse(moved.size());
    if (!editor::writeRowOrder(moved, inverse, static_cast<u32>(projection.size()))) return false;
    state.placements.reserve(affected.size());
    for (const auto& p : inverse)
        state.placements.push_back({ids[projection[p.row]], p.neighbor == editor::noParent ?
            Guid128{} : ids[projection[p.neighbor]], {}});
    const auto index = [&](u32 row) {
        return static_cast<size_t>(std::lower_bound(affected.begin(), affected.end(), slots[row], earlier) - affected.begin());
    };
    for (const auto& w : writes) if (!w.removes())
        state.placements[index(w.node)].opposite = state.placements[index(w.anchor)].neighbor;
    return true;
}

bool SceneStore::projectHierarchy(editor::HierarchyOp op, std::span<const EntityId> ids, u32 destination,
                                  std::vector<editor::HierarchyRow>& rows, std::vector<u32>& slots,
                                  std::vector<editor::HierarchyWrite>& writes) const {
    using namespace editor;
    std::unordered_map<u32, u32> index;
    auto append = [&](u32 slot) {
        if (!index.emplace(slot, static_cast<u32>(slots.size())).second) return false;
        slots.push_back(slot);
        rows.push_back({noParent, siblingOrders_[slot], HierarchyRole::Context});
        return true;
    };
    for (EntityId id : ids) {
        if (!isAlive(id)) return false;
        const u32 target = handles_.toDense(id);
        if (op == HierarchyOp::Create) {
            append(target);
            continue;
        }
        for (u32 s = target; s != kInvalidU32 && append(s); s = parentSlots_[s]) {}
        auto& role = rows[index.at(target)].role;
        if (role != HierarchyRole::Context) continue;
        role = op != HierarchyOp::Adopt && kinds_[target] == EntityKind::Group ? HierarchyRole::Group : HierarchyRole::Object;
        if (op == HierarchyOp::Ungroup) for (u32 child : childSlotsOf(target)) append(child);
    }
    if (destination != kInvalidU32) {
        for (u32 s = destination; s != kInvalidU32 && append(s); s = parentSlots_[s]) {}
        auto& role = rows[index.at(destination)].role;
        if (role != HierarchyRole::Context) return false;
        role = HierarchyRole::Destination;
    }
    if (op != HierarchyOp::Create) for (size_t i = 0; i < slots.size(); ++i) {
        const u32 p = parentSlots_[slots[i]];
        if (p != kInvalidU32) rows[i].parent = index.at(p);
    }
    std::vector<u32> roots(rows.size());
    writes.resize(rows.size() + 1);
    const u32 written = editor::editHierarchy(op, rows, roots, writes);
    if (!written) return false;
    writes.resize(written);
    return true;
}

u32 SceneStore::applyHierarchy(editor::HierarchyOp op, std::span<const EntityId> ids,
                               std::string_view name, bool recordUndo, EntityKind kind, Guid128 reference) {
    using namespace editor;
    if (kind != EntityKind::Group && (kind != EntityKind::Target || op != HierarchyOp::Create)) return 0;
    if (op != HierarchyOp::Create && ids.empty()) return 0;
    std::vector<HierarchyRow> rows;
    std::vector<u32> slots;
    std::vector<HierarchyWrite> writes;
    if (!projectHierarchy(op, ids, kInvalidU32, rows, slots, writes)) return 0;

    const auto slot = [&](u32 i) { return i == noParent ? kInvalidU32 : slots[i]; };
    const auto entity = [&](u32 i) { return i == noParent ? EntityId::invalid() : entityIds_[slots[i]]; };
    const auto guid = [&](EntityId id) { return isAlive(id) ? guids_[handles_.toDense(id)] : Guid128{}; };
    // Check the proposed group after releasing all adopted edges together.
    if (op == HierarchyOp::Group && (!targetParams_.empty() || !instanceParams_.empty() || !clonerParams_.empty())) {
        const auto parent = entity(writes.front().parent);
        std::vector<EntityId> adopted;
        for (const auto& w : writes) if (w.parent == newGroup) {
            if (wouldReparentCreateTargetCycle(entity(w.node), parent)) return 0;
            adopted.push_back(entity(w.node));
        }
        if (parent.isValid() && !validReplicaGraph(adopted, parent)) return 0;
    }
    // Preflight every local frame before creating a group, assigning keys
    // or recording history. A singular relative destination rejects the edit.
    std::vector<editor::HierarchyPose> poses;
    if (op != HierarchyOp::Create) {
        poses.resize(rows.size() + 1);
        if (!HierarchyFrames(*this).read(slots, writes.front(), poses)) return 0;
        if (!editor::placeHierarchy(rows, writes, poses)) return 0;
    }

    HistoryRowsOp state{};
    state.wasCustom = hasCustomSiblingOrder_;
    if (recordUndo) state.selection = captureSelection();

    // Translate the portable placement anchors into the store's order keys.
    // Inserting at the front costs one key. A sole promoted child can
    // take its removed parent's key without inspecting unrelated siblings.
    auto assign = [&](u32 s, i32 key) {
        if (siblingOrders_[s] != key) state.keys.push_back({guids_[s], siblingOrders_[s], key});
    };
    const bool creates = writes.front().node == newGroup;
    // Resolve lifetime in GUID space before touching order keys or parents.
    // The handle allocated below belongs only to this publication.
    OwnerLink birth{};
    std::optional<Guid128> destination;
    if (creates) {
        const auto parent = entity(writes.front().parent);
        birth = {allocateFreshGuid(), guid(parent)};
        if (findByGuid(birth.owner).isValid() ||
            !writeOwnerLink(destination, birth, isAlive(parent), true)) return 0;
    } else {
        for (const auto& w : writes) if (w.removes()) {
            const auto id = entity(w.node), parent = entity(rows[w.node].parent);
            std::optional<Guid128> live = guid(parentOf(id));
            if (!writeOwnerLink(live, {guid(id), guid(parent)}, isAlive(parent), false)) return 0;
        }
    }
    const u32 anchor = slot(writes.front().anchor);
    OwnerPayload initial;
    if (creates) {
        OwnerPayload input{};
        input.isTarget = kind == EntityKind::Target;
        input.name = name;
        input.hasLocal = anchor != kInvalidU32;
        if (input.hasLocal) input.local = localTransforms_[anchor].updatedMm(poses.back().local);
        if (!writeOwnerPayload(initial, input, OwnerTransfer::Create)) return 0;
    }
    if (recordUndo) {
        if (creates) {
            state.insert = true;
            state.placements.push_back({birth.owner, guid(entity(writes.front().anchor)), {}});
        } else if (!capturePromotion(state, writes, slots, siblingOrders_, guids_)) return 0;
    }
    i32 groupOrder = kInvalidSiblingOrder;
    bool dense = false;
    if (creates) {
        const auto key = anchor == kInvalidU32 ? firstSiblingOrder_ : siblingOrders_[anchor];
        const auto gap = anchor == kInvalidU32 ? 16 : orderSpacing_ / 2;
        if (gap && key > kInvalidSiblingOrder + gap) groupOrder = key - gap;
        else dense = true;
    } else {
        for (size_t i = 0; i < writes.size();) {
            const i32 key = siblingOrders_[slot(writes[i++].node)];
            const size_t start = i;
            while (i < writes.size() && !writes[i].removes()) ++i;
            if (i - start > static_cast<size_t>(orderSpacing_)) { dense = true; break; }
            i32 gap = orderSpacing_;
            while ((i - start) * gap > static_cast<size_t>(orderSpacing_)) gap >>= 1;
            for (size_t j = start; j < i; ++j)
                assign(slot(writes[j].node), key + static_cast<i32>(j - start) * gap);
        }
    }
    if (dense) {
        // An import or repeated splice may exhaust the guaranteed gap. Walk
        // authoring order once, keeping unrelated keys as soon as a gap opens.
        state.keys.clear();
        std::unordered_map<u32, size_t> splices;
        for (size_t i = 0; i < writes.size(); ++i)
            if (writes[i].removes()) splices.emplace(slot(writes[i].node), i);
        int64_t last = kInvalidSiblingOrder;
        int64_t remaining = static_cast<int64_t>(count()) + (creates ? 1 : 0) - static_cast<int64_t>(splices.size());
        const auto place = [&](int64_t preferred) {
            // Leave space for the remaining rows and the store's append key.
            const int64_t upper = INT32_MAX - 16 - (remaining - 1);
            --remaining;
            last = std::clamp(preferred, last + 1, upper);
            return static_cast<i32>(last);
        };
        if (creates && anchor == kInvalidU32) groupOrder = place(firstSiblingOrder_);
        for (u32 s : authoredSlots()) {
            const i32 key = siblingOrders_[s];
            if (creates && s == anchor) groupOrder = place(static_cast<int64_t>(key) - 1);
            if (const auto found = splices.find(s); found != splices.end()) {
                for (size_t i = found->second + 1; i < writes.size() && !writes[i].removes(); ++i)
                    assign(slot(writes[i].node), place(key));
            } else if (!splices.contains(parentSlots_[s])) assign(s, place(key));
        }
        if (last >= nextSiblingOrder_) nextSiblingOrder_ = static_cast<i32>(last + 16);
    }

    std::vector<EntityId> groups, selected;
    EntityId created = EntityId::invalid();
    HistoryEntry hist{};
    if (initial.isTarget) hist.label = "Create Target";
    else hist.label = creates ? (anchor == kInvalidU32 ? "Create Group" : "Group") : "Ungroup";
    size_t cursor = 0;
    if (recordUndo) {
        // Stage deletion payloads in their final journal slots before
        // touching order keys or parents. Each hierarchy write owns one
        // slot and the order/selection exchange owns one more.
        hist.ops.resize(writes.size() + 1);
        size_t remove = hist.ops.size() - state.retired.size();
        for (const auto& w : writes) if (w.removes()) {
            auto snap = snapshotEntity(entity(w.node));
            snap.flags &= static_cast<u8>(~kEntitySelected);
            if (!saveGroupPayload(snap, slot(w.node), false)) return 0;
            hist.ops[remove++] = HistoryEntityDeleteOp{std::move(snap), {}};
        }
    }
    if (creates) {
        EntityCreateDesc desc{};
        desc.kind = kind;
        desc.targetParams.targetGuid = reference;
        installOwnerPayload(desc, initial);
        desc.guid = birth.owner;
        desc.parent = destination->isValid() ? findByGuid(*destination) : EntityId::invalid();
        desc.siblingOrder = groupOrder;
        created = createEntity(desc);
        if (!isAlive(created)) return 0;
        if (recordUndo) {
            auto snap = snapshotEntity(created);
            snap.groupPayload = kind == EntityKind::Group;
            hist.ops[cursor++] = HistoryEntityCreateOp{std::move(snap)};
        }
    }
    for (const auto& w : writes) {
        const auto id = w.node == newGroup ? created : entity(w.node);
        if (w.removes()) groups.push_back(id);
        if (w.selects()) selected.push_back(id);
    }
    // The created row must exist before Redo can select it. Conversely,
    // Undo must restore removed groups before it can recover their focus.
    writeRowKeys(state, false);
    if (recordUndo) hist.ops[cursor++] = std::move(state);

    for (const auto& w : writes) {
        if (w.node == newGroup || w.removes()) continue;
        const u32 s = slot(w.node);
        const EntityId old = parentOf(entityIds_[s]);
        const EntityId parent = w.parent == newGroup ? created : entity(w.parent);
        const auto local = localTransforms_[s];
        const auto next = local.updatedMm(poses[w.node].local);
        HistoryReparentOp change{guids_[s], guid(old), guid(parent), local, next};
        if (!installParentFrame(s, change.edit, false, !creates)) return 0;
        if (recordUndo) hist.ops[cursor++] = std::move(change);
    }
    setSelectionWithPrimary(selected, selected.empty() ? EntityId::invalid() : selected.front());
    if (!groups.empty()) {
        if (animation_.hasTracks()) {
            std::unordered_set<Guid128, Guid128Hash> removed;
            for (const auto id : groups) removed.insert(guid(id));
            HistoryMotionOp motion;
            motion.withdraw(*this, [&](Guid128 owner) { return removed.contains(owner); });
            if (recordUndo && !motion.owners.empty())
                hist.ops.emplace(hist.ops.begin() + cursor, std::move(motion));
        }
        destroyEntitiesBatch(groups);
    }
    if (recordUndo) {
        auto& order = std::get<HistoryRowsOp>(hist.ops[creates ? 1 : 0]);
        order.stepCount = hist.ops.size();
        order.placementRevision = structureRevision_;
        commitHistory(std::move(hist));
    }
    return creates ? 1u : static_cast<u32>(groups.size());
}

std::vector<EntityId> SceneStore::duplicateEntities(std::span<const EntityId> rootIds, bool recordUndo,
                                                    std::string* authorError, PendingDuplicate* pending) {
    if (authorError) authorError->clear();
    if (rootIds.empty() || (pending && !pending->created.empty())) return {};

    std::vector<editor::copy::SceneNode> nodes;
    std::vector<editor::copy::ObjectRef> refs;
    fillCopySceneInput(nodes, refs);
    std::vector<u32> requestedSlots;
    requestedSlots.reserve(rootIds.size());
    for (EntityId id : rootIds) {
        if (isAlive(id)) requestedSlots.push_back(toDense(id));
    }
    if (requestedSlots.empty()) return {};

    editor::copy::CopyPlan copyPlan{};
    if (editor::copy::planDuplicate(nodes, refs, requestedSlots, {}, copyPlan) != editor::copy::Status::Ok) {
        return {};
    }

    const u32 added = static_cast<u32>(copyPlan.members.size());
    TransferRows front(*this, added);
    CopyPlacement plan;
    plan.roots = static_cast<u32>(copyPlan.selectedMemberIdx.size());
    plan.members.resize(added);
    for (u32 mi = 0; mi < added; ++mi) {
        const auto& pm = copyPlan.members[mi];
        auto& member = plan.members[mi];
        member.slot = pm.sourceSlot;
        member.root = pm.rootOrdinal;
        member.order = front.key(pm.authoredRank);
        member.destFlags = pm.destFlags;
    }
    plan.selection = std::move(front).takeSelection();
    return duplicatePlanned(plan, recordUndo, authorError, pending);
}

std::vector<EntityId> SceneStore::duplicatePlanned(CopyPlacement& plan, bool recordUndo,
                                                  std::string* authorError, PendingDuplicate* pending) {
    std::vector<EntitySnapshot> snaps;
    snaps.reserve(plan.members.size());
    for (const auto& member : plan.members) {
        auto& snap = snaps.emplace_back(snapshotEntity(entityIds_[member.slot]));
        snap.siblingOrder = member.order;
        if (plan.isDrop && member.root != kInvalidU32) {
            snap.parentGuid = plan.parent;
            if (member.overrideLocal) snap.local = member.destLocal;
        }
    }

    AuthorTransfer author;
    auto& remap = author.owners;
    remap.reserve(snaps.size());
    for (const auto& s : snaps) remap.emplace(s.guid, allocateFreshGuid());
    if (auto failure = author.prepare(*this, {}, snaps, AuthorTransfer::Scope::Duplicate); failure.code) {
        if (authorError) *authorError = std::move(failure.message);
        return {};
    }

    HistoryMotionOp motion;
    HistoryMotionOp::MorphNames morphs;
    if (animation_.hasTracks())
        motion.copyFrom(animation_, [&](Guid128 owner) { return remap.contains(owner); });
    std::vector<EntityId> newRoots(plan.roots);
    for (size_t i = 0; i < snaps.size(); ++i) {
        auto& copy = snaps[i];
        const auto& member = plan.members[i];
        const Guid128 original = copy.guid;
        copy.guid = remap[original];
        if (auto it = remap.find(copy.parentGuid); it != remap.end()) {
            copy.parentGuid = it->second;
        }
        if (copy.hasInstance && copy.instanceParams.sourceGuid.isValid()) {
            if (auto it = remap.find(copy.instanceParams.sourceGuid); it != remap.end()) {
                copy.instanceParams.sourceGuid = it->second;
            }
        }
        if (copy.hasTarget && copy.targetParams.targetGuid.isValid()) {
            if (auto it = remap.find(copy.targetParams.targetGuid); it != remap.end()) {
                copy.targetParams.targetGuid = it->second;
            }
        }
        if (copy.hasCloner && copy.clonerParams.targetGuid.isValid()) {
            if (auto it = remap.find(copy.clonerParams.targetGuid); it != remap.end()) {
                copy.clonerParams.targetGuid = it->second;
            }
        }
        if (copy.hasPhysicsTag) {
            for (auto& cg : copy.physicsTag.colliderEntityGuids) {
                if (auto it = remap.find(cg); it != remap.end()) cg = it->second;
            }
        }
        for (auto& tg : copy.materialTags) {
            tg.tagUid = allocateFreshGuid();
        }
        if (copy.hasMorphTag && !copy.morphTag.uid.empty()) {
            auto fresh = allocateFreshGuid().toHex();
            if (!motion.tracks.empty()) morphs.emplace(original, std::pair{copy.morphTag.uid, fresh});
            copy.morphTag.uid = std::move(fresh);
        }
        // Clone canonical mesh geometry on Duplicate (Ctrl+D / Ctrl+Drag / scene.duplicate) so copies are independent!
        if (copy.kind == EntityKind::Mesh && copy.meshIndex != kInvalidU32) {
            const u32 clonedIdx = cloneMeshIndex(copy.meshIndex);
            if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
        }
        copy.flags = static_cast<u8>(
            (copy.flags & ~(kEntitySelected | kEntityHovered | kEntityVisible | kEntityEnabled)) |
            ((member.destFlags & editor::copy::kFlagVisible) ? kEntityVisible : 0u) |
            ((member.destFlags & editor::copy::kFlagEnabled) ? kEntityEnabled : 0u));
        const EntityId nid = restoreEntitySnapshot(copy);
        if (!nid.isValid()) {
            snaps.resize(i);
            PendingDuplicate rollback{std::move(snaps), std::move(plan.selection), {}};
            finishDuplicate(rollback, false);
            return {};
        }
        const auto root = member.root;
        if (root != kInvalidU32) newRoots[root] = nid;
    }
    motion.publish(*this, remap, morphs);
    selectObjectRows(newRoots);
    writeRowKeys(plan.selection.keys, *plan.selection.wasCustom, false);
    if (pending || recordUndo) {
        PendingDuplicate complete{std::move(snaps), std::move(plan.selection), std::move(motion)};
        if (pending) *pending = std::move(complete);
        else finishDuplicate(complete, true, !plan.isDrop ? "Duplicate" : "Copy & Place");
    }
    return newRoots;
}

void SceneStore::finishDuplicate(PendingDuplicate& pending, bool commit, const char* label) {
    if (pending.created.empty()) return;
    auto& selection = pending.selection;
    if (!commit) {
        if (!pending.motion.owners.empty()) pending.motion.exchange(animation_, false);
        std::vector<EntityId> discard;
        discard.reserve(pending.created.size());
        for (const auto& snap : pending.created) {
            const auto id = findByGuid(snap.guid);
            if (id.isValid()) discard.push_back(id);
            authorData_.discardOwner(snap.guid);
        }
        destroyEntitiesBatch(discard, false);
        writeRowKeys(selection.keys, *selection.wasCustom, true);
        restoreSelection(selection.before);
    } else {
        HistoryEntry history{};
        history.label = label;
        history.ops.reserve(pending.created.size() + 1 + !pending.motion.owners.empty());
        for (auto& snap : pending.created) {
            // A Ctrl drag can change the pose between creation and release.
            const auto slot = handles_.toDense(findByGuid(snap.guid));
            if (slot != kInvalidU32) {
                snap.local = localTransforms_[slot];
                snap.pivot = localPivots_[slot];
            }
            history.ops.emplace_back(HistoryEntityCreateOp{std::move(snap)});
        }
        if (!pending.motion.owners.empty()) history.ops.emplace_back(std::move(pending.motion));
        selection.after = captureSelection();
        history.ops.emplace_back(std::move(selection));
        commitHistory(std::move(history));
    }
    pending = {};
}

// Stage the local changes before touching the live scene. The same
// selection of active bindings serves recoverable and oversized deletes.
bool SceneStore::freezeDeletedTargets(std::span<const EntityId> ids, std::span<const u8> removed,
                                      TransformDeltaEntry& delta) const {
    using Row = editor::TargetRow;
    if (targetParams_.empty() || std::none_of(ids.begin(), ids.end(), [&](EntityId id) {
            const auto it = targetParams_.find(id.raw);
            return it != targetParams_.end() && it->second.targetGuid.isValid() &&
                   (flags_[handles_.toDense(id)] & kEntityEnabled) != 0;
        })) return true;

    TargetGraph graph;
    if (!readTargetGraph(graph, true)) return false;
    if (graph.rows.empty()) return true;
    const auto head = editor::targetOrder(graph.rows);
    if (head == Row::none) return false;
    const auto slot = [&](u32 i) { return handles_.toDense(graph.owners[i]); };
    // A batch may remove the Target before the next hierarchy evaluation.
    // In that case compute only the pose paths in this graph, in order.
    std::vector<SceneFrame> pending;
    if (hasDirtyTransforms()) pending.resize(graph.rows.size());
    const auto pose = [&](u32 i) -> const SceneFrame* {
        if (i == Row::none) return nullptr;
        return pending.empty() ? &worldTransforms_[slot(i)] : &pending[i];
    };
    for (u32 i = head; i != Row::none; i = graph.rows[i].incoming) {
        const auto& row = graph.rows[i];
        const u32 s = slot(i);
        const auto* parent = pose(row.parent);
        if (!pending.empty()) pending[i] = evaluatedFrame(s, parent, pose(row.first));
        if (row.first == Row::none || removed[s] || !removed[slot(row.first)]) continue;

        const auto pivot = localPivots_[s].millimetres().translationVec();
        const auto& local = localTransforms_[s];
        editor::TargetFreeze freeze{local.packedMm(), (parent ? *parent : SceneFrame{}).packedMm(),
                                     pose(i)->packedMm(), {pivot.x, pivot.y, pivot.z}};
        if (!editor::freezeTargetLocal(freeze)) return false;
        const auto after = local.updatedMm(freeze.local);
        if (after == local) continue;
        auto& item = delta.items.emplace_back();
        item.id = graph.owners[i];
        item.guid = guids_[s];
        item.beforeLocal = local;
        item.afterLocal = after;
    }
    return true;
}

bool SceneStore::deleteEntitiesWithUndo(std::span<const EntityId> ids, bool deleteSubtrees,
                                        std::optional<HistoryCustomOp> selection) {
    const u32 n = count();
    if (ids.empty() || n == 0u) return false;
    ScopedHistoryReplay pendingHistory(historyReplay_);

    std::vector<editor::del::DeleteNode> planNodes(n);
    for (u32 i = 0; i < n; ++i) {
        planNodes[i] = {parentSlots_[i], siblingOrders_[i]};
    }
    std::vector<u32> reqSlots;
    reqSlots.reserve(ids.size());
    for (EntityId id : ids) {
        const u32 slot = handles_.toDense(id);
        if (slot < n) reqSlots.push_back(slot);
    }
    if (reqSlots.empty()) return false;

    std::vector<u32> selSlots;
    selSlots.reserve(selectionOrder().size());
    for (EntityId sid : selectionOrder()) {
        const u32 slot = handles_.toDense(sid);
        if (slot < n && (flags_[slot] & kEntitySelected) != 0u) selSlots.push_back(slot);
    }
    const EntityId curPrimary = selectedEntity();
    const u32 primarySlot = (curPrimary.isValid() && isAlive(curPrimary)) ? handles_.toDense(curPrimary) : kInvalidU32;

    std::vector<u32> soloLiveSlots;
    if (solo_.active()) {
        soloLiveSlots.reserve(solo_.rootCount());
        for (const Guid128& g : solo_.roots()) {
            const EntityId eid = findByGuid(g);
            if (eid.isValid()) {
                const u32 s = handles_.toDense(eid);
                if (s < n) soloLiveSlots.push_back(s);
            }
        }
    }

    editor::del::DeletePlan plan;
    const auto planStatus = editor::del::planDelete(
        planNodes, reqSlots, selSlots, primarySlot, soloLiveSlots, {deleteSubtrees, solo_.active()}, plan);
    if (planStatus != editor::del::Status::Ok || plan.deleteOrder.empty()) return false;

    std::vector<EntityId> toDelete;
    toDelete.reserve(plan.deleteOrder.size());
    for (u32 s : plan.deleteOrder) toDelete.push_back(entityIds_[s]);
    const std::vector<u8>& seenSlot = plan.removedMask;

    // Build child CSR index ONCE before mutating structure so every entity's children are O(deg)
    ensureChildIndex();

    const bool auxMapsEmpty = morphTags_.empty() && physicsTags_.empty() && curvatureTags_.empty() &&
                              quadPatchTags_.empty() && materialTags_.empty() && namedSurfaces_.empty() &&
                              authorData_.empty() && opaqueObjectParams_.empty();
    auto isCompactPlainMesh = [&](u32 slot, EntityId id) -> bool {
        if (kinds_[slot] != EntityKind::Mesh || parentSlots_[slot] < n || !names_[slot].empty()) return false;
        if (!childSlotsOf(slot).empty()) return false;
        if (explicitPivots_[slot] || localPivots_[slot] != SceneFrame{}) return false;
        if (auxMapsEmpty) return true;
        return !morphTags_.contains(id.raw) && !physicsTags_.contains(id.raw) &&
               !curvatureTags_.contains(id.raw) && !quadPatchTags_.contains(id.raw) &&
               !materialTags_.contains(id.raw) && !namedSurfaces_.contains(id.raw) &&
               authorData_.find(guids_[slot]) == nullptr && !opaqueObjectParams_.contains(id.raw);
    };

    u64 compactCount = 0u;
    u64 fullCount    = 0u;
    for (EntityId id : toDelete) {
        const u32 slot = handles_.toDense(id);
        if (slot >= n) continue;
        if (isCompactPlainMesh(slot, id)) ++compactCount;
        else                              ++fullCount;
    }

    const u64 selectionOpBytes = plan.selectionChanged
        ? (static_cast<u64>(plan.beforeSelection.size() + plan.afterSelection.size()) * sizeof(Guid128) + sizeof(HistoryOp))
        : 0ull;
    // Fast path ONLY when even compact history payload would exceed the 256 MiB history RAM cap:
    // plain 500k meshes pack into ~72 MiB (well within 256 MiB) so Ctrl+Z restores them cleanly!
    const u64 minEntryBytes = compactCount * sizeof(CompactMeshDeleteRecord) +
                              fullCount * sizeof(HistoryOp) +
                              (compactCount > 0u ? sizeof(HistoryOp) : 0ull) +
                              selectionOpBytes;
    if (history_.recording() && minEntryBytes > history_.limit - std::min(history_.limit, historyBytes())) {
        history_.failed = true;
        return false;
    }
    TransformDeltaEntry freezeDelta{};
    if (!freezeDeletedTargets(toDelete, seenSlot, freezeDelta)) return false;
    const auto removing = [&](Guid128 owner) {
        const auto slot = handles_.toDense(findByGuid(owner));
        return slot < seenSlot.size() && seenSlot[slot];
    };

    // Resolve surviving selection handles BEFORE destroyEntitiesBatch compacts dense slots.
    std::vector<EntityId> afterSelIds;
    EntityId afterPrimaryId = EntityId::invalid();
    if (plan.selectionChanged) {
        afterSelIds.reserve(plan.afterSelection.size());
        for (u32 s : plan.afterSelection) afterSelIds.push_back(entityIds_[s]);
        if (plan.afterPrimary != kInvalidU32) afterPrimaryId = entityIds_[plan.afterPrimary];
    }

    if (minEntryBytes > kMaxHistoryBytes) {
        if (animation_.hasTracks()) HistoryMotionOp{}.withdraw(*this, removing);
        for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
        destroyEntitiesBatch(toDelete);
        if (plan.selectionChanged) setSelectionWithPrimary(afterSelIds, afterPrimaryId);
        clearHistory();
        return true;
    }

    HistoryEntry hist{};
    hist.label = "Delete";
    hist.ops.reserve(static_cast<size_t>(fullCount) + 4u);

    // Replay component selection last on Undo, after owner lifetimes and
    // object selection are restored. Keep it in the same bounded entry.
    if (selection && selection->sceneUndoFn) hist.ops.push_back(std::move(*selection));

    // Record pre/post selection as a typed HistorySelectionOp (no 4096 cap) BEFORE delete ops
    // so Undo restores deleted entities before restoring before-selection & primary focus, and
    // Redo switches to surviving after-selection & recovered primary before deleting entities.
    if (plan.selectionChanged) {
        HistorySelectionOp selOp{};
        selOp.before.ordered.reserve(plan.beforeSelection.size());
        for (u32 s : plan.beforeSelection) selOp.before.ordered.push_back(guids_[s]);
        if (plan.beforePrimary != kInvalidU32) selOp.before.primary = guids_[plan.beforePrimary];
        selOp.after.ordered.reserve(plan.afterSelection.size());
        for (u32 s : plan.afterSelection) selOp.after.ordered.push_back(guids_[s]);
        if (plan.afterPrimary != kInvalidU32) selOp.after.primary = guids_[plan.afterPrimary];
        hist.ops.push_back(std::move(selOp));
    }

    // Record before the delete so Undo restores the Target first.
    if (!freezeDelta.items.empty()) {
        for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
        appendTransformBatch(hist, freezeDelta, false);
    }

    // Exit any active MorphEditSession on deleted entities BEFORE snapshotting so
    // saved timeline restores immediately and Undo never restores a stuck active session (C14-05b).
    if (!morphTags_.empty()) {
        for (EntityId id : toDelete) {
            if (auto mit = morphTags_.find(id.raw); mit != morphTags_.end() && mit->second.editSession.active) {
                exitMorphEditSession(id);
            }
        }
    }

    if (animation_.hasTracks()) {
        HistoryMotionOp motion;
        motion.withdraw(*this, removing);
        if (!motion.owners.empty()) hist.ops.emplace_back(std::move(motion));
    }
    HistoryBatchDeleteOp compactBatch{};
    if (compactCount > 0u) compactBatch.records.reserve(static_cast<size_t>(compactCount));
    for (EntityId id : toDelete) {
        const u32 slot = handles_.toDense(id);
        if (slot >= n) continue;
        if (isCompactPlainMesh(slot, id)) {
            CompactMeshDeleteRecord rec{};
            rec.guid = guids_[slot];
            rec.local = localTransforms_[slot];
            rec.localSphere  = localSpheres_[slot];
            rec.meshIndex    = meshIndices_[slot];
            rec.materialId   = materialIds_[slot];
            rec.colorRgba8   = colorRgba8_[slot];
            rec.siblingOrder = siblingOrders_[slot];
            rec.roughness8   = roughness8_[slot];
            rec.metallic8    = metallic8_[slot];
            rec.matType      = matTypes_[slot];
            rec.flags        = static_cast<u8>(flags_[slot] & ~(kEntitySelected | kEntityHovered));
            rec.folded       = folded_[slot];
            compactBatch.records.push_back(rec);
            continue;
        }
        EntitySnapshot snap = snapshotEntity(id);
        snap.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        std::vector<Guid128> detached;
        std::vector<SceneFrame> detachedLocals;
        for (u32 childSlot : childSlotsOf(slot)) {
            if (!seenSlot[childSlot]) {
                detached.push_back(guids_[childSlot]);
                detachedLocals.push_back(localTransforms_[childSlot]);
            }
        }
        hist.ops.push_back(HistoryEntityDeleteOp{std::move(snap), std::move(detached), std::move(detachedLocals)});
    }
    if (!compactBatch.records.empty()) {
        hist.ops.push_back(std::move(compactBatch));
    }
    // Collect non-default materials referenced by entities being deleted so we can prune
    // newly-unreferenced materials while preserving Default and unrelated shelf materials (AGENTS.md:154)!
    const u32 origMatCount = static_cast<u32>(materials_.size());
    std::vector<u8> candidatePruneMats(origMatCount, 0u);
    const bool hasDefaultMat = isDefaultMaterial(0);
    if (origMatCount > (hasDefaultMat ? 1u : 0u)) {
        for (EntityId id : toDelete) {
            const u32 slot = handles_.toDense(id);
            if (slot >= n) continue;
            const u32 mid = materialIds_[slot];
            if (mid < origMatCount && !(hasDefaultMat && mid == 0u)) candidatePruneMats[mid] = 1u;
            if (auto it = materialTags_.find(id.raw); it != materialTags_.end()) {
                for (const auto& tg : it->second) {
                    if (tg.materialId < origMatCount && !(hasDefaultMat && tg.materialId == 0u)) {
                        candidatePruneMats[tg.materialId] = 1u;
                    }
                }
            }
            if (auto pit = plantMatBindings_.find(id.raw); pit != plantMatBindings_.end()) {
                if (pit->second.barkMatId < origMatCount && !(hasDefaultMat && pit->second.barkMatId == 0u)) {
                    candidatePruneMats[pit->second.barkMatId] = 1u;
                }
                if (pit->second.foliageMatId < origMatCount && !(hasDefaultMat && pit->second.foliageMatId == 0u)) {
                    candidatePruneMats[pit->second.foliageMatId] = 1u;
                }
            }
            if (canonicalMeshesMut_ && meshIndices_[slot] < canonicalMeshesMut_->size()) {
                for (u32 pm : (*canonicalMeshesMut_)[meshIndices_[slot]].materialPalette) {
                    if (pm < origMatCount && !(hasDefaultMat && pm == 0u)) candidatePruneMats[pm] = 1u;
                }
            }
        }
    }

    destroyEntitiesBatch(toDelete);
    if (plan.selectionChanged) setSelectionWithPrimary(afterSelIds, afterPrimaryId);

    // Prune any material in candidatePruneMats that is no longer referenced by any surviving entity
    bool anyCandidatePrune = false;
    for (u8 c : candidatePruneMats) if (c) { anyCandidatePrune = true; break; }
    if (anyCandidatePrune) {
        std::vector<u8> stillUsed(origMatCount, 0u);
        if (hasDefaultMat) stillUsed[0] = 1u;
        for (u32 i = 0; i < count(); ++i) {
            const u32 mid = materialIds_[i];
            if (mid < origMatCount) stillUsed[mid] = 1u;
            if (canonicalMeshesMut_ && meshIndices_[i] < canonicalMeshesMut_->size()) {
                for (u32 pm : (*canonicalMeshesMut_)[meshIndices_[i]].materialPalette) {
                    if (pm < origMatCount) stillUsed[pm] = 1u;
                }
            }
        }
        for (const auto& [rawId, tags] : materialTags_) {
            if (!isAlive(EntityId{rawId})) continue;
            for (const auto& tg : tags) {
                if (tg.materialId < origMatCount) stillUsed[tg.materialId] = 1u;
            }
        }
        for (const auto& [rawId, bind] : plantMatBindings_) {
            if (!isAlive(EntityId{rawId})) continue;
            if (bind.barkMatId < origMatCount) stillUsed[bind.barkMatId] = 1u;
            if (bind.foliageMatId < origMatCount) stillUsed[bind.foliageMatId] = 1u;
        }
        std::vector<u32> matRemap(origMatCount, kInvalidU32);
        std::vector<MaterialRecord> newMats;
        newMats.reserve(origMatCount);
        u32 prunedCount = 0u;
        for (u32 i = 0; i < origMatCount; ++i) {
            if (candidatePruneMats[i] && !stillUsed[i]) {
                ++prunedCount;
                continue;
            }
            matRemap[i] = static_cast<u32>(newMats.size());
            newMats.push_back(materials_[i]);
        }
        if (prunedCount > 0u) {
            auto beforeMats = materials_;
            for (auto& m : beforeMats) captureMaterialTextureGuids(m);
            for (auto& m : newMats) captureMaterialTextureGuids(m);
            std::vector<std::pair<Guid128, u32>> beforeEntMats, afterEntMats;
            for (u32 i = 0; i < count(); ++i) {
                const u32 oldM = materialIds_[i];
                if (oldM < matRemap.size() && matRemap[oldM] != oldM) {
                    beforeEntMats.emplace_back(guids_[i], oldM);
                    materialIds_[i] = matRemap[oldM];
                    afterEntMats.emplace_back(guids_[i], materialIds_[i]);
                    markDirtySlot(i);
                }
            }
            std::vector<std::pair<Guid128, std::vector<MaterialFaceTag>>> beforeTags, afterTags;
            for (auto& [rawId, tags] : materialTags_) {
                const EntityId eid{rawId};
                if (!isAlive(eid)) continue;
                bool changed = false;
                auto copyBefore = tags;
                for (auto& tg : tags) {
                    if (tg.materialId < matRemap.size() && matRemap[tg.materialId] != tg.materialId) {
                        tg.materialId = matRemap[tg.materialId];
                        changed = true;
                    }
                }
                if (changed) {
                    const Guid128 eg = guids_[handles_.toDense(eid)];
                    beforeTags.emplace_back(eg, std::move(copyBefore));
                    afterTags.emplace_back(eg, tags);
                }
            }
            std::vector<std::pair<Guid128, PlantMaterialBinding>> beforePlantBinds, afterPlantBinds;
            for (auto& [rawId, bind] : plantMatBindings_) {
                const EntityId eid{rawId};
                if (!isAlive(eid)) continue;
                const PlantMaterialBinding copyBefore = bind;
                bool changed = false;
                if (bind.barkMatId < matRemap.size() && matRemap[bind.barkMatId] != bind.barkMatId) {
                    bind.barkMatId = matRemap[bind.barkMatId];
                    changed = true;
                }
                if (bind.foliageMatId < matRemap.size() && matRemap[bind.foliageMatId] != bind.foliageMatId) {
                    bind.foliageMatId = matRemap[bind.foliageMatId];
                    changed = true;
                }
                if (changed) {
                    const Guid128 eg = guids_[handles_.toDense(eid)];
                    beforePlantBinds.emplace_back(eg, copyBefore);
                    afterPlantBinds.emplace_back(eg, bind);
                }
            }
            std::vector<std::pair<u32, std::vector<u32>>> beforePals, afterPals;
            if (canonicalMeshesMut_) {
                for (u32 mi = 0; mi < canonicalMeshesMut_->size(); ++mi) {
                    auto& pal = (*canonicalMeshesMut_)[mi].materialPalette;
                    bool changed = false;
                    std::vector<u32> oldPal;
                    for (u32& pm : pal) {
                        if (pm < matRemap.size() && matRemap[pm] != pm && matRemap[pm] != kInvalidU32) {
                            if (!changed) { oldPal = pal; changed = true; }
                            pm = matRemap[pm];
                        }
                    }
                    if (changed) {
                        beforePals.emplace_back(mi, std::move(oldPal));
                        afterPals.emplace_back(mi, pal);
                    }
                }
                if (!afterPals.empty()) ++meshPaletteRevision_;
            }
            materials_ = newMats;
            materialGuidMap_.clear();
            for (u32 i = 0; i < materials_.size(); ++i) materialGuidMap_[materials_[i].uid] = i;
            ++materialRevision_;
            fullGpuUploadPending_ = true;

            // Hide any texture shelf card whose last live reference belonged to the pruned materials (AGENTS.md:158)
            std::vector<Guid128> newlyHiddenTex;
            {
                std::unordered_set<u32> prunedTexIdx;
                for (u32 mi = 0; mi < origMatCount; ++mi) {
                    if (!candidatePruneMats[mi] || stillUsed[mi]) continue;
                    for (u32 s = 0; s < kMapSlotCount; ++s) {
                        u32 ai = beforeMats[mi].mapAssets[s];
                        if (ai >= textureAssets_.size() && beforeMats[mi].mapGuids[s].isValid())
                            ai = findTextureAssetByGuid(beforeMats[mi].mapGuids[s]);
                        if (ai < textureAssets_.size()) prunedTexIdx.insert(ai);
                    }
                }
                for (u32 ai : prunedTexIdx) {
                    if (ai < textureAssets_.size() && !isTextureReferencedLive(ai)) {
                        const Guid128 tg = textureAssets_[ai].uid;
                        if (tg.isValid() && !hiddenTextureCards_.contains(tg)) {
                            hiddenTextureCards_.insert(tg);
                            newlyHiddenTex.push_back(tg);
                        }
                    }
                }
            }

            // Append AFTER HistoryEntityDeleteOp so Undo restores materials FIRST, then restores deleted entities!
            HistoryCustomOp pruneOp{};
            pruneOp.textureLeases = materialTextureLeases(beforeMats);
            for (const Guid128& tg : newlyHiddenTex) pruneOp.textureLeases.push_back(tg);
            pruneOp.approxBytes = vectorHeapBytes(beforeMats) + vectorHeapBytes(newMats) +
                                  vectorHeapBytes(beforeEntMats) + vectorHeapBytes(afterEntMats) +
                                  vectorHeapBytes(beforePlantBinds) + vectorHeapBytes(afterPlantBinds) +
                                  vectorHeapBytes(newlyHiddenTex) + 256u;
            pruneOp.sceneUndoFn = [beforeMats = std::move(beforeMats), beforeEntMats = std::move(beforeEntMats),
                                   beforeTags = std::move(beforeTags), beforePlantBinds = std::move(beforePlantBinds),
                                   beforePals = std::move(beforePals), newlyHiddenTex](SceneStore& self) {
                std::vector<Guid128> prevMatUids;
                prevMatUids.reserve(self.materials_.size());
                for (const auto& m : self.materials_) prevMatUids.push_back(m.uid);
                const auto extRemap = self.replaceMaterialsPreservingExternal(beforeMats);
                std::unordered_set<u32> touchedSlots;
                for (const Guid128& tg : newlyHiddenTex) self.hiddenTextureCards_.erase(tg);
                for (const auto& [g, mid] : beforeEntMats) {
                    if (EntityId eid = self.findByGuid(g); eid.isValid()) {
                        const u32 s = self.handles_.toDense(eid);
                        self.materialIds_[s] = mid;
                        touchedSlots.insert(s);
                    }
                }
                if (!extRemap.empty()) {
                    for (u32 i = 0; i < self.count(); ++i) {
                        if (touchedSlots.contains(i)) continue;
                        if (auto it = extRemap.find(self.materialIds_[i]); it != extRemap.end()) {
                            self.materialIds_[i] = it->second;
                            self.markDirtySlot(i);
                        }
                    }
                }
                std::unordered_set<u32> touchedTags;
                for (const auto& [g, tgs] : beforeTags) {
                    if (EntityId eid = self.findByGuid(g); eid.isValid()) {
                        self.materialTags_[eid.raw] = tgs;
                        touchedTags.insert(eid.raw);
                    }
                }
                if (!extRemap.empty()) {
                    for (auto& [rawId, tgs] : self.materialTags_) {
                        if (touchedTags.contains(rawId)) continue;
                        for (auto& tg : tgs) {
                            if (auto it = extRemap.find(tg.materialId); it != extRemap.end()) tg.materialId = it->second;
                        }
                    }
                }
                for (const auto& [g, bind] : beforePlantBinds) {
                    if (EntityId eid = self.findByGuid(g); eid.isValid()) self.plantMatBindings_[eid.raw] = bind;
                }
                std::unordered_set<u32> restoredMeshes;
                if (self.canonicalMeshesMut_) {
                    bool palChanged = false;
                    for (const auto& [mi, pal] : beforePals) {
                        if (mi < self.canonicalMeshesMut_->size()) {
                            (*self.canonicalMeshesMut_)[mi].materialPalette = pal;
                            restoredMeshes.insert(mi);
                            palChanged = true;
                        }
                    }
                    for (u32 mi = 0; mi < static_cast<u32>(self.canonicalMeshesMut_->size()); ++mi) {
                        if (restoredMeshes.contains(mi)) continue;
                        auto& pal = (*self.canonicalMeshesMut_)[mi].materialPalette;
                        if (pal.empty()) continue;
                        for (u32& pm : pal) {
                            if (pm < prevMatUids.size() && prevMatUids[pm].isValid()) {
                                const u32 resolved = self.findMaterialByGuid(prevMatUids[pm]);
                                const u32 nextM = (resolved != kInvalidU32) ? resolved : 0u;
                                if (nextM != pm) { pm = nextM; palChanged = true; }
                            } else if (pm >= self.materials_.size()) {
                                pm = 0u; palChanged = true;
                            }
                        }
                        restoredMeshes.insert(mi);
                    }
                    if (palChanged) ++self.meshPaletteRevision_;
                }
                if (!extRemap.empty()) self.remapExternalMaterialReferences(extRemap, &restoredMeshes);
                ++self.materialRevision_;
                self.fullGpuUploadPending_ = true;
            };
            pruneOp.sceneRedoFn = [newMats = std::move(newMats), afterEntMats = std::move(afterEntMats),
                                   afterTags = std::move(afterTags), afterPlantBinds = std::move(afterPlantBinds),
                                   afterPals = std::move(afterPals), newlyHiddenTex](SceneStore& self) {
                std::vector<Guid128> prevMatUids;
                prevMatUids.reserve(self.materials_.size());
                for (const auto& m : self.materials_) prevMatUids.push_back(m.uid);
                const auto extRemap = self.replaceMaterialsPreservingExternal(newMats);
                std::unordered_set<u32> touchedSlots;
                for (const Guid128& tg : newlyHiddenTex) self.hiddenTextureCards_.insert(tg);
                for (const auto& [g, mid] : afterEntMats) {
                    if (EntityId eid = self.findByGuid(g); eid.isValid()) {
                        const u32 s = self.handles_.toDense(eid);
                        self.materialIds_[s] = mid;
                        touchedSlots.insert(s);
                    }
                }
                if (!extRemap.empty()) {
                    for (u32 i = 0; i < self.count(); ++i) {
                        if (touchedSlots.contains(i)) continue;
                        if (auto it = extRemap.find(self.materialIds_[i]); it != extRemap.end()) {
                            self.materialIds_[i] = it->second;
                            self.markDirtySlot(i);
                        }
                    }
                }
                std::unordered_set<u32> touchedTags;
                for (const auto& [g, tgs] : afterTags) {
                    if (EntityId eid = self.findByGuid(g); eid.isValid()) {
                        self.materialTags_[eid.raw] = tgs;
                        touchedTags.insert(eid.raw);
                    }
                }
                if (!extRemap.empty()) {
                    for (auto& [rawId, tgs] : self.materialTags_) {
                        if (touchedTags.contains(rawId)) continue;
                        for (auto& tg : tgs) {
                            if (auto it = extRemap.find(tg.materialId); it != extRemap.end()) tg.materialId = it->second;
                        }
                    }
                }
                for (const auto& [g, bind] : afterPlantBinds) {
                    if (EntityId eid = self.findByGuid(g); eid.isValid()) self.plantMatBindings_[eid.raw] = bind;
                }
                std::unordered_set<u32> restoredMeshes;
                if (self.canonicalMeshesMut_) {
                    bool palChanged = false;
                    for (const auto& [mi, pal] : afterPals) {
                        if (mi < self.canonicalMeshesMut_->size()) {
                            (*self.canonicalMeshesMut_)[mi].materialPalette = pal;
                            restoredMeshes.insert(mi);
                            palChanged = true;
                        }
                    }
                    for (u32 mi = 0; mi < static_cast<u32>(self.canonicalMeshesMut_->size()); ++mi) {
                        if (restoredMeshes.contains(mi)) continue;
                        auto& pal = (*self.canonicalMeshesMut_)[mi].materialPalette;
                        if (pal.empty()) continue;
                        for (u32& pm : pal) {
                            if (pm < prevMatUids.size() && prevMatUids[pm].isValid()) {
                                const u32 resolved = self.findMaterialByGuid(prevMatUids[pm]);
                                const u32 nextM = (resolved != kInvalidU32) ? resolved : 0u;
                                if (nextM != pm) { pm = nextM; palChanged = true; }
                            } else if (pm >= self.materials_.size()) {
                                pm = 0u; palChanged = true;
                            }
                        }
                        restoredMeshes.insert(mi);
                    }
                    if (palChanged) ++self.meshPaletteRevision_;
                }
                if (!extRemap.empty()) self.remapExternalMaterialReferences(extRemap, &restoredMeshes);
                ++self.materialRevision_;
                self.fullGpuUploadPending_ = true;
            };
            hist.ops.push_back(std::move(pruneOp));
        }
    }

    if (!hist.ops.empty()) commitHistory(std::move(hist));
    return true;
}

bool SceneStore::rescaleSelectedOrScene(f64 factor, bool recordUndo) {
    const u32 n = count();
    if (n == 0u) return false;
    if (!std::isfinite(factor) || factor <= 1e-9 || std::abs(factor - 1.0) <= 1e-15) return false;

    const bool hasSelection = (selectedCount_ > 0u);
    std::vector<u32> denseSlots;
    std::vector<editor::RescaleRow> rows;

    if (!hasSelection) {
        denseSlots.resize(n);
        rows.resize(n);
        for (u32 slot = 0u; slot < n; ++slot) {
            denseSlots[slot] = slot;
            const u32 pSlot = parentSlots_[slot];
            const u32 txParent = (pSlot != kInvalidU32 && pSlot < n && kinds_[pSlot] != EntityKind::Cloner)
                ? pSlot : kInvalidU32;
            rows[slot].txParent = txParent;
            rows[slot].flags = 0u;
            rows[slot].local = localTransforms_[slot].packedMm();
            rows[slot].pivot = localPivots_[slot].millimetres().translationVec();
        }
    } else {
        // Sparse transform subgraph: selected slots + transform ancestors + transform descendants
        // (stops strictly at Cloner boundaries without scanning unrelated scene owners).
        std::unordered_map<u32, u32> slotToRow;
        auto addSlot = [&](u32 slot) -> u32 {
            auto [it, inserted] = slotToRow.emplace(slot, static_cast<u32>(denseSlots.size()));
            if (inserted) denseSlots.push_back(slot);
            return it->second;
        };
        std::vector<u32> seeds;
        seeds.reserve(selectedCount_);
        if (!selectedList_.empty()) {
            for (EntityId sid : selectedList_) {
                const u32 s = handles_.toDense(sid);
                if (s != kInvalidU32 && s < n && (flags_[s] & kEntitySelected)) seeds.push_back(s);
            }
        }
        if (seeds.empty()) {
            for (u32 s = 0u; s < n; ++s) {
                if ((flags_[s] & kEntitySelected) != 0u) seeds.push_back(s);
            }
        }
        if (seeds.empty()) return false;
        ensureChildIndex();
        std::vector<u32> queue;
        for (u32 s : seeds) {
            addSlot(s);
            queue.push_back(s);
        }
        // Walk down transform descendants from every seed (stopping at Cloner children)
        // BEFORE walking up ancestors so intermediate unselected nodes are expanded (R15c).
        for (size_t qi = 0u; qi < queue.size(); ++qi) {
            const u32 s = queue[qi];
            if (kinds_[s] == EntityKind::Cloner) continue;
            for (u32 child : childSlotsOf(s)) {
                if (slotToRow.emplace(child, static_cast<u32>(denseSlots.size())).second) {
                    denseSlots.push_back(child);
                    queue.push_back(child);
                }
            }
        }
        // Walk up transform ancestors from every seed.
        for (u32 s : seeds) {
            u32 cur = s;
            u32 guard = 0u;
            while (guard++ < n) {
                const u32 p = parentSlots_[cur];
                if (p == kInvalidU32 || p >= n || kinds_[p] == EntityKind::Cloner) break;
                const bool already = slotToRow.contains(p);
                addSlot(p);
                if (already) break;
                cur = p;
            }
        }
        rows.resize(denseSlots.size());
        for (size_t ri = 0u; ri < denseSlots.size(); ++ri) {
            const u32 slot = denseSlots[ri];
            const u32 pSlot = parentSlots_[slot];
            u32 txParent = kInvalidU32;
            if (pSlot != kInvalidU32 && pSlot < n && kinds_[pSlot] != EntityKind::Cloner) {
                if (auto it = slotToRow.find(pSlot); it != slotToRow.end()) txParent = it->second;
            }
            rows[ri].txParent = txParent;
            rows[ri].flags = (flags_[slot] & kEntitySelected) ? editor::kRescaleSelected : 0u;
            rows[ri].local = localTransforms_[slot].packedMm();
            rows[ri].pivot = localPivots_[slot].millimetres().translationVec();
        }
    }

    if (editor::planRescale(rows, factor) != editor::RescaleStatus::Changed) return false;

    TransformDeltaEntry delta{};
    for (size_t ri = 0u; ri < rows.size(); ++ri) {
        if ((rows[ri].flags & editor::kRescaleRoot) == 0u) continue;
        const u32 slot = denseSlots[ri];
        const EntityId id = entityIds_[slot];
        const SceneFrame beforeLocal = localTransforms_[slot];
        const SceneFrame afterLocal = SceneFrame::fromMm(rows[ri].local);
        delta.items.push_back({id, beforeLocal, afterLocal, localPivots_[slot], localPivots_[slot], false, guids_[slot]});
    }
    if (delta.items.empty()) return false;

    for (const auto& item : delta.items) {
        freezeGroupPivots(item.id, delta.frozenGroupPivots);
        setLocalTransform(item.id, item.afterLocal);
    }

    if (recordUndo) {
        HistoryEntry h{};
        h.label = (factor > 1.0) ? "Rescale x10" : "Rescale /10";
        if (appendTransformBatch(h, delta, false)) commitHistory(std::move(h));
    }
    return true;
}

bool SceneStore::autoPivotSelected(bool recordUndo,
                                   const Vec3d* cameraEyeWorld,
                                   std::span<const CanonicalMesh> meshes) {
    const auto roots = selectedTransformRoots();
    if (roots.empty()) return false;
    if (meshes.empty() && canonicalMeshesMut_) meshes = *canonicalMeshesMut_;

    const EntityId primary = selectedEntity();
    const bool applySym = (selectedCount() == 1 && activeSymOcc_.active && activeSymOcc_.sourceId == primary);

    // Measure bounds in millimetres relative to the primary root's world origin so 10 mm geometry
    // at 2^54 mm never cancels against the global origin (B-19).
    const u32 refRootSlot = handles_.toDense(roots[0]);
    const Mat4d refRootWorldMm = worldTransforms_[refRootSlot].millimetres();
    const Vec3d refOriginMm = applySym
                                  ? Mat4d::mulAffine(activeSymOcc_.sourceToOcc, refRootWorldMm).translationVec()
                                  : refRootWorldMm.translationVec();
    auto toRelMm = [&](const Mat4d& worldMm) -> Mat4d {
        Mat4d rel = worldMm;
        rel.m[12] -= refOriginMm.x;
        rel.m[13] -= refOriginMm.y;
        rel.m[14] -= refOriginMm.z;
        return rel;
    };

    Vec3d boxMin{+1e30, +1e30, +1e30};
    Vec3d boxMax{-1e30, -1e30, -1e30};
    bool anyPt = false;
    auto pushPt = [&](Vec3d p) {
        boxMin.x = std::min(boxMin.x, p.x); boxMin.y = std::min(boxMin.y, p.y); boxMin.z = std::min(boxMin.z, p.z);
        boxMax.x = std::max(boxMax.x, p.x); boxMax.y = std::max(boxMax.y, p.y); boxMax.z = std::max(boxMax.z, p.z);
        anyPt = true;
    };

    std::unordered_set<u32> subtreeRaws;
    std::unordered_set<u32> ownersWithOcc;
    std::vector<EvaluatedOccurrence> freshOccs;
    for (EntityId root : roots) {
        for (EntityId nid : subtreeOf(root)) {
            if (!isAlive(nid)) continue;
            subtreeRaws.insert(nid.raw);
            const EntityKind nk = kinds_[handles_.toDense(nid)];
            if (nk == EntityKind::Cloner || nk == EntityKind::Instance || nk == EntityKind::Symmetry) {
                collectGeneratorOccurrencesFor(nid, freshOccs);
            }
        }
    }
    for (const auto& occ : freshOccs) {
        if (!subtreeRaws.contains(occ.ownerId.raw)) continue;
        if (occ.meshIndex < meshes.size() && !meshes[occ.meshIndex].positions.empty()) {
            ownersWithOcc.insert(occ.ownerId.raw);
            Mat4d occMm = occ.world;
            occMm.m[12] *= 1000.0; occMm.m[13] *= 1000.0; occMm.m[14] *= 1000.0;
            const Mat4d relW = toRelMm(occMm);
            const Aabb3f& b = meshes[occ.meshIndex].bounds;
            for (int c = 0; c < 8; ++c) {
                pushPt(relW.transformPoint({
                    static_cast<f64>((c & 1) ? b.max.x : b.min.x) * 1000.0,
                    static_cast<f64>((c & 2) ? b.max.y : b.min.y) * 1000.0,
                    static_cast<f64>((c & 4) ? b.max.z : b.min.z) * 1000.0
                }));
            }
        }
    }

    auto consumedBySelectedGen = [&](EntityId nid) -> bool {
        EntityId cur = parentOf(nid);
        while (cur.isValid() && isAlive(cur)) {
            if (ownersWithOcc.contains(cur.raw)) {
                const EntityKind pk = kinds_[handles_.toDense(cur)];
                if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                    pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                    return true;
                }
            }
            cur = parentOf(cur);
        }
        return false;
    };

    for (EntityId root : roots) {
        for (EntityId nid : subtreeOf(root)) {
            if (!isAlive(nid) || ownersWithOcc.contains(nid.raw) || (nid != root && consumedBySelectedGen(nid))) continue;
            const u32 ns = handles_.toDense(nid);
            Mat4d dispMm = worldTransforms_[ns].millimetres();
            if (applySym) {
                Mat4d symMm = activeSymOcc_.sourceToOcc;
                symMm.m[12] *= 1000.0; symMm.m[13] *= 1000.0; symMm.m[14] *= 1000.0;
                dispMm = Mat4d::mulAffine(symMm, dispMm);
            }
            const u32 mi = meshIndices_[ns];
            const Mat4d relW = (mi < meshes.size())
                                   ? toRelMm(meshes[mi].placedFrameMm(dispMm))
                                   : toRelMm(dispMm);
            if (mi < meshes.size() && !meshes[mi].positions.empty()) {
                const Aabb3f& b = meshes[mi].bounds;
                for (int c = 0; c < 8; ++c) {
                    pushPt(relW.transformPoint({
                        static_cast<f64>((c & 1) ? b.max.x : b.min.x) * 1000.0,
                        static_cast<f64>((c & 2) ? b.max.y : b.min.y) * 1000.0,
                        static_cast<f64>((c & 4) ? b.max.z : b.min.z) * 1000.0
                    }));
                }
            } else if (const auto* sd = splineData(nid); sd && !sd->cage.vertices.empty()) {
                for (const auto& v : sd->cage.vertices) pushPt(relW.transformPoint(v.pos * 1000.0));
            } else if (mi != kInvalidU32) {
                const auto& ls = localSpheres_[ns];
                const Vec3d wc = relW.transformPoint({static_cast<f64>(ls.x) * 1000.0,
                                                      static_cast<f64>(ls.y) * 1000.0,
                                                      static_cast<f64>(ls.z) * 1000.0});
                const f64 wr = static_cast<f64>(ls.r) * 1000.0 * relW.maxAxisScale();
                if (wr > 1e-3) {
                    for (int c = 0; c < 8; ++c) {
                        pushPt({
                            wc.x + ((c & 1) ? wr : -wr),
                            wc.y + ((c & 2) ? wr : -wr),
                            wc.z + ((c & 4) ? wr : -wr)
                        });
                    }
                } else {
                    pushPt(relW.translationVec());
                }
            }
        }
    }
    if (!anyPt) {
        for (EntityId root : roots) {
            const u32 rs = handles_.toDense(root);
            Mat4d dispMm = worldTransforms_[rs].millimetres();
            if (applySym) {
                Mat4d symMm = activeSymOcc_.sourceToOcc;
                symMm.m[12] *= 1000.0; symMm.m[13] *= 1000.0; symMm.m[14] *= 1000.0;
                dispMm = Mat4d::mulAffine(symMm, dispMm);
            }
            pushPt(toRelMm(dispMm).translationVec());
        }
    }
    if (!anyPt) return false;

    const Vec3d eyeMm = cameraEyeWorld ? (*cameraEyeWorld * 1000.0) : Vec3d{-7071.0678, 5000.0, -7071.0678};
    editor::transform::AutoPivotHeader hdr{};
    hdr.refOriginMm   = refOriginMm;
    hdr.boxMinRelMm   = boxMin;
    hdr.boxMaxRelMm   = boxMax;
    hdr.eyeWorldMm    = eyeMm;
    hdr.hasOccurrence = applySym ? 1u : 0u;
    if (applySym) {
        Mat4d symMm = activeSymOcc_.sourceToOcc;
        symMm.m[12] *= 1000.0; symMm.m[13] *= 1000.0; symMm.m[14] *= 1000.0;
        hdr.occurrence = symMm.packedAffine();
    }
    std::vector<editor::transform::AutoPivotRow> rows(roots.size());
    for (size_t i = 0; i < roots.size(); ++i) {
        const u32 slot = handles_.toDense(roots[i]);
        rows[i].world = worldTransforms_[slot].packedMm();
        rows[i].pivot = localPivots_[slot].packedMm();
    }
    const auto st = editor::transform::planAutoPivot(hdr, rows);
    if (st != editor::transform::Status::Ok) return st == editor::transform::Status::Unchanged;

    TransformDeltaEntry delta{};
    delta.items.reserve(roots.size());
    for (size_t i = 0; i < roots.size(); ++i) {
        if (!(rows[i].flags & editor::transform::kRootChanged)) continue;
        const EntityId id = roots[i];
        const u32 slot = handles_.toDense(id);
        const auto prior = localPivots_[slot];
        const auto afterFrame = SceneFrame::fromMm(rows[i].pivot);
        if (mat4dAlmostEqual(prior.millimetres(), afterFrame.millimetres())) continue;
        setLocalPivot(id, afterFrame);
        delta.items.push_back({id, localTransforms_[slot], localTransforms_[slot], prior, afterFrame, true, guids_[slot]});
    }

    if (!delta.items.empty() && recordUndo) {
        HistoryEntry h{};
        h.label = "Auto Pivot";
        if (appendTransformBatch(h, delta, false)) commitHistory(std::move(h));
    }
    return true;
}

void SceneStore::applyConvertedSnapInPlace(EntityId target, const EntitySnapshot& snap) {
    if (!isAlive(target)) return;
    const u32 sl = handles_.toDense(target);
    if (sl == kInvalidU32) return;
    kinds_[sl]        = snap.kind;
    localTransforms_[sl] = snap.local;
    localPivots_[sl]     = snap.pivot;
    explicitPivots_[sl]  = snap.hasExplicitPivot;
    if (!dirtyTransform_[sl]) {
        dirtyTransform_[sl] = 1;
        dirtyTransformList_.push_back(sl);
    }
    ++transformRevision_;
    assignMeshIndexSlot(sl, snap.meshIndex);
    localSpheres_[sl] = snap.localSphere;
    flags_[sl]        = static_cast<u8>((snap.flags & ~kEntityHovered) | (flags_[sl] & kEntitySelected));
    extrudeParams_.erase(target.raw);
    latheParams_.erase(target.raw);
    sweepParams_.erase(target.raw);
    if (snap.hasExtrude) extrudeParams_[target.raw] = snap.extrudeParams;
    if (snap.hasLathe)   latheParams_[target.raw] = snap.latheParams;
    if (snap.hasSweep)   sweepParams_[target.raw] = snap.sweepParams;
    splineData_.erase(target.raw);
    splinePatchParams_.erase(target.raw);
    paramSolidDescs_.erase(target.raw);
    paramSplineDescs_.erase(target.raw);
    clonerParams_.erase(target.raw);
    symmetryParams_.erase(target.raw);
    booleanParams_.erase(target.raw);
    booleanEvalReports_.erase(target.raw);
    uniteParams_.erase(target.raw);
    plantParams_.erase(target.raw);
    plantMatBindings_.erase(target.raw);
    stockAssetParams_.erase(target.raw);
    resolvedSplineSummaries_.erase(target.raw);
    entityErrors_.erase(target.raw);
    lastGeneratorErrors_.erase(target.raw);
    if (snap.hasSpline)      splineData_[target.raw]        = snap.splineData;
    if (snap.hasSplinePatch) splinePatchParams_[target.raw] = snap.splinePatchParams;
    if (snap.hasParamSolid)  paramSolidDescs_[target.raw]   = snap.paramSolidDesc;
    if (snap.hasParamSpline) paramSplineDescs_[target.raw]  = snap.paramSplineDesc;
    if (snap.hasCloner)      clonerParams_[target.raw]      = snap.clonerParams;
    if (snap.hasSymmetry)    symmetryParams_[target.raw]    = snap.symmetryParams;
    if (snap.hasBoolean)     booleanParams_[target.raw]     = snap.booleanParams;
    if (snap.hasUnite)       uniteParams_[target.raw]       = snap.uniteParams;
    if (snap.hasPlant)       plantParams_[target.raw]       = snap.plantParams;
    if (snap.hasPlantMatBinding) plantMatBindings_[target.raw] = snap.plantMatBinding;
    if (snap.hasStockAsset)  stockAssetParams_[target.raw]  = snap.stockAssetParams;
    if (!snap.materialTags.empty()) materialTags_[target.raw] = snap.materialTags;
    else materialTags_.erase(target.raw);
    if (!snap.curvatureTags.empty()) curvatureTags_[target.raw] = snap.curvatureTags;
    else curvatureTags_.erase(target.raw);
    if (snap.hasQuadPatchTag) quadPatchTags_[target.raw] = snap.quadPatchTag;
    else quadPatchTags_.erase(target.raw);
    if (snap.hasMorphTag) morphTags_[target.raw] = snap.morphTag;
    else morphTags_.erase(target.raw);
    if (snap.hasAuthorData) editor::author::restoreAuthorHistory(authorData_, guids_[sl], snap.authorEnvelope);
    if (!snap.fields.empty()) fields_.restoreOwnerFields(guids_[sl], snap.fields);
    markDirtySlot(sl);
    markCadDirty();
    ++structureRevision_; ++cadStructureRevision_;
    fullGpuUploadPending_ = true;
}

namespace {

editor::convert::ConvertKind toConvertKind(EntityKind k) noexcept {
    using CK = editor::convert::ConvertKind;
    switch (k) {
    case EntityKind::Group:       return CK::Group;
    case EntityKind::Mesh:        return CK::Mesh;
    case EntityKind::Instance:    return CK::Instance;
    case EntityKind::Symmetry:    return CK::Symmetry;
    case EntityKind::Cloner:      return CK::Cloner;
    case EntityKind::Light:       return CK::Light;
    case EntityKind::Camera:      return CK::Camera;
    case EntityKind::Spline:      return CK::Spline;
    case EntityKind::Extrude:     return CK::Extrude;
    case EntityKind::Lathe:       return CK::Lathe;
    case EntityKind::Sweep:       return CK::Sweep;
    case EntityKind::Boolean:     return CK::Boolean;
    case EntityKind::SplinePatch: return CK::SplinePatch;
    case EntityKind::Target:      return CK::Target;
    case EntityKind::Unite:       return CK::Unite;
    case EntityKind::ParamSolid:  return CK::ParamSolid;
    case EntityKind::ParamSpline: return CK::ParamSpline;
    case EntityKind::Plant:       return CK::Plant;
    case EntityKind::StockAsset:  return CK::StockAsset;
    default:                      return CK::Unknown;
    }
}

} // namespace

void SceneStore::buildConvertInputs(std::vector<editor::convert::SceneNode>& outNodes,
                                    std::vector<editor::convert::RefEdge>& outRefs,
                                    std::vector<u32>& outSoloLive) const {
    using namespace editor::convert;
    const u32 n = count();
    outNodes.assign(n, {});
    outRefs.clear();
    outSoloLive.clear();
    for (u32 i = 0u; i < n; ++i) {
        const EntityId eid = entityIds_[i];
        SceneNode sn{};
        sn.parent = parentSlots_[i];
        sn.order  = siblingOrderOf(eid);
        sn.kind   = toConvertKind(kinds_[i]);
        u32 f = 0u;
        if ((flags_[i] & kEntityEnabled) != 0u) f |= kFlagEnabled;
        if (meshIndices_[i] != kInvalidU32) {
            f |= kFlagHasMesh;
            if (canonicalMeshesMut_ && meshIndices_[i] < canonicalMeshesMut_->size() &&
                (*canonicalMeshesMut_)[meshIndices_[i]].hasLocalOrigin()) {
                f |= kFlagHasLocalOrigin;
            }
        }
        if (const auto* sd = splineData(eid); sd && (!sd->cage.segments.empty() || !sd->cage.vertices.empty())) {
            f |= kFlagHasSpline;
        } else if (kinds_[i] == EntityKind::ParamSpline) {
            f |= kFlagHasSpline;
        }
        if (quadPatchTag(eid) != nullptr) f |= kFlagHasQuadPatch;
        if (morphTag(eid) != nullptr || resolveMorphOwner(eid).isValid()) f |= kFlagHasMorphTag;
        if (effectiveObjectError(eid) != nullptr) f |= kFlagHasBuildError;
        if (const auto* ip = instanceParams(eid); ip && !ip->externalFile.empty()) f |= kFlagIsFileInstance;
        sn.flags = f;
        outNodes[i] = sn;

        auto pushRef = [&](Guid128 refG, RefKind rk) {
            if (!refG.isValid()) return;
            const EntityId refE = findByGuid(refG);
            if (!refE.isValid() || !isAlive(refE)) return;
            outRefs.push_back({i, handles_.toDense(refE), rk});
        };
        if (const auto* ip = instanceParams(eid)) pushRef(ip->sourceGuid, RefKind::Instance);
        if (const auto* tp = targetParams(eid))   pushRef(tp->targetGuid, RefKind::Target);
        if (const auto* cp = clonerParams(eid))   pushRef(cp->targetGuid, RefKind::Cloner);
        if (const auto* pt = physicsTag(eid)) {
            for (const Guid128& cg : pt->colliderEntityGuids) pushRef(cg, RefKind::Physics);
        }
    }
    if (solo_.active()) {
        for (const Guid128& sg : solo_.roots()) {
            const EntityId se = findByGuid(sg);
            if (se.isValid() && isAlive(se)) outSoloLive.push_back(handles_.toDense(se));
        }
    }
}

bool SceneStore::applyConvertCleanup(const editor::convert::CleanupPlan& plan,
                                     HistoryEntry* hist,
                                     bool recordUndo) {
    // Resolve all dense slots to stable EntityIds BEFORE any destroyEntity swaps slots!
    struct ResolvedLift {
        EntityId id{};
        EntityId destParent{};
    };
    std::vector<ResolvedLift> lifts;
    lifts.reserve(plan.liftOps.size());
    for (const auto& op : plan.liftOps) {
        if (op.slot >= entityIds_.size()) continue;
        const EntityId dest = (op.destParentSlot != kInvalidU32 && op.destParentSlot < entityIds_.size())
            ? entityIds_[op.destParentSlot] : EntityId::invalid();
        lifts.push_back({entityIds_[op.slot], dest});
    }
    std::vector<EntityId> deleteIds;
    deleteIds.reserve(plan.deleteOrder.size());
    for (u32 s : plan.deleteOrder) {
        if (s < entityIds_.size()) deleteIds.push_back(entityIds_[s]);
    }

    for (const auto& l : lifts) {
        if (!isAlive(l.id)) continue;
        if (l.destParent.isValid() && !isAlive(l.destParent)) continue;
        const u32 slot = handles_.toDense(l.id);
        const Guid128 oldParent = (parentSlots_[slot] != kInvalidU32) ? guids_[parentSlots_[slot]] : Guid128{};
        const Guid128 newParent = l.destParent.isValid() ? guids_[handles_.toDense(l.destParent)] : Guid128{};
        const auto beforeLoc = localTransforms_[slot];
        if (reparentEntity(l.id, l.destParent, true, false) && hist && recordUndo) {
            hist->ops.push_back(HistoryReparentOp{guids_[handles_.toDense(l.id)], oldParent, newParent,
                                                  beforeLoc, localTransforms_[handles_.toDense(l.id)]});
        }
    }

    TransformDeltaEntry freezeDelta{};
    if (freezeTargetsForRemovedEntities(deleteIds, freezeDelta) && !freezeDelta.items.empty()) {
        for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
        if (hist && recordUndo) appendTransformBatch(*hist, freezeDelta, false);
    }

    for (EntityId delId : deleteIds) {
        if (!isAlive(delId)) continue;
        if (hist && recordUndo) {
            HistoryEntityDeleteOp delOp{};
            delOp.snap = snapshotEntity(delId);
            for (EntityId ch : childrenOf(delId)) {
                if (isAlive(ch)) {
                    const u32 cs = handles_.toDense(ch);
                    delOp.detachedChildren.push_back(guids_[cs]);
                    delOp.detachedChildLocals.push_back(localTransforms_[cs]);
                }
            }
            hist->ops.push_back(std::move(delOp));
        }
        destroyEntity(delId, /*freezeTargetOwner=*/false);
    }

    if (plan.soloExited) clearIsolate();
    return true;
}

std::vector<EntityId> SceneStore::bakeGeneratorToEntities(EntityId genId, bool recordUndo) {
    using namespace editor::convert;
    std::vector<EntityId> baked;
    if (!isAlive(genId)) return baked;
    const u32 gSlot = handles_.toDense(genId);
    const EntityKind k = kinds_[gSlot];

    // Helper: fold canonical mesh localOrigin into owner local frame, owner pivot, and surviving direct children
    // via portable editor::convert::bakeLocalOriginFrame. Clones canonical mesh slot so Undo keeps original localOrigin.
    auto bakeMeshOriginIntoSnap = [&](EntityId owner, const EntitySnapshot& before, EntitySnapshot& after,
                                      HistoryEntry& hist) -> bool {
        if (before.meshIndex == kInvalidU32 || !canonicalMeshesMut_ ||
            before.meshIndex >= canonicalMeshesMut_->size() ||
            !(*canonicalMeshesMut_)[before.meshIndex].hasLocalOrigin()) {
            return true;
        }
        const Vec3d origMm = (*canonicalMeshesMut_)[before.meshIndex].localOrigin * 1000.0;
        const auto survivors = childrenOf(owner);
        std::vector<EntityId> aliveChildren;
        std::vector<editor::PackedFrame> childLocalsMm;
        aliveChildren.reserve(survivors.size());
        childLocalsMm.reserve(survivors.size());
        for (EntityId ch : survivors) {
            if (!isAlive(ch)) continue;
            aliveChildren.push_back(ch);
            childLocalsMm.push_back(localTransforms_[handles_.toDense(ch)].packedMm());
        }
        LocalOriginBakeResult res{};
        if (bakeLocalOriginFrame(before.local.packedMm(), before.pivot.packedMm(), origMm, childLocalsMm, res) != Status::Ok) {
            return false;
        }
        TransformDeltaEntry childShiftDelta{};
        for (size_t i = 0u; i < aliveChildren.size(); ++i) {
            const EntityId ch = aliveChildren[i];
            const u32 cs = handles_.toDense(ch);
            const SceneFrame cBefore = localTransforms_[cs];
            const SceneFrame cAfter  = SceneFrame::fromMm(res.childLocalsMm[i]);
            const SceneFrame cPiv    = localPivots_[cs];
            setLocalTransform(ch, cAfter);
            if (recordUndo) {
                childShiftDelta.items.push_back({ch, cBefore, cAfter, cPiv, cPiv, false, guids_[cs]});
            }
        }
        if (recordUndo && !childShiftDelta.items.empty()) {
            appendTransformBatch(hist, childShiftDelta, false);
        }
        CanonicalMesh copy = (*canonicalMeshesMut_)[before.meshIndex];
        copy.localOrigin = {0.0, 0.0, 0.0};
        copy.provenanceId = nextCanonicalMeshProvenanceId();
        const u32 newSlot = static_cast<u32>(canonicalMeshesMut_->size());
        canonicalMeshesMut_->push_back(std::move(copy));
        after.local = SceneFrame::fromMm(res.ownerLocalMm);
        after.pivot = SceneFrame::fromMm(res.ownerPivotMm);
        after.meshIndex = newSlot;
        return true;
    };

    auto pushInPlaceUndoOp = [&](HistoryEntry& hist, Guid128 targetGuid,
                                 const EntitySnapshot& before, EntitySnapshot after) {
        if (!recordUndo) return;
        HistoryCustomOp op{};
        op.approxBytes = sizeof(EntitySnapshot) * 2u + snapshotHeapBytes(before) + snapshotHeapBytes(after) + 128u;
        if (before.meshIndex != kInvalidU32) op.meshLeases.push_back(before.meshIndex);
        if (after.meshIndex != kInvalidU32 && after.meshIndex != before.meshIndex) op.meshLeases.push_back(after.meshIndex);
        auto restore = [targetGuid](SceneStore& self, const EntitySnapshot& snap) {
            if (const EntityId e = self.findByGuid(targetGuid); e.isValid()) {
                self.applyConvertedSnapInPlace(e, snap);
                self.selectSingle(e);
            }
        };
        op.sceneUndoFn = [restore, before](SceneStore& self) { restore(self, before); };
        op.sceneRedoFn = [restore, after = std::move(after)](SceneStore& self) { restore(self, after); };
        hist.ops.push_back(std::move(op));
    };

    // Helper: pre-validate localOrigin bake with ALL post-cleanup surviving direct children
    // (surviving direct children + lifted children targeting ownerSlot) BEFORE any mutation.
    auto preflightBakeMeshOrigin = [&](u32 ownerSlot, const EntitySnapshot& before,
                                       const CleanupPlan& cleanup) -> bool {
        if (before.meshIndex == kInvalidU32 || !canonicalMeshesMut_ ||
            before.meshIndex >= canonicalMeshesMut_->size() ||
            !(*canonicalMeshesMut_)[before.meshIndex].hasLocalOrigin()) {
            return true;
        }
        const Vec3d origMm = (*canonicalMeshesMut_)[before.meshIndex].localOrigin * 1000.0;
        std::vector<u8> delMask(entityIds_.size(), 0u);
        for (u32 ds : cleanup.deleteOrder) {
            if (ds < delMask.size()) delMask[ds] = 1u;
        }
        std::vector<u8> liftedMask(entityIds_.size(), 0u);
        for (const auto& op : cleanup.liftOps) {
            if (op.slot < liftedMask.size()) liftedMask[op.slot] = 1u;
        }
        std::vector<editor::PackedFrame> childLocalsMm;
        for (EntityId ch : childrenOf(entityIds_[ownerSlot])) {
            if (!isAlive(ch)) continue;
            const u32 cs = handles_.toDense(ch);
            if (cs < delMask.size() && (delMask[cs] || liftedMask[cs])) continue;
            childLocalsMm.push_back(localTransforms_[cs].packedMm());
        }
        Mat4d ownerWorldInv{};
        const bool hasInv = Mat4d::tryInverseAffine(worldTransforms_[ownerSlot].metres(), ownerWorldInv);
        for (const auto& op : cleanup.liftOps) {
            if (op.destParentSlot != ownerSlot || op.slot >= entityIds_.size()) continue;
            if (hasInv) {
                const Mat4d repLocal = Mat4d::mulAffine(ownerWorldInv, worldTransforms_[op.slot].metres());
                childLocalsMm.push_back(SceneFrame(repLocal).packedMm());
            } else {
                childLocalsMm.push_back(localTransforms_[op.slot].packedMm());
            }
        }
        LocalOriginBakeResult checkRes{};
        return bakeLocalOriginFrame(before.local.packedMm(), before.pivot.packedMm(), origMm, childLocalsMm, checkRes) == Status::Ok;
    };

    // 1. Parametric Spline -> IN-PLACE editable Spline (preserves approxAngleDeg, pivot, GUID, 1 Undo)
    if (k == EntityKind::ParamSpline) {
        const auto* ps = paramSplineDesc(genId);
        const f64 approxDeg = (ps && std::isfinite(ps->approxAngleDeg) && ps->approxAngleDeg > 0.0)
            ? ps->approxAngleDeg : 10.0;
        const SplineNodeData* sd = splineData(genId);
        SplineCageData bakedCage{};
        if (sd && !sd->cage.vertices.empty()) {
            bakedCage = sd->cage;
        } else if (ps) {
            parametric::generateParamSpline(*ps, bakedCage);
        }
        if (!bakedCage.vertices.empty()) {
            bakedCage.approxAngle = approxDeg;
            for (auto& seg : bakedCage.segments) seg.approxAngle = approxDeg;
            const EntitySnapshot beforeSnap = snapshotEntity(genId);
            const Guid128 targetGuid = guids_[gSlot];

            EntitySnapshot afterSnap = beforeSnap;
            afterSnap.kind = EntityKind::Spline;
            afterSnap.hasParamSpline = false;
            afterSnap.paramSplineDesc = {};
            afterSnap.hasSpline = true;
            afterSnap.splineData = {};
            afterSnap.splineData.cage = std::move(bakedCage);
            afterSnap.splineData.isSurfacePatch = false;
            afterSnap.splineData.approxAngleDeg = approxDeg;
            afterSnap.localSphere = spline_edit::computeCageSphere(afterSnap.splineData.cage);
            afterSnap.meshIndex = kInvalidU32;
            applyConvertedSnapInPlace(genId, afterSnap);

            if (recordUndo) {
                HistoryEntry hist{};
                hist.label = "Make Editable";
                pushInPlaceUndoOp(hist, targetGuid, beforeSnap, std::move(afterSnap));
                commitHistory(std::move(hist));
            }
            baked.push_back(genId);
            setSelection(baked);
            return baked;
        }
    }

    // 2. Parametric Solid / Extrude / Lathe / Sweep -> IN-PLACE SplinePatch + child Spline(s),
    //    and SplinePatch -> IN-PLACE Mesh (full LOD, localOrigin fold, external-ref cleanup)
    const bool profile = k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep;
    const bool toPatch = profile || k == EntityKind::ParamSolid;
    if (toPatch || (k == EntityKind::SplinePatch && meshIndices_[gSlot] != kInvalidU32)) {
        ProfileSurface surface;
        auto& consumed = surface.consumed;
        if (profile) {
            if (!buildGeneratorCage(genId, surface, ProfilePurpose::MakeEditable)) return baked;
        } else if (toPatch) {
            const auto* pd = paramSolidDesc(genId);
            if (!pd || !parametric::generateParamSolidCage(*pd, surface.cage) || surface.cage.vertices.empty()) return baked;
        } else {
            for (EntityId child : childrenOf(genId)) {
                std::vector<SplineCageData> inputs;
                collectSplineCagesInGenSpace(genId, child, inputs);
                if (!inputs.empty()) consumed.push_back(child);
            }
        }

        const EntitySnapshot before = snapshotEntity(genId);
        const Guid128 targetGuid = guids_[gSlot];

        std::vector<SceneNode> cNodes;
        std::vector<RefEdge> cRefs;
        std::vector<u32> cSolo;
        buildConvertInputs(cNodes, cRefs, cSolo);
        std::vector<u32> consumedSlots;
        consumedSlots.reserve(consumed.size());
        for (EntityId c : consumed) {
            if (isAlive(c)) consumedSlots.push_back(handles_.toDense(c));
        }
        const u32 ownerParentSlot = parentSlots_[gSlot];
        CleanupOptions opts{};
        opts.ownerSlot                     = gSlot;
        opts.liftExternalDestSlot          = ownerParentSlot;
        opts.liftNestedDestSlot            = toPatch ? ownerParentSlot : gSlot;
        opts.removeAllDescendants          = false;
        opts.expandConsumedSubtrees        = false;
        opts.liftNonConsumedDirectChildren = toPatch;
        opts.soloActive                    = solo_.active();
        CleanupPlan cleanup{};
        if (planConsumedCleanup(cNodes, cRefs, consumedSlots, cSolo, opts, cleanup) != Status::Ok) return baked;
        if (!toPatch && !preflightBakeMeshOrigin(gSlot, before, cleanup)) return baked;

        HistoryEntry hist{};
        hist.label = "Make Editable";
        applyConvertCleanup(cleanup, &hist, recordUndo);

        EntitySnapshot after = before;
        after.kind = toPatch ? EntityKind::SplinePatch : EntityKind::Mesh;
        after.hasExtrude = after.hasLathe = after.hasSweep = false;
        after.hasSplinePatch = toPatch;
        after.hasSpline = after.hasParamSolid = false;
        after.splinePatchParams = {};
        after.splineData = {};
        if (!toPatch && !bakeMeshOriginIntoSnap(genId, before, after, hist)) return baked;

        applyConvertedSnapInPlace(genId, after);
        pushInPlaceUndoOp(hist, targetGuid, before, std::move(after));
        if (toPatch) {
            const f64 solidApproxDeg = (k == EntityKind::ParamSolid && before.hasParamSolid)
                ? before.paramSolidDesc.approxAngleDeg : 10.0;
            if (surface.sources.empty()) surface.sources.push_back(std::move(surface.cage));
            for (auto& cage : surface.sources) {
                EntityCreateDesc child{};
                child.kind = EntityKind::Spline;
                child.name = "Spline";
                child.parent = genId;
                child.splineData.approxAngleDeg = solidApproxDeg;
                if (k == EntityKind::ParamSolid) {
                    cage.approxAngle = solidApproxDeg;
                    for (auto& seg : cage.segments) seg.approxAngle = solidApproxDeg;
                }
                child.localSphere = spline_edit::computeCageSphere(cage);
                child.splineData.cage = std::move(cage);
                const auto id = createEntity(child);
                if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(id)});
            }
        }
        if (recordUndo) commitHistory(std::move(hist));
        baked.push_back(genId);
        setSelection(baked);
        return baked;
    }

    // Helper for baked child mesh occurrences (Cloner / Symmetry / Group)
    auto setBakedMesh = [&](EntityCreateDesc& md, const EvaluatedOccurrence& occ) {
        const Vec3d origM = (occ.meshIndex != kInvalidU32 && canonicalMeshesMut_ &&
                             occ.meshIndex < canonicalMeshesMut_->size())
                                ? (*canonicalMeshesMut_)[occ.meshIndex].localOrigin
                                : Vec3d{0.0, 0.0, 0.0};
        const bool hasOrig = (origM.x != 0.0 || origM.y != 0.0 || origM.z != 0.0);
        if (hasOrig) {
            LocalOriginBakeResult origRes{};
            if (bakeLocalOriginFrame(kIdentityPackedFrame, md.pivot.packedMm(), origM * 1000.0, {}, origRes) == Status::Ok) {
                md.pivot = SceneFrame::fromMm(origRes.ownerPivotMm);
            }
        }
        md.meshIndex = cloneMeshIndex(occ.meshIndex);
        if (hasOrig && md.meshIndex != kInvalidU32 && canonicalMeshesMut_ && md.meshIndex < canonicalMeshesMut_->size()) {
            if (md.meshIndex == occ.meshIndex) {
                CanonicalMesh copy = (*canonicalMeshesMut_)[occ.meshIndex];
                copy.localOrigin = {0.0, 0.0, 0.0};
                copy.provenanceId = nextCanonicalMeshProvenanceId();
                md.meshIndex = static_cast<u32>(canonicalMeshesMut_->size());
                canonicalMeshesMut_->push_back(std::move(copy));
            } else {
                (*canonicalMeshesMut_)[md.meshIndex].localOrigin = {0.0, 0.0, 0.0};
            }
        }
        md.materialId  = occ.materialId;
        md.localSphere = occ.localSphere;
        md.colorRgba8  = occ.colorRgba8;
        md.roughness8  = occ.roughness8;
        md.metallic8   = occ.metallic8;
        md.matType     = occ.matType;
        md.flags       = kEntityVisible | kEntityEnabled;
    };

    // 3. Boolean -> IN-PLACE editable Mesh (3D) or editable Spline (2D planar) in 1 Undo!
    if (k == EntityKind::Boolean) {
        const SplineNodeData* boolSpline = splineData(genId);
        const bool isPlanarSplineBool = (meshIndices_[gSlot] == kInvalidU32 && boolSpline && !boolSpline->cage.segments.empty());
        const bool isSolidMeshBool    = (meshIndices_[gSlot] != kInvalidU32);
        if (isPlanarSplineBool || isSolidMeshBool) {
            const EntitySnapshot before = snapshotEntity(genId);
            const Guid128 targetGuid = guids_[gSlot];
            std::vector<SceneNode> cNodes;
            std::vector<RefEdge> cRefs;
            std::vector<u32> cSolo;
            buildConvertInputs(cNodes, cRefs, cSolo);
            CleanupOptions opts{};
            opts.ownerSlot            = gSlot;
            opts.liftExternalDestSlot = parentSlots_[gSlot];
            opts.liftNestedDestSlot   = gSlot;
            opts.removeAllDescendants = true;
            opts.soloActive           = solo_.active();
            CleanupPlan cleanup{};
            if (planConsumedCleanup(cNodes, cRefs, {}, cSolo, opts, cleanup) != Status::Ok) return baked;
            if (isSolidMeshBool && !preflightBakeMeshOrigin(gSlot, before, cleanup)) return baked;

            HistoryEntry hist{};
            hist.label = "Make Editable";
            applyConvertCleanup(cleanup, &hist, recordUndo);

            EntitySnapshot after = before;
            after.hasBoolean = false;
            after.booleanParams = {};
            if (isPlanarSplineBool) {
                after.kind = EntityKind::Spline;
                after.hasSpline = true;
                after.splineData = *boolSpline;
                after.meshIndex = kInvalidU32;
            } else {
                after.kind = EntityKind::Mesh;
                after.hasSpline = false;
                after.splineData = {};
                const u32 origSlotMi = before.meshIndex;
                if (origSlotMi != kInvalidU32 && canonicalMeshesMut_ &&
                    origSlotMi < canonicalMeshesMut_->size() &&
                    (*canonicalMeshesMut_)[origSlotMi].hasLocalOrigin()) {
                    if (!bakeMeshOriginIntoSnap(genId, before, after, hist)) return baked;
                } else {
                    after.meshIndex = cloneMeshIndex(origSlotMi);
                }
                if (canonicalMeshesMut_ && after.meshIndex < canonicalMeshesMut_->size()) {
                    const CanonicalMesh& bm = (*canonicalMeshesMut_)[after.meshIndex];
                    const size_t tc = bm.indices.size() / 3u;
                    if (!bm.materialPalette.empty() && bm.triMaterialIds.size() == tc) {
                        auto slotFaces = bm.facesByMaterial();
                        std::vector<MaterialFaceTag> bakedTags;
                        const u32 maskBytes = std::max<u32>(1u, static_cast<u32>((tc + 7u) / 8u));
                        for (size_t pi = 0; pi < bm.materialPalette.size(); ++pi) {
                            auto& fl = slotFaces[pi];
                            if (fl.empty()) continue;
                            MaterialFaceTag tag{};
                            tag.tagUid = allocateFreshGuid();
                            tag.materialId = bm.materialPalette[pi];
                            tag.faceIndices = std::move(fl);
                            tag.authoredFaceMaskBytes = maskBytes;
                            bakedTags.push_back(std::move(tag));
                        }
                        if (!bakedTags.empty()) after.materialTags = std::move(bakedTags);
                    }
                }
            }
            applyConvertedSnapInPlace(genId, after);
            pushInPlaceUndoOp(hist, targetGuid, before, std::move(after));
            if (recordUndo) commitHistory(std::move(hist));
            baked.push_back(genId);
            setSelection(baked);
            return baked;
        }
    }

    // 4. Unite -> IN-PLACE editable Mesh keeping owner GUID (matches PWA toEditable + bakeUniteOrigin, 1 Undo!)
    if (k == EntityKind::Unite && meshIndices_[gSlot] != kInvalidU32) {
        const EntitySnapshot before = snapshotEntity(genId);
        const Guid128 targetGuid = guids_[gSlot];
        // Collect consumed Unite operands & emptied Groups iteratively (matches PWA uniteBakeSources).
        std::unordered_set<u32> uniteConsumedSet;
        std::vector<u32> uniteConsumedSlots;
        struct UVisit { EntityId id; bool input; bool expanded; };
        std::vector<UVisit> uStack;
        for (EntityId ch : childrenOf(genId)) uStack.push_back({ch, false, false});
        while (!uStack.empty()) {
            auto top = uStack.back();
            uStack.pop_back();
            if (!isAlive(top.id)) continue;
            const u32 cs = handles_.toDense(top.id);
            const EntityKind ck = kinds_[cs];
            const bool isOperandKind = (ck == EntityKind::Mesh || ck == EntityKind::ParamSolid ||
                ck == EntityKind::Extrude || ck == EntityKind::Lathe || ck == EntityKind::Sweep ||
                ck == EntityKind::SplinePatch || ck == EntityKind::Boolean || ck == EntityKind::Unite ||
                ck == EntityKind::Plant || ck == EntityKind::StockAsset ||
                ck == EntityKind::Instance || ck == EntityKind::Cloner || ck == EntityKind::Symmetry ||
                (ck == EntityKind::Spline && meshIndices_[cs] != kInvalidU32));
            const bool isOperand = (meshIndices_[cs] != kInvalidU32) ||
                ((flags_[cs] & kEntityEnabled) != 0u && isOperandKind) ||
                (top.input && (isOperandKind || ck == EntityKind::Spline || ck == EntityKind::ParamSpline));
            const bool childrenAreInputs = isOperand && (ck == EntityKind::Extrude || ck == EntityKind::Lathe ||
                ck == EntityKind::Sweep || ck == EntityKind::SplinePatch || ck == EntityKind::Boolean ||
                ck == EntityKind::Unite || ck == EntityKind::Instance || ck == EntityKind::Cloner ||
                ck == EntityKind::Symmetry);
            if (!top.expanded) {
                uStack.push_back({top.id, top.input, true});
                for (EntityId ch : childrenOf(top.id)) {
                    uStack.push_back({ch, childrenAreInputs || (top.input && ck == EntityKind::Group), false});
                }
            } else {
                const auto kids = childrenOf(top.id);
                bool allKidsRemoved = !kids.empty();
                for (EntityId ch : kids) {
                    if (!uniteConsumedSet.contains(ch.raw)) { allKidsRemoved = false; break; }
                }
                if (isOperand || (ck == EntityKind::Group && allKidsRemoved)) {
                    if (uniteConsumedSet.insert(top.id.raw).second) uniteConsumedSlots.push_back(cs);
                }
            }
        }

        std::vector<SceneNode> cNodes;
        std::vector<RefEdge> cRefs;
        std::vector<u32> cSolo;
        buildConvertInputs(cNodes, cRefs, cSolo);
        CleanupOptions opts{};
        opts.ownerSlot            = gSlot;
        opts.liftExternalDestSlot = parentSlots_[gSlot];
        opts.liftNestedDestSlot   = gSlot;
        opts.removeAllDescendants = false;
        opts.expandConsumedSubtrees = false;
        opts.soloActive           = solo_.active();
        CleanupPlan cleanup{};
        if (planConsumedCleanup(cNodes, cRefs, uniteConsumedSlots, cSolo, opts, cleanup) != Status::Ok) return baked;
        if (!preflightBakeMeshOrigin(gSlot, before, cleanup)) return baked;

        HistoryEntry hist{};
        hist.label = "Make Editable";
        applyConvertCleanup(cleanup, &hist, recordUndo);

        EntitySnapshot after = before;
        after.kind = EntityKind::Mesh;
        after.hasUnite = false;
        after.uniteParams = {};
        if (canonicalMeshesMut_ && before.meshIndex < canonicalMeshesMut_->size() &&
            (*canonicalMeshesMut_)[before.meshIndex].hasLocalOrigin()) {
            if (!bakeMeshOriginIntoSnap(genId, before, after, hist)) return baked;
        } else {
            after.meshIndex = cloneMeshIndex(before.meshIndex);
        }
        applyConvertedSnapInPlace(genId, after);
        pushInPlaceUndoOp(hist, targetGuid, before, std::move(after));
        if (recordUndo) commitHistory(std::move(hist));
        baked.push_back(genId);
        setSelection(baked);
        return baked;
    }

    // 5. StockAsset & Plant -> IN-PLACE editable Mesh keeping owner GUID & mount pivot (matches PWA bakeLibrary, 1 Undo!)
    if (k == EntityKind::StockAsset || k == EntityKind::Plant) {
        const EntitySnapshot before = snapshotEntity(genId);
        const Guid128 targetGuid = guids_[gSlot];
        if (k == EntityKind::StockAsset && meshIndices_[gSlot] == kInvalidU32) {
            // UI multi-child StockAsset hierarchy: combine descendant meshes into genId IN-PLACE!
            std::vector<EvaluatedOccurrence> occs;
            for (EntityId ch : childrenOf(genId)) {
                collectSubtreeMeshes(ch, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled, occs, nullptr, false, true, true);
            }
            if (occs.empty() || !canonicalMeshesMut_) return baked;
            Mat4d invGenW{};
            if (!Mat4d::tryInverseAffine(worldTransforms_[gSlot].metres(), invGenW)) return baked;
            std::vector<mesh_edit::ConnectSource> srcs;
            srcs.reserve(occs.size());
            for (const auto& occ : occs) {
                if (occ.meshIndex < canonicalMeshesMut_->size() && !(*canonicalMeshesMut_)[occ.meshIndex].indices.empty()) {
                    srcs.push_back({&(*canonicalMeshesMut_)[occ.meshIndex], Mat4d::mulAffine(invGenW, occ.world), occ.materialId});
                }
            }
            if (srcs.empty()) return baked;
            CanonicalMesh combined{};
            if (!mesh_edit::connectMeshes(srcs, combined)) return baked;
            combined.name = names_[gSlot].empty() ? "Stock" : names_[gSlot];
            const u32 newMi = static_cast<u32>(canonicalMeshesMut_->size());
            const BoundingSphere4f sph = combined.sphere;
            canonicalMeshesMut_->push_back(std::move(combined));

            std::vector<SceneNode> cNodes;
            std::vector<RefEdge> cRefs;
            std::vector<u32> cSolo;
            buildConvertInputs(cNodes, cRefs, cSolo);
            CleanupOptions opts{};
            opts.ownerSlot            = gSlot;
            opts.liftExternalDestSlot = parentSlots_[gSlot];
            opts.liftNestedDestSlot   = gSlot;
            opts.removeAllDescendants = true;
            opts.soloActive           = solo_.active();
            CleanupPlan cleanup{};
            if (planConsumedCleanup(cNodes, cRefs, {}, cSolo, opts, cleanup) != Status::Ok) return baked;

            HistoryEntry hist{};
            hist.label = "Make Editable";
            applyConvertCleanup(cleanup, &hist, recordUndo);

            EntitySnapshot after = before;
            after.kind = EntityKind::Mesh;
            after.hasStockAsset = false;
            after.stockAssetParams = {};
            after.meshIndex = newMi;
            after.localSphere = sph;
            applyConvertedSnapInPlace(genId, after);
            pushInPlaceUndoOp(hist, targetGuid, before, std::move(after));
            if (recordUndo) commitHistory(std::move(hist));
            baked.push_back(genId);
            setSelection(baked);
            return baked;
        }
        if (meshIndices_[gSlot] != kInvalidU32 || k == EntityKind::Plant) {
            HistoryEntry hist{};
            hist.label = "Make Editable";
            EntitySnapshot after = before;
            after.kind = EntityKind::Mesh;
            after.hasPlant = false;
            after.hasPlantMatBinding = false;
            after.plantParams = {};
            after.plantMatBinding = {};
            after.hasStockAsset = false;
            after.stockAssetParams = {};
            if (before.meshIndex != kInvalidU32) {
                if (canonicalMeshesMut_ && before.meshIndex < canonicalMeshesMut_->size() &&
                    (*canonicalMeshesMut_)[before.meshIndex].hasLocalOrigin()) {
                    if (!bakeMeshOriginIntoSnap(genId, before, after, hist)) return baked;
                } else {
                    after.meshIndex = cloneMeshIndex(before.meshIndex);
                }
            }
            applyConvertedSnapInPlace(genId, after);
            pushInPlaceUndoOp(hist, targetGuid, before, std::move(after));
            if (recordUndo) commitHistory(std::move(hist));
            baked.push_back(genId);
            setSelection(baked);
            return baked;
        }
    }

    // 6. Legacy fallback for Spline with generated mesh (in-place -> Mesh)
    if (k == EntityKind::Spline && meshIndices_[gSlot] != kInvalidU32) {
        const EntitySnapshot before = snapshotEntity(genId);
        const Guid128 targetGuid = guids_[gSlot];
        HistoryEntry hist{};
        hist.label = "Make Editable";
        EntitySnapshot after = before;
        after.kind = EntityKind::Mesh;
        after.hasSpline = false;
        after.splineData = {};
        if (!bakeMeshOriginIntoSnap(genId, before, after, hist)) return baked;
        applyConvertedSnapInPlace(genId, after);
        pushInPlaceUndoOp(hist, targetGuid, before, std::move(after));
        if (recordUndo) commitHistory(std::move(hist));
        baked.push_back(genId);
        setSelection(baked);
        return baked;
    }

    if (k != EntityKind::Instance && k != EntityKind::Symmetry && k != EntityKind::Cloner && k != EntityKind::Group) {
        return baked;
    }

    // 7. Internal Instance -> IN-PLACE Group with complete independent authored source hierarchy
    if (k == EntityKind::Instance) {
        if (const auto* ip = instanceParams(genId); ip && ip->sourceGuid.isValid()) {
            const EntityId src = findByGuid(ip->sourceGuid);
            if (src.isValid() && src != genId && !isAncestorOf(src, genId)) {
                Mat4d rootLocal{};
                if (!InstanceParams::localizeFrame(localPivots_[handles_.toDense(src)].millimetres(), rootLocal)) return baked;
                const auto srcTree = subtreeOf(src);
                if (!srcTree.empty()) {
                    AuthorTransfer author;
                    auto& remap = author.owners;
                    remap.reserve(srcTree.size());
                    std::vector<EntitySnapshot> snaps;
                    snaps.reserve(srcTree.size());
                    for (EntityId sid : srcTree) {
                        EntitySnapshot sn = snapshotEntity(sid);
                        remap.emplace(sn.guid, allocateFreshGuid());
                        snaps.push_back(std::move(sn));
                    }

                    const auto incoming = AuthorTransfer::reachable(*this, snaps);
                    if (author.prepare(*this, editor::author::authorEnvelopeValue(incoming), snaps).code) return baked;
                    const auto placement = guids_[gSlot];
                    const u32 ownMat = effectiveMaterialId(genId);

                    HistoryEntry hist{};
                    hist.label = "Make Editable";
                    EntityId clonedRoot = EntityId::invalid();

                    auto cameras = cameraTransfer();
                    for (size_t si = 0; si < snaps.size(); ++si) {
                        auto& copy = snaps[si];
                        copy.guid = remap[copy.guid];
                        copy.siblingOrder = kInvalidSiblingOrder;
                        if (si == 0) {
                            copy.parentGuid = placement;
                            copy.local = SceneFrame::fromMm(rootLocal);
                            copy.flags |= kEntityVisible;
                        } else if (auto it = remap.find(copy.parentGuid); it != remap.end()) {
                            copy.parentGuid = it->second;
                        }
                        if (copy.hasInstance && copy.instanceParams.sourceGuid.isValid()) {
                            if (auto it = remap.find(copy.instanceParams.sourceGuid); it != remap.end()) {
                                copy.instanceParams.sourceGuid = it->second;
                            }
                        }
                        if (copy.hasCloner && copy.clonerParams.targetGuid.isValid()) {
                            if (auto it = remap.find(copy.clonerParams.targetGuid); it != remap.end()) {
                                copy.clonerParams.targetGuid = it->second;
                            }
                        }
                        if (copy.hasTarget && copy.targetParams.targetGuid.isValid()) {
                            if (auto it = remap.find(copy.targetParams.targetGuid); it != remap.end()) {
                                copy.targetParams.targetGuid = it->second;
                            }
                        }
                        if (copy.hasPhysicsTag) {
                            for (auto& cg : copy.physicsTag.colliderEntityGuids) {
                                if (auto it = remap.find(cg); it != remap.end()) cg = it->second;
                            }
                        }
                        for (auto& tg : copy.materialTags) tg.tagUid = allocateFreshGuid();
                        if (copy.hasMorphTag && !copy.morphTag.uid.empty()) {
                            copy.morphTag.uid = allocateFreshGuid().toHex();
                        }
                        if (copy.kind == EntityKind::Mesh && copy.meshIndex != kInvalidU32) {
                            const u32 clonedIdx = cloneMeshIndex(copy.meshIndex);
                            if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
                        }
                        if (ownMat != kInvalidU32) {
                            copy.materialId = (si == 0) ? ownMat : kInvalidU32;
                            copy.materialTags.clear();
                            if (canonicalMeshesMut_ && copy.meshIndex < canonicalMeshesMut_->size()) {
                                auto& cm = (*canonicalMeshesMut_)[copy.meshIndex];
                                cm.triMaterialIds.clear();
                                cm.materialPalette.clear();
                            }
                        }
                        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
                        if (copy.kind == EntityKind::Camera)
                            copy.flags = cameras.admit(copy.flags, kEntityEnabled);
                        const EntityId nid = restoreEntitySnapshot(copy);
                        if (nid.isValid()) {
                            if (si == 0) clonedRoot = nid;
                            if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(nid)});
                        }
                    }

                    if (clonedRoot.isValid()) {
                        baked.push_back(clonedRoot);
                        auto* history = recordUndo ? &hist : nullptr;
                        author.publishRoot(*this, history);
                        finishInstanceLocalization(genId, history);
                        if (recordUndo) commitHistory(std::move(hist));
                        return baked;
                    }
                }
            }
        }
        return baked;
    }

    // 8. Group / Cloner / Symmetry -> IN-PLACE Group of editable evaluated meshes AND curves!
    // Evaluate Cloner/Symmetry occurrences FIRST so lastGeneratorErrors_ reflects live params
    // (not a stale error cleared by a recent setClonerParams/setSymmetryParams call).
    std::vector<EvaluatedOccurrence> occs;
    if (k == EntityKind::Group) {
        for (EntityId ch : childrenOf(genId)) {
            collectSubtreeMeshes(ch, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled, occs, nullptr, false, true, true);
        }
    } else {
        if (!collectGeneratorOccurrencesFor(genId, occs, true)) return baked;
    }

    std::vector<SceneNode> cNodes;
    std::vector<RefEdge> cRefs;
    std::vector<u32> cSolo;
    buildConvertInputs(cNodes, cRefs, cSolo);
    CleanupOptions cleanOpts{};
    cleanOpts.ownerSlot            = gSlot;
    cleanOpts.liftExternalDestSlot = parentSlots_[gSlot];
    cleanOpts.liftNestedDestSlot   = gSlot;
    cleanOpts.removeAllDescendants = true;
    cleanOpts.soloActive           = solo_.active();
    ConvertPlan cPlan{};
    if (planConvert(cNodes, cRefs, gSlot, {}, cSolo, cleanOpts, false, cPlan) != Status::Ok ||
        cPlan.action != ConvertAction::BakeReplicaGroup) {
        return baked;
    }

    // Also collect bare curve occurrences (Spline / ParamSpline without generated mesh) under Group/Symmetry
    // so curve children are preserved alongside meshes (matching PWA bakeCloner).
    struct BakedCurveOcc {
        std::string    name;
        Mat4d          localMetres = Mat4d::identity();
        SceneFrame     pivot{};
        SplineCageData cage{};
        f64            approxDeg = 10.0;
    };
    std::vector<BakedCurveOcc> curveOccs;
    const Mat4d genWorld = worldTransforms_[gSlot].metres();
    Mat4d invGenW{};
    if (!Mat4d::tryInverseAffine(genWorld, invGenW)) return baked;
    if (k == EntityKind::Group || k == EntityKind::Symmetry) {
        std::vector<Mat4d> mirrors;
        mirrors.push_back(Mat4d::identity());
        if (k == EntityKind::Symmetry) {
            if (const auto* sp = symmetryParams(genId)) {
                const bool axes[3] = {sp->axisX, sp->axisY, sp->axisZ};
                for (int a = 0; a < 3; ++a) {
                    if (!axes[a]) continue;
                    Mat4d refl = Mat4d::identity();
                    refl.m[a * 5] = -1.0;
                    std::vector<Mat4d> expanded;
                    expanded.reserve(mirrors.size() * 2u);
                    for (const auto& m : mirrors) {
                        expanded.push_back(m);
                        expanded.push_back(Mat4d::mulAffine(refl, m));
                    }
                    mirrors = std::move(expanded);
                }
            }
        }
        std::vector<EntityId> cStack;
        for (EntityId ch : childrenOf(genId)) cStack.push_back(ch);
        std::reverse(cStack.begin(), cStack.end());
        while (!cStack.empty()) {
            const EntityId cur = cStack.back();
            cStack.pop_back();
            if (!isAlive(cur)) continue;
            const u32 cs = handles_.toDense(cur);
            if ((flags_[cs] & kEntityEnabled) == 0u) continue;
            const EntityKind ck = kinds_[cs];
            if (ck == EntityKind::Spline || ck == EntityKind::ParamSpline) {
                if (meshIndices_[cs] != kInvalidU32) continue;
                SplineCageData cage{};
                f64 approxDeg = 10.0;
                if (const auto* sd = splineData(cur); sd && !sd->cage.vertices.empty()) {
                    cage = sd->cage;
                    approxDeg = sd->approxAngleDeg;
                } else if (const auto* ps = paramSplineDesc(cur)) {
                    parametric::generateParamSpline(*ps, cage);
                    approxDeg = ps->approxAngleDeg;
                }
                if (!cage.vertices.empty()) {
                    const Mat4d relM = Mat4d::mulAffine(invGenW, worldTransforms_[cs].metres());
                    for (const auto& mir : mirrors) {
                        curveOccs.push_back({names_[cs], Mat4d::mulAffine(mir, relM), localPivots_[cs], cage, approxDeg});
                    }
                }
            } else if (ck == EntityKind::Group) {
                auto kids = childrenOf(cur);
                std::reverse(kids.begin(), kids.end());
                for (EntityId ch : kids) cStack.push_back(ch);
            }
        }
    }

    if (k != EntityKind::Group && occs.empty() && curveOccs.empty()) return baked;
    const size_t totalCreated = occs.size() + curveOccs.size();
    if (totalCreated > ExpansionBudget::available() / (sizeof(EntitySnapshot) + 256u)) {
        return baked;
    }

    struct SourceMeta {
        std::string name;
        SceneFrame pivot{};
        std::vector<MaterialFaceTag> matTags;
    };
    std::vector<SourceMeta> srcMeta;
    srcMeta.reserve(occs.size());
    for (const auto& occ : occs) {
        SourceMeta sm{};
        if (isAlive(occ.sourceId)) {
            const u32 ss = handles_.toDense(occ.sourceId);
            sm.name = names_[ss];
            sm.pivot = localPivots_[ss];
            if (auto it = materialTags_.find(occ.sourceId.raw); it != materialTags_.end()) {
                sm.matTags = it->second;
            }
        }
        srcMeta.push_back(std::move(sm));
    }

    const EntitySnapshot before = snapshotEntity(genId);
    const Guid128 targetGuid = guids_[gSlot];

    HistoryEntry hist{};
    hist.label = "Make Editable";
    applyConvertCleanup(cPlan.cleanup, &hist, recordUndo);

    EntitySnapshot after = before;
    after.kind = EntityKind::Group;
    after.hasCloner = false;
    after.hasSymmetry = false;
    after.clonerParams = {};
    after.symmetryParams = {};
    after.flags |= kEntityEnabled;
    after.meshIndex = kInvalidU32;
    applyConvertedSnapInPlace(genId, after);
    lastGeneratorErrors_.erase(genId.raw);
    pushInPlaceUndoOp(hist, targetGuid, before, std::move(after));

    size_t childCounter = 0u;
    for (size_t i = 0; i < occs.size(); ++i) {
        const auto& occ = occs[i];
        const auto& sm = srcMeta[i];
        EntityCreateDesc md{};
        md.name        = (sm.name.empty() ? std::string("Object") : sm.name) + " " + std::to_string(++childCounter);
        md.kind        = EntityKind::Mesh;
        md.parent      = genId;
        md.local       = Mat4d::mulAffine(invGenW, occ.world);
        md.pivot       = sm.pivot;
        setBakedMesh(md, occ);
        const EntityId eid = createEntity(md);
        if (occ.overrideMeshMaterialMasks) {
            if (canonicalMeshesMut_ && md.meshIndex < canonicalMeshesMut_->size()) {
                auto& cm = (*canonicalMeshesMut_)[md.meshIndex];
                cm.triMaterialIds.clear();
                cm.materialPalette.clear();
            }
        } else if (!sm.matTags.empty()) {
            auto copiedTags = sm.matTags;
            for (auto& tg : copiedTags) tg.tagUid = allocateFreshGuid();
            materialTags_[eid.raw] = std::move(copiedTags);
        }
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});
    }
    for (auto& co : curveOccs) {
        EntityCreateDesc cd{};
        cd.name        = (co.name.empty() ? std::string("Spline") : co.name) + " " + std::to_string(++childCounter);
        cd.kind        = EntityKind::Spline;
        cd.parent      = genId;
        cd.local       = co.localMetres;
        cd.pivot       = co.pivot;
        cd.flags       = kEntityVisible | kEntityEnabled;
        cd.splineData.cage           = std::move(co.cage);
        cd.splineData.isSurfacePatch = false;
        cd.splineData.approxAngleDeg = co.approxDeg;
        cd.localSphere = spline_edit::computeCageSphere(cd.splineData.cage);
        const EntityId eid = createEntity(cd);
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});
    }

    baked.push_back(genId);
    if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
    setSelection(baked);
    return baked;
}

bool SceneStore::convertMeshEntityToSplinePatchInPlace(EntityId meshId,
                                                       SplineCageData&& cage,
                                                       std::vector<CanonicalMesh>& meshes,
                                                       bool recordUndo) {
    const u32 slot = handles_.toDense(meshId);
    if (slot == kInvalidU32 || kinds_[slot] != EntityKind::Mesh) return false;
    const u32 mi = meshIndices_[slot];
    if (mi >= meshes.size()) return false;

    const EntitySnapshot beforeSnap = snapshotEntity(meshId);
    const CanonicalMesh beforeMesh  = meshes[mi];
    const Guid128 ownerGuid         = guids_[slot];
    const bool miShared             = isMeshSlotShared(meshId, mi, true);
    u32 workMi = mi;
    if (miShared) {
        workMi = static_cast<u32>(meshes.size());
        meshes.push_back(meshes[mi]);
        assignMeshIndexSlot(slot, workMi);
    }

    EntityCreateDesc childDesc{};
    childDesc.name                      = names_[slot] + " Spline";
    childDesc.kind                      = EntityKind::Spline;
    childDesc.parent                    = meshId;
    childDesc.local                     = Mat4d::identity();
    childDesc.pivot                     = Mat4d::identity();
    childDesc.flags                     = kEntityVisible | kEntityEnabled;
    childDesc.splineData.cage           = std::move(cage);
    childDesc.splineData.isSurfacePatch = false;
    childDesc.splineData.approxAngleDeg = 10.0;
    childDesc.localSphere               = spline_edit::computeCageSphere(childDesc.splineData.cage);
    const EntityId childId              = createEntity(childDesc);
    const EntitySnapshot childSnap      = snapshotEntity(childId);
    const Guid128 childGuid             = childSnap.guid;

    EntitySnapshot afterSnap = beforeSnap;
    afterSnap.kind              = EntityKind::SplinePatch;
    afterSnap.meshIndex         = workMi;
    afterSnap.hasSpline         = false;
    afterSnap.splineData        = SplineNodeData{};
    afterSnap.hasSplinePatch    = true;
    afterSnap.splinePatchParams = SplinePatchParams{};
    afterSnap.hasMorphTag       = false;
    afterSnap.morphTag          = MorphTag{};
    afterSnap.curvatureTags.clear();
    applyConvertedSnapInPlace(meshId, afterSnap);

    markCadDirty();
    std::vector<u32> reb;
    evaluateCadGenerators(meshes, reb);
    selectSingle(meshId);

    const u32 afterMi = meshIndices_[handles_.toDense(meshId)];
    afterSnap.meshIndex = afterMi;
    if (recordUndo) {
        const CanonicalMesh afterMesh = (afterMi < meshes.size()) ? meshes[afterMi] : CanonicalMesh{};
        const u32 undoMi = miShared ? workMi : mi;
        EntitySnapshot undoSnap = beforeSnap;
        undoSnap.meshIndex = undoMi;
        HistoryEntry he{};
        he.label = "To Spline Patch";
        HistoryCustomOp op{};
        op.approxBytes = sizeof(EntitySnapshot) * 3u +
                         canonicalMeshHeapBytes(beforeMesh) + canonicalMeshHeapBytes(afterMesh) + 1024u;
        op.meshLeases.push_back(mi);
        if (workMi != mi) op.meshLeases.push_back(workMi);
        if (afterMi != mi && afterMi != workMi && afterMi != kInvalidU32) op.meshLeases.push_back(afterMi);
        op.sceneUndoFn = [&meshes, ownerGuid, childGuid, undoMi, undoSnap, beforeMesh](SceneStore& self) {
            if (EntityId ch = self.findByGuid(childGuid); ch.isValid() && self.isAlive(ch)) {
                self.destroyEntity(ch);
            }
            if (undoMi < meshes.size()) meshes[undoMi] = beforeMesh;
            if (EntityId eid = self.findByGuid(ownerGuid); eid.isValid() && self.isAlive(eid)) {
                self.applyConvertedSnapInPlace(eid, undoSnap);
                if (undoMi < meshes.size()) self.setMeshIndex(eid, undoMi, meshes[undoMi].sphere);
                self.selectSingle(eid);
            }
        };
        op.sceneRedoFn = [&meshes, ownerGuid, childSnap, afterMi, afterSnap, afterMesh](SceneStore& self) {
            if (!self.findByGuid(childSnap.guid).isValid()) {
                self.restoreEntitySnapshot(childSnap);
            }
            if (afterMi < meshes.size()) meshes[afterMi] = afterMesh;
            if (EntityId eid = self.findByGuid(ownerGuid); eid.isValid() && self.isAlive(eid)) {
                self.applyConvertedSnapInPlace(eid, afterSnap);
                if (afterMi < meshes.size()) self.setMeshIndex(eid, afterMi, meshes[afterMi].sphere);
                self.markCadDirty();
                self.selectSingle(eid);
            }
        };
        he.ops.push_back(std::move(op));
        commitHistory(std::move(he));
    }
    return true;
}

bool SceneStore::bakeQuadPatchTagToSplinePatchWithUndo(EntityId id,
                                                       SplineCageData&& bakedCage,
                                                       u32 subdiv,
                                                       std::vector<CanonicalMesh>& meshes,
                                                       bool recordUndo) {
    if (!isAlive(id)) return false;
    const u32 slot = handles_.toDense(id);
    const QuadPatchTag* qt = quadPatchTag(id);
    if (!qt) return false;
    const u32 mIdx = meshIndices_[slot];
    if (mIdx >= meshes.size()) return false;

    const EntitySnapshot beforeSnap = snapshotEntity(id);
    const CanonicalMesh beforeMesh  = meshes[mIdx];
    const Guid128 ownerGuid         = guids_[slot];
    const bool mIdxShared           = isMeshSlotShared(id, mIdx, true);
    u32 undoMi = mIdx;
    if (mIdxShared) {
        undoMi = static_cast<u32>(meshes.size());
        meshes.push_back(beforeMesh);
    } else if (qt->hasSourceBackup && qt->sourceBackup) {
        meshes[mIdx] = *qt->sourceBackup;
    }

    EntitySnapshot afterSnap = beforeSnap;
    afterSnap.kind                            = EntityKind::SplinePatch;
    afterSnap.meshIndex                       = kInvalidU32;
    afterSnap.hasQuadPatchTag                 = false;
    afterSnap.quadPatchTag                    = QuadPatchTag{};
    afterSnap.hasMorphTag                     = false;
    afterSnap.morphTag                        = MorphTag{};
    afterSnap.curvatureTags.clear();
    afterSnap.hasSpline                       = true;
    afterSnap.splineData                      = SplineNodeData{};
    afterSnap.splineData.cage                 = std::move(bakedCage);
    afterSnap.splineData.isSurfacePatch       = true;
    afterSnap.splineData.subdiv               = subdiv;
    afterSnap.hasSplinePatch                  = true;
    afterSnap.splinePatchParams               = SplinePatchParams{};
    afterSnap.splinePatchParams.mode          = SplinePatchMode::Organic;
    afterSnap.splinePatchParams.subdiv        = subdiv;
    afterSnap.splinePatchParams.autoLod       = false;
    afterSnap.localSphere                     = spline_edit::computeCageSphere(afterSnap.splineData.cage);
    applyConvertedSnapInPlace(id, afterSnap);
    selectSingle(id);
    markCadDirty();

    if (recordUndo) {
        EntitySnapshot undoSnap = beforeSnap;
        undoSnap.meshIndex = undoMi;
        HistoryEntry he{};
        he.label = "Bake Quad Patch";
        HistoryCustomOp op{};
        op.approxBytes = sizeof(EntitySnapshot) * 2u + snapshotHeapBytes(beforeSnap) + snapshotHeapBytes(afterSnap) +
                         canonicalMeshHeapBytes(beforeMesh) + 512u;
        op.meshLeases.push_back(mIdx);
        if (undoMi != mIdx) op.meshLeases.push_back(undoMi);
        op.sceneUndoFn = [&meshes, ownerGuid, undoMi, undoSnap, beforeMesh](SceneStore& self) {
            if (undoMi < meshes.size()) {
                meshes[undoMi] = beforeMesh;
                meshes[undoMi].provenanceId = nextCanonicalMeshProvenanceId();
            }
            if (const EntityId e = self.findByGuid(ownerGuid); e.isValid() && self.isAlive(e)) {
                self.applyConvertedSnapInPlace(e, undoSnap);
                self.selectSingle(e);
                self.markCadDirty();
            }
        };
        op.sceneRedoFn = [ownerGuid, afterSnap](SceneStore& self) {
            if (const EntityId e = self.findByGuid(ownerGuid); e.isValid() && self.isAlive(e)) {
                self.applyConvertedSnapInPlace(e, afterSnap);
                self.selectSingle(e);
                self.markCadDirty();
            }
        };
        he.ops.push_back(std::move(op));
        commitHistory(std::move(he));
    }
    return true;
}

} // namespace frame
