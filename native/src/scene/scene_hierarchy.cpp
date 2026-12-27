#include "scene_store_internal.hpp"
#include "editor/author_contract.hpp"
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

std::vector<EntityId> SceneStore::subtreeOf(EntityId root) const {
    std::vector<EntityId> out;
    if (!isAlive(root)) return out;
    std::unordered_set<u32> seen;
    std::vector<EntityId> stack;
    stack.push_back(root);
    while (!stack.empty()) {
        const EntityId id = stack.back();
        stack.pop_back();
        if (!isAlive(id) || !seen.insert(id.raw).second) continue;
        out.push_back(id);
        const auto kids = childrenOf(id);
        for (size_t k = kids.size(); k-- > 0;) stack.push_back(kids[k]);
    }
    return out;
}

// Bind only the dependencies of Target edits, parent moves or evaluation.
// An invalid owner with a proposed reference is a pending Target creation.
// Unrelated rows do not need scratch. A parent's path is shared by all its
// children and remains finite even when the proposed edit would cycle.
bool SceneStore::readTargetGraph(TargetGraph& graph, bool evaluate, EntityId owner, EntityId parent,
                                 std::optional<Guid128> reference) const {
    using Row = editor::TargetRow;
    if ((owner.isValid() && !isAlive(owner)) || (parent.isValid() && !isAlive(parent))) return false;
    auto& [rows, owners] = graph;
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
    if (rows.empty()) return true;
    for (size_t i = 0; i < owners.size(); ++i) {
        const auto next = owners[i] == owner ? parent : parentOf(owners[i]);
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

bool SceneStore::isInstanceLinkValid(EntityId instanceEntity, EntityId sourceEntity,
                                     std::optional<EntityId> proposedParent) const {
    if (!sourceEntity.isValid()) return true;
    if (!isAlive(sourceEntity)) return false;
    if (instanceEntity.isValid() && !isAlive(instanceEntity)) return false;
    if (proposedParent && proposedParent->isValid() && !isAlive(*proposedParent)) return false;

    const EntityId effInstParent = proposedParent ? *proposedParent
                                                  : (instanceEntity.isValid() ? parentOf(instanceEntity) : EntityId::invalid());
    if (instanceEntity.isValid() && sourceEntity == instanceEntity) return false;
    // Direct ancestor/descendant checks under proposed parent
    if (effInstParent.isValid()) {
        if (sourceEntity == effInstParent || isAncestorOf(sourceEntity, effInstParent)) return false;
    }
    if (instanceEntity.isValid() && isAncestorOf(instanceEntity, sourceEntity)) return false;

    // Transitive graph reachability from `sourceEntity`:
    // edges: node -> children (using proposedParent for instanceEntity) and Instance -> sourceGuid.
    // Forbidden targets: instanceEntity's subtree (if valid) and every ancestor of effInstParent (incl. effInstParent).
    std::unordered_set<u32> forbidden;
    if (instanceEntity.isValid()) {
        for (EntityId sub : subtreeOf(instanceEntity)) forbidden.insert(sub.raw);
    }
    for (EntityId anc = effInstParent; anc.isValid() && isAlive(anc); anc = parentOf(anc)) {
        if (!forbidden.insert(anc.raw).second) break;
    }
    if (forbidden.empty()) return true;

    std::vector<EntityId> queue{sourceEntity};
    std::unordered_set<u32> visited{sourceEntity.raw};
    for (size_t qi = 0; qi < queue.size(); ++qi) {
        const EntityId cur = queue[qi];
        if (forbidden.contains(cur.raw)) return false;
        // Follow Instance source and Cloner target reference edges
        if (cur == instanceEntity) {
            if (visited.insert(sourceEntity.raw).second) queue.push_back(sourceEntity);
        } else {
            if (auto it = instanceParams_.find(cur.raw); it != instanceParams_.end() && it->second.sourceGuid.isValid()) {
                const EntityId ref = findByGuid(it->second.sourceGuid);
                if (ref.isValid() && isAlive(ref) && visited.insert(ref.raw).second) queue.push_back(ref);
            }
            if (auto cit = clonerParams_.find(cur.raw); cit != clonerParams_.end() && cit->second.targetGuid.isValid()) {
                const EntityId ref = findByGuid(cit->second.targetGuid);
                if (ref.isValid() && isAlive(ref) && visited.insert(ref.raw).second) queue.push_back(ref);
            }
        }
        // Follow child edges under effective parentage
        for (EntityId ch : childrenOf(cur)) {
            if (ch == instanceEntity && proposedParent && *proposedParent != cur) continue;
            if (visited.insert(ch.raw).second) queue.push_back(ch);
        }
        if (proposedParent && *proposedParent == cur && instanceEntity.isValid()) {
            if (visited.insert(instanceEntity.raw).second) queue.push_back(instanceEntity);
        }
    }
    return true;
}

bool SceneStore::wouldReparentCreateInstanceCycle(EntityId id, EntityId newParent) const {
    if ((instanceParams_.empty() && clonerParams_.empty()) || !isAlive(id)) return false;
    if (!newParent.isValid()) return false;
    if (!isAlive(newParent)) return true;
    if (id == newParent || isAncestorOf(id, newParent)) return true;

    // Reparenting `id` under `newParent` adds edge `newParent -> id`.
    // Two invalid configurations must be rejected:
    //  1) Forward cycle: an ancestor of `newParent` (incl. `newParent`) is reachable from `id`
    //     via child edges (subtree of `id`) + Instance/Cloner target edges.
    //  2) Reverse containment: an ancestor of `newParent` (incl. `newParent`) is an Instance/Cloner whose
    //     reference graph (following Instance/Cloner target and child edges, excluding old edge into `id`)
    //     reaches any node in `subtreeOf(id)` (e.g., Source/Target moved under its own Instance/Cloner).
    std::unordered_set<u32> ancestors;
    std::vector<EntityId> ancestorList;
    for (EntityId anc = newParent; anc.isValid() && isAlive(anc); anc = parentOf(anc)) {
        if (!ancestors.insert(anc.raw).second) break;
        ancestorList.push_back(anc);
    }
    auto pushRefEdges = [&](EntityId cur, std::vector<EntityId>& q, std::unordered_set<u32>& vis) {
        if (auto it = instanceParams_.find(cur.raw); it != instanceParams_.end() && it->second.sourceGuid.isValid()) {
            const EntityId ref = findByGuid(it->second.sourceGuid);
            if (ref.isValid() && isAlive(ref) && vis.insert(ref.raw).second) q.push_back(ref);
        }
        if (auto cit = clonerParams_.find(cur.raw); cit != clonerParams_.end() && cit->second.targetGuid.isValid()) {
            const EntityId ref = findByGuid(cit->second.targetGuid);
            if (ref.isValid() && isAlive(ref) && vis.insert(ref.raw).second) q.push_back(ref);
        }
    };
    {
        std::vector<EntityId> queue{id};
        std::unordered_set<u32> visited{id.raw};
        for (size_t qi = 0; qi < queue.size(); ++qi) {
            const EntityId cur = queue[qi];
            if (ancestors.contains(cur.raw)) return true;
            pushRefEdges(cur, queue, visited);
            for (EntityId ch : childrenOf(cur)) {
                if (ch == id) continue;
                if (visited.insert(ch.raw).second) queue.push_back(ch);
            }
        }
    }
    std::unordered_set<u32> idSubtree;
    for (EntityId sub : subtreeOf(id)) idSubtree.insert(sub.raw);
    for (EntityId anc : ancestorList) {
        std::vector<EntityId> seeds;
        if (const auto it = instanceParams_.find(anc.raw); it != instanceParams_.end() && it->second.sourceGuid.isValid()) {
            if (const EntityId src = findByGuid(it->second.sourceGuid); src.isValid() && isAlive(src)) seeds.push_back(src);
        }
        if (const auto cit = clonerParams_.find(anc.raw); cit != clonerParams_.end() && cit->second.targetGuid.isValid()) {
            if (const EntityId tgt = findByGuid(cit->second.targetGuid); tgt.isValid() && isAlive(tgt)) seeds.push_back(tgt);
        }
        if (seeds.empty()) continue;
        std::vector<EntityId> queue;
        std::unordered_set<u32> visited;
        for (EntityId s : seeds) {
            if (visited.insert(s.raw).second) queue.push_back(s);
        }
        for (size_t qi = 0; qi < queue.size(); ++qi) {
            const EntityId cur = queue[qi];
            if (idSubtree.contains(cur.raw)) return true;
            pushRefEdges(cur, queue, visited);
            for (EntityId ch : childrenOf(cur)) {
                if (ch == id) continue; // `id` is detaching from its old parent
                if (visited.insert(ch.raw).second) queue.push_back(ch);
            }
        }
    }
    return false;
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

void SceneStore::writeRowKeys(const HistoryRowsOp& edit, bool inverse) {
    for (const auto& key : edit.keys) {
        const auto slot = handles_.toDense(findByGuid(key.guid));
        if (slot == kInvalidU32) continue;
        siblingOrders_[slot] = inverse ? key.before : key.after;
        noteSiblingOrder(siblingOrders_[slot]);
    }
    hasCustomSiblingOrder_ = !inverse || edit.wasCustom;
    if (edit.keys.empty()) return;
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

bool SceneStore::moveBrowserRows(std::span<const EntityId> roots, EntityId target, int zone) {
    using editor::RowRole;
    if (zone != 2 && !isAlive(target)) return false;
    const auto slots = authoredSlots();
    std::vector<u32> index(count());
    for (u32 i = 0; i < count(); ++i) index[slots[i]] = i;
    std::vector<editor::MoveRow> rows;
    rows.reserve(count());
    for (u32 s : slots) {
        const u32 parent = parentSlots_[s];
        rows.push_back({parent == kInvalidU32 ? editor::noParent : index[parent], RowRole::Still});
    }
    for (EntityId id : roots) {
        if (!isAlive(id)) return false;
        rows[index[handles_.toDense(id)]].role = RowRole::Requested;
    }
    // The viewport's cached roots are in dense storage order. Selection
    // order survives a slot swap and is independent of the clicked row.
    for (const auto id : selectionOrder()) {
        auto& row = rows[index[handles_.toDense(id)]];
        if (row.role != RowRole::Requested) continue;
        row.role = RowRole::Primary;
        break;
    }
    if (!editor::moveRows(rows, zone == 2 ? editor::noParent : index[handles_.toDense(target)], zone)) return false;
    const auto entity = [&](u32 i) {
        return i == editor::noParent ? EntityId::invalid() : entityIds_[slots[i]];
    };
    const auto guid = [&](EntityId id) {
        return id.isValid() ? guids_[handles_.toDense(id)] : Guid128{};
    };
    EntityId focus = EntityId::invalid();
    for (u32 i = 0; i < count(); ++i) {
        if (rows[i].role == RowRole::Primary) focus = entity(i);
        if (rows[i].root() &&
            (wouldReparentCreateTargetCycle(entity(i), entity(rows[i].parent)) ||
             wouldReparentCreateInstanceCycle(entity(i), entity(rows[i].parent))))
            return false;
    }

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
        if (!prepareParentFrame(slot, after.isValid() ? handles_.toDense(after) : kInvalidU32, local)) return false;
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

bool SceneStore::reparentOrReorderRootsWithUndo(std::span<const EntityId> rootIds,
                                                EntityId target,
                                                int dropZone,
                                                bool copyMode) {
    if (rootIds.empty()) return false;
    if (!copyMode) return moveBrowserRows(rootIds, target, dropZone);

    // Filter to top-level roots in authored browser preorder
    std::unordered_set<u32> wanted;
    for (EntityId id : rootIds) if (isAlive(id)) wanted.insert(id.raw);
    if (wanted.empty()) return false;
    std::vector<EntityId> topRoots;
    for (EntityId id : rootIds) {
        if (!isAlive(id)) continue;
        bool hasSelAnc = false;
        EntityId p = parentOf(id);
        while (p.isValid()) {
            if (wanted.contains(p.raw)) { hasSelAnc = true; break; }
            p = parentOf(p);
        }
        if (!hasSelAnc && std::find(topRoots.begin(), topRoots.end(), id) == topRoots.end()) {
            topRoots.push_back(id);
        }
    }
    if (topRoots.empty()) return false;

    if (dropZone != 2 && (!target.isValid() || !isAlive(target))) return false;
    const EntityId newParent = (dropZone == 2) ? EntityId::invalid()
                             : ((dropZone == 0) ? target : parentOf(target));

    // Pre-validate Target and Instance cycle constraints BEFORE duplicating any entities (C-23 / C10-03)!
    if (newParent.isValid()) {
        std::unordered_set<u32> copiedSet;
        for (EntityId r : topRoots) {
            for (EntityId sub : subtreeOf(r)) copiedSet.insert(sub.raw);
        }
        for (EntityId r : topRoots) {
            for (EntityId sub : subtreeOf(r)) {
                if (const auto* tp = targetParams(sub); tp && tp->targetGuid.isValid()) {
                    const EntityId tgt = findByGuid(tp->targetGuid);
                    if (tgt.isValid() && !copiedSet.contains(tgt.raw) &&
                        !validTargetGraph(EntityId::invalid(), newParent, tp->targetGuid)) {
                        return false;
                    }
                }
                if (const auto* ip = instanceParams(sub); ip && ip->sourceGuid.isValid()) {
                    const EntityId src = findByGuid(ip->sourceGuid);
                    if (src.isValid() && !copiedSet.contains(src.raw) &&
                        !isInstanceLinkValid(EntityId::invalid(), src, newParent)) {
                        return false;
                    }
                }
                if (const auto* cp = clonerParams(sub); cp && cp->targetGuid.isValid()) {
                    const EntityId tgt = findByGuid(cp->targetGuid);
                    if (tgt.isValid() && !copiedSet.contains(tgt.raw) &&
                        !isInstanceLinkValid(EntityId::invalid(), tgt, newParent)) {
                        return false;
                    }
                }
            }
        }
        const u32 newParentSlot = handles_.toDense(newParent);
        for (EntityId r : topRoots) {
            if (parentOf(r) != newParent) {
                SceneFrame probeLocal{};
                if (!prepareParentFrame(handles_.toDense(r), newParentSlot, probeLocal)) {
                    return false;
                }
            }
        }
    }

    // Order topRoots in current display preorder
    if (topRoots.size() > 1) {
        std::unordered_map<u32, u32> rank;
        const auto ordered = orderedGuids();
        for (u32 i = 0; i < static_cast<u32>(ordered.size()); ++i) {
            if (EntityId e = findByGuid(ordered[i]); e.isValid()) rank[e.raw] = i;
        }
        std::stable_sort(topRoots.begin(), topRoots.end(), [&](EntityId a, EntityId b) {
            return rank[a.raw] < rank[b.raw];
        });
    }

    const bool wasCustom = hasCustomSiblingOrder_;
    HistoryEntry hist{};
    hist.label = "Copy & Place";
    const auto moving = duplicateEntities(topRoots, false);
    if (moving.empty()) return false;
    for (EntityId cRoot : moving) {
        for (EntityId child : subtreeOf(cRoot)) {
            hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(child)});
        }
    }

    // Reparent each moving root preserving live world affine frame
    for (EntityId m : moving) {
        const u32 ms = handles_.toDense(m);
        const EntityId oldP = parentOf(m);
        if (oldP != newParent) {
            const Guid128 eGuid    = guids_[ms];
            const Guid128 oldPGuid = oldP.isValid() ? guids_[handles_.toDense(oldP)] : Guid128{};
            const Guid128 newPGuid = newParent.isValid() ? guids_[handles_.toDense(newParent)] : Guid128{};
            const auto beforeLocal = localTransforms_[ms];
            if (!reparentEntity(m, newParent, true, false)) {
                for (EntityId rm : moving) {
                    if (isAlive(rm)) {
                        for (EntityId sub : subtreeOf(rm)) {
                            authorData_.discardOwner(guids_[handles_.toDense(sub)]);
                            destroyEntity(sub);
                        }
                    }
                }
                return false;
            }
            hist.ops.push_back(HistoryReparentOp{eGuid, oldPGuid, newPGuid, beforeLocal, localTransforms_[handles_.toDense(m)]});
        }
    }

    // Splice duplicated roots into global flat authoring order without colliding keys across parents (B-06 / C-08).
    auto flat = authoredSlots();
    std::unordered_set<u32> movingSlots;
    std::vector<u32> movingSlotOrder;
    for (EntityId m : moving) {
        const u32 ms = handles_.toDense(m);
        movingSlots.insert(ms);
        movingSlotOrder.push_back(ms);
    }
    flat.erase(std::remove_if(flat.begin(), flat.end(), [&](u32 s) { return movingSlots.contains(s); }), flat.end());

    auto insertIt = flat.end();
    if (dropZone == 0 && target.isValid()) {
        const u32 tSlot = handles_.toDense(target);
        insertIt = std::find(flat.begin(), flat.end(), tSlot);
        if (insertIt != flat.end()) ++insertIt;
    } else if (dropZone == 2) {
        insertIt = flat.end();
    } else if (target.isValid()) {
        const u32 tSlot = handles_.toDense(target);
        insertIt = std::find(flat.begin(), flat.end(), tSlot);
        if (insertIt != flat.end() && dropZone > 0) {
            ++insertIt;
            while (insertIt != flat.end() && isAncestorOf(target, entityIds_[*insertIt])) ++insertIt;
        }
    }
    flat.insert(insertIt, movingSlotOrder.begin(), movingSlotOrder.end());

    std::vector<std::pair<Guid128, i32>> beforeOrders;
    std::vector<std::pair<Guid128, i32>> afterOrders;
    int64_t last = kInvalidSiblingOrder;
    const size_t totalRows = flat.size();
    for (size_t i = 0; i < totalRows; ++i) {
        const u32 ss = flat[i];
        const i32 oldOrd = siblingOrders_[ss];
        const int64_t upper = INT32_MAX - 16LL - static_cast<int64_t>(totalRows - i - 1u);
        const int64_t preferred = movingSlots.contains(ss)
            ? (i > 0u ? last + 1 : static_cast<int64_t>(firstSiblingOrder_) - static_cast<int64_t>(movingSlotOrder.size()))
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

    HistoryCustomOp ordOp{};
    ordOp.approxBytes = vectorHeapBytes(beforeOrders) + vectorHeapBytes(afterOrders) + 128u;
    ordOp.sceneUndoFn = [b = std::move(beforeOrders), wasCustom](SceneStore& self) {
        for (const auto& [g, ord] : b) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) {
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
    ordOp.sceneRedoFn = [a = std::move(afterOrders)](SceneStore& self) {
        for (const auto& [g, ord] : a) {
            if (EntityId eid = self.findByGuid(g); eid.isValid()) {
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
    hist.ops.push_back(std::move(ordOp));
    setSelection(moving);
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
    snap.hasGroupPivot = groupPivots_[slot];
    snap.hasExtrudeDefaultPivot = extrudeDefaultPivotSet_.contains(id.raw);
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
            groupPivots_[slot] || localPivots_[slot] != SceneFrame{}},
            editor::OwnerTransfer::Capture)) return false;
    if (transfer) {
        // The row is about to be destroyed. Give it the old allocation
        // even when the replacement name fits in the inline buffer.
        snap.name.swap(names_[slot]);
    }
    snap.local = saved.local;
    snap.pivot = saved.pivot;
    snap.hasGroupPivot = saved.hasPivot;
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
    d.hasExplicitPivot = snap.hasGroupPivot || snap.hasExtrudeDefaultPivot;
    if (snap.groupPayload) {
        editor::OwnerPayload payload;
        if (snap.kind != EntityKind::Group || !editor::writeOwnerPayload(payload,
            {snap.name, snap.local, snap.pivot, (snap.flags & kEntityVisible) != 0,
             (snap.flags & kEntityEnabled) != 0, true, snap.hasGroupPivot}, editor::OwnerTransfer::Restore)) return EntityId::invalid();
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
        if (snap.hasExtrudeDefaultPivot) extrudeDefaultPivotSet_.insert(restored.raw);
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
    groupPivots_.reserve(newCap);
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
        groupPivots_.push_back(false);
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

bool SceneStore::prepareParentFrame(u32 slot, u32 newParentSlot, SceneFrame& afterLocal) const {
    // Read the live authoring paths even before hierarchy evaluation. No
    // scene-sized copy or rank scan is needed for direct parent assignment.
    std::vector<editor::ParentFrame> path;
    const auto append = [&](u32 at, bool owner) {
        const auto start = path.size();
        while (at != kInvalidU32) {
            if (at >= count() || path.size() - start >= count()) return false;
            const bool cut = !owner && kinds_[at] == EntityKind::Cloner;
            auto& row = path.emplace_back(editor::ParentFrame{at, cut ? 1u : 0u, {}});
            row.local = cut ? SceneFrame{}.packedMm() : localTransforms_[at].packedMm();
            owner = false;
            at = parentSlots_[at];
        }
        return true;
    };
    if (!append(slot, true)) return false;
    const auto split = path.size();
    if (!append(newParentSlot, false)) return false;
    const std::span<const editor::ParentFrame> rows(path);
    editor::ParentChange change{};
    if (editor::changeParent(rows.first(split), rows.subspan(split), change) != editor::ParentResult::Changed)
        return false;
    afterLocal = localTransforms_[slot].updatedMm(change.local);
    return true;
}

bool SceneStore::installParentFrame(u32 slot, const editor::ParentEdit& edit, bool inverse, bool deferWorld) {
    if (slot >= count() || guids_[slot] != edit.owner) return false;
    const auto old = parentSlots_[slot];
    editor::ParentState state{old == kInvalidU32 ? Guid128{} : guids_[old], {}};
    if (!editor::writeParent(state, edit, inverse)) return false;
    const u32 parent = state.parent.isValid() ? handles_.toDense(findByGuid(state.parent)) : kInvalidU32;
    if (state.parent.isValid() && parent == kInvalidU32) return false;
    parentSlots_[slot] = parent;
    localTransforms_[slot] = state.local;
    // Replay and promotion publish many links before evaluating the tree.
    if (!deferWorld)
        worldTransforms_[slot] = parent != kInvalidU32 && kinds_[parent] != EntityKind::Cloner
            ? SceneFrame::compose(liveWorldFrame(parent), state.local) : state.local;
    depthOrderDirty_      = true;
    allTransformsDirty_   = true;
    fullGpuUploadPending_ = true;
    ++structureRevision_; ++cadStructureRevision_;
    ++transformRevision_;
    return true;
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
                                HistoryEntry* transaction) {
    if (wouldReparentCreateTargetCycle(id, newParent)) return false;
    return applyParentChange(id, newParent, preserveWorldFrame, recordUndo, transaction);
}

bool SceneStore::applyParentChange(EntityId id, EntityId newParent, bool preserveWorldFrame, bool recordUndo,
                                   HistoryEntry* transaction) {
    const u32 slot = handles_.toDense(id);
    if (slot == kInvalidU32) return false;
    if (newParent.isValid()) {
        if (!isAlive(newParent)) return false;
        if (!preserveWorldFrame && (id == newParent || isAncestorOf(id, newParent))) return false;
        // Callers (reparentEntity vs updateTargetPlacement) validate Target cycles against the final graph;
        // applyParentChange still enforces Instance cycles for both paths.
        if (wouldReparentCreateInstanceCycle(id, newParent)) return false;
    }

    const u32 oldParentSlot = parentSlots_[slot];
    const u32 newParentSlot = newParent.isValid() ? handles_.toDense(newParent) : kInvalidU32;
    if (oldParentSlot == newParentSlot) return false;

    const Guid128 entityGuid    = guids_[slot];
    const Guid128 oldParentGuid = (oldParentSlot != kInvalidU32) ? guids_[oldParentSlot] : Guid128{};
    const Guid128 newParentGuid = (newParentSlot != kInvalidU32) ? guids_[newParentSlot] : Guid128{};
    const auto   beforeLocal   = localTransforms_[slot];

    auto afterLocal = beforeLocal;
    if (preserveWorldFrame && !prepareParentFrame(slot, newParentSlot, afterLocal)) return false;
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

u32 SceneStore::applyHierarchy(editor::HierarchyOp op, std::span<const EntityId> ids,
                               std::string_view name, bool recordUndo, EntityKind kind, Guid128 reference) {
    using namespace editor;
    if (kind != EntityKind::Group && (kind != EntityKind::Target || op != HierarchyOp::Create)) return 0;
    if (op != HierarchyOp::Create && ids.empty()) return 0;
    std::vector<HierarchyRow> rows;
    std::vector<u32> slots;
    std::unordered_map<u32, u32> index;
    auto append = [&](u32 slot) {
        if (!index.emplace(slot, static_cast<u32>(slots.size())).second) return false;
        slots.push_back(slot);
        rows.push_back({noParent, siblingOrders_[slot], HierarchyRole::Context});
        return true;
    };
    for (EntityId id : ids) {
        if (!isAlive(id)) return 0;
        const u32 target = handles_.toDense(id);
        if (op == HierarchyOp::Create) {
            append(target);
            continue;
        }
        for (u32 s = target; s != kInvalidU32 && append(s); s = parentSlots_[s]) {}
        auto& role = rows[index.at(target)].role;
        if (role != HierarchyRole::Context) continue;
        role = kinds_[target] == EntityKind::Group ? HierarchyRole::Group : HierarchyRole::Object;
        if (op == HierarchyOp::Ungroup) for (u32 child : childSlotsOf(target)) append(child);
    }
    if (op != HierarchyOp::Create) for (size_t i = 0; i < slots.size(); ++i) {
        const u32 p = parentSlots_[slots[i]];
        if (p != kInvalidU32) rows[i].parent = index.at(p);
    }
    std::vector<u32> roots(rows.size());
    std::vector<HierarchyWrite> writes(rows.size() + 1);
    const u32 written = editor::editHierarchy(op, rows, roots, writes);
    if (!written) return 0;
    writes.resize(written);

    const auto slot = [&](u32 i) { return i == noParent ? kInvalidU32 : slots[i]; };
    const auto entity = [&](u32 i) { return i == noParent ? EntityId::invalid() : entityIds_[slots[i]]; };
    const auto guid = [&](EntityId id) { return isAlive(id) ? guids_[handles_.toDense(id)] : Guid128{}; };
    // Wrapping beneath the first row's parent must not introduce an
    // indirect Target or Instance dependency. Validate every adoption before insertion.
    if (op == HierarchyOp::Group && (!targetParams_.empty() || !instanceParams_.empty())) {
        const auto parent = entity(writes.front().parent);
        for (const auto& w : writes) if (w.parent == newGroup &&
            (wouldReparentCreateTargetCycle(entity(w.node), parent) ||
             wouldReparentCreateInstanceCycle(entity(w.node), parent))) return 0;
    }
    // Preflight every local frame before creating a group, assigning keys
    // or recording history. A singular relative destination rejects the edit.
    std::vector<editor::HierarchyPose> poses;
    if (op != HierarchyOp::Create) {
        // On Ungroup with active Targets, evaluate live Target-aimed frames so promoted
        // children of a Target-aimed Group preserve their aimed world pose (C-23 / C10-04).
        std::unordered_map<u32, SceneFrame> aimedEffectiveLocals;
        if (op == HierarchyOp::Ungroup && !targetParams_.empty()) {
            TargetGraph graph;
            if (readTargetGraph(graph, true) && !graph.rows.empty()) {
                const u32 head = editor::targetOrder(graph.rows);
                if (head != editor::TargetRow::none) {
                    std::vector<SceneFrame> evaluated(graph.rows.size());
                    auto gSlot = [&](u32 gi) { return handles_.toDense(graph.owners[gi]); };
                    for (u32 gi = head; gi != editor::TargetRow::none; gi = graph.rows[gi].incoming) {
                        const auto& gr = graph.rows[gi];
                        const u32 gs = gSlot(gi);
                        const SceneFrame* pF = (gr.parent == editor::TargetRow::none) ? nullptr : &evaluated[gr.parent];
                        const SceneFrame* tF = (gr.first == editor::TargetRow::none) ? nullptr : &evaluated[gr.first];
                        evaluated[gi] = evaluatedFrame(gs, pF, tF);
                        if (gr.first != editor::TargetRow::none) {
                            const Mat4d effLocalMm = pF
                                ? Mat4d::mulAffine(Mat4d::inverseAffine(pF->millimetres()), evaluated[gi].millimetres())
                                : evaluated[gi].millimetres();
                            aimedEffectiveLocals.emplace(gs, SceneFrame::fromMm(effLocalMm));
                        }
                    }
                }
            }
        }
        poses.resize(rows.size() + 1);
        for (u32 i = 0; i < slots.size(); ++i) {
            const u32 s = slots[i];
            if (kinds_[s] == EntityKind::Cloner) poses[i].basis = editor::HierarchyBasis::Cloner;
            auto ait = aimedEffectiveLocals.find(s);
            poses[i].local = (ait != aimedEffectiveLocals.end()) ? ait->second.packedMm() : localTransforms_[s].packedMm();
        }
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
    GroupRow birth{};
    std::optional<Guid128> destination;
    if (creates) {
        const auto parent = entity(writes.front().parent);
        birth = {allocateFreshGuid(), guid(parent)};
        if (findByGuid(birth.owner).isValid() ||
            !writeGroupRow(destination, birth, isAlive(parent), true)) return 0;
    } else {
        for (const auto& w : writes) if (w.removes()) {
            const auto id = entity(w.node), parent = entity(rows[w.node].parent);
            std::optional<Guid128> live = guid(parentOf(id));
            if (!writeGroupRow(live, {guid(id), guid(parent)}, isAlive(parent), false)) return 0;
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
    if (!groups.empty()) destroyEntitiesBatch(groups);
    if (recordUndo) {
        auto& order = std::get<HistoryRowsOp>(hist.ops[creates ? 1 : 0]);
        order.stepCount = hist.ops.size();
        order.placementRevision = structureRevision_;
        commitHistory(std::move(hist));
    }
    return creates ? 1u : static_cast<u32>(groups.size());
}

// Stage the complete author transfer before cloning any geometry or publishing a row.
// A new namespace inherits the records and tombstones, but not the source's Undo path.
static bool prepareAuthorCopies(const AuthorDataStore& store, std::span<EntitySnapshot> copies,
                                const std::unordered_map<Guid128, Guid128, Guid128Hash>& remap,
                                std::string* authorError = nullptr) {
    using namespace editor::author;
    if (store.empty()) return true;
    std::vector<const AuthorEnvelope*> added;
    for (const auto& copy : copies)
        if (copy.hasAuthorData) added.push_back(&copy.authorEnvelope);
    if (added.empty()) return true;
    std::string unused;
    auto& error = authorError ? *authorError : unused;
    if (preflightAuthorLedger(store, {}, nullptr, added, error) != AuthorStatus::Ok) return false;
    StringMap owners;
    owners.reserve(remap.size());
    for (const auto& [from, to] : remap) owners.emplace_back(from.toHex(), to.toHex());
    sortStringMap(owners);
    for (auto& copy : copies) {
        if (!copy.hasAuthorData) continue;
        auto& envelope = copy.authorEnvelope;
        envelope.replayLimit = kInvalidU32;
        for (auto& [_, rec] : envelope.records)
            remapAuthorRecordRefsInPlace(rec, owners, {}, false);
        if (validateAuthorCapacity(envelope, error) != AuthorStatus::Ok) return false;
    }
    return true;
}

std::vector<EntityId> SceneStore::duplicateEntities(std::span<const EntityId> rootIds, bool recordUndo,
                                                     std::string* authorError) {
    if (authorError) authorError->clear();
    std::vector<EntityId> newRoots;
    if (rootIds.empty()) return newRoots;

    // Normalize rootIds to true subtree roots so a child never precedes its parent
    std::unordered_set<u32> requestedSet;
    for (EntityId id : rootIds) {
        if (isAlive(id)) requestedSet.insert(id.raw);
    }
    std::vector<EntityId> normalizedRoots;
    normalizedRoots.reserve(rootIds.size());
    std::unordered_set<u32> seenNorm;
    for (EntityId id : rootIds) {
        if (!isAlive(id) || !seenNorm.insert(id.raw).second) continue;
        bool hasSelectedAnc = false;
        for (EntityId p = parentOf(id); p.isValid() && isAlive(p); p = parentOf(p)) {
            if (requestedSet.contains(p.raw)) { hasSelectedAnc = true; break; }
        }
        if (!hasSelectedAnc) normalizedRoots.push_back(id);
    }
    if (normalizedRoots.empty()) return newRoots;

    std::vector<Guid128> beforeSelGuids;
    for (EntityId sid : selectedEntities()) {
        if (isAlive(sid)) beforeSelGuids.push_back(guids_[handles_.toDense(sid)]);
    }

    // Collect full subtrees iteratively in parent-before-child order (O(1) call stack, C-116 / C55-05)
    std::vector<EntitySnapshot> snaps;
    std::unordered_set<u32> visited;
    std::vector<EntityId> work;
    work.reserve(normalizedRoots.size());
    for (size_t ri = normalizedRoots.size(); ri-- > 0;) work.push_back(normalizedRoots[ri]);
    while (!work.empty()) {
        const EntityId id = work.back();
        work.pop_back();
        if (!isAlive(id) || !visited.insert(id.raw).second) continue;
        snaps.push_back(snapshotEntity(id));
        const auto kids = childrenOf(id);
        for (size_t ki = kids.size(); ki-- > 0;) work.push_back(kids[ki]);
    }
    if (snaps.empty()) return newRoots;

    std::unordered_map<Guid128, Guid128, Guid128Hash> remap;
    remap.reserve(snaps.size());
    for (const auto& s : snaps) remap.emplace(s.guid, allocateFreshGuid());
    if (!prepareAuthorCopies(authorData_, snaps, remap, authorError)) return newRoots;

    std::unordered_set<Guid128, Guid128Hash> rootGuidSet;
    for (EntityId id : normalizedRoots) {
        if (isAlive(id)) rootGuidSet.insert(guids_[handles_.toDense(id)]);
    }

    HistoryEntry hist{};
    hist.label = "Duplicate";

    for (auto& copy : snaps) {
        const Guid128 original = copy.guid;
        copy.guid = remap[original];
        copy.siblingOrder = kInvalidSiblingOrder;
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
            copy.morphTag.uid = allocateFreshGuid().toHex();
        }
        // Clone canonical mesh geometry on Duplicate (Ctrl+D / Ctrl+Drag / scene.duplicate) so copies are independent!
        if (copy.kind == EntityKind::Mesh && copy.meshIndex != kInvalidU32) {
            const u32 clonedIdx = cloneMeshIndex(copy.meshIndex);
            if (clonedIdx != kInvalidU32) copy.meshIndex = clonedIdx;
        }
        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
        // Enforce Camera mutual-exclusivity on Duplicate (C-50): at most 1 enabled Camera in scene!
        if (copy.kind == EntityKind::Camera && (copy.flags & kEntityEnabled) != 0u) {
            bool hasEnabledCam = false;
            for (u32 ci = 0; ci < count(); ++ci) {
                if (kinds_[ci] == EntityKind::Camera && (flags_[ci] & kEntityEnabled) != 0u) {
                    hasEnabledCam = true;
                    break;
                }
            }
            if (hasEnabledCam) copy.flags &= static_cast<u8>(~kEntityEnabled);
        }
        const EntityId nid = restoreEntitySnapshot(copy);
        if (nid.isValid()) {
            if (rootGuidSet.contains(original)) newRoots.push_back(nid);
            if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(nid)});
        }
    }

    if (!newRoots.empty()) setSelection(newRoots);
    if (recordUndo && !hist.ops.empty()) {
        std::vector<Guid128> afterSelGuids;
        for (EntityId sid : newRoots) {
            if (isAlive(sid)) afterSelGuids.push_back(guids_[handles_.toDense(sid)]);
        }
        HistoryCustomOp selOp{};
        selOp.approxBytes = (beforeSelGuids.size() + afterSelGuids.size()) * sizeof(Guid128) + 64u;
        selOp.sceneUndoFn = [beforeSelGuids](SceneStore& self) {
            std::vector<EntityId> ids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid() && self.isAlive(eid)) ids.push_back(eid);
            }
            self.setSelection(ids);
        };
        selOp.sceneRedoFn = [afterSelGuids](SceneStore& self) {
            std::vector<EntityId> ids;
            for (const Guid128& g : afterSelGuids) {
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid() && self.isAlive(eid)) ids.push_back(eid);
            }
            self.setSelection(ids);
        };
        hist.ops.push_back(std::move(selOp));
        commitHistory(std::move(hist));
    }
    return newRoots;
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

bool SceneStore::deleteEntitiesWithUndo(std::span<const EntityId> ids, bool deleteSubtrees) {
    const u32 n = count();
    if (ids.empty() || n == 0u) return false;
    ScopedHistoryReplay pendingHistory(historyReplay_);

    std::vector<EntityId> toDelete;
    toDelete.reserve(ids.size());
    std::vector<u8> seenSlot(n, 0u);
    bool anyHierarchy = false;

    if (deleteSubtrees) {
        ensureChildIndex();
        // Iterative post-order (children before parents) so Undo restores parents before children (C-116 / C55-05)
        struct PostFrame { u32 slot; bool expanded; };
        std::vector<PostFrame> stack;
        stack.reserve(ids.size());
        for (size_t ii = ids.size(); ii-- > 0;) {
            const u32 slot = handles_.toDense(ids[ii]);
            if (slot < n) stack.push_back({slot, false});
        }
        while (!stack.empty()) {
            const auto [slot, expanded] = stack.back();
            stack.pop_back();
            if (expanded) {
                toDelete.push_back(entityIds_[slot]);
                continue;
            }
            if (slot >= n || seenSlot[slot]) continue;
            seenSlot[slot] = 1u;
            stack.push_back({slot, true});
            const auto kids = childSlotsOf(slot);
            for (size_t ki = kids.size(); ki-- > 0;) {
                if (!seenSlot[kids[ki]]) stack.push_back({kids[ki], false});
            }
        }
    } else {
        for (EntityId id : ids) {
            const u32 slot = handles_.toDense(id);
            if (slot < n && !seenSlot[slot]) {
                seenSlot[slot] = 1u;
                toDelete.push_back(id);
                if (parentSlots_[slot] < n) anyHierarchy = true;
            }
        }
        // Sort deeper nodes first so parent-child restore order is clean (even if depths_ not yet evaluated)
        if (anyHierarchy && toDelete.size() > 1u) {
            auto nodeDepth = [&](EntityId eid) -> u32 {
                u32 d = 0u;
                u32 cur = parentSlots_[handles_.toDense(eid)];
                while (cur < n && d < n) { ++d; cur = parentSlots_[cur]; }
                return d;
            };
            std::sort(toDelete.begin(), toDelete.end(), [&](EntityId a, EntityId b) {
                return nodeDepth(a) > nodeDepth(b);
            });
        }
    }

    if (toDelete.empty()) return false;

    // Build child CSR index ONCE before mutating structure so every entity's children are O(deg)
    ensureChildIndex();

    const bool auxMapsEmpty = morphTags_.empty() && physicsTags_.empty() && curvatureTags_.empty() &&
                              quadPatchTags_.empty() && materialTags_.empty() && namedSurfaces_.empty() &&
                              authorData_.empty() && opaqueObjectParams_.empty() &&
                              extrudeDefaultPivotSet_.empty();
    auto isCompactPlainMesh = [&](u32 slot, EntityId id) -> bool {
        if (kinds_[slot] != EntityKind::Mesh || parentSlots_[slot] < n || !names_[slot].empty()) return false;
        if (!childSlotsOf(slot).empty()) return false;
        if (localPivots_[slot] != SceneFrame{}) return false;
        if (auxMapsEmpty) return true;
        return !morphTags_.contains(id.raw) && !physicsTags_.contains(id.raw) &&
               !curvatureTags_.contains(id.raw) && !quadPatchTags_.contains(id.raw) &&
               !materialTags_.contains(id.raw) && !namedSurfaces_.contains(id.raw) &&
               authorData_.find(guids_[slot]) == nullptr && !opaqueObjectParams_.contains(id.raw) &&
               !extrudeDefaultPivotSet_.contains(id.raw);
    };

    u64 compactCount = 0u;
    u64 fullCount    = 0u;
    for (EntityId id : toDelete) {
        const u32 slot = handles_.toDense(id);
        if (slot >= n) continue;
        if (isCompactPlainMesh(slot, id)) ++compactCount;
        else                              ++fullCount;
    }

    // Fast path ONLY when even compact history payload would exceed the 256 MiB history RAM cap:
    // plain 500k meshes pack into ~72 MiB (well within 256 MiB) so Ctrl+Z restores them cleanly!
    const u64 minEntryBytes = compactCount * sizeof(CompactMeshDeleteRecord) +
                              fullCount * sizeof(HistoryOp) +
                              (compactCount > 0u ? sizeof(HistoryOp) : 0ull);
    if (atomic_.active && minEntryBytes > atomic_.limit - std::min(atomic_.limit, historyBytes())) {
        atomic_.failed = true;
        return false;
    }
    TransformDeltaEntry freezeDelta{};
    if (!freezeDeletedTargets(toDelete, seenSlot, freezeDelta)) return false;
    if (minEntryBytes > kMaxHistoryBytes) {
        for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
        destroyEntitiesBatch(toDelete);
        clearHistory();
        return true;
    }

    HistoryEntry hist{};
    hist.label = "Delete";
    hist.ops.reserve(static_cast<size_t>(fullCount) + 4u);

    // Record pre-delete selection BEFORE delete ops so Undo restores deleted objects SELECTED
    // (guaranteeing an immediate repeated Delete works per AGENTS.md:24!).
    std::vector<Guid128> beforeSelGuids;
    if (selectedCount_ > 0 && selectedCount_ <= 4096u) {
        for (EntityId sid : selectedEntities()) {
            if (isAlive(sid)) beforeSelGuids.push_back(guids_[handles_.toDense(sid)]);
        }
        if (!beforeSelGuids.empty()) {
            std::vector<Guid128> afterSelGuids;
            for (const Guid128& g : beforeSelGuids) {
                const EntityId eid = findByGuid(g);
                if (eid.isValid() && !seenSlot[handles_.toDense(eid)]) afterSelGuids.push_back(g);
            }
            HistoryCustomOp selOp{};
            selOp.approxBytes = (beforeSelGuids.size() + afterSelGuids.size()) * sizeof(Guid128) + 64u;
            selOp.sceneUndoFn = [beforeSelGuids](SceneStore& self) {
                std::vector<EntityId> ids;
                for (const Guid128& g : beforeSelGuids) {
                    const EntityId eid = self.findByGuid(g);
                    if (eid.isValid() && self.isAlive(eid)) ids.push_back(eid);
                }
                self.setSelection(ids);
            };
            selOp.sceneRedoFn = [afterSelGuids](SceneStore& self) {
                std::vector<EntityId> ids;
                for (const Guid128& g : afterSelGuids) {
                    const EntityId eid = self.findByGuid(g);
                    if (eid.isValid() && self.isAlive(eid)) ids.push_back(eid);
                }
                self.setSelection(ids);
            };
            hist.ops.push_back(std::move(selOp));
        }
    }

    // Record before the delete so Undo restores the Target first.
    if (!freezeDelta.items.empty()) {
        for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
        hist.ops.push_back(std::move(freezeDelta));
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
    const bool hasDefaultMat = (!materials_.empty() && materials_[0].name == "Default");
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
        h.ops.push_back(std::move(delta));
        commitHistory(std::move(h));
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
    const Vec3d eyeRelMm = eyeMm - refOriginMm;
    Vec3d bestRelMm = boxMin;
    f64 bestDistSq = -1.0;
    for (int mask = 0; mask < 8; ++mask) {
        const Vec3d corner{
            (mask & 1) ? boxMax.x : boxMin.x,
            (mask & 2) ? boxMax.y : boxMin.y,
            (mask & 4) ? boxMax.z : boxMin.z
        };
        const Vec3d diff = corner - eyeRelMm;
        const f64 d2 = dot(diff, diff);
        if (d2 > bestDistSq) {
            bestDistSq = d2;
            bestRelMm = corner;
        }
    }

    TransformDeltaEntry delta{};
    delta.items.reserve(roots.size());

    for (EntityId id : roots) {
        const u32 slot = handles_.toDense(id);
        const Mat4d beforePivotMm = localPivots_[slot].millimetres();
        Mat4d afterPivotMm = beforePivotMm;
        Mat4d rootW = worldTransforms_[slot].millimetres();
        Vec3d relTarget = (refOriginMm - rootW.translationVec()) + bestRelMm;
        if (applySym) {
            Mat4d symMm = activeSymOcc_.sourceToOcc;
            symMm.m[12] *= 1000.0; symMm.m[13] *= 1000.0; symMm.m[14] *= 1000.0;
            const Vec3d worldBestMm = Mat4d::inverseAffine(symMm).transformPoint(refOriginMm + bestRelMm);
            relTarget = worldBestMm - rootW.translationVec();
        }
        Mat4d linearW = rootW;
        linearW.m[12] = linearW.m[13] = linearW.m[14] = 0.0;
        const Vec3d chosenLocalMm = Mat4d::inverseAffine(linearW).transformVector(relTarget);
        afterPivotMm.m[12] = chosenLocalMm.x;
        afterPivotMm.m[13] = chosenLocalMm.y;
        afterPivotMm.m[14] = chosenLocalMm.z;
        if (mat4dAlmostEqual(beforePivotMm, afterPivotMm)) continue;

        const auto prior = localPivots_[slot];
        const auto afterFrame = SceneFrame::fromMm(afterPivotMm);
        setLocalPivot(id, afterFrame);
        delta.items.push_back({id, localTransforms_[slot], localTransforms_[slot], prior, afterFrame, true, guids_[slot]});
    }

    if (!delta.items.empty() && recordUndo) {
        HistoryEntry h{};
        h.label = "Auto Pivot";
        h.ops.push_back(std::move(delta));
        commitHistory(std::move(h));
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
    resolvedSplineSummaries_.erase(target.raw);
    if (snap.hasSpline)      splineData_[target.raw]        = snap.splineData;
    if (snap.hasSplinePatch) splinePatchParams_[target.raw] = snap.splinePatchParams;
    if (snap.hasParamSolid)  paramSolidDescs_[target.raw]   = snap.paramSolidDesc;
    if (snap.hasParamSpline) paramSplineDescs_[target.raw]  = snap.paramSplineDesc;
    if (snap.hasCloner)      clonerParams_[target.raw]      = snap.clonerParams;
    if (snap.hasSymmetry)    symmetryParams_[target.raw]    = snap.symmetryParams;
    if (snap.hasBoolean)     booleanParams_[target.raw]     = snap.booleanParams;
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

std::vector<EntityId> SceneStore::bakeGeneratorToEntities(EntityId genId, bool recordUndo) {
    std::vector<EntityId> baked;
    if (!isAlive(genId)) return baked;
    const u32 gSlot = handles_.toDense(genId);
    const EntityKind k = kinds_[gSlot];

    // 1. Parametric Spline -> IN-PLACE editable Spline (matches HTML FrameSpline.toEditable, 1 Undo!)
    if (k == EntityKind::ParamSpline) {
        const SplineNodeData* sd = splineData(genId);
        SplineCageData bakedCage{};
        if (sd && !sd->cage.vertices.empty()) {
            bakedCage = sd->cage;
        } else if (const auto* ps = paramSplineDesc(genId)) {
            parametric::generateParamSpline(*ps, bakedCage);
        }
        if (!bakedCage.vertices.empty()) {
            const EntitySnapshot beforeSnap = snapshotEntity(genId);
            const Guid128 targetGuid = guids_[gSlot];

            kinds_[gSlot] = EntityKind::Spline;
            paramSplineDescs_.erase(genId.raw);
            SplineNodeData nextSd{};
            nextSd.cage           = std::move(bakedCage);
            nextSd.isSurfacePatch = false;
            localSpheres_[gSlot]  = spline_edit::computeCageSphere(nextSd.cage);
            splineData_[genId.raw] = std::move(nextSd);
            assignMeshIndexSlot(gSlot, kInvalidU32);
            markDirtySlot(gSlot);
            markCadDirty();
            ++structureRevision_; ++cadStructureRevision_;
            fullGpuUploadPending_ = true;

            const EntitySnapshot afterSnap = snapshotEntity(genId);
            if (recordUndo) {
                HistoryEntry hist{};
                hist.label = "Make Editable";
                HistoryCustomOp op{};
                op.approxBytes = sizeof(EntitySnapshot) * 2u + snapshotHeapBytes(beforeSnap) + snapshotHeapBytes(afterSnap) + 128u;
                if (beforeSnap.meshIndex != kInvalidU32) op.meshLeases.push_back(beforeSnap.meshIndex);
                if (afterSnap.meshIndex != kInvalidU32)  op.meshLeases.push_back(afterSnap.meshIndex);
                op.sceneUndoFn = [targetGuid, beforeSnap](SceneStore& self) {
                    const EntityId e = self.findByGuid(targetGuid);
                    if (e.isValid()) {
                        self.applyConvertedSnapInPlace(e, beforeSnap);
                        self.selectSingle(e);
                    }
                };
                op.sceneRedoFn = [targetGuid, afterSnap](SceneStore& self) {
                    const EntityId e = self.findByGuid(targetGuid);
                    if (e.isValid()) {
                        self.applyConvertedSnapInPlace(e, afterSnap);
                        self.selectSingle(e);
                    }
                };
                hist.ops.push_back(std::move(op));
                commitHistory(std::move(hist));
            }
            baked.push_back(genId);
            setSelection(baked);
            return baked;
        }
    }

    // The first conversion keeps the owner and creates editable spline children.
    // The second conversion bakes the patch to a polygon on that same owner.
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
        bool hasBakeLocalOrigin = false;
        Vec3d bakeOrigMm{0.0, 0.0, 0.0};
        SceneFrame bakeNextLocal = before.local;
        SceneFrame bakeNextPivot = before.pivot;
        if (!toPatch && before.meshIndex != kInvalidU32 && canonicalMeshesMut_ &&
            before.meshIndex < canonicalMeshesMut_->size() &&
            (*canonicalMeshesMut_)[before.meshIndex].hasLocalOrigin()) {
            bakeOrigMm = (*canonicalMeshesMut_)[before.meshIndex].localOrigin * 1000.0;
            Mat4d afterLocalMm = before.local.millimetres();
            const Vec3d shiftMm = afterLocalMm.transformVector(bakeOrigMm);
            afterLocalMm.m[12] += shiftMm.x;
            afterLocalMm.m[13] += shiftMm.y;
            afterLocalMm.m[14] += shiftMm.z;
            Mat4d afterPivotMm = before.pivot.millimetres();
            afterPivotMm.m[12] -= bakeOrigMm.x;
            afterPivotMm.m[13] -= bakeOrigMm.y;
            afterPivotMm.m[14] -= bakeOrigMm.z;
            bakeNextLocal = SceneFrame::fromMm(afterLocalMm);
            bakeNextPivot = SceneFrame::fromMm(afterPivotMm);
            if (!bakeNextLocal.finite() || !bakeNextPivot.finite()) return baked;
            hasBakeLocalOrigin = true;
        }
        HistoryEntry hist{};
        hist.label = "Make Editable";
        // Extra inputs and nested children survive, with their world transforms.
        const EntityId destination = profile ? parentOf(genId) : genId;
        const Guid128 destGuid = destination.isValid() ? guids_[handles_.toDense(destination)] : Guid128{};
        auto lift = [&](EntityId child) {
            const u32 slot = handles_.toDense(child);
            const auto oldParent = guids_[parentSlots_[slot]];
            const auto local = localTransforms_[slot];
            if (reparentEntity(child, destination, true, false) && recordUndo)
                hist.ops.push_back(HistoryReparentOp{guids_[slot], oldParent, destGuid, local, localTransforms_[slot]});
        };
        const auto direct = childrenOf(genId);
        // Preserve any consumed child referenced externally by outside Instances/Targets/Cloners/Physics.
        std::unordered_set<u32> consumedSet;
        for (EntityId child : consumed) consumedSet.insert(child.raw);
        std::unordered_set<u32> keepExternalConsumed;
        for (u32 i = 0; i < count(); ++i) {
            const EntityId eid = entityIds_[i];
            if (eid == genId || consumedSet.contains(eid.raw)) continue;
            auto checkExt = [&](Guid128 refG) {
                if (!refG.isValid()) return;
                const EntityId refE = findByGuid(refG);
                if (refE.isValid() && consumedSet.contains(refE.raw)) keepExternalConsumed.insert(refE.raw);
            };
            if (const auto* ip = instanceParams(eid)) checkExt(ip->sourceGuid);
            if (const auto* tp = targetParams(eid))   checkExt(tp->targetGuid);
            if (const auto* cp = clonerParams(eid))   checkExt(cp->targetGuid);
            if (const auto* pt = physicsTag(eid)) {
                for (const Guid128& cg : pt->colliderEntityGuids) checkExt(cg);
            }
        }
        std::vector<EntityId> toDestroy;
        toDestroy.reserve(consumed.size());
        for (EntityId child : direct) {
            if (consumedSet.contains(child.raw)) {
                if (keepExternalConsumed.contains(child.raw)) {
                    // Lift externally-referenced consumed child out to parentOf(genId) intact
                    const EntityId extDest = parentOf(genId);
                    const Guid128 extDestGuid = extDest.isValid() ? guids_[handles_.toDense(extDest)] : Guid128{};
                    const u32 slot = handles_.toDense(child);
                    const auto oldParent = guids_[parentSlots_[slot]];
                    const auto local = localTransforms_[slot];
                    if (reparentEntity(child, extDest, true, false) && recordUndo)
                        hist.ops.push_back(HistoryReparentOp{guids_[slot], oldParent, extDestGuid, local, localTransforms_[slot]});
                } else {
                    for (EntityId nested : childrenOf(child)) lift(nested);
                    toDestroy.push_back(child);
                }
            } else if (profile) lift(child);
        }
        TransformDeltaEntry freezeDelta{};
        if (freezeTargetsForRemovedEntities(toDestroy, freezeDelta) && !freezeDelta.items.empty()) {
            for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
            if (recordUndo) hist.ops.push_back(std::move(freezeDelta));
        }
        for (EntityId child : toDestroy) {
            if (recordUndo) hist.ops.push_back(HistoryEntityDeleteOp{snapshotEntity(child)});
            destroyEntity(child, /*freezeTargetOwner=*/false);
        }

        EntitySnapshot after = before;
        after.kind = toPatch ? EntityKind::SplinePatch : EntityKind::Mesh;
        after.hasExtrude = after.hasLathe = after.hasSweep = false;
        after.hasSplinePatch = toPatch;
        after.hasSpline = after.hasParamSolid = false;
        after.splinePatchParams = {};
        after.splineData = {};
        if (hasBakeLocalOrigin) {
            const Mat4d invShiftMm = Mat4d::translation(bakeOrigMm * -1.0);
            TransformDeltaEntry childShiftDelta{};
            for (EntityId survivor : childrenOf(genId)) {
                if (!isAlive(survivor)) continue;
                const u32 sSlot = handles_.toDense(survivor);
                const SceneFrame cBefore = localTransforms_[sSlot];
                const SceneFrame cAfter = SceneFrame::fromMm(Mat4d::mulAffine(invShiftMm, cBefore.millimetres()));
                if (!cAfter.finite()) continue;
                const SceneFrame cPiv = localPivots_[sSlot];
                setLocalTransform(survivor, cAfter);
                if (recordUndo) {
                    childShiftDelta.items.push_back({survivor, cBefore, cAfter, cPiv, cPiv, false, guids_[sSlot]});
                }
            }
            if (recordUndo && !childShiftDelta.items.empty()) {
                hist.ops.push_back(std::move(childShiftDelta));
            }
            CanonicalMesh copy = (*canonicalMeshesMut_)[before.meshIndex];
            copy.localOrigin = {0.0, 0.0, 0.0};
            copy.provenanceId = nextCanonicalMeshProvenanceId();
            const u32 newSlot = static_cast<u32>(canonicalMeshesMut_->size());
            canonicalMeshesMut_->push_back(std::move(copy));
            after.local = bakeNextLocal;
            after.pivot = bakeNextPivot;
            after.meshIndex = newSlot;
        }
        applyConvertedSnapInPlace(genId, after);
        if (recordUndo) {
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
        }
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
        if (recordUndo) {
            commitHistory(std::move(hist));
        }
        baked.push_back(genId);
        setSelection(baked);
        return baked;
    }

    // 2. Boolean -> IN-PLACE editable Mesh (3D) or editable Spline (2D planar) in 1 Undo!
    // Matches PWA FrameSpline.toEditable: keeps owner GUID, removes consumed operand children,
    // and materializes per-material face masks for multi-material 3D Boolean results.
    if (k == EntityKind::Boolean) {
        const SplineNodeData* boolSpline = splineData(genId);
        const bool isPlanarSplineBool = (meshIndices_[gSlot] == kInvalidU32 && boolSpline && !boolSpline->cage.segments.empty());
        const bool isSolidMeshBool    = (meshIndices_[gSlot] != kInvalidU32);
        if (isPlanarSplineBool || isSolidMeshBool) {
            const EntitySnapshot before = snapshotEntity(genId);
            const Guid128 targetGuid = guids_[gSlot];
            const EntityId boolParent = parentOf(genId);
            std::vector<EntityId> oldDescs;
            std::vector<EntityId> queue = childrenOf(genId);
            for (size_t qi = 0; qi < queue.size(); ++qi) {
                const EntityId cid = queue[qi];
                oldDescs.push_back(cid);
                for (EntityId gc : childrenOf(cid)) queue.push_back(gc);
            }
            std::reverse(oldDescs.begin(), oldDescs.end());

            // Preserve externally referenced operands/descendants (C18-01a / C-15.3)
            std::unordered_set<u32> oldDescSet;
            for (EntityId d : oldDescs) oldDescSet.insert(d.raw);
            std::unordered_set<u32> keepExternal;
            for (u32 i = 0; i < count(); ++i) {
                const EntityId eid = entityIds_[i];
                if (eid == genId || oldDescSet.contains(eid.raw)) continue;
                auto markIfDesc = [&](Guid128 refG) {
                    if (!refG.isValid()) return;
                    const EntityId refE = findByGuid(refG);
                    if (refE.isValid() && oldDescSet.contains(refE.raw)) {
                        for (EntityId sub : subtreeOf(refE)) {
                            if (oldDescSet.contains(sub.raw)) keepExternal.insert(sub.raw);
                        }
                    }
                };
                if (const auto* ip = instanceParams(eid)) markIfDesc(ip->sourceGuid);
                if (const auto* tp = targetParams(eid))   markIfDesc(tp->targetGuid);
                if (const auto* cp = clonerParams(eid))   markIfDesc(cp->targetGuid);
                if (const auto* pt = physicsTag(eid)) {
                    for (const Guid128& cg : pt->colliderEntityGuids) markIfDesc(cg);
                }
            }
            std::vector<EntityId> toDestroy;
            toDestroy.reserve(oldDescs.size());
            for (EntityId desc : oldDescs) {
                if (!keepExternal.contains(desc.raw)) toDestroy.push_back(desc);
            }

            HistoryEntry hist{};
            hist.label = "Make Editable";
            for (EntityId desc : oldDescs) {
                if (!keepExternal.contains(desc.raw) || !isAlive(desc)) continue;
                const EntityId par = parentOf(desc);
                if (par.isValid() && !keepExternal.contains(par.raw)) {
                    const u32 ds = handles_.toDense(desc);
                    const Guid128 dGuid = guids_[ds];
                    const Guid128 oldPG = guids_[handles_.toDense(par)];
                    const Guid128 newPG = boolParent.isValid() ? guids_[handles_.toDense(boolParent)] : Guid128{};
                    const auto beforeLoc = localTransforms_[ds];
                    if (reparentEntity(desc, boolParent, true, false) && recordUndo) {
                        hist.ops.push_back(HistoryReparentOp{dGuid, oldPG, newPG, beforeLoc, localTransforms_[handles_.toDense(desc)]});
                    }
                }
            }
            TransformDeltaEntry freezeDelta{};
            if (freezeTargetsForRemovedEntities(toDestroy, freezeDelta) && !freezeDelta.items.empty()) {
                for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
                if (recordUndo) hist.ops.push_back(std::move(freezeDelta));
            }
            for (EntityId desc : toDestroy) {
                if (!isAlive(desc)) continue;
                if (recordUndo) hist.ops.push_back(HistoryEntityDeleteOp{snapshotEntity(desc)});
                destroyEntity(desc, /*freezeTargetOwner=*/false);
            }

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
                const u32 origSlotMi = meshIndices_[gSlot];
                const Vec3d origM = (origSlotMi != kInvalidU32 && canonicalMeshesMut_ &&
                                     origSlotMi < canonicalMeshesMut_->size())
                                        ? (*canonicalMeshesMut_)[origSlotMi].localOrigin
                                        : Vec3d{0.0, 0.0, 0.0};
                const bool hasOrig = (origM.x != 0.0 || origM.y != 0.0 || origM.z != 0.0);
                if (hasOrig) {
                    const Vec3d origMm = origM * 1000.0;
                    Mat4d bakedLocalMm = after.local.millimetres();
                    const Vec3d shiftMm = bakedLocalMm.transformVector(origMm);
                    bakedLocalMm.m[12] += shiftMm.x;
                    bakedLocalMm.m[13] += shiftMm.y;
                    bakedLocalMm.m[14] += shiftMm.z;
                    after.local = SceneFrame::fromMm(bakedLocalMm);
                    Mat4d bakedPivotMm = after.pivot.millimetres();
                    bakedPivotMm.m[12] -= origMm.x;
                    bakedPivotMm.m[13] -= origMm.y;
                    bakedPivotMm.m[14] -= origMm.z;
                    after.pivot = SceneFrame::fromMm(bakedPivotMm);
                }
                after.meshIndex = cloneMeshIndex(origSlotMi);
                if (hasOrig && after.meshIndex != kInvalidU32 && canonicalMeshesMut_ && after.meshIndex < canonicalMeshesMut_->size()) {
                    if (after.meshIndex == origSlotMi) {
                        CanonicalMesh copy = (*canonicalMeshesMut_)[origSlotMi];
                        copy.localOrigin = {0.0, 0.0, 0.0};
                        copy.provenanceId = nextCanonicalMeshProvenanceId();
                        after.meshIndex = static_cast<u32>(canonicalMeshesMut_->size());
                        canonicalMeshesMut_->push_back(std::move(copy));
                    } else {
                        (*canonicalMeshesMut_)[after.meshIndex].localOrigin = {0.0, 0.0, 0.0};
                    }
                }
                // Materialize per-material face tags from Boolean mesh palette & triMaterialIds
                if (canonicalMeshesMut_ && after.meshIndex < canonicalMeshesMut_->size()) {
                    const CanonicalMesh& bm = (*canonicalMeshesMut_)[after.meshIndex];
                    const size_t tc = bm.indices.size() / 3u;
                    if (!bm.materialPalette.empty() && bm.triMaterialIds.size() == tc) {
                        std::vector<std::vector<u32>> slotFaces(bm.materialPalette.size() + 1u);
                        for (size_t t = 0; t < tc; ++t) {
                            const u16 s = bm.triMaterialIds[t];
                            if (s < slotFaces.size()) slotFaces[s].push_back(static_cast<u32>(t));
                        }
                        std::vector<MaterialFaceTag> bakedTags;
                        const u32 maskBytes = std::max<u32>(1u, static_cast<u32>((tc + 7u) / 8u));
                        for (size_t pi = 0; pi < bm.materialPalette.size(); ++pi) {
                            const auto& fl = slotFaces[pi + 1u];
                            if (fl.empty()) continue;
                            MaterialFaceTag tag{};
                            tag.tagUid = allocateFreshGuid();
                            tag.materialId = bm.materialPalette[pi];
                            tag.faceIndices = fl;
                            tag.authoredFaceMaskBytes = maskBytes;
                            bakedTags.push_back(std::move(tag));
                        }
                        if (!bakedTags.empty()) {
                            after.materialTags = std::move(bakedTags);
                        }
                    }
                }
            }
            applyConvertedSnapInPlace(genId, after);
            if (recordUndo) {
                HistoryCustomOp op{};
                op.approxBytes = sizeof(EntitySnapshot) * 2u + snapshotHeapBytes(before) + snapshotHeapBytes(after) + 128u;
                if (before.meshIndex != kInvalidU32) op.meshLeases.push_back(before.meshIndex);
                if (after.meshIndex != kInvalidU32)  op.meshLeases.push_back(after.meshIndex);
                auto restore = [targetGuid](SceneStore& self, const EntitySnapshot& snap) {
                    if (const EntityId e = self.findByGuid(targetGuid); e.isValid()) {
                        self.applyConvertedSnapInPlace(e, snap);
                        self.selectSingle(e);
                    }
                };
                op.sceneUndoFn = [restore, before](SceneStore& self) { restore(self, before); };
                op.sceneRedoFn = [restore, after = std::move(after)](SceneStore& self) { restore(self, after); };
                hist.ops.push_back(std::move(op));
                commitHistory(std::move(hist));
            }
            baked.push_back(genId);
            setSelection(baked);
            return baked;
        }
    }

    // Helper to disable + hide baked generator in one Undo so consumed child sources never double-render!
    auto disableAndHideGenerator = [&](HistoryEntry& hist) {
        const bool wasEnabled = (flags_[gSlot] & kEntityEnabled) != 0;
        const bool wasVisible = (flags_[gSlot] & kEntityVisible) != 0;
        if (wasEnabled) {
            setEnabled(genId, false);
            if (recordUndo) {
                hist.ops.push_back(HistoryEntityMetaOp::make<bool>(guids_[gSlot], EntityMetaField::Enabled, true, false));
            }
        }
        if (wasVisible) {
            setVisible(genId, false);
            if (recordUndo) {
                hist.ops.push_back(HistoryEntityMetaOp::make<bool>(guids_[gSlot], EntityMetaField::Visible, true, false));
            }
        }
    };

    // StockAsset whose meshes live on child entities (e.g. UI-created Stock Car / Human)
    if (k == EntityKind::StockAsset && meshIndices_[gSlot] == kInvalidU32) {
        std::vector<EvaluatedOccurrence> occs;
        for (EntityId ch : childrenOf(genId)) {
            collectSubtreeMeshes(ch, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled, occs, 0);
        }
        if (!occs.empty()) {
            const EntityId genParent = parentOf(genId);
            const u32 gpSlot = genParent.isValid() ? handles_.toDense(genParent) : kInvalidU32;
            const Mat4d invParentW = (gpSlot != kInvalidU32) ? Mat4d::inverseAffine(worldTransforms_[gpSlot].metres()) : Mat4d::identity();
            const std::string baseName = names_[gSlot].empty() ? "Stock" : names_[gSlot];
            HistoryEntry hist{};
            hist.label = "Make Editable";
            EntityId containerParent = genParent;
            Mat4d invContainerW = invParentW;
            if (occs.size() > 1) {
                EntityCreateDesc gd{};
                gd.name   = baseName + "_Editable";
                gd.kind   = EntityKind::Group;
                gd.parent = genParent;
                gd.local  = localTransforms_[gSlot];
                gd.pivot  = localPivots_[gSlot];
                gd.flags  = kEntityVisible | kEntityEnabled;
                containerParent = createEntity(gd);
                worldTransforms_[handles_.toDense(containerParent)] = worldTransforms_[gSlot];
                invContainerW = Mat4d::inverseAffine(worldTransforms_[gSlot].metres());
                baked.push_back(containerParent);
                if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(containerParent)});
            }
            for (size_t i = 0; i < occs.size(); ++i) {
                const auto& occ = occs[i];
                EntityCreateDesc md{};
                md.name        = (occs.size() == 1) ? (baseName + "_Editable") : (baseName + "_" + std::to_string(i + 1));
                md.kind        = EntityKind::Mesh;
                md.parent      = containerParent;
                md.local       = Mat4d::mulAffine(invContainerW, occ.world);
                const Vec3d origM = (occ.meshIndex != kInvalidU32 && canonicalMeshesMut_ &&
                                     occ.meshIndex < canonicalMeshesMut_->size())
                                        ? (*canonicalMeshesMut_)[occ.meshIndex].localOrigin
                                        : Vec3d{0.0, 0.0, 0.0};
                const bool hasOrig = (origM.x != 0.0 || origM.y != 0.0 || origM.z != 0.0);
                if (hasOrig) {
                    const Vec3d origMm = origM * 1000.0;
                    md.pivot = SceneFrame::fromMm(Mat4d::mulAffine(Mat4d::translation({-origMm.x, -origMm.y, -origMm.z}), md.pivot.millimetres()));
                }
                md.meshIndex   = cloneMeshIndex(occ.meshIndex);
                if (hasOrig && md.meshIndex != kInvalidU32 && canonicalMeshesMut_ && md.meshIndex < canonicalMeshesMut_->size()) {
                    if (md.meshIndex == occ.meshIndex) {
                        // Keep original mesh slot untouched so Undo restores generator localOrigin (C-260).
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
                const EntityId eid = createEntity(md);
                if (auto it = materialTags_.find(occ.sourceId.raw); it != materialTags_.end() && !it->second.empty()) {
                    auto copiedTags = it->second;
                    for (auto& tg : copiedTags) tg.tagUid = allocateFreshGuid();
                    materialTags_[eid.raw] = std::move(copiedTags);
                }
                if (occs.size() == 1) baked.push_back(eid);
                if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});
            }
            disableAndHideGenerator(hist);
            if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
            if (!baked.empty()) setSelection(baked);
            return baked;
        }
    }

    // Direct CAD / Parametric surface generator bake -> standalone Mesh in 1 Undo!
    if ((k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
         k == EntityKind::Boolean || k == EntityKind::Spline ||
         k == EntityKind::Unite || k == EntityKind::ParamSolid || k == EntityKind::Plant ||
         k == EntityKind::StockAsset) &&
        (meshIndices_[gSlot] != kInvalidU32 || k == EntityKind::Plant)) {
        const EntityId genParent = parentOf(genId);
        const std::string baseName = names_[gSlot].empty() ? "Baked" : names_[gSlot];
        SceneFrame bakedLocal = localTransforms_[gSlot];
        SceneFrame bakedPivot = localPivots_[gSlot];
        const Vec3d origM = (meshIndices_[gSlot] != kInvalidU32 && canonicalMeshesMut_ &&
                             meshIndices_[gSlot] < canonicalMeshesMut_->size())
                                ? (*canonicalMeshesMut_)[meshIndices_[gSlot]].localOrigin
                                : Vec3d{0.0, 0.0, 0.0};
        const bool hasOrig = (origM.x != 0.0 || origM.y != 0.0 || origM.z != 0.0);
        if (hasOrig) {
            const Vec3d origMm = origM * 1000.0;
            Mat4d bakedLocalMm = bakedLocal.millimetres();
            const Vec3d shiftMm = bakedLocalMm.transformVector(origMm);
            bakedLocalMm.m[12] += shiftMm.x;
            bakedLocalMm.m[13] += shiftMm.y;
            bakedLocalMm.m[14] += shiftMm.z;
            bakedLocal = SceneFrame::fromMm(bakedLocalMm);
            Mat4d bakedPivotMm = bakedPivot.millimetres();
            bakedPivotMm.m[12] -= origMm.x;
            bakedPivotMm.m[13] -= origMm.y;
            bakedPivotMm.m[14] -= origMm.z;
            bakedPivot = SceneFrame::fromMm(bakedPivotMm);
            if (!bakedLocal.finite() || !bakedPivot.finite()) return baked;
        }
        EntityCreateDesc md{};
        md.name        = baseName + "_Editable";
        md.kind        = EntityKind::Mesh;
        md.parent      = genParent;
        md.local       = bakedLocal;
        md.pivot       = bakedPivot;
        md.meshIndex   = (meshIndices_[gSlot] != kInvalidU32) ? cloneMeshIndex(meshIndices_[gSlot]) : kInvalidU32;
        if (hasOrig && md.meshIndex != kInvalidU32 && canonicalMeshesMut_ && md.meshIndex < canonicalMeshesMut_->size()) {
            if (md.meshIndex == meshIndices_[gSlot]) {
                // Keep original mesh slot untouched so Undo restores generator localOrigin (C-260).
                CanonicalMesh copy = (*canonicalMeshesMut_)[meshIndices_[gSlot]];
                copy.localOrigin = {0.0, 0.0, 0.0};
                copy.provenanceId = nextCanonicalMeshProvenanceId();
                md.meshIndex = static_cast<u32>(canonicalMeshesMut_->size());
                canonicalMeshesMut_->push_back(std::move(copy));
            } else {
                (*canonicalMeshesMut_)[md.meshIndex].localOrigin = {0.0, 0.0, 0.0};
            }
        }
        md.materialId  = materialIds_[gSlot];
        md.localSphere = localSpheres_[gSlot];
        md.colorRgba8  = colorRgba8_[gSlot];
        md.roughness8  = roughness8_[gSlot];
        md.metallic8   = metallic8_[gSlot];
        md.matType     = matTypes_[gSlot];
        md.flags       = kEntityVisible | kEntityEnabled;
        const EntityId eid = createEntity(md);
        if (auto it = materialTags_.find(genId.raw); it != materialTags_.end() && !it->second.empty()) {
            auto copiedTags = it->second;
            for (auto& tg : copiedTags) tg.tagUid = allocateFreshGuid();
            materialTags_[eid.raw] = std::move(copiedTags);
        }
        baked.push_back(eid);

        HistoryEntry hist{};
        hist.label = "Make Editable";
        if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(eid)});

        disableAndHideGenerator(hist);
        if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
        setSelection(baked);
        return baked;
    }

    if (k != EntityKind::Instance && k != EntityKind::Symmetry && k != EntityKind::Cloner) return baked;

    const EntityId genParent = parentOf(genId);
    const u32 gpSlot = genParent.isValid() ? handles_.toDense(genParent) : kInvalidU32;
    const bool gpIsCloner = (gpSlot != kInvalidU32 && kinds_[gpSlot] == EntityKind::Cloner);
    const Mat4d invParentW = (gpSlot != kInvalidU32 && !gpIsCloner)
                                 ? Mat4d::inverseAffine(worldTransforms_[gpSlot].metres())
                                 : Mat4d::identity();
    const std::string baseName = names_[gSlot].empty() ? "Baked" : names_[gSlot];

    // Frame contract: Unpacking an internal Instance clones the complete independent source hierarchy
    // (preserving Groups, Meshes, ParamSplines, parameters, pivots) at the Instance's evaluated placement!
    if (k == EntityKind::Instance) {
        if (const auto* ip = instanceParams(genId); ip && ip->sourceGuid.isValid()) {
            const EntityId src = findByGuid(ip->sourceGuid);
            if (src.isValid() && src != genId && !isAncestorOf(src, genId)) {
                const auto srcTree = subtreeOf(src);
                if (!srcTree.empty()) {
                    std::unordered_map<Guid128, Guid128, Guid128Hash> remap;
                    remap.reserve(srcTree.size());
                    std::vector<EntitySnapshot> snaps;
                    snaps.reserve(srcTree.size());
                    for (EntityId sid : srcTree) {
                        EntitySnapshot sn = snapshotEntity(sid);
                        remap.emplace(sn.guid, allocateFreshGuid());
                        snaps.push_back(std::move(sn));
                    }

                    const u32 srcSlot = handles_.toDense(src);
                    const Mat4d genWorld = worldTransforms_[gSlot].metres();
                    const Mat4d srcPivotInv = Mat4d::inverseAffine(localPivots_[srcSlot].metres());
                    const Mat4d clonedRootWorld = Mat4d::mulAffine(genWorld, srcPivotInv);
                    const Mat4d clonedRootLocal = Mat4d::mulAffine(invParentW, clonedRootWorld);
                    const u32 ownMat = effectiveMaterialId(genId);

                    HistoryEntry hist{};
                    hist.label = "Make Editable";
                    EntityId clonedRoot = EntityId::invalid();
                    if (!prepareAuthorCopies(authorData_, snaps, remap)) return baked;

                    for (size_t si = 0; si < snaps.size(); ++si) {
                        auto& copy = snaps[si];
                        copy.guid = remap[copy.guid];
                        copy.siblingOrder = kInvalidSiblingOrder;
                        if (si == 0) {
                            copy.parentGuid = (gpSlot != kInvalidU32) ? guids_[gpSlot] : Guid128{};
                            copy.local      = clonedRootLocal;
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
                            // Owner/ancestor material on Instance overrides source material and face masks (C-113 / C54-03).
                            copy.materialId = (si == 0) ? ownMat : kInvalidU32;
                            if (ownMat < materials_.size()) copy.colorRgba8 = materials_[ownMat].previewRgba8();
                            copy.materialTags.clear();
                            if (canonicalMeshesMut_ && copy.meshIndex < canonicalMeshesMut_->size()) {
                                auto& cm = (*canonicalMeshesMut_)[copy.meshIndex];
                                cm.triMaterialIds.clear();
                                cm.materialPalette.clear();
                            }
                        }
                        copy.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
                        // Enforce Camera mutual-exclusivity on internal-Instance bake (C-68 / C38-01).
                        if (copy.kind == EntityKind::Camera && (copy.flags & kEntityEnabled) != 0u) {
                            bool hasEnabledCam = false;
                            for (u32 ci = 0; ci < count(); ++ci) {
                                if (kinds_[ci] == EntityKind::Camera && (flags_[ci] & kEntityEnabled) != 0u) {
                                    hasEnabledCam = true;
                                    break;
                                }
                            }
                            if (hasEnabledCam) copy.flags &= static_cast<u8>(~kEntityEnabled);
                        }
                        const EntityId nid = restoreEntitySnapshot(copy);
                        if (nid.isValid()) {
                            if (si == 0) clonedRoot = nid;
                            if (recordUndo) hist.ops.push_back(HistoryEntityCreateOp{snapshotEntity(nid)});
                        }
                    }

                    if (clonedRoot.isValid()) {
                        baked.push_back(clonedRoot);
                        disableAndHideGenerator(hist);
                        if (recordUndo && !hist.ops.empty()) commitHistory(std::move(hist));
                        setSelection(baked);
                        return baked;
                    }
                }
            }
        }
    }

    std::vector<EvaluatedOccurrence> occs;
    if (!collectGeneratorOccurrencesFor(genId, occs, true)) return baked;
    if (occs.empty()) return baked;
    if (availableOccurrenceBytes &&
        (occs.size() > SIZE_MAX / (sizeof(EntitySnapshot) + 256u) ||
         occs.size() * (sizeof(EntitySnapshot) + 256u) > availableOccurrenceBytes())) {
        return baked;
    }

    // In-place conversion of Cloner / Symmetry into Group (matches PWA bakeCloner, 1 Undo).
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

    // Collect existing descendants top-down then reverse to bottom-up for deletion.
    // Undo replays ops in reverse order, recreating parent descendants before children.
    std::vector<EntityId> oldDescs;
    std::vector<EntityId> queue = childrenOf(genId);
    for (size_t qi = 0; qi < queue.size(); ++qi) {
        const EntityId cid = queue[qi];
        oldDescs.push_back(cid);
        for (EntityId gc : childrenOf(cid)) queue.push_back(gc);
    }
    std::reverse(oldDescs.begin(), oldDescs.end());

    // Identify any descendants externally referenced by outside Instances/Targets/Cloners/Physics
    // so Make Editable preserves externally needed sources instead of breaking them (C-15.3 / C4-06).
    std::unordered_set<u32> oldDescSet;
    for (EntityId d : oldDescs) oldDescSet.insert(d.raw);
    std::unordered_set<u32> keepExternal;
    for (u32 i = 0; i < count(); ++i) {
        const EntityId eid = entityIds_[i];
        if (eid == genId || oldDescSet.contains(eid.raw)) continue;
        auto markIfDesc = [&](Guid128 refG) {
            if (!refG.isValid()) return;
            const EntityId refE = findByGuid(refG);
            if (refE.isValid() && oldDescSet.contains(refE.raw)) {
                for (EntityId sub : subtreeOf(refE)) {
                    if (oldDescSet.contains(sub.raw)) keepExternal.insert(sub.raw);
                }
            }
        };
        if (const auto* ip = instanceParams(eid)) markIfDesc(ip->sourceGuid);
        if (const auto* tp = targetParams(eid))   markIfDesc(tp->targetGuid);
        if (const auto* cp = clonerParams(eid))   markIfDesc(cp->targetGuid);
        if (const auto* pt = physicsTag(eid)) {
            for (const Guid128& cg : pt->colliderEntityGuids) markIfDesc(cg);
        }
    }

    std::vector<EntityId> toDestroy;
    toDestroy.reserve(oldDescs.size());
    for (EntityId desc : oldDescs) {
        if (!keepExternal.contains(desc.raw)) toDestroy.push_back(desc);
    }

    const EntitySnapshot before = snapshotEntity(genId);
    const Guid128 targetGuid = guids_[gSlot];
    const Mat4d genWorld = worldTransforms_[gSlot].metres();
    const Mat4d invGenW = Mat4d::inverseAffine(genWorld);

    HistoryEntry hist{};
    hist.label = "Make Editable";

    // Reparent top-level externally needed sources out to genParent preserving world pose before deleting oldDescs
    for (EntityId desc : oldDescs) {
        if (!keepExternal.contains(desc.raw) || !isAlive(desc)) continue;
        const EntityId par = parentOf(desc);
        if (par.isValid() && !keepExternal.contains(par.raw)) {
            const u32 ds = handles_.toDense(desc);
            const Guid128 dGuid = guids_[ds];
            const Guid128 oldPG = guids_[handles_.toDense(par)];
            const Guid128 newPG = genParent.isValid() ? guids_[handles_.toDense(genParent)] : Guid128{};
            const auto beforeLoc = localTransforms_[ds];
            if (reparentEntity(desc, genParent, true, false) && recordUndo) {
                hist.ops.push_back(HistoryReparentOp{dGuid, oldPG, newPG, beforeLoc, localTransforms_[handles_.toDense(desc)]});
            }
        }
    }

    // Freeze any surviving Targets constrained by deleted descendants BEFORE destroying them (C-24 / C11-01)
    TransformDeltaEntry freezeDelta{};
    if (freezeTargetsForRemovedEntities(toDestroy, freezeDelta) && !freezeDelta.items.empty()) {
        for (const auto& item : freezeDelta.items) setLocalTransform(item.id, item.afterLocal);
        if (recordUndo) hist.ops.push_back(std::move(freezeDelta));
    }

    for (EntityId desc : toDestroy) {
        if (!isAlive(desc)) continue;
        if (recordUndo) hist.ops.push_back(HistoryEntityDeleteOp{snapshotEntity(desc)});
        destroyEntity(desc, /*freezeTargetOwner=*/false);
    }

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
    if (recordUndo) {
        HistoryCustomOp op{};
        op.approxBytes = sizeof(EntitySnapshot) * 2u + snapshotHeapBytes(before) + snapshotHeapBytes(after) + 128u;
        auto restore = [targetGuid](SceneStore& self, const EntitySnapshot& snap) {
            if (const EntityId e = self.findByGuid(targetGuid); e.isValid()) {
                self.applyConvertedSnapInPlace(e, snap);
                self.selectSingle(e);
            }
        };
        op.sceneUndoFn = [restore, before](SceneStore& self) { restore(self, before); };
        op.sceneRedoFn = [restore, after = std::move(after)](SceneStore& self) { restore(self, after); };
        hist.ops.push_back(std::move(op));
    }

    for (size_t i = 0; i < occs.size(); ++i) {
        const auto& occ = occs[i];
        const auto& sm = srcMeta[i];
        EntityCreateDesc md{};
        md.name        = (sm.name.empty() ? std::string("Object") : sm.name) + " " + std::to_string(i + 1);
        md.kind        = EntityKind::Mesh;
        md.parent      = genId;
        md.local       = Mat4d::mulAffine(invGenW, occ.world);
        md.pivot       = sm.pivot;
        const Vec3d origM = (occ.meshIndex != kInvalidU32 && canonicalMeshesMut_ &&
                             occ.meshIndex < canonicalMeshesMut_->size())
                                ? (*canonicalMeshesMut_)[occ.meshIndex].localOrigin
                                : Vec3d{0.0, 0.0, 0.0};
        const bool hasOrig = (origM.x != 0.0 || origM.y != 0.0 || origM.z != 0.0);
        if (hasOrig) {
            const Vec3d origMm = origM * 1000.0;
            md.pivot = SceneFrame::fromMm(Mat4d::mulAffine(Mat4d::translation({-origMm.x, -origMm.y, -origMm.z}), md.pivot.millimetres()));
        }
        md.meshIndex   = cloneMeshIndex(occ.meshIndex);
        if (hasOrig && md.meshIndex != kInvalidU32 && canonicalMeshesMut_ && md.meshIndex < canonicalMeshesMut_->size()) {
            if (md.meshIndex == occ.meshIndex) {
                // Keep original mesh slot untouched so Undo restores generator localOrigin (C-260).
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
            if (undoMi < meshes.size()) meshes[undoMi] = beforeMesh;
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
