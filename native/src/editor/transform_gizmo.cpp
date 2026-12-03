#include "editor/transform_gizmo.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor {

namespace {

constexpr f32 kGizmoArmDip      = 78.0f;
constexpr f32 kGizmoScaleExtDip = 96.0f;
constexpr f32 kGizmoPlaneInner  = 0.24f;
constexpr f32 kGizmoPlaneOuter  = 0.46f;
constexpr f32 kGizmoArcRadius   = 0.72f;
constexpr f32 kGizmoCenterDip   = 9.0f;
constexpr f32 kIdleAlpha        = 0.78f;

f32 distPointToSegment(Vec2f p, Vec2f a, Vec2f b) {
    const Vec2f ab = b - a;
    const f32 len2 = ab.x * ab.x + ab.y * ab.y;
    if (len2 < 1e-6f) {
        const Vec2f d = p - a;
        return std::sqrt(d.x * d.x + d.y * d.y);
    }
    const f32 t = std::clamp(((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / len2, 0.0f, 1.0f);
    const Vec2f proj = a + ab * t;
    const Vec2f d = p - proj;
    return std::sqrt(d.x * d.x + d.y * d.y);
}

bool pointInTriangle2D(Vec2f p, Vec2f a, Vec2f b, Vec2f c) {
    auto sgn = [](Vec2f p1, Vec2f p2, Vec2f p3) -> f32 {
        return (p1.x - p3.x) * (p2.y - p3.y) - (p2.x - p3.x) * (p1.y - p3.y);
    };
    const f32 d1 = sgn(p, a, b);
    const f32 d2 = sgn(p, b, c);
    const f32 d3 = sgn(p, c, a);
    const bool hasNeg = (d1 < 0.0f) || (d2 < 0.0f) || (d3 < 0.0f);
    const bool hasPos = (d1 > 0.0f) || (d2 > 0.0f) || (d3 > 0.0f);
    return !(hasNeg && hasPos);
}

u32 applyAlpha(u32 rgba, f32 alphaScale) {
    const u8 r = static_cast<u8>(rgba & 0xFFu);
    const u8 g = static_cast<u8>((rgba >> 8) & 0xFFu);
    const u8 b = static_cast<u8>((rgba >> 16) & 0xFFu);
    const u8 a = static_cast<u8>(std::clamp(static_cast<f32>((rgba >> 24) & 0xFFu) * alphaScale, 0.0f, 255.0f));
    return packRgba8(r, g, b, a);
}

Vec3d basisAxis(const Mat4d& b, int idx) {
    return {b.m[idx * 4 + 0], b.m[idx * 4 + 1], b.m[idx * 4 + 2]};
}

} // namespace

bool TransformGizmo::intersectRayPlane(Vec3d rayOrigin, Vec3d rayDir, Vec3d planePt, Vec3d planeNormal, Vec3d& outHit) {
    const f64 denom = dot(rayDir, planeNormal);
    if (std::abs(denom) < 1e-8) return false;
    const f64 t = dot(planePt - rayOrigin, planeNormal) / denom;
    if (t < 0.0) return false;
    outHit = rayOrigin + rayDir * t;
    return true;
}

f64 TransformGizmo::closestParamOnAxis(Vec3d rayOrigin, Vec3d rayDir, Vec3d axisOrigin, Vec3d axisDir) {
    // Closest point on line (axisOrigin + s * axisDir) to ray (rayOrigin + t * rayDir)
    const Vec3d w0 = axisOrigin - rayOrigin;
    const f64 b = dot(axisDir, rayDir);
    const f64 d = dot(axisDir, w0);
    const f64 e = dot(rayDir, w0);
    const f64 denom = 1.0 - b * b;
    if (std::abs(denom) < 1e-8) return 0.0;
    return (b * e - d) / denom;
}

std::array<f64, 3> TransformGizmo::computeReflectionSigns(Vec3d pivotWorld, const Mat4d& basis, const ViewportCamera& cam) const {
    const Vec3d toCam = normalize(cam.positionWorld() - pivotWorld);
    std::array<f64, 3> signs{1.0, 1.0, 1.0};
    for (int i = 0; i < 3; ++i) {
        const Vec3d ax = basisAxis(basis, i);
        signs[i] = (dot(ax, toCam) >= -0.05) ? 1.0 : -1.0;
    }
    return signs;
}

bool TransformGizmo::computeFrame(const SceneStore& scene, Vec3d& outPivotWorld, Mat4d& outBasis) const {
    if (scene.selectedCount() == 0) return false;

    const EntityId primary = scene.selectedEntity();
    if (!primary.isValid() || !scene.isAlive(primary)) return false;

    const u32 pSlot = scene.toDense(primary);
    const Mat4d& primaryWorld = scene.worldTransforms()[pSlot];
    const Mat4d& primaryPivot = scene.localPivots()[pSlot];
    const Mat4d primaryPivotWorld = Mat4d::mulAffine(primaryWorld, primaryPivot);

    if (scene.selectedCount() == 1) {
        outPivotWorld = primaryPivotWorld.translationVec();
    } else {
        // Multi-selection pivot = centroid of selected roots' world pivots
        const auto roots = scene.selectedRoots();
        Vec3d sum{0.0, 0.0, 0.0};
        for (EntityId id : roots) {
            const u32 s = scene.toDense(id);
            const Mat4d pw = Mat4d::mulAffine(scene.worldTransforms()[s], scene.localPivots()[s]);
            sum = sum + pw.translationVec();
        }
        outPivotWorld = roots.empty() ? primaryPivotWorld.translationVec()
                                      : (sum * (1.0 / static_cast<f64>(roots.size())));
    }

    if (coordSpace_ == CoordSpace::Object || pivotEdit_) {
        // Polar decomposition supplies orthonormal basis without accumulating shear!
        outBasis = Mat4d::polarDecomposeBasis(primaryPivotWorld);
    } else {
        outBasis = Mat4d::identity();
    }
    return true;
}

GizmoPart TransformGizmo::hitTest(const SceneStore& scene,
                                  const ViewportCamera& cam,
                                  u32 viewW,
                                  u32 viewH,
                                  f32 uiScale,
                                  f32 mouseX,
                                  f32 mouseY) {
    if (dragging_) return activePart_;

    Vec3d pivotWorld{};
    Mat4d basis = Mat4d::identity();
    if (!computeFrame(scene, pivotWorld, basis)) {
        hoveredPart_ = GizmoPart::None;
        return GizmoPart::None;
    }

    Vec2f originPx{};
    if (!cam.projectWorldToScreen(pivotWorld, viewW, viewH, originPx)) {
        hoveredPart_ = GizmoPart::None;
        return GizmoPart::None;
    }

    const f64 wpp = cam.worldPerPixelAt(pivotWorld, viewH);
    const f64 armWorld = wpp * static_cast<f64>(kGizmoArmDip * uiScale);
    const f64 extWorld = wpp * static_cast<f64>(kGizmoScaleExtDip * uiScale);
    const auto signs = computeReflectionSigns(pivotWorld, basis, cam);

    Vec2f axisEndPx[3]{};
    Vec2f scaleEndPx[3]{};
    bool axisVisible[3]{false, false, false};
    for (int i = 0; i < 3; ++i) {
        const Vec3d dir = basisAxis(basis, i) * signs[i];
        axisVisible[i] = cam.projectWorldToScreen(pivotWorld + dir * armWorld, viewW, viewH, axisEndPx[i]);
        cam.projectWorldToScreen(pivotWorld + dir * extWorld, viewW, viewH, scaleEndPx[i]);
    }

    const Vec2f mouse{mouseX, mouseY};
    const f32 hitTolPx = 9.5f * uiScale;
    GizmoPart hit = GizmoPart::None;

    // 1. Explicit Scale extension handles beat nearby controls (Frame contract; disabled in Pivot Edit)
    if (!pivotEdit_) {
        const GizmoPart scaleParts[3] = {GizmoPart::ScaleX, GizmoPart::ScaleY, GizmoPart::ScaleZ};
        f32 bestD = hitTolPx * 1.15f;
        for (int i = 0; i < 3; ++i) {
            if (!axisVisible[i]) continue;
            const Vec2f d = mouse - scaleEndPx[i];
            const f32 dist = std::sqrt(d.x * d.x + d.y * d.y);
            if (dist < bestD) {
                bestD = dist;
                hit = scaleParts[i];
            }
        }
        // 2. White center uniform scale disc
        if (hit == GizmoPart::None) {
            const Vec2f d = mouse - originPx;
            if (std::sqrt(d.x * d.x + d.y * d.y) <= (kGizmoCenterDip + 3.0f) * uiScale) {
                hit = GizmoPart::ScaleUniform;
            }
        }
    }

    // 3. Axis Move strips
    if (hit == GizmoPart::None) {
        const GizmoPart moveParts[3] = {GizmoPart::MoveX, GizmoPart::MoveY, GizmoPart::MoveZ};
        f32 bestD = hitTolPx;
        for (int i = 0; i < 3; ++i) {
            if (!axisVisible[i]) continue;
            const f32 dist = distPointToSegment(mouse, originPx, axisEndPx[i]);
            if (dist < bestD) {
                bestD = dist;
                hit = moveParts[i];
            }
        }
    }

    // 4. Inner Plane Move quads (XY=0,1; XZ=0,2; YZ=1,2)
    if (hit == GizmoPart::None) {
        const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        const GizmoPart planeParts[3] = {GizmoPart::PlaneXY, GizmoPart::PlaneXZ, GizmoPart::PlaneYZ};
        for (int p = 0; p < 3; ++p) {
            const Vec3d a = basisAxis(basis, pairs[p][0]) * (signs[pairs[p][0]] * armWorld);
            const Vec3d b = basisAxis(basis, pairs[p][1]) * (signs[pairs[p][1]] * armWorld);
            Vec2f q0{}, q1{}, q2{}, q3{};
            if (cam.projectWorldToScreen(pivotWorld + a * kGizmoPlaneInner + b * kGizmoPlaneInner, viewW, viewH, q0) &&
                cam.projectWorldToScreen(pivotWorld + a * kGizmoPlaneOuter + b * kGizmoPlaneInner, viewW, viewH, q1) &&
                cam.projectWorldToScreen(pivotWorld + a * kGizmoPlaneOuter + b * kGizmoPlaneOuter, viewW, viewH, q2) &&
                cam.projectWorldToScreen(pivotWorld + a * kGizmoPlaneInner + b * kGizmoPlaneOuter, viewW, viewH, q3)) {
                if (pointInTriangle2D(mouse, q0, q1, q2) || pointInTriangle2D(mouse, q0, q2, q3)) {
                    hit = planeParts[p];
                    break;
                }
            }
        }
    }

    // 5. Outer quarter Rotate arcs (RotateZ lies in XY, RotateY in XZ, RotateX in YZ)
    if (hit == GizmoPart::None) {
        struct ArcDef { int u; int v; GizmoPart part; };
        const ArcDef arcs[3] = {
            {1, 2, GizmoPart::RotateX},
            {0, 2, GizmoPart::RotateY},
            {0, 1, GizmoPart::RotateZ},
        };
        f32 bestD = hitTolPx;
        constexpr int kSegs = 12;
        for (const auto& arc : arcs) {
            const Vec3d axU = basisAxis(basis, arc.u) * (signs[arc.u] * armWorld * kGizmoArcRadius);
            const Vec3d axV = basisAxis(basis, arc.v) * (signs[arc.v] * armWorld * kGizmoArcRadius);
            Vec2f prev{};
            bool hasPrev = false;
            for (int s = 0; s <= kSegs; ++s) {
                const f64 ang = (kPiD * 0.5) * (static_cast<f64>(s) / static_cast<f64>(kSegs));
                Vec2f pt{};
                if (cam.projectWorldToScreen(pivotWorld + axU * std::cos(ang) + axV * std::sin(ang), viewW, viewH, pt)) {
                    if (hasPrev) {
                        const f32 d = distPointToSegment(mouse, prev, pt);
                        if (d < bestD) {
                            bestD = d;
                            hit = arc.part;
                        }
                    }
                    prev = pt;
                    hasPrev = true;
                }
            }
        }
    }

    hoveredPart_ = hit;
    return hit;
}

bool TransformGizmo::beginDrag(SceneStore& scene,
                               const ViewportCamera& cam,
                               u32 viewW,
                               u32 viewH,
                               f32 uiScale,
                               f32 mouseX,
                               f32 mouseY) {
    const GizmoPart part = hitTest(scene, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;

    if (!computeFrame(scene, startPivotWorld_, startBasis_)) return false;
    frozenSigns_    = computeReflectionSigns(startPivotWorld_, startBasis_, cam);
    activePart_     = part;
    dragging_       = true;
    moved_          = false;
    startMouseX_    = mouseX;
    startMouseY_    = mouseY;
    startWorldSize_ = std::max(cam.worldPerPixelAt(startPivotWorld_, viewH) * static_cast<f64>(kGizmoArmDip * uiScale), 1e-4);

    // Snapshot selected roots only (Frame contract: world delta applied to selected roots only!)
    snapshots_.clear();
    const auto roots = scene.selectedRoots();
    snapshots_.reserve(roots.size());
    for (EntityId id : roots) {
        const u32 s = scene.toDense(id);
        DragSnapshot snap{};
        snap.id          = id;
        snap.beforeWorld = scene.worldTransforms()[s];
        snap.beforeLocal = scene.localTransforms()[s];
        snap.beforePivot = scene.localPivots()[s];
        const u32 pSlot  = scene.parentSlots()[s];
        snap.parentWorldInv = (pSlot != kInvalidU32) ? Mat4d::inverseAffine(scene.worldTransforms()[pSlot]) : Mat4d::identity();
        snapshots_.push_back(snap);
    }

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, rayO, rayD);

    auto axisForPart = [&](GizmoPart p) -> int {
        switch (p) {
        case GizmoPart::MoveX: case GizmoPart::ScaleX: case GizmoPart::RotateX: return 0;
        case GizmoPart::MoveY: case GizmoPart::ScaleY: case GizmoPart::RotateY: return 1;
        case GizmoPart::MoveZ: case GizmoPart::ScaleZ: case GizmoPart::RotateZ: return 2;
        default: return 0;
        }
    };

    switch (part) {
    case GizmoPart::MoveX:
    case GizmoPart::MoveY:
    case GizmoPart::MoveZ:
    case GizmoPart::ScaleX:
    case GizmoPart::ScaleY:
    case GizmoPart::ScaleZ: {
        const int ai = axisForPart(part);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        startAxisParam_ = closestParamOnAxis(rayO, rayD, startPivotWorld_, axisDir);
        break;
    }
    case GizmoPart::PlaneXY:
    case GizmoPart::PlaneXZ:
    case GizmoPart::PlaneYZ: {
        const int normalAxis = (part == GizmoPart::PlaneXY) ? 2 : ((part == GizmoPart::PlaneXZ) ? 1 : 0);
        const Vec3d planeN = basisAxis(startBasis_, normalAxis);
        if (!intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, startPlaneHit_)) {
            startPlaneHit_ = startPivotWorld_;
        }
        break;
    }
    case GizmoPart::RotateX:
    case GizmoPart::RotateY:
    case GizmoPart::RotateZ: {
        const int ai = axisForPart(part);
        const Vec3d planeN = basisAxis(startBasis_, ai);
        const Vec3d uAxis  = basisAxis(startBasis_, (ai + 1) % 3);
        const Vec3d vAxis  = basisAxis(startBasis_, (ai + 2) % 3);
        Vec3d hit{};
        if (intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, hit)) {
            const Vec3d rel = hit - startPivotWorld_;
            startAngleRad_ = std::atan2(dot(rel, vAxis), dot(rel, uAxis));
        } else {
            startAngleRad_ = 0.0;
        }
        break;
    }
    default:
        break;
    }
    return true;
}

