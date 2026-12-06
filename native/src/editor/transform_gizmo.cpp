#include "editor/transform_gizmo.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace frame::editor {

namespace {

constexpr f32 kGizmoArmDip      = 75.0f; // Exact Frame HTML gizmo size (75 * unit / 10 -> 10 units = 75 dip!)
constexpr f32 kGizmoScaleExtDip = 75.0f;
constexpr f32 kIdleAlphaNormal  = 0.40f; // Matches index.html frameGizmoOpacity = { normal: .4, plane: .5, rotation: .45 }
constexpr f32 kIdleAlphaPlane   = 0.50f;
constexpr f32 kIdleAlphaRot     = 0.45f;

// Exact canonical Frame combined Move/Rotate/Scale 3D gizmo mesh from index.html line 39732!
struct GizmoMeshSpec {
    GizmoPart part;
    u32       hexRgb;
    f32       idleAlpha;
    const f32* pos;
    u32        posCount; // vertices (x3 floats)
    const u8*  idx;
    u32        idxCount; // indices (x3 triangles)
};

constexpr f32 kPosGX[]  = {2,0,0, 2,2,0, 7,2,0, 7,0,0, 2,0,0, 7,0,0, 2,0,2, 7,0,2};
constexpr f32 kPosGY[]  = {0,2,0, 2,2,0, 2,7,0, 0,7,0, 0,2,0, 0,7,0, 0,2,2, 0,7,2};
constexpr f32 kPosGZ[]  = {0,0,2, 0,2,2, 0,2,7, 0,0,7, 0,0,2, 0,0,7, 2,0,2, 2,0,7};
constexpr u8  kIdxStrip[] = {0,1,2, 0,2,3, 4,5,7, 4,7,6};

constexpr f32 kPosGXY[] = {2,2,0, 7,2,0, 6.8f,3.3f,0, 6.3f,4.5f,0, 5.5f,5.5f,0, 4.5f,6.3f,0, 3.3f,6.8f,0, 2,7,0};
constexpr f32 kPosGXZ[] = {2,0,2, 2,0,7, 3.3f,0,6.8f, 4.5f,0,6.3f, 5.5f,0,5.5f, 6.3f,0,4.5f, 6.8f,0,3.3f, 7,0,2};
constexpr f32 kPosGYZ[] = {0,2,2, 0,7,2, 0,6.8f,3.3f, 0,6.3f,4.5f, 0,5.5f,5.5f, 0,4.5f,6.3f, 0,3.3f,6.8f, 0,2,7};
constexpr u8  kIdxPlane[] = {0,1,2, 0,2,3, 0,3,4, 0,4,5, 0,5,6, 0,6,7};

constexpr f32 kPosGSX[] = {7,0,0, 7,2,0, 10,2,0, 10,0,0, 7,0,0, 10,0,0, 7,0,2, 10,0,2};
constexpr f32 kPosGSY[] = {0,7,0, 2,7,0, 2,10,0, 0,10,0, 0,7,0, 0,10,0, 0,7,2, 0,10,2};
constexpr f32 kPosGSZ[] = {0,0,7, 0,2,7, 0,2,10, 0,0,10, 0,0,7, 0,0,10, 2,0,7, 2,0,10};

constexpr f32 kPosGRX[] = {0,2,7, 0,2,10, 0,3.3f,6.8f, 0,4,9.7f, 0,4.5f,6.3f, 0,5.9f,8.8f, 0,5.5f,5.5f, 0,7.5f,7.5f, 0,6.3f,4.5f, 0,8.8f,5.9f, 0,6.8f,3.3f, 0,9.7f,4, 0,7,2, 0,10,2};
constexpr f32 kPosGRY[] = {2,0,7, 2,0,10, 3.3f,0,6.8f, 4,0,9.7f, 4.5f,0,6.3f, 5.9f,0,8.8f, 5.5f,0,5.5f, 7.5f,0,7.5f, 6.3f,0,4.5f, 8.8f,0,5.9f, 6.8f,0,3.3f, 9.7f,0,4, 7,0,2, 10,0,2};
constexpr f32 kPosGRZ[] = {2,7,0, 2,10,0, 3.3f,6.8f,0, 4,9.7f,0, 4.5f,6.3f,0, 5.9f,8.8f,0, 5.5f,5.5f,0, 7.5f,7.5f,0, 6.3f,4.5f,0, 8.8f,5.9f,0, 6.8f,3.3f,0, 9.7f,4,0, 7,2,0, 10,2,0};
constexpr u8  kIdxArc[] = {0,1,2, 1,2,3, 3,2,4, 3,4,5, 5,4,6, 5,6,7, 7,6,8, 7,8,9, 9,8,10, 9,10,11, 11,10,12, 11,12,13};

constexpr f32 kPosGS[]  = {0,0,0, 2,0,0, 0,2,0, 0,0,2, 2,0,2, 2,2,0, 0,2,2};
constexpr u8  kIdxGS[]  = {0,1,4, 0,1,5, 0,2,5, 0,2,6, 0,3,4, 0,3,6};

constexpr std::array<GizmoMeshSpec, 13> kFrameGizmo3D = {{
    {GizmoPart::MoveX,        0xFF1111u, kIdleAlphaNormal, kPosGX,  8,  kIdxStrip, 12},
    {GizmoPart::MoveY,        0x00AA00u, kIdleAlphaNormal, kPosGY,  8,  kIdxStrip, 12},
    {GizmoPart::MoveZ,        0x0011FFu, kIdleAlphaNormal, kPosGZ,  8,  kIdxStrip, 12},
    {GizmoPart::PlaneXY,      0xCCAA00u, kIdleAlphaNormal, kPosGXY, 8,  kIdxPlane, 18},
    {GizmoPart::PlaneXZ,      0x881188u, kIdleAlphaNormal, kPosGXZ, 8,  kIdxPlane, 18},
    {GizmoPart::PlaneYZ,      0x00AA88u, kIdleAlphaNormal, kPosGYZ, 8,  kIdxPlane, 18},
    {GizmoPart::ScaleX,       0xFFAAAAu, kIdleAlphaNormal, kPosGSX, 8,  kIdxStrip, 12},
    {GizmoPart::ScaleY,       0xAAFFAAu, kIdleAlphaNormal, kPosGSY, 8,  kIdxStrip, 12},
    {GizmoPart::ScaleZ,       0xAAAAFFu, kIdleAlphaNormal, kPosGSZ, 8,  kIdxStrip, 12},
    {GizmoPart::RotateX,      0xFF1111u, kIdleAlphaNormal, kPosGRX, 14, kIdxArc,   36},
    {GizmoPart::RotateY,      0x11AA11u, kIdleAlphaNormal, kPosGRY, 14, kIdxArc,   36},
    {GizmoPart::RotateZ,      0x1122FFu, kIdleAlphaNormal, kPosGRZ, 14, kIdxArc,   36},
    {GizmoPart::ScaleUniform, 0xFFFFFFu, kIdleAlphaNormal, kPosGS,  7,  kIdxGS,    18},
}};

inline u32 packHexRgb(u32 hex, f32 alpha) {
    return packRgba8(
        static_cast<u8>((hex >> 16) & 0xFFu),
        static_cast<u8>((hex >> 8) & 0xFFu),
        static_cast<u8>(hex & 0xFFu),
        static_cast<u8>(std::clamp(std::lround(alpha * 255.0f), 0l, 255l)));
}

inline bool isScalePart(GizmoPart p) {
    return p == GizmoPart::ScaleX || p == GizmoPart::ScaleY || p == GizmoPart::ScaleZ || p == GizmoPart::ScaleUniform;
}

inline bool isRotatePart(GizmoPart p) {
    return p == GizmoPart::RotateX || p == GizmoPart::RotateY || p == GizmoPart::RotateZ || p == GizmoPart::RotateScreen;
}

bool pointInTriangle2D(Vec2f p, Vec2f a, Vec2f b, Vec2f c) {
    auto sgn = [](Vec2f p1, Vec2f p2, Vec2f p3) -> f32 {
        return (p1.x - p3.x) * (p2.y - p3.y) - (p2.x - p3.x) * (p1.y - p3.y);
    };
    const f32 d1 = sgn(p, a, b);
    const f32 d2 = sgn(p, b, c);
    const f32 d3 = sgn(p, c, a);
    const bool hasNeg = (d1 < -1e-4f) || (d2 < -1e-4f) || (d3 < -1e-4f);
    const bool hasPos = (d1 >  1e-4f) || (d2 >  1e-4f) || (d3 >  1e-4f);
    return !(hasNeg && hasPos);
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

// Emits projected triangles of a canonical Frame gizmo shape (shared identically by hit-test and draw!)
struct ProjectedGizmoShape {
    GizmoPart part;
    u32       hexRgb;
    f32       idleAlpha;
    std::vector<std::array<Vec2f, 3>> tris;
};

void buildProjectedFrameGizmoShapes(Vec3d pivotWorld,
                                    const Mat4d& basis,
                                    const std::array<f64, 3>& signs,
                                    bool allowScale,
                                    bool allowRotate,
                                    const ViewportCamera& cam,
                                    u32 viewW,
                                    u32 viewH,
                                    f32 uiScale,
                                    std::vector<ProjectedGizmoShape>& outShapes) {
    outShapes.clear();
    Vec2f originPx{};
    if (!cam.projectWorldToScreen(pivotWorld, viewW, viewH, originPx)) return;

    const f64 wpp = cam.worldPerPixelAt(pivotWorld, viewH);
    const f64 unitWorld = (static_cast<f64>(kGizmoArmDip * uiScale) * wpp) / 10.0;
    const Vec3d ax0 = basisAxis(basis, 0) * (signs[0] * unitWorld);
    const Vec3d ax1 = basisAxis(basis, 1) * (signs[1] * unitWorld);
    const Vec3d ax2 = basisAxis(basis, 2) * (signs[2] * unitWorld);

    bool axisVisible[3]{false, false, false};
    for (int i = 0; i < 3; ++i) {
        axisVisible[i] = !isAxisParallelToOrthoView(basisAxis(basis, i), cam);
    }

    auto partAllowedInOrtho = [&](GizmoPart p) -> bool {
        switch (p) {
        case GizmoPart::MoveX: case GizmoPart::ScaleX: return axisVisible[0];
        case GizmoPart::MoveY: case GizmoPart::ScaleY: return axisVisible[1];
        case GizmoPart::MoveZ: case GizmoPart::ScaleZ: return axisVisible[2];
        case GizmoPart::PlaneXY: case GizmoPart::RotateZ: return axisVisible[0] && axisVisible[1];
        case GizmoPart::PlaneXZ: case GizmoPart::RotateY: return axisVisible[0] && axisVisible[2];
        case GizmoPart::PlaneYZ: case GizmoPart::RotateX: return axisVisible[1] && axisVisible[2];
        default: return true;
        }
    };

    for (const auto& spec : kFrameGizmo3D) {
        if (!allowScale && isScalePart(spec.part)) continue;
        if (!allowRotate && isRotatePart(spec.part)) continue;
        if (!partAllowedInOrtho(spec.part)) continue;

        Vec2f pts[16]{};
        bool ok = true;
        for (u32 i = 0; i < spec.posCount; ++i) {
            const Vec3d wp = pivotWorld
                           + ax0 * static_cast<f64>(spec.pos[i * 3 + 0])
                           + ax1 * static_cast<f64>(spec.pos[i * 3 + 1])
                           + ax2 * static_cast<f64>(spec.pos[i * 3 + 2]);
            if (!cam.projectWorldToScreen(wp, viewW, viewH, pts[i])) {
                ok = false;
                break;
            }
        }
        if (!ok) continue;

        ProjectedGizmoShape shape{};
        shape.part      = spec.part;
        shape.hexRgb    = spec.hexRgb;
        shape.idleAlpha = spec.idleAlpha;
        shape.tris.reserve(spec.idxCount / 3);
        for (u32 i = 0; i + 2 < spec.idxCount; i += 3) {
            const Vec2f a = pts[spec.idx[i + 0]];
            const Vec2f b = pts[spec.idx[i + 1]];
            const Vec2f c = pts[spec.idx[i + 2]];
            const f32 area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (std::abs(area) < 0.05f) continue;
            shape.tris.push_back(area < 0.0f ? std::array<Vec2f, 3>{a, c, b} : std::array<Vec2f, 3>{a, b, c});
        }
        if (!shape.tris.empty()) outShapes.push_back(std::move(shape));
    }

    // Exact HTML white screen-plane square (P) and screen-plane rotation sector (SR) in Perspective!
    if (!cam.isOrtho()) {
        const f32 offY = 90.0f * uiScale;
        const f32 halfSq = 10.0f * uiScale;
        {
            ProjectedGizmoShape pShape{};
            pShape.part      = GizmoPart::MoveScreen;
            pShape.hexRgb    = 0xFFFFFFu;
            pShape.idleAlpha = kIdleAlphaPlane;
            const Vec2f p0{originPx.x - halfSq, originPx.y - offY - halfSq};
            const Vec2f p1{originPx.x + halfSq, originPx.y - offY - halfSq};
            const Vec2f p2{originPx.x + halfSq, originPx.y - offY + halfSq};
            const Vec2f p3{originPx.x - halfSq, originPx.y - offY + halfSq};
            pShape.tris.push_back({p0, p1, p2});
            pShape.tris.push_back({p0, p2, p3});
            outShapes.push_back(std::move(pShape));
        }
        if (allowRotate) {
            ProjectedGizmoShape srShape{};
            srShape.part      = GizmoPart::RotateScreen;
            srShape.hexRgb    = 0xFFFFFFu;
            srShape.idleAlpha = kIdleAlphaRot;
            const f32 r = 102.5f * uiScale;
            const Vec2f q0{originPx.x + 0.8f * r, originPx.y + 0.15f * r};
            const Vec2f q1{originPx.x + 1.0f * r, originPx.y + 0.20f * r};
            const Vec2f q2{originPx.x + 1.0f * r, originPx.y - 0.20f * r};
            const Vec2f q3{originPx.x + 0.8f * r, originPx.y - 0.15f * r};
            srShape.tris.push_back({q0, q1, q3});
            srShape.tris.push_back({q1, q2, q3});
            outShapes.push_back(std::move(srShape));
        }
    }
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
        const auto& roots = scene.selectedRootsCached();
        const auto& worlds = scene.worldTransforms();
        const auto& pivots = scene.localPivots();
        Vec3d sum{0.0, 0.0, 0.0};
        for (EntityId id : roots) {
            const u32 s = scene.toDense(id);
            const Mat4d pw = Mat4d::mulAffine(worlds[s], pivots[s]);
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
    buildProjectedFrameGizmoShapes(pivotWorld, basis, signs, allowScale, allowRotate, cam, viewW, viewH, uiScale, shapes);

    const Vec2f mouse{mouseX, mouseY};
    GizmoPart hit = GizmoPart::None;
    // Reverse painter's order (matches index.html gizmoHit: top-most drawn shape wins!)
    for (int i = static_cast<int>(shapes.size()) - 1; i >= 0; --i) {
        for (const auto& t : shapes[static_cast<size_t>(i)].tris) {
            if (pointInTriangle2D(mouse, t[0], t[1], t[2])) {
                hit = shapes[static_cast<size_t>(i)].part;
                break;
            }
        }
        if (hit != GizmoPart::None) break;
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
                                         Vec3d& outWorldPos,
                                         f32 visibleSurfaceDepth) const {
    const f32 snapRadPx = 14.0f;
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
        u32   stableId = 0;
        u32   meshIdx  = kInvalidU32;
        Mat4d world    = Mat4d::identity();
        Mat4d invWorld = Mat4d::identity();
        f64   nearT    = 0.0;
        bool  opaque   = true;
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
                    considerWorldPt(w.transformPoint(sd->cage.vertices[vi].pos), ids[i].raw, static_cast<u32>(vi));
                }
            }
        }

        // 2. Broad-phase visible mesh spheres against cursor snap cone (all scene entities!)
        if (meshes.empty()) continue;
        const u32 mi = mIdxs[i];
        if (mi == kInvalidU32 || mi >= meshes.size() || meshes[mi].positions.empty()) continue;
        const Vec3d sc = w.transformPoint({sphs[i].x, sphs[i].y, sphs[i].z});
        const f64   wr = std::max<f64>(static_cast<f64>(sphs[i].r) * w.maxAxisScale(), 1e-4);
        f64 nearT = 0.0;
        if (!sphereHitsCone(sc, wr, nearT)) continue;
        meshCands.push_back({ids[i].raw, mi, w, Mat4d::inverseAffine(w), nearT, isMatOpaque(matIds[i], matTypes[i], colors[i])});
    }

