#include "geometry/clearance_kernel.hpp"
#include "scene_store_internal.hpp"
#include "core/pure_math.hpp"
#include "editor/animation_edit.hpp"
#include "geometry/boolean_kernel.hpp"
#include "geometry/fast_patch_topology.hpp"
#include "geometry/rmf_ribbon_plan.hpp"
#include "geometry/spline_generators.hpp"
#include "geometry/spline_outline_cage.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/uv_tools.hpp"

#include <cstring>
#include <span>

namespace frame {

using namespace store_detail;

// =============================================================================
// Parallel Hierarchy Evaluation
// =============================================================================

void SceneStore::ensureChildIndex() const {
    if (childIndexRevision_ == structureRevision_) return;
    const u32 n = count();
    childOffsets_.assign(static_cast<size_t>(n) + 1u, 0u);
    for (u32 parent : parentSlots_) {
        if (parent < n) ++childOffsets_[parent + 1u];
    }
    for (u32 i = 0; i < n; ++i) childOffsets_[i + 1u] += childOffsets_[i];
    childSlots_.resize(childOffsets_.back());
    std::vector<u32> cursor = childOffsets_;
    for (u32 i = 0; i < n; ++i) {
        const u32 parent = parentSlots_[i];
        if (parent < n) childSlots_[cursor[parent]++] = i;
    }
    const auto before = [&](u32 a, u32 b) {
        return siblingOrders_[a] != siblingOrders_[b]
                   ? siblingOrders_[a] < siblingOrders_[b] : a < b;
    };
    for (u32 i = 0; i < n; ++i) {
        auto first = childSlots_.begin() + childOffsets_[i];
        auto last = childSlots_.begin() + childOffsets_[i + 1u];
        if (!std::is_sorted(first, last, before)) std::sort(first, last, before);
    }
    childIndexRevision_ = structureRevision_;
}

std::span<const u32> SceneStore::childSlotsOf(u32 parentSlot) const {
    ensureChildIndex();
    if (parentSlot >= count()) return {};
    return std::span<const u32>(childSlots_).subspan(
        childOffsets_[parentSlot], childOffsets_[parentSlot + 1u] - childOffsets_[parentSlot]);
}

void SceneStore::rebuildDepthOrder() {
    const u32 n = count();
    ensureChildIndex();
    depthOrder_.clear();
    depthOrder_.reserve(n);
    hierarchyWork_.reserve(n);
    levelOffsets_.clear();
    levelOffsets_.push_back(0u);
    for (u32 i = 0; i < n; ++i) {
        if (parentSlots_[i] >= n) {
            depths_[i] = 0;
            depthOrder_.push_back(i);
        }
    }
    for (size_t begin = 0; begin < depthOrder_.size();) {
        const size_t end = depthOrder_.size();
        levelOffsets_.push_back(static_cast<u32>(end));
        for (size_t i = begin; i < end; ++i) {
            const u32 parent = depthOrder_[i];
            for (u32 child : childSlotsOf(parent)) {
                depths_[child] = depths_[parent] + 1u;
                depthOrder_.push_back(child);
            }
        }
        begin = end;
    }
    // Keep dense order within each level. The adjacency traversal above finds
    // depths in linear time, but parent-grouped sibling order can stride across
    // every SoA array during a full evaluation of round-robin hierarchies.
    hierarchyWork_.resize(n);
    std::vector<u32> cursor = levelOffsets_;
    for (u32 slot = 0; slot < n; ++slot) hierarchyWork_[cursor[depths_[slot]]++] = slot;
    depthOrder_.swap(hierarchyWork_);
    hierarchyWork_.clear();
    depthOrderDirty_ = false;
}

SceneFrame SceneStore::evaluatedFrame(u32 slot, const SceneFrame* parent, const SceneFrame* goal,
                                      const SceneFrame* sampledLocal) const {
    const auto& local = sampledLocal ? *sampledLocal : localTransforms_[slot];
    auto world = parent ? SceneFrame::compose(*parent, local) : local;
    const bool camera = kinds_[slot] == EntityKind::Camera;
    if (!goal && !camera) return world;
    // Match objectWorld. The authored camera keeps its roll, but the
    // evaluated camera levels its horizon even with no active locator.
    return SceneFrame::fromMm(orientTargetWorldFrame(world.millimetres(), localPivots_[slot].millimetres(),
                                                    goal != nullptr, goal ? goal->millimetres().translationVec() : Vec3d{},
                                                    camera));
}

u32 SceneStore::evaluateHierarchy(JobSystem& jobs) {
    const u32 n = count();
    if (n == 0) return 0;

    if (depthOrderDirty_) rebuildDepthOrder();

    if (!allTransformsDirty_ && dirtyTransformList_.empty()) {
        return 0;
    }

    bool doFull = allTransformsDirty_ || dirtyTransformList_.size() > (n / 8u);
    if (!doFull) {
        // Mark the affected descendant closure once. Direct Cloner inputs do not
        // inherit its transform, but independently dirty inputs remain roots.
        ensureChildIndex();
        for (u32 slot : dirtyTransformList_) dirtyTransform_[slot] = 2;
        for (size_t i = 0; i < dirtyTransformList_.size() && dirtyTransformList_.size() < n; ++i) {
            const u32 slot = dirtyTransformList_[i];
            if (kinds_[slot] == EntityKind::Cloner) continue;
            for (u32 child : childSlotsOf(slot)) {
                if (dirtyTransform_[child] != 2) {
                    dirtyTransform_[child] = 2;
                    dirtyTransformList_.push_back(child);
                }
            }
        }
        // A few edited roots can cover every slot. Reuse the parallel
        // depth order and dense upload only when the closure is complete.
        doFull = dirtyTransformList_.size() == n;
    }
    u32 updatedCount = 0;

    const size_t numLevels = levelOffsets_.size() > 1 ? levelOffsets_.size() - 1 : 0;
    if (doFull) {
        for (size_t lv = 0; lv < numLevels; ++lv) {
            const u32 begin = levelOffsets_[lv];
            const u32 end   = levelOffsets_[lv + 1];
            const u32 len   = end - begin;
            if (len == 0) continue;

            if (lv == 0) {
                jobs.parallelFor(len, 4096, [&](u32 a, u32 b) {
                    for (u32 k = a; k < b; ++k) {
                        const u32 slot = depthOrder_[begin + k];
                        worldTransforms_[slot] = kinds_[slot] == EntityKind::Camera
                            ? evaluatedFrame(slot, nullptr) : localTransforms_[slot];
                        dirtyTransform_[slot] = 0;
                    }
                });
            } else {
                jobs.parallelFor(len, 4096, [&](u32 a, u32 b) {
                    for (u32 k = a; k < b; ++k) {
                        const u32 slot = depthOrder_[begin + k];
                        const u32 parent = parentSlots_[slot];
                        const auto* inherited = kinds_[parent] == EntityKind::Cloner ? nullptr : &worldTransforms_[parent];
                        worldTransforms_[slot] = evaluatedFrame(slot, inherited);
                        dirtyTransform_[slot] = 0;
                    }
                });
            }
        }
        updatedCount = n;
        allTransformsDirty_ = false;
        dirtyTransformList_.clear();
        fullGpuUploadPending_ = true;
    } else {
        // Seed only roots of that closure, then traverse parent before child.
        // This is O(affected), including ordering; no full-scene scan or sort.
        hierarchyWork_.clear();
        for (u32 slot : dirtyTransformList_) {
            const u32 parent = parentSlots_[slot];
            if (parent >= n || kinds_[parent] == EntityKind::Cloner || dirtyTransform_[parent] != 2) {
                hierarchyWork_.push_back(slot);
            }
        }
        for (size_t i = 0; i < hierarchyWork_.size(); ++i) {
            const u32 slot = hierarchyWork_[i];
            const u32 parent = parentSlots_[slot];
            const auto* inherited = parent < n && kinds_[parent] != EntityKind::Cloner
                ? &worldTransforms_[parent] : nullptr;
            worldTransforms_[slot] = evaluatedFrame(slot, inherited);
            dirtyTransform_[slot] = 0;
            markDirtySlot(slot);
            if (kinds_[slot] != EntityKind::Cloner) {
                for (u32 child : childSlotsOf(slot)) hierarchyWork_.push_back(child);
            }
        }
        updatedCount = static_cast<u32>(hierarchyWork_.size());
        dirtyTransformList_.clear();
    }

    if (!targetParams_.empty()) {
        TargetGraph graph;
        if (!readTargetGraph(graph, true) || graph.rows.empty()) return updatedCount;
        const auto& rows = graph.rows;
        const auto& owners = graph.owners;
        const u32 head = editor::targetOrder(graph.rows);
        if (head == editor::TargetRow::none) return updatedCount;
        auto slot = [&](u32 i) { return handles_.toDense(owners[i]); };
        // Rebuild each constrained local frame from its authored value.
        // Reusing a previous aimed frame would accumulate rotations after
        // sparse edits. A locator may itself inherit a constrained owner.
        hierarchyWork_.clear();
        auto publish = [&](u32 i, const SceneFrame& frame) {
            worldTransforms_[i] = frame;
            markDirtySlot(i);
            dirtyTransform_[i] = 2;
            hierarchyWork_.push_back(i);
        };
        for (u32 i = head; i != editor::TargetRow::none; i = rows[i].incoming) {
            const auto& row = rows[i];
            const u32 parent = row.parent == editor::TargetRow::none ? kInvalidU32 : slot(row.parent);
            const bool constrained = row.first != editor::TargetRow::none;
            if (!constrained && (parent == kInvalidU32 || dirtyTransform_[parent] != 2)) continue;
            const u32 s = slot(i);
            const auto* inherited = parent == kInvalidU32 ? nullptr : &worldTransforms_[parent];
            const auto* goal = constrained ? &worldTransforms_[slot(row.first)] : nullptr;
            publish(s, evaluatedFrame(s, inherited, goal));
            if (constrained) ++updatedCount;
        }
        // Propagate once through remaining descendants. Every slot on a
        // dependency path has its final pose already, including children
        // with constraints of their own. Direct Cloner inputs do not inherit.
        for (size_t i = 0; i < hierarchyWork_.size(); ++i) {
            const u32 parent = hierarchyWork_[i];
            if (kinds_[parent] == EntityKind::Cloner) continue;
            for (u32 child : childSlotsOf(parent)) {
                if (dirtyTransform_[child] == 2) continue;
                publish(child, evaluatedFrame(child, &worldTransforms_[parent]));
            }
        }
        for (u32 slotIndex : hierarchyWork_) dirtyTransform_[slotIndex] = 0;
    }

    return updatedCount;
}

// =============================================================================
// Procedural CAD Generator Evaluation (SplinePatch, Extrude, Lathe, Sweep, Boolean)
// =============================================================================

bool SceneStore::uniteResolutionFits(u32 resolution, EntityId frame, std::span<const EntityId> inputs) const {
    if (!unite_kernel::valid_resolution(resolution)) return false;
    if (inputs.empty() || unite_kernel::grid_fits(resolution, 1, 1, 1)) return true;
    const auto meshes = activeSurfaceClonerMeshes();
    std::vector<EvaluatedOccurrence> occs;
    for (EntityId child : inputs) {
        if (!isAlive(child)) return false;
        collectSubtreeMeshes(child, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled,
                             occs, nullptr, false, false, true, frame);
    }
    const f64 inf = std::numeric_limits<f64>::infinity();
    Vec3d lo{inf, inf, inf}, hi{-inf, -inf, -inf};
    for (const auto& o : occs) {
        if (o.meshIndex >= meshes.size() || meshes[o.meshIndex].indices.empty()) continue;
        const auto& box = meshes[o.meshIndex].bounds;
        for (int corner = 0; corner < 8; ++corner) {
            const Vec3d p = o.world.transformPoint({corner & 1 ? box.max.x : box.min.x,
                                                   corner & 2 ? box.max.y : box.min.y,
                                                   corner & 4 ? box.max.z : box.min.z});
            lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); lo.z = std::min(lo.z, p.z);
            hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); hi.z = std::max(hi.z, p.z);
        }
    }
    if (lo.x == inf) return true;
    const Vec3d span = (hi - lo) * 1000.0;
    return unite_kernel::grid_fits(resolution, span.x, span.y, span.z);
}

bool SceneStore::organicPatchFits(u32 subdiv, EntityId id, bool uv, std::span<const EntityId> inputs) const {
    u64 cells = 0, edges = 0, vertices = 0;
    const auto add = [&](EntityId source) {
        if (const auto* summary = resolvedSplineSummary(source)) {
            cells += std::max(1u, summary->cells);
            edges += summary->segments;
            vertices += summary->vertices;
        } else if (const auto* data = splineData(source)) {
            cells += std::max<size_t>(1, data->cage.sourceCells.size());
            edges += data->cage.segments.size();
            vertices += data->cage.vertices.size();
        } else {
            ++cells;
            edges += 4;
            vertices += 4;
        }
    };
    if (inputs.empty()) add(id);
    else for (auto input : inputs) add(input);
    return patch_lod::organicFits(subdiv, cells, edges, vertices, uv, patch_lod::resources(), false);
}

SplineDisplayPlan SceneStore::splineDisplayPlan(EntityId id, const SplineNodeData& source) const {
    if (!isAlive(id) || lastCadEvalGenRev_ != cadGeneratorRevision_ || lastCadEvalStructRev_ != cadStructureRevision_)
        return {};
    EntityId owner = id;
    if (kinds_[toDense(id)] == EntityKind::Spline && !source.isSurfacePatch) {
        owner = parentOf(id);
        if (!owner.isValid() || kinds_[toDense(owner)] != EntityKind::SplinePatch) return {};
    }
    const auto* summary = resolvedSplineSummary(owner);
    const u32 slot = toDense(owner);
    if (!summary || !summary->cells || !(flags_[slot] & kEntityEnabled) || meshIndices_[slot] == kInvalidU32 ||
        summary->vertices != source.cage.vertices.size() || summary->segments != source.cage.segments.size()) return {};
    if (!summary->refinedEdges.empty() && summary->refinedEdges.size() == summary->segments)
        return {summary->refinedEdges, 0};
    const auto options = splinePatchOptions(owner);
    if (options.mode == SplinePatchMode::Organic)
        return {{}, summary->activeLod ? summary->activeLod : patch_lod::organic(options.subdiv, 1.)};
    return {};
}

SplinePatchOptions SceneStore::splinePatchOptions(EntityId id) const {
    SplinePatchOptions opts{};
    if (const auto* sp = splinePatchParams(id)) {
        opts.mode = sp->mode;
        opts.subdiv = sp->subdiv;
        opts.autoLod = sp->autoLod;
        if (sp->hasPatchUV) opts.patchUV = &sp->patchUV;
    } else if (const auto* sd = splineData(id)) {
        opts.mode = sd->patchMode;
        opts.subdiv = sd->subdiv;
        opts.autoLod = sd->autoLod;
    }
    if (opts.autoLod) {
        if (const auto* summary = resolvedSplineSummary(id)) opts.lodScale = summary->lodScale();
    }
    return opts;
}

bool SceneStore::updateSplinePatchAutoLod(Vec3d cameraWorldPos, f64 fovYRad, f64 viewportHeightPx,
                                          bool isOrtho, f64 orthoHeight) {
    const auto view = AutoLodView::fromMetres(cameraWorldPos, fovYRad, viewportHeightPx, isOrtho, orthoHeight);
    return updateSplinePatchAutoLodViews({&view, 1});
}

