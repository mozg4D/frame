#include "editor/selection_tools.hpp"
#include "editor/component_selection.hpp"
#include "editor/spline_ops_edit.hpp"
#include "geometry/spline_authoring.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor {

namespace {

bool intersectRaySphere(Vec3d ro, Vec3d rd, Vec3d center, f64 radius, f64& outT) {
    const Vec3d oc = ro - center;
    const f64 b = dot(oc, rd);
    const f64 c = dot(oc, oc) - radius * radius;
    const f64 disc = b * b - c;
    if (disc < 0.0) return false;
    const f64 s = std::sqrt(disc);
    f64 t = -b - s;
    if (t < 0.0) t = -b + s;
    if (t < 0.0) return false;
    outT = t;
    return true;
}

bool intersectRayTriangle(Vec3d ro, Vec3d rd, Vec3d v0, Vec3d v1, Vec3d v2, f64& outT) {
    const Vec3d e1 = v1 - v0;
    const Vec3d e2 = v2 - v0;
    const Vec3d p  = cross(rd, e2);
    const f64 det  = dot(e1, p);
    const f64 areaBound = std::sqrt(dot(e1, e1) * dot(e2, e2) * dot(rd, rd));
    if (!(areaBound > 0.0) || !(std::abs(det) > areaBound * 1e-12)) return false;
    const f64 invDet = 1.0 / det;
    const Vec3d s = ro - v0;
    const f64 u = dot(s, p) * invDet;
    if (!std::isfinite(u) || u < 0.0 || u > 1.0) return false;
    const Vec3d q = cross(s, e1);
    const f64 v = dot(rd, q) * invDet;
    if (!std::isfinite(v) || v < 0.0 || u + v > 1.0) return false;
    const f64 t = dot(e2, q) * invDet;
    if (!std::isfinite(t) || !(t > 1e-12)) return false;
    outT = t;
    return true;
}

bool isMatTransparent(const SceneStore& scene, u32 matId, u8 matType, u32 rgba8) {
    if (matId < scene.materials().size()) {
        const auto& m = scene.materials()[matId];
        if (m.alphaMode == 2u) return 100.0 - m.opac < m.alphaCutoff;
        return m.opac > 0.1 || m.alphaMode == 3u;
    }
    return matType == 1u || ((rgba8 >> 24u) & 0xFFu) < 254u;
}

// Cut and pick use the renderer's one-based face slots. Slot zero inherits
// the effective base, while an overriding occurrence suppresses source masks.
bool transparentFace(const SceneStore& scene, const CanonicalMesh& mesh, size_t face, bool base, bool overrideMasks) {
    if (overrideMasks || face >= mesh.triMaterialIds.size()) return base;
    const u32 slot = mesh.triMaterialIds[face];
    if (!slot || slot > mesh.materialPalette.size()) return base;
    const u32 mat = mesh.materialPalette[slot - 1];
    return mat < scene.materials().size() ? isMatTransparent(scene, mat, 0, 0xffffffffu) : base;
}

bool intersectRayAabbLocal(Vec3d ro, Vec3d rd, const Aabb3f& b) {
    f64 tMin = -1e30, tMax = 1e30;
    const f64 bmin[3] = {b.min.x, b.min.y, b.min.z};
    const f64 bmax[3] = {b.max.x, b.max.y, b.max.z};
    const f64 o[3]    = {ro.x, ro.y, ro.z};
    const f64 d[3]    = {rd.x, rd.y, rd.z};
    for (int a = 0; a < 3; ++a) {
        if (std::abs(d[a]) < 1e-12) {
            if (o[a] < bmin[a] || o[a] > bmax[a]) return false;
        } else {
            const f64 invD = 1.0 / d[a];
            f64 t0 = (bmin[a] - o[a]) * invD;
            f64 t1 = (bmax[a] - o[a]) * invD;
            if (t0 > t1) std::swap(t0, t1);
            tMin = std::max(tMin, t0);
            tMax = std::min(tMax, t1);
            if (tMax < tMin) return false;
        }
    }
    return tMax >= 0.0;
}

bool intersectMesh(const CanonicalMesh& cm, Vec3d roL, Vec3d rdL, f64& bestLocalT, bool any, auto&& accept) {
    if (!intersectRayAabbLocal(roL, rdL, cm.bounds)) return false;
    bool anyTri = false;
    const size_t nv = cm.positions.size();
    const size_t triCount = cm.indices.size() / 3;
    for (size_t t = 0; t < triCount; ++t) {
        const u32 i0 = cm.indices[t * 3 + 0];
        const u32 i1 = cm.indices[t * 3 + 1];
        const u32 i2 = cm.indices[t * 3 + 2];
        if (i0 >= nv || i1 >= nv || i2 >= nv) continue;
        const Vec3f& p0 = cm.positions[i0];
        const Vec3f& p1 = cm.positions[i1];
        const Vec3f& p2 = cm.positions[i2];
        f64 hitT = 0.0;
        if (intersectRayTriangle(roL, rdL, {p0.x, p0.y, p0.z}, {p1.x, p1.y, p1.z}, {p2.x, p2.y, p2.z}, hitT)) {
            if (hitT < bestLocalT && accept(t)) {
                if (any) return true;
                bestLocalT = hitT;
                anyTri = true;
            }
        }
    }
    return anyTri;
}

} // namespace

