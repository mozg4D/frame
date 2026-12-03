#include "editor/transform_gizmo.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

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

int axisIndexForPart(GizmoPart p) {
    switch (p) {
    case GizmoPart::MoveX: case GizmoPart::ScaleX: case GizmoPart::RotateX: return 0;
    case GizmoPart::MoveY: case GizmoPart::ScaleY: case GizmoPart::RotateY: return 1;
    case GizmoPart::MoveZ: case GizmoPart::ScaleZ: case GizmoPart::RotateZ: return 2;
    default: return 0;
    }
}

bool isAxisParallelToOrthoView(const Vec3d& axis, const ViewportCamera& cam) {
    if (!cam.isOrtho()) return false;
    const Vec3f cf = cam.forward();
    return std::abs(dot(axis, Vec3d{cf.x, cf.y, cf.z})) > 0.985;
}

} // namespace

void TransformGizmo::onPivotKeyDown(f64 nowSec) {
    if (pivotKeyHeld_) return;
    pivotKeyHeld_        = true;
    pivotStateBeforeKey_ = pivotEdit_;
    pivotKeyDownSec_     = nowSec;
    pivotEdit_           = !pivotEdit_;
}

void TransformGizmo::onPivotKeyUp(f64 nowSec) {
    if (!pivotKeyHeld_) return;
    pivotKeyHeld_ = false;
    // Frame contract: quick press toggles Pivot Edit; holding >= 0.25s temporarily restores prior state on release!
    if ((nowSec - pivotKeyDownSec_) >= 0.25) {
        pivotEdit_ = pivotStateBeforeKey_;
    }
}

f64 TransformGizmo::computeAdaptiveStep(const ViewportCamera& cam) {
    if (cam.isOrtho()) {
        const f64 span = std::max(cam.orthoHalfHeight() * 0.2, 1e-4);
        const f64 p10  = std::pow(10.0, std::floor(std::log10(span)));
        return p10;
    }
    return 0.1; // 100mm / 0.1m displayed step in Perspective
}

bool TransformGizmo::intersectRayPlane(Vec3d rayOrigin, Vec3d rayDir, Vec3d planePt, Vec3d planeNormal, Vec3d& outHit) {
    const f64 denom = dot(rayDir, planeNormal);
    if (std::abs(denom) < 1e-8) return false;
    const f64 t = dot(planePt - rayOrigin, planeNormal) / denom;
    if (t < -1e6) return false;
    outHit = rayOrigin + rayDir * t;
    return true;
}

f64 TransformGizmo::closestParamOnAxis(Vec3d rayOrigin, Vec3d rayDir, Vec3d axisOrigin, Vec3d axisDir) {
    const Vec3d w0 = axisOrigin - rayOrigin;
    const f64 b = dot(axisDir, rayDir);
    const f64 d = dot(axisDir, w0);
    const f64 e = dot(rayDir, w0);
    const f64 denom = 1.0 - b * b;
    if (std::abs(denom) < 1e-8) return 0.0;
    return (b * e - d) / denom;
}