bool SceneStore::updateSplinePatchAutoLodViews(std::span<const AutoLodView> views, bool componentEdit) {
    if (resolvedSplineSummaries_.empty() || (views.empty() && !componentEdit)) return false;
    const std::array revisions{structureRevision_, transformRevision_, visibilityRevision_, materialRevision_,
                               cadGeneratorRevision_, componentEdit ? selectionRevision_ : u64{0}};
    if (revisions == lastLodRevisions_ &&
        std::equal(views.begin(), views.end(), lastLodViews_.begin(), lastLodViews_.end())) return false;
    lastLodViews_.assign(views.begin(), views.end());
    lastLodRevisions_ = revisions;

    std::unordered_set<u32> editing;
    if (componentEdit) for (EntityId id : selectionOrder()) {
        editing.insert(id.raw);
        if (const EntityId p = parentOf(id); p.isValid()) editing.insert(p.raw);
    }
    const auto needsFull = [&](EntityId id) {
        if (componentEdit && editing.contains(id.raw)) return true;
        auto it = materialTags_.find(id.raw);
        if (it != materialTags_.end())
            for (const auto& tag : it->second) if (!tag.faceIndices.empty() || tag.hasCells()) return true;
        return false;
    };
    const auto measure = [&](patch_lod::Profile profile, const Mat4d& world, BoundingSphere4f sphere) {
        if (views.empty()) return 0u; // Freeze unedited surfaces during camera input.
        const auto scale = world.maxAxisScale();
        const auto center = world.transformPoint({sphere.x, sphere.y, sphere.z});
        return patch_lod::select(profile, center * 1000, sphere.r * scale * 1000, scale, views);
    };

    // The last published list includes visible primary meshes as well as nested copies.
    // Accumulate only owners that actually have multiple levels, once per changed view.
    std::unordered_map<u32, u32> visible;
    for (const auto& occ : lastEvaluatedOccurrences_) {
        const auto* source = resolvedSplineSummary(occ.sourceId);
        if (!source || source->lod.full <= 1) continue;
        auto& tier = visible[occ.sourceId.raw];
        if (tier == source->lod.full) continue;
        tier = needsFull(occ.ownerId) ? source->lod.full
            : std::max(tier, measure(source->lod, occ.world, occ.localSphere));
    }

    bool changed = false;
    for (auto& [raw, surface] : resolvedSplineSummaries_) {
        const EntityId id{raw};
        if (surface.lod.full <= 1 || !isAlive(id)) continue;
        const auto slot = handles_.toDense(id);
        if (!(flags_[slot] & kEntityEnabled)) continue;
        const auto found = visible.find(raw);
        auto level = found != visible.end() ? found->second
            : measure(surface.lod, placedEntityWorld(id, worldTransforms_[slot].metres()), localSpheres_[slot]);
        if (needsFull(id)) level = surface.lod.full;
        for (u32 p = parentSlots_[slot]; p != kInvalidU32; p = parentSlots_[p]) {
            if ((flags_[p] & kEntityEnabled) && (kinds_[p] == EntityKind::Boolean || kinds_[p] == EntityKind::Unite)) {
                level = surface.lod.full;
                break;
            }
        }
        if (!level) continue;
        if (level == surface.lod.full) level = 0;
        if (surface.requestedLod == level) continue;
        surface.requestedLod = level;
        pendingAutoLodEntities_.insert(raw);
        changed = true;
    }
    return changed;
}

bool SceneStore::restoreSplinePatchFullLod() {
    bool changed = false;
    for (auto& [raw, surface] : resolvedSplineSummaries_) {
        if (!surface.requestedLod || !isAlive(EntityId{raw})) continue;
        surface.requestedLod = 0;
        pendingAutoLodEntities_.insert(raw);
        changed = true;
    }
    if (changed) lastLodViews_.clear();
    return changed;
}

// Commands consume the dirty revisions synchronously. Publish changed slots
// here so the next viewport frame does not miss an already evaluated edit.
void SceneStore::publishCad(std::vector<CanonicalMesh>& meshes, JobSystem* jobs,
                            const cad::QuadPatchGpuSolveFn& quadPatchGpuFn) {
    if (!hasCadGenerators()) return;
    std::vector<u32> rebuilt;
    evaluateCadGenerators(meshes, rebuilt, hostPatchEvaluator, quadPatchGpuFn, jobs);
    if (!rebuilt.empty() && hostPatchPublisher && canonicalMeshesMut_ == &meshes) hostPatchPublisher(rebuilt);
}

bool SceneStore::hasReducedPatchMeshes() const {
    return std::any_of(resolvedSplineSummaries_.begin(), resolvedSplineSummaries_.end(),
                       [](const auto& row) { return row.second.activeLod || row.second.requestedLod; });
}

// Geometry consumers must resolve detail before borrowing any mesh references.
// A history lease may cause the evaluator to allocate a different slot.
bool SceneStore::ensureFullPatchMeshes(std::vector<CanonicalMesh>& meshes, std::span<const EntityId> owners) {
    bool changed = false;
    for (const auto id : owners) {
        auto it = resolvedSplineSummaries_.find(id.raw);
        if (it == resolvedSplineSummaries_.end()) continue;
        auto& surface = it->second;
        if (!surface.activeLod && !surface.requestedLod) continue;
        surface.requestedLod = 0;
        pendingAutoLodEntities_.insert(id.raw);
        changed = true;
    }
    if (!changed) return true;
    lastLodViews_.clear();
    publishCad(meshes);
    for (const auto id : owners) {
        const auto* surface = resolvedSplineSummary(id);
        if (!surface || surface->activeLod) return false;
    }
    return true;
}

bool SceneStore::ensureFullPatchMeshes(std::vector<CanonicalMesh>& meshes, EntityId only) {
    if (only.isValid()) return ensureFullPatchMeshes(meshes, std::span{&only, 1u});
    if (!restoreSplinePatchFullLod() && pendingAutoLodEntities_.empty()) return true;
    publishCad(meshes);
    for (const auto& [raw, surface] : resolvedSplineSummaries_) {
        if (surface.activeLod && isAlive(EntityId{raw}) &&
            (flags_[handles_.toDense(EntityId{raw})] & kEntityEnabled)) return false;
    }
    return true;
}

editor::ProfileNode SceneStore::profileNode(u32 slot) const {
    const auto kind = kinds_[slot];
    u32 source = kInvalidU32;
    if (kind == EntityKind::Instance && (flags_[slot] & kEntityEnabled)) {
        const auto* link = instanceParams(entityIds_[slot]);
        if (link && link->sourceGuid.isValid()) {
            const auto id = findByGuid(link->sourceGuid);
            if (isAlive(id)) source = toDense(id);
        }
    }
    return editor::profileInput(kind, source, kind == EntityKind::Group ? childSlotsOf(slot) : std::span<const u32>{});
}

bool SceneStore::ensureProfileUsers() {
    if (profileGraphRevision_ == cadStructureRevision_) return true;
    profileUsers_.clear();
    if (splinePatchParams_.empty() && extrudeParams_.empty() &&
        latheParams_.empty() && sweepParams_.empty()) {
        profileGraphRevision_ = cadStructureRevision_;
        return true;
    }
    for (u32 g = 0; g < count(); ++g) {
        const auto type = kinds_[g];
        if (!editor::profileGenerator(type)) continue;
        const auto owner = entityIds_[g].raw;
        if (!editor::visitProfileDependencies(type, childSlotsOf(g),
                [this](u32 slot) { return profileNode(slot); },
                [&](u32 slot, CadChange input) {
                    profileUsers_.emplace(entityIds_[slot].raw, CadConsumer{owner, input});
                })) {
            profileUsers_.clear();
            profileGraphRevision_ = 0;
            return false;
        }
    }
    profileGraphRevision_ = cadStructureRevision_;
    return true;
}

void SceneStore::queueScopedCadOwner(EntityId target) {
    if (!target.isValid() || !isAlive(target)) return;
    if (lastCadEvalStructRev_ == cadStructureRevision_ &&
        (lastCadEvalGenRev_ == cadGeneratorRevision_ || scopedCadRevision_ == cadGeneratorRevision_)) {
        pendingCadOwners_.insert(target.raw);
        scopedCadRevision_ = ++cadGeneratorRevision_;
    } else {
        ++cadGeneratorRevision_;
    }
}

void SceneStore::collectDependentCsgOwners(std::span<const u32> seedSlots, bool includeSeedSelf,
                                           std::vector<u32>& outCsgSlots) const {
    outCsgSlots.clear();
    if (seedSlots.empty() || (booleanParams_.empty() && uniteParams_.empty())) return;
    const u32 n = count();
    std::unordered_set<u32> visited;
    std::unordered_set<u32> seenCsg;
    std::vector<u32> queue;
    queue.reserve(seedSlots.size() * 2u + 8u);

    auto recordCsg = [&](u32 s) {
        if ((kinds_[s] == EntityKind::Boolean || kinds_[s] == EntityKind::Unite) && seenCsg.insert(s).second) {
            outCsgSlots.push_back(s);
        }
    };

    for (u32 s : seedSlots) {
        if (s < n && visited.insert(s).second) {
            queue.push_back(s);
            if (includeSeedSelf) recordCsg(s);
        }
    }

    const bool hasRefs = !instanceParams_.empty() || !clonerParams_.empty();
    std::unordered_set<Guid128, Guid128Hash> waveGuids;
    size_t head = 0u;
    while (head < queue.size()) {
        waveGuids.clear();
        const size_t waveEnd = queue.size();
        for (; head < waveEnd; ++head) {
            const u32 start = queue[head];
            if (hasRefs) waveGuids.insert(guids_[start]);
            u32 p = parentSlots_[start];
            u32 guard = 0u;
            while (p < n && guard++ < n) {
                if (!visited.insert(p).second) break;
                recordCsg(p);
                if (hasRefs) waveGuids.insert(guids_[p]);
                p = parentSlots_[p];
            }
        }
        if (!hasRefs || waveGuids.empty()) break;
        for (const auto& [rawId, ip] : instanceParams_) {
            if (!ip.sourceGuid.isValid() || !waveGuids.contains(ip.sourceGuid)) continue;
            const EntityId iid{rawId};
            if (!isAlive(iid)) continue;
            const u32 iSlot = handles_.toDense(iid);
            if (iSlot < n && visited.insert(iSlot).second) {
                queue.push_back(iSlot);
            }
        }
        for (const auto& [rawId, cp] : clonerParams_) {
            if (cp.mode != ClonerMode::Surface || !cp.targetGuid.isValid() || !waveGuids.contains(cp.targetGuid)) continue;
            const EntityId cid{rawId};
            if (!isAlive(cid)) continue;
            const u32 cSlot = handles_.toDense(cid);
            if (cSlot < n && visited.insert(cSlot).second) {
                queue.push_back(cSlot);
            }
        }
    }
}

void SceneStore::changeCadInput(EntityId id, CadChange change) {
    if (!hasCadGenerators()) return;
    // A structural change or an unclassified edit owns the whole next pass.
    // A later local edit cannot narrow that pass, including during replay.
    if (lastCadEvalStructRev_ != cadStructureRevision_ ||
        (lastCadEvalGenRev_ != cadGeneratorRevision_ && scopedCadRevision_ != cadGeneratorRevision_)) {
        if (change == CadChange::Geometry) ++cadGeneratorRevision_;
        return;
    }
    const u32 slot = toDense(id);
    const auto kind = kinds_[slot];
    const bool own = change == CadChange::Geometry || (change == CadChange::Pivot && kind == EntityKind::Lathe);
    const bool profile = kind == EntityKind::Spline || kind == EntityKind::ParamSpline ||
                         kind == EntityKind::Instance || kind == EntityKind::Group;
    if (!own && !profile) return;
    if (profile && !ensureProfileUsers()) {
        markCadDirty();
        return;
    }
    bool affected = own;
    if (own) {
        if ((flags_[slot] & kEntityEnabled) == 0u) dirtyWhileDisabledCad_.insert(id.raw);
        pendingCadOwners_.insert(id.raw);
    }
    if (profile) {
        const auto [first, end] = profileUsers_.equal_range(id.raw);
        for (auto it = first; it != end; ++it) if (it->second.change == change) {
            const EntityId ownerId{it->second.owner};
            if (isAlive(ownerId) && (flags_[handles_.toDense(ownerId)] & kEntityEnabled) == 0u) {
                dirtyWhileDisabledCad_.insert(ownerId.raw);
            }
            pendingCadOwners_.insert(it->second.owner);
            affected = true;
        }
    }
    if (affected) scopedCadRevision_ = ++cadGeneratorRevision_;
}

bool SceneStore::canPreviewSweep(EntityId id) const {
    if (!id.isValid() || !isAlive(id)) return false;
    const u32 slot = handles_.toDense(id);
    if (kinds_[slot] != EntityKind::Spline) return false;
    const auto* sd = splineData(id);
    if (!sd || sd->isSurfacePatch) return false;
    const EntityId sweepId = parentOf(id);
    if (!sweepId.isValid() || !isAlive(sweepId)) return false;
    const u32 sweepSlot = handles_.toDense(sweepId);
    if (kinds_[sweepSlot] != EntityKind::Sweep) return false;
    if (morphTags_.contains(id.raw) || morphTags_.contains(sweepId.raw) ||
        physicsTags_.contains(id.raw) || physicsTags_.contains(sweepId.raw) ||
        curvatureTags_.contains(sweepId.raw) || quadPatchTags_.contains(sweepId.raw)) {
        return false;
    }
    u32 guard = 0u;
    for (EntityId anc = parentOf(sweepId); anc.isValid() && isAlive(anc) && guard++ < count(); anc = parentOf(anc)) {
        const EntityKind ak = kinds_[handles_.toDense(anc)];
        if (ak == EntityKind::SplinePatch || ak == EntityKind::Extrude ||
            ak == EntityKind::Lathe || ak == EntityKind::Sweep ||
            ak == EntityKind::Boolean || ak == EntityKind::Unite) {
            return false;
        }
    }
    const Guid128 splineGuid = guids_[slot];
    const Guid128 sweepGuid  = guids_[sweepSlot];
    for (const auto& [_, link] : instanceParams_) {
        if (link.sourceGuid == splineGuid || link.sourceGuid == sweepGuid) return false;
    }
    return true;
}

bool SceneStore::queueSweepPreview(EntityId id, SplineCageData cage) {
    if (!pendingSweepPreviews_.empty() && sweepPreviewHistoryRev_ != historyReplayRevision_) {
        clearSweepPreview();
    }
    if (!canPreviewSweep(id)) return false;
    pendingSweepPreviews_[id.raw] = std::move(cage);
    sweepPreviewHistoryRev_ = historyReplayRevision_;
    changeCadInput(id, CadChange::Geometry);
    return true;
}

bool SceneStore::clearSweepPreview(EntityId id) {
    if (pendingSweepPreviews_.empty()) {
        sweepPreviewHistoryRev_ = historyReplayRevision_;
        return false;
    }
    const bool historyMoved = (sweepPreviewHistoryRev_ != historyReplayRevision_);
    if (!id.isValid() || historyMoved) {
        std::vector<u32> cleared;
        cleared.reserve(pendingSweepPreviews_.size());
        for (const auto& [raw, _] : pendingSweepPreviews_) cleared.push_back(raw);
        pendingSweepPreviews_.clear();
        sweepPreviewHistoryRev_ = historyReplayRevision_;
        for (u32 raw : cleared) {
            const EntityId eid{raw};
            if (isAlive(eid)) changeCadInput(eid, CadChange::Geometry);
        }
        return !cleared.empty();
    }
    if (pendingSweepPreviews_.erase(id.raw) == 0u) return false;
    if (isAlive(id)) changeCadInput(id, CadChange::Geometry);
    return true;
}

const SplineCageData* SceneStore::sweepPreviewCage(EntityId id) const {
    if (!id.isValid() || pendingSweepPreviews_.empty() || sweepPreviewHistoryRev_ != historyReplayRevision_) {
        return nullptr;
    }
    auto it = pendingSweepPreviews_.find(id.raw);
    return it != pendingSweepPreviews_.end() ? &it->second : nullptr;
}

std::vector<std::string> SceneStore::buildCageCellKeys(const SplineCageData& cage, std::string_view prefix) {
    std::vector<std::string> keys;
    if (cage.vertices.empty()) return keys;
    const std::vector<SplineCell>* cellsPtr = &cage.sourceCells;
    std::vector<SplineCell> inferred;
    if (cellsPtr->empty()) {
        SplineCageData mmCage = cage;
        rescaleSplineCage(mmCage, 1000.0);
        inferred = resolveSplineCells(mmCage);
        cellsPtr = &inferred;
    }
    keys.reserve(cellsPtr->size());
    std::vector<std::string> edges;
    for (const auto& cell : *cellsPtr) {
        edges.clear();
        for (const auto& loop : cell.loops) {
            for (auto ref : loop) {
                if (ref.edge >= cage.segments.size()) continue;
                const auto& edge = cage.segments[ref.edge].id;
                edges.push_back(edge.empty() ? "e" + std::to_string(ref.edge) : edge);
            }
        }
        std::sort(edges.begin(), edges.end());
        auto endIt = std::unique(edges.begin(), edges.end());
        auto& key = keys.emplace_back();
        for (auto it = edges.begin(); it != endIt; ++it) {
            if (!key.empty()) key += ',';
            if (!prefix.empty()) {
                key += prefix;
                key += '|';
            }
            key += *it;
        }
    }
    return keys;
}