bool cutSplineInView(const SceneStore& scene, EntityId id, std::span<const CanonicalMesh> meshes,
                     const ViewportCamera& camera, u32 width, u32 height, bool testDepth,
                     spline_line_cut::Options options, spline_line_cut::Result& result, std::string& error) {
    const auto* sd = scene.splineData(id);
    if (!sd || !width || !height) {
        error = "No editable spline in the active view";
        return false;
    }
    if (morphTopologyLocked(scene, id)) {
        error = "Spline topology changes require Morph Modelling mode";
        return false;
    }
    const u32 slot = scene.toDense(id);
    const auto parent = scene.parentOf(id);
    const bool patch = sd->isSurfacePatch || scene.kinds()[slot] == EntityKind::SplinePatch ||
        (parent.isValid() && scene.kinds()[scene.toDense(parent)] == EntityKind::SplinePatch);
    if (!patch || options.hasSegmentsFilter) {
        options.hasCellsFilter = true;
        options.cells.clear();
    }

    // Form the homogeneous local-to-screen map once. Subtract the Float64 eye
    // from the world origin in mm before converting to the native cage units.
    Vec3d r{}, u{}, f{};
    camera.basisFloat64(r,u,f);
    const auto world = scene.worldFrames()[slot].packedMm();
    const Vec3d eye = camera.projectionOriginMm();
    auto& p = options.projection;
    p.eyeZ = 0.0;
    p.ortho = camera.isOrtho();
    p.cx = width * 0.5;
    p.cy = height * 0.5;
    p.pixels = p.cy / (p.ortho ? camera.orthoHalfHeightMm() * 0.001 : std::tan(camera.fovYRad64() * 0.5));
    p.nearPlane = p.ortho ? -std::numeric_limits<f64>::max() : camera.nearPlane();
    p.farPlane = p.ortho ? std::numeric_limits<f64>::max() : camera.farPlane();
    for (size_t i = 0; i < 4; ++i) {
        Vec3d axis{world[i*3],world[i*3+1],world[i*3+2]};
        if (i == 3) axis = (axis - eye) * 0.001;
        p.frame[i*4] = dot(axis,r);
        p.frame[i*4+1] = dot(axis,u);
        p.frame[i*4+2] = -dot(axis,f);
    }
    options.unitsPerMm = 0.001;
    options.planOnly = testDepth;
    if (!spline_line_cut::execute(sd->cage, std::move(options), result, &error)) return false;
    if (!testDepth || result.plan.points.empty()) return true;

    // UI and automation can run before presentation. Test the current evaluated
    // occurrences once per cut, without a synchronous GPU read per point.
    spline_line_cut::Options apply{};
    apply.unitsPerMm = 0.001;
    apply.hasPlan = apply.hasVisible = true;
    apply.plan = std::move(result.plan);
    apply.visible.resize(apply.plan.points.size());
    struct Ray { Vec3d origin, direction; f64 limit; };
    std::vector<Ray> rays(apply.visible.size());
    for (size_t i = 0; i < rays.size(); ++i) {
        const auto point = camera.projectWorldMmToScreen(world.data(), splineMillimetres(apply.plan.points[i]), width, height);
        if (!point.visible || !(point.screen.x >= 0 && point.screen.x < width &&
                                point.screen.y >= 0 && point.screen.y < height)) continue;
        // Start at the hit and look back towards the eye. Orthographic rays
        // cover geometry on either side of the plane through the view target.
        const auto offset = (eye - point.worldMm) * 0.001;
        const f64 z = point.depthMm * 0.001;
        const f64 bias = std::max(1e-9, std::abs(z) * 8e-7);
        const auto direction = camera.isOrtho() ? f * -1.0 : normalize(offset);
        const f64 limit = camera.isOrtho() ? std::numeric_limits<f64>::max() :
            length(offset) * (1.0 - camera.nearPlane() / z) - bias;
        rays[i] = {point.worldMm * 0.001 + direction * bias, direction, limit};
        apply.visible[i] = 1;
    }
    auto occlude = [&](u32 index, const Mat4d& transform, bool transparent, bool overrideMasks) {
        if (index >= meshes.size()) return;
        const auto& mesh = meshes[index];
        if (mesh.indices.empty() || (transparent && (overrideMasks || mesh.materialPalette.empty()))) return;
        auto opaque = [&](size_t face) { return !transparentFace(scene, mesh, face, transparent, overrideMasks); };
        Mat4d inv{};
        if (!Mat4d::tryInverseAffine(transform, inv)) return;
        for (size_t i = 0; i < rays.size(); ++i) {
            if (!apply.visible[i]) continue;
            const auto& ray = rays[i];
            f64 distance = ray.limit;
            if (intersectMesh(mesh, inv.transformPoint(ray.origin), inv.transformVector(ray.direction), distance, true, opaque))
                apply.visible[i] = 0;
        }
    };
    if (scene.hasActiveGenerators()) {
        std::vector<EvaluatedOccurrence> occurrences;
        if (!scene.collectEvaluatedOccurrences(occurrences, true)) {
            error = "Cannot evaluate visibility for Line Cut";
            return false;
        }
        for (const auto& occ : occurrences) {
            if (occ.flags & kEntityVisible) occlude(occ.meshIndex, occ.world,
                isMatTransparent(scene, occ.materialId, occ.matType, occ.colorRgba8), occ.overrideMeshMaterialMasks);
        }
    } else {
        for (u32 i = 0; i < scene.count(); ++i) {
            if (scene.meshIndices()[i] == kInvalidU32 || !scene.isSlotVisibleEffective(i)) continue;
            const EntityId entity = scene.entityIds()[i];
            occlude(scene.meshIndices()[i], scene.placedEntityWorld(entity, scene.worldTransforms()[i]),
                isMatTransparent(scene, scene.effectiveMaterialId(entity), scene.matTypes()[i], scene.colors()[i]), false);
        }
    }
    return spline_line_cut::execute(sd->cage, std::move(apply), result, &error);
}