    // 3. Also broad-phase ALL generator occurrences (Instance / Symmetry / Cloner — zero 4096 cap!)
    if (!meshes.empty() && scene.hasActiveGenerators() && !scene.lastEvaluatedOccurrences().empty()) {
        const auto& occs = scene.lastEvaluatedOccurrences();
        for (size_t oi = 0; oi < occs.size(); ++oi) {
            const auto& occ = occs[oi];
            if ((occ.flags & kEntityVisible) == 0 || occ.meshIndex >= meshes.size()) continue;
            if (!componentDrag_ && !splineDrag_ && (occ.flags & kEntitySelected) != 0) continue;
            if (meshes[occ.meshIndex].positions.empty()) continue;
            const Vec3d sc = occ.world.transformPoint({occ.localSphere.x, occ.localSphere.y, occ.localSphere.z});
            const f64   wr = std::max<f64>(static_cast<f64>(occ.localSphere.r) * occ.world.maxAxisScale(), 1e-4);
            f64 nearT = 0.0;
            if (!sphereHitsCone(sc, wr, nearT)) continue;
            const u32 sid = (occ.ownerId.raw ^ (static_cast<u32>(oi + 1u) * 2654435761u));
            meshCands.push_back({sid, occ.meshIndex, occ.world, Mat4d::inverseAffine(occ.world), nearT,
                                 isMatOpaque(occ.materialId, occ.matType, occ.colorRgba8)});
        }
    }