bool SceneStore::ensureExtrudeCellMesh(EntityId id, std::vector<CanonicalMesh>& meshes) {
    if (!isAlive(id)) return false;
    const u32 slot = handles_.toDense(id);
    if (kinds_[slot] != EntityKind::Extrude) return false;
    const u32 curMi = meshIndices_[slot];
    if (curMi < meshes.size()) {
        const auto& cur = meshes[curMi];
        if (!cur.indices.empty() && cur.triCellIds.size() == cur.indices.size() / 3u) return true;
    }
    ProfileSurface source{};
    if (!buildGeneratorCage(id, source, ProfilePurpose::Inspect) || source.cage.vertices.empty()) return false;
    SplineCageData shifted;
    Vec3d origin{};
    SplineCageData::Bounds controls{};
    const SplineCageData* src = &source.cage;
    if (fast_patch::controlOrigin(source.cage, origin, &controls, 0.001, true)) {
        shifted = source.cage;
        for (auto& v : shifted.vertices) v.pos = v.pos - origin;
        src = &shifted;
    }
    CanonicalMesh generated{};
    bool ok = false;
    if (hostPatchEvaluator) {
        RmfRibbonWork work;
        ok = work.prepare(*src, {}, nullptr) && hostPatchEvaluator(work, generated);
    } else {
        SplinePatchOptions opts{};
        opts.coordScale = 1000.0;
        ok = evaluateSplinePatch(*src, opts, generated);
    }
    if (!ok || generated.indices.empty()) return false;
    generated.localOrigin = origin;
    generated.name = names_[slot];
    if (curMi < meshes.size()) {
        if (meshes[curMi].hasAuthoredUv && uv_tools::projectUvBox(generated) && meshes[curMi].hasCustomUvProjection) {
            generated.uvProjectionMatrix = meshes[curMi].uvProjectionMatrix;
            generated.hasCustomUvProjection = true;
        } else if (meshes[curMi].hasCustomUvProjection) {
            generated.uvProjectionMatrix = meshes[curMi].uvProjectionMatrix;
            generated.hasCustomUvProjection = true;
        }
    }
    generated.provenanceId = nextCanonicalMeshProvenanceId();
    u32 targetMi = curMi;
    const bool shared = (curMi < meshes.size()) && isMeshSlotShared(id, curMi, true);
    if (curMi >= meshes.size() || shared) {
        if (appendMeshFn_ && canonicalMeshesMut_ == &meshes) {
            targetMi = appendMeshFn_(std::move(generated));
        } else {
            targetMi = static_cast<u32>(meshes.size());
            meshes.push_back(std::move(generated));
        }
    } else {
        meshes[targetMi] = std::move(generated);
    }
    assignMeshIndexSlot(slot, targetMi);
    ++meshSlotRev_[targetMi];
    if (meshes[targetMi].hasLocalOrigin()) {
        entityMeshLocalOrigin_[id.raw] = meshes[targetMi].localOrigin;
    } else if (!entityMeshLocalOrigin_.empty()) {
        entityMeshLocalOrigin_.erase(id.raw);
    }
    resolvedSplineSummaries_[id.raw].controls = controls;
    localSpheres_[slot] = meshes[targetMi].sphere;
    markDirtySlot(slot);
    fullGpuUploadPending_ = true;
    if (hostPatchPublisher && canonicalMeshesMut_ == &meshes) hostPatchPublisher({&targetMi, 1u});
    return true;
}

bool SceneStore::visitProfileCages(EntityId owner, EntityId child,
    const std::function<void(const SplineCageData&, const Mat4d&)>& visit,
    std::vector<std::string>* sourcePaths,
    bool allowSweepPreview) const {
    if (!isAlive(child) || (owner.isValid() && !isAlive(owner))) return false;
    const bool groups = !owner.isValid() || kinds_[toDense(owner)] == EntityKind::SplinePatch;
    const bool useSweepPreviews = allowSweepPreview && !pendingSweepPreviews_.empty() &&
                                  sweepPreviewHistoryRev_ == historyReplayRevision_;
    bool valid = true;
    const bool walked = editor::visitProfiles(toDense(child), groups,
        [this](u32 slot) { return profileNode(slot); }, [&](editor::ProfilePath walk) {
            if (!valid) return;
            const auto path = walk.slots;
            const EntityId source = entityIds_[path.back()];
            const SplineCageData* cagePtr = nullptr;
            if (useSweepPreviews && path.size() == 1u) {
                if (auto pit = pendingSweepPreviews_.find(source.raw); pit != pendingSweepPreviews_.end()) {
                    cagePtr = &pit->second;
                }
            }
            if (!cagePtr) {
                const auto* data = splineData(source);
                if (!data) return;
                cagePtr = &data->cage;
            }
            const auto relative = objectRelativeFrame(source, owner, path);
            if (!relative) {
                valid = false;
                return;
            }
            if (sourcePaths && !cagePtr->vertices.empty()) {
                auto& prefix = sourcePaths->emplace_back(guids_[path.back()].toHex());
                walk.eachInstance([&](u32 slot) { prefix += "/" + guids_[slot].toHex(); });
            }
            visit(*cagePtr, relative->metres());
        });
    return walked && valid;
}

void SceneStore::collectSplineCagesInGenSpace(EntityId genId, EntityId childId,
                                             std::vector<SplineCageData>& outCages,
                                             std::vector<std::string>* sourcePaths,
                                             bool allowSweepPreview) const {
    const auto prior = outCages.size();
    const bool valid = visitProfileCages(genId, childId, [&](const SplineCageData& src, const Mat4d& rel) {
        if (src.vertices.empty()) return;
        SplineCageData c = src;
        for (auto& v : c.vertices) v.pos = rel.transformPoint(v.pos);
        for (auto& s : c.segments) {
            s.ha = rel.transformVector(s.ha);
            s.hb = rel.transformVector(s.hb);
        }
        for (auto& h : c.freeHandles) {
            h.in = rel.transformVector(h.in);
            h.out = rel.transformVector(h.out);
        }
        outCages.push_back(std::move(c));
    }, sourcePaths, allowSweepPreview);
    if (!valid) {
        outCages.resize(prior);
        if (sourcePaths) sourcePaths->resize(prior);
    }
}

void SceneStore::collectPatchSources(EntityId owner, std::vector<SplineCageData>& cages,
                                     std::vector<std::string>* paths, std::vector<EntityId>* consumed,
                                     std::vector<EntityId>* editable) const {
    const u32 slot = toDense(owner);
    const EntityKind kind = kinds_[slot];
    if (const auto* sd = splineData(owner); sd && !sd->cage.vertices.empty() &&
        (kind == EntityKind::SplinePatch || (kind == EntityKind::Spline && sd->isSurfacePatch))) {
        cages.push_back(sd->cage);
        if (editable) editable->push_back(owner);
        if (paths) paths->push_back(guids_[slot].toHex());
    }
    if (kind != EntityKind::SplinePatch) return;
    for (auto child : childrenOf(owner)) {
        const auto before = cages.size();
        collectSplineCagesInGenSpace(owner, child, cages, paths);
        if (consumed && cages.size() != before) consumed->push_back(child);
        if (editable) {
            // An Instance may expand to several cages. Keep their slots so
            // later direct sources retain their global triangle-cell indices.
            const auto id = kinds_[toDense(child)] == EntityKind::Spline ? child : EntityId::invalid();
            editable->resize(cages.size(), id);
        }
    }
}

bool SceneStore::resolvePatchCells(EntityId surface, std::span<const u32> cells,
    const std::function<bool(EntityId, std::span<const SplineCell>, std::span<const u32>)>& visit,
    std::string& error) const {
    if (!isAlive(surface) || cells.empty() || !visit) return false;
    std::vector<SplineCageData> cages;
    std::vector<EntityId> sources;
    collectPatchSources(surface, cages, nullptr, nullptr, &sources);
    std::vector<u32> ordered(cells.begin(), cells.end());
    std::sort(ordered.begin(), ordered.end());
    size_t offset = 0, first = 0;
    for (size_t i = 0; i < cages.size() && first < ordered.size(); ++i) {
        auto& cage = cages[i];
        if (cage.sourceCells.empty()) {
            // Single-source evaluation rebases before resolving. Merged
            // surfaces resolve each transformed source before concatenation.
            Vec3d origin{};
            if (cages.size() == 1 && fast_patch::controlOrigin(cage, origin, nullptr, .001))
                for (auto& v : cage.vertices) v.pos = v.pos - origin;
            rescaleSplineCage(cage, 1000.);
            cage.sourceCells = resolveSplineCells(cage);
        }
        size_t last = first;
        while (last < ordered.size() && ordered[last] < offset + cage.sourceCells.size()) {
            ordered[last] -= static_cast<u32>(offset);
            ++last;
        }
        if (last != first) {
            if (!sources[i].isValid()) { error = "Select an editable spline for these Patch cells"; return false; }
            if (!visit(sources[i], cage.sourceCells, std::span(ordered).subspan(first, last - first))) return false;
        }
        first = last;
        offset += cage.sourceCells.size();
    }
    if (first != ordered.size()) { error = "Choose existing spline cells"; return false; }
    return true;
}

// Resolve in millimetres once per source. Keep GUID paths independent of the
// temporary c0:/c1: merge prefixes and offset edge refs only after keying.
bool SceneStore::resolvePatchSources(EntityId owner, SplineCageData* surface, std::vector<std::string>* keys) const {
    std::vector<SplineCageData> cages;
    std::vector<std::string> sources, edges;
    collectPatchSources(owner, cages, keys ? &sources : nullptr);
    if (cages.empty()) return false;
    const bool merge = surface && cages.size() > 1;
    if (merge) for (auto& cage : cages) rescaleSplineCage(cage, 1000.);
    for (size_t i = 0; i < cages.size(); ++i) {
        auto& cage = cages[i];
        const bool single = surface && !merge;
        const bool infer = cage.sourceCells.empty() && (merge || keys);
        if (single && infer) *surface = cage; // Preserve authored metre coordinates exactly.
        if (infer) {
            if (!merge) rescaleSplineCage(cage, 1000.);
            cage.sourceCells = resolveSplineCells(cage);
        }
        if (keys) for (const auto& cell : cage.sourceCells) {
            edges.clear();
            for (const auto& loop : cell.loops) for (auto ref : loop) {
                if (ref.edge >= cage.segments.size()) continue;
                const auto& edge = cage.segments[ref.edge].id;
                edges.push_back(edge.empty() ? "e" + std::to_string(ref.edge) : edge);
            }
            std::sort(edges.begin(), edges.end());
            auto& key = keys->emplace_back();
            for (auto it = edges.begin(), end = std::unique(edges.begin(), edges.end()); it != end; ++it) {
                if (!key.empty()) key += ',';
                key += sources[i];
                key += '|';
                key += *it;
            }
        }
        if (single) {
            // Rebased evaluation resolves after shifting, unlike authoring masks.
            Vec3d origin;
            if (!infer) *surface = std::move(cage);
            else if (!fast_patch::controlOrigin(*surface, origin, nullptr, .001)) surface->sourceCells = std::move(cage.sourceCells);
        }
    }
    if (merge) {
        *surface = spline_generators::mergePatchSources(cages);
        rescaleSplineCage(*surface, 0.001);
    }
    return true;
}

bool SceneStore::buildGeneratorCage(EntityId owner, ProfileSurface& out, ProfilePurpose purpose) const {
    if (!isAlive(owner)) return false;
    const u32 slot = handles_.toDense(owner);
    if (kinds_[slot] == EntityKind::SplinePatch) {
        std::vector<SplineCageData> cages;
        collectPatchSources(owner, cages, nullptr, &out.consumed);
        if (cages.empty()) return false;
        out.cage = (cages.size() == 1u) ? std::move(cages[0]) : spline_generators::mergeSplineCages(cages);
        return !out.cage.vertices.empty();
    }
    if (kinds_[slot] == EntityKind::ParamSolid) {
        if (const auto* pd = paramSolidDesc(owner)) {
            return parametric::generateParamSolidCage(*pd, out.cage);
        }
        return false;
    }
    if (kinds_[slot] == EntityKind::ParamSpline) {
        if (const auto* ps = paramSplineDesc(owner)) {
            return parametric::generateParamSpline(*ps, out.cage);
        }
        return false;
    }
    spline_generators::CageGenerator gen{};
    if (const auto* ep = extrudeParams(owner)) {
        gen.type = SplineShapeType::Extrude;
        gen.extrude = *ep;
    } else if (const auto* lp = latheParams(owner)) {
        gen.type = SplineShapeType::Lathe;
        gen.lathe = *lp;
        const auto& pivot = localPivots_[slot].metres();
        gen.latheAxis = Mat4d::polarDecomposeBasis(pivot);
        for (int i = 12; i < 15; ++i) gen.latheAxis.m[i] = pivot.m[i];
    } else if (const auto* sp = sweepParams(owner)) {
        gen.type = SplineShapeType::Sweep;
        gen.sweep = *sp;
    } else return false;

    const bool allowSweepPreview = (purpose == ProfilePurpose::Display && gen.type == SplineShapeType::Sweep);
    std::vector<SplineCageData> inputs;
    for (EntityId child : childrenOf(owner)) {
        const size_t before = inputs.size();
        collectSplineCagesInGenSpace(owner, child, inputs, nullptr, allowSweepPreview);
        if (inputs.size() != before) out.consumed.push_back(child);
        if (gen.type == SplineShapeType::Sweep && inputs.size() == 2) break;
    }
    // An empty generator or an unfinished Sweep is still being authored.
    // It has no output and no diagnostic until its inputs are present.
    if (purpose == ProfilePurpose::Display && (inputs.empty() || (gen.type == SplineShapeType::Sweep && inputs.size() < 2)))
        return false;
    if (purpose == ProfilePurpose::MakeEditable && gen.type != SplineShapeType::Sweep && inputs.size() > 1) {
        for (const auto& input : inputs) {
            if (!spline_generators::buildGeneratorCageMeters(gen, {&input, 1}, out.sources.emplace_back(), &out.error)) return false;
        }
        return true;
    }
    const bool allowPlanar = (purpose == ProfilePurpose::Display) &&
                             !(gen.type == SplineShapeType::Extrude && extrudeNeedsCellIds(owner));
    return spline_generators::buildGeneratorCageMeters(gen, inputs, out.cage, &out.error,
                                                       allowPlanar ? &out.planar : nullptr);
}


// Only a single displayed cage may lend its GPU vertex ranges to a drag.
// Live dependent generators and every multi-input patch use normal evaluation.
EntityId SceneStore::splinePreviewOwner(EntityId source, u64 evaluatedRevision) const {
    if (!isAlive(source) || evaluatedRevision != lastCadEvalGenRev_ ||
        lastCadEvalStructRev_ != cadStructureRevision_ || !pendingAutoLodEntities_.empty() ||
        !pendingMeshSourceRestores_.empty() || resolveMorphOwner(source).isValid()) return {};
    const auto* sd = splineData(source);
    if (!sd || sd->cage.vertices.empty()) return {};
    const EntityKind kind = kinds_[toDense(source)];
    EntityId owner = source;
    const auto parent = parentOf(source);
    if (kind == EntityKind::Spline) {
        if (parent.isValid() && kinds_[toDense(parent)] == EntityKind::SplinePatch) {
            if (sd->isSurfacePatch) return {};
            owner = parent;
        } else if (!sd->isSurfacePatch) return {};
    } else if (kind != EntityKind::SplinePatch) return {};
    const u32 slot = toDense(owner);
    const auto* summary = resolvedSplineSummary(owner);
    if (!(flags_[slot] & kEntityEnabled) || !summary || summary->activeLod || summary->requestedLod ||
        summary->cells < 2 || summary->vertices != sd->cage.vertices.size() ||
        summary->segments != sd->cage.segments.size() || isMeshSlotShared(owner, meshIndices_[slot]) ||
        physicsTags_.contains(source.raw) || physicsTags_.contains(owner.raw) ||
        curvatureTags_.contains(owner.raw) || quadPatchTags_.contains(owner.raw)) return {};
    if (owner != source) {
        const auto* own = splineData(owner);
        if (own && !own->cage.vertices.empty()) return {};
    }
    for (auto p = owner; p.isValid(); p = parentOf(p)) {
        if (booleanParams_.contains(p.raw) || uniteParams_.contains(p.raw) || extrudeParams_.contains(p.raw) ||
            sweepParams_.contains(p.raw) || latheParams_.contains(p.raw)) return {};
        const auto& guid = guids_[toDense(p)];
        for (const auto& [_, c] : clonerParams_)
            if (c.mode == ClonerMode::Surface && c.targetGuid == guid) return {};
    }
    for (const auto& [_, link] : instanceParams_)
        if (link.sourceGuid == guids_[toDense(source)] || link.sourceGuid == guids_[slot]) return {};
    return owner;
}