void SplineSelectionState::updateFaces(const SceneStore& scene, EntityId surface) const {
    mirror.clear();
    const auto* meshes = scene.canonicalMeshes();
    if (cells.empty() || !meshes || !scene.isAlive(surface)) return;
    const auto slot = scene.meshIndices()[scene.toDense(surface)];
    if (slot >= meshes->size()) return;
    const auto& ids = (*meshes)[slot].triCellIds;
    std::unordered_set<u32> selected(cells.begin(), cells.end());
    mirror.meshIndex = slot;
    for (u32 t = 0; t < ids.size(); ++t)
        if (selected.contains(ids[t])) mirror.faces.push_back(t);
}

HistoryCustomOp SplineSelectionState::transition(SceneStore& scene, EntityId source, EntityId surface,
                                                spline_edit::SplineSelection after, bool removeOwner) const {
    const auto restore = [state = *this, host = &scene, guid = scene.guids()[scene.toDense(source)],
                          patch = scene.guids()[scene.toDense(surface)], savedMode = mode, hadCells = !cells.empty()]
                         (SceneStore& self, const spline_edit::SplineSelection& next,
                          const std::vector<u32>& selected, bool removed) {
        if (&self != host) return;
        state.owner = removed ? EntityId::invalid() : self.findByGuid(guid);
        state.mode = savedMode;
        state.controls = next;
        state.dirty = true;
        state.cells = selected;
        if (hadCells) state.updateFaces(self, self.findByGuid(patch));
    };
    HistoryCustomOp op{};
    op.approxBytes += sizeof(restore) * 2 + sizeof(controls) * 2 + sizeof(cells) +
        sizeof(u32) * (controls.vertices.size() + controls.segments.size() + cells.size() +
                       after.vertices.capacity() + after.segments.capacity());
    op.sceneUndoFn = [restore, before = controls, selected = cells](SceneStore& self) {
        restore(self, before, selected, false);
    };
    op.sceneRedoFn = [restore, next = std::move(after), removeOwner](SceneStore& self) {
        restore(self, next, {}, removeOwner);
    };
    return op;
}

