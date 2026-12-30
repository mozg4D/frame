#include "editor/transform_gizmo.hpp"
#include "editor/component_selection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace frame::editor {

namespace {

using gizmo_math::ProjectedGizmoShape;
using gizmo_math::axisIndexForPart;
using gizmo_math::basisAxis;
using gizmo_math::isMovePart;
using gizmo_math::isRotatePart;
using gizmo_math::isScalePart;
using gizmo_math::kGizmoArmDip;
using gizmo_math::packHexRgb;

struct CamProjectAdapter {
    const ViewportCamera* cam   = nullptr;
    u32                   viewW = 1;
    u32                   viewH = 1;
    static bool fn(const void* user, Vec3d worldPt, Vec2f& outPx) {
        const auto* self = static_cast<const CamProjectAdapter*>(user);
        return self->cam->projectWorldToScreen(worldPt, self->viewW, self->viewH, outPx);
    }
    gizmo_math::GizmoProjectCallback callback() const noexcept { return {&CamProjectAdapter::fn, this}; }
};

GizmoFlatPlane flatPlaneForViewKind(ViewKind k) noexcept {
    switch (k) {
    case ViewKind::Top:   return GizmoFlatPlane::XZ;
    case ViewKind::Right: return GizmoFlatPlane::XY;
    case ViewKind::Front: return GizmoFlatPlane::YZ;
    default:              return GizmoFlatPlane::None;
    }
}

void buildProjectedFrameGizmoShapes(Vec3d pivotWorld,
                                    const Mat4d& basis,
                                    const std::array<f64, 3>& signs,
                                    bool allowScale,
                                    bool allowRotate,
                                    bool isObjectSpace,
                                    const ViewportCamera& cam,
                                    u32 viewW,
                                    u32 viewH,
                                    f32 uiScale,
                                    std::vector<ProjectedGizmoShape>& outShapes) {
    const CamProjectAdapter proj{&cam, viewW, viewH};
    const Vec3f cf = cam.forward();
    gizmo_math::buildProjectedGizmoShapes(
        pivotWorld, basis, signs, allowScale, allowRotate,
        cam.isOrtho(), isObjectSpace, flatPlaneForViewKind(cam.viewKind()),
        Vec3d{cf.x, cf.y, cf.z}, cam.worldPerPixelAt(pivotWorld, viewH), uiScale,
        proj.callback(), outShapes);
}

} // namespace

GizmoPart TransformGizmo::resolveViewDragPart(bool allowScale, bool allowRotate) const {
    comp_sel::GizmoEligibilityInput in{};
    in.mode                 = (!allowScale && !allowRotate) ? comp_sel::Mode::Vertex : comp_sel::Mode::Object;
    in.scope                = (!allowScale && !allowRotate) ? comp_sel::Scope::Components : comp_sel::Scope::Objects;
    in.pivotEdit            = pivotEdit_;
    in.hasBounds            = true;
    in.boundsDegenerate     = !allowScale && (!allowRotate || pivotEdit_);
    in.selectedControlCount = (!allowScale && (!allowRotate || pivotEdit_)) ? 1u : 2u;
    in.lastGizmoOp          = (lastGizmoOp_ == GizmoOp::Rotate) ? 1u
                            : (lastGizmoOp_ == GizmoOp::Scale ? 2u : 0u);
    const comp_sel::GizmoEligibility el = comp_sel::evaluateGizmoEligibility(in);
    if (el.resolvedViewDragOp == 1u && allowRotate) return GizmoPart::RotateScreen;
    if (el.resolvedViewDragOp == 2u && allowScale)  return GizmoPart::ScaleUniform;
    return GizmoPart::MoveScreen;
}

void TransformGizmo::onPivotKeyDown(f64 nowSec) {
    pivotKey_.onKeyDown(pivotEdit_, nowSec);
}

void TransformGizmo::onPivotKeyUp(f64 nowSec) {
    pivotKey_.onKeyUp(pivotEdit_, dragging_, nowSec);
}

void TransformGizmo::onFocusLost() {
    pivotKey_.onFocusLost(pivotEdit_);
}

void TransformGizmo::finishPivotGestureIfPending() {
    pivotKey_.onDragFinish(pivotEdit_);
}

bool TransformGizmo::isActiveViewMatch(const ViewportCamera& cam, u32 viewW, u32 viewH) const {
    return dragging_ && hasStartCam_ &&
           cam.viewKind() == startCam_.viewKind() &&
           viewW == startViewW_ && viewH == startViewH_ &&
           length(cam.positionWorld() - startCam_.positionWorld()) < 1e-5;
}

f64 TransformGizmo::computeSnapGuideStep(Vec3d pivot, const ViewportCamera& cam, u32 viewH) {
    return gizmo_math::computeSnapGuideStep(cam.worldPerPixelAt(pivot, viewH));
}

f64 TransformGizmo::computeOrthoGridMinorStep(const ViewportCamera& cam, u32 viewH, f32 dpiScale) {
    const f64 pixel = cam.worldPerPixelAt(cam.targetWorld(), std::max(viewH, 1u));
    return gizmo_math::computeOrthoGridMinorStep(pixel * static_cast<f64>(std::max(dpiScale, 0.5f)));
}

void TransformGizmo::recordOrthoQuantStep(const ViewportCamera& cam, u32 viewH, f32 dpiScale) {
    if (!cam.isOrtho() || viewH == 0) return;
    dpiScale_ = std::max(dpiScale, 0.5f);
    const f64 step = computeOrthoGridMinorStep(cam, viewH, dpiScale_);
    if (std::isfinite(step) && step > 0.0) {
        hasLastOrthoQuantStep_ = true;
    }
}

f64 TransformGizmo::computeQuantStep(const ViewportCamera& cam, u32 viewH, std::optional<Vec3d> pivotWorld) const {
    if (cam.isOrtho()) {
        return computeOrthoGridMinorStep(cam, viewH, dpiScale_);
    }
    const Vec3d refPivot = pivotWorld.value_or(dragging_ ? startPivotWorld_ : cam.targetWorld());
    const f64 dist = length(refPivot - cam.positionWorld());
    const f64 hCss = static_cast<f64>(std::max(viewH, 1u)) / static_cast<f64>(std::max(dpiScale_, 0.5f));
    return gizmo_math::computePerspQuantStep(dist, static_cast<f64>(cam.fovYRad()), hCss);
}

f64 TransformGizmo::computeAdaptiveStep(const ViewportCamera& cam) {
    if (cam.isOrtho()) {
        return gizmo_math::computeOrthoGridMinorStep(cam.orthoHalfHeight() * 2.0 / 720.0);
    }
    return 0.001; // 1 displayed unit (mm default)
}

Vec3d TransformGizmo::orthographicGridCandidate(Vec3d pivotWorld,
                                                std::span<const Vec3d> axes,
                                                Vec3d target,
                                                f64 step,
                                                const ViewportCamera& cam,
                                                u32 viewW,
                                                u32 viewH) {
    const CamProjectAdapter proj{&cam, viewW, viewH};
    return gizmo_math::orthographicGridCandidate(
        pivotWorld, axes, target, step,
        Vec3d{cam.right().x, cam.right().y, cam.right().z},
        Vec3d{cam.up().x, cam.up().y, cam.up().z},
        proj.callback());
}

bool TransformGizmo::intersectRayPlane(Vec3d rayOrigin, Vec3d rayDir, Vec3d planePt, Vec3d planeNormal, Vec3d& outHit, bool requireFront) {
    return gizmo_math::intersectRayPlane(rayOrigin, rayDir, planePt, planeNormal, outHit, requireFront);
}

std::array<f64, 3> TransformGizmo::computeReflectionSigns(Vec3d pivotWorld, const Mat4d& basis, const ViewportCamera& cam) const {
    const bool mode3D = !cam.isOrtho() || coordSpace_ == CoordSpace::Object;
    const Vec3f cf = cam.forward();
    return gizmo_math::computeReflectionSigns(
        mode3D, cam.isOrtho(), cam.positionWorld(), Vec3d{cf.x, cf.y, cf.z}, pivotWorld, basis);
}

bool TransformGizmo::computeFrame(const SceneStore& scene, Vec3d& outPivotWorld, Mat4d& outBasis) const {
    if (scene.selectedCount() == 0) {
        cachedFrameValid_ = false;
        return false;
    }

    const EntityId primary = scene.selectedEntity();
    if (!primary.isValid() || !scene.isAlive(primary)) {
        cachedFrameValid_ = false;
        return false;
    }

    const auto& symOcc = scene.activeSymmetryOccurrence();
    const u64 selRev    = scene.selectionRevision();
    const u64 structRev = scene.structureRevision();
    const u64 transRev  = scene.transformRevision();
    if (cachedFrameValid_ &&
        cachedFrameSelRev_    == selRev &&
        cachedFrameStructRev_ == structRev &&
        cachedFrameTransRev_  == transRev &&
        cachedFrameSpace_     == coordSpace_ &&
        cachedFramePivotEdit_ == pivotEdit_ &&
        cachedFrameSelCount_  == scene.selectedCount() &&
        cachedFramePrimary_   == primary &&
        cachedFrameSymActive_ == symOcc.active &&
        cachedFrameSymSource_ == symOcc.sourceId) {
        outPivotWorld = cachedFramePivot_;
        outBasis      = cachedFrameBasis_;
        return true;
    }

    const u32 pSlot = scene.toDense(primary);
    Mat4d primaryWorld = scene.worldTransforms()[pSlot];
    if (scene.selectedCount() == 1 && symOcc.active && symOcc.sourceId == primary) {
        primaryWorld = Mat4d::mulAffine(symOcc.sourceToOcc, primaryWorld);
    }
    const Mat4d& primaryPivot = scene.localPivots()[pSlot];
    const Mat4d primaryPivotWorld = Mat4d::mulAffine(primaryWorld, primaryPivot);

    if (scene.selectedCount() == 1) {
        outPivotWorld = primaryPivotWorld.translationVec();
    } else {
        // Frame contract (index.html selectionFrame): multi-selection gizmo anchors at union world AABB center!
        const auto& roots   = scene.selectedTransformRootsCached();
        const auto& worlds  = scene.worldTransforms();
        const auto& pivots  = scene.localPivots();
        const auto& spheres = scene.localSpheres();
        const auto& mIdxs   = scene.meshIndices();
        const auto* cMeshes = scene.canonicalMeshesPtr();
        Vec3d bMin{1e30, 1e30, 1e30};
        Vec3d bMax{-1e30, -1e30, -1e30};
        bool anyBound = false;
        auto pushPt = [&](Vec3d p) {
            bMin.x = std::min(bMin.x, p.x); bMin.y = std::min(bMin.y, p.y); bMin.z = std::min(bMin.z, p.z);
            bMax.x = std::max(bMax.x, p.x); bMax.y = std::max(bMax.y, p.y); bMax.z = std::max(bMax.z, p.z);
            anyBound = true;
        };
        if (roots.size() <= 64u) {
            std::vector<EntityId> stack;
            for (EntityId id : roots) {
                stack.clear();
                stack.push_back(id);
                while (!stack.empty()) {
                    const EntityId desc = stack.back();
                    stack.pop_back();
                    if (!scene.isAlive(desc)) continue;
                    const u32 ds = scene.toDense(desc);
                    const Mat4d& w = worlds[ds];
                    const u32 mi = mIdxs[ds];
                    if (cMeshes && mi < cMeshes->size() && !(*cMeshes)[mi].positions.empty()) {
                        const Mat4d mw = scene.placedEntityWorld(desc, w);
                        const Aabb3f& b = (*cMeshes)[mi].bounds;
                        for (int c = 0; c < 8; ++c) {
                            pushPt(mw.transformPoint({
                                (c & 1) ? b.max.x : b.min.x,
                                (c & 2) ? b.max.y : b.min.y,
                                (c & 4) ? b.max.z : b.min.z
                            }));
                        }
                    } else if (const auto* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                        for (const auto& v : sd->cage.vertices) pushPt(w.transformPoint(v.pos));
                    } else {
                        const BoundingSphere4f& ls = spheres[ds];
                        if (mi != kInvalidU32 && ls.r > 1e-6f) {
                            const Mat4d mw = scene.placedEntityWorld(desc, w);
                            const Vec3d wc = mw.transformPoint({ls.x, ls.y, ls.z});
                            const f64 wr = static_cast<f64>(ls.r) * mw.maxAxisScale();
                            pushPt({wc.x - wr, wc.y - wr, wc.z - wr});
                            pushPt({wc.x + wr, wc.y + wr, wc.z + wr});
                        }
                    }
                    if (scene.kinds()[ds] != EntityKind::Cloner) {
                        for (EntityId child : scene.childrenOf(desc)) {
                            stack.push_back(child);
                        }
                    }
                }
            }
        } else {
            // O(N) fast union over world spheres for huge selections (e.g. 500k Ctrl+A!)
            for (EntityId id : roots) {
                const u32 s = scene.toDense(id);
                const Mat4d& w = worlds[s];
                const BoundingSphere4f& ls = spheres[s];
                if (mIdxs[s] != kInvalidU32 && ls.r > 1e-6f) {
                    const Mat4d mw = scene.placedEntityWorld(id, w);
                    const Vec3d wc = mw.transformPoint({ls.x, ls.y, ls.z});
                    const f64 wr = static_cast<f64>(ls.r) * mw.maxAxisScale();
                    pushPt({wc.x - wr, wc.y - wr, wc.z - wr});
                    pushPt({wc.x + wr, wc.y + wr, wc.z + wr});
                } else {
                    pushPt(Mat4d::mulAffine(w, pivots[s]).translationVec());
                }
            }
        }
        if (anyBound) {
            outPivotWorld = (bMin + bMax) * 0.5;
        } else if (!roots.empty()) {
            Vec3d sum{0.0, 0.0, 0.0};
            for (EntityId id : roots) {
                const u32 s = scene.toDense(id);
                sum = sum + Mat4d::mulAffine(worlds[s], pivots[s]).translationVec();
            }
            outPivotWorld = sum * (1.0 / static_cast<f64>(roots.size()));
        } else {
            outPivotWorld = primaryPivotWorld.translationVec();
        }
    }

    if (coordSpace_ == CoordSpace::Object) {
        outBasis = Mat4d::polarDecomposeBasis(primaryPivotWorld);
    } else {
        outBasis = Mat4d::identity();
    }

    cachedFrameSelRev_    = selRev;
    cachedFrameStructRev_ = structRev;
    cachedFrameTransRev_  = transRev;
    cachedFrameSpace_     = coordSpace_;
    cachedFramePivotEdit_ = pivotEdit_;
    cachedFrameSelCount_  = scene.selectedCount();
    cachedFramePrimary_   = primary;
    cachedFrameSymActive_ = symOcc.active;
    cachedFrameSymSource_ = symOcc.sourceId;
    cachedFramePivot_     = outPivotWorld;
    cachedFrameBasis_     = outBasis;
    cachedFrameValid_     = true;
    return true;
}

GizmoPart TransformGizmo::hitTestFrame(Vec3d pivotWorld,
                                       const Mat4d& basis,
                                       bool allowScale,
                                       bool allowRotate,
                                       const ViewportCamera& cam,
                                       u32 viewW,
                                       u32 viewH,
                                       f32 uiScale,
                                       f32 mouseX,
                                       f32 mouseY) {
    if (dragging_) return activePart_;

    const auto signs = computeReflectionSigns(pivotWorld, basis, cam);
    std::vector<ProjectedGizmoShape> shapes;
    buildProjectedFrameGizmoShapes(pivotWorld, basis, signs, allowScale, allowRotate,
                                   coordSpace_ == CoordSpace::Object, cam, viewW, viewH, uiScale, shapes);

    const GizmoPart hit = gizmo_math::hitTestShapes2D(shapes, mouseX, mouseY);
    hoveredPart_ = hit;
    return hit;
}

GizmoPart TransformGizmo::hitTest(const SceneStore& scene,
                                  const ViewportCamera& cam,
                                  u32 viewW,
                                  u32 viewH,
                                  f32 uiScale,
                                  f32 mouseX,
                                  f32 mouseY) {
    Vec3d pivotWorld{};
    Mat4d basis = Mat4d::identity();
    if (!computeFrame(scene, pivotWorld, basis)) {
        hoveredPart_ = GizmoPart::None;
        return GizmoPart::None;
    }
    return hitTestFrame(pivotWorld, basis, !pivotEdit_, true, cam, viewW, viewH, uiScale, mouseX, mouseY);
}