bool SceneStore::prepareQuadPatch(QuadPatchTag& tag, CanonicalMesh& surface, JobSystem* jobs,
                                  const cad::QuadPatchGpuSolveFn& solver) {
    if (!tag.sourceBackup) return false;
    const auto& source = *tag.sourceBackup;
    const auto params = cad::QuadSplinePatchParams::forMesh(source, tag.cells);
    if (!tag.cachedBvh) {
        auto bvh = std::make_shared<cad::QuadPatchGpuBvh>();
        if (!cad::buildQuadPatchGpuBvh(source, *bvh)) return false;
        tag.cachedBvh = std::move(bvh);
    }
    auto cage = std::make_shared<SplineCageData>();
    if (!cad::convertMeshToQuadSplinePatch(source, params, *cage, jobs, nullptr, nullptr, solver, tag.cachedBvh.get()))
        return false;
    SplinePatchOptions options{};
    options.mode = SplinePatchMode::Organic;
    options.subdiv = params.subdiv;
    options.autoLod = false;
    if (!evaluateSplinePatch(*cage, options, surface)) return false;
    surface.creaseAngleDeg = source.creaseAngleDeg;
    surface.recomputeBounds();
    tag.liveCage = std::move(cage);
    tag.appliedCells = tag.cells;
    return true;
}