bool morphTopologyLocked(const SceneStore& scene, EntityId id) {
    const auto owner = scene.resolveMorphOwner(id);
    const auto* tag = owner.isValid() ? scene.morphTag(owner) : nullptr;
    return tag && tag->enabled && tag->mode != MorphMode::Modelling;
}

bool SplineSelectionState::click(SceneStore& scene, EntityId source, EntityId surface,
                                 const spline_edit::SplinePickHit& hit, bool ctrl, bool shift,
                                 std::string& message) const {
    using Kind = spline_edit::SplinePickKind;
    using spline_authoring::ControlInsert;
    if (hit.kind == Kind::None || source != owner || !scene.isAlive(source) || !scene.isAlive(surface)) return false;
    const auto* data = scene.splineData(source);
    if (!data || hit.index >= (hit.kind == Kind::Vertex ? data->cage.vertices.size() : data->cage.segments.size())) return false;
    const bool split = hit.kind == Kind::Segment;
    const u32 from = controls.vertices.empty() ? kInvalidU32 : controls.vertices.front();
    const bool connect = hit.kind == Kind::Vertex && controls.vertices.size() == 1 && from != hit.index;
    if (!ctrl || mode != mesh_edit::EditMode::Vertex || (!split && !connect)) {
        if (hit.kind == Kind::Handle) controls.selectHandle({hit.index, hit.handleIsStart});
        else if (split) controls.selectSegment(hit.index, shift, ctrl);
        else controls.selectVertex(hit.index, shift, ctrl);
        dirty = true;
        return true;
    }
    if (morphTopologyLocked(scene, source)) {
        message = "Morph active: switch to Modelling mode for topology edits";
        return true;
    }
    if (from != kInvalidU32 && from >= data->cage.vertices.size()) {
        message = "Choose an existing spline vertex";
        return true;
    }

    u32 vertex = hit.index;
    ControlInsert insert{};
    if (!split) {
        insert.link = {from, vertex};
        for (const auto& edge : data->cage.segments) insert.link.observe(edge.a, edge.b);
        if (!insert.link.pending()) {
            controls.selectVertex(vertex, false, false);
            dirty = true;
            return true;
        }
        insert.next = syncSplineNextId(data->cage);
        if (!insert.reserveKeys()) { message = "Exhausted spline IDs"; return true; }
    }
    auto next = *data;
    if (split) {
        vertex = spline_edit::subdivideSegmentAt(next.cage, hit.index, hit.segmentT, from);
        if (vertex == kInvalidU32) { message = "Cannot split this spline segment"; return true; }
        message = "Inserted spline point #" + std::to_string(vertex);
    } else {
        spline_authoring::appendConnection(next.cage, insert.link, insert.keys[ControlInsert::Sequence],
                                            insert.keys[ControlInsert::Bridge]);
        next.cage.nextId = insert.next;
        message = "Connected spline vertices";
    }
    auto selection = transition(scene, source, surface, {{vertex}, {}});
    const auto publish = selection.sceneRedoFn;
    scene.setSplineData(source, std::move(next), true, std::move(selection));
    publish(scene);
    return true;
}