bool TransformGizmo::findSnapVertexWorld(const SceneStore& scene,
                                         std::span<const CanonicalMesh> meshes,
                                         const ViewportCamera& cam,
                                         u32 viewW,
                                         u32 viewH,
                                         f32 mouseX,
                                         f32 mouseY,
                                         Vec3d& outWorldPos,
                                         f32 uiScale,
                                         bool checkOcclusion) const {
    const f32 snapRadPx = 10.0f * std::max(uiScale, 0.5f);
    const f32 snapRadSq = snapRadPx * snapRadPx;

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, rayO, rayD);
    const Vec3d camEye = cam.positionWorld();
    const Vec3f cfF    = cam.forward();
    const Vec3d camFwd{cfF.x, cfF.y, cfF.z};
    const bool  isOrtho = cam.isOrtho();

    const u32 n = scene.count();
    const auto& ids      = scene.entityIds();
    const auto& flags    = scene.flags();
    const auto& kinds    = scene.kinds();
    const auto& mIdxs    = scene.meshIndices();
    const auto& worlds   = scene.worldTransforms();
    const auto& sphs     = scene.localSpheres();
    const auto& matIds   = scene.materialIds();
    const auto& matTypes = scene.matTypes();
    const auto& colors   = scene.colors();

    auto isMatOpaque = [&](u32 matId, u8 matType, u32 rgba8) -> bool {
        if (matId < scene.materials().size()) {
            const auto& m = scene.materials()[matId];
            if (m.opac > 0.5 || m.alphaMode == 3u) return false;
        }
        return matType != 1u && ((rgba8 >> 24u) & 0xFFu) >= 254u;
    };

    struct SnapMeshCand {
        u32   stableId  = 0;
        u32   entityRaw = 0;
        u32   meshIdx   = kInvalidU32;
        Mat4d world     = Mat4d::identity();
        Mat4d invWorld  = Mat4d::identity();
        f64   nearT     = 0.0;
        bool  opaque    = true;
    };
    std::vector<SnapMeshCand> meshCands;
    meshCands.reserve(32);

    // Fast ray-cone bounding-sphere broad-phase over ALL entities (no 4096 cap!)
    auto sphereHitsCone = [&](Vec3d sc, f64 wr, f64& outNearT) -> bool {
        const Vec3d rel = sc - rayO;
        const f64 proj  = dot(rel, rayD);
        if (!isOrtho && proj + wr < 0.0) return false;
        const f64 perpSq = std::max(0.0, dot(rel, rel) - proj * proj);
        const f64 wpp    = cam.worldPerPixelAt(sc, viewH);
        const f64 rad    = wr + wpp * static_cast<f64>(snapRadPx + 18.0f);
        if (perpSq > rad * rad) return false;
        outNearT = proj - wr;
        return true;
    };

    struct SnapCandidateVert {
        Vec3d wp{};
        f32   d2       = 1e30f;
        f32   vDepth   = 1e30f;
        u32   entityId = 0;
        u32   vertIdx  = 0;
    };
    std::vector<SnapCandidateVert> hitVerts;
    hitVerts.reserve(64);

    auto considerWorldPt = [&](Vec3d wp, u32 stableId, u32 vertIdx) {
        Vec2f vPx{};
        f32 vDepth = 0.0f;
        if (!cam.projectWorldToScreen(wp, viewW, viewH, vPx, &vDepth)) return;
        const f32 dx = vPx.x - mouseX;
        const f32 dy = vPx.y - mouseY;
        const f32 d2 = dx * dx + dy * dy;
        if (d2 <= snapRadSq) {
            hitVerts.push_back({wp, d2, vDepth, stableId, vertIdx});
        }
    };

    std::unordered_set<u32> movingEntityRaws;
    if (!componentDrag_ && !splineDrag_) {
        for (const auto& sn : snapshots_) movingEntityRaws.insert(sn.id.raw);
    } else if (splineDrag_ && compOwnerId_.isValid()) {
        for (EntityId p = scene.parentOf(compOwnerId_); p.isValid() && scene.isAlive(p); p = scene.parentOf(p)) {
            const EntityKind pk = scene.kinds()[scene.toDense(p)];
            if (pk == EntityKind::SplinePatch || pk == EntityKind::Extrude ||
                pk == EntityKind::Lathe || pk == EntityKind::Sweep ||
                pk == EntityKind::Cloner || pk == EntityKind::Symmetry) {
                movingEntityRaws.insert(p.raw);
            }
        }
    }
    auto isEntityMovingOrOwned = [&](EntityId eid, u32 slot) -> bool {
        if (!componentDrag_ && !splineDrag_) {
            if ((flags[slot] & kEntitySelected) != 0u) return true;
            for (EntityId p = eid; p.isValid() && scene.isAlive(p); p = scene.parentOf(p)) {
                if (movingEntityRaws.contains(p.raw)) return true;
                const u32 ps = scene.toDense(p);
                if (ps < n && (flags[ps] & kEntitySelected) != 0u) return true;
            }
        } else if (splineDrag_) {
            if (movingEntityRaws.contains(eid.raw)) return true;
            if (kinds[slot] == EntityKind::SplinePatch) {
                for (EntityId p = compOwnerId_; p.isValid() && scene.isAlive(p); p = scene.parentOf(p)) {
                    if (p == eid) return true;
                }
            }
        }
        return false;
    };
    auto isSplineConsumedHidden = [&](EntityId eid, u32 slot) -> bool {
        if (splineDrag_ && eid == compOwnerId_) return false;
        if ((flags[slot] & kEntitySelected) != 0u) return false;
        if (kinds[slot] != EntityKind::Spline && kinds[slot] != EntityKind::ParamSpline) return false;
        const EntityId p = scene.parentOf(eid);
        if (!p.isValid() || !scene.isAlive(p)) return false;
        const u32 ps = scene.toDense(p);
        if (ps >= n) return false;
        const EntityKind pk = kinds[ps];
        if ((pk == EntityKind::SplinePatch || pk == EntityKind::Extrude ||
             pk == EntityKind::Lathe || pk == EntityKind::Sweep) &&
            (flags[ps] & kEntityEnabled) != 0u) {
            const u32 pmi = mIdxs[ps];
            if (pmi != kInvalidU32 && pmi < meshes.size() && !meshes[pmi].positions.empty()) {
                return true;
            }
        }
        return false;
    };

    for (u32 i = 0; i < n; ++i) {
        if (!scene.isSlotVisibleEffective(i)) continue;
        // Skip selected/moving objects and their descendants (and active SplinePatch surface during spline drag!)
        if (isEntityMovingOrOwned(ids[i], i)) continue;

        const Mat4d& w = worlds[i];

        // 1. Snap to visible spline cage vertices (Spline / ParamSpline / SplinePatch)
        if ((kinds[i] == EntityKind::Spline || kinds[i] == EntityKind::ParamSpline || kinds[i] == EntityKind::SplinePatch) &&
            !isSplineConsumedHidden(ids[i], i)) {
            if (const auto* sd = scene.splineData(ids[i])) {
                const bool sameSpline = splineDrag_ && (ids[i] == compOwnerId_);
                for (size_t vi = 0; vi < sd->cage.vertices.size(); ++vi) {
                    if (sameSpline && splineExcludedVerts_.contains(static_cast<u32>(vi))) continue;
                    considerWorldPt(w.transformPoint(sd->cage.vertices[vi].pos), ids[i].raw, static_cast<u32>(vi));
                }
            }
        }

        // 2. Broad-phase visible mesh spheres against cursor snap cone
        if (meshes.empty()) continue;
        const u32 mi = mIdxs[i];
        if (mi == kInvalidU32 || mi >= meshes.size() || meshes[mi].positions.empty()) continue;
        const Mat4d mw = scene.placedEntityWorld(ids[i], w);
        const Vec3d sc = mw.transformPoint({sphs[i].x, sphs[i].y, sphs[i].z});
        const f64   wr = std::max<f64>(static_cast<f64>(sphs[i].r) * mw.maxAxisScale(), 1e-4);
        f64 nearT = 0.0;
        if (!sphereHitsCone(sc, wr, nearT)) continue;
        meshCands.push_back({ids[i].raw, ids[i].raw, mi, mw, Mat4d::inverseAffine(mw), nearT, isMatOpaque(matIds[i], matTypes[i], colors[i])});
    }

    // 3. Also broad-phase ALL generator occurrences (Instance / Symmetry / Cloner — zero 4096 cap!)
    if (!meshes.empty() && scene.hasActiveGenerators() && !scene.lastEvaluatedOccurrences().empty()) {
        const auto& occs = scene.lastEvaluatedOccurrences();
        for (size_t oi = 0; oi < occs.size(); ++oi) {
            const auto& occ = occs[oi];
            if ((occ.flags & kEntityVisible) == 0 || occ.meshIndex >= meshes.size()) continue;
            if (!componentDrag_ && !splineDrag_ && (occ.flags & kEntitySelected) != 0) continue;
            if (occ.ownerId.isValid() && scene.isAlive(occ.ownerId)) {
                const u32 os = scene.toDense(occ.ownerId);
                if (os < n && isEntityMovingOrOwned(occ.ownerId, os)) continue;
            }
            if (meshes[occ.meshIndex].positions.empty()) continue;
            const Vec3d sc = occ.world.transformPoint({occ.localSphere.x, occ.localSphere.y, occ.localSphere.z});
            const f64   wr = std::max<f64>(static_cast<f64>(occ.localSphere.r) * occ.world.maxAxisScale(), 1e-4);
            f64 nearT = 0.0;
            if (!sphereHitsCone(sc, wr, nearT)) continue;
            const u32 sid = (occ.ownerId.raw ^ (static_cast<u32>(oi + 1u) * 2654435761u));
            meshCands.push_back({sid, occ.ownerId.raw, occ.meshIndex, occ.world, Mat4d::inverseAffine(occ.world), nearT,
                                 isMatOpaque(occ.materialId, occ.matType, occ.colorRgba8)});
        }
    }

    // Sort candidate meshes nearest-first and collect ALL vertices within snapRadPx (excluding moving component vertices!)
    std::sort(meshCands.begin(), meshCands.end(), [](const SnapMeshCand& a, const SnapMeshCand& b) {
        return a.nearT < b.nearT;
    });
    const size_t maxCandMeshes = std::min<size_t>(meshCands.size(), 64u);
    for (size_t ci = 0; ci < maxCandMeshes; ++ci) {
        const auto& c = meshCands[ci];
        const bool sameCompMesh = componentDrag_ && (c.entityRaw == compOwnerId_.raw);
        const CanonicalMesh& m = meshes[c.meshIdx];
        for (size_t vi = 0; vi < m.positions.size(); ++vi) {
            if (sameCompMesh && compExcludedVerts_.contains(static_cast<u32>(vi))) continue;
            const Vec3f& lp = m.positions[vi];
            considerWorldPt(c.world.transformPoint({lp.x, lp.y, lp.z}), c.stableId, static_cast<u32>(vi));
        }
    }

    if (hitVerts.empty()) return false;

    // Sort candidate vertices by Frame contract: screen distance -> depth -> stable entity/vertex ID
    std::sort(hitVerts.begin(), hitVerts.end(), [](const SnapCandidateVert& a, const SnapCandidateVert& b) {
        if (std::abs(a.d2 - b.d2) > 0.25f) return a.d2 < b.d2;
        if (std::abs(a.vDepth - b.vDepth) > 1e-4f) return a.vDepth < b.vDepth;
        if (a.entityId != b.entityId) return a.entityId < b.entityId;
        return a.vertIdx < b.vertIdx;
    });

    // Exact ray-triangle occlusion check so vertex snap never grabs vertices occluded behind solid opaque walls!
    auto rayTriangleHit = [](Vec3d ro, Vec3d rd, Vec3d a, Vec3d b, Vec3d c, f64 maxT) -> bool {
        const Vec3d e1 = b - a;
        const Vec3d e2 = c - a;
        const Vec3d p  = cross(rd, e2);
        const f64 det  = dot(e1, p);
        if (std::abs(det) < 1e-12) return false;
        const f64 invD = 1.0 / det;
        const Vec3d t  = ro - a;
        const f64 u    = dot(t, p) * invD;
        if (u < -1e-6 || u > 1.0 + 1e-6) return false;
        const Vec3d q  = cross(t, e1);
        const f64 v    = dot(rd, q) * invD;
        if (v < -1e-6 || u + v > 1.0 + 1e-6) return false;
        const f64 hitT = dot(e2, q) * invD;
        return hitT > 1e-5 && hitT < maxT;
    };

    auto rayAabbLocal = [](Vec3d ro, Vec3d rd, const Aabb3f& b, f64 maxT) -> bool {
        f64 tMin = 0.0, tMax = maxT;
        const f64 bmin[3] = {b.min.x, b.min.y, b.min.z};
        const f64 bmax[3] = {b.max.x, b.max.y, b.max.z};
        const f64 o[3]    = {ro.x, ro.y, ro.z};
        const f64 d[3]    = {rd.x, rd.y, rd.z};
        for (int a = 0; a < 3; ++a) {
            if (std::abs(d[a]) < 1e-12) {
                if (o[a] < bmin[a] || o[a] > bmax[a]) return false;
            } else {
                const f64 inv = 1.0 / d[a];
                f64 t0 = (bmin[a] - o[a]) * inv;
                f64 t1 = (bmax[a] - o[a]) * inv;
                if (t0 > t1) std::swap(t0, t1);
                tMin = std::max(tMin, t0);
                tMax = std::min(tMax, t1);
                if (tMax < tMin) return false;
            }
        }
        return true;
    };

    auto isVertexOccluded = [&](const SnapCandidateVert& cand) -> bool {
        if (!checkOcclusion) return false;
        Vec3d ro{}, rd{};
        f64 distToVert = 0.0;
        if (isOrtho) {
            // Ortho ray starts well behind candidate along -camFwd
            const f64 back = std::max(cam.orthoHalfHeight() * 12.0, 1000.0);
            ro = cand.wp - camFwd * back;
            rd = camFwd;
            distToVert = back;
        } else {
            ro = camEye;
            const Vec3d seg = cand.wp - camEye;
            distToVert = length(seg);
            if (distToVert < 1e-5) return false;
            rd = seg * (1.0 / distToVert);
        }
        const f64 maxT = distToVert * (1.0 - 2e-3);
        for (size_t ci = 0; ci < maxCandMeshes; ++ci) {
            const auto& oc = meshCands[ci];
            if (!oc.opaque) continue;
            if (!isOrtho && oc.nearT > distToVert) continue;
            const CanonicalMesh& m = meshes[oc.meshIdx];
            if (m.indices.size() < 3) continue;
            const Vec3d roL = oc.invWorld.transformPoint(ro);
            const Vec3d rdL = oc.invWorld.transformVector(rd);
            const f64 rdLen = length(rdL);
            if (rdLen < 1e-12) continue;
            const Vec3d rdUnit = rdL * (1.0 / rdLen);
            const f64 maxLocalT = maxT * rdLen;
            if (!rayAabbLocal(roL, rdUnit, m.bounds, maxLocalT)) continue;
            const bool sameCandMesh = (oc.stableId == cand.entityId);
            const bool sameCompMesh = componentDrag_ && (oc.entityRaw == compOwnerId_.raw);
            const size_t triCount = m.indices.size() / 3;
            for (size_t t = 0; t < triCount; ++t) {
                const u32 i0 = m.indices[t * 3 + 0];
                const u32 i1 = m.indices[t * 3 + 1];
                const u32 i2 = m.indices[t * 3 + 2];
                if (sameCandMesh && (i0 == cand.vertIdx || i1 == cand.vertIdx || i2 == cand.vertIdx)) continue;
                if (sameCompMesh && (compExcludedVerts_.contains(i0) || compExcludedVerts_.contains(i1) || compExcludedVerts_.contains(i2))) continue;
                const Vec3f& p0 = m.positions[i0];
                const Vec3f& p1 = m.positions[i1];
                const Vec3f& p2 = m.positions[i2];
                if (rayTriangleHit(roL, rdUnit, {p0.x, p0.y, p0.z}, {p1.x, p1.y, p1.z}, {p2.x, p2.y, p2.z}, maxLocalT)) {
                    return true;
                }
            }
        }
        return false;
    };

    // Return the first visible (non-occluded) highest-priority candidate!
    const size_t maxCheck = std::min<size_t>(hitVerts.size(), 512u);
    for (size_t i = 0; i < maxCheck; ++i) {
        if (!isVertexOccluded(hitVerts[i])) {
            outWorldPos = hitVerts[i].wp;
            return true;
        }
    }
    return false;
}

f64 TransformGizmo::computeRadialRotateStepDeg(f32 distFromPivotPx, f32 uiScale) {
    return gizmo_math::computeRadialRotateStepDeg(distFromPivotPx, uiScale);
}

void TransformGizmo::initDragRayAnchor(const ViewportCamera& cam,
                                       u32 viewW,
                                       u32 viewH,
                                       f32 mouseX,
                                       f32 mouseY,
                                       GizmoPart part,
                                       bool preserveLastOp,
                                       bool altSkew) {
    rotTrack_            = {};
    scaleTrack_          = {};
    lastRotateAngleDeg_  = 0.0;
    lastDragMousePx_     = {mouseX, mouseY};
    lastMoveDeltaWorld_  = {};
    lastValidWorldDelta_ = Mat4d::identity();
    lastStretchActive_   = false;
    lastStretchUniform_  = false;
    lastStretchFactor_   = 1.0;
    dragSkew_            = altSkew && !dragPivotEdit_ && gizmo_math::isAxisScalePart(part);

    if (!preserveLastOp && !dragSkew_) {
        if (isRotatePart(part)) lastGizmoOp_ = GizmoOp::Rotate;
        else if (isScalePart(part)) lastGizmoOp_ = GizmoOp::Scale;
        else lastGizmoOp_ = GizmoOp::Move;
    }

    const CamProjectAdapter proj{&cam, viewW, viewH};
    const Vec3f cf = cam.forward();
    const Vec3d camFwd = normalize(Vec3d{cf.x, cf.y, cf.z});
    const f64 wpp = cam.worldPerPixelAt(startPivotWorld_, std::max(viewH, 1u));

    if (isRotatePart(part)) {
        const Vec3d axisDir = (part == GizmoPart::RotateScreen)
                                  ? camFwd
                                  : normalize(basisAxis(startBasis_, axisIndexForPart(part)));
        gizmo_math::initRotateTracking(startPivotWorld_, axisDir, cam.isOrtho(),
                                       cam.positionWorld(), camFwd, wpp,
                                       mouseX, mouseY, proj.callback(), rotTrack_);
        return;
    }

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, rayO, rayD);
    const Vec3d viewAxis = -camFwd;
    const bool perspFront = !cam.isOrtho();

    switch (part) {
    case GizmoPart::MoveX:
    case GizmoPart::MoveY:
    case GizmoPart::MoveZ:
    case GizmoPart::ScaleX:
    case GizmoPart::ScaleY:
    case GizmoPart::ScaleZ: {
        const int ai = axisIndexForPart(part);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        if (dragSkew_) {
            const int otherIdx = gizmo_math::pickSkewOtherAxisIndex(
                startPivotWorld_, startBasis_, ai, wpp, startUiScale_, proj.callback());
            skewOtherAxis_ = basisAxis(startBasis_, otherIdx);
            const Vec3d cr = cross(axisDir, skewOtherAxis_);
            dragPlaneNormal_ = (length(cr) > 1e-9) ? normalize(cr) : viewAxis;
        } else {
            if (!gizmo_math::computeAxisDragPlaneNormal(axisDir, viewAxis, dragPlaneNormal_)) {
                dragPlaneNormal_ = viewAxis;
            }
        }
        if (!gizmo_math::intersectRayPlane(rayO, rayD, startPivotWorld_, dragPlaneNormal_, startPlaneHit_, perspFront)) {
            startPlaneHit_ = startPivotWorld_;
        }
        break;
    }
    case GizmoPart::PlaneXY:
    case GizmoPart::PlaneXZ:
    case GizmoPart::PlaneYZ: {
        const int normalAxis = (part == GizmoPart::PlaneXY) ? 2 : ((part == GizmoPart::PlaneXZ) ? 1 : 0);
        dragPlaneNormal_ = basisAxis(startBasis_, normalAxis);
        if (!gizmo_math::intersectRayPlane(rayO, rayD, startPivotWorld_, dragPlaneNormal_, startPlaneHit_, perspFront)) {
            startPlaneHit_ = startPivotWorld_;
        }
        break;
    }
    case GizmoPart::MoveScreen: {
        dragPlaneNormal_ = camFwd;
        if (!gizmo_math::intersectRayPlane(rayO, rayD, startPivotWorld_, dragPlaneNormal_, startPlaneHit_, perspFront)) {
            startPlaneHit_ = startPivotWorld_;
        }
        break;
    }
    default:
        dragPlaneNormal_ = viewAxis;
        startPlaneHit_   = startPivotWorld_;
        break;
    }
}