bool SceneStore::evaluateCadGenerators(std::vector<CanonicalMesh>& meshes,
                                       std::vector<u32>& outRebuiltMeshIndices,
                                       const GpuSplinePatchFn& gpuPatchFn,
                                       const cad::QuadPatchGpuSolveFn& quadPatchGpuFn,
                                       JobSystem* jobs) {
    outRebuiltMeshIndices.clear();
    if (!hasCadGenerators()) return false;
    if (!pendingSweepPreviews_.empty() && sweepPreviewHistoryRev_ != historyReplayRevision_) {
        clearSweepPreview();
    }

    const bool genOrStructDirty =
        (lastCadEvalGenRev_ != cadGeneratorRevision_) ||
        (lastCadEvalStructRev_ != cadStructureRevision_);
    const bool transformOnlyCsgDirty =
        !genOrStructDirty &&
        (!booleanParams_.empty() || !uniteParams_.empty()) &&
        (lastCadEvalTransformRev_ != transformRevision_);
    const bool hasLodDirty = !pendingAutoLodEntities_.empty();
    if (!genOrStructDirty && !transformOnlyCsgDirty && !hasLodDirty) return false;

    auto hasAffectedSpecialTag = [&]() -> bool {
        if (morphTags_.empty() && physicsTags_.empty() && curvatureTags_.empty() && quadPatchTags_.empty()) {
            return false;
        }
        auto hasTag = [&](u32 raw) -> bool {
            return morphTags_.contains(raw) || physicsTags_.contains(raw) ||
                   curvatureTags_.contains(raw) || quadPatchTags_.contains(raw);
        };
        for (u32 raw : pendingCadOwners_) {
            if (hasTag(raw)) return true;
            const EntityId eid{raw};
            if (!isAlive(eid)) continue;
            const u32 slot = handles_.toDense(eid);
            u32 p = parentSlots_[slot];
            u32 guard = 0u;
            while (p != kInvalidU32 && p < count() && guard++ < count()) {
                if (hasTag(entityIds_[p].raw)) return true;
                p = parentSlots_[p];
            }
            if (editor::profileGenerator(kinds_[slot])) {
                bool depTagged = false;
                if (!editor::visitProfileDependencies(kinds_[slot], childSlotsOf(slot),
                        [this](u32 s) { return profileNode(s); },
                        [&](u32 s, CadChange) {
                            if (hasTag(entityIds_[s].raw)) depTagged = true;
                        })) {
                    return true;
                }
                if (depTagged) return true;
            }
        }
        return false;
    };

    const bool scoped = genOrStructDirty && lastCadEvalStructRev_ == cadStructureRevision_ &&
        scopedCadRevision_ == cadGeneratorRevision_ && !pendingCadOwners_.empty() &&
        pendingMeshSourceRestores_.empty() && !hasAffectedSpecialTag();
    auto changedOwners = std::move(pendingCadOwners_);
    pendingCadOwners_.clear();
    scopedCadRevision_ = 0;
    std::unordered_set<u32> lodOnlyIds = std::move(pendingAutoLodEntities_);
    pendingAutoLodEntities_.clear();

    const bool csgTransformMoved = (lastCadEvalTransformRev_ != transformRevision_);
    if (genOrStructDirty) {
        lastCadEvalGenRev_       = cadGeneratorRevision_;
        lastCadEvalStructRev_    = cadStructureRevision_;
        lastCadEvalTransformRev_ = transformRevision_;
    } else if (transformOnlyCsgDirty) {
        lastCadEvalTransformRev_ = transformRevision_;
    }

    auto assignGeneratedMesh = [&](EntityId id, CanonicalMesh&& generated, const PatchCellIndex* index = nullptr) {
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32) return;
        if (index) bindPatchMasks(id, generated, *index);
        applyMaterialTagsToMesh(id, generated, index);
        generated.provenanceId = nextCanonicalMeshProvenanceId();
        u32 mIdx = meshIndices_[slot];
        if (mIdx != kInvalidU32 && mIdx < meshes.size() &&
            meshes[mIdx].hasCustomUvProjection && !generated.hasCustomUvProjection) {
            generated.uvProjectionMatrix    = meshes[mIdx].uvProjectionMatrix;
            generated.hasCustomUvProjection = true;
        }
        const bool sharedWithOther = (mIdx != kInvalidU32 && mIdx < meshes.size()) && isMeshSlotShared(id, mIdx, true);
        if (mIdx == kInvalidU32 || mIdx >= meshes.size() || sharedWithOther) {
            if (appendMeshFn_ && canonicalMeshesMut_ == &meshes) {
                mIdx = appendMeshFn_(std::move(generated));
            } else {
                // Reuse any dead/unreferenced slot in `meshes` before growing `meshes`
                u32 freeSlot = kInvalidU32;
                for (u32 fi = 0u; fi < static_cast<u32>(meshes.size()); ++fi) {
                    if (!isMeshSlotReferencedAnywhere(fi)) { freeSlot = fi; break; }
                }
                if (freeSlot != kInvalidU32) {
                    mIdx = freeSlot;
                    meshes[mIdx] = std::move(generated);
                } else {
                    mIdx = static_cast<u32>(meshes.size());
                    meshes.push_back(std::move(generated));
                }
            }
        } else {
            meshes[mIdx] = std::move(generated);
        }
        assignMeshIndexSlot(slot, mIdx);
        ++meshSlotRev_[mIdx];
        if (meshes[mIdx].hasLocalOrigin()) {
            entityMeshLocalOrigin_[id.raw] = meshes[mIdx].localOrigin;
        } else if (!entityMeshLocalOrigin_.empty()) {
            entityMeshLocalOrigin_.erase(id.raw);
        }
        localSpheres_[slot] = meshes[mIdx].sphere;
        markDirtySlot(slot);
        fullGpuUploadPending_ = true;
        outRebuiltMeshIndices.push_back(mIdx);
    };

    bool anyPass01Cleared = false;
    auto clearGeneratedMesh = [&](EntityId id) {
        if (auto it = resolvedSplineSummaries_.find(id.raw); it != resolvedSplineSummaries_.end()) {
            it->second.lod = {};
            it->second.controls = {};
            it->second.activeLod = it->second.requestedLod = 0;
            it->second.refinedEdges.clear();
            it->second.layout.reset();
        }
        const u32 slot = handles_.toDense(id);
        if (slot == kInvalidU32 || meshIndices_[slot] == kInvalidU32) return;
        anyPass01Cleared = true;
        assignMeshIndexSlot(slot, kInvalidU32);
        if (!entityMeshLocalOrigin_.empty()) entityMeshLocalOrigin_.erase(id.raw);
        localSpheres_[slot] = {0.0f, 0.0f, 0.0f, 0.0f};
        markDirtySlot(slot);
        fullGpuUploadPending_ = true;
    };

    const auto& evaluate = gpuPatchFn ? gpuPatchFn : hostPatchEvaluator;
    struct SurfaceTask {
        RmfRibbonWork work;
        Vec3d origin{};
        SplineCageData::Bounds controls;
        bool ready = false;
    };
    auto prepareSurface = [&](SurfaceTask& task, const SplineCageData& cage, SplinePatchOptions opts,
                              CanonicalMesh& mesh, std::string* error = nullptr) {
        // Keep the authored controls in Float64 and evaluate a distant cage
        // around its own origin. Both compute and CPU consumers plan in mm.
        SplineCageData shifted;
        const auto* source = &cage;
        if (fast_patch::controlOrigin(cage, task.origin, &task.controls, .001, opts.mode == SplinePatchMode::Cad)) {
            shifted = cage;
            for (auto& v : shifted.vertices) v.pos = v.pos - task.origin;
            source = &shifted;
        }
        if (evaluate) task.ready = task.work.prepare(*source, opts, error);
        else {
            opts.coordScale = 1000.;
            task.ready = evaluateSplinePatch(*source, opts, mesh, error);
        }
    };
    auto finishSurface = [&](SurfaceTask& task, CanonicalMesh& mesh) {
        if (!task.ready || (evaluate && !evaluate(task.work, mesh)) || mesh.indices.empty()) return false;
        mesh.localOrigin = task.origin;
        return true;
    };
    SplineCageData::Bounds controls;
    auto evalPatch = [&](const SplineCageData& cage, const SplinePatchOptions& opts, CanonicalMesh& mesh) {
        SurfaceTask task;
        prepareSurface(task, cage, opts, mesh);
        controls = task.controls;
        return finishSurface(task, mesh);
    };

    auto publishPatch = [&](EntityId id, u32 slot, CanonicalMesh&& mesh, const PatchCellIndex* index = nullptr) {
        mesh.name = names_[slot];
        const u32 previous = meshIndices_[slot];
        mesh.hasAuthoredUv = false;
        if (previous < meshes.size() && meshes[previous].hasAuthoredUv &&
            uv_tools::projectUvBox(mesh) && meshes[previous].hasCustomUvProjection) {
            mesh.uvProjectionMatrix = meshes[previous].uvProjectionMatrix;
            mesh.hasCustomUvProjection = true;
        }
        assignGeneratedMesh(id, std::move(mesh), index);
    };

    auto countDistinctCells = [](const CanonicalMesh& m, const SplineCageData& cg) -> u32 {
        if (!m.triCellIds.empty()) {
            std::unordered_set<u32> seen;
            for (u32 cid : m.triCellIds) {
                if (cid != kInvalidU32) seen.insert(cid);
            }
            if (!seen.empty()) return static_cast<u32>(seen.size());
        }
        return static_cast<u32>(cg.sourceCells.size());
    };

    const u32 n = count();

    if (genOrStructDirty) lastLodViews_.clear();
    auto evaluateSplinePatchEntity = [&](u32 i, EntityId id) {
        const EntityKind k = kinds_[i];
        auto opts = splinePatchOptions(id);
        const auto* prior = resolvedSplineSummary(id);
        const bool refresh = genOrStructDirty && (!scoped || changedOwners.contains(id.raw));
        const u32 detail = refresh || !prior ? 0 : prior->requestedLod;
        const auto keepPublishedTier = [&]() {
            if (refresh || !prior) return false;
            resolvedSplineSummaries_.at(id.raw).requestedLod = prior->activeLod;
            return true;
        };
        patch_lod::Profile lod = detail ? prior->lod : patch_lod::Profile{};
        if (!detail) opts.lodScale = 1.0f;
        if (opts.autoLod && !detail) opts.outLodProfile = &lod;
        std::weak_ptr<const RmfRibbonLayout> layout;
        if (!detail && evaluate) opts.outLayout = &layout;
        std::vector<u32> refinedEdges;
        if (opts.mode == SplinePatchMode::Cad) opts.outRefinedEdges = &refinedEdges;
        if (k == EntityKind::Spline) {
            const SplineNodeData* sd = splineData(id);
            if (sd && sd->isSurfacePatch && !sd->cage.vertices.empty()) {
                const bool masked = hasPatchMaterialMask(id);
                SplineCageData evalCage;
                std::vector<std::string> keys;
                const SplineCageData* srcCage = &sd->cage;
                if (masked && resolvePatchSources(id, &evalCage, &keys)) {
                    srcCage = &evalCage;
                }
                CanonicalMesh cm{};
                if (evalPatch(*srcCage, opts, cm)) {
                    resolvedSplineSummaries_[id.raw] = {
                        static_cast<u32>(srcCage->vertices.size()),
                        static_cast<u32>(srcCage->segments.size()),
                        countDistinctCells(cm, *srcCage), detail, lod, std::move(layout), controls, detail, std::move(refinedEdges)
                    };
                    std::optional<PatchCellIndex> index;
                    if (masked && !keys.empty()) index.emplace(std::move(keys));
                    publishPatch(id, i, std::move(cm), index ? &*index : nullptr);
                } else if (!keepPublishedTier()) {
                    clearGeneratedMesh(id);
                }
            } else if (sd && sd->isSurfacePatch) {
                clearGeneratedMesh(id);
            }
        } else if (k == EntityKind::SplinePatch) {
            const SplinePatchParams* sp = splinePatchParams(id);
            const bool masked = hasPatchMaterialMask(id);
            SplineCageData evalCage;
            std::vector<std::string> keys;
            if (!resolvePatchSources(id, &evalCage, masked ? &keys : nullptr)) {
                resolvedSplineSummaries_.erase(id.raw);
                clearGeneratedMesh(id);
            } else {
                CanonicalMesh result{};
                if (evalPatch(evalCage, opts, result) && !result.indices.empty()) {
                    resolvedSplineSummaries_[id.raw] = {
                        static_cast<u32>(evalCage.vertices.size()),
                        static_cast<u32>(evalCage.segments.size()),
                        countDistinctCells(result, evalCage), detail, lod, std::move(layout), controls, detail, std::move(refinedEdges)
                    };
                    result.name = names_[i];
                    result.hasAuthoredUv = (opts.patchUV != nullptr);
                    if (sp && sp->hasCustomUvProjection) {
                        result.uvProjectionMatrix    = sp->uvProjectionMatrix;
                        result.hasCustomUvProjection = true;
                    }
                    std::optional<PatchCellIndex> index;
                    if (masked) index.emplace(std::move(keys));
                    assignGeneratedMesh(id, std::move(result), index ? &*index : nullptr);
                } else if (!keepPublishedTier()) {
                    resolvedSplineSummaries_[id.raw] = {
                        static_cast<u32>(evalCage.vertices.size()),
                        static_cast<u32>(evalCage.segments.size()),
                        static_cast<u32>(evalCage.sourceCells.size())
                    };
                    clearGeneratedMesh(id);
                }
            }
        }
    };

    // Copy-on-write helper: detach shared meshIndex (live or Undo/Redo leased) before in-place geometry/tag evaluation.
    auto ensureUniqueMeshSlot = [&](u32 slot) -> u32 {
        const u32 curMi = meshIndices_[slot];
        if (curMi == kInvalidU32 || curMi >= meshes.size()) return kInvalidU32;
        if (!isMeshSlotShared(entityIds_[slot], curMi, true)) return curMi;
        const u32 newMi = static_cast<u32>(meshes.size());
        meshes.push_back(meshes[curMi]);
        assignMeshIndexSlot(slot, newMi);
        localSpheres_[slot] = meshes[newMi].sphere;
        ++structureRevision_; ++cadStructureRevision_;
        fullGpuUploadPending_ = true;
        return newMi;
    };

    // Fast path: Auto-LOD only changed a subset of independent SplinePatch entities (no full CAD/Plant rebuild!)
    if (!genOrStructDirty) {
        for (u32 rawId : lodOnlyIds) {
            const EntityId id{rawId};
            if (!isAlive(id)) continue;
            const u32 slot = handles_.toDense(id);
            if (slot < n) {
                if ((flags_[slot] & kEntityEnabled) != 0u) {
                    dirtyWhileDisabledCad_.erase(rawId);
                    evaluateSplinePatchEntity(slot, id);
                } else {
                    dirtyWhileDisabledCad_.insert(rawId);
                }
            }
        }
        if (!outRebuiltMeshIndices.empty() && transformOnlyCsgDirty) {
            lastCsgEvalCache_.clear();
        }
        if (!transformOnlyCsgDirty) {
            return !outRebuiltMeshIndices.empty();
        }
    } else {

    // Pass 0: Parametric Solids (Cube/Cylinder/Tube/Sphere/Capsule/Nut/Washer/Bolt), Parametric Splines, Plants & Morphs!
    for (u32 i = 0; i < n; ++i) {
        const EntityId id = entityIds_[i];
        if (scoped && !changedOwners.contains(id.raw)) continue;
        const EntityKind k = kinds_[i];

        if (k == EntityKind::ParamSolid) {
            if ((flags_[i] & kEntityEnabled) == 0u) {
                dirtyWhileDisabledCad_.insert(id.raw);
            } else if (const auto* pd = paramSolidDesc(id)) {
                dirtyWhileDisabledCad_.erase(id.raw);
                const bool hadMesh = (meshIndices_[i] != kInvalidU32);
                auto computeParamSolidSig = [&]() -> u64 {
                    u64 sig = 14695981039346656037ull;
                    auto mix64 = [&](u64 v) { sig ^= v; sig *= 1099511628211ull; };
                    mix64(static_cast<u64>(materialIds_[i]));
                    mix64(materialIds_[i] < materials_.size() ? 1ull : 0ull);
                    auto mixStr = [&](std::string_view sv) {
                        mix64(sv.size());
                        for (unsigned char c : sv) mix64(c);
                    };
                    if (const auto* tags = materialTags(id); tags && !tags->empty()) {
                        mix64(tags->size());
                        for (const auto& tg : *tags) {
                            mix64(tg.tagUid.lo); mix64(tg.tagUid.hi);
                            mix64(tg.materialId);
                            mix64(tg.authoredFaceMaskBytes);
                            mix64(tg.maskTriangleCount);
                            mix64(tg.faceIndices.size());
                            for (u32 fi : tg.faceIndices) mix64(fi);
                            mix64(tg.cellIndices.size());
                            for (u32 ci : tg.cellIndices) mix64(ci);
                            mix64(tg.cellKeys.size());
                            for (const auto& ck : tg.cellKeys) mixStr(ck);
                            mixStr(tg.surfaceName);
                            mix64(tg.surfaceNames.size());
                            for (const auto& sn : tg.surfaceNames) mixStr(sn);
                        }
                    }
                    if (const auto* defs = namedSurfaces(id); defs && !defs->empty()) {
                        mix64(defs->size());
                        for (const auto& def : *defs) {
                            mixStr(def.name);
                            mix64(def.cellIndices.size());
                            for (u32 ci : def.cellIndices) mix64(ci);
                            mix64(def.cellKeys.size());
                            for (const auto& ck : def.cellKeys) mixStr(ck);
                        }
                    }
                    const u32 curMi = meshIndices_[i];
                    mix64(static_cast<u64>(curMi));
                    const auto revIt = (curMi != kInvalidU32) ? meshSlotRev_.find(curMi) : meshSlotRev_.end();
                    mix64(revIt != meshSlotRev_.end() ? revIt->second : 0ull);
                    const bool authoredUv = (curMi < meshes.size() && meshes[curMi].hasAuthoredUv);
                    mix64(authoredUv ? 1ull : 0ull);
                    if (authoredUv && meshes[curMi].hasCustomUvProjection) {
                        mix64(1ull);
                        for (double v : meshes[curMi].uvProjectionMatrix.m) {
                            u64 bits = 0;
                            std::memcpy(&bits, &v, sizeof(bits));
                            mix64(bits);
                        }
                    }
                    return sig;
                };
                const u64 curMatSig = computeParamSolidSig();
                if (auto pcIt = lastParamSolidCache_.find(id.raw);
                    pcIt != lastParamSolidCache_.end() && pcIt->second.hadMesh == hadMesh &&
                    pcIt->second.matSig == curMatSig && pcIt->second.desc == *pd) {
                    continue;
                }
                SplineCageData cage{};
                CanonicalMesh cm{};
                SplinePatchOptions opts{};
                opts.mode    = SplinePatchMode::Cad;
                opts.subdiv  = 0u;
                opts.autoLod = false;
                if (parametric::generateParamSolidCage(*pd, cage) && evalPatch(cage, opts, cm)) {
                    resolvedSplineSummaries_[id.raw] = {
                        static_cast<u32>(cage.vertices.size()),
                        static_cast<u32>(cage.segments.size()),
                        countDistinctCells(cm, cage), 0, {}, {}, controls
                    };
                    std::optional<PatchCellIndex> index;
                    if (hasPatchMaterialMask(id)) {
                        auto keys = buildCageCellKeys(cage);
                        if (!keys.empty()) index.emplace(std::move(keys));
                    }
                    publishPatch(id, i, std::move(cm), index ? &*index : nullptr);
                    lastParamSolidCache_[id.raw] = {*pd, meshIndices_[i] != kInvalidU32, computeParamSolidSig()};
                } else {
                    resolvedSplineSummaries_.erase(id.raw);
                    clearGeneratedMesh(id);
                    lastParamSolidCache_[id.raw] = {*pd, false, computeParamSolidSig()};
                }
            }
        } else if (k == EntityKind::ParamSpline) {
            if (const auto* ps = paramSplineDesc(id)) {
                SplineNodeData& sd = splineData_[id.raw];
                if (parametric::generateParamSpline(*ps, sd.cage)) {
                    localSpheres_[i] = spline_edit::computeCageSphere(sd.cage);
                    resolvedSplineSummaries_[id.raw] = {
                        static_cast<u32>(sd.cage.vertices.size()),
                        static_cast<u32>(sd.cage.segments.size()),
                        static_cast<u32>(sd.cage.sourceCells.size())
                    };
                }
            }
        } else if (k == EntityKind::Plant) {
            if ((flags_[i] & kEntityEnabled) == 0u) {
                dirtyWhileDisabledCad_.insert(id.raw);
            } else if (const auto* pp = plantParams(id)) {
                dirtyWhileDisabledCad_.erase(id.raw);
                auto& bind = plantMatBindings_[id.raw];
                const bool isGroundPreset = (static_cast<u8>(pp->preset) >= static_cast<u8>(plants::PlantPreset::Fern));
                const std::string foliageKey = plants::computePlantFoliageKey(*pp);
                const i32 seasonBucket = static_cast<i32>(std::floor(std::clamp(pp->dayOfYear, 1.0, 365.0) / 10.0));
                const bool needBark = !isGroundPreset &&
                    (bind.barkMatId == kInvalidU32 || bind.barkMatId >= materials_.size());
                const bool needMatUpdate =
                    (needBark ||
                     bind.foliageMatId == kInvalidU32 || bind.foliageMatId >= materials_.size() ||
                     bind.lastPreset != pp->preset || bind.lastSeasonBucket != seasonBucket ||
                     bind.lastFoliageKey != foliageKey);
                if (needMatUpdate) {
                    const plants::PlantSeasonColors sc = plants::computePlantSeason(pp->preset, pp->dayOfYear);
                    const std::string pName = plants::plantPresetDisplayName(pp->preset);
                    const std::string barkPath  = "procedural://" + pName + "_bark.png";
                    const std::string barkNPath = "procedural://" + pName + "_bark_normal.png";
                    const std::string folPath   = "procedural://" + foliageKey + ".png";
                    const std::string barkName  = pName + " Bark";
                    const std::string folName   = pName + " Foliage";

                    auto findOrAddProceduralTex = [&](const std::string& path, std::vector<u8> bytes) -> u32 {
                        for (u32 ti = 0; ti < static_cast<u32>(textureAssets_.size()); ++ti) {
                            const auto& existing = textureAssets_[ti];
                            if (existing.path == path && existing.encodedBytes == bytes) return ti;
                        }
                        TextureAssetRecord rec{};
                        rec.uid          = Guid128{};
                        rec.path         = path;
                        rec.encodedBytes = std::move(bytes);
                        return addTextureAsset(std::move(rec));
                    };

                    auto resolveLibrarySlotMat = [&](bool foliageSlot) -> u32 {
                        for (const auto& sl : pp->librarySlots) {
                            const bool isFol = !sl.foliage.empty() || sl.index == 1u;
                            if (isFol != foliageSlot) continue;
                            if (foliageSlot && !sl.foliage.empty() && sl.foliage != foliageKey) continue;
                            if (auto mg = Guid128::fromHex(sl.materialUid)) {
                                const u32 mid = findMaterialByGuid(*mg);
                                if (mid < materials_.size() && !materials_[mid].isRuntimeExternal) return mid;
                            }
                        }
                        return kInvalidU32;
                    };

                    auto findExistingPlantMat = [&](const std::string& expectedName, u32 texIdx, Guid128 texGuid) -> u32 {
                        for (u32 mi = 0; mi < static_cast<u32>(materials_.size()); ++mi) {
                            const auto& m = materials_[mi];
                            if (m.isRuntimeExternal) continue;
                            if (m.name == expectedName && (m.mapAssets[kMapColor] == texIdx || m.mapGuids[kMapColor] == texGuid)) {
                                return mi;
                            }
                        }
                        return kInvalidU32;
                    };

                    // A plant material that is shared with ANY other alive entity (e.g. original Oak after Duplicate)
                    // must NEVER be mutated in place when this copy changes preset or season!
                    auto isMaterialUsedByOther = [&](u32 mid) -> bool {
                        if (mid == kInvalidU32 || mid >= materials_.size() || isDefaultMaterial(mid)) return true;
                        for (u32 oi = 0; oi < count(); ++oi) {
                            if (oi == i) continue;
                            if (materialIds_[oi] == mid) return true;
                            const u32 oMesh = meshIndices_[oi];
                            if (oMesh < meshes.size()) {
                                const auto& pal = meshes[oMesh].materialPalette;
                                if (std::find(pal.begin(), pal.end(), mid) != pal.end()) return true;
                            }
                        }
                        for (const auto& [rawId, tags] : materialTags_) {
                            if (rawId == id.raw) continue;
                            if (!isAlive(EntityId{rawId})) continue;
                            for (const auto& tg : tags) {
                                if (tg.materialId == mid) return true;
                            }
                        }
                        for (const auto& [rawId, otherBind] : plantMatBindings_) {
                            if (rawId == id.raw) continue;
                            if (!isAlive(EntityId{rawId})) continue;
                            if (otherBind.barkMatId == mid || otherBind.foliageMatId == mid) return true;
                        }
                        return false;
                    };

                    const bool presetChanged = (bind.barkMatId != kInvalidU32 && bind.lastPreset != pp->preset);
                    const bool foliageChanged = (bind.foliageMatId != kInvalidU32 &&
                                                 (bind.lastPreset != pp->preset || bind.lastSeasonBucket != seasonBucket || bind.lastFoliageKey != foliageKey));

                    // Procedural Bark PNG + Material (skipped for ground presets with zero wood!)
                    if (isGroundPreset) {
                        bind.barkMatId = kInvalidU32;
                    } else {
                        if (bind.barkMatId == kInvalidU32 || bind.barkMatId >= materials_.size()) {
                            bind.barkMatId = resolveLibrarySlotMat(false);
                        }
                        if (bind.barkMatId == kInvalidU32 || bind.barkMatId >= materials_.size() || presetChanged) {
                            const u32 barkTexIdx = findOrAddProceduralTex(barkPath, plants::generateProceduralBarkPng(pp->preset));
                            const Guid128 barkTexGuid = textureAssets_[barkTexIdx].uid;
                            const u32 barkNormIdx = findOrAddProceduralTex(barkNPath, plants::generateProceduralBarkNormalPng(pp->preset));
                            const Guid128 barkNormGuid = textureAssets_[barkNormIdx].uid;
                            const u32 existingBark = findExistingPlantMat(barkName, barkTexIdx, barkTexGuid);
                            if (existingBark != kInvalidU32) {
                                bind.barkMatId = existingBark;
                            } else if (!presetChanged && bind.barkMatId != kInvalidU32 && bind.barkMatId < materials_.size() && !isMaterialUsedByOther(bind.barkMatId)) {
                                MaterialRecord bm = materials_[bind.barkMatId];
                                bm.name      = barkName;
                                bm.h = 0.0; bm.s = 0.0; bm.l = 100.0;
                                bm.rough     = 91.0;
                                bm.metal     = 0.0;
                                bm.bump      = 38.0;
                                bm.normalY   = 1.0;
                                bm.alphaMode = 1u;
                                bm.mapAssets[kMapColor]  = barkTexIdx;
                                bm.mapGuids[kMapColor]   = barkTexGuid;
                                bm.mapAssets[kMapNormal] = barkNormIdx;
                                bm.mapGuids[kMapNormal]  = barkNormGuid;
                                updateMaterial(bind.barkMatId, bm);
                            } else {
                                MaterialRecord bm{};
                                bm.uid       = Guid128{};
                                bm.name      = barkName;
                                bm.h = 0.0; bm.s = 0.0; bm.l = 100.0; // White tint so color texture drives exact bark tone
                                bm.rough     = 91.0; // Exact index.html plantMaterial() bark rough=91, bump=38
                                bm.metal     = 0.0;
                                bm.bump      = 38.0;
                                bm.normalY   = 1.0;
                                bm.alphaMode = 1u; // Opaque
                                bm.mapAssets[kMapColor]  = barkTexIdx;
                                bm.mapGuids[kMapColor]   = barkTexGuid;
                                bm.mapAssets[kMapNormal] = barkNormIdx;
                                bm.mapGuids[kMapNormal]  = barkNormGuid;
                                bind.barkMatId = addMaterial(std::move(bm));
                            }
                        }
                    }

                    // Procedural Alpha-Cutout Foliage PNG + SSS=100% Material (deduplicated & strictly isolated)
                    if (bind.foliageMatId == kInvalidU32 || bind.foliageMatId >= materials_.size()) {
                        bind.foliageMatId = resolveLibrarySlotMat(true);
                    }
                    if (bind.foliageMatId == kInvalidU32 || bind.foliageMatId >= materials_.size() || foliageChanged) {
                        const u32 folTexIdx = findOrAddProceduralTex(folPath, plants::generateProceduralFoliagePng(*pp));
                        const Guid128 folTexGuid = textureAssets_[folTexIdx].uid;
                        const u32 existingFol = findExistingPlantMat(folName, folTexIdx, folTexGuid);
                        if (existingFol != kInvalidU32) {
                            bind.foliageMatId = existingFol;
                        } else if (bind.lastPreset == pp->preset && bind.foliageMatId != kInvalidU32 && bind.foliageMatId < materials_.size() && !isMaterialUsedByOther(bind.foliageMatId)) {
                            MaterialRecord fm = materials_[bind.foliageMatId];
                            fm.name        = folName;
                            fm.h = 0.0; fm.s = 0.0; fm.l = 100.0;
                            fm.rough       = 77.0;
                            fm.metal       = 0.0;
                            fm.bump        = 0.0;
                            fm.sss         = 100.0;
                            fm.alphaMode   = 2u;
                            fm.alphaCutoff = 24.0; // Exact index.html plantMaterial() foliage alphaCutoff=24
                            fm.mapAssets[kMapColor] = folTexIdx;
                            fm.mapGuids[kMapColor]  = folTexGuid;
                            updateMaterial(bind.foliageMatId, fm);
                        } else {
                            MaterialRecord fm{};
                            fm.uid         = Guid128{};
                            fm.name        = folName;
                            fm.h = 0.0; fm.s = 0.0; fm.l = 100.0; // White tint so seasonal foliage PNG drives exact RGB+A
                            fm.rough       = 77.0; // Exact index.html plantMaterial() foliage rough=77, bump=0, sss=100, cutoff=24
                            fm.metal       = 0.0;
                            fm.bump        = 0.0;
                            fm.sss         = 100.0; // Frame Plants contract: SSS = 100%!
                            fm.alphaMode   = 2u;    // Binary alpha cutout (Early-Z cutout PSO + DXR cutout!)
                            fm.alphaCutoff = 24.0;
                            fm.mapAssets[kMapColor] = folTexIdx;
                            fm.mapGuids[kMapColor]  = folTexGuid;
                            bind.foliageMatId = addMaterial(std::move(fm));
                        }
                    }
                    bind.lastPreset       = pp->preset;
                    bind.lastSeasonBucket = seasonBucket;
                    bind.lastFoliageKey   = foliageKey;
                    (void)sc;
                }
                CanonicalMesh cm{};
                if (plants::generateProceduralPlant(*pp, cm, bind.barkMatId, bind.foliageMatId)) {
                    if (cm.indices.empty()) {
                        clearGeneratedMesh(id);
                    } else {
                        cm.name = names_[i];
                        assignGeneratedMesh(id, std::move(cm));
                    }
                } else {
                    clearGeneratedMesh(id);
                }
            }
        }

        // Apply active MorphTag on polygon meshes or splines (including SplinePatch with editable child Spline!)
        if (auto* mt = morphTag(id); mt && mt->enabled && !mt->poses.empty()) {
            if (mt->isSplineDomain) {
                if (auto* sd = splineDataMut(id); sd && !sd->cage.vertices.empty()) {
                    mt->evaluateSpline(sd->cage);
                } else if (kinds_[i] == EntityKind::SplinePatch) {
                    for (EntityId child : childrenOf(id)) {
                        if (auto* csd = splineDataMut(child); csd && !csd->cage.vertices.empty()) {
                            mt->evaluateSpline(csd->cage);
                            break;
                        }
                    }
                }
            } else if (meshIndices_[i] != kInvalidU32 && meshIndices_[i] < meshes.size()) {
                // Morph precedes the non-destructive geometry tags. A previous
                // evaluation may have left their generated mesh in this slot;
                // recover the earliest source, not that derived vertex domain.
                const CanonicalMesh* backupSrc = nullptr;
                auto* curvature = curvatureTags(id);
                auto* quad = quadPatchTag(id);
                if (quad && quad->hasSourceBackup && quad->sourceBackup) backupSrc = quad->sourceBackup.get();
                if (curvature) {
                    for (const auto& tag : *curvature) {
                        if (tag.hasSourceBackup) { backupSrc = &tag.sourceBackup; break; }
                    }
                }
                const CanonicalMesh& checkSrc = backupSrc ? *backupSrc : meshes[meshIndices_[i]];
                if (checkSrc.positions.size() != mt->restPositions.size()) continue;
                const u32 targetMi = ensureUniqueMeshSlot(i);
                if (targetMi == kInvalidU32 || targetMi >= meshes.size()) continue;
                CanonicalMesh& mesh = meshes[targetMi];
                if (backupSrc) {
                    mesh = *backupSrc;
                    for (size_t pi = 0; pi < mesh.materialPalette.size(); ++pi) {
                        if (mesh.materialPalette[pi] >= materials_.size()) {
                            mesh.triMaterialIds.eraseSlot(static_cast<u32>(pi + 1u));
                            mesh.materialPalette[pi] = 0u;
                        }
                    }
                    applyMaterialTagsToMesh(id, mesh);
                }
                if (mt->applyPolygon(mesh)) {
                    // The following passes must capture this pose's source and
                    // rebuild their cached output rather than reuse an old pose.
                    if (curvature) {
                        for (auto& tag : *curvature) {
                            tag.hasSourceBackup = false;
                            tag.sourceBackup = {};
                        }
                    }
                    if (quad) {
                        quad->hasSourceBackup = false;
                        quad->sourceBackup.reset();
                        quad->cachedBvh.reset();
                        quad->liveCage.reset();
                        quad->appliedCells = 0u;
                    }
                    localSpheres_[i] = mesh.sphere;
                    outRebuiltMeshIndices.push_back(targetMi);
                    markDirtySlot(i);
                    fullGpuUploadPending_ = true;
                }
            }
        }
    }

    // Display profiles read only source curves and their relative frames.
    // Prepare one independent task per available worker. GPU commands, slot
    // assignment, pivots and publication retain the original entity order.
    struct ProfileTask {
        EntityId owner;
        SurfaceTask surface;
        CanonicalMesh mesh;
        std::vector<std::string> cellKeys;
        std::string error;
        bool built = false, hasInputs = false, planar = false;
    };
    const auto activeSurface = [&](u32 i) {
        const auto id = entityIds_[i].raw;
        return (flags_[i] & kEntityEnabled) && (!scoped || changedOwners.contains(id) || lodOnlyIds.contains(id));
    };
    const auto isProfile = [](EntityKind k) {
        return k != EntityKind::SplinePatch && editor::profileGenerator(k);
    };
    std::vector<ProfileTask> profiles;
    size_t nextProfile = 0;
    auto prepareProfiles = [&](u32 first) {
        profiles.clear();
        nextProfile = 0;
        const u32 width = jobs ? jobs->threadCount() : 1;
        for (u32 j = first; j < n && profiles.size() < width; ++j)
            if (isProfile(kinds_[j]) && activeSurface(j)) profiles.emplace_back().owner = entityIds_[j];
        // Populate the lazy hierarchy indexes before concurrent const reads.
        ensureChildIndex();
        ensureConstrainedPoseCache();
        auto build = [&](u32 begin, u32 end) {
            for (u32 j = begin; j < end; ++j) {
                auto& task = profiles[j];
                ProfileSurface source;
                task.built = buildGeneratorCage(task.owner, source, ProfilePurpose::Display);
                task.hasInputs = !source.consumed.empty();
                if (!task.built) {
                    task.error = std::move(source.error);
                    continue;
                }
                task.planar = !source.planar.indices.empty();
                if (task.planar) task.mesh = std::move(source.planar);
                else {
                    if (hasPatchMaterialMask(task.owner)) task.cellKeys = buildCageCellKeys(source.cage);
                    prepareSurface(task.surface, source.cage, {}, task.mesh, &task.error);
                }
            }
        };
        const u32 count = static_cast<u32>(profiles.size());
        if (jobs) jobs->parallelFor(count, 1u, build);
        else build(0, count);
    };
    for (u32 i = 0; i < n; ++i) {
        const EntityId id = entityIds_[i];
        const EntityKind k = kinds_[i];
        if (!activeSurface(i)) {
            if ((flags_[i] & kEntityEnabled) == 0u) {
                const bool affectedByPass = !scoped || changedOwners.contains(id.raw) || lodOnlyIds.contains(id.raw);
                if (isProfile(k)) {
                    clearEntityError(id);
                    if (affectedByPass) dirtyWhileDisabledCad_.insert(id.raw);
                } else if (affectedByPass &&
                           (k == EntityKind::SplinePatch ||
                            (k == EntityKind::Spline && splineData(id) && splineData(id)->isSurfacePatch))) {
                    dirtyWhileDisabledCad_.insert(id.raw);
                }
            }
            continue;
        }
        if (k == EntityKind::Spline || k == EntityKind::SplinePatch) {
            dirtyWhileDisabledCad_.erase(id.raw);
            evaluateSplinePatchEntity(i, id);
        } else if (isProfile(k)) {
            dirtyWhileDisabledCad_.erase(id.raw);
            if (nextProfile == profiles.size()) prepareProfiles(i);
            auto& task = profiles[nextProfile++];
            if (!task.built) {
                const auto* ep = extrudeParams(id);
                setEntityError(id, std::move(task.error));
                // A removed profile clears even a previously valid fillet.
                if (!ep || !task.hasInputs ||
                    std::max({ep->startBevelSize, ep->endBevelSize, ep->bevelSize}) <= 0)
                    clearGeneratedMesh(id);
                continue;
            }
            auto& generated = task.mesh;
            if (task.planar) resolvedSplineSummaries_.erase(id.raw);
            else if (!finishSurface(task.surface, generated)) {
                setEntityError(id, task.error.empty() ? "Generator surface evaluation failed" : std::move(task.error));
                clearGeneratedMesh(id);
                continue;
            } else resolvedSplineSummaries_[id.raw].controls = task.surface.controls;
            clearEntityError(id);
            if (k == EntityKind::Extrude && !explicitPivots_[i] && generated.bounds.min.x <= generated.bounds.max.x) {
                if (localPivots_[i] == SceneFrame{}) {
                    const auto& p = generated.bounds.min;
                    localPivots_[i] = Mat4d::translation({p.x + generated.localOrigin.x,
                                                         p.y + generated.localOrigin.y,
                                                         p.z + generated.localOrigin.z});
                }
                explicitPivots_[i] = true;
            }
            std::optional<PatchCellIndex> index;
            if (!task.cellKeys.empty()) index.emplace(std::move(task.cellKeys));
            generated.name = names_[i];
            assignGeneratedMesh(id, std::move(generated), index ? &*index : nullptr);
        }
    }
    } // end if (genOrStructDirty)

    // Keep Surface Cloner mesh span fresh after Pass 0/1 potential reallocations of `meshes`!
    surfaceClonerMeshes_ = meshes;

    auto slotRevOf = [&](u32 mi) -> u64 {
        auto it = meshSlotRev_.find(mi);
        return it != meshSlotRev_.end() ? it->second : 0u;
    };
    auto csgCacheMatches = [](const CsgEvalCacheEntry& a, const CsgEvalCacheEntry& b) -> bool {
        // Operand material ids are part of the signature below. Colour,
        // texture and shelf edits do not change a Boolean or Unite mesh.
        if (a.paletteRev != b.paletteRev ||
            a.kind != b.kind || a.boolOp != b.boolOp || a.hadMesh != b.hadMesh ||
            a.operands.size() != b.operands.size()) {
            return false;
        }
        if (a.kind == 2u && a.uniteParams != b.uniteParams) return false;
        for (size_t oi = 0; oi < a.operands.size(); ++oi) {
            const auto& oa = a.operands[oi];
            const auto& ob = b.operands[oi];
            if (oa.branchIndex != ob.branchIndex || oa.meshIndex != ob.meshIndex ||
                oa.meshSlotRev != ob.meshSlotRev || oa.meshProvenanceId != ob.meshProvenanceId ||
                oa.materialId != ob.materialId) {
                return false;
            }
            for (int k = 0; k < 16; ++k) {
                if (std::abs(oa.relWorld.m[k] - ob.relWorld.m[k]) > 1e-9) return false;
            }
        }
        return true;
    };

    const size_t rebuiltBeforePass2 = outRebuiltMeshIndices.size();
    const bool pass01ChangedMesh = (rebuiltBeforePass2 > 0u) || anyPass01Cleared;

    // Pass 2: CSG Boolean (bottom-up depth order for nested Booleans + 2D Planar Spline Boolean!) & Volumetric Unite
    std::vector<u32> pass2Order;
    if (!booleanParams_.empty() || !uniteParams_.empty()) {
        if (scoped && !pass01ChangedMesh && !csgTransformMoved) {
            std::vector<u32> seedSlots;
            seedSlots.reserve(changedOwners.size());
            for (u32 raw : changedOwners) {
                const EntityId cid{raw};
                if (isAlive(cid)) seedSlots.push_back(handles_.toDense(cid));
            }
            std::vector<u32> candidateCsg;
            collectDependentCsgOwners(seedSlots, true, candidateCsg);
            pass2Order.reserve(candidateCsg.size());
            for (u32 s : candidateCsg) {
                if ((flags_[s] & kEntityEnabled) == 0u) {
                    dirtyWhileDisabledCad_.insert(entityIds_[s].raw);
                } else {
                    pass2Order.push_back(s);
                }
            }
        } else {
            pass2Order.reserve(booleanParams_.size() + uniteParams_.size());
            for (u32 i = 0; i < n; ++i) {
                if (kinds_[i] != EntityKind::Boolean && kinds_[i] != EntityKind::Unite) continue;
                if ((flags_[i] & kEntityEnabled) == 0u) {
                    dirtyWhileDisabledCad_.insert(entityIds_[i].raw);
                    continue;
                }
                pass2Order.push_back(i);
            }
        }
    }
    if (pass2Order.size() > 1u) {
        if (depthOrderDirty_) rebuildDepthOrder();
        std::stable_sort(pass2Order.begin(), pass2Order.end(), [&](u32 a, u32 b) {
            return depths_[a] > depths_[b]; // Deepest nested generators evaluate first!
        });
    }

    for (u32 i : pass2Order) {
        const EntityId id = entityIds_[i];
        dirtyWhileDisabledCad_.erase(id.raw);

        if (kinds_[i] == EntityKind::Boolean) {
            const BooleanParams* bp = booleanParams(id);
            if (!bp) continue;
            struct BranchData {
                std::vector<mesh_edit::ConnectSource> srcs;
                u32 baseMat = kInvalidU32;
                bool isCleanEmpty = false;
            };
            std::vector<BranchData> branches;
            std::vector<SplineCageData> splineBranches;
            bool anySolidOperand = false;
            CsgEvalCacheEntry sig{};
            sig.paletteRev = meshPaletteRevision_;
            sig.kind      = 1u;
            sig.boolOp    = static_cast<u8>(bp->op);
            sig.hadMesh   = (meshIndices_[i] != kInvalidU32);
            for (EntityId child : childrenOf(id)) {
                if (!isAlive(child)) continue;
                const u32 cSlot = handles_.toDense(child);
                if ((flags_[cSlot] & kEntityEnabled) == 0) continue;

                // Cleanly-empty nested Boolean branch (no mesh, no error): preserve as an empty solid branch!
                if (kinds_[cSlot] == EntityKind::Boolean) {
                    if (const auto* cbr = booleanEvalReport(child); cbr && cbr->evaluated && cbr->empty && !cbr->planar) {
                        BranchData bd{};
                        bd.isCleanEmpty = true;
                        branches.push_back(std::move(bd));
                        anySolidOperand = true;
                        continue;
                    }
                }

                std::vector<EvaluatedOccurrence> occs;
                collectSubtreeMeshes(child, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled, occs, 0, false, false, true, id);
                if (!occs.empty()) {
                    BranchData bd{};
                    bd.baseMat = occs[0].materialId;
                    bd.srcs.reserve(occs.size());
                    const u32 branchIdx = static_cast<u32>(branches.size());
                    for (const auto& o : occs) {
                        if (o.meshIndex < meshes.size() && !meshes[o.meshIndex].indices.empty()) {
                            const Mat4d& relW = o.world;
                            bd.srcs.push_back({&meshes[o.meshIndex], relW, o.materialId});
                            sig.operands.push_back({branchIdx, o.meshIndex, slotRevOf(o.meshIndex), meshes[o.meshIndex].provenanceId, o.materialId, relW});
                        }
                    }
                    if (!bd.srcs.empty()) {
                        branches.push_back(std::move(bd));
                        anySolidOperand = true;
                    }
                } else {
                    std::vector<SplineCageData> childCages;
                    collectSplineCagesInGenSpace(id, child, childCages);
                    if (!childCages.empty()) {
                        SplineCageData merged = (childCages.size() == 1u)
                            ? std::move(childCages[0])
                            : spline_generators::mergeSplineCages(childCages);
                        splineBranches.push_back(std::move(merged));
                    }
                }
            }
            if (splineBranches.empty()) {
                if (auto cit = lastCsgEvalCache_.find(id.raw); cit != lastCsgEvalCache_.end() && csgCacheMatches(cit->second, sig)) {
                    continue;
                }
            }
            if (!anySolidOperand && splineBranches.size() >= 2u) {
                // 2D Planar Spline Boolean via shared C++23 boolean_kernel::evaluatePlanarBoolean!
                clearGeneratedMesh(id);
                auto mmCages = std::move(splineBranches);
                f64 minApprox = 10.0;
                for (auto& mc : mmCages) {
                    rescaleSplineCage(mc, 1000.0);
                    if (mc.approxAngle > 0.0) minApprox = std::min(minApprox, mc.approxAngle);
                    for (const auto& s : mc.segments) {
                        if (s.approxAngle && *s.approxAngle > 0.0) minApprox = std::min(minApprox, *s.approxAngle);
                    }
                }
                auto runPlanarPair = [&](const SplineCageData& cgA, const SplineCageData& cgB, cad::BooleanOp opKind, SplineCageData& outMm, std::string& errOut) -> bool {
                    std::vector<std::string> idsA, idsB;
                    idsA.reserve(cgA.segments.size());
                    for (size_t si = 0; si < cgA.segments.size(); ++si) idsA.push_back(cgA.segments[si].id.empty() ? ("e" + std::to_string(si)) : cgA.segments[si].id);
                    idsB.reserve(cgB.segments.size());
                    for (size_t si = 0; si < cgB.segments.size(); ++si) idsB.push_back(cgB.segments[si].id.empty() ? ("e" + std::to_string(si)) : cgB.segments[si].id);
                    const auto anA = cgA.segments.empty() ? spline_outline_cage::OutlineAnalysis{true, "", {}, false, {}} : spline_outline_cage::analyzeSplineOutline(cgA, idsA);
                    const auto anB = cgB.segments.empty() ? spline_outline_cage::OutlineAnalysis{true, "", {}, false, {}} : spline_outline_cage::analyzeSplineOutline(cgB, idsB);
                    if (!anA.ok || !anB.ok) { errOut = "Spline Boolean needs closed coplanar contours"; return false; }
                    for (const auto& ch : anA.chains) if (!ch.closed) { errOut = "Spline Boolean needs closed coplanar contours"; return false; }
                    for (const auto& ch : anB.chains) if (!ch.closed) { errOut = "Spline Boolean needs closed coplanar contours"; return false; }

                    spline_outline_cage::OutlinePlane plane{};
                    if (anA.hasPlane) plane = anA.plane;
                    else if (anB.hasPlane) plane = anB.plane;
                    else { plane.origin = {0, 0, 0}; plane.normal = {0, 1, 0}; plane.u = {1, 0, 0}; plane.v = {0, 0, -1}; }
                    f64 extent = 1.0;
                    for (const auto& vt : cgA.vertices) extent = std::max(extent, length(vt.pos - plane.origin));
                    if (anB.hasPlane && std::abs(dot(plane.normal, anB.plane.normal)) < 1.0 - 1e-7) {
                        errOut = "Spline Boolean operands must lie in one plane";
                        return false;
                    }
                    for (const auto& vt : cgB.vertices) {
                        if (std::abs(dot(vt.pos - plane.origin, plane.normal)) > extent * 1e-7) {
                            errOut = "Spline Boolean operands must lie in one plane";
                            return false;
                        }
                    }

                    auto proj = [&](const Vec3d& p) -> std::array<f64, 2> {
                        const Vec3d d = p - plane.origin;
                        return {dot(d, plane.u), dot(d, plane.v)};
                    };
                    std::vector<std::vector<std::array<f64, 2>>> contoursA, contoursB;
                    cad::boolean_kernel::PlanarCurveSource csrc{};
                    auto addSide = [&](const SplineCageData& cg, const spline_outline_cage::OutlineAnalysis& an, int side, u32 pathBase,
                                       std::vector<std::vector<std::array<f64, 2>>>& outContours) {
                        std::unordered_map<std::string, size_t> segMap;
                        for (size_t si = 0; si < cg.segments.size(); ++si) {
                            segMap[cg.segments[si].id.empty() ? ("e" + std::to_string(si)) : cg.segments[si].id] = si;
                        }
                        for (size_t ci = 0; ci < an.chains.size(); ++ci) {
                            const auto& chain = an.chains[ci];
                            const u32 pathId = pathBase + static_cast<u32>(ci);
                            std::vector<std::array<f64, 2>> pts;
                            std::vector<cad::boolean_kernel::PlanarEdgeSpan> spans;
                            u32 piece = 0u;
                            for (const auto& ce : chain.edges) {
                                auto it = segMap.find(ce.id);
                                if (it == segMap.end()) continue;
                                const auto& seg = cg.segments[it->second];
                                if (seg.a >= cg.vertices.size() || seg.b >= cg.vertices.size()) continue;
                                const Vec3d p0 = cg.vertices[seg.a].pos;
                                const Vec3d p3 = cg.vertices[seg.b].pos;
                                const Vec3d p1 = p0 + seg.ha;
                                const Vec3d p2 = p3 + seg.hb;
                                std::array<Vec3d, 4> cp3 = {p0, p1, p2, p3};
                                if (ce.reversed) std::reverse(cp3.begin(), cp3.end());
                                const u32 curveIdx = static_cast<u32>(csrc.curves.size());
                                cad::boolean_kernel::PlanarCurve pc{};
                                for (int k = 0; k < 4; ++k) pc.cp[static_cast<size_t>(k)] = proj(cp3[static_cast<size_t>(k)]);
                                pc.path = pathId;
                                pc.piece = piece++;
                                pc.angle = (seg.approxAngle && *seg.approxAngle > 0.0) ? *seg.approxAngle
                                         : (cg.approxAngle > 0.0 ? cg.approxAngle : 10.0);
                                pc.soft = seg.soft;
                                csrc.curves.push_back(pc);

                                std::vector<spline_sampling::SampledCubicPoint> samples;
                                spline_sampling::sampleCubicSegment(p0, p3, seg.ha, seg.hb, pc.angle, samples);
                                if (ce.reversed) {
                                    std::reverse(samples.begin(), samples.end());
                                    for (auto& sp : samples) sp.t = 1.0 - sp.t;
                                }
                                for (size_t j = 0; j + 1u < samples.size(); ++j) {
                                    pts.push_back(proj(samples[j].position));
                                    spans.push_back({curveIdx, samples[j].t, samples[j + 1u].t});
                                }
                            }
                            if (pts.size() >= 3u) {
                                outContours.push_back(std::move(pts));
                                csrc.edges[static_cast<size_t>(side)].push_back(std::move(spans));
                            }
                        }
                    };
                    addSide(cgA, anA, 0, 0u, contoursA);
                    addSide(cgB, anB, 1, static_cast<u32>(anA.chains.size()), contoursB);
                    const auto bkOp = (opKind == cad::BooleanOp::Union) ? cad::boolean_kernel::Op::Union
                                    : (opKind == cad::BooleanOp::Intersect ? cad::boolean_kernel::Op::Intersection : cad::boolean_kernel::Op::Difference);
                    const auto pres = cad::boolean_kernel::evaluatePlanarBoolean(contoursA, contoursB, bkOp, &csrc);
                    if (!pres.ok) { errOut = pres.error.empty() ? "Planar Boolean failed" : pres.error; return false; }

                    outMm = SplineCageData{};
                    outMm.approxAngle = minApprox;
                    auto lift = [&](const std::array<f64, 2>& q) -> Vec3d {
                        return plane.origin + plane.u * q[0] + plane.v * q[1];
                    };
                    u32 nextV = 1u, nextS = 1u, nextQ = 1u;
                    for (const auto& contour : pres.curveContours) {
                        if (contour.empty()) continue;
                        SplineSequence seq{};
                        seq.id = "q" + std::to_string(nextQ++);
                        seq.closed = true;
                        const u32 vBase = static_cast<u32>(outMm.vertices.size());
                        seq.first = vBase;
                        const size_t m = contour.size();
                        for (size_t k = 0; k < m; ++k) {
                            SplineVertex sv{};
                            sv.id = "v" + std::to_string(nextV++);
                            sv.pos = lift(contour[k].cp[0]);
                            outMm.vertices.push_back(std::move(sv));
                        }
                        for (size_t k = 0; k < m; ++k) {
                            const Vec3d c0 = lift(contour[k].cp[0]);
                            const Vec3d c1 = lift(contour[k].cp[1]);
                            const Vec3d c2 = lift(contour[k].cp[2]);
                            const Vec3d c3 = lift(contour[k].cp[3]);
                            SplineSegment sg{};
                            sg.id = "e" + std::to_string(nextS++);
                            sg.a = vBase + static_cast<u32>(k);
                            sg.b = vBase + static_cast<u32>((k + 1u) % m);
                            sg.ha = c1 - c0;
                            sg.hb = c2 - c3;
                            sg.sequence = seq.id;
                            sg.hasSoft = true;
                            sg.soft = contour[k].soft;
                            sg.approxAngle = (contour[k].angle > 0.0) ? contour[k].angle : minApprox;
                            seq.segments.push_back(static_cast<u32>(outMm.segments.size()));
                            outMm.segments.push_back(std::move(sg));
                        }
                        outMm.sequences.push_back(std::move(seq));
                    }
                    outMm.nextId = syncSplineNextId(outMm);
                    return true;
                };

                SplineCageData accMm{};
                std::string pErr;
                bool pOk = runPlanarPair(mmCages[0], mmCages[1], bp->op, accMm, pErr);
                for (size_t bi = 2u; pOk && bi < mmCages.size(); ++bi) {
                    SplineCageData nextMm{};
                    pOk = runPlanarPair(accMm, mmCages[bi], bp->op, nextMm, pErr);
                    if (pOk) accMm = std::move(nextMm);
                }
                BooleanEvalReport rep{};
                rep.evaluated = true;
                rep.planar    = true;
                rep.backend   = "planar-boundary-r6";
                if (pOk) {
                    clearEntityError(id);
                    rescaleSplineCage(accMm, 0.001);
                    SplineNodeData sd{};
                    sd.cage = std::move(accMm);
                    sd.approxAngleDeg = minApprox;
                    localSpheres_[i] = spline_edit::computeCageSphere(sd.cage);
                    resolvedSplineSummaries_[id.raw] = {
                        static_cast<u32>(sd.cage.vertices.size()),
                        static_cast<u32>(sd.cage.segments.size()),
                        static_cast<u32>(sd.cage.sourceCells.size())
                    };
                    rep.trusted = true;
                    rep.empty   = sd.cage.segments.empty();
                    splineData_[id.raw] = std::move(sd);
                } else {
                    setEntityError(id, pErr.empty() ? "Planar Boolean failed" : pErr);
                    splineData_.erase(id.raw);
                    resolvedSplineSummaries_.erase(id.raw);
                    rep.trusted = false;
                    rep.empty   = true;
                }
                booleanEvalReports_[id.raw] = std::move(rep);
                markDirtySlot(i);
                fullGpuUploadPending_ = true;
            } else if (branches.size() >= 2) {
                splineData_.erase(id.raw);
                resolvedSplineSummaries_.erase(id.raw);
                auto makeParts = [](const BranchData& bd) {
                    std::vector<cad::BooleanPart> parts;
                    parts.reserve(bd.srcs.size());
                    for (const auto& s : bd.srcs) {
                        parts.push_back({s.mesh, s.relativeTransform, s.baseMaterialId});
                    }
                    return parts;
                };
                CanonicalMesh acc{};
                u32 accMat = branches[0].baseMat;
                bool ok = true;
                bool allDisjoint = true;
                cad::BooleanEvalMeta meta{};
                auto combineBranch = [&](bool accEmpty, const BranchData& rhs) -> bool {
                    if (accEmpty && rhs.isCleanEmpty) {
                        acc = CanonicalMesh{};
                        return true;
                    }
                    if (accEmpty) {
                        if (bp->op != cad::BooleanOp::Union) {
                            acc = CanonicalMesh{};
                            return true;
                        }
                        if (!mesh_edit::connectMeshes(rhs.srcs, acc)) return false;
                        accMat = rhs.baseMat;
                        return true;
                    }
                    if (rhs.isCleanEmpty) {
                        if (bp->op == cad::BooleanOp::Intersect) {
                            acc = CanonicalMesh{};
                        }
                        return true;
                    }
                    const cad::BooleanPart accPart{&acc, acc.placedFrame(Mat4d::identity()), accMat};
                    const auto partsNext = makeParts(rhs);
                    CanonicalMesh next{};
                    if (!cad::computeMeshBooleanParts(std::span<const cad::BooleanPart>(&accPart, 1), partsNext, bp->op, next, jobs, &meta)) {
                        return false;
                    }
                    allDisjoint = allDisjoint && meta.disjointBounds;
                    acc = std::move(next);
                    return true;
                };

                if (branches[0].isCleanEmpty || branches[1].isCleanEmpty) {
                    if (!branches[0].isCleanEmpty) {
                        ok = mesh_edit::connectMeshes(branches[0].srcs, acc);
                    }
                    if (ok) ok = combineBranch(branches[0].isCleanEmpty, branches[1]);
                } else {
                    const auto parts0 = makeParts(branches[0]);
                    const auto parts1 = makeParts(branches[1]);
                    ok = cad::computeMeshBooleanParts(parts0, parts1, bp->op, acc, jobs, &meta);
                    allDisjoint = meta.disjointBounds;
                }
                if (ok && branches.size() > 2) {
                    for (size_t biIdx = 2; biIdx < branches.size(); ++biIdx) {
                        if (!combineBranch(acc.indices.empty(), branches[biIdx])) {
                            ok = false;
                            break;
                        }
                    }
                }

                BooleanEvalReport rep{};
                rep.evaluated = true;
                rep.trusted   = ok;
                rep.empty     = ok && acc.indices.empty();
                rep.disjoint  = ok && allDisjoint;
                rep.backend   = (ok && allDisjoint) ? "webgpu-disjoint" : "frame-wasm-r6";
                rep.readbackBytes = 0u;
                if (ok && !acc.indices.empty()) {
                    const size_t tc = acc.indices.size() / 3u;
                    std::unordered_map<u32, u32> matTriCounts;
                    std::vector<u32> matOrder;
                    for (size_t t = 0; t < tc; ++t) {
                        u32 gid = 0u;
                        if (t < acc.triMaterialIds.size() && acc.triMaterialIds[t] > 0u) {
                            const size_t pi = static_cast<size_t>(acc.triMaterialIds[t] - 1u);
                            if (pi < acc.materialPalette.size()) gid = acc.materialPalette[pi];
                        } else if (accMat != kInvalidU32) {
                            gid = accMat;
                        }
                        auto [it, ins] = matTriCounts.emplace(gid, 0u);
                        if (ins) matOrder.push_back(gid);
                        ++it->second;
                    }
                    for (u32 gid : matOrder) rep.materialCounts.push_back({gid, matTriCounts[gid]});

                    clearEntityError(id);
                    acc.name = names_[i];
                    assignGeneratedMesh(id, std::move(acc));
                } else {
                    if (!ok) setEntityError(id, meta.error.empty() ? "Boolean could not combine operand meshes" : meta.error);
                    else clearEntityError(id);
                    clearGeneratedMesh(id);
                }
                booleanEvalReports_[id.raw] = std::move(rep);
            } else {
                splineData_.erase(id.raw);
                resolvedSplineSummaries_.erase(id.raw);
                booleanEvalReports_.erase(id.raw);
                clearEntityError(id);
                clearGeneratedMesh(id);
            }
            sig.hadMesh = (meshIndices_[i] != kInvalidU32);
            lastCsgEvalCache_[id.raw] = std::move(sig);
        } else if (kinds_[i] == EntityKind::Unite) {
            const cad::UniteParams* up = uniteParams(id);
            if (!up) continue;
            cad::UniteParams evalUp = *up;
            if (interactiveTransformActive_ && !evalUp.fast) evalUp.fast = true; // Live Fast preview during held drag!
            std::vector<EvaluatedOccurrence> occs;
            for (EntityId child : childrenOf(id)) {
                collectSubtreeMeshes(child, Mat4d::identity(), EntityId::invalid(), kEntityVisible | kEntityEnabled, occs, 0, false, false, true, id);
            }
            std::vector<cad::UniteOperand> uOps;
            uOps.reserve(occs.size());
            CsgEvalCacheEntry sig{};
            sig.paletteRev = meshPaletteRevision_;
            sig.kind        = 2u;
            sig.uniteParams = evalUp;
            sig.hadMesh     = (meshIndices_[i] != kInvalidU32);
            for (const auto& o : occs) {
                if (o.meshIndex < meshes.size() && !meshes[o.meshIndex].indices.empty()) {
                    const Mat4d& relW = o.world;
                    uOps.push_back({&meshes[o.meshIndex], relW, o.materialId});
                    sig.operands.push_back({0u, o.meshIndex, slotRevOf(o.meshIndex), meshes[o.meshIndex].provenanceId, o.materialId, relW});
                }
            }
            if (auto cit = lastCsgEvalCache_.find(id.raw); cit != lastCsgEvalCache_.end() && csgCacheMatches(cit->second, sig)) {
                continue;
            }
            if (!uOps.empty()) {
                CanonicalMesh cm{};
                if (cad::computeMeshUnite(uOps, evalUp, cm, jobs, hostUniteEvaluator)) {
                    clearEntityError(id);
                    if (!cm.indices.empty()) {
                        cm.name = names_[i];
                        assignGeneratedMesh(id, std::move(cm));
                    } else {
                        clearGeneratedMesh(id);
                    }
                } else {
                    setEntityError(id, "Unite failed to generate a surface");
                    clearGeneratedMesh(id);
                }
            } else {
                clearEntityError(id);
                clearGeneratedMesh(id);
            }
            sig.hadMesh = (meshIndices_[i] != kInvalidU32);
            lastCsgEvalCache_[id.raw] = std::move(sig);
        }
    }

    if ((!genOrStructDirty || scoped) && outRebuiltMeshIndices.size() == rebuiltBeforePass2 &&
        pendingMeshSourceRestores_.empty()) {
        return !outRebuiltMeshIndices.empty();
    }

    auto sanitizeRestoredMeshPalette = [&](EntityId eid, CanonicalMesh& cm) {
        if (!cm.materialPalette.empty()) {
            const size_t mc = materials_.size();
            for (size_t pi = 0; pi < cm.materialPalette.size(); ++pi) {
                if (cm.materialPalette[pi] >= mc) {
                    cm.triMaterialIds.eraseSlot(static_cast<u32>(pi + 1u));
                    cm.materialPalette[pi] = 0u;
                }
            }
        }
        applyMaterialTagsToMesh(eid, cm);
    };

    // Drain removed CurvatureTag / QuadPatchTag source-mesh restores by stable Guid128 (C-30)
    // before evaluating active retopology / QuadPatch tags.
    if (!pendingMeshSourceRestores_.empty()) {
        auto restores = std::move(pendingMeshSourceRestores_);
        pendingMeshSourceRestores_.clear();
        for (auto& r : restores) {
            if (!r.backup || !r.ownerGuid.isValid()) continue;
            const EntityId eid = findByGuid(r.ownerGuid);
            if (!eid.isValid() || !isAlive(eid)) continue;
            if (r.isCurvature) {
                if (auto cit = curvatureTags_.find(eid.raw); cit != curvatureTags_.end()) {
                    bool activeRetopo = false;
                    for (const auto& ct : cit->second) {
                        if (ct.retopology) { activeRetopo = true; break; }
                    }
                    if (activeRetopo) continue;
                }
            } else {
                if (quadPatchTags_.find(eid.raw) != quadPatchTags_.end()) continue;
            }
            const u32 slot = handles_.toDense(eid);
            const u32 mIdx = ensureUniqueMeshSlot(slot);
            if (mIdx == kInvalidU32 || mIdx >= meshes.size()) continue;
            meshes[mIdx] = *r.backup;
            sanitizeRestoredMeshPalette(eid, meshes[mIdx]);
            meshes[mIdx].recomputeBounds();
            localSpheres_[slot] = meshes[mIdx].sphere;
            outRebuiltMeshIndices.push_back(mIdx);
            markDirtySlot(slot);
            fullGpuUploadPending_ = true;
        }
    }

    // Pass 3: Live non-destructive CurvatureTag Retopology (supports MULTIPLE CurvatureTags per entity!) + per-face CurvatureMask sync
    if (!curvatureTags_.empty()) {
        for (auto& [rawId, tagList] : curvatureTags_) {
            if (tagList.empty()) continue;
            const EntityId id{rawId};
            if (!isAlive(id)) continue;
            const u32 slot = handles_.toDense(id);
            if (meshIndices_[slot] == kInvalidU32 || meshIndices_[slot] >= meshes.size()) continue;
            bool needRetopo = false;
            bool anyMasked   = false;
            bool anyUnmasked = false;
            for (const auto& ct : tagList) {
                if (ct.retopology || ct.hasSourceBackup) needRetopo = true;
                if (!ct.maskedFaces.empty()) anyMasked = true;
                else anyUnmasked = true;
            }
            bool needMaskUpdate = false;
            if (anyMasked && !anyUnmasked) {
                const auto& curM = meshes[meshIndices_[slot]];
                const size_t triCount = curM.indices.size() / 3;
                std::vector<u8> checkMask(triCount, 0u);
                for (const auto& ct : tagList) {
                    for (u32 fi : ct.maskedFaces) if (fi < triCount) checkMask[fi] = 1u;
                }
                needMaskUpdate = (curM.triCurvatureMask != checkMask);
            } else if (!meshes[meshIndices_[slot]].triCurvatureMask.empty()) {
                needMaskUpdate = true;
            }
            if (!needRetopo && !needMaskUpdate) continue;
            const u32 targetMi = ensureUniqueMeshSlot(slot);
            if (targetMi == kInvalidU32 || targetMi >= meshes.size()) continue;
            CanonicalMesh& m = meshes[targetMi];
            bool meshChanged = false;
            for (auto& ct : tagList) {
                if (ct.hasSourceBackup) sanitizeRestoredMeshPalette(id, ct.sourceBackup);
                if (ct.retopology || ct.hasSourceBackup) {
                    if (ct.applyLiveRetopology(m)) {
                        sanitizeRestoredMeshPalette(id, m);
                        localSpheres_[slot] = m.sphere;
                        meshChanged = true;
                    }
                }
            }
            const size_t triCount = m.indices.size() / 3;
            if (anyMasked && !anyUnmasked) {
                std::vector<u8> wantMask(triCount, 0u);
                for (const auto& ct : tagList) {
                    for (u32 fi : ct.maskedFaces) {
                        if (fi < triCount) wantMask[fi] = 1u;
                    }
                }
                if (m.triCurvatureMask != wantMask) {
                    m.triCurvatureMask = std::move(wantMask);
                    meshChanged = true;
                }
            } else if (!m.triCurvatureMask.empty()) {
                m.triCurvatureMask.clear();
                meshChanged = true;
            }
            if (meshChanged) {
                outRebuiltMeshIndices.push_back(targetMi);
                markDirtySlot(slot);
                fullGpuUploadPending_ = true;
            }
        }
    }

    for (auto& [rawId, qt] : quadPatchTags_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
        const u32 slot = handles_.toDense(id);
        const u32 mi = meshIndices_[slot];
        if (mi >= meshes.size() || meshes[mi].positions.empty() || meshes[mi].indices.size() < 3u) continue;
        if (!qt.sourceBackup) qt.resetSource(std::make_shared<CanonicalMesh>(meshes[mi]));
        // An authored crease change invalidates the cage, never the source
        // topology. A duplicate or history entry may still use the prior angle.
        if (qt.appliedCells && qt.sourceBackup->creaseAngleDeg != meshes[mi].creaseAngleDeg) {
            if (qt.sourceBackup.use_count() > 1) qt.sourceBackup = std::make_shared<CanonicalMesh>(*qt.sourceBackup);
            qt.sourceBackup->creaseAngleDeg = meshes[mi].creaseAngleDeg;
            qt.appliedCells = 0;
        }
        if (qt.appliedCells == qt.cells && qt.liveCage) continue;
        CanonicalMesh surface;
        if (!prepareQuadPatch(qt, surface, jobs, quadPatchGpuFn)) continue;
        const u32 target = ensureUniqueMeshSlot(slot);
        if (target >= meshes.size()) { qt.appliedCells = 0; continue; }
        applyMaterialTagsToMesh(id, surface);
        meshes[target] = std::move(surface);
        localSpheres_[slot] = meshes[target].sphere;
        outRebuiltMeshIndices.push_back(target);
        markDirtySlot(slot);
        fullGpuUploadPending_ = true;
    }

    return !outRebuiltMeshIndices.empty();
}

