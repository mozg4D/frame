#include "scene_store_internal.hpp"
#include "core/expansion_budget.hpp"
#include "editor/replica_graph.hpp"
#include "editor/inspection.hpp"
#include "editor/selection.hpp"
#include "geometry/spline_sampling.hpp"
#include <bit>
#include <cstring>

namespace frame {

using namespace store_detail;

namespace {
struct SurfaceKey {
    f64 x, y, z;
    bool operator==(const SurfaceKey&) const = default;
};
struct SurfaceKeyHash {
    size_t operator()(SurfaceKey p) const noexcept {
        const auto word = [](f64 x) { return std::bit_cast<u64>(x == 0.0 ? 0.0 : x); };
        return static_cast<size_t>(detail::mixGuidBits(word(p.x)) ^
                                   detail::mixGuidBits(word(p.y) + 0x9e3779b97f4a7c15ULL) ^
                                   detail::mixGuidBits(word(p.z) + 0x517cc1b727220a95ULL));
    }
};

constexpr u64 occurrenceBytes = sizeof(EvaluatedOccurrence) + sizeof(GpuInstanceData);
constexpr u64 sampledPlacementBytes = sizeof(Mat4d) + occurrenceBytes;
constexpr auto placementError = "Cloner placements exceed available memory or 32-bit viewport IDs";

bool fitsPlacements(u64 count, u64 bytes = occurrenceBytes) {
    return count <= UINT32_MAX && count <= ExpansionBudget::remainingBytes() / bytes;
}

// Continue the area-weighted stream while candidates fit. On a rejection,
// search uncovered surface directly rather than guessing a number of retries.
bool sampleSurfacePoisson(std::span<const SurfaceSampleSource> sources, std::span<const Mat4d> toGenerator,
                          f64 radius, u32 wanted, u32 seed, ExpansionBudget& budget, auto&& emit) {
    if (!(radius > 0.0) || !std::isfinite(radius)) return false;
    struct Center { Vec3d at; u32 next, clippedBy = kInvalidU32; bool queued = false; };
    std::vector<Center> points;
    std::unordered_map<SurfaceKey, u32, SurfaceKeyHash> grid;
    const auto key = [radius](Vec3d p) {
        return SurfaceKey{std::floor(p.x / radius), std::floor(p.y / radius), std::floor(p.z / radius)};
    };
    const auto covers = [radius](Vec3d p, Vec3d q) {
        const Vec3d d = p - q;
        return std::abs(d.x) < radius && std::abs(d.y) < radius && std::abs(d.z) < radius &&
               std::hypot(d.x, d.y, d.z) < radius;
    };
    const auto blocker = [&](Vec3d p) {
        const SurfaceKey cell = key(p);
        for (int z = -1; z <= 1; ++z) for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
            const auto it = grid.find({cell.x + x, cell.y + y, cell.z + z});
            if (it == grid.end()) continue;
            for (u32 j = it->second; j != kInvalidU32; j = points[j].next)
                if (covers(p, points[j].at)) return j;
        }
        return kInvalidU32;
    };
    const auto accept = [&](u32 source, Vec3d local, Vec3d p, Vec3d normal) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        const u32 id = static_cast<u32>(points.size());
        if (!budget.grow(points, u64(id) + 1u) ||
            !budget.take(occurrenceBytes + sizeof(std::pair<const SurfaceKey, u32>) + 4 * sizeof(void*)) ||
            !emit(source, local, normal)) return false;
        auto head = grid.try_emplace(key(p), kInvalidU32).first;
        points.push_back({p, head->second});
        head->second = id;
        return true;
    };
    const auto randomFill = [&]() {
        while (points.size() < wanted) {
            f64 sample[6];
            u32 source;
            if (!sampleSurfacePointsLcgRange(sources, 0, 1, 1, seed, sample, &source)) return false;
            const Vec3d v{sample[0], sample[1], sample[2]};
            const Vec3d p = toGenerator[source].transformPoint(v);
            if (blocker(p) != kInvalidU32) break;
            if (!accept(source, v, p, {sample[3], sample[4], sample[5]})) return false;
        }
        return true;
    };
    if (!randomFill()) return false;

    // Clip a triangle to the Voronoi cells of the covering points encountered
    // on it. A convex polygon whose corners all lie in one open ball is covered.
    // Each bisector visits a distinct blocker, queued once per triangle. Every
    // point stays in at least its nearest queued center's cell, so exhausting
    // the queue certifies coverage without a recursive subdivision grid.
    std::vector<u32> queue;
    std::vector<Vec3d> cell, clipped;
    if (points.size() < wanted && !budget.reserve(cell, 3)) return false;
    for (u32 source = 0; source < sources.size() && points.size() < wanted; ++source) {
        const auto& mesh = sources[source];
        const auto& toGen = toGenerator[source];
        for (u32 t = 0; t < mesh.triangleCount && points.size() < wanted; ++t) {
            const auto vertex = [&](size_t k) {
                const auto* v = mesh.positions + size_t(mesh.indices[size_t(t) * 3 + k]) * 3;
                return Vec3d{v[0], v[1], v[2]};
            };
            const Vec3d a = vertex(0), b = vertex(1), c = vertex(2);
            const Vec3d n = cross(b - a, c - a);
            const f64 lengthN = length(n);
            if (!(lengthN > 0.0)) continue;
            const Vec3d normal = n * (1.0 / lengthN);
            const Vec3d middle = (a + b + c) * (1.0 / 3.0);
            const auto cover = [&](Vec3d v, Vec3d p, u32& owner) {
                owner = blocker(p);
                if (owner == kInvalidU32) {
                    // Prefer a point inside the face when it also covers the witness.
                    const f64 distance = length(toGen.transformPoint(middle) - p);
                    const auto q = v + (middle - v) * (distance > radius * 0.5 ? radius * 0.5 / distance : 1.0);
                    const auto gp = toGen.transformPoint(q);
                    const bool interior = covers(gp, p) && blocker(gp) == kInvalidU32;
                    owner = static_cast<u32>(points.size());
                    if (!accept(source, interior ? q : v, interior ? gp : p, normal) || !randomFill()) return false;
                }
                if (!points[owner].queued) {
                    if (!budget.grow(queue, queue.size() + 1)) return false;
                    queue.push_back(owner);
                    points[owner].queued = true;
                }
                return true;
            };
            u32 first;
            if (!cover(a, toGen.transformPoint(a), first)) return false;
            for (size_t j = 0; j < queue.size() && points.size() < wanted; ++j) {
                const u32 id = queue[j];
                const Vec3d center = points[id].at;
                cell.assign({a, b, c});
                for (size_t i = 0; i < cell.size();) {
                    const Vec3d v = cell[i++];
                    const Vec3d p = toGen.transformPoint(v);
                    if (covers(p, center)) continue;
                    u32 other;
                    if (!cover(v, p, other)) return false;
                    if (points.size() == wanted) return true;
                    if (points[other].clippedBy == id) continue; // rounded point on an existing bisector
                    points[other].clippedBy = id;
                    const Vec3d delta = points[other].at - center;
                    const f64 scale = std::max({std::abs(delta.x), std::abs(delta.y), std::abs(delta.z)});
                    const Vec3d axis{delta.x / scale, delta.y / scale, delta.z / scale};
                    const auto side = [&](Vec3d local) {
                        return dot(toGen.transformPoint(local) - center - delta * 0.5, axis);
                    };
                    clipped.clear();
                    if (!budget.grow(clipped, cell.size() * 2)) return false;
                    Vec3d prev = cell.back();
                    f64 from = side(prev);
                    for (Vec3d cur : cell) {
                        const f64 to = side(cur);
                        if ((from < 0 && to > 0) || (from > 0 && to < 0))
                            clipped.push_back(prev + (cur - prev) * (from / (from - to)));
                        if (to <= 0) clipped.push_back(cur);
                        prev = cur;
                        from = to;
                    }
                    cell.swap(clipped);
                    i = 0;
                }
            }
            for (u32 id : queue) {
                points[id].queued = false;
                points[id].clippedBy = kInvalidU32;
            }
            queue.clear();
        }
    }
    return true;
}
} // namespace

bool SceneStore::applyInstanceLocalization(const HistoryLocalizeOp& op, bool undo) {
    const auto owner = findByGuid(op.owner);
    if (!isAlive(owner)) return false;
    const u32 slot = handles_.toDense(owner);
    if (undo) {
        instanceParams_[owner.raw] = op.source;
    } else {
        instanceParams_.erase(owner.raw);
    }
    kinds_[slot] = undo ? EntityKind::Instance : EntityKind::Group;
    explicitPivots_[slot] = !undo || op.explicitPivot;
    assignMeshIndexSlot(slot, undo ? op.displayMesh : kInvalidU32);
    localSpheres_[slot] = undo ? op.sphere : BoundingSphere4f{};
    lastGeneratorErrors_.erase(owner.raw);
    markDirtySlot(slot);
    markCadDirty();
    ++structureRevision_;
    ++cadStructureRevision_;
    fullGpuUploadPending_ = true;
    if (undo) return restoreSelection(op.before);
    selectSingle(owner);
    return true;
}

void SceneStore::finishInstanceLocalization(EntityId owner, HistoryEntry* history) {
    const u32 slot = handles_.toDense(owner);
    HistoryLocalizeOp op{guids_[slot], *instanceParams(owner), meshIndices_[slot], localSpheres_[slot],
                         bool(explicitPivots_[slot]), history ? captureSelection() : HistorySelection{}};
    applyInstanceLocalization(op, false);
    if (history) history->ops.emplace_back(std::move(op));
}