bool TransformGizmo::computeWorldDelta(const ViewportCamera& cam,
                                       u32 viewW,
                                       u32 viewH,
                                       f32 mouseX,
                                       f32 mouseY,
                                       bool useQuantize,
                                       bool useSnap,
                                       const SceneStore* sceneForSnap,
                                       std::span<const CanonicalMesh> meshesForSnap,
                                       Mat4d& outWorldDelta,
                                       f32 /*visibleSurfaceDepth*/,
                                       bool checkSnapOcclusion) {
    outWorldDelta       = Mat4d::identity();
    hasSnapTarget_      = false;
    lastStretchActive_  = false;
    lastStretchUniform_ = false;
    lastStretchFactor_  = 1.0;
    lastDragMousePx_    = {mouseX, mouseY};
    bool deltaValid     = false;

    const ViewportCamera& effCam = hasStartCam_ ? startCam_ : cam;
    const u32 effViewW = hasStartCam_ ? startViewW_ : viewW;
    const u32 effViewH = hasStartCam_ ? startViewH_ : viewH;
    const bool perspFront = !effCam.isOrtho();
    const CamProjectAdapter proj{&effCam, effViewW, effViewH};

    Vec3d rayO{}, rayD{};
    effCam.screenToWorldRay(mouseX, mouseY, effViewW, effViewH, rayO, rayD);

    const f64 qStep = computeQuantStep(effCam, effViewH, startPivotWorld_);
    const f64 gStep = effCam.isOrtho() ? qStep : computeSnapGuideStep(startPivotWorld_, effCam, effViewH);
    const f32 snapTolPx = gizmo_math::kSnapToleranceDip * std::max(startUiScale_, 0.5f);
    const Vec3d camRight{effCam.right().x, effCam.right().y, effCam.right().z};
    const Vec3d camUp{effCam.up().x, effCam.up().y, effCam.up().z};

    // Measure vertex snap ONLY around the projected Move target (never fall back to cursor position!).
    auto findMoveSnap = [&](Vec3d projTargetWorld) -> std::optional<Vec3d> {
        if (!useSnap || !sceneForSnap) return std::nullopt;
        Vec2f projPx{};
        if (!effCam.projectWorldToScreen(projTargetWorld, effViewW, effViewH, projPx)) return std::nullopt;
        Vec3d pt{};
        if (findSnapVertexWorld(*sceneForSnap, meshesForSnap, effCam, effViewW, effViewH,
                                projPx.x, projPx.y, pt, startUiScale_, checkSnapOcclusion)) {
            return pt;
        }
        return std::nullopt;
    };

    switch (activePart_) {
    case GizmoPart::MoveX:
    case GizmoPart::MoveY:
    case GizmoPart::MoveZ: {
        const int ai = axisIndexForPart(activePart_);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        Vec3d hit{};
        if (!gizmo_math::intersectRayPlane(rayO, rayD, startPivotWorld_, dragPlaneNormal_, hit, perspFront)) {
            outWorldDelta = lastValidWorldDelta_;
            deltaValid = moved_;
            break;
        }
        f64 dist = dot(hit - startPlaneHit_, axisDir);
        if (useQuantize) {
            dist = std::round(dist / qStep) * qStep;
        }
        Vec3d target = startPivotWorld_ + axisDir * dist;
        if (useSnap) {
            const std::array<Vec3d, 1> axes{axisDir};
            const auto res = gizmo_math::resolveMoveSnap(
                startPivotWorld_, axes, target, effCam.isOrtho(), false,
                gStep, snapTolPx, camRight, camUp, findMoveSnap(target), proj.callback());
            target = res.target;
            if (res.snapped) { hasSnapTarget_ = true; snapTargetWorld_ = target; }
        }
        lastMoveDeltaWorld_  = target - startPivotWorld_;
        outWorldDelta        = Mat4d::translation(lastMoveDeltaWorld_);
        lastValidWorldDelta_ = outWorldDelta;
        deltaValid = dot(lastMoveDeltaWorld_, lastMoveDeltaWorld_) > 1e-20;
        break;
    }
    case GizmoPart::PlaneXY:
    case GizmoPart::PlaneXZ:
    case GizmoPart::PlaneYZ: {
        const int normalAxis = (activePart_ == GizmoPart::PlaneXY) ? 2 : ((activePart_ == GizmoPart::PlaneXZ) ? 1 : 0);
        const int uIdx = (normalAxis + 1) % 3;
        const int vIdx = (normalAxis + 2) % 3;
        const Vec3d uAxis = basisAxis(startBasis_, uIdx) * frozenSigns_[uIdx];
        const Vec3d vAxis = basisAxis(startBasis_, vIdx) * frozenSigns_[vIdx];
        Vec3d hit{};
        if (gizmo_math::intersectRayPlane(rayO, rayD, startPivotWorld_, dragPlaneNormal_, hit, perspFront)) {
            Vec3d delta = hit - startPlaneHit_;
            if (useQuantize) {
                const f64 du = std::round(dot(delta, uAxis) / qStep) * qStep;
                const f64 dv = std::round(dot(delta, vAxis) / qStep) * qStep;
                delta = uAxis * du + vAxis * dv;
            }
            Vec3d target = startPivotWorld_ + delta;
            if (useSnap) {
                const std::array<Vec3d, 2> axes{uAxis, vAxis};
                const auto res = gizmo_math::resolveMoveSnap(
                    startPivotWorld_, axes, target, effCam.isOrtho(), false,
                    gStep, snapTolPx, camRight, camUp, findMoveSnap(target), proj.callback());
                target = res.target;
                if (res.snapped) { hasSnapTarget_ = true; snapTargetWorld_ = target; }
            }
            delta = target - startPivotWorld_;
            lastMoveDeltaWorld_  = delta;
            outWorldDelta        = Mat4d::translation(delta);
            lastValidWorldDelta_ = outWorldDelta;
            deltaValid = dot(delta, delta) > 1e-16;
        } else {
            outWorldDelta = lastValidWorldDelta_;
            deltaValid = moved_;
        }
        break;
    }
    case GizmoPart::MoveScreen: {
        const Vec3d scrR = normalize(camRight);
        const Vec3d scrU = normalize(camUp);
        Vec3d hit{};
        if (gizmo_math::intersectRayPlane(rayO, rayD, startPivotWorld_, dragPlaneNormal_, hit, perspFront)) {
            Vec3d delta = hit - startPlaneHit_;
            if (useQuantize) {
                const f64 dr = std::round(dot(delta, scrR) / qStep) * qStep;
                const f64 du = std::round(dot(delta, scrU) / qStep) * qStep;
                delta = scrR * dr + scrU * du;
            }
            Vec3d target = startPivotWorld_ + delta;
            if (useSnap) {
                const std::array<Vec3d, 2> axes{scrR, scrU};
                const auto res = gizmo_math::resolveMoveSnap(
                    startPivotWorld_, axes, target, effCam.isOrtho(), true,
                    gStep, snapTolPx, camRight, camUp, findMoveSnap(target), proj.callback());
                target = res.target;
                if (res.snapped) { hasSnapTarget_ = true; snapTargetWorld_ = target; }
            }
            delta = target - startPivotWorld_;
            lastMoveDeltaWorld_  = delta;
            outWorldDelta        = Mat4d::translation(delta);
            lastValidWorldDelta_ = outWorldDelta;
            deltaValid = dot(delta, delta) > 1e-16;
        } else {
            outWorldDelta = lastValidWorldDelta_;
            deltaValid = moved_;
        }
        break;
    }
    case GizmoPart::RotateScreen:
    case GizmoPart::RotateX:
    case GizmoPart::RotateY:
    case GizmoPart::RotateZ: {
        const Vec3f cf = effCam.forward();
        const Vec3d axisDir = (activePart_ == GizmoPart::RotateScreen)
                                  ? normalize(Vec3d{cf.x, cf.y, cf.z})
                                  : normalize(basisAxis(startBasis_, axisIndexForPart(activePart_)));
        Vec2f pivPx{mouseX + 120.0f * startUiScale_, mouseY};
        effCam.projectWorldToScreen(startPivotWorld_, effViewW, effViewH, pivPx);
        const f64 angle = gizmo_math::evalRotateAngleRad(
            rotTrack_, mouseX, mouseY, startUiScale_, useQuantize, pivPx);
        lastRotateAngleDeg_ = angle * (180.0 / kPiD);
        const Mat4d toP   = Mat4d::translation(startPivotWorld_);
        const Mat4d fromP = Mat4d::translation(-startPivotWorld_);
        outWorldDelta = Mat4d::mulAffine(toP, Mat4d::mulAffine(Mat4d::rotationAxisAngle(axisDir, angle), fromP));
        lastValidWorldDelta_ = outWorldDelta;
        deltaValid = std::abs(angle) > 1e-10;
        break;
    }
    case GizmoPart::ScaleX:
    case GizmoPart::ScaleY:
    case GizmoPart::ScaleZ: {
        const int ai = axisIndexForPart(activePart_);
        if (startScaleFlat_[ai] && !dragSkew_) {
            outWorldDelta = Mat4d::identity();
            deltaValid = false;
            break;
        }
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        Vec3d hit{};
        if (!gizmo_math::intersectRayPlane(rayO, rayD, startPivotWorld_, dragPlaneNormal_, hit, perspFront)) {
            outWorldDelta = lastValidWorldDelta_;
            deltaValid = moved_;
            break;
        }
        if (dragSkew_) {
            const auto sk = gizmo_math::evalSkewDelta(
                startPivotWorld_, axisDir, skewOtherAxis_, startPlaneHit_, hit,
                startScaleSize_[ai], useQuantize);
            outWorldDelta        = sk.worldDelta;
            lastValidWorldDelta_ = outWorldDelta;
            deltaValid           = sk.valid;
            break;
        }
        const f64 span = std::max(startScaleSpan_[ai], 1e-30);
        const f64 sizeExtent = std::max(startScaleSize_[ai], 1e-30);
        const f64 rate = sizeExtent / span;
        const auto sc = gizmo_math::evalAxisScaleDelta(
            startPivotWorld_, axisDir, startPlaneHit_, hit,
            sizeExtent, rate, startMinScale_[ai],
            useQuantize, useSnap, qStep, scaleTrack_);
        outWorldDelta        = sc.worldDelta;
        lastValidWorldDelta_ = outWorldDelta;
        lastStretchActive_   = true;
        lastStretchUniform_  = false;
        lastStretchAxis_     = basisAxis(startBasis_, ai);
        lastStretchFactor_   = sc.factor;
        deltaValid           = sc.valid;
        break;
    }
    case GizmoPart::ScaleUniform: {
        const f64 extent  = std::max({startScaleSize_[0], startScaleSize_[1], startScaleSize_[2], 1e-30});
        const f64 minSize = std::max({startMinScale_[0], startMinScale_[1], startMinScale_[2], 1e-20});
        const f64 wpp     = effCam.worldPerPixelAt(startPivotWorld_, std::max(effViewH, 1u));
        const auto sc = gizmo_math::evalUniformScaleDelta(
            startPivotWorld_, startMouseX_, startMouseY_, mouseX, mouseY,
            wpp, extent, minSize, useQuantize, useSnap, qStep, scaleTrack_);
        outWorldDelta        = sc.worldDelta;
        lastValidWorldDelta_ = outWorldDelta;
        lastStretchActive_   = true;
        lastStretchUniform_  = true;
        lastStretchFactor_   = sc.factor;
        deltaValid           = sc.valid;
        break;
    }
    default:
        break;
    }

    return deltaValid;
}