bool SplineSelectionState::erase(SceneStore& scene, EntityId source, EntityId surface, std::string& message) const {
    using namespace spline_ops;
    const bool polygon = mode == mesh_edit::EditMode::Polygon && !cells.empty();
    if (!scene.isAlive(source) || !scene.isAlive(surface) || (!polygon && controls.empty())) return false;
    std::vector<EntityId> removed;
    std::vector<std::pair<EntityId, SplineNodeData>> updated;
    size_t count = 0;
    auto stage = [&](EntityId id, std::span<const SplineCell> visible, std::span<const u32> chosen) {
        const auto* data = scene.splineData(id);
        if (!data || (id != surface && scene.kinds()[scene.toDense(id)] != EntityKind::Spline)) {
            message = "Select an editable spline for these Patch cells";
            return false;
        }
        const bool locked = morphTopologyLocked(scene, id);
        const auto topo = buildCageTopology(data->cage, visible);
        const auto editMode = polygon ? ElemMode::Polygon : mode == mesh_edit::EditMode::Edge ? ElemMode::Edge : ElemMode::Vertex;
        const HandleTarget handle{controls.activeHandle.segIdx, static_cast<u8>(controls.activeHandle.isStart ? 0 : 1)};
        const bool loneHandle = !polygon && controls.activeHandle.isValid() && controls.vertices.empty() && controls.segments.empty();
        DeleteOpPlan plan;
        if (planSplineDelete(topo.view(), locked, true, editMode,
                             polygon ? std::span<const u32>{} : controls.vertices,
                             polygon ? std::span<const u32>{} : controls.segments,
                             chosen, {&handle, loneHandle ? 1u : 0u}, plan, &message) != Status::Ok) return false;
        auto next = *data;
        spline_edit::SplineSelection targets{std::move(plan.deleteVertices), std::move(plan.deleteSegments)};
        if (!plan.zeroHandles.empty()) targets.activeHandle = controls.activeHandle;
        const auto changed = spline_edit::deleteSplineSelection(next.cage, targets);
        if (!changed) { message = "No editable spline elements selected"; return false; }
        count += changed;
        if (shouldRemoveEmptyOwner(static_cast<u32>(next.cage.segments.size()))) removed.push_back(id);
        else updated.emplace_back(id, std::move(next));
        return true;
    };

    if (polygon ? !scene.resolvePatchCells(surface, cells, stage, message) : !stage(source, {}, {})) return false;

    // Attach the inverse to the actual mutation. In particular the owner must
    // exist again before its selection is replayed on Undo.
    std::optional<HistoryCustomOp> selection = transition(scene, source, surface, {},
        std::find(removed.begin(), removed.end(), source) != removed.end());
    const auto publish = selection->sceneRedoFn;
    const size_t steps = updated.size() + !removed.empty();
    const bool batch = steps > 1 && !scene.inAtomicBatch();
    if (batch && !scene.beginAtomicBatch(steps)) { message = "Cannot begin spline deletion"; return false; }
    if (!removed.empty()) {
        if (!scene.deleteEntitiesWithUndo(removed, true, std::move(selection))) {
            if (batch) scene.rollbackAtomicBatch();
            message = "Cannot remove the last spline segment and its owner";
            return false;
        }
        selection.reset();
    }
    for (auto& [id, next] : updated) {
        if (!scene.isAlive(id)) continue;
        scene.setSplineData(id, std::move(next), true, std::move(selection));
        selection.reset();
    }
    if (batch && !scene.commitAtomicBatch()) {
        scene.rollbackAtomicBatch();
        message = "Cannot commit spline deletion";
        return false;
    }
    publish(scene);
    message = removed.empty() ? "Deleted " + std::to_string(count) + " spline element(s)" : "Deleted last spline segment and owner";
    return true;
}