bool SceneStore::localizeInstances(std::span<const EntityId> ids, const std::function<bool(EntityId)>& readFile) {
    for (const EntityId id : ids)
        if (!isAlive(id) || !instanceParams(id)) return false;
    const auto roots = distinctRoots({ids.begin(), ids.end()}, false);
    if (roots.empty()) return false;
    const auto unpack = [&](EntityId id) {
        const auto* ip = instanceParams(id);
        if (!ip) return false;
        if (!ip->externalFile.empty()) return readFile(id);
        return ip->sourceGuid.isValid() && !bakeGeneratorToEntities(id, true).empty();
    };
    if (roots.size() == 1u) return unpack(roots.front());

    // Retain the pending Redo branch and all provisional identities until
    // the last placement has succeeded. A surrounding api.batch owns rollback.
    const bool ownBatch = !history_.recording();
    if (ownBatch && !beginAtomicBatch(roots.size() + 1u)) return false;
    for (EntityId id : roots) {
        if (!unpack(id) || atomicBatchFailed()) {
            if (ownBatch) rollbackAtomicBatch();
            return false;
        }
    }
    auto before = captureSelection();
    setSelectionWithPrimary(roots, roots.front());
    HistoryEntry selection;
    selection.ops.emplace_back(HistorySelectionOp{std::move(before), captureSelection()});
    commitHistory(std::move(selection));
    if (!ownBatch) return !atomicBatchFailed();
    if (commitAtomicBatch()) return true;
    rollbackAtomicBatch();
    return false;
}

// The owner keeps its frame. The copied root cancels exactly its source pivot.
// Avoid a parent/world round trip, especially below distant or mirrored parents.
bool InstanceParams::localizeFrame(const Mat4d& sourcePivotMm, Mat4d& localMm) {
    if (!Mat4d::tryInverseAffine(sourcePivotMm, localMm)) return false;
    for (double value : localMm.m) if (!std::isfinite(value)) return false;
    return true;
}

// Each input is omitted (-1), explicitly cleared (0) or supplied (1).
// The ABI carries only presence and intent. Names and paths stay host-owned.
u32 InstanceParams::sourceWrites(i32 object, i32 file) {
    if (object < -1 || object > 1 || file < -1 || file > 1 || (object == 1 && file == 1))
        return Conflict;
    if (object == 1 || file == 1) return Object | File;
    return (object == 0 ? Object : 0u) | (file == 0 ? File : 0u);
}

bool InstanceParams::applySource(const Guid128* object, const std::string* file) {
    const u32 write = sourceWrites(object ? int(object->isValid()) : -1, file ? int(!file->empty()) : -1);
    if (write == Conflict) return false;
    if (write & Object) sourceGuid = object ? *object : Guid128{};
    if (write & File) {
        if (file) externalFile = *file;
        else externalFile.clear();
    }
    return true;
}

// =============================================================================
// LCA-Cancelling Relative Frames (PWA `objectRelativeFrame` parity)
// =============================================================================

u32 SceneStore::transformParentSlot(u32 slot) const {
    const u32 p = parentSlots_[slot];
    return p < count() && kinds_[p] == EntityKind::Cloner ? kInvalidU32 : p;
}

EntityId SceneStore::transformParentOf(EntityId id) const {
    if (!isAlive(id)) return EntityId::invalid();
    const u32 p = transformParentSlot(toDense(id));
    return p < count() ? entityIds_[p] : EntityId::invalid();
}

void SceneStore::ensureConstrainedPoseCache() const {
    const u32 n = count();
    if (constrainedPoseCache_.size() == n &&
        constrainedPoseStructRev_ == structureRevision_ &&
        constrainedPoseVisRev_ == visibilityRevision_) {
        return;
    }
    constrainedPoseCache_.assign(n, 0u);
    for (u32 i = 0u; i < n; ++i) {
        if (kinds_[i] == EntityKind::Camera) constrainedPoseCache_[i] = 1u;
    }
    for (const auto& [tRaw, tp] : targetParams_) {
        const EntityId tid{tRaw};
        if (!isAlive(tid) || (flags_[handles_.toDense(tid)] & kEntityEnabled) == 0u) continue;
        const EntityId aimed = findByGuid(tp.targetGuid);
        if (aimed.isValid() && isAlive(aimed)) {
            constrainedPoseCache_[handles_.toDense(aimed)] = 1u;
        }
    }
    constrainedPoseStructRev_ = structureRevision_;
    constrainedPoseVisRev_    = visibilityRevision_;
}

std::optional<SceneFrame> SceneStore::objectRelativeFrame(EntityId source, EntityId target,
                                                          std::span<const u32> profilePath) const {
    if (!isAlive(source) || (target.isValid() && !isAlive(target))) return std::nullopt;
    ensureConstrainedPoseCache();
    const auto parent = [&](u32 slot) { return transformParentSlot(slot); };
    const auto local = [&](u32 slot, bool& constrained) {
        constrained = constrainedPoseCache_[slot] != 0;
        return localTransforms_[slot].millimetres();
    };
    const auto relative = [&](u32 from, u32 to, Mat4d& out) {
        const auto worlds = [&](Mat4d& a, Mat4d& b) {
            a = worldTransforms_[from].millimetres();
            b = to == kInvalidU32 ? Mat4d::identity() : worldTransforms_[to].millimetres();
            return true;
        };
        return editor::replica::solveRelativeFrame(count(), from, to, out, parent, local, worlds);
    };
    const auto link = [&](size_t i, u32& ref, Mat4d& pivot) {
        if (profilePath[i] >= count()) return false;
        if (kinds_[profilePath[i]] != EntityKind::Instance) return true;
        if (i + 1 == profilePath.size() || profilePath[i + 1] >= count()) return false;
        ref = profilePath[i + 1];
        pivot = localPivots_[ref].millimetres();
        return true;
    };
    Mat4d out;
    const u32 to = target.isValid() ? toDense(target) : kInvalidU32;
    if (!editor::replica::solveInstanceFrames(toDense(source), to, profilePath, out, relative, link)) return std::nullopt;
    return SceneFrame::fromMm(out);
}

// =============================================================================
// Generator Evaluation (Instance / Symmetry / Cloner) & Active Scene Lights
// =============================================================================