bool TransformGizmo::beginDrag(SceneStore& scene,
                               const ViewportCamera& cam,
                               u32 viewW,
                               u32 viewH,
                               f32 uiScale,
                               f32 mouseX,
                               f32 mouseY,
                               bool ctrlDuplicate,
                               std::span<const CanonicalMesh> meshes,
                               GizmoPart forcedPart,
                               bool altSkew) {
    GizmoPart part = (forcedPart != GizmoPart::None)
                         ? forcedPart
                         : hitTest(scene, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;
    if (pivotEdit_ && isScalePart(part)) part = GizmoPart::MoveScreen;

    if (!computeFrame(scene, startPivotWorld_, startBasis_)) return false;
    startCam_       = cam;
    startViewW_     = viewW;
    startViewH_     = viewH;
    hasStartCam_    = true;
    dragPivotEdit_  = pivotEdit_;
    frozenSigns_    = computeReflectionSigns(startPivotWorld_, startBasis_, cam);
    activePart_     = part;
    dragging_       = true;
    componentDrag_  = false;
    ctrlDuplicated_ = false;
    hasSnapTarget_  = false;
    moved_          = false;
    startMouseX_    = mouseX;
    startMouseY_    = mouseY;
    startUiScale_   = uiScale;
    startWorldSize_ = std::max(cam.worldPerPixelAt(startPivotWorld_, viewH) * static_cast<f64>(kGizmoArmDip * uiScale), 1e-4);

    // Freeze Symmetry occurrence map at gesture start for delta conjugation back to authored source!
    symOccActive_   = false;
    symSourceToOcc_ = Mat4d::identity();
    symOccToSource_ = Mat4d::identity();
    if (!ctrlDuplicate && scene.selectedCount() == 1) {
        const auto& symOcc = scene.activeSymmetryOccurrence();
        if (symOcc.active && symOcc.sourceId == scene.selectedEntity()) {
            symOccActive_   = true;
            symSourceToOcc_ = symOcc.sourceToOcc;
            symOccToSource_ = Mat4d::inverseAffine(symOcc.sourceToOcc);
        }
    }

    // Frame contract: Ctrl-drag in Object mode copies selected roots & moves the copies in ONE Undo!
    snapshots_.clear();
    pendingCopy_ = {};
    if (ctrlDuplicate && !pivotEdit_) {
        const auto origRoots = scene.selectedRoots();
        if (!origRoots.empty()) {
            // Keep the creation snapshots until release or cancellation.
            if (scene.duplicateEntities(origRoots, false, nullptr, &pendingCopy_).empty()) return true;
            ctrlDuplicated_ = true;
        }
    }

    const auto roots = scene.selectedTransformRoots();
    snapshots_.reserve(roots.size());
    startScaleSpan_ = {0.0, 0.0, 0.0};
    startScaleSize_ = {0.0, 0.0, 0.0};
    startScaleFlat_ = {false, false, false};
    std::array<f64, 3> minDot{+1e30, +1e30, +1e30};
    std::array<f64, 3> maxDot{-1e30, -1e30, -1e30};
    Vec3d worldMin{+1e300, +1e300, +1e300};
    Vec3d worldMax{-1e300, -1e300, -1e300};
    f64 restMaxAbs = 0.0;
    bool anyGeometry = false;
    const Vec3d ax0 = basisAxis(startBasis_, 0);
    const Vec3d ax1 = basisAxis(startBasis_, 1);
    const Vec3d ax2 = basisAxis(startBasis_, 2);
    auto accumBoundPt = [&](Vec3d wp) {
        const Vec3d d = wp - startPivotWorld_;
        const f64 p0 = dot(d, ax0), p1 = dot(d, ax1), p2 = dot(d, ax2);
        startScaleSpan_[0] = std::max(startScaleSpan_[0], std::abs(p0));
        startScaleSpan_[1] = std::max(startScaleSpan_[1], std::abs(p1));
        startScaleSpan_[2] = std::max(startScaleSpan_[2], std::abs(p2));
        minDot[0] = std::min(minDot[0], p0); maxDot[0] = std::max(maxDot[0], p0);
        minDot[1] = std::min(minDot[1], p1); maxDot[1] = std::max(maxDot[1], p1);
        minDot[2] = std::min(minDot[2], p2); maxDot[2] = std::max(maxDot[2], p2);
        worldMin.x = std::min(worldMin.x, wp.x); worldMax.x = std::max(worldMax.x, wp.x);
        worldMin.y = std::min(worldMin.y, wp.y); worldMax.y = std::max(worldMax.y, wp.y);
        worldMin.z = std::min(worldMin.z, wp.z); worldMax.z = std::max(worldMax.z, wp.z);
        anyGeometry = true;
    };
    std::unordered_set<u32> selectedSubtreeRaws;
    std::unordered_set<u32> occOwners;
    std::vector<EvaluatedOccurrence> freshOccs;
    for (EntityId id : roots) {
        const u32 s = scene.toDense(id);
        DragSnapshot snap{};
        snap.id          = id;
        snap.guid        = scene.guids()[s];
        snap.beforeWorld = scene.worldTransforms()[s];
        snap.beforeLocal = scene.localFrames()[s];
        snap.beforePivot = scene.pivotFrames()[s];
        const u32 pSlot  = scene.parentSlots()[s];
        snap.parentWorldInv = (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner)
                                  ? Mat4d::inverseAffine(scene.worldTransforms()[pSlot])
                                  : Mat4d::identity();
        snapshots_.push_back(snap);

        for (EntityId desc : scene.subtreeOf(id)) {
            if (!scene.isAlive(desc)) continue;
            selectedSubtreeRaws.insert(desc.raw);
            const EntityKind dk = scene.kinds()[scene.toDense(desc)];
            if (dk == EntityKind::Cloner || dk == EntityKind::Instance || dk == EntityKind::Symmetry) {
                scene.collectGeneratorOccurrencesFor(desc, freshOccs);
            }
        }
    }
    // Include freshly evaluated generator occurrences (Cloner / Instance / Symmetry) owned by any selected subtree!
    for (const auto& occ : freshOccs) {
        if (!selectedSubtreeRaws.contains(occ.ownerId.raw)) continue;
        if (!meshes.empty() && occ.meshIndex < meshes.size() && !meshes[occ.meshIndex].positions.empty()) {
            occOwners.insert(occ.ownerId.raw);
            const Aabb3f& b = meshes[occ.meshIndex].bounds;
            restMaxAbs = std::max({restMaxAbs,
                                   static_cast<f64>(std::abs(b.min.x)), static_cast<f64>(std::abs(b.max.x)),
                                   static_cast<f64>(std::abs(b.min.y)), static_cast<f64>(std::abs(b.max.y)),
                                   static_cast<f64>(std::abs(b.min.z)), static_cast<f64>(std::abs(b.max.z))});
            for (int c = 0; c < 8; ++c) {
                const Vec3d lp{
                    (c & 1) ? b.max.x : b.min.x,
                    (c & 2) ? b.max.y : b.min.y,
                    (c & 4) ? b.max.z : b.min.z
                };
                accumBoundPt(occ.world.transformPoint(lp));
            }
        }
    }
    auto consumedBySelectedGen = [&](EntityId desc) -> bool {
        EntityId cur = scene.parentOf(desc);
        while (cur.isValid() && scene.isAlive(cur)) {
            if (occOwners.contains(cur.raw)) {
                const EntityKind pk = scene.kinds()[scene.toDense(cur)];
                if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                    pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                    return true;
                }
            }
            cur = scene.parentOf(cur);
        }
        return false;
    };
    for (EntityId id : roots) {
        for (EntityId desc : scene.subtreeOf(id)) {
            if (!scene.isAlive(desc) || occOwners.contains(desc.raw) || consumedBySelectedGen(desc)) continue;
            const u32 ds = scene.toDense(desc);
            const Mat4d dispW = symOccActive_ ? Mat4d::mulAffine(symSourceToOcc_, scene.worldTransforms()[ds]) : scene.worldTransforms()[ds];
            const u32 mi = scene.meshIndices()[ds];
            if (!meshes.empty() && mi < meshes.size() && !meshes[mi].positions.empty()) {
                const Mat4d meshW = scene.placedEntityWorld(desc, scene.worldTransforms()[ds]);
                const Mat4d meshDispW = symOccActive_ ? Mat4d::mulAffine(symSourceToOcc_, meshW) : meshW;
                const Aabb3f& b = meshes[mi].bounds;
                restMaxAbs = std::max({restMaxAbs,
                                       static_cast<f64>(std::abs(b.min.x)), static_cast<f64>(std::abs(b.max.x)),
                                       static_cast<f64>(std::abs(b.min.y)), static_cast<f64>(std::abs(b.max.y)),
                                       static_cast<f64>(std::abs(b.min.z)), static_cast<f64>(std::abs(b.max.z))});
                for (int c = 0; c < 8; ++c) {
                    const Vec3d lp{
                        (c & 1) ? b.max.x : b.min.x,
                        (c & 2) ? b.max.y : b.min.y,
                        (c & 4) ? b.max.z : b.min.z
                    };
                    accumBoundPt(meshDispW.transformPoint(lp));
                }
            } else if (const auto* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                for (const auto& v : sd->cage.vertices) {
                    restMaxAbs = std::max({restMaxAbs, std::abs(v.pos.x), std::abs(v.pos.y), std::abs(v.pos.z)});
                    accumBoundPt(dispW.transformPoint(v.pos));
                }
            }
        }
    }
    const f64 worldSpanMax = anyGeometry
        ? std::max({0.0, worldMax.x - worldMin.x, worldMax.y - worldMin.y, worldMax.z - worldMin.z})
        : 0.0;
    const f64 minSizeFloor = editor::transform::minimumScaleSize(restMaxAbs, worldSpanMax);
    for (int i = 0; i < 3; ++i) {
        const f64 ext = anyGeometry ? std::max(0.0, maxDot[i] - minDot[i]) : 0.0;
        if (anyGeometry && ext < 1e-12) {
            startScaleFlat_[i] = true;
            startScaleSpan_[i] = startWorldSize_;
            startScaleSize_[i] = startWorldSize_;
        } else if (!anyGeometry && startScaleSpan_[i] < 1e-4) {
            startScaleSpan_[i] = startWorldSize_;
            startScaleSize_[i] = startWorldSize_ * 2.0;
        } else {
            if (startScaleSpan_[i] < 1e-12) startScaleSpan_[i] = std::max(ext * 0.5, startWorldSize_);
            startScaleSize_[i] = (ext > 1e-12) ? ext : (startScaleSpan_[i] * 2.0);
        }
        startMinScale_[i] = minSizeFloor;
    }

    initDragRayAnchor(cam, viewW, viewH, mouseX, mouseY, part, forcedPart != GizmoPart::None, altSkew);
    return true;
}

void TransformGizmo::updateDrag(SceneStore& scene,
                                const ViewportCamera& cam,
                                u32 viewW,
                                u32 viewH,
                                f32 mouseX,
                                f32 mouseY,
                                bool tempQuantize,
                                std::span<const CanonicalMesh> meshes,
                                f32 visibleSurfaceDepth,
                                bool checkSnapOcclusion) {
    if (!dragging_ || componentDrag_ || snapshots_.empty()) return;

    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    if (computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, meshes, worldDelta, visibleSurfaceDepth, checkSnapOcclusion)) {
        moved_ = true;
        pivotKey_.markGesture();
    }

    // Frame Symmetry contract: conjugate displayed occurrence delta back to authored source!
    using namespace editor::transform;
    WorldDelta wd{};
    wd.delta = worldDelta.packedAffine();
    if (lastStretchActive_) {
        wd.pivot       = startPivotWorld_;
        wd.stretchKind = lastStretchUniform_ ? kStretchUniform : kStretchAxis;
        wd.axes[0]     = lastStretchAxis_;
        wd.factors     = {lastStretchFactor_, 1.0, 1.0};
    }
    WorldDelta eff = wd;
    if (symOccActive_ && conjugateWorldDelta(wd, symSourceToOcc_, eff) != Status::Ok) return;
    const Mat4d effectiveDelta = Mat4d::unpackAffine(eff.delta.data());

    for (const auto& snap : snapshots_) {
        if (!scene.isAlive(snap.id)) continue;
        if (dragPivotEdit_) {
            Mat4d invBeforeWorld{};
            if (!editor::transform::tryInverseAffine(snap.beforeWorld, invBeforeWorld)) continue;
            const Mat4d pivotWorldNew = Mat4d::mulAffine(effectiveDelta, Mat4d::mulAffine(snap.beforeWorld, snap.beforePivot.metres()));
            const Mat4d newLocalPivot = Mat4d::mulAffine(invBeforeWorld, pivotWorldNew);
            if (SceneFrame(newLocalPivot).finite()) scene.setLocalPivot(snap.id, newLocalPivot);
        } else {
            Mat4d newWorld{};
            if (applyWorldDeltaToWorld(snap.beforeWorld, eff, newWorld) != Status::Ok) continue;
            const Mat4d newLocal = Mat4d::mulAffine(snap.parentWorldInv, newWorld);
            if (SceneFrame(newLocal).finite()) scene.setLocalTransform(snap.id, newLocal);
        }
    }
}

void TransformGizmo::endDrag(SceneStore& scene) {
    if (!dragging_ || componentDrag_) return;
    dragging_      = false;
    hasSnapTarget_ = false;
    symOccActive_  = false;
    hasStartCam_   = false;

    if (ctrlDuplicated_) {
        scene.finishDuplicate(pendingCopy_, moved_);
    } else if (moved_ && !snapshots_.empty()) {
        TransformDeltaEntry entry{};
        entry.items.reserve(snapshots_.size());
        for (const auto& snap : snapshots_) {
            if (!scene.isAlive(snap.id)) continue;
            const u32 slot = scene.toDense(snap.id);
            TransformDeltaEntry::Item item{};
            item.id           = snap.id;
            item.guid         = snap.guid;
            item.beforeLocal  = snap.beforeLocal;
            item.afterLocal   = scene.localFrames()[slot];
            item.beforePivot  = snap.beforePivot;
            item.afterPivot   = scene.pivotFrames()[slot];
            item.affectsPivot = dragPivotEdit_;
            entry.items.push_back(item);
        }
        if (!entry.items.empty()) {
            scene.commitTransformDelta(std::move(entry));
        }
    }

    snapshots_.clear();
    pendingCopy_ = {};
    ctrlDuplicated_ = false;
    dragPivotEdit_  = false;
    activePart_     = GizmoPart::None;
    moved_          = false;
    finishPivotGestureIfPending();
}

void TransformGizmo::cancelDrag(SceneStore& scene) {
    if (!dragging_ || componentDrag_) return;
    if (ctrlDuplicated_) {
        // Destroy temporary Ctrl-dragged copies (children first) and restore original selection!
        scene.finishDuplicate(pendingCopy_, false);
    } else {
        // Restore BOTH authored local transform and local pivot regardless of current Pivot Edit toggle state!
        for (const auto& snap : snapshots_) {
            if (!scene.isAlive(snap.id)) continue;
            scene.setLocalTransform(snap.id, snap.beforeLocal);
            scene.setLocalPivot(snap.id, snap.beforePivot);
        }
    }
    snapshots_.clear();
    pendingCopy_ = {};
    ctrlDuplicated_ = false;
    dragPivotEdit_  = false;
    hasStartCam_    = false;
    dragging_       = false;
    hasSnapTarget_  = false;
    symOccActive_   = false;
    activePart_     = GizmoPart::None;
    moved_          = false;
    finishPivotGestureIfPending();
}

// =============================================================================
// Component-Mode Drag (Vertex / Edge / Polygon editing)
// =============================================================================