void commitSplineCut(SceneStore& scene, EntityId id, spline_line_cut::Result& cut, HistoryCustomOp selection) {
    const auto& source = *scene.splineData(id);
    scene.setSplineData(id, {std::move(cut.data), source.isSurfacePatch, source.patchMode, source.subdiv,
                             source.autoLod, source.approxAngleDeg}, true, std::move(selection));
}

std::vector<RayPickHit> rayPickAllEntities(const SceneStore& scene,
                                           std::span<const CanonicalMesh> meshes,
                                           Vec3d rayOriginWorld,
                                           Vec3d rayDirWorld,
                                           u32 maxResults) {
    if (!maxResults) return {};
    const bool generated = scene.hasActiveGenerators();
    std::vector<EvaluatedOccurrence> local;
    std::span<const EvaluatedOccurrence> occurrences = scene.lastEvaluatedOccurrences();
    if (generated && occurrences.empty()) {
        if (!scene.collectEvaluatedOccurrences(local, true)) return {};
        occurrences = local;
    }

    // Keep only exact hits, borrowing transforms and symmetry state from the
    // scene. Any number of nearer bounding spheres may miss the actual ray.
    struct LayerHit { size_t index; f64 distance; bool transparent; };
    std::vector<LayerHit> hits;
    auto test = [&](size_t i, u32 meshIndex, const Mat4d& world, const BoundingSphere4f& sphere) {
        const auto center = world.transformPoint({sphere.x, sphere.y, sphere.z});
        const f64 radius = sphere.r * world.maxAxisScale();
        f64 distance = 0.0;
        if (!intersectRaySphere(rayOriginWorld, rayDirWorld, center, std::max(radius, 1e-4), distance)) return;
        size_t face = 0;
        if (meshIndex < meshes.size()) {
            const auto& mesh = meshes[meshIndex];
            if (mesh.positions.empty() || mesh.indices.size() < 3) return;
            const Mat4d inv = Mat4d::inverseAffine(world);
            const auto dir = inv.transformVector(rayDirWorld);
            const f64 scale = length(dir);
            if (!std::isfinite(scale) || !(scale > 0.0)) return;
            f64 localT = std::numeric_limits<f64>::max();
            if (!intersectMesh(mesh, inv.transformPoint(rayOriginWorld), dir * (1.0 / scale), localT, false,
                [&](size_t t) { face = t; return true; })) return;
            distance = localT / scale;
        }
        if (!std::isfinite(distance)) return;
        const auto* occ = generated ? &occurrences[i] : nullptr;
        const bool base = occ ? isMatTransparent(scene, occ->materialId, occ->matType, occ->colorRgba8) :
            isMatTransparent(scene, scene.effectiveMaterialId(scene.entityIds()[i]), scene.matTypes()[i], scene.colors()[i]);
        const bool transparent = meshIndex < meshes.size() ?
            transparentFace(scene, meshes[meshIndex], face, base, occ && occ->overrideMeshMaterialMasks) : base;
        hits.push_back({i, distance, transparent});
    };
    if (generated) {
        for (size_t i = 0; i < occurrences.size(); ++i) {
            const auto& occ = occurrences[i];
            if ((occ.flags & kEntityVisible) && occ.meshIndex != kInvalidU32)
                test(i, occ.meshIndex, occ.world, occ.localSphere);
        }
    } else {
        for (u32 i = 0; i < scene.count(); ++i) {
            const u32 mesh = scene.meshIndices()[i];
            if (mesh != kInvalidU32 && scene.isSlotVisibleEffective(i))
                test(i, mesh, scene.placedEntityWorld(scene.entityIds()[i], scene.worldFrames()[i].metres()), scene.localSpheres()[i]);
        }
    }

    std::sort(hits.begin(), hits.end(), [](const LayerHit& a, const LayerHit& b) { return a.distance < b.distance; });
    // Group ties after sorting. A distance epsilon inside the comparator
    // would violate strict weak ordering for chains of nearly equal depths.
    std::vector<RayPickHit> uniqueHits;
    uniqueHits.reserve(std::min<size_t>(hits.size(), maxResults));
    // Direct slots are unique. Allocate the deduplication table only for
    // generators, where multiple occurrences may select the same owner.
    std::optional<std::unordered_map<u64, f64>> previous;
    if (generated && !hits.empty()) previous.emplace();
    for (auto first = hits.begin(); first != hits.end() && uniqueHits.size() < maxResults;) {
        auto end = first + 1;
        while (end != hits.end() && end->distance - first->distance <= 1e-5) ++end;
        if (end != first + 1) std::sort(first, end, [](const LayerHit& a, const LayerHit& b) {
            return a.transparent != b.transparent ? !a.transparent : a.index < b.index;
        });
        for (; first != end && uniqueHits.size() < maxResults; ++first) {
            const auto* occ = generated ? &occurrences[first->index] : nullptr;
            const bool sym = occ && occ->isSymmetryOccurrence && occ->symmetrySourceId.isValid();
            const auto id = sym ? occ->symmetrySourceId : occ ? occ->ownerId : scene.entityIds()[first->index];
            if (previous) {
                const auto [it, fresh] = previous->try_emplace((u64(id.raw) << 1) | u64(sym), first->distance);
                if (!fresh && std::abs(it->second - first->distance) <= 1e-4) continue;
                it->second = first->distance;
            }
            auto& hit = uniqueHits.emplace_back(id, first->distance);
            if (sym) hit.symOcc = {id, occ->ownerId, occ->sourceToOccurrence, true};
        }
    }
    return uniqueHits;
}