EntityId SceneStore::resolveSplineSource(EntityId id) const {
    if (!id.isValid() || !isAlive(id)) return EntityId::invalid();
    if (splineData(id) != nullptr) return id;
    const u32 slot = handles_.toDense(id);
    if (kinds_[slot] == EntityKind::SplinePatch) {
        for (EntityId child : childrenOf(id)) {
            if (splineData(child) != nullptr) return child;
        }
    }
    return EntityId::invalid();
}

EntityId SceneStore::resolveMorphOwner(EntityId id) const {
    if (!id.isValid() || !isAlive(id)) return EntityId::invalid();
    if (morphTag(id) != nullptr) return id;
    const EntityId p = parentOf(id);
    if (p.isValid() && isAlive(p) && kinds_[handles_.toDense(p)] == EntityKind::SplinePatch && morphTag(p) != nullptr) {
        return p;
    }
    return EntityId::invalid();
}

bool SceneStore::hasActiveMorphEditSession() const {
    for (const auto& [rawId, mt] : morphTags_) {
        if (mt.editSession.active && isAlive(EntityId{rawId})) return true;
    }
    return false;
}

bool SceneStore::enterMorphEditSession(EntityId id) {
    MorphTag* mt = morphTag(id);
    if (!mt) return false;
    if (!mt->editSession.active) {
        mt->editSession.active = true;
        mt->editSession.suspendAutoEval = false;
        mt->editSession.origMode = mt->mode;
        mt->editSession.origActivePoseIndex = mt->activePoseIndex;
        mt->editSession.origWeights.clear();
        mt->editSession.origWeights.reserve(mt->poses.size());
        for (const auto& p : mt->poses) mt->editSession.origWeights.push_back(p.weight);
        auto& tl = animation_.timeline();
        auto clock = editor::anim_edit::makeTimelineClock(tl, false);
        editor::anim_edit::enterMorphEditClock(clock);
        mt->editSession.origCurrentFrame = clock.savedFrame;
        mt->editSession.origStartFrame   = clock.savedStart;
        mt->editSession.origEndFrame     = clock.savedEnd;
        mt->editSession.origLoop         = clock.savedLoop != 0u;
        animation_.resetPlaybackClock();
        editor::anim_edit::writeTimelineClock(tl, clock);
    }
    if (!mt->poses.empty() && mt->activePoseIndex >= mt->poses.size()) mt->activePoseIndex = 0u;
    for (size_t i = 0; i < mt->poses.size(); ++i) {
        mt->poses[i].weight = (i == mt->activePoseIndex) ? 100.0 : 0.0;
    }
    mt->mode = MorphMode::Edit;
    mt->editSession.suspendAutoEval = false;
    if (mt->isSplineDomain) {
        const EntityId spSrc = resolveSplineSource(id);
        if (spSrc.isValid()) {
            if (auto* sd = splineDataMut(spSrc)) mt->evaluateSpline(sd->cage);
        }
    } else if (canonicalMeshesMut_) {
        const u32 sl = handles_.toDense(id);
        if (sl != kInvalidU32 && meshIndices_[sl] < canonicalMeshesMut_->size()) {
            const u32 curMi = meshIndices_[sl];
            const bool shared = isMeshSlotShared(id, curMi, true);
            u32 targetMi = curMi;
            if (shared) {
                targetMi = static_cast<u32>(canonicalMeshesMut_->size());
                canonicalMeshesMut_->push_back((*canonicalMeshesMut_)[curMi]);
                assignMeshIndexSlot(sl, targetMi);
                localSpheres_[sl] = (*canonicalMeshesMut_)[targetMi].sphere;
                ++structureRevision_; ++cadStructureRevision_;
                fullGpuUploadPending_ = true;
            }
            mt->applyPolygon((*canonicalMeshesMut_)[targetMi]);
            localSpheres_[sl] = (*canonicalMeshesMut_)[targetMi].sphere;
        }
    }
    mt->editSession.suspendAutoEval = true;
    markCadDirty();
    return true;
}