bool TransformGizmo::beginComponentDrag(const SceneStore& scene,
                                        EntityId ownerId,
                                        const CanonicalMesh& mesh,
                                        const mesh_edit::LogicalMeshTopology& topo,
                                        const mesh_edit::ComponentSelection& sel,
                                        mesh_edit::EditMode mode,
                                        const ViewportCamera& cam,
                                        u32 viewW,
                                        u32 viewH,
                                        f32 uiScale,
                                        f32 mouseX,
                                        f32 mouseY,
                                        bool softSelection,
                                        f64 softRadius,
                                        GizmoPart forcedPart) {
    if (!scene.isAlive(ownerId) || sel.empty(mode)) return false;
    const u32 slot = scene.toDense(ownerId);
    const Mat4d ownerWorld = mesh.placedFrame(scene.worldTransforms()[slot]);

    Vec3d pivotWorld{};
    if (!mesh_edit::computeComponentFrame(mesh, topo, sel, mode, ownerWorld, pivotWorld)) return false;
    Mat4d basis = (coordSpace_ == CoordSpace::Object) ? Mat4d::polarDecomposeBasis(ownerWorld) : Mat4d::identity();
    if (hasTempCompPivot_) {
        pivotWorld = tempCompPivotWorld_;
        if (coordSpace_ == CoordSpace::Object || pivotEdit_) {
            basis = Mat4d::polarDecomposeBasis(tempCompBasis_);
        }
    }
    const auto affected = sel.affectedLogicalVertices(mesh, topo, mode);
    if (affected.empty()) return false;

    const bool loneVert = (mode == mesh_edit::EditMode::Vertex && affected.size() == 1);
    const bool allowScale  = !loneVert && !pivotEdit_;
    const bool allowRotate = !loneVert || pivotEdit_;
    GizmoPart part = (forcedPart != GizmoPart::None)
                         ? forcedPart
                         : hitTestFrame(pivotWorld, basis, allowScale, allowRotate, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;
    if ((!allowScale && isScalePart(part)) || (!allowRotate && isRotatePart(part))) part = GizmoPart::MoveScreen;

    startCam_             = cam;
    startViewW_           = viewW;
    startViewH_           = viewH;
    hasStartCam_          = true;
    dragPivotEdit_        = pivotEdit_;
    startPivotWorld_      = pivotWorld;
    startBasis_           = basis;
    frozenSigns_          = computeReflectionSigns(startPivotWorld_, startBasis_, cam);
    activePart_           = part;
    dragging_             = true;
    componentDrag_        = true;
    hasSnapTarget_        = false;
    moved_                    = false;
    beforeHasTempCompPivot_   = hasTempCompPivot_;
    beforeTempCompPivotWorld_ = tempCompPivotWorld_;
    beforeTempCompBasis_      = tempCompBasis_;
    startMouseX_              = mouseX;
    startMouseY_          = mouseY;
    startUiScale_         = uiScale;
    startWorldSize_       = std::max(cam.worldPerPixelAt(startPivotWorld_, viewH) * static_cast<f64>(kGizmoArmDip * uiScale), 1e-4);

    // Measure farthest selected boundary from pivot AND total size along basis axes!
    startScaleSpan_ = {0.0, 0.0, 0.0};
    startScaleSize_ = {0.0, 0.0, 0.0};
    startScaleFlat_ = {false, false, false};
    {
        const Vec3d ax0 = basisAxis(startBasis_, 0);
        const Vec3d ax1 = basisAxis(startBasis_, 1);
        const Vec3d ax2 = basisAxis(startBasis_, 2);
        std::array<f64, 3> mn{+1e30, +1e30, +1e30}, mx{-1e30, -1e30, -1e30};
        f64 maxAbs = 0.0;
        bool anyPt = false;
        for (u32 lv : affected) {
            if (lv >= topo.logicalPositions.size()) continue;
            const Vec3f& lp = topo.logicalPositions[lv];
            const Vec3d wp = ownerWorld.transformPoint({lp.x, lp.y, lp.z});
            const Vec3d d = wp - startPivotWorld_;
            const f64 p0 = dot(d, ax0), p1 = dot(d, ax1), p2 = dot(d, ax2);
            startScaleSpan_[0] = std::max(startScaleSpan_[0], std::abs(p0));
            startScaleSpan_[1] = std::max(startScaleSpan_[1], std::abs(p1));
            startScaleSpan_[2] = std::max(startScaleSpan_[2], std::abs(p2));
            mn[0] = std::min(mn[0], p0); mx[0] = std::max(mx[0], p0);
            mn[1] = std::min(mn[1], p1); mx[1] = std::max(mx[1], p1);
            mn[2] = std::min(mn[2], p2); mx[2] = std::max(mx[2], p2);
            // Measure translation-invariant span relative to pivot (not distance from world origin, B-18).
            maxAbs = std::max({maxAbs, std::abs(d.x), std::abs(d.y), std::abs(d.z),
                               static_cast<f64>(std::abs(lp.x)), static_cast<f64>(std::abs(lp.y)), static_cast<f64>(std::abs(lp.z))});
            anyPt = true;
        }
        const f64 minFloor = std::max(1e-20, maxAbs) * (1.0 / 1048576.0);
        for (int i = 0; i < 3; ++i) {
            const f64 ext = anyPt ? std::max(0.0, mx[i] - mn[i]) : 0.0;
            if (anyPt && ext < 1e-12) {
                startScaleFlat_[i] = true;
                startScaleSpan_[i] = startWorldSize_;
                startScaleSize_[i] = startWorldSize_;
            } else {
                if (startScaleSpan_[i] < 1e-12) startScaleSpan_[i] = std::max(ext * 0.5, startWorldSize_);
                startScaleSize_[i] = (ext > 1e-12) ? ext : (startScaleSpan_[i] * 2.0);
            }
            startMinScale_[i] = std::max(1e-20, minFloor);
        }
    }

    compOwnerId_          = ownerId;
    compOwnerWorld_       = ownerWorld;
    compOwnerWorldInv_    = Mat4d::inverseAffine(ownerWorld);
    compBeforeMesh_       = mesh;
    compBeforeSel_        = sel;
    compStartPositions_   = mesh.positions;
    compMorphSolved_      = false;
    compAffectedLogVerts_ = affected;
    compDirectVertIndices_.clear();
    compExtrudeEdgeAliasPairs_.clear();
    compVertexGroupMutated_ = false;
    compExcludedVerts_.clear();
    for (u32 lv : affected) {
        if (lv < topo.logicalToAliases.size()) {
            for (u32 mv : topo.logicalToAliases[lv]) compExcludedVerts_.insert(mv);
        }
    }
    // Canonical HTML: Soft Selection applies in Vertex mode only, with world-space geodesic distances
    compUseSoftSel_       = (mode == mesh_edit::EditMode::Vertex) && softSelection && (softRadius > 0.0);
    compSoftWeights_.clear();
    u32 softWeightedCount = 0u;
    if (compUseSoftSel_) {
        compSoftWeights_ = mesh_edit::computeSoftSelectionWeights(topo, affected, softRadius, &ownerWorld);
        for (f32 w : compSoftWeights_) {
            if (w > 1e-5f) ++softWeightedCount;
        }
    }
    compTopologyMutated_  = false;
    // Allow single-vertex Auto-Weld even with Soft Selection enabled if fewer than 2 vertices are weighted!
    compSingleVertex_     = loneVert && (!compUseSoftSel_ || softWeightedCount < 2u);

    initDragRayAnchor(cam, viewW, viewH, mouseX, mouseY, part, forcedPart != GizmoPart::None, false);
    return true;
}

bool TransformGizmo::beginComponentDragEx(const SceneStore& scene,
                                          EntityId ownerId,
                                          CanonicalMesh& mesh,
                                          mesh_edit::LogicalMeshTopology& topo,
                                          mesh_edit::ComponentSelection& sel,
                                          mesh_edit::EditMode mode,
                                          const ViewportCamera& cam,
                                          u32 viewW,
                                          u32 viewH,
                                          f32 uiScale,
                                          f32 mouseX,
                                          f32 mouseY,
                                          bool softSelection,
                                          f64 softRadius,
                                          bool ctrlCopy,
                                          bool shiftExtrude,
                                          GizmoPart forcedPart) {
    if (!scene.isAlive(ownerId) || sel.empty(mode)) return false;

    // Pre-flight hit test before mutating topology for Ctrl+Drag copy / Shift+Drag extrude!
    const u32 slot = scene.toDense(ownerId);
    const Mat4d ownerWorld = mesh.placedFrame(scene.worldTransforms()[slot]);
    Vec3d pivotWorld{};
    if (!mesh_edit::computeComponentFrame(mesh, topo, sel, mode, ownerWorld, pivotWorld)) return false;
    Mat4d basis = (coordSpace_ == CoordSpace::Object) ? Mat4d::polarDecomposeBasis(ownerWorld) : Mat4d::identity();
    if (hasTempCompPivot_) {
        pivotWorld = tempCompPivotWorld_;
        if (coordSpace_ == CoordSpace::Object || pivotEdit_) {
            basis = Mat4d::polarDecomposeBasis(tempCompBasis_);
        }
    }
    const auto preAffected = sel.affectedLogicalVertices(mesh, topo, mode);
    const bool preLoneVert = (mode == mesh_edit::EditMode::Vertex && preAffected.size() == 1);
    const bool preAllowScale  = !preLoneVert && !pivotEdit_;
    const bool preAllowRotate = !preLoneVert || pivotEdit_;
    const GizmoPart testPart = (forcedPart != GizmoPart::None)
                                   ? forcedPart
                                   : hitTestFrame(pivotWorld, basis, preAllowScale, preAllowRotate, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (testPart == GizmoPart::None) return false;

    // Frame contract (AGENTS.md:50): Ctrl wins over Shift!
    // - Polygon + Ctrl: copy complete selected triangles only
    // - Edge + Ctrl/Shift: extrude selected edges
    // - Polygon + Shift: extrude perimeter walls (no interior walls)
    // - Vertex group (2+ verts) + Ctrl/Shift: copy/extrude complete selected triangles, or extrude vertex-pair edges
    CanonicalMesh savedPreOp;
    const mesh_edit::ComponentSelection savedPreSel = sel;
    bool mutated = false;
    bool vertexGroupMutated = false;
    std::vector<u32> directVerts;
    std::vector<std::pair<u32, u32>> edgeAliasPairs;
    if (!pivotEdit_) {
        if (ctrlCopy && mode == mesh_edit::EditMode::Polygon && !sel.faces.empty()) {
            savedPreOp = mesh;
            if (mesh_edit::duplicateSelectedFaces(mesh, sel) > 0) {
                const u32 triCount = static_cast<u32>(mesh.indices.size() / 3);
                for (u32 f : sel.faces) {
                    if (f >= triCount) continue;
                    directVerts.push_back(mesh.indices[f * 3 + 0]);
                    directVerts.push_back(mesh.indices[f * 3 + 1]);
                    directVerts.push_back(mesh.indices[f * 3 + 2]);
                }
                mutated = true;
            }
        } else if ((ctrlCopy || shiftExtrude) && mode == mesh_edit::EditMode::Edge && !sel.edges.empty()) {
            savedPreOp = mesh;
            if (mesh_edit::extrudeSelectedEdges(mesh, sel, Vec3f{0.0f, 0.0f, 0.0f}, true, &directVerts, &edgeAliasPairs) > 0) {
                mutated = true;
            }
        } else if (shiftExtrude && mode == mesh_edit::EditMode::Polygon && !sel.faces.empty()) {
            savedPreOp = mesh;
            const Vec3f zeroOff{0.0f, 0.0f, 0.0f};
            if (mesh_edit::extrudeSelectedFaces(mesh, sel, 0.0f, &zeroOff, true, &directVerts) > 0) {
                mutated = true;
            }
        } else if ((ctrlCopy || shiftExtrude) && mode == mesh_edit::EditMode::Vertex && sel.vertices.size() >= 2) {
            std::unordered_set<u32> vSet(sel.vertices.begin(), sel.vertices.end());
            const u32 triCount = static_cast<u32>(mesh.indices.size() / 3);
            std::vector<u32> completeFaces;
            for (u32 t = 0; t < triCount; ++t) {
                const u32 l0 = topo.vertToLogical[mesh.indices[t * 3 + 0]];
                const u32 l1 = topo.vertToLogical[mesh.indices[t * 3 + 1]];
                const u32 l2 = topo.vertToLogical[mesh.indices[t * 3 + 2]];
                if (vSet.contains(l0) && vSet.contains(l1) && vSet.contains(l2)) {
                    completeFaces.push_back(t);
                }
            }
            if (!completeFaces.empty()) {
                savedPreOp = mesh;
                mesh_edit::ComponentSelection tmpSel;
                tmpSel.meshIndex = sel.meshIndex;
                tmpSel.faces = std::move(completeFaces);
                if (ctrlCopy) {
                    if (mesh_edit::duplicateSelectedFaces(mesh, tmpSel) > 0) {
                        const u32 newTriCount = static_cast<u32>(mesh.indices.size() / 3);
                        for (u32 f : tmpSel.faces) {
                            if (f >= newTriCount) continue;
                            directVerts.push_back(mesh.indices[f * 3 + 0]);
                            directVerts.push_back(mesh.indices[f * 3 + 1]);
                            directVerts.push_back(mesh.indices[f * 3 + 2]);
                        }
                        mutated = true;
                        vertexGroupMutated = true;
                    }
                } else {
                    const Vec3f zeroOff{0.0f, 0.0f, 0.0f};
                    if (mesh_edit::extrudeSelectedFaces(mesh, tmpSel, 0.0f, &zeroOff, true, &directVerts) > 0) {
                        mutated = true;
                        vertexGroupMutated = true;
                    }
                }
            } else {
                std::vector<mesh_edit::EdgeKey> completeEdges;
                for (const auto& ek : topo.uniqueEdges) {
                    if (vSet.contains(ek.a) && vSet.contains(ek.b)) completeEdges.push_back(ek);
                }
                if (!completeEdges.empty()) {
                    savedPreOp = mesh;
                    mesh_edit::ComponentSelection tmpSel;
                    tmpSel.meshIndex = sel.meshIndex;
                    tmpSel.edges = std::move(completeEdges);
                    if (mesh_edit::extrudeSelectedEdges(mesh, tmpSel, Vec3f{0.0f, 0.0f, 0.0f}, true, &directVerts, &edgeAliasPairs) > 0) {
                        mutated = true;
                        vertexGroupMutated = true;
                    }
                }
            }
        }
    }

    if (mutated) {
        topo = mesh_edit::LogicalMeshTopology::build(mesh);
    }

    if (!beginComponentDrag(scene, ownerId, mesh, topo, sel, mode, cam, viewW, viewH, uiScale, mouseX, mouseY,
                            mutated ? false : softSelection, softRadius, forcedPart)) {
        if (mutated) {
            mesh = std::move(savedPreOp);
            sel  = savedPreSel;
            topo = mesh_edit::LogicalMeshTopology::build(mesh);
        }
        return false;
    }

    if (mutated) {
        compBeforeMesh_            = std::move(savedPreOp);
        compBeforeSel_             = savedPreSel;
        compTopologyMutated_       = true;
        compVertexGroupMutated_    = vertexGroupMutated;
        compExtrudeEdgeAliasPairs_ = std::move(edgeAliasPairs);
        // Move ONLY the newly copied/extruded alias vertices so zero-offset extrusions NEVER drag base vertices!
        std::sort(directVerts.begin(), directVerts.end());
        directVerts.erase(std::unique(directVerts.begin(), directVerts.end()), directVerts.end());
        compDirectVertIndices_ = std::move(directVerts);
        compExcludedVerts_.clear();
        for (u32 vi : compDirectVertIndices_) compExcludedVerts_.insert(vi);
    }
    return true;
}

bool TransformGizmo::updateComponentDrag(const SceneStore& scene,
                                         CanonicalMesh& mesh,
                                         const mesh_edit::LogicalMeshTopology& topo,
                                         const ViewportCamera& cam,
                                         u32 viewW,
                                         u32 viewH,
                                         f32 mouseX,
                                         f32 mouseY,
                                         bool tempQuantize,
                                         std::span<const CanonicalMesh> allMeshes,
                                         f32 visibleSurfaceDepth,
                                         bool checkSnapOcclusion) {
    if (!dragging_ || !componentDrag_) return false;
    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    const bool valid = computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, allMeshes, worldDelta, visibleSurfaceDepth, checkSnapOcclusion);
    if (valid) {
        moved_ = true;
        pivotKey_.markGesture();
    }

    // Frame contract: Component Pivot Edit updates only the temporary component pivot, leaving geometry fixed!
    if (dragPivotEdit_) {
        hasTempCompPivot_   = true;
        tempCompPivotWorld_ = worldDelta.transformPoint(startPivotWorld_);
        tempCompBasis_      = Mat4d::polarDecomposeBasis(Mat4d::mulAffine(worldDelta, startBasis_));
        return valid;
    }

    // Frame contract: component delta is inverse(world) * worldDelta * world!
    const Mat4d localDelta = Mat4d::mulAffine(compOwnerWorldInv_, Mat4d::mulAffine(worldDelta, compOwnerWorld_));
    if (!compDirectVertIndices_.empty()) {
        for (u32 vi : compDirectVertIndices_) {
            if (vi < mesh.positions.size() && vi < compStartPositions_.size()) {
                const Vec3f& p0 = compStartPositions_[vi];
                mesh.positions[vi] = localDelta.transformPoint({p0.x, p0.y, p0.z}).toFloat();
            }
        }
        mesh.recomputeBounds();
    } else if (compUseSoftSel_ && !compSoftWeights_.empty()) {
        mesh_edit::applySoftLogicalVertexDelta(mesh, topo, compSoftWeights_, compStartPositions_, localDelta);
    } else {
        mesh_edit::applyLogicalVertexDelta(mesh, topo, compAffectedLogVerts_, compStartPositions_, localDelta);
    }
    return valid;
}

bool TransformGizmo::solveComponentDrag(CanonicalMesh& mesh, const mesh_edit::LogicalMeshTopology& topo,
                                         MorphTag& tag, MorphTag* initialTag) {
    if (!isComponentDragging() || dragPivotEdit_ || compTopologyMutated_ || !tag.enabled ||
        tag.isSplineDomain || tag.mode != MorphMode::Solve || tag.poses.empty() ||
        mesh.positions.size() != tag.restPositions.size() || mesh.positions.size() != compStartPositions_.size()) return false;
    std::vector<std::pair<u32, Vec3f>> targets;
    for (u32 v : compAffectedLogVerts_) {
        if (v >= topo.logicalToAliases.size()) continue;
        for (u32 a : topo.logicalToAliases[v])
            if (a < mesh.positions.size()) targets.emplace_back(a, mesh.positions[a]);
    }
    if (targets.empty()) return false;
    if (initialTag) *initialTag = tag;
    std::vector<u32> appended;
    if (!tag.solveWeightsFromTargets(targets) || !tag.applyPolygon(mesh, &appended)) return false;
    // The next pointer sample is relative to the press, even for new rows.
    for (u32 parent : appended) {
        if (compExcludedVerts_.contains(parent)) compExcludedVerts_.insert(static_cast<u32>(compStartPositions_.size()));
        compStartPositions_.push_back(compStartPositions_[parent]);
    }
    compMorphSolved_ = true;
    return true;
}

bool TransformGizmo::endComponentDrag(CanonicalMesh& mesh,
                                      mesh_edit::ComponentSelection& sel,
                                      mesh_edit::EditMode mode,
                                      CanonicalMesh& outBeforeMesh,
                                      u32* outAutoWeldedVert,
                                      mesh_edit::ComponentSelection* outBeforeSel,
                                      bool* outNeedGpuRebuild) {
    if (outNeedGpuRebuild) *outNeedGpuRebuild = false;
    compLastWeldTriRemap_.clear();
    if (!dragging_ || !componentDrag_) return false;
    const GizmoPart finishedPart = activePart_;
    const bool wasPivotEdit = dragPivotEdit_;
    dragging_      = false;
    componentDrag_ = false;
    hasSnapTarget_ = false;
    hasStartCam_   = false;
    dragPivotEdit_ = false;
    activePart_    = GizmoPart::None;

    if (wasPivotEdit || !moved_) {
        if (!wasPivotEdit && compTopologyMutated_) {
            mesh = std::move(compBeforeMesh_);
            sel  = compBeforeSel_;
            if (outNeedGpuRebuild) *outNeedGpuRebuild = true;
        }
        compBeforeMesh_ = CanonicalMesh{};
        compBeforeSel_.clear();
        compStartPositions_.clear();
        compAffectedLogVerts_.clear();
        compDirectVertIndices_.clear();
        compExtrudeEdgeAliasPairs_.clear();
        compVertexGroupMutated_ = false;
        compSoftWeights_.clear();
        compUseSoftSel_      = false;
        compTopologyMutated_ = false;
        moved_               = false;
        finishPivotGestureIfPending();
        return false;
    }

    if (hasTempCompPivot_) {
        tempCompPivotWorld_ = lastValidWorldDelta_.transformPoint(tempCompPivotWorld_);
        tempCompBasis_      = Mat4d::polarDecomposeBasis(Mat4d::mulAffine(lastValidWorldDelta_, tempCompBasis_));
    }

    // Snapshot moved positions of extruded/copied frontier vertices before recomputeCreaseNormalsPreservingUvs reindexes them!
    std::vector<std::pair<Vec3f, Vec3f>> movedEdgePairPos;
    if (compTopologyMutated_ && mode == mesh_edit::EditMode::Edge && !compExtrudeEdgeAliasPairs_.empty()) {
        movedEdgePairPos.reserve(compExtrudeEdgeAliasPairs_.size());
        for (const auto& [a, b] : compExtrudeEdgeAliasPairs_) {
            if (a < mesh.positions.size() && b < mesh.positions.size()) {
                movedEdgePairPos.push_back({mesh.positions[a], mesh.positions[b]});
            }
        }
    }
    std::vector<Vec3f> movedDirectPos;
    if (compTopologyMutated_ && compVertexGroupMutated_ && !compDirectVertIndices_.empty()) {
        movedDirectPos.reserve(compDirectVertIndices_.size());
        for (u32 vi : compDirectVertIndices_) {
            if (vi < mesh.positions.size()) movedDirectPos.push_back(mesh.positions[vi]);
        }
    }

    // Frame contract: Only completed single-vertex Move may auto-weld within its editable owner!
    u32 weldedDest = kInvalidU32;
    if (compMorphSolved_) {
        // Solve changes weights. The pose already owns its final shading rows.
    } else if (isMovePart(finishedPart) && compSingleVertex_ && !compTopologyMutated_ &&
        mode == mesh_edit::EditMode::Vertex && compAffectedLogVerts_.size() == 1) {
        std::vector<u32> movedAliases(compExcludedVerts_.begin(), compExcludedVerts_.end());
        weldedDest = mesh_edit::autoWeldSingleVertex(mesh, compAffectedLogVerts_[0], -1.0f, movedAliases, &compLastWeldTriRemap_);
        if (mesh.indices.empty()) {
            sel.clear();
        } else if (weldedDest != kInvalidU32) {
            sel.vertices = {weldedDest};
        } else {
            mesh_edit::recomputeCreaseNormalsPreservingUvs(mesh);
        }
    } else {
        mesh_edit::recomputeCreaseNormalsPreservingUvs(mesh);
        if (!movedEdgePairPos.empty()) {
            const mesh_edit::LogicalMeshTopology postTopo = mesh_edit::LogicalMeshTopology::build(mesh);
            sel.edges.clear();
            auto findLog = [&](const Vec3f& p) -> u32 {
                u32 best = 0; f32 bd = std::numeric_limits<f32>::max();
                for (u32 i = 0; i < postTopo.logicalVertexCount(); ++i) {
                    const Vec3f d = postTopo.logicalPositions[i] - p;
                    const f32 dd = dot(d, d);
                    if (dd < bd) { bd = dd; best = i; }
                }
                return best;
            };
            for (const auto& [pa, pb] : movedEdgePairPos) {
                const mesh_edit::EdgeKey nek = mesh_edit::EdgeKey::make(findLog(pa), findLog(pb));
                if (nek.a != nek.b) sel.selectEdge(nek, true, false);
            }
        } else if (!movedDirectPos.empty()) {
            const mesh_edit::LogicalMeshTopology postTopo = mesh_edit::LogicalMeshTopology::build(mesh);
            sel.vertices.clear();
            auto findLog = [&](const Vec3f& p) -> u32 {
                u32 best = 0; f32 bd = std::numeric_limits<f32>::max();
                for (u32 i = 0; i < postTopo.logicalVertexCount(); ++i) {
                    const Vec3f d = postTopo.logicalPositions[i] - p;
                    const f32 dd = dot(d, d);
                    if (dd < bd) { bd = dd; best = i; }
                }
                return best;
            };
            for (const Vec3f& p : movedDirectPos) {
                sel.selectVertex(findLog(p), true, false);
            }
        }
    }

    if (outAutoWeldedVert) *outAutoWeldedVert = weldedDest;
    if (outBeforeSel) *outBeforeSel = compBeforeSel_;
    if (outNeedGpuRebuild) *outNeedGpuRebuild = true;
    outBeforeMesh = std::move(compBeforeMesh_);
    compBeforeMesh_ = CanonicalMesh{};
    compBeforeSel_.clear();
    compStartPositions_.clear();
    compAffectedLogVerts_.clear();
    compDirectVertIndices_.clear();
    compExtrudeEdgeAliasPairs_.clear();
    compVertexGroupMutated_ = false;
    compSoftWeights_.clear();
    compUseSoftSel_      = false;
    compTopologyMutated_ = false;
    moved_ = false;
    finishPivotGestureIfPending();
    return true;
}

void TransformGizmo::cancelComponentDrag(CanonicalMesh& mesh,
                                         mesh_edit::ComponentSelection* sel) {
    if (!dragging_ || !componentDrag_) return;
    mesh           = std::move(compBeforeMesh_);
    if (sel) *sel  = compBeforeSel_;
    if (dragPivotEdit_) {
        hasTempCompPivot_   = beforeHasTempCompPivot_;
        tempCompPivotWorld_ = beforeTempCompPivotWorld_;
        tempCompBasis_      = beforeTempCompBasis_;
    }
    compBeforeMesh_ = CanonicalMesh{};
    compBeforeSel_.clear();
    compStartPositions_.clear();
    compAffectedLogVerts_.clear();
    compDirectVertIndices_.clear();
    compExtrudeEdgeAliasPairs_.clear();
    compVertexGroupMutated_ = false;
    compSoftWeights_.clear();
    compUseSoftSel_      = false;
    compTopologyMutated_ = false;
    hasStartCam_         = false;
    dragPivotEdit_       = false;
    dragging_      = false;
    componentDrag_ = false;
    hasSnapTarget_ = false;
    activePart_    = GizmoPart::None;
    moved_         = false;
    finishPivotGestureIfPending();
}

// =============================================================================
// Interactive Spline-Mode Drag Lifecycle
// =============================================================================

bool TransformGizmo::beginSplineDrag(const SceneStore& scene,
                                     EntityId ownerId,
                                     const spline_edit::SplineSelection& sel,
                                     const ViewportCamera& cam,
                                     u32 viewW,
                                     u32 viewH,
                                     f32 uiScale,
                                     f32 mouseX,
                                     f32 mouseY,
                                     GizmoPart forcedPart) {
    if (!scene.isAlive(ownerId) || sel.empty()) return false;
    const SplineNodeData* sd = scene.splineData(ownerId);
    if (!sd || sd->cage.vertices.empty()) return false;

    const u32 slot = scene.toDense(ownerId);
    const Mat4d& ownerWorld = scene.worldTransforms()[slot];

    Vec3d pivotWorld{};
    bool allowRotScale = false;
    if (!spline_edit::computeSplineSelectionFrame(sd->cage, sel, ownerWorld, pivotWorld, allowRotScale) ||
        !splineControls_.bind(sd->cage, sel)) return false;

    Mat4d basis = (coordSpace_ == CoordSpace::Object) ? Mat4d::polarDecomposeBasis(ownerWorld) : Mat4d::identity();
    if (hasTempCompPivot_) {
        pivotWorld = tempCompPivotWorld_;
        if (coordSpace_ == CoordSpace::Object || pivotEdit_) {
            basis = Mat4d::polarDecomposeBasis(tempCompBasis_);
        }
    }
    const bool allowScale  = allowRotScale && !pivotEdit_;
    const bool allowRotate = allowRotScale || pivotEdit_;
    GizmoPart part = (forcedPart != GizmoPart::None)
                         ? forcedPart
                         : hitTestFrame(pivotWorld, basis, allowScale, allowRotate, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;
    if ((!allowScale && isScalePart(part)) || (!allowRotate && isRotatePart(part))) part = GizmoPart::MoveScreen;

    startCam_          = cam;
    startViewW_        = viewW;
    startViewH_        = viewH;
    hasStartCam_       = true;
    dragPivotEdit_     = pivotEdit_;
    startPivotWorld_   = pivotWorld;
    startBasis_        = basis;
    frozenSigns_       = computeReflectionSigns(startPivotWorld_, startBasis_, cam);
    activePart_        = part;
    dragging_          = true;
    splineDrag_        = true;
    componentDrag_     = false;
    hasSnapTarget_     = false;
    moved_             = false;
    startMouseX_       = mouseX;
    startMouseY_              = mouseY;
    startUiScale_             = uiScale;
    lastValidWorldDelta_      = Mat4d::identity();
    beforeHasTempCompPivot_   = hasTempCompPivot_;
    beforeTempCompPivotWorld_ = tempCompPivotWorld_;
    beforeTempCompBasis_      = tempCompBasis_;
    startWorldSize_    = std::max(cam.worldPerPixelAt(startPivotWorld_, viewH) * static_cast<f64>(kGizmoArmDip * uiScale), 1e-4);
    compOwnerId_       = ownerId;
    compOwnerWorld_    = ownerWorld;
    compOwnerWorldInv_ = Mat4d::inverseAffine(ownerWorld);
    splineBeforeData_  = *sd;
    splineBeforeKind_  = scene.kinds()[slot];
    if (const auto* pd = scene.paramSplineDesc(ownerId)) splineBeforeParamDesc_ = *pd;
    else splineBeforeParamDesc_.reset();
    splineBeforeSel_   = sel;
    splineTopologyMutated_ = false;

    const auto& affVerts = splineControls_.vertices;
    splineSingleVertex_  = !sel.activeHandle.isValid() && affVerts.size() == 1;
    splineSingleVertIdx_ = splineSingleVertex_ ? affVerts[0] : kInvalidU32;
    splineExcludedVerts_.clear();
    if (!sel.activeHandle.isValid()) {
        for (u32 vi : affVerts) splineExcludedVerts_.insert(vi);
    }
    // Measure farthest selected control / tangent boundary from pivot AND total size along basis axes!
    startScaleSpan_ = {0.0, 0.0, 0.0};
    startScaleSize_ = {0.0, 0.0, 0.0};
    startScaleFlat_ = {false, false, false};
    {
        const Vec3d ax0 = basisAxis(startBasis_, 0);
        const Vec3d ax1 = basisAxis(startBasis_, 1);
        const Vec3d ax2 = basisAxis(startBasis_, 2);
        std::array<f64, 3> mn{+1e30, +1e30, +1e30}, mx{-1e30, -1e30, -1e30};
        f64 maxAbs = 0.0;
        bool anyPt = false;
        auto accumSpanPt = [&](Vec3d wp) {
            const Vec3d d = wp - startPivotWorld_;
            const f64 p0 = dot(d, ax0), p1 = dot(d, ax1), p2 = dot(d, ax2);
            startScaleSpan_[0] = std::max(startScaleSpan_[0], std::abs(p0));
            startScaleSpan_[1] = std::max(startScaleSpan_[1], std::abs(p1));
            startScaleSpan_[2] = std::max(startScaleSpan_[2], std::abs(p2));
            mn[0] = std::min(mn[0], p0); mx[0] = std::max(mx[0], p0);
            mn[1] = std::min(mn[1], p1); mx[1] = std::max(mx[1], p1);
            mn[2] = std::min(mn[2], p2); mx[2] = std::max(mx[2], p2);
            maxAbs = std::max({maxAbs, std::abs(d.x), std::abs(d.y), std::abs(d.z)});
            anyPt = true;
        };
        if (sel.activeHandle.isValid() && sel.activeHandle.segIdx < sd->cage.segments.size()) {
            const auto& seg = sd->cage.segments[sel.activeHandle.segIdx];
            const u32 vi = sel.activeHandle.isStart ? seg.a : seg.b;
            const Vec3d h = sel.activeHandle.isStart ? seg.ha : seg.hb;
            if (vi < sd->cage.vertices.size()) {
                accumSpanPt(ownerWorld.transformPoint(sd->cage.vertices[vi].pos + h));
            }
        } else {
            for (u32 vi : affVerts) {
                if (vi < sd->cage.vertices.size()) {
                    accumSpanPt(ownerWorld.transformPoint(sd->cage.vertices[vi].pos));
                }
            }
            if (affVerts.size() == 1) {
                const u32 vi = affVerts[0];
                const Vec3d vp = sd->cage.vertices[vi].pos;
                for (const auto& seg : sd->cage.segments) {
                    if (seg.a == vi && length(seg.ha) > 1e-9) {
                        accumSpanPt(ownerWorld.transformPoint(vp + seg.ha));
                    }
                    if (seg.b == vi && length(seg.hb) > 1e-9) {
                        accumSpanPt(ownerWorld.transformPoint(vp + seg.hb));
                    }
                }
            }
        }
        const f64 minFloor = std::max(1e-20, maxAbs) * (1.0 / 1048576.0);
        for (int i = 0; i < 3; ++i) {
            const f64 ext = anyPt ? std::max(0.0, mx[i] - mn[i]) : 0.0;
            if (anyPt && ext < 1e-12) {
                startScaleFlat_[i] = true;
                startScaleSpan_[i] = startWorldSize_;
                startScaleSize_[i] = startWorldSize_;
            } else {
                if (startScaleSpan_[i] < 1e-12) startScaleSpan_[i] = std::max(ext * 0.5, startWorldSize_);
                startScaleSize_[i] = (ext > 1e-12) ? ext : (startScaleSpan_[i] * 2.0);
            }
            startMinScale_[i] = std::max(1e-20, minFloor);
        }
    }

    initDragRayAnchor(cam, viewW, viewH, mouseX, mouseY, part, forcedPart != GizmoPart::None, false);
    splineHandleBreakLatch_    = false;
    splineHandleHasLatch_      = false;
    splineHandleLastDelta_     = Mat4d::identity();
    splineHandleLatchDeltaInv_ = Mat4d::identity();
    return true;
}

bool TransformGizmo::beginSplineDragEx(SceneStore& scene,
                                       EntityId ownerId,
                                       spline_edit::SplineSelection& sel,
                                       const ViewportCamera& cam,
                                       u32 viewW,
                                       u32 viewH,
                                       f32 uiScale,
                                       f32 mouseX,
                                       f32 mouseY,
                                       bool ctrlAction,
                                       bool shiftAction,
                                       GizmoPart forcedPart) {
    if (!scene.isAlive(ownerId) || sel.empty()) return false;
    if ((!ctrlAction && !shiftAction) || pivotEdit_ || sel.activeHandle.isValid())
        return beginSplineDrag(scene, ownerId, sel, cam, viewW, viewH, uiScale, mouseX, mouseY, forcedPart);
    SplineNodeData* sd = scene.splineDataMut(ownerId);
    if (!sd || sd->cage.vertices.empty()) return false;

    const SplineNodeData origBefore = *sd;
    const spline_edit::SplineSelection origSel = sel;
    bool topoMutated = false;

    const bool morphLocked = [&]() {
        const EntityId mOwner = scene.resolveMorphOwner(ownerId);
        if (mOwner.isValid()) {
            if (const auto* mt = scene.morphTag(mOwner); mt && mt->enabled && mt->mode != MorphMode::Modelling) return true;
        }
        return false;
    }();

    // Only apply Ctrl copy / Shift extrude on non-handle, non-pivot-edit, non-Morph-locked drags!
    if (!pivotEdit_ && !sel.activeHandle.isValid() && !morphLocked) {
        if (!sel.segments.empty() && ctrlAction) {
            // Frame contract: spline segment Ctrl+drag copies selected segments!
            if (spline_edit::duplicateSplineSelection(sd->cage, sel) > 0) {
                topoMutated = true;
            }
        } else if (!sel.segments.empty() && shiftAction) {
            // Frame contract: spline segment Shift+drag extrudes selected segments into quad cells!
            auto frontier = spline_edit::extrudeSplineSegments(sd->cage, sel.segments, {0.0, 0.0, 0.0});
            if (!frontier.empty()) {
                sel.clear();
                sel.segments = std::move(frontier);
                topoMutated = true;
            }
        } else if (sel.segments.empty() && sel.vertices.size() >= 2 && ctrlAction) {
            // Frame contract: vertex-group Ctrl copies segments with BOTH endpoints selected!
            if (spline_edit::duplicateSplineSelection(sd->cage, sel) > 0) {
                topoMutated = true;
            }
        } else if (sel.segments.empty() && sel.vertices.size() >= 2 && shiftAction) {
            // Frame contract: vertex-group Shift extrudes segments with BOTH endpoints selected!
            std::unordered_set<u32> vSet(sel.vertices.begin(), sel.vertices.end());
            std::vector<u32> sharedSegs;
            for (u32 si = 0; si < sd->cage.segments.size(); ++si) {
                if (vSet.contains(sd->cage.segments[si].a) && vSet.contains(sd->cage.segments[si].b)) {
                    sharedSegs.push_back(si);
                }
            }
            if (!sharedSegs.empty()) {
                auto frontier = spline_edit::extrudeSplineSegments(sd->cage, sharedSegs, {0.0, 0.0, 0.0});
                if (!frontier.empty()) {
                    sel.clear();
                    sel.segments = std::move(frontier);
                    topoMutated = true;
                }
            }
        }
    }

    if (!beginSplineDrag(scene, ownerId, sel, cam, viewW, viewH, uiScale, mouseX, mouseY, forcedPart)) {
        if (topoMutated) {
            *sd = origBefore;
            sel = origSel;
        }
        return false;
    }
    if (topoMutated) {
        splineBeforeData_      = origBefore;
        splineBeforeSel_       = origSel;
        splineTopologyMutated_ = true;
        scene.markCadDirty();
    }
    return true;
}

bool TransformGizmo::updateSplineDrag(SceneStore& scene,
                                      const spline_edit::SplineSelection& sel,
                                      const ViewportCamera& cam,
                                      u32 viewW,
                                      u32 viewH,
                                      f32 mouseX,
                                      f32 mouseY,
                                      bool tempQuantize,
                                      std::span<const CanonicalMesh> allMeshes,
                                      bool breakHandle,
                                      f32 visibleSurfaceDepth,
                                      bool checkSnapOcclusion) {
    if (!dragging_ || !splineDrag_ || !scene.isAlive(compOwnerId_)) return false;
    const Mat4d previous = lastValidWorldDelta_;

    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    const bool valid = computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, allMeshes, worldDelta, visibleSurfaceDepth, checkSnapOcclusion);
    if (valid) {
        moved_ = true;
        pivotKey_.markGesture();
    }

    if (dragPivotEdit_) {
        hasTempCompPivot_   = true;
        tempCompPivotWorld_ = worldDelta.transformPoint(startPivotWorld_);
        tempCompBasis_      = Mat4d::polarDecomposeBasis(Mat4d::mulAffine(worldDelta, startBasis_));
        return valid;
    }

    const auto same = [&](const Mat4d& d) { return std::equal(worldDelta.m, worldDelta.m + 16, d.m); };
    if (same(previous) && (!sel.activeHandle.isValid() || !splineHandleHasLatch_ ||
                           breakHandle == splineHandleBreakLatch_)) return valid;
    auto* sd = scene.splineDataMut(compOwnerId_);
    if (!sd) return false;
    const Mat4d localDelta = same(Mat4d::identity()) ? Mat4d::identity() :
        Mat4d::mulAffine(compOwnerWorldInv_, Mat4d::mulAffine(worldDelta, compOwnerWorld_));
    if (sel.activeHandle.isValid()) {
        if (!splineHandleHasLatch_) {
            splineHandleHasLatch_ = true;
            splineHandleBreakLatch_ = breakHandle;
        } else if (breakHandle != splineHandleBreakLatch_) {
            if (!splineControls_.relatch(sd->cage)) return false;
            splineHandleBreakLatch_ = breakHandle;
            splineHandleLatchDeltaInv_ = Mat4d::inverseAffine(splineHandleLastDelta_);
        }
        const Mat4d delta = Mat4d::mulAffine(localDelta, splineHandleLatchDeltaInv_);
        if (!splineControls_.apply(sd->cage, delta, breakHandle)) return false;
        splineHandleLastDelta_ = localDelta;
    } else if (!splineControls_.apply(sd->cage, localDelta)) {
        return false;
    }
    return valid;
}

bool TransformGizmo::endSplineDrag(SceneStore& scene,
                                   spline_edit::SplineSelection& sel,
                                   u32* outAutoWeldedVert,
                                   spline_edit::SplineSelection* outBeforeSel) {
    if (!dragging_ || !splineDrag_) return false;
    const GizmoPart finishedPart = activePart_;
    const bool wasPivotEdit = dragPivotEdit_;
    dragging_      = false;
    splineDrag_    = false;
    hasSnapTarget_ = false;
    hasStartCam_   = false;
    dragPivotEdit_ = false;
    activePart_    = GizmoPart::None;

    const auto* current = scene.isAlive(compOwnerId_) ? scene.splineData(compOwnerId_) : nullptr;
    if (wasPivotEdit || !moved_ || !current ||
        (!splineTopologyMutated_ && splineControls_.unchanged(current->cage, splineBeforeData_.cage))) {
        if (!wasPivotEdit && splineTopologyMutated_ && scene.isAlive(compOwnerId_)) {
            scene.restoreSplineDataNoUndo(compOwnerId_, splineBeforeData_, splineBeforeKind_, splineBeforeParamDesc_);
            sel = splineBeforeSel_;
        }
        splineControls_ = {};
        splineBeforeSel_.clear();
        splineBeforeParamDesc_.reset();
        splineTopologyMutated_ = false;
        moved_ = false;
        finishPivotGestureIfPending();
        return false;
    }

    if (hasTempCompPivot_) {
        tempCompPivotWorld_ = lastValidWorldDelta_.transformPoint(tempCompPivotWorld_);
        tempCompBasis_      = Mat4d::polarDecomposeBasis(Mat4d::mulAffine(lastValidWorldDelta_, tempCompBasis_));
    }

    SplineNodeData* sd = scene.splineDataMut(compOwnerId_);
    if (!sd) {
        finishPivotGestureIfPending();
        return false;
    }

    u32 weldedDest = kInvalidU32;
    if (isMovePart(finishedPart) && splineSingleVertex_ && splineSingleVertIdx_ != kInvalidU32) {
        weldedDest = spline_edit::autoWeldSplineVertex(sd->cage, splineSingleVertIdx_);
        if (weldedDest != kInvalidU32) {
            sel.vertices = {weldedDest};
            sel.segments.clear();
            sel.activeHandle.clear();
        }
    }
    if (outAutoWeldedVert) *outAutoWeldedVert = weldedDest;
    if (outBeforeSel) *outBeforeSel = splineBeforeSel_;

    SplineNodeData afterData = *sd;
    // Restore beforeData (and ParamSpline kind/desc if applicable) momentarily so setSplineData(..., true)
    // records exact before -> after Undo including ParamSpline restoration!
    scene.restoreSplineDataNoUndo(compOwnerId_, splineBeforeData_, splineBeforeKind_, splineBeforeParamDesc_);
    scene.setSplineData(compOwnerId_, afterData, true);

    splineControls_ = {};
    splineBeforeSel_.clear();
    splineBeforeParamDesc_.reset();
    splineTopologyMutated_ = false;
    moved_ = false;
    finishPivotGestureIfPending();
    return true;
}

void TransformGizmo::cancelSplineDrag(SceneStore& scene, spline_edit::SplineSelection* outSel) {
    if (!dragging_ || !splineDrag_) return;
    if (scene.isAlive(compOwnerId_)) {
        scene.restoreSplineDataNoUndo(compOwnerId_, splineBeforeData_, splineBeforeKind_, splineBeforeParamDesc_);
    }
    if (outSel && splineTopologyMutated_) {
        *outSel = splineBeforeSel_;
    }
    if (dragPivotEdit_) {
        hasTempCompPivot_   = beforeHasTempCompPivot_;
        tempCompPivotWorld_ = beforeTempCompPivotWorld_;
        tempCompBasis_      = beforeTempCompBasis_;
    }
    splineControls_ = {};
    splineBeforeSel_.clear();
    splineBeforeParamDesc_.reset();
    splineHandleHasLatch_  = false;
    splineTopologyMutated_ = false;
    hasStartCam_   = false;
    dragPivotEdit_ = false;
    dragging_      = false;
    splineDrag_    = false;
    hasSnapTarget_ = false;
    activePart_    = GizmoPart::None;
    moved_         = false;
    finishPivotGestureIfPending();
}

// =============================================================================
// Draw List Builder (Perspective & Orthographic, Object & Component modes + Snap indicator)
// =============================================================================

void TransformGizmo::buildDrawListFrame(Vec3d pivotWorld,
                                        const Mat4d& basis,
                                        bool allowScale,
                                        bool allowRotate,
                                        const ViewportCamera& cam,
                                        u32 viewW,
                                        u32 viewH,
                                        f32 uiScale,
                                        GizmoDrawList& outList,
                                        bool showHoverHighlight) const {
    outList.clear();

    Vec2f originPx{};
    if (!cam.projectWorldToScreen(pivotWorld, viewW, viewH, originPx)) return;

    const bool activeDragView = dragging_ && isActiveViewMatch(cam, viewW, viewH);
    const auto signs = activeDragView ? frozenSigns_ : computeReflectionSigns(pivotWorld, basis, cam);
    std::vector<ProjectedGizmoShape> shapes;
    buildProjectedFrameGizmoShapes(pivotWorld, basis, signs, allowScale, allowRotate,
                                   coordSpace_ == CoordSpace::Object, cam, viewW, viewH, uiScale, shapes);

    // Emit exact Frame HTML combined gizmo triangles (translucent idle, fully opaque on hover/active!)
    for (const auto& shape : shapes) {
        const bool active  = dragging_ && (activePart_ == shape.part);
        const bool hovered = showHoverHighlight && !dragging_ && (hoveredPart_ == shape.part);
        const f32  alpha   = (active || hovered) ? 1.0f : shape.idleAlpha;
        const u32  col     = packHexRgb(shape.hexRgb, alpha);
        for (const auto& t : shape.tris) {
            outList.tris.push_back({t[0], t[1], t[2], col});
        }
    }

    // Pivot Edit subtle center indicator when scale is disabled
    if (pivotEdit_ && !componentDrag_) {
        outList.quads.push_back({
            originPx, 6.0f * uiScale, 6.0f * uiScale, 1.8f * uiScale,
            packRgba8(255, 200, 70, 75), packRgba8(255, 214, 92, 240)
        });
    } else if (!allowScale) {
        outList.quads.push_back({
            originPx, 4.0f * uiScale, 4.0f * uiScale, 1.2f * uiScale,
            packRgba8(120, 215, 255, 200), packRgba8(20, 24, 32, 235)
        });
    }

    // HTML-parity active-drag feedback (rotate guide/rings/angle & move delta/distance/Persp snap guide ticks)
    if (dragging_ && isActiveViewMatch(cam, viewW, viewH)) {
        if (isRotatePart(activePart_)) {
            outList.lines.push_back({originPx, lastDragMousePx_, 1.0f * uiScale, packRgba8(255, 255, 255, 230)});
            if (quantizeEnabled_) {
                constexpr int kRingSegs = 48;
                const f32 radii[2] = {205.0f * uiScale, 410.0f * uiScale};
                const u32 ringCol = packRgba8(170, 170, 170, 72);
                for (f32 r : radii) {
                    for (int s = 0; s < kRingSegs; ++s) {
                        const f32 a0 = (2.0f * kPiF) * (static_cast<f32>(s) / kRingSegs);
                        const f32 a1 = (2.0f * kPiF) * (static_cast<f32>(s + 1) / kRingSegs);
                        outList.lines.push_back({
                            {originPx.x + std::cos(a0) * r, originPx.y + std::sin(a0) * r},
                            {originPx.x + std::cos(a1) * r, originPx.y + std::sin(a1) * r},
                            1.0f * uiScale, ringCol
                        });
                    }
                }
            }
            if (moved_) {
                char buf[64]{};
                std::snprintf(buf, sizeof(buf), "%.1f\xC2\xB0", lastRotateAngleDeg_);
                std::string txt(buf);
                if (txt == "-0.0\xC2\xB0") txt = "0.0\xC2\xB0";
                outList.labels.push_back({
                    {lastDragMousePx_.x + 12.0f * uiScale, lastDragMousePx_.y - 12.0f * uiScale},
                    std::move(txt),
                    packRgba8(0xDD, 0xDD, 0xDD, 255),
                    11.0f * uiScale
                });
            }
        } else if (isMovePart(activePart_)) {
            const Vec3d endWorld = startPivotWorld_ + lastMoveDeltaWorld_;
            Vec2f startPx{}, endPx{};
            if (moved_ &&
                cam.projectWorldToScreen(startPivotWorld_, viewW, viewH, startPx) &&
                cam.projectWorldToScreen(endWorld, viewW, viewH, endPx)) {
                outList.lines.push_back({startPx, endPx, 1.0f * uiScale, packRgba8(0xDD, 0xDD, 0xDD, 64)});
                constexpr std::array<u32, 3> kAxisLabelCols = {
                    packRgba8(0xFF, 0x7B, 0x70, 255),
                    packRgba8(0x80, 0xD9, 0x90, 255),
                    packRgba8(0x7F, 0xBC, 0xFF, 255)
                };
                int row = 0;
                for (int axis = 0; axis < 3; ++axis) {
                    const f64 val = dot(lastMoveDeltaWorld_, basisAxis(startBasis_, axis)) * displayUnitScale_;
                    if (std::abs(val) < 1e-7) continue;
                    char buf[64]{};
                    std::snprintf(buf, sizeof(buf), "%.5g", val);
                    std::string txt(buf);
                    if (txt == "-0") txt = "0";
                    outList.labels.push_back({
                        {endPx.x + 14.0f * uiScale, endPx.y + (16.0f + static_cast<f32>(row++) * 15.0f) * uiScale},
                        std::move(txt),
                        kAxisLabelCols[static_cast<size_t>(axis)],
                        11.0f * uiScale
                    });
                }
            }
            if (snapEnabled_ && !cam.isOrtho() && activePart_ != GizmoPart::MoveScreen) {
                const f64 step = computeSnapGuideStep(startPivotWorld_, cam, viewH);
                constexpr int kHalf = 3;
                const u32 guideCol = packRgba8(0x66, 0x66, 0x66, 64);
                if (activePart_ == GizmoPart::MoveX || activePart_ == GizmoPart::MoveY || activePart_ == GizmoPart::MoveZ) {
                    const Vec3d axis = basisAxis(startBasis_, axisIndexForPart(activePart_));
                    const Vec3f cf = cam.forward();
                    const Vec3d viewDir = normalize(Vec3d{cf.x, cf.y, cf.z});
                    const Vec3d cr = cross(axis, viewDir);
                    const Vec3d perp = (length(cr) > 1e-9 ? normalize(cr) : Vec3d{0.0, 1.0, 0.0}) *
                                       (8.0 * cam.worldPerPixelAt(startPivotWorld_, std::max(viewH, 1u)) * static_cast<f64>(uiScale));
                    const f64 offset = std::round(dot(endWorld, axis) / step) * step - dot(startPivotWorld_, axis);
                    for (int i = -kHalf; i <= kHalf; ++i) {
                        const Vec3d p = startPivotWorld_ + axis * (offset + static_cast<f64>(i) * step);
                        Vec2f pa{}, pb{};
                        if (cam.projectWorldToScreen(p - perp, viewW, viewH, pa) &&
                            cam.projectWorldToScreen(p + perp, viewW, viewH, pb)) {
                            outList.lines.push_back({pa, pb, 1.0f * uiScale, guideCol});
                        }
                    }
                } else {
                    const int normalAxis = (activePart_ == GizmoPart::PlaneXY) ? 2 : ((activePart_ == GizmoPart::PlaneXZ) ? 1 : 0);
                    const Vec3d u = basisAxis(startBasis_, (normalAxis + 1) % 3);
                    const Vec3d v = basisAxis(startBasis_, (normalAxis + 2) % 3);
                    const f64 cu = std::round(dot(endWorld, u) / step) * step - dot(startPivotWorld_, u);
                    const f64 cv = std::round(dot(endWorld, v) / step) * step - dot(startPivotWorld_, v);
                    const f64 span = static_cast<f64>(kHalf) * step;
                    for (int i = -kHalf; i <= kHalf; ++i) {
                        const f64 off = static_cast<f64>(i) * step;
                        Vec2f p0{}, p1{};
                        if (cam.projectWorldToScreen(startPivotWorld_ + u * (cu + off) + v * (cv - span), viewW, viewH, p0) &&
                            cam.projectWorldToScreen(startPivotWorld_ + u * (cu + off) + v * (cv + span), viewW, viewH, p1)) {
                            outList.lines.push_back({p0, p1, 1.0f * uiScale, guideCol});
                        }
                        if (cam.projectWorldToScreen(startPivotWorld_ + u * (cu - span) + v * (cv + off), viewW, viewH, p0) &&
                            cam.projectWorldToScreen(startPivotWorld_ + u * (cu + span) + v * (cv + off), viewW, viewH, p1)) {
                            outList.lines.push_back({p0, p1, 1.0f * uiScale, guideCol});
                        }
                    }
                }
            }
        }
    }
}

void TransformGizmo::buildDrawList(const SceneStore& scene,
                                   const ViewportCamera& cam,
                                   u32 viewW,
                                   u32 viewH,
                                   f32 uiScale,
                                   GizmoDrawList& outList,
                                   bool showHoverHighlight) const {
    outList.clear();
    Vec3d pivotWorld{};
    Mat4d basis = Mat4d::identity();
    if (!computeFrame(scene, pivotWorld, basis)) return;
    buildDrawListFrame(pivotWorld, basis, !pivotEdit_, true, cam, viewW, viewH, uiScale, outList, showHoverHighlight);
}

void TransformGizmo::buildSceneHelpersDrawList(const SceneStore& scene,
                                               const ViewportCamera& cam,
                                               u32 viewW,
                                               u32 viewH,
                                               f32 uiScale,
                                               EntityId excludeCameraId,
                                               GizmoDrawList& outList) {
    const u32 n = scene.count();
    if (n == 0 || viewW == 0 || viewH == 0 || !scene.hasSceneHelpers()) return;

    std::vector<u32> helperSlots;
    scene.collectHelperSlots(helperSlots);
    if (helperSlots.empty()) return;

    const auto& ids    = scene.entityIds();
    const auto& kinds  = scene.kinds();
    const auto& flags  = scene.flags();
    const auto& worlds = scene.worldTransforms();

    auto emitSeg = [&](Vec3d a, Vec3d b, f32 thick, u32 col) {
        Vec2f sa{}, sb{};
        if (cam.projectWorldToScreen(a, viewW, viewH, sa) &&
            cam.projectWorldToScreen(b, viewW, viewH, sb)) {
            outList.lines.push_back({sa, sb, thick * uiScale, col});
        }
    };

    auto emitCircle = [&](Vec3d center, Vec3d uAxis, Vec3d vAxis, f64 radius, u32 segs, f32 thick, u32 col) {
        Vec3d prev = center + uAxis * radius;
        for (u32 s = 1; s <= segs; ++s) {
            const f64 ang = (2.0 * kPiD * static_cast<f64>(s)) / static_cast<f64>(segs);
            const Vec3d cur = center + uAxis * (radius * std::cos(ang)) + vAxis * (radius * std::sin(ang));
            emitSeg(prev, cur, thick, col);
            prev = cur;
        }
    };

    for (u32 i : helperSlots) {
        if (i >= n) continue;
        const EntityKind k = kinds[i];
        if (k != EntityKind::Light && k != EntityKind::Camera && k != EntityKind::Target) continue;
        if (!scene.isSlotVisibleEffective(i)) continue;
        if (ids[i] == excludeCameraId) continue;

        const bool isSel = (flags[i] & kEntitySelected) != 0;
        const bool isEn  = (flags[i] & kEntityEnabled) != 0;
        const Mat4d& w   = worlds[i];
        const Vec3d orig = w.translationVec();
        const Vec3d axX  = normalize(w.transformVector({1.0, 0.0, 0.0}));
        const Vec3d axY  = normalize(w.transformVector({0.0, 1.0, 0.0}));
        const Vec3d axZ  = normalize(w.transformVector({0.0, 0.0, 1.0}));

        // Screen-stable helper size (scales gracefully with camera distance)
        const f64 s = std::clamp(cam.worldPerPixelAt(orig, viewH) * 28.0 * static_cast<f64>(uiScale), 0.12, 25.0);

        if (k == EntityKind::Light) {
            const auto* lp = scene.lightParams(ids[i]);
            if (lp && !lp->showHelper) continue;
            const u32 baseCol = isSel
                                    ? packRgba8(255, 232, 92, 255)
                                    : (isEn ? packRgba8(255, 204, 72, 215) : packRgba8(136, 132, 118, 165));
            const f32 th = isSel ? 1.8f : 1.25f;

            if (!lp || lp->kind == LightKind::Directional) {
                // Sun core + 8 radial rays + directional light emission beam along +axX (matches HTML nativeHelperShape!)
                emitCircle(orig, axY, axZ, s * 0.42, 16, th, baseCol);
                for (int r = 0; r < 8; ++r) {
                    const f64 a = static_cast<f64>(r) * (kPiD * 0.25);
                    const Vec3d d = axY * std::cos(a) + axZ * std::sin(a);
                    emitSeg(orig + d * (s * 0.52), orig + d * (s * 0.82), th * 0.85f, baseCol);
                }
                const Vec3d tip = orig + axX * (s * 2.2);
                emitSeg(orig, tip, th, baseCol);
                emitSeg(tip, tip - axX * (s * 0.45) + axZ * (s * 0.22), th, baseCol);
                emitSeg(tip, tip - axX * (s * 0.45) - axZ * (s * 0.22), th, baseCol);
            } else {
                // Point light: 3 orthogonal bulb rings + soft shadow radius ring when selected
                emitCircle(orig, axX, axY, s * 0.45, 16, th, baseCol);
                emitCircle(orig, axY, axZ, s * 0.45, 16, th, baseCol);
                emitCircle(orig, axZ, axX, s * 0.45, 16, th, baseCol);
                if (isSel && lp->radius > 0.01f) {
                    const u32 radCol = packRgba8(255, 224, 120, 120);
                    emitCircle(orig, axX, axZ, static_cast<f64>(lp->radius), 24, 1.0f, radCol);
                }
            }
            Vec2f sp{};
            if (cam.projectWorldToScreen(orig, viewW, viewH, sp)) {
                outList.quads.push_back({sp, 3.5f * uiScale, 3.5f * uiScale, 1.0f * uiScale, baseCol, packRgba8(24, 24, 30, 220)});
            }
        } else if (k == EntityKind::Camera) {
            const auto* cp = scene.cameraParams(ids[i]);
            const f64 fovRad = (cp ? cp->fovDeg : 45.0) * (kPiD / 180.0);
            const f64 aspect = (cp && cp->resY > 0) ? (static_cast<f64>(cp->resX) / static_cast<f64>(cp->resY)) : (16.0 / 9.0);
            const u32 camCol = isSel ? packRgba8(102, 228, 255, 255) : packRgba8(92, 168, 232, 200);
            const f32 th = isSel ? 1.8f : 1.25f;

            // Canonical Frame Camera axes: +X = forward, +Y = up, +Z = -screenRight (det = +1).
            const Vec3d fwd   = axX;
            const Vec3d right = -axZ;
            const Vec3d up    = axY;
            const f64 dNear = s * 0.35;
            const f64 dFar  = s * 2.10;
            const f64 hFar  = dFar * std::tan(fovRad * 0.5);
            const f64 wFar  = hFar * aspect;
            const f64 bw    = s * 0.32;
            const f64 bh    = s * 0.22;

            // Small camera body back rectangle
            const Vec3d backC = orig - fwd * dNear;
            const Vec3d b00 = backC - right * bw - up * bh;
            const Vec3d b10 = backC + right * bw - up * bh;
            const Vec3d b11 = backC + right * bw + up * bh;
            const Vec3d b01 = backC - right * bw + up * bh;
            emitSeg(b00, b10, th, camCol); emitSeg(b10, b11, th, camCol);
            emitSeg(b11, b01, th, camCol); emitSeg(b01, b00, th, camCol);

            // Frustum far corners
            const Vec3d farC = orig + fwd * dFar;
            const Vec3d f00 = farC - right * wFar - up * hFar;
            const Vec3d f10 = farC + right * wFar - up * hFar;
            const Vec3d f11 = farC + right * wFar + up * hFar;
            const Vec3d f01 = farC - right * wFar + up * hFar;

            emitSeg(orig, f00, th, camCol); emitSeg(orig, f10, th, camCol);
            emitSeg(orig, f11, th, camCol); emitSeg(orig, f01, th, camCol);
            emitSeg(f00, f10, th, camCol);  emitSeg(f10, f11, th, camCol);
            emitSeg(f11, f01, th, camCol);  emitSeg(f01, f00, th, camCol);

            // Up-direction indicator triangle above lens
            const Vec3d upBaseL = farC - right * (wFar * 0.35) + up * (hFar * 1.08);
            const Vec3d upBaseR = farC + right * (wFar * 0.35) + up * (hFar * 1.08);
            const Vec3d upTip   = farC + up * (hFar * 1.48);
            emitSeg(upBaseL, upBaseR, th, camCol);
            emitSeg(upBaseR, upTip, th, camCol);
            emitSeg(upTip, upBaseL, th, camCol);
        } else if (k == EntityKind::Target) {
            const auto* tp = scene.targetParams(ids[i]);
            const u32 tgtCol = isSel ? packRgba8(255, 178, 86, 255) : packRgba8(224, 146, 72, 195);
            const f32 th = isSel ? 1.7f : 1.15f;
            // Diamond crosshair
            const f64 r = s * 0.45;
            emitSeg(orig - axX * r, orig + axX * r, th, tgtCol);
            emitSeg(orig - axY * r, orig + axY * r, th, tgtCol);
            emitSeg(orig - axZ * r, orig + axZ * r, th, tgtCol);
            // Frame contract: Target's `object` (`tp->targetGuid`) is the constrained owner whose pivot aims at Target `orig`!
            if (tp && tp->targetGuid.isValid()) {
                const EntityId ownerId = scene.findByGuid(tp->targetGuid);
                if (ownerId.isValid() && scene.isAlive(ownerId)) {
                    const u32 oSlot = scene.toDense(ownerId);
                    const Mat4d ownerPivotW = Mat4d::mulAffine(scene.worldTransforms()[oSlot], scene.localPivots()[oSlot]);
                    emitSeg(ownerPivotW.translationVec(), orig, 1.15f, packRgba8(255, 168, 76, 170));
                }
            }
        }
    }
}

EntityId TransformGizmo::pickSceneHelper(const SceneStore& scene,
                                         const ViewportCamera& cam,
                                         u32 viewW,
                                         u32 viewH,
                                         f32 uiScale,
                                         f32 mouseX,
                                         f32 mouseY,
                                         EntityId excludeCameraId,
                                         f32* outViewDepth) {
    const u32 n = scene.count();
    if (n == 0 || viewW == 0 || viewH == 0 || !scene.hasSceneHelpers()) return EntityId::invalid();

    std::vector<u32> helperSlots;
    scene.collectHelperSlots(helperSlots);
    if (helperSlots.empty()) return EntityId::invalid();

    const auto& ids    = scene.entityIds();
    const auto& kinds  = scene.kinds();
    const auto& worlds = scene.worldTransforms();

    const f32 hitRad = 11.0f * std::max(uiScale, 1.0f);
    f32 bestDist = hitRad;
    f32 bestDepth = 1e30f;
    EntityId winner = EntityId::invalid();

    auto testPt = [&](EntityId eid, Vec3d wPt) {
        Vec2f p{};
        f32 depth = 0.0f;
        if (!cam.projectWorldToScreen(wPt, viewW, viewH, p, &depth)) return;
        const f32 d = std::hypot(p.x - mouseX, p.y - mouseY);
        if (d <= bestDist && (!winner.isValid() || d < bestDist - 0.5f || depth < bestDepth)) {
            bestDist = d;
            bestDepth = depth;
            winner = eid;
        }
    };

    auto testSeg = [&](EntityId eid, Vec3d a, Vec3d b) {
        Vec2f sa{}, sb{};
        f32 da = 0.0f, db = 0.0f;
        if (!cam.projectWorldToScreen(a, viewW, viewH, sa, &da) ||
            !cam.projectWorldToScreen(b, viewW, viewH, sb, &db)) return;
        const f32 abx = sb.x - sa.x;
        const f32 aby = sb.y - sa.y;
        const f32 l2 = abx * abx + aby * aby;
        const f32 t = (l2 > 1e-6f) ? std::clamp(((mouseX - sa.x) * abx + (mouseY - sa.y) * aby) / l2, 0.0f, 1.0f) : 0.0f;
        const f32 qx = sa.x + abx * t;
        const f32 qy = sa.y + aby * t;
        const f32 d = std::hypot(mouseX - qx, mouseY - qy);
        const f32 qd = da + (db - da) * t;
        if (d <= bestDist && (!winner.isValid() || d < bestDist - 0.5f || qd < bestDepth)) {
            bestDist = d;
            bestDepth = qd;
            winner = eid;
        }
    };

    auto testCircle = [&](EntityId eid, Vec3d center, Vec3d uAxis, Vec3d vAxis, f64 radius, u32 segs) {
        Vec3d prev = center + uAxis * radius;
        for (u32 s = 1; s <= segs; ++s) {
            const f64 ang = (2.0 * kPiD * static_cast<f64>(s)) / static_cast<f64>(segs);
            const Vec3d cur = center + uAxis * (radius * std::cos(ang)) + vAxis * (radius * std::sin(ang));
            testSeg(eid, prev, cur);
            prev = cur;
        }
    };

    for (u32 i : helperSlots) {
        if (i >= n) continue;
        const EntityKind k = kinds[i];
        if (k != EntityKind::Light && k != EntityKind::Camera && k != EntityKind::Target) continue;
        if (!scene.isSlotVisibleEffective(i)) continue;
        const EntityId eid = ids[i];
        if (eid == excludeCameraId) continue;

        const Mat4d& w   = worlds[i];
        const Vec3d orig = w.translationVec();
        const Vec3d axX  = normalize(w.transformVector({1.0, 0.0, 0.0}));
        const Vec3d axY  = normalize(w.transformVector({0.0, 1.0, 0.0}));
        const Vec3d axZ  = normalize(w.transformVector({0.0, 0.0, 1.0}));
        const f64 s = std::clamp(cam.worldPerPixelAt(orig, viewH) * 28.0 * static_cast<f64>(uiScale), 0.12, 25.0);

        if (k == EntityKind::Light) {
            const auto* lp = scene.lightParams(eid);
            if (lp && !lp->showHelper) continue;
            testPt(eid, orig);
            if (!lp || lp->kind == LightKind::Directional) {
                testCircle(eid, orig, axY, axZ, s * 0.42, 12);
                for (int r = 0; r < 8; ++r) {
                    const f64 a = static_cast<f64>(r) * (kPiD * 0.25);
                    const Vec3d d = axY * std::cos(a) + axZ * std::sin(a);
                    testSeg(eid, orig + d * (s * 0.52), orig + d * (s * 0.82));
                }
                const Vec3d tip = orig + axX * (s * 2.2);
                testSeg(eid, orig, tip);
                testSeg(eid, tip, tip - axX * (s * 0.45) + axZ * (s * 0.22));
                testSeg(eid, tip, tip - axX * (s * 0.45) - axZ * (s * 0.22));
            } else {
                testCircle(eid, orig, axX, axY, s * 0.45, 12);
                testCircle(eid, orig, axY, axZ, s * 0.45, 12);
                testCircle(eid, orig, axZ, axX, s * 0.45, 12);
            }
        } else if (k == EntityKind::Camera) {
            const auto* cp = scene.cameraParams(eid);
            const f64 fovRad = (cp ? cp->fovDeg : 45.0) * (kPiD / 180.0);
            const f64 aspect = (cp && cp->resY > 0) ? (static_cast<f64>(cp->resX) / static_cast<f64>(cp->resY)) : (16.0 / 9.0);
            const Vec3d fwd   = axX;
            const Vec3d right = -axZ;
            const Vec3d up    = axY;
            const f64 dFar = s * 2.10;
            const f64 hFar = dFar * std::tan(fovRad * 0.5);
            const f64 wFar = hFar * aspect;
            const Vec3d farC = orig + fwd * dFar;
            const Vec3d f00 = farC - right * wFar - up * hFar;
            const Vec3d f10 = farC + right * wFar - up * hFar;
            const Vec3d f11 = farC + right * wFar + up * hFar;
            const Vec3d f01 = farC - right * wFar + up * hFar;
            testPt(eid, orig);
            testSeg(eid, orig, f00); testSeg(eid, orig, f10);
            testSeg(eid, orig, f11); testSeg(eid, orig, f01);
            testSeg(eid, f00, f10);  testSeg(eid, f10, f11);
            testSeg(eid, f11, f01);  testSeg(eid, f01, f00);
        } else if (k == EntityKind::Target) {
            const f64 r = s * 0.45;
            testPt(eid, orig);
            testSeg(eid, orig - axX * r, orig + axX * r);
            testSeg(eid, orig - axY * r, orig + axY * r);
            testSeg(eid, orig - axZ * r, orig + axZ * r);
        }
    }

    if (winner.isValid() && outViewDepth) *outViewDepth = bestDepth;
    return winner;
}

void TransformGizmo::appendCubicProjectionBox(const Mat4d& worldProjFrame,
                                              const ViewportCamera& cam,
                                              u32 viewW,
                                              u32 viewH,
                                              f32 uiScale,
                                              GizmoDrawList& outList) {
    if (viewW == 0 || viewH == 0) return;
    static constexpr Vec3d kCorners[8] = {
        {-0.5, -0.5, -0.5}, {+0.5, -0.5, -0.5}, {+0.5, +0.5, -0.5}, {-0.5, +0.5, -0.5},
        {-0.5, -0.5, +0.5}, {+0.5, -0.5, +0.5}, {+0.5, +0.5, +0.5}, {-0.5, +0.5, +0.5},
    };
    static constexpr int kEdges[12][2] = {
        {0,1}, {1,2}, {2,3}, {3,0},
        {4,5}, {5,6}, {6,7}, {7,4},
        {0,4}, {1,5}, {2,6}, {3,7},
    };
    Vec3d wc[8];
    for (int i = 0; i < 8; ++i) wc[i] = worldProjFrame.transformPoint(kCorners[i]);

    const u32 col = packRgba8(0x83, 0xD9, 0xE9, 235); // Exact HTML #83d9e9 dashed projection box
    const f32 th  = std::max(1.0f, 1.0f * uiScale);
    const f32 dashPx = 4.0f * std::max(uiScale, 1.0f);
    const f32 gapPx  = 3.0f * std::max(uiScale, 1.0f);
    const f32 period = dashPx + gapPx;

    for (const auto& e : kEdges) {
        Vec2f sa{}, sb{};
        if (!cam.projectWorldToScreen(wc[e[0]], viewW, viewH, sa) ||
            !cam.projectWorldToScreen(wc[e[1]], viewW, viewH, sb)) {
            continue;
        }
        const f32 dx = sb.x - sa.x, dy = sb.y - sa.y;
        const f32 len = std::hypot(dx, dy);
        if (len < 1.0f) continue;
        const f32 ux = dx / len, uy = dy / len;
        for (f32 t = 0.0f; t < len; t += period) {
            const f32 t1 = std::min(t + dashPx, len);
            outList.lines.push_back({
                {sa.x + ux * t,  sa.y + uy * t},
                {sa.x + ux * t1, sa.y + uy * t1},
                th, col
            });
        }
    }
}

bool TransformGizmo::beginUvProjectionDrag(const Mat4d& ownerWorld,
                                           const Mat4d& localProj,
                                           const ViewportCamera& cam,
                                           u32 viewW,
                                           u32 viewH,
                                           f32 uiScale,
                                           f32 mouseX,
                                           f32 mouseY,
                                           GizmoPart forcedPart) {
    const Mat4d worldProj = Mat4d::mulAffine(ownerWorld, localProj);
    const Vec3d pivot     = worldProj.translationVec();
    const Mat4d basis     = (coordSpace_ == CoordSpace::Object) ? Mat4d::polarDecomposeBasis(worldProj) : Mat4d::identity();
    const GizmoPart part  = (forcedPart != GizmoPart::None)
                                ? forcedPart
                                : hitTestFrame(pivot, basis, true, true, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;

    dragging_           = true;
    componentDrag_      = false;
    splineDrag_         = false;
    uvProjDrag_         = true;
    uvProjMutated_      = false;
    ctrlDuplicated_     = false;
    moved_              = false;
    dragPivotEdit_      = false;
    startCam_           = cam;
    startViewW_         = viewW;
    startViewH_         = viewH;
    hasStartCam_        = true;
    activePart_         = part;
    hoveredPart_        = part;
    startPivotWorld_    = pivot;
    startBasis_         = basis;
    startUiScale_       = std::max(uiScale, 1.0f);
    startMouseX_        = mouseX;
    startMouseY_        = mouseY;
    lastDragMousePx_    = {mouseX, mouseY};
    lastMoveDeltaWorld_ = {0.0, 0.0, 0.0};
    lastValidWorldDelta_ = Mat4d::identity();
    hasSnapTarget_      = false;
    uvProjOwnerWorld_    = ownerWorld;
    uvProjOwnerWorldInv_ = Mat4d::inverseAffine(ownerWorld);
    uvProjStartLocal_    = localProj;
    uvProjStartWorld_    = worldProj;
    uvProjCurrentLocal_  = localProj;

    const f64 wpp = cam.worldPerPixelAt(pivot, viewH);
    startWorldSize_ = std::max(wpp * static_cast<f64>(kGizmoArmDip * std::max(uiScale, 1.0f)), 1e-4);
    frozenSigns_    = computeReflectionSigns(pivot, basis, cam);

    // Measure projection cube [-0.5, 0.5]^3 extents along gizmo basis for linear boundary scaling!
    f64 minDot[3] = {1e30, 1e30, 1e30}, maxDot[3] = {-1e30, -1e30, -1e30};
    for (int i = 0; i < 3; ++i) { startScaleSpan_[i] = 0.0; startScaleFlat_[i] = false; }
    f64 worldMaxAbs = 0.0;
    for (int c = 0; c < 8; ++c) {
        const Vec3d lp{(c & 1) ? 0.5 : -0.5, (c & 2) ? 0.5 : -0.5, (c & 4) ? 0.5 : -0.5};
        const Vec3d wp = worldProj.transformPoint(lp);
        const Vec3d rel = wp - pivot;
        worldMaxAbs = std::max({worldMaxAbs, std::abs(rel.x), std::abs(rel.y), std::abs(rel.z)});
        for (int i = 0; i < 3; ++i) {
            const f64 d = dot(rel, basisAxis(basis, i));
            minDot[i] = std::min(minDot[i], d);
            maxDot[i] = std::max(maxDot[i], d);
            startScaleSpan_[i] = std::max(startScaleSpan_[i], std::abs(d));
        }
    }
    const f64 minSizeFloor = std::max(1e-20, worldMaxAbs) * (1.0 / 1048576.0);
    for (int i = 0; i < 3; ++i) {
        const f64 ext = std::max(0.0, maxDot[i] - minDot[i]);
        startScaleSpan_[i] = std::max(startScaleSpan_[i], 1e-4);
        startScaleSize_[i] = std::max(ext, startScaleSpan_[i] * 2.0);
        startMinScale_[i]  = std::max(1e-20, minSizeFloor);
    }

    initDragRayAnchor(cam, viewW, viewH, mouseX, mouseY, part, forcedPart != GizmoPart::None, false);
    return true;
}

bool TransformGizmo::updateUvProjectionDrag(const ViewportCamera& cam,
                                            u32 viewW,
                                            u32 viewH,
                                            f32 mouseX,
                                            f32 mouseY,
                                            bool tempQuantize,
                                            Mat4d& outLocalProj) {
    if (!dragging_ || !uvProjDrag_) return false;
    lastDragMousePx_ = {mouseX, mouseY};
    const bool useQ = quantizeEnabled_ || tempQuantize;
    Mat4d worldDelta = Mat4d::identity();
    if (!computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, false, nullptr, {}, worldDelta, -1.0f, false)) {
        outLocalProj = uvProjCurrentLocal_;
        return false;
    }
    lastValidWorldDelta_ = worldDelta;
    const Mat4d newWorldProj = Mat4d::mulAffine(worldDelta, uvProjStartWorld_);
    uvProjCurrentLocal_ = Mat4d::mulAffine(uvProjOwnerWorldInv_, newWorldProj);
    uvProjMutated_ = true;
    outLocalProj = uvProjCurrentLocal_;
    return true;
}

bool TransformGizmo::endUvProjectionDrag(Mat4d& outBeforeLocalProj, Mat4d& outAfterLocalProj) {
    if (!dragging_ || !uvProjDrag_) return false;
    const bool mutated = uvProjMutated_;
    outBeforeLocalProj = uvProjStartLocal_;
    outAfterLocalProj  = uvProjCurrentLocal_;
    dragging_          = false;
    uvProjDrag_        = false;
    uvProjMutated_     = false;
    activePart_        = GizmoPart::None;
    return mutated;
}

Mat4d TransformGizmo::cancelUvProjectionDrag() {
    const Mat4d orig = uvProjStartLocal_;
    dragging_      = false;
    uvProjDrag_    = false;
    uvProjMutated_ = false;
    activePart_    = GizmoPart::None;
    return orig;
}

} // namespace frame::editor