void TransformGizmo::updateDrag(SceneStore& scene,
                                const ViewportCamera& cam,
                                u32 viewW,
                                u32 viewH,
                                f32 mouseX,
                                f32 mouseY,
                                bool quantize) {
    if (!dragging_ || snapshots_.empty()) return;

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, rayO, rayD);

    Mat4d worldDelta = Mat4d::identity();
    bool deltaValid = false;

    auto axisForPart = [&](GizmoPart p) -> int {
        switch (p) {
        case GizmoPart::MoveX: case GizmoPart::ScaleX: case GizmoPart::RotateX: return 0;
        case GizmoPart::MoveY: case GizmoPart::ScaleY: case GizmoPart::RotateY: return 1;
        case GizmoPart::MoveZ: case GizmoPart::ScaleZ: case GizmoPart::RotateZ: return 2;
        default: return 0;
        }
    };

    switch (activePart_) {
    case GizmoPart::MoveX:
    case GizmoPart::MoveY:
    case GizmoPart::MoveZ: {
        const int ai = axisForPart(activePart_);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        const f64 curParam = closestParamOnAxis(rayO, rayD, startPivotWorld_, axisDir);
        f64 dist = curParam - startAxisParam_;
        if (quantize) dist = std::round(dist * 10.0) * 0.1; // 100mm / 0.1m steps
        worldDelta = Mat4d::translation(axisDir * dist);
        deltaValid = std::abs(dist) > 1e-10;
        break;
    }
    case GizmoPart::PlaneXY:
    case GizmoPart::PlaneXZ:
    case GizmoPart::PlaneYZ: {
        const int normalAxis = (activePart_ == GizmoPart::PlaneXY) ? 2 : ((activePart_ == GizmoPart::PlaneXZ) ? 1 : 0);
        const Vec3d planeN = basisAxis(startBasis_, normalAxis);
        Vec3d hit{};
        if (intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, hit)) {
            Vec3d delta = hit - startPlaneHit_;
            if (quantize) {
                delta.x = std::round(delta.x * 10.0) * 0.1;
                delta.y = std::round(delta.y * 10.0) * 0.1;
                delta.z = std::round(delta.z * 10.0) * 0.1;
            }
            worldDelta = Mat4d::translation(delta);
            deltaValid = dot(delta, delta) > 1e-16;
        }
        break;
    }
    case GizmoPart::RotateX:
    case GizmoPart::RotateY:
    case GizmoPart::RotateZ: {
        const int ai = axisForPart(activePart_);
        const Vec3d axisDir = basisAxis(startBasis_, ai);
        const Vec3d uAxis   = basisAxis(startBasis_, (ai + 1) % 3);
        const Vec3d vAxis   = basisAxis(startBasis_, (ai + 2) % 3);
        Vec3d hit{};
        f64 angle = 0.0;
        if (intersectRayPlane(rayO, rayD, startPivotWorld_, axisDir, hit)) {
            const Vec3d rel = hit - startPivotWorld_;
            angle = std::atan2(dot(rel, vAxis), dot(rel, uAxis)) - startAngleRad_;
        } else {
            // Grazing-angle fallback using screen-space drag delta
            angle = static_cast<f64>(mouseX - startMouseX_) * 0.01;
        }
        if (quantize) {
            const f64 step = 5.0 * (kPiD / 180.0);
            angle = std::round(angle / step) * step;
        }
        const Mat4d toP   = Mat4d::translation(startPivotWorld_);
        const Mat4d fromP = Mat4d::translation(-startPivotWorld_);
        worldDelta = Mat4d::mulAffine(toP, Mat4d::mulAffine(Mat4d::rotationAxisAngle(axisDir, angle), fromP));
        deltaValid = std::abs(angle) > 1e-10;
        break;
    }
    case GizmoPart::ScaleX:
    case GizmoPart::ScaleY:
    case GizmoPart::ScaleZ: {
        const int ai = axisForPart(activePart_);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        const f64 curParam = closestParamOnAxis(rayO, rayD, startPivotWorld_, axisDir);
        const f64 deltaP = curParam - startAxisParam_;
        // Positive, invertible scale with zero dead-zone accumulation (reversing immediately grows!)
        f64 factor = 1.0 + deltaP / startWorldSize_;
        if (quantize) factor = std::round(factor * 10.0) * 0.1;
        factor = std::max(factor, 1e-4);
        Vec3d sc{1.0, 1.0, 1.0};
        if (ai == 0) sc.x = factor;
        else if (ai == 1) sc.y = factor;
        else sc.z = factor;

        const Mat4d basisT = Mat4d::inverseAffine(startBasis_);
        const Mat4d sMat   = Mat4d::mulAffine(startBasis_, Mat4d::mulAffine(Mat4d::scale(sc), basisT));
        const Mat4d toP    = Mat4d::translation(startPivotWorld_);
        const Mat4d fromP  = Mat4d::translation(-startPivotWorld_);
        worldDelta = Mat4d::mulAffine(toP, Mat4d::mulAffine(sMat, fromP));
        deltaValid = std::abs(factor - 1.0) > 1e-9;
        break;
    }
    case GizmoPart::ScaleUniform: {
        // Uniform scale follows fixed screen diagonal (+X right, -Y up) matching Frame contract!
        const f64 diag = (static_cast<f64>(mouseX - startMouseX_) - static_cast<f64>(mouseY - startMouseY_)) * 0.005;
        f64 factor = 1.0 + diag;
        if (quantize) factor = std::round(factor * 10.0) * 0.1;
        factor = std::max(factor, 1e-4);
        const Mat4d toP   = Mat4d::translation(startPivotWorld_);
        const Mat4d fromP = Mat4d::translation(-startPivotWorld_);
        worldDelta = Mat4d::mulAffine(toP, Mat4d::mulAffine(Mat4d::scale({factor, factor, factor}), fromP));
        deltaValid = std::abs(factor - 1.0) > 1e-9;
        break;
    }
    default:
        break;
    }

    if (deltaValid) moved_ = true;

    // Apply exact Float64 delta to selected roots (preserving shear!) or edit local pivot without moving geometry
    for (const auto& snap : snapshots_) {
        if (!scene.isAlive(snap.id)) continue;
        if (pivotEdit_) {
            const Mat4d invBeforeWorld = Mat4d::inverseAffine(snap.beforeWorld);
            const Mat4d pivotWorldNew  = Mat4d::mulAffine(worldDelta, Mat4d::mulAffine(snap.beforeWorld, snap.beforePivot));
            const Mat4d newLocalPivot  = Mat4d::mulAffine(invBeforeWorld, pivotWorldNew);
            scene.setLocalPivot(snap.id, newLocalPivot);
        } else {
            const Mat4d newWorld = Mat4d::mulAffine(worldDelta, snap.beforeWorld);
            const Mat4d newLocal = Mat4d::mulAffine(snap.parentWorldInv, newWorld);
            scene.setLocalTransform(snap.id, newLocal);
        }
    }
}