    // Sort candidate meshes nearest-first and collect ALL vertices within snapRadPx (zero vertex stride cap!)
    std::sort(meshCands.begin(), meshCands.end(), [](const SnapMeshCand& a, const SnapMeshCand& b) {
        return a.nearT < b.nearT;
    });
    const size_t maxCandMeshes = std::min<size_t>(meshCands.size(), 64u);
    for (size_t ci = 0; ci < maxCandMeshes; ++ci) {
        const auto& c = meshCands[ci];
        const CanonicalMesh& m = meshes[c.meshIdx];
        for (size_t vi = 0; vi < m.positions.size(); ++vi) {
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
        // Fast GPU visible-depth rejection when GPU VisBuf reported a much closer opaque surface under cursor
        if (visibleSurfaceDepth > 0.0f && cand.d2 <= 9.0f) {
            const f64 wpp = cam.worldPerPixelAt(cand.wp, viewH);
            const f64 gpuTol = std::max<f64>(wpp * 4.0, static_cast<f64>(visibleSurfaceDepth) * 0.015);
            if (static_cast<f64>(cand.vDepth) > static_cast<f64>(visibleSurfaceDepth) + gpuTol) {
                return true;
            }
        }
        const f64 maxT = distToVert * (1.0 - 2e-3);
        for (size_t ci = 0; ci < maxCandMeshes; ++ci) {
            const auto& oc = meshCands[ci];
            if (!oc.opaque) continue;
            if (oc.nearT > distToVert) continue;
            const CanonicalMesh& m = meshes[oc.meshIdx];
            if (m.indices.size() < 3) continue;
            const Vec3d roL = oc.invWorld.transformPoint(ro);
            const Vec3d rdL = oc.invWorld.transformVector(rd);
            const f64 rdLen = length(rdL);
            if (rdLen < 1e-12) continue;
            const Vec3d rdUnit = rdL * (1.0 / rdLen);
            const f64 maxLocalT = maxT * rdLen;
            if (!rayAabbLocal(roL, rdUnit, m.bounds, maxLocalT)) continue;
            const size_t triCount = m.indices.size() / 3;
            for (size_t t = 0; t < triCount; ++t) {
                const Vec3f& p0 = m.positions[m.indices[t * 3 + 0]];
                const Vec3f& p1 = m.positions[m.indices[t * 3 + 1]];
                const Vec3f& p2 = m.positions[m.indices[t * 3 + 2]];
                if (rayTriangleHit(roL, rdUnit, {p0.x, p0.y, p0.z}, {p1.x, p1.y, p1.z}, {p2.x, p2.y, p2.z}, maxLocalT)) {
                    return true;
                }
            }
        }
        return false;
    };

    // Return the first visible (non-occluded) highest-priority candidate!
    const size_t maxCheck = std::min<size_t>(hitVerts.size(), 64u);
    for (size_t i = 0; i < maxCheck; ++i) {
        if (!isVertexOccluded(hitVerts[i])) {
            outWorldPos = hitVerts[i].wp;
            return true;
        }
    }
    return false;
}

f64 TransformGizmo::computeRadialRotateStepDeg(f32 distFromPivotPx, f32 uiScale) {
    const f32 dDip = distFromPivotPx / std::max(uiScale, 0.5f);
    if (dDip < 95.0f)  return 10.0;
    if (dDip < 180.0f) return 5.0;
    return 1.0;
}

static bool isMoveGizmoPart(GizmoPart part) {
    switch (part) {
    case GizmoPart::MoveX:
    case GizmoPart::MoveY:
    case GizmoPart::MoveZ:
    case GizmoPart::PlaneXY:
    case GizmoPart::PlaneXZ:
    case GizmoPart::PlaneYZ:
    case GizmoPart::MoveScreen:
        return true;
    default:
        return false;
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
                                       f32 visibleSurfaceDepth) {
    outWorldDelta  = Mat4d::identity();
    hasSnapTarget_ = false;
    bool deltaValid = false;

    const ViewportCamera& effCam = hasStartCam_ ? startCam_ : cam;
    const u32 effViewW = hasStartCam_ ? startViewW_ : viewW;
    const u32 effViewH = hasStartCam_ ? startViewH_ : viewH;

    Vec3d rayO{}, rayD{};
    effCam.screenToWorldRay(mouseX, mouseY, effViewW, effViewH, rayO, rayD);

    const f64 qStep = computeAdaptiveStep(effCam);

    // Measure snap distance from the projected Move target first, falling back to pointer ray for off-axis alignment.
    auto findMoveSnap = [&](Vec3d projTargetWorld, Vec3d& outSnapPt) -> bool {
        if (!useSnap || !sceneForSnap) return false;
        Vec2f projPx{};
        if (effCam.projectWorldToScreen(projTargetWorld, effViewW, effViewH, projPx)) {
            if (findSnapVertexWorld(*sceneForSnap, meshesForSnap, effCam, effViewW, effViewH, projPx.x, projPx.y, outSnapPt, visibleSurfaceDepth)) {
                return true;
            }
        }
        return findSnapVertexWorld(*sceneForSnap, meshesForSnap, effCam, effViewW, effViewH, mouseX, mouseY, outSnapPt, visibleSurfaceDepth);
    };

    switch (activePart_) {
    case GizmoPart::MoveX:
    case GizmoPart::MoveY:
    case GizmoPart::MoveZ: {
        const int ai = axisIndexForPart(activePart_);
        const Vec3d axisDir = basisAxis(startBasis_, ai) * frozenSigns_[ai];
        const f64 curParam = closestParamOnAxis(rayO, rayD, startPivotWorld_, axisDir);
        f64 dist = curParam - startAxisParam_;
        Vec3d vertexSnapPt{};
        const Vec3d projTarget = startPivotWorld_ + axisDir * dist;
        if (findMoveSnap(projTarget, vertexSnapPt)) {
            dist = dot(vertexSnapPt - startPivotWorld_, axisDir);
            hasSnapTarget_   = true;
            snapTargetWorld_ = startPivotWorld_ + axisDir * dist;
        } else if (useSnap) {
            // World-grid snap along constrained axis
            const Vec3d snapped{
                std::round(projTarget.x / qStep) * qStep,
                std::round(projTarget.y / qStep) * qStep,
                std::round(projTarget.z / qStep) * qStep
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
        const int uIdx = (normalAxis + 1) % 3;
        const int vIdx = (normalAxis + 2) % 3;
        const Vec3d planeN = basisAxis(startBasis_, normalAxis);
        const Vec3d uAxis  = basisAxis(startBasis_, uIdx);
        const Vec3d vAxis  = basisAxis(startBasis_, vIdx);
        Vec3d hit{};
        if (intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, hit)) {
            Vec3d delta = hit - startPlaneHit_;
            const Vec3d projTarget = startPivotWorld_ + delta;
            Vec3d vertexSnapPt{};
            if (findMoveSnap(projTarget, vertexSnapPt)) {
                Vec3d raw = vertexSnapPt - startPivotWorld_;
                delta = raw - planeN * dot(raw, planeN); // Keep movement strictly in constrained plane!
                hasSnapTarget_   = true;
                snapTargetWorld_ = startPivotWorld_ + delta;
            } else if (useSnap) {
                Vec3d snapped{
                    std::round(projTarget.x / qStep) * qStep,
                    std::round(projTarget.y / qStep) * qStep,
                    std::round(projTarget.z / qStep) * qStep
                };
                Vec3d raw = snapped - startPivotWorld_;
                delta = raw - planeN * dot(raw, planeN);
                hasSnapTarget_   = true;
                snapTargetWorld_ = startPivotWorld_ + delta;
            } else if (useQuantize) {
                // Quantize in the plane's local orthonormal axes so oblique Object planes keep zero normal drift!
                const f64 du = std::round(dot(delta, uAxis) / qStep) * qStep;
                const f64 dv = std::round(dot(delta, vAxis) / qStep) * qStep;
                delta = uAxis * du + vAxis * dv;
            }
            outWorldDelta = Mat4d::translation(delta);
            deltaValid = dot(delta, delta) > 1e-16;
        }
        break;
    }
    case GizmoPart::MoveScreen: {
        const Vec3f cf = effCam.forward();
        const Vec3d planeN = normalize(Vec3d{cf.x, cf.y, cf.z});
        Vec3d hit{};
        if (intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, hit)) {
            Vec3d delta = hit - startPlaneHit_;
            const Vec3d projTarget = startPivotWorld_ + delta;
            Vec3d vertexSnapPt{};
            if (findMoveSnap(projTarget, vertexSnapPt)) {
                if (effCam.isOrtho()) {
                    const Vec3d raw = vertexSnapPt - startPivotWorld_;
                    delta = raw - planeN * dot(raw, planeN);
                    snapTargetWorld_ = startPivotWorld_ + delta;
                } else {
                    delta = vertexSnapPt - startPivotWorld_;
                    snapTargetWorld_ = vertexSnapPt;
                }
                hasSnapTarget_ = true;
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
    case GizmoPart::RotateScreen: {
        const Vec3f cf = effCam.forward();
        const Vec3d axisDir = normalize(Vec3d{-cf.x, -cf.y, -cf.z});
        Vec2f pivPx{};
        f64 angle = 0.0;
        if (effCam.projectWorldToScreen(startPivotWorld_, effViewW, effViewH, pivPx)) {
            const f64 curAng = std::atan2(static_cast<f64>(-(mouseY - pivPx.y)), static_cast<f64>(mouseX - pivPx.x));
            angle = curAng - startAngleRad_;
        }
        if (useQuantize) {
            const f32 rPx = std::hypot(mouseX - pivPx.x, mouseY - pivPx.y);
            const f64 step = computeRadialRotateStepDeg(rPx, startUiScale_) * (kPiD / 180.0);
            angle = std::round(angle / step) * step;
        }
        const Mat4d toP   = Mat4d::translation(startPivotWorld_);
        const Mat4d fromP = Mat4d::translation(-startPivotWorld_);
        outWorldDelta = Mat4d::mulAffine(toP, Mat4d::mulAffine(Mat4d::rotationAxisAngle(axisDir, angle), fromP));
        deltaValid = std::abs(angle) > 1e-10;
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
            if (effCam.projectWorldToScreen(startPivotWorld_, effViewW, effViewH, pivPx)) {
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
        const f64 span = std::max(startScaleSpan_[ai], 1e-4);
        f64 deltaP = curParam - startAxisParam_;
        f64 factor = 1.0 + deltaP / span;
        constexpr f64 kMinScale = 1e-4;
        // Frame contract: excess drag below minimum scale must NOT accumulate dead-zone!
        if (factor < kMinScale) {
            factor = kMinScale;
            startAxisParam_ = curParam - (kMinScale - 1.0) * span;
        }
        if (useQuantize) {
            const f64 step = computeAdaptiveStep(effCam);
            const f64 qDelta = std::round((factor - 1.0) * span / step) * step;
            factor = std::max(1.0 + qDelta / span, kMinScale);
        }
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
        constexpr f64 kMinScale = 1e-4;
        const f64 diag = (static_cast<f64>(mouseX - startMouseX_) - static_cast<f64>(mouseY - startMouseY_)) * 0.005;
        f64 factor = 1.0 + diag;
        // Frame contract: excess drag below minimum scale must NOT accumulate dead-zone!
        if (factor < kMinScale) {
            const f64 excessPx = (kMinScale - factor) / 0.005;
            startMouseX_ -= static_cast<f32>(excessPx * 0.5);
            startMouseY_ += static_cast<f32>(excessPx * 0.5);
            factor = kMinScale;
        }
        if (useQuantize) factor = std::max(std::round(factor * 10.0) * 0.1, kMinScale);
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
                               bool ctrlDuplicate,
                               std::span<const CanonicalMesh> meshes) {
    const GizmoPart part = hitTest(scene, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;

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
    startScaleSpan_ = {0.0, 0.0, 0.0};
    const Vec3d ax0 = basisAxis(startBasis_, 0);
    const Vec3d ax1 = basisAxis(startBasis_, 1);
    const Vec3d ax2 = basisAxis(startBasis_, 2);
    auto accumBoundPt = [&](Vec3d wp) {
        const Vec3d d = wp - startPivotWorld_;
        startScaleSpan_[0] = std::max(startScaleSpan_[0], std::abs(dot(d, ax0)));
        startScaleSpan_[1] = std::max(startScaleSpan_[1], std::abs(dot(d, ax1)));
        startScaleSpan_[2] = std::max(startScaleSpan_[2], std::abs(dot(d, ax2)));
    };
    for (EntityId id : roots) {
        const u32 s = scene.toDense(id);
        DragSnapshot snap{};
        snap.id          = id;
        snap.guid        = scene.guids()[s];
        snap.beforeWorld = scene.worldTransforms()[s];
        snap.beforeLocal = scene.localTransforms()[s];
        snap.beforePivot = scene.localPivots()[s];
        const u32 pSlot  = scene.parentSlots()[s];
        snap.parentWorldInv = (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner)
                                  ? Mat4d::inverseAffine(scene.worldTransforms()[pSlot])
                                  : Mat4d::identity();
        snapshots_.push_back(snap);

        // Measure farthest selected boundary from pivot along basis axes for exact linear scaling!
        const Mat4d dispW = symOccActive_ ? Mat4d::mulAffine(symSourceToOcc_, snap.beforeWorld) : snap.beforeWorld;
        const u32 mi = scene.meshIndices()[s];
        if (!meshes.empty() && mi < meshes.size() && !meshes[mi].positions.empty()) {
            const Aabb3f& b = meshes[mi].bounds;
            for (int c = 0; c < 8; ++c) {
                const Vec3d lp{
                    (c & 1) ? b.max.x : b.min.x,
                    (c & 2) ? b.max.y : b.min.y,
                    (c & 4) ? b.max.z : b.min.z
                };
                accumBoundPt(dispW.transformPoint(lp));
            }
        } else if (const auto* sd = scene.splineData(id); sd && !sd->cage.vertices.empty()) {
            for (const auto& v : sd->cage.vertices) accumBoundPt(dispW.transformPoint(v.pos));
        } else {
            const auto& ls = scene.localSpheres()[s];
            const Vec3d wc = dispW.transformPoint({ls.x, ls.y, ls.z});
            const f64 wr = static_cast<f64>(ls.r) * dispW.maxAxisScale();
            accumBoundPt(wc + ax0 * wr); accumBoundPt(wc - ax0 * wr);
            accumBoundPt(wc + ax1 * wr); accumBoundPt(wc - ax1 * wr);
            accumBoundPt(wc + ax2 * wr); accumBoundPt(wc - ax2 * wr);
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (startScaleSpan_[i] < 1e-4) startScaleSpan_[i] = startWorldSize_;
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
    case GizmoPart::MoveScreen: {
        const Vec3f cf = cam.forward();
        const Vec3d planeN = normalize(Vec3d{cf.x, cf.y, cf.z});
        if (!intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, startPlaneHit_)) startPlaneHit_ = startPivotWorld_;
        break;
    }
    case GizmoPart::RotateScreen: {
        Vec2f pivPx{};
        if (cam.projectWorldToScreen(startPivotWorld_, viewW, viewH, pivPx)) {
            startAngleRad_ = std::atan2(static_cast<f64>(-(mouseY - pivPx.y)), static_cast<f64>(mouseX - pivPx.x));
        } else {
            startAngleRad_ = 0.0;
        }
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
                                std::span<const CanonicalMesh> meshes,
                                f32 visibleSurfaceDepth) {
    if (!dragging_ || componentDrag_ || snapshots_.empty()) return;

    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    if (computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, meshes, worldDelta, visibleSurfaceDepth)) {
        moved_ = true;
    }

    // Frame Symmetry contract: conjugate displayed occurrence delta back to authored source!
    const Mat4d effectiveDelta = symOccActive_
                                     ? Mat4d::mulAffine(symOccToSource_, Mat4d::mulAffine(worldDelta, symSourceToOcc_))
                                     : worldDelta;

    for (const auto& snap : snapshots_) {
        if (!scene.isAlive(snap.id)) continue;
        if (dragPivotEdit_) {
            const Mat4d invBeforeWorld = Mat4d::inverseAffine(snap.beforeWorld);
            const Mat4d pivotWorldNew  = Mat4d::mulAffine(effectiveDelta, Mat4d::mulAffine(snap.beforeWorld, snap.beforePivot));
            const Mat4d newLocalPivot  = Mat4d::mulAffine(invBeforeWorld, pivotWorldNew);
            scene.setLocalPivot(snap.id, newLocalPivot);
        } else {
            const Mat4d newWorld = Mat4d::mulAffine(effectiveDelta, snap.beforeWorld);
            const Mat4d newLocal = Mat4d::mulAffine(snap.parentWorldInv, newWorld);
            scene.setLocalTransform(snap.id, newLocal);
        }
    }
}

void TransformGizmo::endDrag(SceneStore& scene, CommandBus& bus) {
    if (!dragging_ || componentDrag_) return;
    dragging_      = false;
    hasSnapTarget_ = false;
    symOccActive_  = false;
    hasStartCam_   = false;

    if (ctrlDuplicated_) {
        if (!moved_) {
            // Zero-motion Ctrl press/release must not retain temporary copies or create Undo!
            for (auto it = duplicatedCreateSnaps_.rbegin(); it != duplicatedCreateSnaps_.rend(); ++it) {
                EntityId eid = scene.findByGuid(it->guid);
                if (eid.isValid()) scene.destroyEntity(eid);
            }
            scene.setSelection(preDupSelection_);
        } else {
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
        }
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
            item.affectsPivot = dragPivotEdit_;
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
    dragPivotEdit_  = false;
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
        // Restore BOTH authored local transform and local pivot regardless of current Pivot Edit toggle state!
        for (const auto& snap : snapshots_) {
            if (!scene.isAlive(snap.id)) continue;
            scene.setLocalTransform(snap.id, snap.beforeLocal);
            scene.setLocalPivot(snap.id, snap.beforePivot);
        }
    }
    snapshots_.clear();
    duplicatedCreateSnaps_.clear();
    preDupSelection_.clear();
    ctrlDuplicated_ = false;
    dragPivotEdit_  = false;
    hasStartCam_    = false;
    dragging_       = false;
    hasSnapTarget_  = false;
    symOccActive_   = false;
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
    const bool allowScale  = !loneVert && !pivotEdit_;
    const bool allowRotate = !loneVert || pivotEdit_;
    const GizmoPart part = hitTestFrame(pivotWorld, basis, allowScale, allowRotate, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;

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
    moved_                = false;
    startMouseX_          = mouseX;
    startMouseY_          = mouseY;
    startUiScale_         = uiScale;
    startWorldSize_       = std::max(cam.worldPerPixelAt(startPivotWorld_, viewH) * static_cast<f64>(kGizmoArmDip * uiScale), 1e-4);

    // Measure farthest selected boundary from pivot along basis axes for exact linear axis scaling!
    startScaleSpan_ = {0.0, 0.0, 0.0};
    {
        const Vec3d ax0 = basisAxis(startBasis_, 0);
        const Vec3d ax1 = basisAxis(startBasis_, 1);
        const Vec3d ax2 = basisAxis(startBasis_, 2);
        for (u32 lv : affected) {
            if (lv >= topo.logicalPositions.size()) continue;
            const Vec3f& lp = topo.logicalPositions[lv];
            const Vec3d wp = ownerWorld.transformPoint({lp.x, lp.y, lp.z});
            const Vec3d d = wp - startPivotWorld_;
            startScaleSpan_[0] = std::max(startScaleSpan_[0], std::abs(dot(d, ax0)));
            startScaleSpan_[1] = std::max(startScaleSpan_[1], std::abs(dot(d, ax1)));
            startScaleSpan_[2] = std::max(startScaleSpan_[2], std::abs(dot(d, ax2)));
        }
        for (int i = 0; i < 3; ++i) {
            if (startScaleSpan_[i] < 1e-4) startScaleSpan_[i] = startWorldSize_;
        }
    }

    compOwnerId_          = ownerId;
    compOwnerWorld_       = ownerWorld;
    compOwnerWorldInv_    = Mat4d::inverseAffine(ownerWorld);
    compBeforeMesh_       = mesh;
    compBeforeSel_        = sel;
    compStartPositions_   = mesh.positions;
    compAffectedLogVerts_ = affected;
    compDirectVertIndices_.clear();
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
    case GizmoPart::MoveScreen: {
        const Vec3f cf = cam.forward();
        const Vec3d planeN = normalize(Vec3d{cf.x, cf.y, cf.z});
        if (!intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, startPlaneHit_)) startPlaneHit_ = startPivotWorld_;
        break;
    }
    case GizmoPart::RotateScreen: {
        Vec2f pivPx{};
        if (cam.projectWorldToScreen(startPivotWorld_, viewW, viewH, pivPx)) {
            startAngleRad_ = std::atan2(static_cast<f64>(-(mouseY - pivPx.y)), static_cast<f64>(mouseX - pivPx.x));
        } else {
            startAngleRad_ = 0.0;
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
    const bool preAllowScale  = !preLoneVert && !pivotEdit_;
    const bool preAllowRotate = !preLoneVert || pivotEdit_;
    const GizmoPart testPart = hitTestFrame(pivotWorld, basis, preAllowScale, preAllowRotate, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (testPart == GizmoPart::None) return false;

    // Frame contract: Ctrl wins over Shift!
    // - Polygon + Ctrl: copy complete selected triangles only
    // - Edge + Ctrl/Shift: extrude selected edges
    // - Polygon + Shift: extrude perimeter walls (no interior walls)
    CanonicalMesh savedPreOp;
    const mesh_edit::ComponentSelection savedPreSel = sel;
    bool mutated = false;
    bool isFaceCopy = false;
    if (!pivotEdit_) {
        if (ctrlCopy && mode == mesh_edit::EditMode::Polygon && !sel.faces.empty()) {
            savedPreOp = mesh;
            if (mesh_edit::duplicateSelectedFaces(mesh, sel) > 0) {
                topo = mesh_edit::LogicalMeshTopology::build(mesh);
                mutated = true;
                isFaceCopy = true;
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
    }

    if (!beginComponentDrag(scene, ownerId, mesh, topo, sel, mode, cam, viewW, viewH, uiScale, mouseX, mouseY,
                            mutated ? false : softSelection, softRadius)) {
        if (mutated) {
            mesh = std::move(savedPreOp);
            sel  = savedPreSel;
            topo = mesh_edit::LogicalMeshTopology::build(mesh);
        }
        return false;
    }

    if (mutated) {
        compBeforeMesh_      = std::move(savedPreOp);
        compBeforeSel_       = savedPreSel;
        compTopologyMutated_ = true;
        if (isFaceCopy) {
            // Move ONLY the copied faces' alias vertices, never the coincident original faces!
            std::vector<u32> copiedVerts;
            copiedVerts.reserve(sel.faces.size() * 3);
            const u32 triCount = static_cast<u32>(mesh.indices.size() / 3);
            for (u32 f : sel.faces) {
                if (f >= triCount) continue;
                copiedVerts.push_back(mesh.indices[f * 3 + 0]);
                copiedVerts.push_back(mesh.indices[f * 3 + 1]);
                copiedVerts.push_back(mesh.indices[f * 3 + 2]);
            }
            std::sort(copiedVerts.begin(), copiedVerts.end());
            copiedVerts.erase(std::unique(copiedVerts.begin(), copiedVerts.end()), copiedVerts.end());
            compDirectVertIndices_ = std::move(copiedVerts);
        }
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
                                         f32 visibleSurfaceDepth) {
    if (!dragging_ || !componentDrag_) return false;
    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    const bool valid = computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, allMeshes, worldDelta, visibleSurfaceDepth);
    if (valid) moved_ = true;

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

bool TransformGizmo::endComponentDrag(CanonicalMesh& mesh,
                                      mesh_edit::ComponentSelection& sel,
                                      mesh_edit::EditMode mode,
                                      CanonicalMesh& outBeforeMesh,
                                      u32* outAutoWeldedVert) {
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
        }
        compBeforeMesh_ = CanonicalMesh{};
        compBeforeSel_.clear();
        compStartPositions_.clear();
        compAffectedLogVerts_.clear();
        compDirectVertIndices_.clear();
        compSoftWeights_.clear();
        compUseSoftSel_      = false;
        compTopologyMutated_ = false;
        moved_               = false;
        return false;
    }

    // Frame contract: Only completed single-vertex Move may auto-weld within its editable owner!
    u32 weldedDest = kInvalidU32;
    if (isMoveGizmoPart(finishedPart) && compSingleVertex_ && !compTopologyMutated_ &&
        mode == mesh_edit::EditMode::Vertex && compAffectedLogVerts_.size() == 1) {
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
    compBeforeSel_.clear();
    compStartPositions_.clear();
    compAffectedLogVerts_.clear();
    compDirectVertIndices_.clear();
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
    compBeforeSel_.clear();
    compStartPositions_.clear();
    compAffectedLogVerts_.clear();
    compDirectVertIndices_.clear();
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
    const bool allowScale  = allowRotScale && !pivotEdit_;
    const bool allowRotate = allowRotScale || pivotEdit_;
    const GizmoPart part = hitTestFrame(pivotWorld, basis, allowScale, allowRotate, cam, viewW, viewH, uiScale, mouseX, mouseY);
    if (part == GizmoPart::None) return false;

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
    startMouseY_       = mouseY;
    startUiScale_      = uiScale;
    startWorldSize_    = std::max(cam.worldPerPixelAt(startPivotWorld_, viewH) * static_cast<f64>(kGizmoArmDip * uiScale), 1e-4);
    compOwnerId_       = ownerId;
    compOwnerWorld_    = ownerWorld;
    compOwnerWorldInv_ = Mat4d::inverseAffine(ownerWorld);
    splineBeforeData_  = *sd;
    splineBeforeSel_   = sel;
    splineTopologyMutated_ = false;

    splineBeforePos_.resize(sd->cage.vertices.size());
    for (size_t i = 0; i < sd->cage.vertices.size(); ++i) splineBeforePos_[i] = sd->cage.vertices[i].pos;
    splineBeforeHandles_.resize(sd->cage.segments.size());
    for (size_t i = 0; i < sd->cage.segments.size(); ++i) {
        splineBeforeHandles_[i] = {sd->cage.segments[i].ha, sd->cage.segments[i].hb};
    }

    const auto affVerts = sel.affectedVertices(sd->cage);
    splineSingleVertex_  = !sel.activeHandle.isValid() && affVerts.size() == 1;
    splineSingleVertIdx_ = splineSingleVertex_ ? affVerts[0] : kInvalidU32;

    // Measure farthest selected control / tangent boundary from pivot along basis axes for linear axis scaling!
    startScaleSpan_ = {0.0, 0.0, 0.0};
    {
        const Vec3d ax0 = basisAxis(startBasis_, 0);
        const Vec3d ax1 = basisAxis(startBasis_, 1);
        const Vec3d ax2 = basisAxis(startBasis_, 2);
        auto accumSpanPt = [&](Vec3d wp) {
            const Vec3d d = wp - startPivotWorld_;
            startScaleSpan_[0] = std::max(startScaleSpan_[0], std::abs(dot(d, ax0)));
            startScaleSpan_[1] = std::max(startScaleSpan_[1], std::abs(dot(d, ax1)));
            startScaleSpan_[2] = std::max(startScaleSpan_[2], std::abs(dot(d, ax2)));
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
        for (int i = 0; i < 3; ++i) {
            if (startScaleSpan_[i] < 1e-4) startScaleSpan_[i] = startWorldSize_;
        }
    }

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
    case GizmoPart::MoveScreen: {
        const Vec3f cf = cam.forward();
        const Vec3d planeN = normalize(Vec3d{cf.x, cf.y, cf.z});
        if (!intersectRayPlane(rayO, rayD, startPivotWorld_, planeN, startPlaneHit_)) startPlaneHit_ = startPivotWorld_;
        break;
    }
    case GizmoPart::RotateScreen: {
        Vec2f pivPx{};
        if (cam.projectWorldToScreen(startPivotWorld_, viewW, viewH, pivPx)) {
            startAngleRad_ = std::atan2(static_cast<f64>(-(mouseY - pivPx.y)), static_cast<f64>(mouseX - pivPx.x));
        } else {
            startAngleRad_ = 0.0;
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
                                       bool shiftAction) {
    if (!scene.isAlive(ownerId) || sel.empty()) return false;
    SplineNodeData* sd = scene.splineDataMut(ownerId);
    if (!sd || sd->cage.vertices.empty()) return false;

    const SplineNodeData origBefore = *sd;
    const spline_edit::SplineSelection origSel = sel;
    bool topoMutated = false;

    // Only apply Ctrl copy / Shift extrude on non-handle, non-pivot-edit drags!
    if (!pivotEdit_ && !sel.activeHandle.isValid()) {
        if (!sel.segments.empty() && (ctrlAction || shiftAction)) {
            // Frame contract: edge Ctrl or Shift extrudes selected segments into quad cells!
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
        }
    }

    if (!beginSplineDrag(scene, ownerId, sel, cam, viewW, viewH, uiScale, mouseX, mouseY)) {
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
                                      f32 visibleSurfaceDepth) {
    if (!dragging_ || !splineDrag_ || !scene.isAlive(compOwnerId_)) return false;
    SplineNodeData* sd = scene.splineDataMut(compOwnerId_);
    if (!sd) return false;

    const bool useQ = quantizeEnabled_ || (tempQuantize && !snapEnabled_);
    const bool useS = snapEnabled_ && !useQ;

    Mat4d worldDelta = Mat4d::identity();
    const bool valid = computeWorldDelta(cam, viewW, viewH, mouseX, mouseY, useQ, useS, &scene, allMeshes, worldDelta, visibleSurfaceDepth);
    if (valid) moved_ = true;

    if (dragPivotEdit_) {
        hasTempCompPivot_   = true;
        tempCompPivotWorld_ = worldDelta.transformPoint(startPivotWorld_);
        tempCompBasis_      = Mat4d::polarDecomposeBasis(Mat4d::mulAffine(worldDelta, startBasis_));
        return valid;
    }

    const Mat4d localDelta = Mat4d::mulAffine(compOwnerWorldInv_, Mat4d::mulAffine(worldDelta, compOwnerWorld_));
    spline_edit::applySplineTransformDelta(sd->cage, sel, splineBeforePos_, splineBeforeHandles_, localDelta, breakHandle);
    return valid;
}

bool TransformGizmo::endSplineDrag(SceneStore& scene,
                                   spline_edit::SplineSelection& sel,
                                   u32* outAutoWeldedVert) {
    if (!dragging_ || !splineDrag_) return false;
    const GizmoPart finishedPart = activePart_;
    const bool wasPivotEdit = dragPivotEdit_;
    dragging_      = false;
    splineDrag_    = false;
    hasSnapTarget_ = false;
    hasStartCam_   = false;
    dragPivotEdit_ = false;
    activePart_    = GizmoPart::None;

    if (wasPivotEdit || !moved_ || !scene.isAlive(compOwnerId_)) {
        if (!wasPivotEdit && splineTopologyMutated_ && scene.isAlive(compOwnerId_)) {
            scene.setSplineData(compOwnerId_, splineBeforeData_, false);
            sel = splineBeforeSel_;
        }
        splineBeforePos_.clear();
        splineBeforeHandles_.clear();
        splineBeforeSel_.clear();
        splineTopologyMutated_ = false;
        moved_ = false;
        return false;
    }

    SplineNodeData* sd = scene.splineDataMut(compOwnerId_);
    if (!sd) return false;

    u32 weldedDest = kInvalidU32;
    if (isMoveGizmoPart(finishedPart) && splineSingleVertex_ && splineSingleVertIdx_ != kInvalidU32) {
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
    splineBeforeSel_.clear();
    splineTopologyMutated_ = false;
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
    splineBeforeSel_.clear();
    splineTopologyMutated_ = false;
    hasStartCam_   = false;
    dragPivotEdit_ = false;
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

    const auto signs = dragging_ ? frozenSigns_ : computeReflectionSigns(pivotWorld, basis, cam);
    std::vector<ProjectedGizmoShape> shapes;
    buildProjectedFrameGizmoShapes(pivotWorld, basis, signs, allowScale, allowRotate, cam, viewW, viewH, uiScale, shapes);

    // Emit exact Frame HTML combined gizmo triangles (translucent idle, fully opaque on hover/active!)
    for (const auto& shape : shapes) {
        const bool active  = dragging_ && (activePart_ == shape.part);
        const bool hovered = !dragging_ && (hoveredPart_ == shape.part);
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

    // Active Rotate radial quantization rings (205px / 410px matching index.html line 39754!)
    if (dragging_ && isRotatePart(activePart_) && quantizeEnabled_) {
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

    // Active Vertex/Grid Snap target badge
    if (dragging_ && hasSnapTarget_) {
        Vec2f sp{};
        if (cam.projectWorldToScreen(snapTargetWorld_, viewW, viewH, sp)) {
            outList.quads.push_back({
                sp, 6.0f * uiScale, 2.0f * uiScale, 1.8f * uiScale,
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