bool SceneStore::exitMorphEditSession(EntityId id) {
    MorphTag* mt = morphTag(id);
    if (!mt || !mt->editSession.active) return false;
    mt->editSession.active = false;
    mt->editSession.suspendAutoEval = false;
    mt->mode = (mt->editSession.origMode == MorphMode::Edit) ? MorphMode::Solve : mt->editSession.origMode;
    for (size_t i = 0; i < mt->poses.size() && i < mt->editSession.origWeights.size(); ++i) {
        mt->poses[i].weight = mt->editSession.origWeights[i];
    }
    auto& tl = animation_.timeline();
    auto clock = editor::anim_edit::makeTimelineClock(tl, true);
    clock.savedFrame = mt->editSession.origCurrentFrame;
    clock.savedStart = mt->editSession.origStartFrame;
    clock.savedEnd   = mt->editSession.origEndFrame;
    clock.savedLoop  = mt->editSession.origLoop ? 1u : 0u;
    editor::anim_edit::exitMorphEditClock(clock);
    animation_.resetPlaybackClock();
    editor::anim_edit::writeTimelineClock(tl, clock);
    if (animation_.hasTracks()) animation_.evaluateIntoScene(*this, tl.currentFrame);
    markCadDirty();
    return true;
}

bool SceneStore::restoreAllSplinePhysicsToRest() {
    if (physicsTags_.empty()) return false;
    bool any = false;
    for (auto& [rawId, pt] : physicsTags_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
        const EntityId src = resolveSplineSource(id);
        if (!src.isValid()) continue;
        if (auto* sd = splineDataMut(src)) {
            if (pt.restoreToRest(sd->cage)) any = true;
        }
    }
    if (any) ++cadGeneratorRevision_;
    return any;
}