void SceneStore::collectSubtreeMeshes(EntityId root,
                                      const Mat4d& transformPrefix,
                                      EntityId ownerOverride,
                                      u8 ownerFlagsOverride,
                                      std::vector<EvaluatedOccurrence>& out,
                                      const GeneratorPath* path,
                                      bool fromSymmetry,
                                      bool ignoreRootVisibility,
                                      bool requireEnabled,
                                      EntityId relativeTo,
                                      const Mat4d* worldSymmetryPrefix) const {
    if (!isAlive(root)) return;
    // Hierarchy depth is independent of generator dependencies. Walk ordinary
    // subtrees iteratively in browser order and detect cycles on generator edges.
    const EntityId start = root;
    const Mat4d symWorld = worldSymmetryPrefix ? *worldSymmetryPrefix : transformPrefix;
    std::vector<EntityId> pending;
    do {
        if (!pending.empty()) {
            root = pending.back();
            pending.pop_back();
        }
        const u32 slot = handles_.toDense(root);
        if (!(ignoreRootVisibility && root == start) && (flags_[slot] & kEntityVisible) == 0 && ownerOverride != root) continue;
        if (requireEnabled && (flags_[slot] & kEntityEnabled) == 0) continue;

        const EntityKind k = kinds_[slot];
        const bool isRenderableSolid =
            (k == EntityKind::Mesh || k == EntityKind::StockAsset ||
             k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        const bool leaf = isRenderableSolid && meshIndices_[slot] != kInvalidU32;
        const bool generator = k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner;
        std::optional<SceneFrame> placement;
        if (relativeTo.isValid() && (leaf || generator)) {
            placement = objectRelativeFrame(root, relativeTo);
            if (!placement) {
                if (path) path->fail("Invalid relative occurrence frame");
                return;
            }
        }
        if (leaf) {
            EvaluatedOccurrence occ{};
            occ.ownerId              = ownerOverride.isValid() ? ownerOverride : root;
            occ.sourceId             = root;
            occ.symmetrySourceId     = fromSymmetry ? root : EntityId::invalid();
            const Mat4d leafFrame = placedEntityWorld(root, (placement ? *placement : worldTransforms_[slot]).metres());
            occ.world                = Mat4d::mulAffine(transformPrefix, leafFrame);
            occ.sourceToOccurrence   = fromSymmetry ? symWorld : Mat4d::identity();
            occ.meshIndex            = meshIndices_[slot];
            occ.materialId           = effectiveMaterialId(root);
            occ.localSphere          = localSpheres_[slot];
            occ.colorRgba8           = colorRgba8_[slot];
            occ.roughness8           = roughness8_[slot];
            occ.metallic8            = metallic8_[slot];
            occ.matType              = matTypes_[slot];
            const u8 srcSelHover     = fromSymmetry ? static_cast<u8>(flags_[slot] & (kEntitySelected | kEntityHovered)) : 0u;
            occ.flags                = static_cast<u8>((ownerFlagsOverride & (kEntityVisible | kEntitySelected | kEntityHovered | kEntityEnabled)) | srcSelHover | kEntityVisible);
            occ.isSymmetryOccurrence = fromSymmetry;
            out.push_back(occ);
            if (k == EntityKind::Boolean || k == EntityKind::Unite) continue; // Consumes operand children!
        } else if (k == EntityKind::Boolean && (flags_[slot] & kEntityEnabled) != 0) {
            if (const auto* br = booleanEvalReport(root); br && br->evaluated && br->empty) {
                continue; // Clean empty Boolean consumes its operand children without leaking them!
            }
        } else if (generator) {
            std::vector<EvaluatedOccurrence> nested;
            if (!path) {
                const bool okNested = relativeTo.isValid()
                    ? collectGeneratorLocalOccurrencesFor(root, nested, true)
                    : collectGeneratorOccurrencesFor(root, nested, true);
                if (!okNested) return;
            } else {
                for (auto* node = path; node; node = node->parent) {
                    if (node->id == root) { path->fail("Instance dependency cycle"); return; }
                }
                if (relativeTo.isValid()) {
                    expandGeneratorLocal(root, nested, {root, path, path->ok, path->error, path->recoverable}, true);
                } else {
                    expandGenerator(root, nested, {root, path, path->ok, path->error, path->recoverable}, true);
                }
                if (!path->ok) return;
            }
            const Mat4d nestedPrefix = placement
                ? Mat4d::mulAffine(transformPrefix, placement->metres())
                : transformPrefix;
            for (auto& no : nested) {
                no.world = Mat4d::mulAffine(nestedPrefix, no.world);
                if (fromSymmetry) {
                    if (k == EntityKind::Symmetry && no.isSymmetryOccurrence) {
                        // Nested Symmetry: compose reflection maps and preserve authored leaf source!
                        no.sourceToOccurrence = Mat4d::mulAffine(symWorld, no.sourceToOccurrence);
                    } else {
                        // Instance or Cloner inside Symmetry: stop at Instance/Cloner owner!
                        no.isSymmetryOccurrence = true;
                        no.symmetrySourceId     = root;
                        no.sourceToOccurrence   = symWorld;
                    }
                } else {
                    no.isSymmetryOccurrence = false;
                    no.symmetrySourceId     = EntityId::invalid();
                    no.sourceToOccurrence   = Mat4d::identity();
                }
                if (ownerOverride.isValid()) {
                    no.ownerId = ownerOverride;
                    const u8 symSel = no.isSymmetryOccurrence ? static_cast<u8>(no.flags & (kEntitySelected | kEntityHovered)) : 0u;
                    no.flags   = static_cast<u8>((ownerFlagsOverride & (kEntitySelected | kEntityHovered)) | symSel | kEntityVisible | kEntityEnabled);
                }
                out.push_back(no);
            }
            continue; // Nested generator already consumed its own children
        }

        const auto children = childSlotsOf(slot);
        for (size_t j = children.size(); j > 0; --j) pending.push_back(entityIds_[children[j - 1]]);
    } while (!pending.empty());
}

bool SceneStore::collectGeneratorLocalOccurrencesFor(EntityId genId,
                                                     std::vector<EvaluatedOccurrence>& out,
                                                     bool ignoreRootVisibility,
                                                     std::string* outError,
                                                     bool* outRecoverable) const {
    const auto before = out.size();
    bool ok = true;
    bool recoverable = false;
    std::string err;
#ifdef __cpp_exceptions
    try {
#endif
        expandGeneratorLocal(genId, out, {genId, nullptr, ok, &err, &recoverable}, ignoreRootVisibility);
#ifdef __cpp_exceptions
    } catch (const std::bad_alloc&) {
        ok = false;
        recoverable = true;
        if (err.empty()) err = "Could not allocate Cloner occurrence storage";
    }
#endif
    if (!ok) {
        out.resize(before);
        if (err.empty()) err = "Generator evaluation failed";
        lastGeneratorErrors_[genId.raw] = err;
        if (outError) *outError = err;
        if (outRecoverable) *outRecoverable = recoverable;
    } else {
        lastGeneratorErrors_.erase(genId.raw);
        if (outError) outError->clear();
        if (outRecoverable) *outRecoverable = false;
    }
    return ok;
}

bool SceneStore::measureObjectBounds(std::span<const EntityId> roots, std::span<const CanonicalMesh> meshes,
                                     const Mat4d& worldToBasis, const Mat4d* symmetry,
                                     Vec3d& outMin, Vec3d& outMax, f64* restMax, f64* worldSpan) const {
    using editor::PointBounds;
    PointBounds result, world;
    const Mat4d identity{};
    const bool inWorld = std::ranges::equal(worldToBasis.m, identity.m);
    f64 rest = 0.;
    auto extendRest = [&](const auto& v) {
        rest = std::max({rest, std::abs(f64(v.x)), std::abs(f64(v.y)), std::abs(f64(v.z))});
    };
    auto measureMesh = [&](u32 mi, const Mat4d& pose, bool placed) {
        const CanonicalMesh* cm = mi < meshes.size() ? &meshes[mi] : nullptr;
        HostMeshMeta meta;
        if (cm ? cm->positions.empty() : (!meshes.empty() || !resolveMeshMeta(mi, meta) ||
                                          meta.localBounds.min.x > meta.localBounds.max.x)) return false;
        const Aabb3f& box = cm ? cm->bounds : meta.localBounds;
        if (restMax) { extendRest(box.min); extendRest(box.max); }
        const auto points = cm ? std::span<const Vec3f>(cm->positions) : std::span<const Vec3f>{};
        const auto place = [&](const Mat4d& f) {
            if (placed) return f;
            return cm ? cm->placedFrame(f) : meshPlacedFrame(mi, f);
        };
        const auto w = symmetry ? Mat4d::mulAffine(*symmetry, pose) : pose;
        result.addGeometry(place(inWorld ? w : Mat4d::mulAffine(worldToBasis, w)), box, points);
        if (worldSpan && !inWorld) world.addGeometry(place(w), box, points);
        return true;
    };

    // Walk each selected tree once. An evaluated Cloner or Symmetry already
    // includes its input branches. Instance children remain independent.
    std::vector<EvaluatedOccurrence> occurrences;
    const std::function<bool(EntityId, u32)> visit = [&](EntityId id, u32 slot) {
        const auto kind = kinds_[slot];
        if (kind == EntityKind::Cloner || kind == EntityKind::Instance || kind == EntityKind::Symmetry) {
            occurrences.clear();
            collectGeneratorOccurrencesFor(id, occurrences);
            bool any = false;
            for (const auto& occ : occurrences) any |= measureMesh(occ.meshIndex, occ.world, true);
            if (any) return kind == EntityKind::Instance;
        }
        const Mat4d w = worldTransforms_[slot].metres();
        if (meshIndices_[slot] != kInvalidU32 && measureMesh(meshIndices_[slot], w, false)) return true;
        if (const auto* sd = splineData(id); sd && !sd->cage.vertices.empty()) {
            const auto frame = symmetry ? Mat4d::mulAffine(*symmetry, w) : w;
            const auto local = inWorld ? frame : Mat4d::mulAffine(worldToBasis, frame);
            for (const auto& v : sd->cage.vertices) {
                if (restMax) extendRest(v.pos);
                result.add(local.transformPoint(v.pos));
                if (worldSpan && !inWorld) world.add(frame.transformPoint(v.pos));
            }
        }
        return true;
    };
    for (EntityId root : roots) visitSubtree(root, visit);
    if (result.empty()) return false;
    outMin = result.min;
    outMax = result.max;
    if (restMax) *restMax = rest;
    if (worldSpan) {
        const Vec3d span = inWorld ? result.max - result.min : world.max - world.min;
        *worldSpan = std::max({0., span.x, span.y, span.z});
    }
    return true;
}

bool SceneStore::collectGeneratorOccurrencesFor(EntityId genId,
                                                std::vector<EvaluatedOccurrence>& out,
                                                bool ignoreRootVisibility,
                                                std::string* outError,
                                                bool* outRecoverable) const {
    const auto before = out.size();
    if (!collectGeneratorLocalOccurrencesFor(genId, out, ignoreRootVisibility, outError, outRecoverable)) return false;
    if (isAlive(genId) && out.size() > before) {
        const Mat4d genWorld = worldTransforms_[handles_.toDense(genId)].metres();
        for (size_t i = before; i < out.size(); ++i) {
            out[i].world = Mat4d::mulAffine(genWorld, out[i].world);
        }
    }
    return true;
}

void SceneStore::expandGenerator(EntityId genId, std::vector<EvaluatedOccurrence>& outOccurrences,
                                 const GeneratorPath& path, bool ignoreRootVisibility) const {
    const size_t before = outOccurrences.size();
    expandGeneratorLocal(genId, outOccurrences, path, ignoreRootVisibility);
    if (!path.ok || !isAlive(genId) || outOccurrences.size() <= before) return;
    const Mat4d genWorld = worldTransforms_[handles_.toDense(genId)].metres();
    for (size_t i = before; i < outOccurrences.size(); ++i) {
        outOccurrences[i].world = Mat4d::mulAffine(genWorld, outOccurrences[i].world);
    }
}

void SceneStore::expandGeneratorLocal(EntityId genId, std::vector<EvaluatedOccurrence>& outOccurrences,
                                      const GeneratorPath& path, bool ignoreRootVisibility) const {
    if (!isAlive(genId)) return;
    const u32 gSlot = handles_.toDense(genId);
    if ((!ignoreRootVisibility && (flags_[gSlot] & kEntityVisible) == 0) || (flags_[gSlot] & kEntityEnabled) == 0) return;

    const EntityKind k = kinds_[gSlot];
    const Mat4d genWorld = worldTransforms_[gSlot].metres();
    const u8 ownerFlags  = flags_[gSlot];

    // Frame contract (index.html refreshMaterialOwners):
    // Replica owner material precedence: own -> source -> inherited ancestor.
    // An own material tag on Instance/Symmetry/Cloner unconditionally replaces
    // both the source's base material and per-triangle material face masks.
    auto applyGeneratorMaterialPrecedence = [&](size_t beginIdx, size_t endIdx, std::vector<EvaluatedOccurrence>& list) {
        const u32 ownMat = materialIds_[gSlot];
        if (ownMat != kInvalidU32 && ownMat < materials_.size()) {
            for (size_t oi = beginIdx; oi < endIdx; ++oi) {
                list[oi].materialId = ownMat;
                list[oi].overrideMeshMaterialMasks = true;
            }
            return;
        }
        const u32 pSlot = parentSlots_[gSlot];
        const u32 parentMat = (pSlot != kInvalidU32) ? effectiveMaterialId(entityIds_[pSlot]) : kInvalidU32;
        if (parentMat != kInvalidU32 && parentMat < materials_.size()) {
            for (size_t oi = beginIdx; oi < endIdx; ++oi) {
                if (list[oi].materialId != kInvalidU32) continue;
                const auto* srcTags = materialTags(list[oi].sourceId);
                const bool srcHasMasked = srcTags && !srcTags->empty();
                if (!srcHasMasked) list[oi].materialId = parentMat;
            }
        }
    };

    if (k == EntityKind::Instance) {
        const auto* ip = instanceParams(genId);
        if (!ip) return;
        // External File Instance: resolved geometry lives directly on `meshIndices_[gSlot]` keeping sourceGuid clean!
        if (!ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
            if (meshIndices_[gSlot] != kInvalidU32) {
                EvaluatedOccurrence occ{};
                occ.ownerId     = genId;
                occ.sourceId    = genId;
                occ.world       = Mat4d::identity();
                occ.meshIndex   = meshIndices_[gSlot];
                occ.materialId  = effectiveMaterialId(genId);
                occ.localSphere = localSpheres_[gSlot];
                occ.colorRgba8  = colorRgba8_[gSlot];
                occ.roughness8  = roughness8_[gSlot];
                occ.metallic8   = metallic8_[gSlot];
                occ.matType     = matTypes_[gSlot];
                occ.flags       = ownerFlags;
                outOccurrences.push_back(occ);
            }
            return;
        }
        if (!ip->sourceGuid.isValid()) return;
        const EntityId src = findByGuid(ip->sourceGuid);
        if (!src.isValid() || src == genId || isAncestorOf(src, genId)) {
            path.fail("Instance requires an independent source");
            return;
        }
        const u32 sSlot = handles_.toDense(src);
        Mat4d invSrcPivot = Mat4d::identity();
        if (!Mat4d::tryInverseAffine(localPivots_[sSlot].metres(), invSrcPivot)) {
            path.fail("Instance source pivot is singular");
            return;
        }
        const size_t beforeCount = outOccurrences.size();
        // Frame contract (AGENTS.md): Referenced root visibility is independent of Instance visibility;
        // hidden descendant groups still prune their subtree.
        collectSubtreeMeshes(src, invSrcPivot, genId, ownerFlags, outOccurrences, &path, false, true, true, src);
        applyGeneratorMaterialPrecedence(beforeCount, outOccurrences.size(), outOccurrences);
        return;
    }

    if (k == EntityKind::Symmetry) {
        const auto* sp = symmetryParams(genId);
        editor::replica::SymmetrySpec spec{};
        spec.axisMask = static_cast<u8>((sp ? (sp->axisX ? 1u : 0u) : 1u) |
                                        (sp && sp->axisY ? 2u : 0u) |
                                        (sp && sp->axisZ ? 4u : 0u));
        spec.primaryAxis  = sp ? sp->axis : 0u;
        spec.keepOriginal = (!sp || sp->keepOriginal) ? 1u : 0u;
        spec.offsetMm     = sp ? sp->offset * 1000.0 : 0.0;

        Mat4d symLocals[8];
        const u32 symCount = editor::replica::buildSymmetryMirrors(spec, symLocals);
        for (u32 si = 0u; si < symCount; ++si) {
            symLocals[si].m[12] *= 0.001;
            symLocals[si].m[13] *= 0.001;
            symLocals[si].m[14] *= 0.001;
        }

        Mat4d invGenW = Mat4d::identity();
        if (!Mat4d::tryInverseAffine(genWorld, invGenW)) {
            path.fail("Symmetry transform is singular");
            return;
        }
        Mat4d mirrorWorlds[8];
        for (u32 si = 0u; si < symCount; ++si) {
            mirrorWorlds[si] = (spec.keepOriginal && si == 0u)
                ? Mat4d::identity()
                : Mat4d::mulAffine(genWorld, Mat4d::mulAffine(symLocals[si], invGenW));
        }

        // Collect child leaves once in symmetry-local space, then emit source-outer, mirror-inner
        // matching PWA syncReplicas ([A_0..A_k, B_0..B_k]) for contiguous GPU batching & diagnostics parity.
        const size_t beforeSym = outOccurrences.size();
        const auto kids = childSlotsOf(gSlot);
        std::vector<EvaluatedOccurrence> symLeaves;
        for (u32 child : kids) {
            collectSubtreeMeshes(entityIds_[child], Mat4d::identity(), genId, ownerFlags, symLeaves, &path,
                                 true, true, true, genId, nullptr);
            if (!path.ok) return;
        }
        outOccurrences.reserve(outOccurrences.size() + symLeaves.size() * symCount);
        for (const auto& leaf : symLeaves) {
            for (u32 si = 0u; si < symCount; ++si) {
                EvaluatedOccurrence occ = leaf;
                occ.world = Mat4d::mulAffine(symLocals[si], leaf.world);
                occ.sourceToOccurrence = Mat4d::mulAffine(mirrorWorlds[si], leaf.sourceToOccurrence);
                outOccurrences.push_back(occ);
            }
        }
        applyGeneratorMaterialPrecedence(beforeSym, outOccurrences.size(), outOccurrences);
        return;
    }

    if (k == EntityKind::Cloner) {
        const auto* cp = clonerParams(genId);
        if (!cp) return;
        const auto kids = childSlotsOf(gSlot);
        std::vector<Mat4d> cloneLocals;
        u32 cloneCount = 0;
        bool surfaceLocals = false;
        bool splinePathMode = false;
        ClonerPathPlan pathPlan;
        Mat4d surfInvClonerWorld{};
        struct SurfaceFrame {
            Mat4d world, inverse;
            std::shared_ptr<const std::vector<f64>> areas;
        };
        std::vector<SurfaceFrame> surfaceFrames;
        std::vector<SurfaceSampleSource> samples;

        if (cp->mode == ClonerMode::Grid || cp->mode == ClonerMode::Linear || cp->mode == ClonerMode::Radial) {
            editor::replica::ClonerSpec cSpec{};
            cSpec.mode          = cp->mode;
            cSpec.countX        = cp->countX;
            cSpec.countY        = cp->countY;
            cSpec.countZ        = cp->countZ;
            cSpec.count         = cp->effectiveRadialOrObjectCount();
            cSpec.spacingMm[0]  = cp->spacing.x * 1000.0;
            cSpec.spacingMm[1]  = cp->spacing.y * 1000.0;
            cSpec.spacingMm[2]  = cp->spacing.z * 1000.0;
            cSpec.radiusMm      = cp->radius * 1000.0;
            cSpec.startAngleDeg = cp->startAngleDeg;
            cSpec.endAngleDeg   = cp->endAngleDeg;
            u32 capErr = 0u;
            const auto capSt = editor::replica::checkClonerCapacity(cSpec, cloneCount, capErr);
            if (capSt != editor::replica::EvalStatus::Ok) {
                path.fail(editor::replica::evalErrorMessage(capSt, capErr), capSt == editor::replica::EvalStatus::CapacityOverflow);
                return;
            }
        } else if (cp->mode == ClonerMode::Surface) {
            // Never fall through to Radial when targetGuid is empty or invalid.
            const EntityId targetId = cp->targetGuid.isValid() ? findByGuid(cp->targetGuid) : EntityId::invalid();
            if (!targetId.isValid() || targetId == genId || isAncestorOf(genId, targetId)) {
                path.fail("Object Cloner requires an independent source");
                return;
            }
            for (auto* node = &path; node; node = node->parent) {
                if (node->id == targetId && node != &path) {
                    path.fail("Instance dependency cycle");
                    return;
                }
            }
            surfaceLocals = true;
            Mat4d invGenW = Mat4d::identity();
            if (!Mat4d::tryInverseAffine(genWorld, invGenW)) {
                path.fail("Cloner transform is singular");
                return;
            }
            const u32 tSlot = handles_.toDense(targetId);
            const EntityKind tKind = kinds_[tSlot];
            const auto targetFrame = objectRelativeFrame(targetId, genId);
            if (!targetFrame) {
                path.fail("Invalid Object Cloner target frame");
                return;
            }
            const auto surfMeshes = activeSurfaceClonerMeshes();

            if (tKind == EntityKind::Spline || tKind == EntityKind::ParamSpline) {
                const SplineNodeData* tsd = splineData(targetId);
                if (!tsd || tsd->cage.vertices.empty()) {
                    path.fail("Object Cloner requires a spline or surface");
                    return;
                }
                std::vector<spline_edit::SampledPolyline> pls;
                if (!spline_sampling::sampleSplineCagePaths(tsd->cage, 1000.0, pls)) {
                    path.fail("Object Cloner failed to sample spline path");
                    return;
                }
                const Mat4d toGen = targetFrame->millimetres();
                const char* err = nullptr;
                if (!pathPlan.reset(cp->splineStep * 1000.0, cp->splineOffset * 1000.0, cp->splineAlignTangent, 0.001, &err)) {
                    path.fail(err ? err : "Cloner spline Step must be finite and positive and Offset finite", true);
                    return;
                }
                std::vector<f64> flat;
                for (const auto& pl : pls) {
                    if (pl.points.size() < 2u) continue;
                    flat.resize(pl.points.size() * 3u);
                    for (size_t pi = 0; pi < pl.points.size(); ++pi) {
                        flat[pi * 3u + 0u] = pl.points[pi].x;
                        flat[pi * 3u + 1u] = pl.points[pi].y;
                        flat[pi * 3u + 2u] = pl.points[pi].z;
                    }
                    if (!pathPlan.addPolyline(flat.data(), static_cast<u32>(pl.points.size()), toGen, pl.closed, &err)) {
                        path.fail(err ? err : "Cloner spline placement path is invalid", true);
                        return;
                    }
                }
                if (pathPlan.totalPlacements() > UINT32_MAX) {
                    path.fail("Cloner placements exceed the 32-bit placement range", true);
                    return;
                }
                splinePathMode = true;
                surfaceLocals = false;
                cloneCount = static_cast<u32>(pathPlan.totalPlacements());
            } else if (!surfMeshes.empty()) {
                struct TargetMeshRef { u32 meshIdx; Mat4d world; Mat4d toGen; };
                std::vector<TargetMeshRef> targetRefs;
                const Mat4d targetToGen = targetFrame->metres();
                if (meshIndices_[tSlot] < surfMeshes.size() && surfMeshes[meshIndices_[tSlot]].indices.size() >= 3) {
                    targetRefs.push_back({meshIndices_[tSlot], worldTransforms_[tSlot].metres(), targetToGen});
                } else {
                    std::vector<EvaluatedOccurrence> tgtOccs;
                    collectSubtreeMeshes(targetId, Mat4d::identity(), targetId, flags_[tSlot], tgtOccs, &path, false, true, true, targetId);
                    if (!path.ok) return;
                    const Mat4d targetWorld = worldTransforms_[tSlot].metres();
                    for (const auto& o : tgtOccs) {
                        if (o.meshIndex < surfMeshes.size() && surfMeshes[o.meshIndex].indices.size() >= 3) {
                            targetRefs.push_back({
                                o.meshIndex,
                                Mat4d::mulAffine(targetWorld, o.world),
                                Mat4d::mulAffine(targetToGen, o.world)
                            });
                        }
                    }
                }
                if (targetRefs.empty()) {
                    path.fail("Object Cloner requires a spline or surface");
                    return;
                }
                if (kids.empty()) return;
                const u32 maxClones = std::max(cp->effectiveRadialOrObjectCount(), 1u);
                ExpansionBudget surface{ExpansionBudget::remainingBytes()};
                if (cp->surfaceDistribution == 1u || cp->surfaceDistribution == 2u) {
                    // Only coincident occurrences represent the same vertex or edge midpoint.
                    std::unordered_set<SurfaceKey, SurfaceKeyHash> seen;
                    for (const auto& tr : targetRefs) {
                        const auto& mesh = surfMeshes[tr.meshIdx];
                        Mat4d inverse;
                        if (!Mat4d::tryInverseAffine(tr.world, inverse)) continue;
                        const auto place = [&](Vec3d v, Vec3d n) {
                            const auto p = tr.toGen.transformPoint(v);
                            const SurfaceKey key{p.x, p.y, p.z};
                            if (seen.contains(key)) return true;
                            if (!surface.take(occurrenceBytes + sizeof(key) + 4 * sizeof(void*)) ||
                                !surface.grow(cloneLocals, cloneLocals.size() + 1)) return false;
                            seen.insert(key);
                            const f64 mag = length(n);
                            const Vec3d normal = mag > 0.0 ? n * (1.0 / mag) : Vec3d{0.0, 1.0, 0.0};
                            cloneLocals.push_back(surfaceSampleToClonerFrame(tr.world, inverse, invGenW, v, normal));
                            return true;
                        };
                        const auto vertex = [&](size_t vi) {
                            const auto& v = mesh.positions[vi];
                            return Vec3d{v.x, v.y, v.z};
                        };
                        if (cp->surfaceDistribution == 1u) {
                            for (size_t vi = 0; vi < mesh.positions.size() && cloneLocals.size() < maxClones; ++vi) {
                                Vec3d normal{0.0, 1.0, 0.0};
                                if (vi < mesh.normals.size()) {
                                    const auto& n = mesh.normals[vi];
                                    normal = {n.x, n.y, n.z};
                                }
                                if (!place(vertex(vi), normal)) {
                                    path.fail(placementError, true);
                                    return;
                                }
                            }
                        } else {
                            for (size_t t = 0; t + 2 < mesh.indices.size() && cloneLocals.size() < maxClones; t += 3) {
                                const auto* idx = mesh.indices.data() + t;
                                if (std::max({idx[0], idx[1], idx[2]}) >= mesh.positions.size()) {
                                    path.fail("Surface sampler index out of bounds");
                                    return;
                                }
                                const Vec3d pts[] = {vertex(idx[0]), vertex(idx[1]), vertex(idx[2])};
                                const auto normal = cross(pts[1] - pts[0], pts[2] - pts[0]);
                                for (int e = 0; e < 3 && cloneLocals.size() < maxClones; ++e) {
                                    if (!place((pts[e] + pts[(e + 1) % 3]) * 0.5, normal)) {
                                        path.fail(placementError, true);
                                        return;
                                    }
                                }
                            }
                        }
                        if (cloneLocals.size() == maxClones) break;
                    }
                    if (cloneLocals.empty()) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                } else {
                    const bool poisson = cp->surfaceDistribution == 3u;
                    const bool autoRadius = poisson && cp->poissonRadius == 0.0;
                    if (poisson && (!std::isfinite(cp->poissonRadius) || cp->poissonRadius < 0.0)) {
                        path.fail("Poisson radius must be finite and non-negative");
                        return;
                    }
                    if (autoRadius && maxClones > surface.remaining / sampledPlacementBytes) {
                        path.fail(placementError, true);
                        return;
                    }
                    std::vector<Mat4d> poissonFrames;
                    if (poisson && !surface.reserve(poissonFrames, targetRefs.size())) {
                        path.fail(placementError, true);
                        return;
                    }
                    // Geometry edits can change the same mesh in place without a structural revision.
                    const auto hashMeshGeom = [](const CanonicalMesh& m) noexcept -> u64 {
                        u64 h = 14695981039346656037ULL ^ (static_cast<u64>(m.positions.size()) * 0x9e3779b97f4a7c15ULL);
                        h ^= static_cast<u64>(m.indices.size()) * 0xbf58476d1ce4e5b9ULL;
                        for (const auto& p : m.positions) {
                            h = (h ^ std::bit_cast<u32>(p.x)) * 1099511628211ULL;
                            h = (h ^ std::bit_cast<u32>(p.y)) * 1099511628211ULL;
                            h = (h ^ std::bit_cast<u32>(p.z)) * 1099511628211ULL;
                        }
                        for (u32 idx : m.indices) {
                            h ^= idx;
                            h *= 1099511628211ULL;
                        }
                        return h;
                    };
                    // Pre-scale all target linear 3x3s by a single global maxAbs so area ratios remain finite at 1e±160.
                    f64 globalLinMax = 0.0;
                    if (autoRadius || targetRefs.size() > 1u) for (const auto& tr : targetRefs) {
                        for (int c = 0; c < 3; ++c) {
                            for (int r = 0; r < 3; ++r) {
                                const f64 v = std::abs(tr.world.m[c * 4 + r]);
                                if (std::isfinite(v) && v > globalLinMax) globalLinMax = v;
                            }
                        }
                    }
                    const f64 invGlobalLin = (globalLinMax > 0.0) ? (1.0 / globalLinMax) : 1.0;
                    auto scaledCofMax = [&](const Mat4d& world) -> f64 {
                        const Vec3d a0{world.m[0] * invGlobalLin, world.m[1] * invGlobalLin, world.m[2] * invGlobalLin};
                        const Vec3d a1{world.m[4] * invGlobalLin, world.m[5] * invGlobalLin, world.m[6] * invGlobalLin};
                        const Vec3d a2{world.m[8] * invGlobalLin, world.m[9] * invGlobalLin, world.m[10] * invGlobalLin};
                        return std::max({length(cross(a1, a2)), length(cross(a2, a0)), length(cross(a0, a1))});
                    };
                    if (!surface.reserve(surfaceFrames, targetRefs.size()) || !surface.reserve(samples, targetRefs.size())) {
                        path.fail(placementError, true);
                        return;
                    }
                    f64 total = 0.0;
                    std::unordered_map<u32, u64> fingerprints;
                    for (const auto& tr : targetRefs) {
                        const auto& tm = surfMeshes[tr.meshIdx];
                        const auto vCount = static_cast<u32>(tm.positions.size());
                        const auto tCount = static_cast<u32>(tm.indices.size() / 3);
                        const auto cof = editor::replica::computeSurfaceCofactorMeasure(tr.world);
                        Mat4d inverse;
                        if (!vCount || !tCount || !cof.valid || !Mat4d::tryInverseAffine(tr.world, inverse)) continue;
                        const f64 scale = !autoRadius && targetRefs.size() == 1u ? 1.0 : scaledCofMax(tr.world);
                        if (!(scale > 0.0)) continue;

                        auto [hash, fresh] = fingerprints.try_emplace(tr.meshIdx);
                        if (fresh) hash->second = hashMeshGeom(tm);
                        auto& entry = surfaceCdfCache_[tr.meshIdx];
                        if (!entry.areas || entry.geometry != hash->second || entry.areas->size() != tCount ||
                            !std::equal(entry.invariants, entry.invariants + 6, cof.invariants6,
                                        [](f64 a, f64 b) { return std::abs(a - b) <= 1e-12; })) {
                            entry.areas.reset();
                            auto areas = std::make_shared<std::vector<f64>>();
                            if (!surface.reserve(*areas, tCount)) {
                                path.fail(placementError, true);
                                return;
                            }
                            areas->resize(tCount);
                            f64 area;
                            if (!computeSurfaceSampleAreas(&tm.positions[0].x, vCount, tm.indices.data(), tCount,
                                                           cof.cols9, area, areas->data())) continue;
                            entry.geometry = hash->second;
                            std::copy_n(cof.invariants6, 6, entry.invariants);
                            entry.areas = std::move(areas);
                        }
                        entry.used = true;
                        const f64 weight = entry.areas->back() * scale;
                        if (!(weight > 0.0) || !std::isfinite(weight)) continue;
                        total += weight;
                        if (poisson) poissonFrames.push_back(tr.toGen);
                        surfaceFrames.push_back({tr.world, inverse, entry.areas});
                        samples.push_back({&tm.positions[0].x, vCount, tm.indices.data(), tCount,
                                           entry.areas->data(), total, scale});
                    }
                    if (samples.empty() || !std::isfinite(total)) {
                        path.fail("Object Cloner needs a nondegenerate surface");
                        return;
                    }
                    if (poisson) {
                        const f64 radius = autoRadius ? globalLinMax * std::sqrt(total / (4.0 * maxClones)) : cp->poissonRadius;
                        const auto place = [&](u32 source, Vec3d v, Vec3d normal) {
                            if (!surface.grow(cloneLocals, cloneLocals.size() + 1)) return false;
                            const auto& tr = surfaceFrames[source];
                            cloneLocals.push_back(surfaceSampleToClonerFrame(tr.world, tr.inverse, invGenW, v, normal));
                            return true;
                        };
                        if (!sampleSurfacePoisson(samples, poissonFrames, radius, maxClones, cp->seed, surface, place)) {
                            path.fail(placementError, true);
                            return;
                        }
                        samples.clear();
                    } else {
                        surfaceLocals = false;
                        cloneCount = maxClones;
                        surfInvClonerWorld = invGenW;
                    }
                }
            } else {
                path.fail("Object Cloner requires a spline or surface");
                return;
            }
        }
        if (surfaceLocals) cloneCount = static_cast<u32>(cloneLocals.size());
        if (kids.empty() || !cloneCount || !path.ok) return;

        // Resolve every enabled family once so all child errors/cycles are caught and stride matches PWA.
        // The PWA batches all placements of a leaf before advancing to the next.
        struct Family { size_t begin, end; };
        std::vector<Family> families;
        std::vector<EvaluatedOccurrence> leaves;
        for (const u32 slot : kids) {
            if (!(flags_[slot] & kEntityEnabled)) continue;
            const size_t begin = leaves.size();
            const Mat4d cancel = clonerFamilyPivotCanceledFrame(worldTransforms_[slot].metres(), localPivots_[slot].metres());
            collectSubtreeMeshes(entityIds_[slot], cancel, genId, ownerFlags,
                                 leaves, &path, false, true, true, entityIds_[slot]);
            if (!path.ok) return;
            if (leaves.size() != begin) families.push_back({begin, leaves.size()});
        }
        if (families.empty()) return;
        applyGeneratorMaterialPrecedence(0u, leaves.size(), leaves);
        const auto stride = static_cast<u32>(families.size());
        const u32 activeFamilies = std::min<u32>(stride, cloneCount);
        editor::replica::ReplicaLayout layout{outOccurrences.size()};
        const auto allMeshes = activeSurfaceClonerMeshes();
        for (u32 i = 0; i < activeFamilies; ++i) {
            const auto& family = families[i];
            editor::replica::ReplicaLayout input{family.end - family.begin};
            for (size_t j = family.begin; j < family.end; ++j) {
                const u32 mi = leaves[j].meshIndex;
                if (mi < allMeshes.size()) input.faces += allMeshes[mi].indices.size() / 3u;
                else if (allMeshes.empty() && !hostMeshMeta_.empty()) {
                    HostMeshMeta meta{};
                    if (resolveMeshMeta(mi, meta)) input.faces += meta.triCount;
                }
            }
            u32 error;
            if (!editor::replica::planReplicaFamily(layout, input, cloneCount, i, stride, error)) {
                path.fail(editor::replica::evalErrorMessage(editor::replica::EvalStatus::CapacityOverflow, error), true);
                return;
            }
        }
        const u64 total = layout.meshes;
        if (total > outOccurrences.capacity()) {
            if (total > outOccurrences.max_size() || !fitsPlacements(total)) {
                path.fail(placementError, true);
                return;
            }
            outOccurrences.reserve(static_cast<size_t>(total));
        }
        for (u32 first = 0; first < activeFamilies; ++first) {
            const auto& family = families[first];
            for (size_t j = family.begin; j < family.end; ++j) {
                auto occ = leaves[j];
                ClonerPlacements placements(*cp, cloneCount, first, stride);
                const auto emit = [&](const Mat4d* sample) {
                    if (!placements.next(leaves[j].world, occ.world, sample)) {
                        path.fail("Cloner occurrence transform is not finite", true);
                        return false;
                    }
                    outOccurrences.push_back(occ);
                    return true;
                };
                if (!samples.empty()) {
                    constexpr u32 batch = 256;
                    f64 points[batch * 6];
                    u32 targets[batch];
                    u32 seed = cp->seed;
                    for (u64 i = first; i < cloneCount;) {
                        const u32 n = static_cast<u32>(std::min<u64>(batch, 1u + (cloneCount - 1u - i) / stride));
                        if (!sampleSurfacePointsLcgRange(samples, i == first ? first : 0u, stride, n, seed, points, targets)) {
                            path.fail("Object Cloner needs a nondegenerate surface");
                            return;
                        }
                        for (u32 sampleIndex = 0; sampleIndex < n; ++sampleIndex) {
                            const auto& target = surfaceFrames[targets[sampleIndex]];
                            const f64* p = points + sampleIndex * 6;
                            const Mat4d sample = surfaceSampleToClonerFrame(target.world, target.inverse, surfInvClonerWorld,
                                                                            {p[0], p[1], p[2]}, {p[3], p[4], p[5]});
                            if (!emit(&sample)) return;
                        }
                        i += u64(n) * stride;
                    }
                } else if (splinePathMode) {
                    for (u64 i = first; i < cloneCount; i += stride) {
                        const Mat4d sampleFrame = pathPlan.sampleFrame(i);
                        if (!emit(&sampleFrame)) return;
                    }
                } else {
                    for (u64 i = first; i < cloneCount; i += stride) {
                        if (!emit(surfaceLocals ? &cloneLocals[i] : nullptr)) return;
                    }
                }
            }
        }
    }
}

bool SceneStore::validateGeneratorDiagnostic(EntityId genId, std::string* outError) const {
    if (!isAlive(genId)) return true;
    const u32 gSlot = handles_.toDense(genId);
    if ((flags_[gSlot] & (kEntityVisible | kEntityEnabled)) != (kEntityVisible | kEntityEnabled)) {
        lastGeneratorErrors_.erase(genId.raw);
        if (outError) outError->clear();
        return true;
    }
    if (kinds_[gSlot] != EntityKind::Cloner) {
        if (const auto* e = generatorError(genId)) {
            if (outError) *outError = *e;
            return false;
        }
        return true;
    }
    const auto* cp = clonerParams(genId);
    if (!cp) return true;
    auto fail = [&](const std::string& msg) {
        lastGeneratorErrors_[genId.raw] = msg;
        if (outError) *outError = msg;
        return false;
    };
    if (cp->mode == ClonerMode::Grid) {
        const u64 xy = u64(std::max(cp->countX, 1u)) * std::max(cp->countY, 1u);
        const u32 z = std::max(cp->countZ, 1u);
        if (xy > UINT32_MAX / z || !fitsPlacements(xy * z)) {
            return fail(placementError);
        }
    } else if (cp->mode == ClonerMode::Linear) {
        if (!fitsPlacements(std::max(cp->countX, 1u))) {
            return fail(placementError);
        }
    } else if (cp->mode == ClonerMode::Radial) {
        if (!fitsPlacements(std::max(cp->effectiveRadialOrObjectCount(), 1u))) {
            return fail(placementError);
        }
    } else if (cp->mode == ClonerMode::Surface) {
        const EntityId targetId = cp->targetGuid.isValid() ? findByGuid(cp->targetGuid) : EntityId::invalid();
        if (!targetId.isValid() || targetId == genId || isAncestorOf(genId, targetId)) {
            return fail("Object Cloner requires an independent source");
        }
        const u32 tSlot = handles_.toDense(targetId);
        const EntityKind tKind = kinds_[tSlot];
        if (tKind == EntityKind::Spline || tKind == EntityKind::ParamSpline) {
            if (!(cp->splineStep > 0.0) || !std::isfinite(cp->splineStep) || !std::isfinite(cp->splineOffset)) {
                return fail("Cloner spline Step must be finite and positive and Offset finite");
            }
        } else {
            const auto surfMeshes = activeSurfaceClonerMeshes();
            bool hasMesh = (meshIndices_[tSlot] < surfMeshes.size() && surfMeshes[meshIndices_[tSlot]].indices.size() >= 3);
            if (!hasMesh && !surfMeshes.empty()) {
                bool ok = true;
                bool rec = false;
                std::string err;
                GeneratorPath gp{targetId, nullptr, ok, &err, &rec};
                std::vector<EvaluatedOccurrence> tgtOccs;
                collectSubtreeMeshes(targetId, Mat4d::identity(), targetId, flags_[tSlot], tgtOccs, &gp, false, true);
                if (!ok) return fail(err.empty() ? "Object Cloner requires an independent source" : err);
                for (const auto& o : tgtOccs) {
                    if (o.meshIndex < surfMeshes.size() && surfMeshes[o.meshIndex].indices.size() >= 3) { hasMesh = true; break; }
                }
            }
            if (!hasMesh) return fail("Object Cloner requires a spline or surface");
            if (cp->surfaceDistribution == 0u || (cp->surfaceDistribution == 3u && cp->poissonRadius == 0.0)) {
                const u32 maxClones = std::max(cp->effectiveRadialOrObjectCount(), 1u);
                if (!fitsPlacements(maxClones, cp->surfaceDistribution == 3u ? sampledPlacementBytes : occurrenceBytes)) {
                    return fail(placementError);
                }
            }
        }
    }
    if (const auto* prev = generatorError(genId)) {
        if (outError) *outError = *prev;
        return false;
    }
    return true;
}

std::vector<editor::VisibilityRow> SceneStore::displayRows() const {
    using V = editor::VisibilityRow;
    std::vector<V> rows(count());
    for (u32 i = 0; i < count(); ++i) {
        rows[i] = {parentSlots_[i], localVisibility(i)};
        if ((rows[i].flags & (V::Visible | V::Enabled)) != (V::Visible | V::Enabled)) continue;
        const auto k = kinds_[i];
        if (k == EntityKind::Symmetry || k == EntityKind::Cloner) rows[i].flags |= V::Generate;
        if (k != EntityKind::Boolean && k != EntityKind::Unite) continue;
        const bool emptyUnite = k == EntityKind::Unite && !entityError(entityIds_[i]) &&
            lastCsgEvalCache_.contains(entityIds_[i].raw) && lastCsgEvalCache_.at(entityIds_[i].raw).kind == 2u;
        const bool emptyBool = k == EntityKind::Boolean && !entityError(entityIds_[i]) &&
            booleanEvalReport(entityIds_[i]) != nullptr &&
            booleanEvalReport(entityIds_[i])->evaluated &&
            booleanEvalReport(entityIds_[i])->empty;
        if (meshIndices_[i] != kInvalidU32 || emptyUnite || emptyBool) rows[i].flags |= V::Consume;
    }
    if (!editor::solo::projectSoloVisibility(solo_, guids_, rows)) rows.clear();
    return rows;
}

bool SceneStore::collectEvaluatedOccurrences(std::vector<EvaluatedOccurrence>& outOccurrences,
                                             bool includeSuppressedSelectedSources) const {
    outOccurrences.clear();
    const u32 n = count();
    if (n == 0) return true;
    bool complete = true;

    using V = editor::VisibilityRow;
    auto visibility = displayRows();
    if (visibility.empty()) return false;

    for (auto& [_, entry] : surfaceCdfCache_) entry.used = false;
    std::vector<EvaluatedOccurrence> genOccs;
    for (u32 i = 0; i < n; ++i) {
        if (!V::shown(visibility[i].flags)) continue;
        const EntityKind k = kinds_[i];
        if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
            !(visibility[i].flags & (V::Consumed | V::Nested))) {
            genOccs.clear();
            std::string err;
            bool rec = false;
            if (!collectGeneratorOccurrencesFor(entityIds_[i], genOccs, false, &err, &rec)) {
                complete = false;
                continue;
            }
            if ((k == EntityKind::Symmetry || k == EntityKind::Cloner) && !genOccs.empty()) {
                for (EntityId c : childrenOf(entityIds_[i])) {
                    visitSubtree(c, [&](EntityId, u32 slot) { visibility[slot].flags |= V::Consumed; return true; });
                }
            }
            outOccurrences.insert(outOccurrences.end(), genOccs.begin(), genOccs.end());
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if (!V::shown(visibility[i].flags)) continue;
        const EntityKind k = kinds_[i];
        const bool isSolidGen =
            (k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || k == EntityKind::StockAsset || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if ((visibility[i].flags & V::Consumed) && !(includeSuppressedSelectedSources && (flags_[i] & kEntitySelected))) {
                continue;
            }
            EvaluatedOccurrence occ{};
            occ.ownerId     = entityIds_[i];
            occ.sourceId    = entityIds_[i];
            occ.world       = placedEntityWorld(entityIds_[i], worldTransforms_[i].metres());
            occ.meshIndex   = meshIndices_[i];
            occ.materialId  = effectiveMaterialId(entityIds_[i]);
            occ.localSphere = localSpheres_[i];
            occ.colorRgba8  = colorRgba8_[i];
            occ.roughness8  = roughness8_[i];
            occ.metallic8   = metallic8_[i];
            occ.matType     = matTypes_[i];
            occ.flags       = flags_[i];
            outOccurrences.push_back(occ);
        }
    }
    std::erase_if(surfaceCdfCache_, [](const auto& kv) { return !kv.second.used; });
    return complete;
}

u32 SceneStore::collectGpuLights(std::vector<GpuSceneLight>& outLights) const {
    outLights.clear();
    u32 occupied = 0;
    outLights.reserve(lightParams_.size());

    for (const auto& [rawId, lp] : lightParams_) {
        const EntityId id{rawId};
        if (!isAlive(id)) continue;
        ++occupied;
        const u32 slot = handles_.toDense(id);
        // Frame contract (OP-14.01): Sunlight illumination is gated ONLY on Green Enable
        // (and ancestor enable), NEVER on viewport visibility (hiding the 3D sun helper keeps light ON!).
        if (!isSlotEnabledEffective(slot)) continue;

        const Mat4d& w = worldTransforms_[slot].metres();
        GpuSceneLight gl{};
        if (lp.kind == LightKind::Directional) {
            // Frame contract: Infinite/Directional light emits along local +X, so direction TOWARD light (L) is -localX!
            Vec3d dir = normalize(w.transformVector({-1.0, 0.0, 0.0}));
            gl.posOrDirGpuOrigin = {static_cast<f32>(dir.x), static_cast<f32>(dir.y), static_cast<f32>(dir.z), 0.0f};
        } else {
            const Vec3d p = w.translationVec() - gpuOrigin_;
            gl.posOrDirGpuOrigin = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z), 1.0f};
        }
        const auto energy = [](f64 x) { return static_cast<f32>(std::clamp(x, 0.0, static_cast<f64>(std::numeric_limits<f32>::max()))); };
        gl.colorAndIntensity = {lp.color.x, lp.color.y, lp.color.z, energy(lp.intensity)};
        const auto profile = projectLight(lp.intensity, lp.radius);
        gl.params = {energy(lp.radius), lp.kind == LightKind::Directional ? energy(profile.sharpness) : 1.0f,
                     energy(profile.energy), energy(profile.flux)};
        outLights.push_back(gl);
    }
    return occupied;
}