void TransformGizmo::endDrag(SceneStore& scene, CommandBus& bus) {
    if (!dragging_) return;
    dragging_ = false;

    if (moved_ && !snapshots_.empty()) {
        TransformDeltaEntry entry{};
        entry.items.reserve(snapshots_.size());
        for (const auto& snap : snapshots_) {
            if (!scene.isAlive(snap.id)) continue;
            const u32 slot = scene.toDense(snap.id);
            TransformDeltaEntry::Item item{};
            item.id           = snap.id;
            item.beforeLocal  = snap.beforeLocal;
            item.afterLocal   = scene.localTransforms()[slot];
            item.beforePivot  = snap.beforePivot;
            item.afterPivot   = scene.localPivots()[slot];
            item.affectsPivot = pivotEdit_;
            entry.items.push_back(item);
        }
        if (!entry.items.empty()) {
            bus.dispatch("transform.commitDelta", {{"delta", std::move(entry)}});
        }
    }

    snapshots_.clear();
    activePart_ = GizmoPart::None;
    moved_ = false;
}

void TransformGizmo::cancelDrag(SceneStore& scene) {
    if (!dragging_) return;
    for (const auto& snap : snapshots_) {
        if (!scene.isAlive(snap.id)) continue;
        if (pivotEdit_) scene.setLocalPivot(snap.id, snap.beforePivot);
        else            scene.setLocalTransform(snap.id, snap.beforeLocal);
    }
    snapshots_.clear();
    dragging_   = false;
    activePart_ = GizmoPart::None;
    moved_      = false;
}

