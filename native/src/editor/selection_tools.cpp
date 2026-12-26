#include "editor/selection_tools.hpp"

#include "core/pure_math.hpp"

#include <algorithm>
#include <cmath>
#include <string>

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

} // namespace

std::vector<RayPickHit> rayPickAllEntities(const SceneStore& scene,
                                           std::span<const CanonicalMesh> meshes,
                                           Vec3d rayOriginWorld,
                                           Vec3d rayDirWorld,
                                           u32 maxResults) {
    const u32 n = scene.count();
    const auto& ids     = scene.entityIds();
    const auto& worlds  = scene.worldTransforms();
    const auto& spheres = scene.localSpheres();
    const auto& mIdxs   = scene.meshIndices();

    struct Candidate {
        EntityId                 id;
        u32                      occKey;
        u32                      meshIndex;
        Mat4d                    world;
        f64                      sphereT;
        bool                     transparent;
        ActiveSymmetryOccurrence symOcc{};
    };
    std::vector<Candidate> cands;
    cands.reserve(64);

    auto isMatTransparent = [&](u32 matId, u8 matType, u32 rgba8) -> bool {
        if (matId < scene.materials().size()) {
            const auto& m = scene.materials()[matId];
            if (m.opac > 0.5 || m.alphaMode == 3u) return true;
        }
        return matType == 1u || ((rgba8 >> 24u) & 0xFFu) < 254u;
    };

    auto intersectRayAabbLocal = [](Vec3d ro, Vec3d rd, const Aabb3f& b) -> bool {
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
    };

    const auto& matIds   = scene.materialIds();
    const auto& matTypes = scene.matTypes();
    const auto& colors   = scene.colors();

    if (scene.hasActiveGenerators()) {
        std::vector<EvaluatedOccurrence> localOccs;
        const auto& occs = !scene.lastEvaluatedOccurrences().empty()
            ? scene.lastEvaluatedOccurrences()
            : (scene.collectEvaluatedOccurrences(localOccs, true), localOccs);
        for (u32 oi = 0; oi < static_cast<u32>(occs.size()); ++oi) {
            const auto& occ = occs[oi];
            if ((occ.flags & kEntityVisible) == 0 || occ.meshIndex == kInvalidU32) continue;
            const BoundingSphere4f& ls = occ.localSphere;
            const Vec3d wc = occ.world.transformPoint({ls.x, ls.y, ls.z});
            const f64 wr = static_cast<f64>(ls.r) * occ.world.maxAxisScale();
            f64 t = 0.0;
            if (intersectRaySphere(rayOriginWorld, rayDirWorld, wc, std::max(wr, 1e-4), t)) {
                ActiveSymmetryOccurrence symOcc{};
                EntityId pickId = occ.ownerId;
                if (occ.isSymmetryOccurrence && occ.symmetrySourceId.isValid()) {
                    pickId             = occ.symmetrySourceId;
                    symOcc.sourceId    = occ.symmetrySourceId;
                    symOcc.ownerId     = occ.ownerId;
                    symOcc.sourceToOcc = occ.sourceToOccurrence;
                    symOcc.active      = true;
                }
                const bool transp = isMatTransparent(occ.materialId, occ.matType, occ.colorRgba8);
                cands.push_back({pickId, oi + 1u, occ.meshIndex, occ.world, t, transp, symOcc});
            }
        }
    } else {
        for (u32 i = 0; i < n; ++i) {
            if (!scene.isSlotVisibleEffective(i)) continue;
            if (mIdxs[i] == kInvalidU32) continue;
            const Mat4d placedW = scene.placedEntityWorld(ids[i], worlds[i]);
            const BoundingSphere4f& ls = spheres[i];
            const Vec3d wc = placedW.transformPoint({ls.x, ls.y, ls.z});
            const f64 wr = static_cast<f64>(ls.r) * placedW.maxAxisScale();
            f64 t = 0.0;
            if (intersectRaySphere(rayOriginWorld, rayDirWorld, wc, std::max(wr, 1e-4), t)) {
                const bool transp = isMatTransparent(matIds[i], matTypes[i], colors[i]);
                cands.push_back({ids[i], i + 1u, mIdxs[i], placedW, t, transp, {}});
            }
        }
    }

    std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
        return a.sphereT < b.sphereT;
    });

    struct LayerHit {
        EntityId                 id;
        u32                      occKey;
        f64                      distance;
        bool                     transparent;
        ActiveSymmetryOccurrence symOcc{};
    };
    std::vector<LayerHit> hits;
    hits.reserve(std::min<size_t>(cands.size(), maxResults));

    // Exact narrow-phase ray-triangle test across all nearby candidates (AABB broad-phase, zero 300k tri cap!)
    const size_t limit = std::min<size_t>(cands.size(), 512);
    for (size_t k = 0; k < limit; ++k) {
        const u32 mIdx = cands[k].meshIndex;
        if (mIdx >= meshes.size()) {
            hits.push_back({cands[k].id, cands[k].occKey, cands[k].sphereT, cands[k].transparent, cands[k].symOcc});
            continue;
        }
        const CanonicalMesh& cm = meshes[mIdx];
        if (cm.positions.empty() || cm.indices.size() < 3) continue;
        const Mat4d invW = Mat4d::inverseAffine(cands[k].world);
        bool invFinite = true;
        for (f64 v : invW.m) {
            if (!std::isfinite(v)) { invFinite = false; break; }
        }
        if (!invFinite) continue;
        const Vec3d roL  = invW.transformPoint(rayOriginWorld);
        const Vec3d rdL  = invW.transformVector(rayDirWorld);
        const f64 rdLen  = length(rdL);
        if (!std::isfinite(rdLen) || rdLen <= 1e-30) continue;
        const Vec3d rdUnit = rdL * (1.0 / rdLen);

        if (!intersectRayAabbLocal(roL, rdUnit, cm.bounds)) continue;

        f64 bestLocalT = 1e30;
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
            if (intersectRayTriangle(roL, rdUnit, {p0.x, p0.y, p0.z}, {p1.x, p1.y, p1.z}, {p2.x, p2.y, p2.z}, hitT)) {
                if (hitT < bestLocalT) {
                    bestLocalT = hitT;
                    anyTri = true;
                }
            }
        }
        if (anyTri) {
            const Vec3d hitWorld = cands[k].world.transformPoint(roL + rdUnit * bestLocalT);
            const f64 worldT = dot(hitWorld - rayOriginWorld, rayDirWorld);
            if (worldT > 0.0) hits.push_back({cands[k].id, cands[k].occKey, worldT, cands[k].transparent, cands[k].symOcc});
        }
    }

    std::sort(hits.begin(), hits.end(), [](const LayerHit& a, const LayerHit& b) {
        if (std::abs(a.distance - b.distance) > 1e-5) return a.distance < b.distance;
        // At equal depth, prefer opaque layer first, then stable occurrence key
        if (a.transparent != b.transparent) return !a.transparent;
        return a.occKey < b.occKey;
    });

    // Deduplicate identical occurrence hits (preserving distinct Symmetry/Cloner occurrences at different depths!)
    std::vector<RayPickHit> uniqueHits;
    uniqueHits.reserve(std::min<size_t>(hits.size(), maxResults));
    for (const auto& h : hits) {
        if (uniqueHits.size() >= maxResults) break;
        const bool dupSameDepth = std::find_if(uniqueHits.begin(), uniqueHits.end(), [&](const RayPickHit& u) {
            return u.id == h.id &&
                   u.symOcc.active == h.symOcc.active &&
                   std::abs(u.distance - h.distance) <= 1e-4;
        }) != uniqueHits.end();
        if (!dupSameDepth) {
            uniqueHits.push_back({h.id, h.distance, h.symOcc});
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
        scene.documentGeneration() == lastDocumentGen_;

    const bool selectionSame =
        hasLastClick_ &&
        (curSelection == lastSelection_ ||
         (lastReturned_.id.isValid() && curSelection.size() == 1 && curSelection[0] == lastReturned_.id));

    const f32 dx = mouseX - lastX_;
    const f32 dy = mouseY - lastY_;
    const bool sameSpot =
        allowCycle &&
        hasLastClick_ &&
        cameraSame &&
        sceneSame &&
        selectionSame &&
        (dx * dx + dy * dy <= 64.0f);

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
        lastDocumentGen_   = scene.documentGeneration();
        lastSelection_     = curSelection;
    };

    const StackEntry frontEntry{gpuFrontHit, gpuFrontSymOcc};

    if (sameSpot) {
        // Keep initial click anchor (lastX_, lastY_) intact while building stacked hits!
        saveContext();
        stack_.clear();
        stackIndex_ = 0;

        Vec3d ro{}, rd{};
        cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, ro, rd);
        const auto all = rayPickAllEntities(scene, meshes, ro, rd, 32);
        for (const auto& h : all) stack_.push_back({h.id, h.symOcc});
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
            if (stack_.empty()) stack_.push_back(frontEntry);
            lastReturned_ = frontEntry;
            if (outSymOcc) *outSymOcc = frontEntry.symOcc;
            return gpuFrontHit;
        }
        hasLastClick_ = false;
        lastReturned_ = {};
        return EntityId::invalid();
    }

    // Fresh spot (or invalidated by camera / scene / selection change): restart stack at new anchor
    stack_.clear();
    stackIndex_ = 0;
    if (gpuFrontHit.isValid() && scene.isAlive(gpuFrontHit)) {
        lastX_        = mouseX;
        lastY_        = mouseY;
        hasLastClick_ = true;
        saveContext();
        stack_.push_back(frontEntry);
        lastReturned_ = frontEntry;
        if (outSymOcc) *outSymOcc = frontEntry.symOcc;
        return gpuFrontHit;
    }
    hasLastClick_ = false;
    lastSelection_.clear();
    lastReturned_ = {};
    return EntityId::invalid();
}

bool parseFiniteExpression(std::string_view input, f64& outValue) {
    return frame::parseFiniteExpression(input, outValue);
}

} // namespace frame::editor