EntityId ClickStackPicker::resolveClick(const SceneStore& scene,
                                        std::span<const CanonicalMesh> meshes,
                                        const ViewportCamera& cam,
                                        u32 viewW,
                                        u32 viewH,
                                        f32 mouseX,
                                        f32 mouseY,
                                        EntityId gpuFrontHit,
                                        ActiveSymmetryOccurrence gpuFrontSymOcc,
                                        ActiveSymmetryOccurrence* outSymOcc,
                                        bool allowCycle) {
    if (outSymOcc) *outSymOcc = {};
    auto vecEq = [](const Vec3d& a, const Vec3d& b) {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    };
    auto symOccEq = [](const ActiveSymmetryOccurrence& a, const ActiveSymmetryOccurrence& b) {
        if (a.active != b.active) return false;
        if (!a.active) return true;
        if (a.sourceId != b.sourceId || a.ownerId != b.ownerId) return false;
        for (int k = 0; k < 16; ++k) {
            if (std::abs(a.sourceToOcc.m[k] - b.sourceToOcc.m[k]) > 1e-5) return false;
        }
        return true;
    };
    auto entryEq = [&](const StackEntry& a, const StackEntry& b) {
        return a.id == b.id && symOccEq(a.symOcc, b.symOcc);
    };

    const CameraPoseSnapshot curPose = cam.capturePose();
    const Vec3d curEye = cam.positionWorld();
    const f32 curFovY = cam.fovYRad();
    const auto curSelection = scene.selectedEntities();

    const bool cameraSame =
        hasLastClick_ &&
        curPose.kind == lastCamPose_.kind &&
        vecEq(curPose.target, lastCamPose_.target) &&
        vecEq(curEye, lastCamEye_) &&
        curPose.yaw == lastCamPose_.yaw &&
        curPose.pitch == lastCamPose_.pitch &&
        curPose.roll == lastCamPose_.roll &&
        curPose.distance == lastCamPose_.distance &&
        curPose.orthoHalfHeight == lastCamPose_.orthoHalfHeight &&
        curFovY == lastCamFovY_ &&
        viewW == lastViewW_ &&
        viewH == lastViewH_;

    const bool sceneSame =
        hasLastClick_ &&
        scene.structureRevision() == lastStructureRev_ &&
        scene.transformRevision() == lastTransformRev_ &&
        scene.visibilityRevision() == lastVisibilityRev_ &&
        scene.materialRevision() == lastMaterialRev_ &&
        scene.documentGeneration() == lastDocumentGen_;

    const bool selectionSame =
        hasLastClick_ &&
        (curSelection == lastSelection_ ||
         (lastReturned_.id.isValid() && curSelection.size() == 1 && curSelection[0] == lastReturned_.id));

    const bool sameSpot = comp_sel::shouldAdvanceClickStack({
        static_cast<f64>(mouseX),
        static_cast<f64>(mouseY),
        static_cast<f64>(lastX_),
        static_cast<f64>(lastY_),
        hasLastClick_,
        cameraSame,
        sceneSame,
        selectionSame,
        true,
        allowCycle,
        true,
        false,
    });

    if (sameSpot && stack_.size() > 1) {
        stackIndex_ = (stackIndex_ + 1) % stack_.size();
        const StackEntry& next = stack_[stackIndex_];
        if (scene.isAlive(next.id)) {
            lastSelection_ = curSelection;
            lastReturned_  = next;
            if (outSymOcc) *outSymOcc = next.symOcc;
            return next.id;
        }
    }

    auto saveContext = [&]() {
        lastCamPose_       = curPose;
        lastCamEye_        = curEye;
        lastCamFovY_       = curFovY;
        lastViewW_         = viewW;
        lastViewH_         = viewH;
        lastStructureRev_  = scene.structureRevision();
        lastTransformRev_  = scene.transformRevision();
        lastVisibilityRev_ = scene.visibilityRevision();
        lastMaterialRev_   = scene.materialRevision();
        lastDocumentGen_   = scene.documentGeneration();
        lastSelection_     = curSelection;
    };

    const StackEntry frontEntry{gpuFrontHit, 0, gpuFrontSymOcc};

    if (sameSpot) {
        // Keep initial click anchor (lastX_, lastY_) intact while building stacked hits!
        saveContext();
        stackIndex_ = 0;

        Vec3d ro{}, rd{};
        cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, ro, rd);
        stack_ = rayPickAllEntities(scene, meshes, ro, rd);
        if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
            const bool exists = std::find_if(stack_.begin(), stack_.end(), [&](const StackEntry& e) {
                return entryEq(e, frontEntry);
            }) != stack_.end();
            if (!exists) {
                stack_.insert(stack_.begin(), frontEntry);
            }
        }
        if (stack_.size() > 1) {
            // Advance past front hit onto the next occluded/transparent layer or reflection!
            if (entryEq(stack_[0], frontEntry)) stackIndex_ = 1;
            lastReturned_ = stack_[stackIndex_];
            if (outSymOcc) *outSymOcc = lastReturned_.symOcc;
            return lastReturned_.id;
        }
        if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
            lastReturned_ = frontEntry;
            if (outSymOcc) *outSymOcc = frontEntry.symOcc;
            return gpuFrontHit;
        }
        hasLastClick_ = false;
        lastReturned_ = {};
        return EntityId::invalid();
    }

    // Fresh spot (or invalidated by camera / scene / selection change): restart stack at new anchor
    reset();
    if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
        lastX_        = mouseX;
        lastY_        = mouseY;
        hasLastClick_ = true;
        saveContext();
        lastReturned_ = frontEntry;
        if (outSymOcc) *outSymOcc = frontEntry.symOcc;
        return gpuFrontHit;
    }
    return EntityId::invalid();
}

} // namespace frame::editor