void TransformGizmo::buildDrawList(const SceneStore& scene,
                                   const ViewportCamera& cam,
                                   u32 viewW,
                                   u32 viewH,
                                   f32 uiScale,
                                   GizmoDrawList& outList) const {
    outList.clear();

    Vec3d pivotWorld{};
    Mat4d basis = Mat4d::identity();
    if (!computeFrame(scene, pivotWorld, basis)) return;

    Vec2f originPx{};
    if (!cam.projectWorldToScreen(pivotWorld, viewW, viewH, originPx)) return;

    const f64 wpp      = cam.worldPerPixelAt(pivotWorld, viewH);
    const f64 armWorld = wpp * static_cast<f64>(kGizmoArmDip * uiScale);
    const f64 extWorld = wpp * static_cast<f64>(kGizmoScaleExtDip * uiScale);
    const auto signs   = dragging_ ? frozenSigns_ : computeReflectionSigns(pivotWorld, basis, cam);

    const u32 axisCols[3] = {
        packRgba8(242, 78, 84, 255),   // X Red
        packRgba8(76, 214, 118, 255),  // Y Green
        packRgba8(74, 148, 250, 255),  // Z Blue
    };
    const u32 hiCol = packRgba8(255, 224, 96, 255);

    auto partColor = [&](GizmoPart p, u32 baseRgba, f32 baseAlpha = 1.0f) -> u32 {
        const bool active  = dragging_ && (activePart_ == p);
        const bool hovered = !dragging_ && (hoveredPart_ == p);
        if (active)  return applyAlpha(hiCol, baseAlpha);
        if (hovered) return applyAlpha(baseRgba, baseAlpha);
        return applyAlpha(baseRgba, baseAlpha * kIdleAlpha);
    };

    // 1. Inner Plane Move quads
    {
        const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        const int normIdx[3]  = {2, 1, 0};
        const GizmoPart planeParts[3] = {GizmoPart::PlaneXY, GizmoPart::PlaneXZ, GizmoPart::PlaneYZ};
        for (int p = 0; p < 3; ++p) {
            const Vec3d a = basisAxis(basis, pairs[p][0]) * (signs[pairs[p][0]] * armWorld);
            const Vec3d b = basisAxis(basis, pairs[p][1]) * (signs[pairs[p][1]] * armWorld);
            Vec2f q0{}, q1{}, q2{}, q3{};
            if (cam.projectWorldToScreen(pivotWorld + a * kGizmoPlaneInner + b * kGizmoPlaneInner, viewW, viewH, q0) &&
                cam.projectWorldToScreen(pivotWorld + a * kGizmoPlaneOuter + b * kGizmoPlaneInner, viewW, viewH, q1) &&
                cam.projectWorldToScreen(pivotWorld + a * kGizmoPlaneOuter + b * kGizmoPlaneOuter, viewW, viewH, q2) &&
                cam.projectWorldToScreen(pivotWorld + a * kGizmoPlaneInner + b * kGizmoPlaneOuter, viewW, viewH, q3)) {
                const u32 fill = partColor(planeParts[p], axisCols[normIdx[p]], 0.34f);
                const u32 edge = partColor(planeParts[p], axisCols[normIdx[p]], 0.92f);
                outList.tris.push_back({q0, q1, q2, fill});
                outList.tris.push_back({q0, q2, q3, fill});
                outList.lines.push_back({q0, q1, 1.25f * uiScale, edge});
                outList.lines.push_back({q1, q2, 1.25f * uiScale, edge});
                outList.lines.push_back({q2, q3, 1.25f * uiScale, edge});
                outList.lines.push_back({q3, q0, 1.25f * uiScale, edge});
            }
        }
    }

    // 2. Outer quarter Rotate arcs
    {
        struct ArcDef { int u; int v; int colorIdx; GizmoPart part; };
        const ArcDef arcs[3] = {
            {1, 2, 0, GizmoPart::RotateX},
            {0, 2, 1, GizmoPart::RotateY},
            {0, 1, 2, GizmoPart::RotateZ},
        };
        constexpr int kSegs = 14;
        for (const auto& arc : arcs) {
            const Vec3d axU = basisAxis(basis, arc.u) * (signs[arc.u] * armWorld * kGizmoArcRadius);
            const Vec3d axV = basisAxis(basis, arc.v) * (signs[arc.v] * armWorld * kGizmoArcRadius);
            const bool isHi = (dragging_ && activePart_ == arc.part) || (!dragging_ && hoveredPart_ == arc.part);
            const u32 col   = partColor(arc.part, axisCols[arc.colorIdx]);
            const f32 thick = (isHi ? 3.2f : 2.1f) * uiScale;
            Vec2f prev{};
            bool hasPrev = false;
            for (int s = 0; s <= kSegs; ++s) {
                const f64 ang = (kPiD * 0.5) * (static_cast<f64>(s) / static_cast<f64>(kSegs));
                Vec2f pt{};
                if (cam.projectWorldToScreen(pivotWorld + axU * std::cos(ang) + axV * std::sin(ang), viewW, viewH, pt)) {
                    if (hasPrev) outList.lines.push_back({prev, pt, thick, col});
                    prev = pt;
                    hasPrev = true;
                }
            }
        }
    }

    // 3. Axis Move shafts + arrowheads + Scale extension cubes
    const GizmoPart moveParts[3]  = {GizmoPart::MoveX, GizmoPart::MoveY, GizmoPart::MoveZ};
    const GizmoPart scaleParts[3] = {GizmoPart::ScaleX, GizmoPart::ScaleY, GizmoPart::ScaleZ};
    for (int i = 0; i < 3; ++i) {
        const Vec3d dir = basisAxis(basis, i) * signs[i];
        Vec2f endPx{}, scalePx{};
        if (!cam.projectWorldToScreen(pivotWorld + dir * armWorld, viewW, viewH, endPx)) continue;

        const bool isMoveHi = (dragging_ && activePart_ == moveParts[i]) || (!dragging_ && hoveredPart_ == moveParts[i]);
        const u32 mCol = partColor(moveParts[i], axisCols[i]);
        outList.lines.push_back({originPx, endPx, (isMoveHi ? 3.4f : 2.3f) * uiScale, mCol});

        // Arrowhead triangle
        const Vec2f v = endPx - originPx;
        const f32 len = std::sqrt(v.x * v.x + v.y * v.y);
        if (len > 4.0f) {
            const Vec2f d{v.x / len, v.y / len};
            const Vec2f n{-d.y, d.x};
            const f32 tipLen = 11.0f * uiScale;
            const f32 halfW  = 4.5f * uiScale;
            const Vec2f tip  = endPx + d * (tipLen * 0.35f);
            const Vec2f base = endPx - d * (tipLen * 0.65f);
            outList.tris.push_back({tip, base + n * halfW, base - n * halfW, mCol});
        }

        // Scale extension handle (hidden in Pivot Edit mode!)
        if (!pivotEdit_ && cam.projectWorldToScreen(pivotWorld + dir * extWorld, viewW, viewH, scalePx)) {
            const u32 sCol = partColor(scaleParts[i], axisCols[i]);
            outList.lines.push_back({endPx, scalePx, 1.4f * uiScale, applyAlpha(sCol, 0.7f)});
            const bool isScaleHi = (dragging_ && activePart_ == scaleParts[i]) || (!dragging_ && hoveredPart_ == scaleParts[i]);
            outList.quads.push_back({
                scalePx,
                (isScaleHi ? 5.6f : 4.4f) * uiScale,
                1.5f * uiScale,
                1.0f * uiScale,
                sCol,
                packRgba8(16, 20, 26, 230)
            });
        }
    }

    // 4. Center Uniform Scale disc (or Pivot Edit crosshair ring)
    if (pivotEdit_) {
        outList.quads.push_back({
            originPx,
            7.5f * uiScale,
            7.5f * uiScale,
            2.0f * uiScale,
            packRgba8(255, 198, 64, 90),
            packRgba8(255, 210, 82, 255)
        });
    } else {
        const bool isCenterHi = (dragging_ && activePart_ == GizmoPart::ScaleUniform) ||
                                (!dragging_ && hoveredPart_ == GizmoPart::ScaleUniform);
        const u32 cFill = isCenterHi ? hiCol : applyAlpha(packRgba8(242, 246, 252, 255), kIdleAlpha);
        outList.quads.push_back({
            originPx,
            (isCenterHi ? 7.2f : 6.0f) * uiScale,
            (isCenterHi ? 7.2f : 6.0f) * uiScale,
            1.4f * uiScale,
            cFill,
            packRgba8(20, 24, 32, 235)
        });
    }
}

} // namespace frame::editor