bool SceneStore::stepSplinePhysics(f64 dtSec,
                                   std::vector<CanonicalMesh>* meshes,
                                   std::vector<u32>& outRebuiltMeshIndices,
                                   const GpuSplinePatchFn& gpuPatchFn,
                                   EntityId onlyEntity, PhysicsProgress* progress) {
    outRebuiltMeshIndices.clear();
    if (physicsTags_.empty()) return false;
    std::vector<BoundPhysicsSphere> spheres;
    std::vector<clearance::SurfaceProjector> surfaces;
    bool anyMoved = false;
    for (auto& [rawId, pt] : physicsTags_) {
        if (!pt.enabled) continue;
        const EntityId id{rawId};
        if (onlyEntity.isValid() && id != onlyEntity) continue;
        if (!isAlive(id)) continue;
        const EntityId splineOwner = resolveSplineSource(id);
        if (!splineOwner.isValid()) continue;
        if (auto* sd = splineDataMut(splineOwner)) {
            const u32 slot = handles_.toDense(splineOwner);
            const Mat4d invOwnerW = Mat4d::inverseAffine(worldTransforms_[slot].metres());
            spheres.clear();
            surfaces.clear();
            for (const Guid128& cg : pt.colliderEntityGuids) {
                const EntityId cid = findByGuid(cg);
                if (!cid.isValid() || !isAlive(cid) || cid == id || cid == splineOwner) continue;
                const u32 cSlot = handles_.toDense(cid);
                const u32 cMeshIdx = meshIndices_[cSlot];
                // An indexed collider always uses its triangles. A cage-only
                // caller cannot silently change the contact to a sphere.
                if (cMeshIdx != kInvalidU32) {
                    if (!meshes || cMeshIdx >= meshes->size()) return false;
                    const auto& cm = (*meshes)[cMeshIdx];
                    if (cm.indices.empty()) continue;
                    const auto toLocal = Mat4d::mulAffine(invOwnerW,
                        placedEntityWorld(cid, worldTransforms_[cSlot].metres()));
                    if (!surfaces.emplace_back().build(cm.positions, cm.indices, &toLocal)) return false;
                    continue;
                }
                const auto& ls = localSpheres_[cSlot];
                const Mat4d colliderW = placedEntityWorld(cid, worldTransforms_[cSlot].metres());
                const Vec3d cw = colliderW.transformPoint({ls.x, ls.y, ls.z});
                const Vec3d scl = colliderW.columnLengths();
                const f64 maxS = std::max({scl.x, scl.y, scl.z, 1e-4});
                const Vec3d ownerScl = worldTransforms_[slot].metres().columnLengths();
                const f64 minOwnS = std::max(std::min({ownerScl.x, ownerScl.y, ownerScl.z}), 1e-4);
                spheres.push_back({invOwnerW.transformPoint(cw),
                                   std::max(static_cast<f64>(ls.r) * maxS / minOwnS, 0.05)});
            }
            std::vector<Vec3d> morphTargets;
            const std::vector<Vec3d>* targetsPtr = nullptr;
            EntityId mOwner = resolveMorphOwner(id);
            if (!mOwner.isValid()) mOwner = resolveMorphOwner(splineOwner);
            if (mOwner.isValid()) {
                if (const MorphTag* mt = morphTag(mOwner); mt && mt->enabled && mt->isSplineDomain && mt->mode == MorphMode::Solve && !mt->poses.empty()) {
                    SplineCageData morphedCage = sd->cage;
                    if (mt->evaluateSpline(morphedCage) && morphedCage.vertices.size() == sd->cage.vertices.size()) {
                        morphTargets.resize(morphedCage.vertices.size());
                        for (size_t vi = 0; vi < morphedCage.vertices.size(); ++vi) morphTargets[vi] = morphedCage.vertices[vi].pos;
                        targetsPtr = &morphTargets;
                    }
                }
            }
            const bool ok = pt.step(sd->cage, dtSec, targetsPtr, spheres, progress, surfaces);
            if (!ok && progress) return false;
            anyMoved |= ok;
        }
    }
    if (!anyMoved) return false;
    ++cadGeneratorRevision_;
    if (meshes) evaluateCadGenerators(*meshes, outRebuiltMeshIndices, gpuPatchFn);
    return true;
}

} // namespace frame