std::array<f64, 3> TransformGizmo::computeReflectionSigns(Vec3d pivotWorld, const Mat4d& basis, const ViewportCamera& cam) const {
    std::array<f64, 3> signs{1.0, 1.0, 1.0};
    if (cam.isOrtho()) {
        // In ortho views keep +right and +up pointing cleanly toward upper-right quadrant
        const Vec3d r{cam.right().x, cam.right().y, cam.right().z};
        const Vec3d u{cam.up().x, cam.up().y, cam.up().z};
        for (int i = 0; i < 3; ++i) {
            const Vec3d ax = basisAxis(basis, i);
            const f64 pr = dot(ax, r);
            const f64 pu = dot(ax, u);
            if (std::abs(pr) >= std::abs(pu)) signs[i] = (pr >= -0.05) ? 1.0 : -1.0;
            else                              signs[i] = (pu >= -0.05) ? 1.0 : -1.0;
        }
        return signs;
    }
    const Vec3d toCam = normalize(cam.positionWorld() - pivotWorld);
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
        outBasis = Mat4d::polarDecomposeBasis(primaryPivotWorld);
    } else {
        outBasis = Mat4d::identity();
    }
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

    Vec2f originPx{};
    if (!cam.projectWorldToScreen(pivotWorld, viewW, viewH, originPx)) {
        hoveredPart_ = GizmoPart::None;
        return GizmoPart::None;
    }

    const f64 wpp      = cam.worldPerPixelAt(pivotWorld, viewH);
    const f64 armWorld = wpp * static_cast<f64>(kGizmoArmDip * uiScale);
    const f64 extWorld = wpp * static_cast<f64>(kGizmoScaleExtDip * uiScale);
    const auto signs   = computeReflectionSigns(pivotWorld, basis, cam);

    Vec2f axisEndPx[3]{};
    Vec2f scaleEndPx[3]{};
    bool  axisVisible[3]{false, false, false};
    for (int i = 0; i < 3; ++i) {
        const Vec3d ax = basisAxis(basis, i);
        if (isAxisParallelToOrthoView(ax, cam)) continue;
        const Vec3d dir = ax * signs[i];
        axisVisible[i] = cam.projectWorldToScreen(pivotWorld + dir * armWorld, viewW, viewH, axisEndPx[i]);
        cam.projectWorldToScreen(pivotWorld + dir * extWorld, viewW, viewH, scaleEndPx[i]);
    }

    const Vec2f mouse{mouseX, mouseY};
    const f32 hitTolPx = 9.5f * uiScale;
    GizmoPart hit = GizmoPart::None;

    // 1. Explicit Scale extension handles beat nearby controls (disabled in Pivot Edit or lone vertex)
    if (allowScale) {
        const GizmoPart scaleParts[3] = {GizmoPart::ScaleX, GizmoPart::ScaleY, GizmoPart::ScaleZ};
        f32 bestD = hitTolPx * 1.15f;
        for (int i = 0; i < 3; ++i) {
            if (!axisVisible[i]) continue;
            const Vec2f d = mouse - scaleEndPx[i];
            const f32 dist = std::sqrt(d.x * d.x + d.y * d.y);
            if (dist < bestD) { bestD = dist; hit = scaleParts[i]; }
        }
        if (hit == GizmoPart::None) {
            const Vec2f d = mouse - originPx;
            if (std::sqrt(d.x * d.x + d.y * d.y) <= (kGizmoCenterDip + 3.0f) * uiScale) {
                hit = GizmoPart::ScaleUniform;
            }
        }
    }

    // 2. Axis Move strips
    if (hit == GizmoPart::None) {
        const GizmoPart moveParts[3] = {GizmoPart::MoveX, GizmoPart::MoveY, GizmoPart::MoveZ};
        f32 bestD = hitTolPx;
        for (int i = 0; i < 3; ++i) {
            if (!axisVisible[i]) continue;
            const f32 dist = distPointToSegment(mouse, originPx, axisEndPx[i]);
            if (dist < bestD) { bestD = dist; hit = moveParts[i]; }
        }
    }

    // 3. Inner Plane Move quads
    if (hit == GizmoPart::None) {
        const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        const GizmoPart planeParts[3] = {GizmoPart::PlaneXY, GizmoPart::PlaneXZ, GizmoPart::PlaneYZ};
        for (int p = 0; p < 3; ++p) {
            if (!axisVisible[pairs[p][0]] || !axisVisible[pairs[p][1]]) continue;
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

    // 4. Outer quarter Rotate arcs
    if (hit == GizmoPart::None && allowRotate) {
        struct ArcDef { int u; int v; GizmoPart part; };
        const ArcDef arcs[3] = {
            {1, 2, GizmoPart::RotateX},
            {0, 2, GizmoPart::RotateY},
            {0, 1, GizmoPart::RotateZ},
        };
        f32 bestD = hitTolPx;
        constexpr int kSegs = 12;
        for (const auto& arc : arcs) {
            if (!axisVisible[arc.u] || !axisVisible[arc.v]) continue;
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
                        if (d < bestD) { bestD = d; hit = arc.part; }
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
                                         Vec3d& outWorldPos) const {
    const f32 snapRadPx = 14.0f;
    f32 bestDistSq = snapRadPx * snapRadPx;
    f32 bestDepth  = 1e30f;
    bool found = false;

    const u32 n = std::min<u32>(scene.count(), 4096u); // Broad-phase cap for interactive 60-500 FPS safety
    const auto& ids    = scene.entityIds();
    const auto& flags  = scene.flags();
    const auto& kinds  = scene.kinds();
    const auto& mIdxs  = scene.meshIndices();
    const auto& worlds = scene.worldTransforms();
    const auto& sphs   = scene.localSpheres();

    auto testWorldPt = [&](Vec3d wp) {
        Vec2f vPx{};
        f32 vDepth = 0.0f;
        if (!cam.projectWorldToScreen(wp, viewW, viewH, vPx, &vDepth)) return;
        const f32 dx = vPx.x - mouseX;
        const f32 dy = vPx.y - mouseY;
        const f32 d2 = dx * dx + dy * dy;
        if (d2 < bestDistSq - 0.5f || (std::abs(d2 - bestDistSq) <= 0.5f && vDepth < bestDepth)) {
            bestDistSq  = d2;
            bestDepth   = vDepth;
            outWorldPos = wp;
            found       = true;
        }
    };

    for (u32 i = 0; i < n; ++i) {
        if (!scene.isSlotVisibleEffective(i)) continue;
        // Skip selected objects in Object mode (snap to non-selected visible geometry!)
        if (!componentDrag_ && !splineDrag_ && (flags[i] & kEntitySelected) != 0) continue;

        const Mat4d& w = worlds[i];

        // 1. Snap to visible spline cage vertices (Spline / ParamSpline / SplinePatch)
        if (kinds[i] == EntityKind::Spline || kinds[i] == EntityKind::ParamSpline || kinds[i] == EntityKind::SplinePatch) {
            if (const auto* sd = scene.splineData(ids[i])) {
                const bool sameSpline = splineDrag_ && (ids[i] == compOwnerId_);
                for (size_t vi = 0; vi < sd->cage.vertices.size(); ++vi) {
                    if (sameSpline && splineSingleVertex_ && vi == splineSingleVertIdx_) continue;
                    testWorldPt(w.transformPoint(sd->cage.vertices[vi].pos));
                }
            }
        }

        // 2. Snap to visible mesh vertices
        if (meshes.empty()) continue;
        const u32 mi = mIdxs[i];
        if (mi == kInvalidU32 || mi >= meshes.size()) continue;
        const CanonicalMesh& m = meshes[mi];
        if (m.positions.empty()) continue;

        // Broad-phase sphere screen projection check
        const Vec3d sc = w.transformPoint({sphs[i].x, sphs[i].y, sphs[i].z});
        Vec2f scPx{};
        f32 scDepth = 0.0f;
        if (!cam.projectWorldToScreen(sc, viewW, viewH, scPx, &scDepth)) continue;
        const f64 wpp = cam.worldPerPixelAt(sc, viewH);
        const f32 radPx = static_cast<f32>((static_cast<f64>(sphs[i].r) * w.maxAxisScale()) / std::max(wpp, 1e-6)) + snapRadPx + 16.0f;
        if (std::abs(scPx.x - mouseX) > radPx || std::abs(scPx.y - mouseY) > radPx) continue;

        // Check vertices (stride if extremely dense mesh so snap stays <0.3 ms)
        const size_t step = std::max<size_t>(1, m.positions.size() / 4096u);
        for (size_t vi = 0; vi < m.positions.size(); vi += step) {
            const Vec3f& lp = m.positions[vi];
            testWorldPt(w.transformPoint({lp.x, lp.y, lp.z}));
        }
    }
    return found;
}

f64 TransformGizmo::computeRadialRotateStepDeg(f32 distFromPivotPx, f32 uiScale) {
    const f32 dDip = distFromPivotPx / std::max(uiScale, 0.5f);
    if (dDip < 95.0f)  return 10.0;
    if (dDip < 180.0f) return 5.0;
    return 1.0;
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
                                       Mat4d& outWorldDelta) {
    outWorldDelta  = Mat4d::identity();
    hasSnapTarget_ = false;
    bool deltaValid = false;

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, rayO, rayD);

    const f64 qStep = computeAdaptiveStep(cam);

    Vec3d vertexSnapPt{};
    const bool hasVertSnap = useSnap && sceneForSnap &&
                             findSnapVertexWorld(*sceneForSnap, meshesForSnap, cam, viewW, viewH, mouseX, mouseY, vertexSnapPt);

    switch (activePart_) {
    case GizmoPart::MoveX:
    case GizmoPart::MoveY:
    case GizmoPart::MoveZ: {
        const int ai = axisIndexForPart(activePart_);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        const f64 curParam = closestParamOnAxis(rayO, rayD, startPivotWorld_, axisDir);
        f64 dist = curParam - startAxisParam_;
        if (hasVertSnap) {
            dist = dot(vertexSnapPt - startPivotWorld_, axisDir);
            hasSnapTarget_   = true;
            snapTargetWorld_ = startPivotWorld_ + axisDir * dist;
        } else if (useSnap) {
            // World-grid snap along constrained axis
            const Vec3d target = startPivotWorld_ + axisDir * dist;
            const Vec3d snapped{
                std::round(target.x / qStep) * qStep,
                std::round(target.y / qStep) * qStep,
                std::round(target.z / qStep) * qStep
            };
            dist = dot(snapped - startPivotWorld_, axisDir);
            hasSnapTarget_   = true;
            snapTargetWorld_ = startPivotWorld_ + axisDir * dist;
        } else if (useQuantize) {
            dist = std::round(dist / qStep) * qStep;
        }
        outWorldDelta = Mat4d::translation(axisDir * dist);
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
            if (hasVertSnap) {
                Vec3d raw = vertexSnapPt - startPivotWorld_;
                delta = raw - planeN * dot(raw, planeN); // Keep movement strictly in constrained plane!
                hasSnapTarget_   = true;
                snapTargetWorld_ = startPivotWorld_ + delta;
            } else if (useSnap) {
                const Vec3d tgt = startPivotWorld_ + delta;
                Vec3d snapped{
                    std::round(tgt.x / qStep) * qStep,
                    std::round(tgt.y / qStep) * qStep,
                    std::round(tgt.z / qStep) * qStep
                };
                Vec3d raw = snapped - startPivotWorld_;
                delta = raw - planeN * dot(raw, planeN);
                hasSnapTarget_   = true;
                snapTargetWorld_ = startPivotWorld_ + delta;
            } else if (useQuantize) {
                delta.x = std::round(delta.x / qStep) * qStep;
                delta.y = std::round(delta.y / qStep) * qStep;
                delta.z = std::round(delta.z / qStep) * qStep;
            }
            outWorldDelta = Mat4d::translation(delta);
            deltaValid = dot(delta, delta) > 1e-16;
        }
        break;
    }
    case GizmoPart::RotateX:
    case GizmoPart::RotateY:
    case GizmoPart::RotateZ: {
        const int ai = axisIndexForPart(activePart_);
        const Vec3d axisDir = basisAxis(startBasis_, ai);
        const Vec3d uAxis   = basisAxis(startBasis_, (ai + 1) % 3);
        const Vec3d vAxis   = basisAxis(startBasis_, (ai + 2) % 3);
        Vec3d hit{};
        f64 angle = 0.0;
        if (intersectRayPlane(rayO, rayD, startPivotWorld_, axisDir, hit)) {
            const Vec3d rel = hit - startPivotWorld_;
            angle = std::atan2(dot(rel, vAxis), dot(rel, uAxis)) - startAngleRad_;
        } else {
            angle = static_cast<f64>(mouseX - startMouseX_) * 0.01;
        }
        if (useQuantize) {
            // Frame radial rotation quantization contract: 10° (close) / 5° (mid) / 1° (far)
            f32 rPx = 120.0f * startUiScale_;
            Vec2f pivPx{};
            if (cam.projectWorldToScreen(startPivotWorld_, viewW, viewH, pivPx)) {
                rPx = std::hypot(mouseX - pivPx.x, mouseY - pivPx.y);
            }
            const f64 step = computeRadialRotateStepDeg(rPx, startUiScale_) * (kPiD / 180.0);
            angle = std::round(angle / step) * step;
        }
        const Mat4d toP   = Mat4d::translation(startPivotWorld_);
        const Mat4d fromP = Mat4d::translation(-startPivotWorld_);
        outWorldDelta = Mat4d::mulAffine(toP, Mat4d::mulAffine(Mat4d::rotationAxisAngle(axisDir, angle), fromP));
        deltaValid = std::abs(angle) > 1e-10;
        break;
    }
    case GizmoPart::ScaleX:
    case GizmoPart::ScaleY:
    case GizmoPart::ScaleZ: {
        const int ai = axisIndexForPart(activePart_);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        const f64 curParam = closestParamOnAxis(rayO, rayD, startPivotWorld_, axisDir);
        const f64 deltaP = curParam - startAxisParam_;
        f64 factor = 1.0 + deltaP / startWorldSize_;
        if (useQuantize) factor = std::round(factor * 10.0) * 0.1;
        factor = std::max(factor, 1e-4);
        Vec3d sc{1.0, 1.0, 1.0};
        if (ai == 0) sc.x = factor;
        else if (ai == 1) sc.y = factor;
        else sc.z = factor;

        const Mat4d basisT = Mat4d::inverseAffine(startBasis_);
        const Mat4d sMat   = Mat4d::mulAffine(startBasis_, Mat4d::mulAffine(Mat4d::scale(sc), basisT));
        const Mat4d toP    = Mat4d::translation(startPivotWorld_);
        const Mat4d fromP  = Mat4d::translation(-startPivotWorld_);
        outWorldDelta = Mat4d::mulAffine(toP, Mat4d::mulAffine(sMat, fromP));
        deltaValid = std::abs(factor - 1.0) > 1e-9;
        break;
    }
    case GizmoPart::ScaleUniform: {
        const f64 diag = (static_cast<f64>(mouseX - startMouseX_) - static_cast<f64>(mouseY - startMouseY_)) * 0.005;
        f64 factor = 1.0 + diag;
        if (useQuantize) factor = std::round(factor * 10.0) * 0.1;
        factor = std::max(factor, 1e-4);
        const Mat4d toP   = Mat4d::translation(startPivotWorld_);
        const Mat4d fromP = Mat4d::translation(-startPivotWorld_);
        outWorldDelta = Mat4d::mulAffine(toP, Mat4d::mulAffine(Mat4d::scale({factor, factor, factor}), fromP));
        deltaValid = std::abs(factor - 1.0) > 1e-9;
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
                               bool ctrlDuplicate) {
    const GizmoPart part = hitTest(scene, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;

    if (!computeFrame(scene, startPivotWorld_, startBasis_)) return false;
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

    // Frame contract: Ctrl-drag in Object mode copies selected roots & moves the copies in ONE Undo!
    duplicatedCreateSnaps_.clear();
    preDupSelection_.clear();
    if (ctrlDuplicate && !pivotEdit_) {
        const auto origRoots = scene.selectedRoots();
        if (!origRoots.empty()) {
            preDupSelection_ = scene.selectedEntities();
            const auto newRoots = scene.duplicateEntities(origRoots, false);
            if (!newRoots.empty()) {
                ctrlDuplicated_ = true;
                for (EntityId r : newRoots) {
                    for (EntityId desc : scene.subtreeOf(r)) {
                        EntitySnapshot sn = scene.snapshotEntity(desc);
                        sn.flags &= static_cast<u8>(~(kEntitySelected | kEntityHovered));
                        duplicatedCreateSnaps_.push_back(std::move(sn));
                    }
                }
            }
        }
    }

    snapshots_.clear();
    const auto roots = scene.selectedRoots();
    snapshots_.reserve(roots.size());
    for (EntityId id : roots) {
        const u32 s = scene.toDense(id);
        DragSnapshot snap{};
        snap.id          = id;
        snap.guid        = scene.guids()[s];
        snap.beforeWorld = scene.worldTransforms()[s];
        snap.beforeLocal = scene.localTransforms()[s];
        snap.beforePivot = scene.localPivots()[s];
        const u32 pSlot  = scene.parentSlots()[s];
        snap.parentWorldInv = (pSlot != kInvalidU32) ? Mat4d::inverseAffine(scene.worldTransforms()[pSlot]) : Mat4d::identity();
        snapshots_.push_back(snap);
    }

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, rayO, rayD);

    switch (part) {
    case GizmoPart::MoveX:
    case GizmoPart::MoveY:
    case GizmoPart::MoveZ:
    case GizmoPart::ScaleX:
    case GizmoPart::ScaleY:
    case GizmoPart::ScaleZ: {
        const int ai = axisIndexForPart(part);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        startAxisParam_ = closestParamOnAxis(rayO, rayD, startPivotWorld_, axisDir);
        break;
    }
    case GizmoPart::PlaneXY:
    case GizmoPart::PlaneXZ:
    case GizmoPart::PlaneYZ: {
        const int normalAxis = (part == GizmoPart::PlaneXY) ? 2 : ((part == GizmoPart::PlaneXZ) ? 1 : 0);
        const Vec3d planeN = basisAxis(startBasis_, normalAxis);
        if (!intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, startPlaneHit_)) startPlaneHit_ = startPivotWorld_;
        break;
    }
    case GizmoPart::RotateX:
    case GizmoPart::RotateY:
    case GizmoPart::RotateZ: {
        const int ai = axisIndexForPart(part);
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
    default: break;
    }
    return true;
}

void TransformGizmo::updateDrag(SceneStore& scene,
                                const ViewportCamera& cam,
                                u32 viewW,
                                u32 viewH,
                                f32 mouseX,
                                f32 mouseY,
                                bool tempQuantize,
                                std::span<const CanonicalMesh> meshes) {
    if (!dragging_ || componentDrag_ || snapshots_.empty()) return;

    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    if (computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, meshes, worldDelta)) {
        moved_ = true;
    }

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
    if (!dragging_ || componentDrag_) return;
    dragging_      = false;
    hasSnapTarget_ = false;

    if (ctrlDuplicated_) {
        // Commit ONE combined Undo entry containing created copies at their final transforms!
        HistoryEntry hist{};
        hist.label = "Ctrl-Duplicate";
        for (auto& sn : duplicatedCreateSnaps_) {
            EntityId eid = scene.findByGuid(sn.guid);
            if (eid.isValid()) {
                sn.local = scene.localTransforms()[scene.toDense(eid)];
                sn.pivot = scene.localPivots()[scene.toDense(eid)];
            }
            hist.ops.push_back(HistoryEntityCreateOp{sn});
        }
        if (!hist.ops.empty()) scene.commitHistory(std::move(hist));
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
    duplicatedCreateSnaps_.clear();
    preDupSelection_.clear();
    ctrlDuplicated_ = false;
    activePart_     = GizmoPart::None;
    moved_          = false;
}

void TransformGizmo::cancelDrag(SceneStore& scene) {
    if (!dragging_ || componentDrag_) return;
    if (ctrlDuplicated_) {
        // Destroy temporary Ctrl-dragged copies (children first) and restore original selection!
        for (auto it = duplicatedCreateSnaps_.rbegin(); it != duplicatedCreateSnaps_.rend(); ++it) {
            EntityId eid = scene.findByGuid(it->guid);
            if (eid.isValid()) scene.destroyEntity(eid);
        }
        scene.setSelection(preDupSelection_);
    } else {
        for (const auto& snap : snapshots_) {
            if (!scene.isAlive(snap.id)) continue;
            if (pivotEdit_) scene.setLocalPivot(snap.id, snap.beforePivot);
            else            scene.setLocalTransform(snap.id, snap.beforeLocal);
        }
    }
    snapshots_.clear();
    duplicatedCreateSnaps_.clear();
    preDupSelection_.clear();
    ctrlDuplicated_ = false;
    dragging_       = false;
    hasSnapTarget_  = false;
    activePart_     = GizmoPart::None;
    moved_          = false;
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
                                        f32 softRadius) {
    if (!scene.isAlive(ownerId) || sel.empty(mode)) return false;
    const u32 slot = scene.toDense(ownerId);
    const Mat4d& ownerWorld = scene.worldTransforms()[slot];

    Vec3d pivotWorld{};
    if (!mesh_edit::computeComponentFrame(mesh, topo, sel, mode, ownerWorld, pivotWorld)) return false;
    const Mat4d basis = (coordSpace_ == CoordSpace::Object) ? Mat4d::polarDecomposeBasis(ownerWorld) : Mat4d::identity();
    const auto affected = sel.affectedLogicalVertices(mesh, topo, mode);
    if (affected.empty()) return false;

    const bool loneVert = (mode == mesh_edit::EditMode::Vertex && affected.size() == 1);
    const GizmoPart part = hitTestFrame(pivotWorld, basis, !loneVert, !loneVert, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;

    startPivotWorld_      = pivotWorld;
    startBasis_           = basis;
    frozenSigns_          = computeReflectionSigns(startPivotWorld_, startBasis_, cam);
    activePart_           = part;
    dragging_             = true;
    componentDrag_        = true;
    hasSnapTarget_        = false;
    moved_                = false;
    startMouseX_          = mouseX;
    startMouseY_          = mouseY;
    startUiScale_         = uiScale;
    startWorldSize_       = std::max(cam.worldPerPixelAt(startPivotWorld_, viewH) * static_cast<f64>(kGizmoArmDip * uiScale), 1e-4);
    compOwnerId_          = ownerId;
    compOwnerWorld_       = ownerWorld;
    compOwnerWorldInv_    = Mat4d::inverseAffine(ownerWorld);
    compBeforeMesh_       = mesh;
    compStartPositions_   = mesh.positions;
    compAffectedLogVerts_ = affected;
    compUseSoftSel_       = softSelection && (softRadius > 1e-5f);
    compSoftWeights_.clear();
    if (compUseSoftSel_) {
        compSoftWeights_ = mesh_edit::computeSoftSelectionWeights(topo, affected, softRadius);
    }
    compTopologyMutated_  = false;
    compSingleVertex_     = loneVert && !compUseSoftSel_;

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, rayO, rayD);
    switch (part) {
    case GizmoPart::MoveX: case GizmoPart::MoveY: case GizmoPart::MoveZ:
    case GizmoPart::ScaleX: case GizmoPart::ScaleY: case GizmoPart::ScaleZ: {
        const int ai = axisIndexForPart(part);
        startAxisParam_ = closestParamOnAxis(rayO, rayD, startPivotWorld_, basisAxis(startBasis_, ai) * frozenSigns_[ai]);
        break;
    }
    case GizmoPart::PlaneXY: case GizmoPart::PlaneXZ: case GizmoPart::PlaneYZ: {
        const int normalAxis = (part == GizmoPart::PlaneXY) ? 2 : ((part == GizmoPart::PlaneXZ) ? 1 : 0);
        if (!intersectRayPlane(rayO, rayD, startPivotWorld_, basisAxis(startBasis_, normalAxis), startPlaneHit_)) {
            startPlaneHit_ = startPivotWorld_;
        }
        break;
    }
    case GizmoPart::RotateX: case GizmoPart::RotateY: case GizmoPart::RotateZ: {
        const int ai = axisIndexForPart(part);
        const Vec3d planeN = basisAxis(startBasis_, ai);
        Vec3d hit{};
        if (intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, hit)) {
            const Vec3d rel = hit - startPivotWorld_;
            startAngleRad_ = std::atan2(dot(rel, basisAxis(startBasis_, (ai + 2) % 3)),
                                        dot(rel, basisAxis(startBasis_, (ai + 1) % 3)));
        } else {
            startAngleRad_ = 0.0;
        }
        break;
    }
    default: break;
    }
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
                                          f32 softRadius,
                                          bool ctrlCopy,
                                          bool shiftExtrude) {
    if (!scene.isAlive(ownerId) || sel.empty(mode)) return false;

    // Pre-flight hit test before mutating topology for Ctrl+Drag copy / Shift+Drag extrude!
    const u32 slot = scene.toDense(ownerId);
    const Mat4d& ownerWorld = scene.worldTransforms()[slot];
    Vec3d pivotWorld{};
    if (!mesh_edit::computeComponentFrame(mesh, topo, sel, mode, ownerWorld, pivotWorld)) return false;
    const Mat4d basis = (coordSpace_ == CoordSpace::Object) ? Mat4d::polarDecomposeBasis(ownerWorld) : Mat4d::identity();
    const auto preAffected = sel.affectedLogicalVertices(mesh, topo, mode);
    const bool preLoneVert = (mode == mesh_edit::EditMode::Vertex && preAffected.size() == 1);
    const GizmoPart testPart = hitTestFrame(pivotWorld, basis, !preLoneVert, !preLoneVert, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (testPart == GizmoPart::None) return false;

    // Frame contract: Ctrl wins over Shift!
    // - Polygon + Ctrl: copy complete selected triangles only
    // - Edge + Ctrl/Shift: extrude selected edges
    // - Polygon + Shift: extrude perimeter walls (no interior walls)
    CanonicalMesh savedPreOp;
    bool mutated = false;
    if (ctrlCopy && mode == mesh_edit::EditMode::Polygon && !sel.faces.empty()) {
        savedPreOp = mesh;
        if (mesh_edit::duplicateSelectedFaces(mesh, sel) > 0) {
            topo = mesh_edit::LogicalMeshTopology::build(mesh);
            mutated = true;
        }
    } else if ((ctrlCopy || shiftExtrude) && mode == mesh_edit::EditMode::Edge && !sel.edges.empty()) {
        savedPreOp = mesh;
        if (mesh_edit::extrudeSelectedEdges(mesh, sel, Vec3f{0.0f, 0.0f, 0.0f}) > 0) {
            topo = mesh_edit::LogicalMeshTopology::build(mesh);
            mutated = true;
        }
    } else if (shiftExtrude && mode == mesh_edit::EditMode::Polygon && !sel.faces.empty()) {
        savedPreOp = mesh;
        const Vec3f zeroOff{0.0f, 0.0f, 0.0f};
        if (mesh_edit::extrudeSelectedFaces(mesh, sel, 0.0f, &zeroOff) > 0) {
            topo = mesh_edit::LogicalMeshTopology::build(mesh);
            mutated = true;
        }
    }

    if (!beginComponentDrag(scene, ownerId, mesh, topo, sel, mode, cam, viewW, viewH, uiScale, mouseX, mouseY,
                            mutated ? false : softSelection, softRadius)) {
        if (mutated) {
            mesh = std::move(savedPreOp);
            topo = mesh_edit::LogicalMeshTopology::build(mesh);
        }
        return false;
    }

    if (mutated) {
        compBeforeMesh_      = std::move(savedPreOp);
        compTopologyMutated_ = true;
        moved_               = true;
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
                                         std::span<const CanonicalMesh> allMeshes) {
    if (!dragging_ || !componentDrag_) return false;
    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    const bool valid = computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, allMeshes, worldDelta);
    if (valid) moved_ = true;

    // Frame contract: component delta is inverse(world) * worldDelta * world!
    const Mat4d localDelta = Mat4d::mulAffine(compOwnerWorldInv_, Mat4d::mulAffine(worldDelta, compOwnerWorld_));
    if (compUseSoftSel_ && !compSoftWeights_.empty()) {
        mesh_edit::applySoftLogicalVertexDelta(mesh, topo, compSoftWeights_, compStartPositions_, localDelta);
    } else {
        mesh_edit::applyLogicalVertexDelta(mesh, topo, compAffectedLogVerts_, compStartPositions_, localDelta);
    }
    return valid;
}

bool TransformGizmo::endComponentDrag(CanonicalMesh& mesh,
                                      mesh_edit::ComponentSelection& sel,
                                      mesh_edit::EditMode mode,
                                      CanonicalMesh& outBeforeMesh,
                                      u32* outAutoWeldedVert) {
    if (!dragging_ || !componentDrag_) return false;
    dragging_      = false;
    componentDrag_ = false;
    hasSnapTarget_ = false;
    activePart_    = GizmoPart::None;

    if (!moved_ && !compTopologyMutated_) {
        compBeforeMesh_ = CanonicalMesh{};
        compStartPositions_.clear();
        compAffectedLogVerts_.clear();
        compSoftWeights_.clear();
        compUseSoftSel_ = false;
        return false;
    }

    // Frame contract: Only completed single-vertex Move may auto-weld within its editable owner!
    u32 weldedDest = kInvalidU32;
    if (compSingleVertex_ && !compTopologyMutated_ && mode == mesh_edit::EditMode::Vertex && compAffectedLogVerts_.size() == 1) {
        weldedDest = mesh_edit::autoWeldSingleVertex(mesh, compAffectedLogVerts_[0]);
        if (weldedDest != kInvalidU32) {
            sel.vertices = {weldedDest};
        } else {
            mesh_edit::recomputeCreaseNormalsPreservingUvs(mesh);
        }
    } else {
        mesh_edit::recomputeCreaseNormalsPreservingUvs(mesh);
    }

    if (outAutoWeldedVert) *outAutoWeldedVert = weldedDest;
    outBeforeMesh = std::move(compBeforeMesh_);
    compBeforeMesh_ = CanonicalMesh{};
    compStartPositions_.clear();
    compAffectedLogVerts_.clear();
    compSoftWeights_.clear();
    compUseSoftSel_      = false;
    compTopologyMutated_ = false;
    moved_ = false;
    return true;
}

void TransformGizmo::cancelComponentDrag(CanonicalMesh& mesh) {
    if (!dragging_ || !componentDrag_) return;
    mesh           = std::move(compBeforeMesh_);
    compBeforeMesh_ = CanonicalMesh{};
    compStartPositions_.clear();
    compAffectedLogVerts_.clear();
    compSoftWeights_.clear();
    compUseSoftSel_      = false;
    compTopologyMutated_ = false;
    dragging_      = false;
    componentDrag_ = false;
    hasSnapTarget_ = false;
    activePart_    = GizmoPart::None;
    moved_         = false;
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
                                     f32 mouseY) {
    if (!scene.isAlive(ownerId) || sel.empty()) return false;
    const SplineNodeData* sd = scene.splineData(ownerId);
    if (!sd || sd->cage.vertices.empty()) return false;

    const u32 slot = scene.toDense(ownerId);
    const Mat4d& ownerWorld = scene.worldTransforms()[slot];

    Vec3d pivotWorld{};
    bool allowRotScale = false;
    if (!spline_edit::computeSplineSelectionFrame(sd->cage, sel, ownerWorld, pivotWorld, allowRotScale)) return false;

    const Mat4d basis = (coordSpace_ == CoordSpace::Object) ? Mat4d::polarDecomposeBasis(ownerWorld) : Mat4d::identity();
    const GizmoPart part = hitTestFrame(pivotWorld, basis, allowRotScale, allowRotScale, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;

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
    startMouseY_       = mouseY;
    startUiScale_      = uiScale;
    startWorldSize_    = std::max(cam.worldPerPixelAt(startPivotWorld_, viewH) * static_cast<f64>(kGizmoArmDip * uiScale), 1e-4);
    compOwnerId_       = ownerId;
    compOwnerWorld_    = ownerWorld;
    compOwnerWorldInv_ = Mat4d::inverseAffine(ownerWorld);
    splineBeforeData_  = *sd;

    splineBeforePos_.resize(sd->cage.vertices.size());
    for (size_t i = 0; i < sd->cage.vertices.size(); ++i) splineBeforePos_[i] = sd->cage.vertices[i].pos;
    splineBeforeHandles_.resize(sd->cage.segments.size());
    for (size_t i = 0; i < sd->cage.segments.size(); ++i) {
        splineBeforeHandles_[i] = {sd->cage.segments[i].ha, sd->cage.segments[i].hb};
    }

    const auto affVerts = sel.affectedVertices(sd->cage);
    splineSingleVertex_  = !sel.activeHandle.isValid() && affVerts.size() == 1;
    splineSingleVertIdx_ = splineSingleVertex_ ? affVerts[0] : kInvalidU32;

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(mouseX, mouseY, viewW, viewH, rayO, rayD);
    switch (part) {
    case GizmoPart::MoveX: case GizmoPart::MoveY: case GizmoPart::MoveZ:
    case GizmoPart::ScaleX: case GizmoPart::ScaleY: case GizmoPart::ScaleZ: {
        const int ai = axisIndexForPart(part);
        startAxisParam_ = closestParamOnAxis(rayO, rayD, startPivotWorld_, basisAxis(startBasis_, ai) * frozenSigns_[ai]);
        break;
    }
    case GizmoPart::PlaneXY: case GizmoPart::PlaneXZ: case GizmoPart::PlaneYZ: {
        const int normalAxis = (part == GizmoPart::PlaneXY) ? 2 : ((part == GizmoPart::PlaneXZ) ? 1 : 0);
        if (!intersectRayPlane(rayO, rayD, startPivotWorld_, basisAxis(startBasis_, normalAxis), startPlaneHit_)) {
            startPlaneHit_ = startPivotWorld_;
        }
        break;
    }
    case GizmoPart::RotateX: case GizmoPart::RotateY: case GizmoPart::RotateZ: {
        const int ai = axisIndexForPart(part);
        const Vec3d planeN = basisAxis(startBasis_, ai);
        Vec3d hit{};
        if (intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, hit)) {
            const Vec3d rel = hit - startPivotWorld_;
            startAngleRad_ = std::atan2(dot(rel, basisAxis(startBasis_, (ai + 2) % 3)),
                                        dot(rel, basisAxis(startBasis_, (ai + 1) % 3)));
        } else {
            startAngleRad_ = 0.0;
        }
        break;
    }
    default: break;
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
                                      std::span<const CanonicalMesh> allMeshes) {
    if (!dragging_ || !splineDrag_ || !scene.isAlive(compOwnerId_)) return false;
    SplineNodeData* sd = scene.splineDataMut(compOwnerId_);
    if (!sd) return false;

    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    const bool valid = computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, allMeshes, worldDelta);
    if (valid) moved_ = true;

    const Mat4d localDelta = Mat4d::mulAffine(compOwnerWorldInv_, Mat4d::mulAffine(worldDelta, compOwnerWorld_));
    spline_edit::applySplineTransformDelta(sd->cage, sel, splineBeforePos_, splineBeforeHandles_, localDelta);
    return valid;
}

bool TransformGizmo::endSplineDrag(SceneStore& scene,
                                   spline_edit::SplineSelection& sel,
                                   u32* outAutoWeldedVert) {
    if (!dragging_ || !splineDrag_) return false;
    dragging_      = false;
    splineDrag_    = false;
    hasSnapTarget_ = false;
    activePart_    = GizmoPart::None;

    if (!moved_ || !scene.isAlive(compOwnerId_)) {
        splineBeforePos_.clear();
        splineBeforeHandles_.clear();
        moved_ = false;
        return false;
    }

    SplineNodeData* sd = scene.splineDataMut(compOwnerId_);
    if (!sd) return false;

    u32 weldedDest = kInvalidU32;
    if (splineSingleVertex_ && splineSingleVertIdx_ != kInvalidU32) {
        weldedDest = spline_edit::autoWeldSplineVertex(sd->cage, splineSingleVertIdx_);
        if (weldedDest != kInvalidU32) {
            sel.vertices = {weldedDest};
            sel.segments.clear();
            sel.activeHandle.clear();
        }
    }
    if (outAutoWeldedVert) *outAutoWeldedVert = weldedDest;

    SplineNodeData afterData = *sd;
    // Restore beforeData momentarily so setSplineData(..., true) records exact before -> after Undo!
    scene.setSplineData(compOwnerId_, splineBeforeData_, false);
    scene.setSplineData(compOwnerId_, afterData, true);

    splineBeforePos_.clear();
    splineBeforeHandles_.clear();
    moved_ = false;
    return true;
}

void TransformGizmo::cancelSplineDrag(SceneStore& scene) {
    if (!dragging_ || !splineDrag_) return;
    if (scene.isAlive(compOwnerId_)) {
        scene.setSplineData(compOwnerId_, splineBeforeData_, false);
    }
    splineBeforePos_.clear();
    splineBeforeHandles_.clear();
    dragging_      = false;
    splineDrag_    = false;
    hasSnapTarget_ = false;
    activePart_    = GizmoPart::None;
    moved_         = false;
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
                                        GizmoDrawList& outList) const {
    outList.clear();

    Vec2f originPx{};
    if (!cam.projectWorldToScreen(pivotWorld, viewW, viewH, originPx)) return;

    const f64 wpp      = cam.worldPerPixelAt(pivotWorld, viewH);
    const f64 armWorld = wpp * static_cast<f64>(kGizmoArmDip * uiScale);
    const f64 extWorld = wpp * static_cast<f64>(kGizmoScaleExtDip * uiScale);
    const auto signs   = dragging_ ? frozenSigns_ : computeReflectionSigns(pivotWorld, basis, cam);

    bool axisVisible[3]{false, false, false};
    for (int i = 0; i < 3; ++i) {
        axisVisible[i] = !isAxisParallelToOrthoView(basisAxis(basis, i), cam);
    }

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
            if (!axisVisible[pairs[p][0]] || !axisVisible[pairs[p][1]]) continue;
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
    if (allowRotate) {
        struct ArcDef { int u; int v; int colorIdx; GizmoPart part; };
        const ArcDef arcs[3] = {
            {1, 2, 0, GizmoPart::RotateX},
            {0, 2, 1, GizmoPart::RotateY},
            {0, 1, 2, GizmoPart::RotateZ},
        };
        constexpr int kSegs = 14;
        for (const auto& arc : arcs) {
            if (!axisVisible[arc.u] || !axisVisible[arc.v]) continue;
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

    // 3. Axis Move shafts + arrowheads + Scale extension handles
    const GizmoPart moveParts[3]  = {GizmoPart::MoveX, GizmoPart::MoveY, GizmoPart::MoveZ};
    const GizmoPart scaleParts[3] = {GizmoPart::ScaleX, GizmoPart::ScaleY, GizmoPart::ScaleZ};
    for (int i = 0; i < 3; ++i) {
        if (!axisVisible[i]) continue;
        const Vec3d dir = basisAxis(basis, i) * signs[i];
        Vec2f endPx{}, scalePx{};
        if (!cam.projectWorldToScreen(pivotWorld + dir * armWorld, viewW, viewH, endPx)) continue;

        const bool isMoveHi = (dragging_ && activePart_ == moveParts[i]) || (!dragging_ && hoveredPart_ == moveParts[i]);
        const u32 mCol = partColor(moveParts[i], axisCols[i]);
        outList.lines.push_back({originPx, endPx, (isMoveHi ? 3.4f : 2.3f) * uiScale, mCol});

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

        if (allowScale && cam.projectWorldToScreen(pivotWorld + dir * extWorld, viewW, viewH, scalePx)) {
            const u32 sCol = partColor(scaleParts[i], axisCols[i]);
            outList.lines.push_back({endPx, scalePx, 1.4f * uiScale, applyAlpha(sCol, 0.7f)});
            const bool isScaleHi = (dragging_ && activePart_ == scaleParts[i]) || (!dragging_ && hoveredPart_ == scaleParts[i]);
            outList.quads.push_back({
                scalePx, (isScaleHi ? 5.6f : 4.4f) * uiScale, 1.5f * uiScale, 1.0f * uiScale,
                sCol, packRgba8(16, 20, 26, 230)
            });
        }
    }

    // 4. Center disc (Uniform Scale / Pivot Edit ring / Move-only anchor)
    if (pivotEdit_ && !componentDrag_) {
        outList.quads.push_back({
            originPx, 7.5f * uiScale, 7.5f * uiScale, 2.0f * uiScale,
            packRgba8(255, 198, 64, 90), packRgba8(255, 210, 82, 255)
        });
    } else if (allowScale) {
        const bool isCenterHi = (dragging_ && activePart_ == GizmoPart::ScaleUniform) ||
                                (!dragging_ && hoveredPart_ == GizmoPart::ScaleUniform);
        const u32 cFill = isCenterHi ? hiCol : applyAlpha(packRgba8(242, 246, 252, 255), kIdleAlpha);
        outList.quads.push_back({
            originPx, (isCenterHi ? 7.2f : 6.0f) * uiScale, (isCenterHi ? 7.2f : 6.0f) * uiScale, 1.4f * uiScale,
            cFill, packRgba8(20, 24, 32, 235)
        });
    } else {
        outList.quads.push_back({
            originPx, 4.5f * uiScale, 4.5f * uiScale, 1.2f * uiScale,
            packRgba8(96, 216, 255, 220), packRgba8(18, 22, 28, 235)
        });
    }

    // 5. Active Vertex/Grid Snap target badge
    if (dragging_ && hasSnapTarget_) {
        Vec2f sp{};
        if (cam.projectWorldToScreen(snapTargetWorld_, viewW, viewH, sp)) {
            outList.quads.push_back({
                sp, 6.5f * uiScale, 2.0f * uiScale, 2.0f * uiScale,
                packRgba8(48, 242, 188, 120), packRgba8(72, 255, 206, 255)
            });
        }
    }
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
    buildDrawListFrame(pivotWorld, basis, !pivotEdit_, true, cam, viewW, viewH, uiScale, outList);
}

void TransformGizmo::buildSceneHelpersDrawList(const SceneStore& scene,
                                               const ViewportCamera& cam,
                                               u32 viewW,
                                               u32 viewH,
                                               f32 uiScale,
                                               EntityId excludeCameraId,
                                               GizmoDrawList& outList) {
    const u32 n = scene.count();
    if (n == 0 || viewW == 0 || viewH == 0) return;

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

    for (u32 i = 0; i < n; ++i) {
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
                // Sun core + 8 radial rays + directional light beam arrow along -axX (emits from +X toward origin)
                emitCircle(orig, axY, axZ, s * 0.42, 16, th, baseCol);
                for (int r = 0; r < 8; ++r) {
                    const f64 a = static_cast<f64>(r) * (kPiD * 0.25);
                    const Vec3d d = axY * std::cos(a) + axZ * std::sin(a);
                    emitSeg(orig + d * (s * 0.52), orig + d * (s * 0.82), th * 0.85f, baseCol);
                }
                const Vec3d tip = orig - axX * (s * 2.1);
                emitSeg(orig, tip, th, baseCol);
                emitSeg(tip, tip + axX * (s * 0.45) + axY * (s * 0.22), th, baseCol);
                emitSeg(tip, tip + axX * (s * 0.45) - axY * (s * 0.22), th, baseCol);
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
            const f64 fovRad = (cp ? std::clamp(cp->fovDeg, 10.0, 140.0) : 45.0) * (kPiD / 180.0);
            const f64 aspect = (cp && cp->resY > 0) ? (static_cast<f64>(cp->resX) / static_cast<f64>(cp->resY)) : (16.0 / 9.0);
            const u32 camCol = isSel ? packRgba8(102, 228, 255, 255) : packRgba8(92, 168, 232, 200);
            const f32 th = isSel ? 1.8f : 1.25f;

            // Camera looks along -axZ (native right-handed camera frame)
            const Vec3d fwd = -axZ;
            const f64 dNear = s * 0.35;
            const f64 dFar  = s * 2.10;
            const f64 hFar  = dFar * std::tan(fovRad * 0.5);
            const f64 wFar  = hFar * aspect;
            const f64 bw    = s * 0.32;
            const f64 bh    = s * 0.22;

            // Small camera body back rectangle
            const Vec3d backC = orig - fwd * dNear;
            const Vec3d b00 = backC - axX * bw - axY * bh;
            const Vec3d b10 = backC + axX * bw - axY * bh;
            const Vec3d b11 = backC + axX * bw + axY * bh;
            const Vec3d b01 = backC - axX * bw + axY * bh;
            emitSeg(b00, b10, th, camCol); emitSeg(b10, b11, th, camCol);
            emitSeg(b11, b01, th, camCol); emitSeg(b01, b00, th, camCol);

            // Frustum far corners
            const Vec3d farC = orig + fwd * dFar;
            const Vec3d f00 = farC - axX * wFar - axY * hFar;
            const Vec3d f10 = farC + axX * wFar - axY * hFar;
            const Vec3d f11 = farC + axX * wFar + axY * hFar;
            const Vec3d f01 = farC - axX * wFar + axY * hFar;

            emitSeg(orig, f00, th, camCol); emitSeg(orig, f10, th, camCol);
            emitSeg(orig, f11, th, camCol); emitSeg(orig, f01, th, camCol);
            emitSeg(f00, f10, th, camCol);  emitSeg(f10, f11, th, camCol);
            emitSeg(f11, f01, th, camCol);  emitSeg(f01, f00, th, camCol);

            // Up-direction indicator triangle above lens
            const Vec3d upBaseL = farC - axX * (wFar * 0.35) + axY * (hFar * 1.08);
            const Vec3d upBaseR = farC + axX * (wFar * 0.35) + axY * (hFar * 1.08);
            const Vec3d upTip   = farC + axY * (hFar * 1.48);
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
            if (tp && tp->targetGuid.isValid()) {
                const EntityId aimId = scene.findByGuid(tp->targetGuid);
                if (aimId.isValid() && scene.isAlive(aimId)) {
                    const EntityId parentId = scene.parentOf(ids[i]);
                    const Vec3d fromPt = (parentId.isValid() && scene.isAlive(parentId))
                                             ? scene.worldTransforms()[scene.toDense(parentId)].translationVec()
                                             : orig;
                    const Vec3d toPt = scene.worldTransforms()[scene.toDense(aimId)].translationVec();
                    emitSeg(fromPt, toPt, 1.15f, packRgba8(255, 168, 76, 170));
                }
            }
        }
    }
}

} // namespace frame::editor