// =============================================================================
// Floating Origin Rebasing & GPU Instance Packing (500k Zero-Overhead Fast Path!)
// =============================================================================

u32 SceneStore::packGpuMaterial(u8 flags, u32 material, u32 color, u8 rough, u8 metal, u8 type) const {
    // The generated Default is the same MaterialRecord used for web path
    // tracing. An imported first slot never supplies the unassigned color.
    if (material == kInvalidU32 && isDefaultMaterial(0) && isUnboundAppearance(color, rough, metal, type)) material = 0;
    if (material < materials_.size()) return u32(flags | kEntityUseMaterialId) | (material << 8);
    return u32(flags & ~kEntityUseMaterialId) | (u32(rough) << 8) | (u32(metal) << 16) | (u32(type) << 24);
}

void SceneStore::packGpuSlot(u32 slot, GpuInstanceData& dst) const {
    const Mat4d w = placedEntityWorld(entityIds_[slot], worldTransforms_[slot].metres());
    dst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(w, gpuOrigin_);

    const BoundingSphere4f ls = localSpheres_[slot];
    const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
    const f32 wr = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
    dst.sphereGpuOrigin = {
        static_cast<f32>(wc.x - gpuOrigin_.x),
        static_cast<f32>(wc.y - gpuOrigin_.y),
        static_cast<f32>(wc.z - gpuOrigin_.z),
        wr
    };

    dst.meshIndex  = meshIndices_[slot];
    dst.colorRgba8 = colorRgba8_[slot];

    u8 effFlags = isSlotVisibleEffective(slot)
                      ? flags_[slot]
                      : static_cast<u8>(flags_[slot] & ~kEntityVisible);
    effFlags = static_cast<u8>(effFlags & ~kEntityEnabled); // Bit 5 is GPU-only kGpuInstanceOverrideMeshMats.
    if (!curvatureTags_.empty()) {
        if (const CurvatureTag* ct = curvatureTag(entityIds_[slot])) {
            effFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    dst.flagsAndMaterial = packGpuMaterial(effFlags, effectiveMaterialId(entityIds_[slot]), dst.colorRgba8,
                                           roughness8_[slot], metallic8_[slot], matTypes_[slot]);
    dst.entityRaw = entityIds_[slot].raw;
}

void SceneStore::packOccurrence(const EvaluatedOccurrence& occ, GpuInstanceData& dst) const {
    const Mat4d& w = occ.world;
    dst.localToGpuOrigin = Float3x4::fromWorldCameraRelative(w, gpuOrigin_);

    const BoundingSphere4f ls = occ.localSphere;
    const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
    const f32 wr = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
    dst.sphereGpuOrigin = {
        static_cast<f32>(wc.x - gpuOrigin_.x),
        static_cast<f32>(wc.y - gpuOrigin_.y),
        static_cast<f32>(wc.z - gpuOrigin_.z),
        wr
    };

    dst.meshIndex  = occ.meshIndex;
    dst.colorRgba8 = occ.colorRgba8;

    u8 occFlags = static_cast<u8>(occ.flags & ~kEntityEnabled);
    if (occ.overrideMeshMaterialMasks) occFlags |= kGpuInstanceOverrideMeshMats;
    if (!curvatureTags_.empty()) {
        const CurvatureTag* ct = curvatureTag(occ.sourceId);
        if (!ct) ct = curvatureTag(occ.ownerId);
        if (ct) {
            occFlags |= (ct->mode == CurvatureMode::Gaussian) ? kEntityCurvatureGaussian : kEntityCurvatureBend;
        }
    }
    dst.flagsAndMaterial = packGpuMaterial(occFlags, occ.materialId, dst.colorRgba8,
                                           occ.roughness8, occ.metallic8, occ.matType);
    dst.entityRaw = occ.ownerId.raw;
}

bool SceneStore::syncGpuInstances(Vec3d cameraWorldPos,
                                  JobSystem& jobs,
                                  std::vector<GpuInstanceData>& outGpuInstances,
                                  std::vector<u32>& outDirtySlots) {
    outDirtySlots.clear();
    const u32 n = count();

    Vec3d rebaseDeltaMm{};
    if (floatingOrigin_.evaluateViewportRebase(cameraWorldPos * 1000.0, false, rebaseDeltaMm)) {
        gpuOrigin_ = floatingOrigin_.originMm * 0.001;
        fullGpuUploadPending_ = true;
    }

    // Fast path for plain 500k scenes with zero active generators (0 extra allocations, 0 overhead!)
    if (!hasActiveGenerators()) {
        if (!lastEvaluatedOccurrences_.empty()) lastEvaluatedOccurrences_.clear();
        if (outGpuInstances.size() != n) {
            outGpuInstances.resize(n);
            fullGpuUploadPending_ = true;
        }

        if (fullGpuUploadPending_) {
            jobs.parallelFor(n, 4096, [&](u32 a, u32 b) {
                for (u32 i = a; i < b; ++i) {
                    packGpuSlot(i, outGpuInstances[i]);
                    dirtyGpu_[i] = 0;
                }
            });
            dirtyGpuList_.clear();
            fullGpuUploadPending_ = false;
            return true;
        }

        if (!dirtyGpuList_.empty()) {
            for (u32 slot : dirtyGpuList_) {
                if (slot < n) {
                    packGpuSlot(slot, outGpuInstances[slot]);
                    dirtyGpu_[slot] = 0;
                    outDirtySlots.push_back(slot);
                }
            }
            dirtyGpuList_.clear();
        }
        return false;
    }

    // Generator-aware path: emit primary slots + evaluated generator occurrences
    if (!fullGpuUploadPending_ && dirtyGpuList_.empty() && !outGpuInstances.empty()) {
        return false;
    }

    // Scoped incremental fast path: when only independent plain leaf meshes moved and no
    // replica/generator owner depends on them (checked via portable computeDirtyReplicaClosure
    // over compact DirtyNode rows), repack only those plain occurrences in place without
    // re-expanding untouched 250k Cloners or 562 Instances!
    if (!fullGpuUploadPending_ && !dirtyGpuList_.empty() && !lastEvaluatedOccurrences_.empty() &&
        outGpuInstances.size() == lastEvaluatedOccurrences_.size()) {
        bool canFastPath = true;
        std::vector<u8> dirtyMask(n, 0u);
        u32 uniqueDirtyCount = 0u;
        for (u32 ds : dirtyGpuList_) {
            if (ds >= n) { canFastPath = false; break; }
            if (dirtyMask[ds]) continue;
            dirtyMask[ds] = 1u;
            ++uniqueDirtyCount;
            const EntityKind dk = kinds_[ds];
            const bool isPlainLeaf = (dk == EntityKind::Mesh || dk == EntityKind::StockAsset ||
                                      dk == EntityKind::ParamSolid || dk == EntityKind::Plant);
            if (!isPlainLeaf || !childSlotsOf(ds).empty() || meshIndices_[ds] == kInvalidU32 ||
                !isSlotVisibleEffective(ds)) {
                canFastPath = false;
                break;
            }
            for (u32 cur = ds, guard = 0u; cur < n && guard++ < n + 1u; cur = parentSlots_[cur]) {
                const EntityKind ek = kinds_[cur];
                if (ek == EntityKind::Boolean || ek == EntityKind::Unite ||
                    ek == EntityKind::SplinePatch || ek == EntityKind::Extrude ||
                    ek == EntityKind::Lathe || ek == EntityKind::Sweep ||
                    ek == EntityKind::Instance || ek == EntityKind::Symmetry || ek == EntityKind::Cloner) {
                    canFastPath = false;
                    break;
                }
            }
            if (!canFastPath) break;
        }
        if (canFastPath && uniqueDirtyCount > 0u) {
            std::vector<editor::replica::DirtyNode> graphNodes(n);
            for (u32 i = 0u; i < n; ++i) {
                auto& gn = graphNodes[i];
                gn.parent = parentSlots_[i];
                const EntityKind ek = kinds_[i];
                gn.kind = (ek == EntityKind::Instance) ? editor::replica::NodeKind::Instance
                        : (ek == EntityKind::Symmetry) ? editor::replica::NodeKind::Symmetry
                        : (ek == EntityKind::Cloner)   ? editor::replica::NodeKind::Cloner
                        : (ek == EntityKind::Boolean)  ? editor::replica::NodeKind::Boolean
                        : (ek == EntityKind::Unite)    ? editor::replica::NodeKind::Unite
                                                       : editor::replica::NodeKind::Other;
                if (ek == EntityKind::Instance) {
                    if (const auto* ip = instanceParams(entityIds_[i]); ip && ip->sourceGuid.isValid()) {
                        const EntityId src = findByGuid(ip->sourceGuid);
                        if (src.isValid() && isAlive(src)) gn.sourceSlot = handles_.toDense(src);
                    }
                } else if (ek == EntityKind::Cloner) {
                    if (const auto* cp = clonerParams(entityIds_[i]); cp && cp->mode == ClonerMode::Surface && cp->targetGuid.isValid()) {
                        const EntityId tgt = findByGuid(cp->targetGuid);
                        if (tgt.isValid() && isAlive(tgt)) gn.sourceSlot = handles_.toDense(tgt);
                    }
                }
            }
            std::vector<u32> dirtyReplicaOwners;
            editor::replica::DirtyClosureRequest dreq{};
            dreq.changedTransformSlots = dirtyGpuList_;
            if (editor::replica::computeDirtyReplicaClosure(std::span<const editor::replica::DirtyNode>(graphNodes),
                                                            dreq, dirtyReplicaOwners) &&
                dirtyReplicaOwners.empty()) {
                // Verify every dirty plain leaf is currently present in lastEvaluatedOccurrences_ with matching meshIndex.
                std::vector<std::pair<size_t, u32>> toPatch;
                toPatch.reserve(uniqueDirtyCount);
                std::vector<u8> seenDirty(n, 0u);
                bool meshMismatch = false;
                for (size_t oi = 0u; oi < lastEvaluatedOccurrences_.size(); ++oi) {
                    const auto& occ = lastEvaluatedOccurrences_[oi];
                    if (occ.ownerId != occ.sourceId || !isAlive(occ.ownerId)) continue;
                    const u32 slot = handles_.toDense(occ.ownerId);
                    if (slot < n && dirtyMask[slot]) {
                        if (occ.meshIndex != meshIndices_[slot]) {
                            meshMismatch = true;
                            break;
                        }
                        if (!seenDirty[slot]) {
                            seenDirty[slot] = 1u;
                            toPatch.emplace_back(oi, slot);
                        }
                    }
                }
                if (!meshMismatch && toPatch.size() == uniqueDirtyCount) {
                    for (const auto& [oi, slot] : toPatch) {
                        auto& occ = lastEvaluatedOccurrences_[oi];
                        occ.world       = placedEntityWorld(occ.ownerId, worldTransforms_[slot].metres());
                        occ.materialId  = effectiveMaterialId(occ.ownerId);
                        occ.localSphere = localSpheres_[slot];
                        occ.colorRgba8  = colorRgba8_[slot];
                        occ.roughness8  = roughness8_[slot];
                        occ.metallic8   = metallic8_[slot];
                        occ.matType     = matTypes_[slot];
                        occ.flags       = flags_[slot];
                        packOccurrence(occ, outGpuInstances[oi]);
                        outDirtySlots.push_back(static_cast<u32>(oi));
                    }
                    lastLodViews_.clear();
                    for (u32 ds : dirtyGpuList_) if (ds < n) dirtyGpu_[ds] = 0u;
                    dirtyGpuList_.clear();
                    return false;
                }
            }
        }
    }

    using V = editor::VisibilityRow;
    auto visibility = displayRows();
    if (visibility.empty()) return false;

    // Per-owner evaluation: a recoverable failure retains only that owner's prior rows
    // while healthy generators and plain meshes continue updating independently.
    std::vector<EvaluatedOccurrence> nextOccs;
    std::vector<EvaluatedOccurrence> genOccs;
    bool anyRetainedFailure = false;
    for (u32 i = 0; i < n; ++i) {
        if (!V::shown(visibility[i].flags)) continue;
        const EntityKind k = kinds_[i];
        if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
            !(visibility[i].flags & (V::Consumed | V::Nested))) {
            const EntityId eid = entityIds_[i];
            genOccs.clear();
            std::string err;
            bool recoverable = false;
            const bool ok = collectGeneratorOccurrencesFor(eid, genOccs, false, &err, &recoverable);
            if (ok) {
                if ((k == EntityKind::Symmetry || k == EntityKind::Cloner) && !genOccs.empty()) {
                    for (EntityId c : childrenOf(eid)) {
                        visitSubtree(c, [&](EntityId, u32 slot) { visibility[slot].flags |= V::Consumed; return true; });
                    }
                }
                nextOccs.insert(nextOccs.end(), genOccs.begin(), genOccs.end());
            } else if (recoverable && !lastEvaluatedOccurrences_.empty()) {
                size_t kept = 0u;
                for (const auto& prev : lastEvaluatedOccurrences_) {
                    if (prev.ownerId == eid) {
                        nextOccs.push_back(prev);
                        ++kept;
                    }
                }
                if (kept > 0u) {
                    anyRetainedFailure = true;
                    if (k == EntityKind::Symmetry || k == EntityKind::Cloner) {
                        for (EntityId c : childrenOf(eid)) {
                            visitSubtree(c, [&](EntityId, u32 slot) { visibility[slot].flags |= V::Consumed; return true; });
                        }
                    }
                }
            }
        }
    }

    for (u32 i = 0; i < n; ++i) {
        if (!V::shown(visibility[i].flags)) continue;
        const EntityKind k = kinds_[i];
        const bool isSolidGen =
            (k == EntityKind::ParamSolid || k == EntityKind::Plant || k == EntityKind::SplinePatch ||
             k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep ||
             k == EntityKind::Boolean || k == EntityKind::Unite || k == EntityKind::Spline);
        if ((k == EntityKind::Mesh || k == EntityKind::StockAsset || (isSolidGen && (flags_[i] & kEntityEnabled) != 0)) &&
            meshIndices_[i] != kInvalidU32) {
            if ((visibility[i].flags & V::Consumed) && !(flags_[i] & kEntitySelected)) continue;
            EvaluatedOccurrence occ{};
            occ.ownerId     = entityIds_[i];
            occ.sourceId    = entityIds_[i];
            occ.world       = placedEntityWorld(entityIds_[i], worldTransforms_[i].metres());
            occ.meshIndex   = meshIndices_[i];
            occ.materialId  = effectiveMaterialId(entityIds_[i]);
            occ.localSphere = localSpheres_[i];
            occ.colorRgba8  = colorRgba8_[i];
            occ.roughness8  = roughness8_[i];
            occ.metallic8   = metallic8_[i];
            occ.matType     = matTypes_[i];
            occ.flags       = flags_[i];
            nextOccs.push_back(occ);
        }
    }

    if (anyRetainedFailure && nextOccs.size() == lastEvaluatedOccurrences_.size()) {
        bool same = true;
        for (size_t i = 0; i < nextOccs.size(); ++i) {
            const auto& a = nextOccs[i];
            const auto& b = lastEvaluatedOccurrences_[i];
            if (a.ownerId != b.ownerId || a.sourceId != b.sourceId || a.meshIndex != b.meshIndex ||
                a.materialId != b.materialId || a.overrideMeshMaterialMasks != b.overrideMeshMaterialMasks ||
                a.colorRgba8 != b.colorRgba8 || a.flags != b.flags ||
                std::memcmp(a.world.m, b.world.m, sizeof(a.world.m)) != 0) {
                same = false;
                break;
            }
        }
        if (same) {
            for (u32 i = 0; i < n; ++i) dirtyGpu_[i] = 0;
            dirtyGpuList_.clear();
            fullGpuUploadPending_ = false;
            return false;
        }
    }

    lastEvaluatedOccurrences_ = std::move(nextOccs);
    lastLodViews_.clear();
    outGpuInstances.resize(lastEvaluatedOccurrences_.size());
    for (size_t i = 0; i < lastEvaluatedOccurrences_.size(); ++i) {
        packOccurrence(lastEvaluatedOccurrences_[i], outGpuInstances[i]);
    }
    for (u32 i = 0; i < n; ++i) dirtyGpu_[i] = 0;
    dirtyGpuList_.clear();
    fullGpuUploadPending_ = false;
    return true;
}

EntityId SceneStore::resolvePickedOccurrence(u32 instanceIdx,
                                             EntityId fallbackEntity,
                                             ActiveSymmetryOccurrence* outSymOcc) const {
    if (outSymOcc) *outSymOcc = {};
    if (hasActiveGenerators() && instanceIdx < lastEvaluatedOccurrences_.size()) {
        const auto& occ = lastEvaluatedOccurrences_[instanceIdx];
        const u32 owner = isAlive(occ.ownerId) ? handles_.toDense(occ.ownerId) : kInvalidU32;
        const u32 source = occ.isSymmetryOccurrence && isAlive(occ.symmetrySourceId)
                               ? handles_.toDense(occ.symmetrySourceId) : kInvalidU32;
        editor::replica::PickResolution picked;
        if (editor::replica::resolvePickOccurrence(owner, source, occ.sourceToOccurrence, nullptr, picked)) {
            if (picked.isSymmetryOccurrence && outSymOcc) {
                outSymOcc->sourceId = occ.symmetrySourceId;
                outSymOcc->ownerId = occ.ownerId;
                outSymOcc->sourceToOcc = picked.sourceToOccurrence;
                outSymOcc->active = true;
            }
            return entityIds_[picked.selectedSlot];
        }
    }
    return fallbackEntity;
}

} // namespace frame
