#include "editor/gizmo_math.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor::gizmo_math {

namespace {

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

// Exact CURVE_GIZMO 2D triangle strips shared by flat Ortho viewports and Curves 2D editor.
constexpr f64 kCurveS[]  = {0,0, 0,1, 1,1, 0,0, 1,1, 1,0};
constexpr f64 kCurveX[]  = {1,0, 1,1, 2.35,1, 1,0, 2.35,1, 2.35,0};
constexpr f64 kCurveY[]  = {0,1, 0,2.35, 1,2.35, 0,1, 1,2.35, 1,1};
constexpr f64 kCurveSX[] = {2.35,0, 2.35,1, 3.35,1, 2.35,0, 3.35,1, 3.35,0};
constexpr f64 kCurveSY[] = {0,2.35, 0,3.35, 1,3.35, 0,2.35, 1,3.35, 1,2.35};
constexpr f64 kCurveXY[] = {
    1.0, 1.0, 1.0, 2.35, 1.4295454545454547, 2.288636363636363,
    1.0, 1.0, 1.4295454545454547, 2.288636363636363, 1.7977272727272726, 2.1045454545454545,
    1.0, 1.0, 1.7977272727272726, 2.1045454545454545, 2.1045454545454545, 1.7977272727272726,
    1.0, 1.0, 2.1045454545454545, 1.7977272727272726, 2.288636363636363, 1.4295454545454547,
    1.0, 1.0, 2.288636363636363, 1.4295454545454547, 2.35, 1.0
};
constexpr f64 kCurveRZ[] = {
    1.0, 2.35, 1.0, 3.35, 1.4290569415042096, 2.2871708245126285,
    1.0, 3.35, 1.5592390450477518, 3.292880084695782, 1.4290569415042096, 2.2871708245126285,
    1.4290569415042096, 2.2871708245126285, 1.5592390450477518, 3.292880084695782, 1.7963726384610896, 2.10266980709997,
    1.7963726384610896, 2.10266980709997, 1.5592390450477518, 3.292880084695782, 2.1188792585913685, 3.0699266283940316,
    1.7963726384610896, 2.10266980709997, 2.1188792585913685, 3.0699266283940316, 2.676776695296637, 2.676776695296637,
    1.7963726384610896, 2.10266980709997, 2.676776695296637, 2.676776695296637, 2.10266980709997, 1.7963726384610896,
    2.10266980709997, 1.7963726384610896, 2.676776695296637, 2.676776695296637, 3.0699266283940316, 2.1188792585913685,
    2.10266980709997, 1.7963726384610896, 3.0699266283940316, 2.1188792585913685, 2.2871708245126285, 1.4290569415042096,
    2.2871708245126285, 1.4290569415042096, 3.0699266283940316, 2.1188792585913685, 3.292880084695782, 1.5592390450477518,
    2.2871708245126285, 1.4290569415042096, 3.292880084695782, 1.5592390450477518, 3.35, 1.0,
    2.2871708245126285, 1.4290569415042096, 3.35, 1.0, 2.35, 1.0
};

constexpr std::array<CurveGizmoPartSpec, 7> kCurveGizmo2D = {{
    {"S",  kCurveS,  6},
    {"X",  kCurveX,  6},
    {"Y",  kCurveY,  6},
    {"SX", kCurveSX, 6},
    {"SY", kCurveSY, 6},
    {"XY", kCurveXY, 15},
    {"RZ", kCurveRZ, 33},
}};

struct FlatMapping {
    u8        curveIdx;
    GizmoPart part;
    u32       hexRgb;
};

constexpr std::array<FlatMapping, 7> kFlatXZ = {{
    {0, GizmoPart::ScaleUniform, 0xFFFFFFu},
    {1, GizmoPart::MoveX,        0xFF1111u},
    {2, GizmoPart::MoveZ,        0x0011FFu},
    {3, GizmoPart::ScaleX,       0xFFAAAAu},
    {4, GizmoPart::ScaleZ,       0xAAAAFFu},
    {5, GizmoPart::PlaneXZ,      0x881188u},
    {6, GizmoPart::RotateY,      0x11AA11u},
}};

constexpr std::array<FlatMapping, 7> kFlatXY = {{
    {0, GizmoPart::ScaleUniform, 0xFFFFFFu},
    {1, GizmoPart::MoveX,        0xFF1111u},
    {2, GizmoPart::MoveY,        0x00AA00u},
    {3, GizmoPart::ScaleX,       0xFFAAAAu},
    {4, GizmoPart::ScaleY,       0xAAFFAAu},
    {5, GizmoPart::PlaneXY,      0xCCAA00u},
    {6, GizmoPart::RotateZ,      0x1122FFu},
}};

constexpr std::array<FlatMapping, 7> kFlatYZ = {{
    {0, GizmoPart::ScaleUniform, 0xFFFFFFu},
    {2, GizmoPart::MoveY,        0x00AA00u},
    {1, GizmoPart::MoveZ,        0x0011FFu},
    {4, GizmoPart::ScaleY,       0xAAFFAAu},
    {3, GizmoPart::ScaleZ,       0xAAAAFFu},
    {5, GizmoPart::PlaneYZ,      0x00AA88u},
    {6, GizmoPart::RotateX,      0xFF1111u},
}};

Mat4d makeStretchAboutOrigin(Vec3d axis, f64 factor) noexcept {
    const f64 k = factor - 1.0;
    Mat4d m = Mat4d::identity();
    m.m[0]  = 1.0 + k * axis.x * axis.x;
    m.m[1]  = k * axis.y * axis.x;
    m.m[2]  = k * axis.z * axis.x;
    m.m[4]  = k * axis.x * axis.y;
    m.m[5]  = 1.0 + k * axis.y * axis.y;
    m.m[6]  = k * axis.z * axis.y;
    m.m[8]  = k * axis.x * axis.z;
    m.m[9]  = k * axis.y * axis.z;
    m.m[10] = 1.0 + k * axis.z * axis.z;
    return m;
}

} // namespace

std::span<const GizmoMeshSpec> canonical3DGizmoSpecs() noexcept {
    return kFrameGizmo3D;
}

std::span<const CurveGizmoPartSpec> canonicalCurveGizmo2DSpecs() noexcept {
    return kCurveGizmo2D;
}

bool pointInTriangle2D(Vec2f p, Vec2f a, Vec2f b, Vec2f c) noexcept {
    auto sgn = [](Vec2f p1, Vec2f p2, Vec2f p3) noexcept -> f32 {
        return (p1.x - p3.x) * (p2.y - p3.y) - (p2.x - p3.x) * (p1.y - p3.y);
    };
    const f32 d1 = sgn(p, a, b);
    const f32 d2 = sgn(p, b, c);
    const f32 d3 = sgn(p, c, a);
    const bool hasNeg = (d1 < -1e-4f) || (d2 < -1e-4f) || (d3 < -1e-4f);
    const bool hasPos = (d1 >  1e-4f) || (d2 >  1e-4f) || (d3 >  1e-4f);
    return !(hasNeg && hasPos);
}

GizmoPart hitTestShapes2D(std::span<const ProjectedGizmoShape> shapes, f32 mouseX, f32 mouseY) noexcept {
    const Vec2f mp{mouseX, mouseY};
    for (int i = static_cast<int>(shapes.size()) - 1; i >= 0; --i) {
        for (const auto& t : shapes[static_cast<size_t>(i)].tris) {
            if (pointInTriangle2D(mp, t[0], t[1], t[2])) {
                return shapes[static_cast<size_t>(i)].part;
            }
        }
    }
    return GizmoPart::None;
}

std::array<f64, 3> computeReflectionSigns(bool mode3D,
                                          bool isOrtho,
                                          Vec3d camEye,
                                          Vec3d camForward,
                                          Vec3d pivot,
                                          const Mat4d& basis) noexcept {
    std::array<f64, 3> signs{1.0, 1.0, 1.0};
    if (!mode3D) return signs;
    const Vec3d toEye = isOrtho ? (-camForward) : (camEye - pivot);
    for (int i = 0; i < 3; ++i) {
        signs[static_cast<size_t>(i)] = (dot(toEye, basisAxis(basis, i)) >= 0.0) ? 1.0 : -1.0;
    }
    return signs;
}

void buildProjectedGizmoShapes(Vec3d pivot,
                               const Mat4d& basis,
                               const std::array<f64, 3>& signs,
                               bool allowScale,
                               bool allowRotate,
                               bool isOrtho,
                               bool isObjectSpace,
                               GizmoFlatPlane flatPlane,
                               Vec3d camForward,
                               f64 worldPerPixelAtPivot,
                               f32 uiScale,
                               GizmoProjectCallback projector,
                               std::vector<ProjectedGizmoShape>& outShapes) {
    outShapes.clear();
    Vec2f originPx{};
    if (!projector.project(pivot, originPx)) return;
    if (!(worldPerPixelAtPivot > 0.0) || !std::isfinite(worldPerPixelAtPivot)) return;

    const bool mode3D = !isOrtho || isObjectSpace || flatPlane == GizmoFlatPlane::None;
    const f64 armWorld = static_cast<f64>(kGizmoArmDip * uiScale) * worldPerPixelAtPivot;

    if (!mode3D) {
        const f64 flatScale = armWorld / 3.35;
        const auto& mapTable = (flatPlane == GizmoFlatPlane::XZ) ? kFlatXZ
                             : (flatPlane == GizmoFlatPlane::XY) ? kFlatXY
                                                                 : kFlatYZ;
        for (const auto& entry : mapTable) {
            if (!allowScale && isScalePart(entry.part)) continue;
            if (!allowRotate && isRotatePart(entry.part)) continue;
            const auto& spec = kCurveGizmo2D[entry.curveIdx];
            ProjectedGizmoShape shape{};
            shape.part      = entry.part;
            shape.hexRgb    = entry.hexRgb;
            shape.idleAlpha = kIdleAlphaNormal;
            shape.tris.reserve(spec.pointCount / 3u);
            for (u32 i = 0; i + 2u < spec.pointCount; i += 3u) {
                Vec2f pts[3]{};
                bool ok = true;
                for (u32 k = 0; k < 3u; ++k) {
                    const f64 u = spec.xyPairs[(i + k) * 2u + 0u];
                    const f64 v = spec.xyPairs[(i + k) * 2u + 1u];
                    Vec3d local{};
                    if (flatPlane == GizmoFlatPlane::XY)      local = {u, v, 0.0};
                    else if (flatPlane == GizmoFlatPlane::XZ) local = {u, 0.0, -v};
                    else                                      local = {0.0, v, -u};
                    if (!projector.project(pivot + local * flatScale, pts[k])) {
                        ok = false;
                        break;
                    }
                }
                if (!ok) continue;
                const f32 area = (pts[1].x - pts[0].x) * (pts[2].y - pts[0].y) -
                                 (pts[1].y - pts[0].y) * (pts[2].x - pts[0].x);
                if (std::abs(area) < 0.01f) continue;
                shape.tris.push_back(area < 0.0f ? std::array<Vec2f, 3>{pts[0], pts[2], pts[1]}
                                                 : std::array<Vec2f, 3>{pts[0], pts[1], pts[2]});
            }
            if (!shape.tris.empty()) outShapes.push_back(std::move(shape));
        }
        return;
    }

    const f64 unitWorld = armWorld / 10.0;
    const Vec3d ax0 = basisAxis(basis, 0) * (signs[0] * unitWorld);
    const Vec3d ax1 = basisAxis(basis, 1) * (signs[1] * unitWorld);
    const Vec3d ax2 = basisAxis(basis, 2) * (signs[2] * unitWorld);

    const Vec3d viewN = normalize(camForward);
    bool axisVisible[3]{true, true, true};
    if (isOrtho) {
        for (int i = 0; i < 3; ++i) {
            axisVisible[i] = std::abs(dot(basisAxis(basis, i), viewN)) <= 0.985;
        }
    }

    auto partAllowedInOrtho = [&](GizmoPart p) -> bool {
        if (!isOrtho) return true;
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
            const Vec3d wp = pivot
                           + ax0 * static_cast<f64>(spec.pos[i * 3u + 0u])
                           + ax1 * static_cast<f64>(spec.pos[i * 3u + 1u])
                           + ax2 * static_cast<f64>(spec.pos[i * 3u + 2u]);
            if (!projector.project(wp, pts[i])) {
                ok = false;
                break;
            }
        }
        if (!ok) continue;

        ProjectedGizmoShape shape{};
        shape.part      = spec.part;
        shape.hexRgb    = spec.hexRgb;
        shape.idleAlpha = spec.idleAlpha;
        shape.tris.reserve(spec.idxCount / 3u);
        for (u32 i = 0; i + 2u < spec.idxCount; i += 3u) {
            const Vec2f a = pts[spec.idx[i + 0u]];
            const Vec2f b = pts[spec.idx[i + 1u]];
            const Vec2f c = pts[spec.idx[i + 2u]];
            const f32 area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (std::abs(area) < 0.01f) continue;
            shape.tris.push_back(area < 0.0f ? std::array<Vec2f, 3>{a, c, b}
                                             : std::array<Vec2f, 3>{a, b, c});
        }
        if (!shape.tris.empty()) outShapes.push_back(std::move(shape));
    }

    // Screen-plane square (P) and screen-plane rotation sector (SR) when basis differs from view normal.
    bool differs = true;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(dot(basisAxis(basis, i), viewN)) > 1.0 - 1e-10) {
            differs = false;
            break;
        }
    }
    if (differs && (!isOrtho || isObjectSpace)) {
        const f32 offY   = 90.0f * uiScale;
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

f64 computeSnapGuideStep(f64 worldPerPixel) noexcept {
    const f64 pixel = std::max(worldPerPixel, 1e-12);
    const f64 major = std::pow(10.0, std::ceil(std::log10(120.0 * pixel)));
    const f64 minor = major * 0.1;
    return (minor / pixel >= 10.0) ? minor : major;
}

f64 computeOrthoGridMinorStep(f64 worldPerCssPixel) noexcept {
    const f64 pixel = std::max(worldPerCssPixel, 1e-12);
    const f64 major = std::pow(10.0, std::ceil(std::log10(120.0 * pixel)));
    return major * 0.1;
}

f64 computePerspQuantStep(f64 distToPivot, f64 fovYRad, f64 viewHeightCss) noexcept {
    const f64 dist = std::max(distToPivot, 1e-12);
    const f64 hCss = std::max(viewHeightCss, 1.0);
    const f64 pixelCss = std::max((2.0 * dist * std::tan(fovYRad * 0.5)) / hCss, 1e-30);
    const f64 major = std::pow(10.0, std::ceil(std::log10(120.0 * pixelCss)));
    return major * 0.1;
}

f64 computeRadialRotateStepDeg(f32 distFromPivotPx, f32 uiScale) noexcept {
    const f32 dDip = distFromPivotPx / std::max(uiScale, 0.5f);
    if (dDip < kRotateRing1Dip) return 10.0;
    if (dDip < kRotateRing2Dip) return 5.0;
    return 1.0;
}

bool intersectRayPlane(Vec3d rayOrigin,
                       Vec3d rayDir,
                       Vec3d planePt,
                       Vec3d planeNormal,
                       Vec3d& outHit,
                       bool requireFront) noexcept {
    const f64 denom = dot(rayDir, planeNormal);
    if (std::abs(denom) < 1e-16) return false;
    const f64 t = dot(planePt - rayOrigin, planeNormal) / denom;
    if (!std::isfinite(t)) return false;
    if (requireFront) {
        if (!(t > 1e-4)) return false;
    } else {
        if (t < -1e12) return false;
    }
    outHit = rayOrigin + rayDir * t;
    return true;
}

bool computeAxisDragPlaneNormal(Vec3d axis, Vec3d viewAxis, Vec3d& outNormal) noexcept {
    const Vec3d proj = viewAxis - axis * dot(viewAxis, axis);
    const f64 len = length(proj);
    if (len > 1e-9 && std::isfinite(len)) {
        outNormal = proj * (1.0 / len);
        return true;
    }
    // Degenerate view looking straight along axis: build deterministic orthogonal fallback.
    const Vec3d ref = (std::abs(axis.x) < 0.9) ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
    const Vec3d cr = cross(axis, ref);
    const f64 crLen = length(cr);
    if (crLen <= 1e-12) return false;
    outNormal = cr * (1.0 / crLen);
    return true;
}

Vec3d orthographicGridCandidate(Vec3d pivot,
                                std::span<const Vec3d> axes,
                                Vec3d target,
                                f64 step,
                                Vec3d camRight,
                                Vec3d camUp,
                                GizmoProjectCallback projector) {
    if (!(step > 0.0) || !std::isfinite(step)) return target;
    const Vec3d u = normalize(camRight);
    const Vec3d v = normalize(camUp);
    Vec3d cands[2]{};
    int count = 0;
    if (axes.size() == 1u) {
        const Vec3d a = axes[0];
        const Vec3d coords[2] = {u, v};
        for (const Vec3d& bAx : coords) {
            const f64 div = dot(a, bAx);
            if (std::abs(div) < 1e-10) continue;
            const f64 t = (std::round(dot(target, bAx) / step) * step - dot(pivot, bAx)) / div;
            cands[count++] = pivot + a * t;
        }
    } else if (axes.size() >= 2u) {
        const Vec3d a = axes[0];
        const Vec3d b = axes[1];
        const f64 A = dot(a, u), B = dot(b, u);
        const f64 C = dot(a, v), D = dot(b, v);
        const f64 det = A * D - B * C;
        if (std::abs(det) > 1e-10) {
            const f64 x = std::round(dot(target, u) / step) * step - dot(pivot, u);
            const f64 y = std::round(dot(target, v) / step) * step - dot(pivot, v);
            const f64 ta = (x * D - y * B) / det;
            const f64 tb = (y * A - x * C) / det;
            cands[count++] = pivot + a * ta + b * tb;
        }
    }
    Vec2f tPx{};
    if (count == 0 || !projector.project(target, tPx)) return target;
    Vec3d chosen = cands[0];
    f32 bestD = 1e30f;
    for (int i = 0; i < count; ++i) {
        Vec2f cPx{};
        if (projector.project(cands[i], cPx)) {
            const f32 d = std::hypot(cPx.x - tPx.x, cPx.y - tPx.y);
            if (d < bestD) { bestD = d; chosen = cands[i]; }
        }
    }
    return chosen;
}

MoveSnapResult resolveMoveSnap(Vec3d pivot,
                               std::span<const Vec3d> axes,
                               Vec3d target,
                               bool isOrtho,
                               bool screenPlane,
                               f64 gridStep,
                               f32 snapTolPx,
                               Vec3d camRight,
                               Vec3d camUp,
                               std::optional<Vec3d> vertexSnapWorld,
                               GizmoProjectCallback projector) {
    auto withinTol = [&](Vec3d a, Vec3d b, bool inclusive) -> bool {
        Vec2f pa{}, pb{};
        if (!projector.project(a, pa) || !projector.project(b, pb)) return true;
        const f32 d = std::hypot(pb.x - pa.x, pb.y - pa.y);
        return inclusive ? (d <= snapTolPx) : (d < snapTolPx);
    };
    auto constrain = [&](Vec3d delta) -> Vec3d {
        Vec3d out{0.0, 0.0, 0.0};
        for (const Vec3d& ax : axes) out = out + ax * dot(delta, ax);
        return out;
    };

    if (vertexSnapWorld.has_value()) {
        const Vec3d cand = (screenPlane && !isOrtho)
                               ? *vertexSnapWorld
                               : (pivot + constrain(*vertexSnapWorld - pivot));
        if (withinTol(target, cand, true)) {
            return {cand, true};
        }
    }

    if ((isOrtho || (!screenPlane && !axes.empty())) && gridStep > 0.0 && std::isfinite(gridStep)) {
        Vec3d cand{};
        if (isOrtho) {
            cand = orthographicGridCandidate(pivot, axes, target, gridStep, camRight, camUp, projector);
        } else {
            Vec3d delta{0.0, 0.0, 0.0};
            for (const Vec3d& ax : axes) {
                delta = delta + ax * (std::round(dot(target, ax) / gridStep) * gridStep - dot(pivot, ax));
            }
            cand = pivot + delta;
        }
        if (withinTol(target, cand, false)) {
            return {cand, true};
        }
    }
    return {target, false};
}

void initRotateTracking(Vec3d pivot,
                        Vec3d axisDir,
                        bool isOrtho,
                        Vec3d camEye,
                        Vec3d camForward,
                        f64 worldPerPixelAtPivot,
                        f32 mouseX,
                        f32 mouseY,
                        GizmoProjectCallback projector,
                        RotateTrackState& outState) noexcept {
    outState = {};
    outState.startMousePx = {mouseX, mouseY};
    const Vec3d axis = normalize(axisDir);
    const Vec3d ref = (std::abs(axis.x) < 0.9) ? Vec3d{1.0, 0.0, 0.0} : Vec3d{0.0, 1.0, 0.0};
    const Vec3d u = normalize(cross(ref, axis));
    const Vec3d v = normalize(cross(axis, u));

    Vec2f atPx{};
    const bool pivVisible = projector.project(pivot, atPx);
    const f64 eps = std::max(worldPerPixelAtPivot, 1e-9);
    Vec2f suPx{}, svPx{};
    const bool suOk = pivVisible && projector.project(pivot + u * eps, suPx);
    const bool svOk = pivVisible && projector.project(pivot + v * eps, svPx);

    const Vec3d toCam = isOrtho ? normalize(-camForward) : normalize(camEye - pivot);
    const f64 facing = std::abs(dot(axis, toCam));
    outState.atPx = atPx;

    if (suOk && svOk) {
        const Vec2d du{static_cast<f64>(suPx.x - atPx.x) / eps, static_cast<f64>(suPx.y - atPx.y) / eps};
        const Vec2d dv{static_cast<f64>(svPx.x - atPx.x) / eps, static_cast<f64>(svPx.y - atPx.y) / eps};
        const f64 det = du.x * dv.y - du.y * dv.x;
        if (facing > 0.12 && std::abs(det) > 1e-6 && std::isfinite(det)) {
            outState.useEllipse = true;
            outState.du  = du;
            outState.dv  = dv;
            outState.det = det;
            const f64 mx = static_cast<f64>(mouseX - atPx.x);
            const f64 my = static_cast<f64>(mouseY - atPx.y);
            const f64 cu = (dv.y * mx - dv.x * my) / det;
            const f64 cv = (-du.y * mx + du.x * my) / det;
            outState.startAngle   = (std::hypot(mx, my) >= 4.0) ? std::atan2(cv, cu) : 0.0;
            outState.hasLastAngle = true;
            outState.lastRawAngle = 0.0;
            return;
        }
    }

    outState.useEllipse = false;
    Vec2f saPx{};
    f64 ax = 0.0, ay = 1.0;
    if (pivVisible && projector.project(pivot + axis * eps, saPx)) {
        ax = static_cast<f64>(saPx.x - atPx.x);
        ay = static_cast<f64>(saPx.y - atPx.y);
        const f64 al = std::hypot(ax, ay);
        if (al > 1e-6) { ax /= al; ay /= al; }
        else { ax = 0.0; ay = 1.0; }
    }
    f64 tx = -ay, ty = ax;
    const Vec3d frontDir = cross(axis, toCam);
    if (length(frontDir) > 1e-6 && pivVisible) {
        Vec2f sfPx{};
        if (projector.project(pivot + normalize(frontDir) * eps, sfPx)) {
            if (static_cast<f64>(sfPx.x - atPx.x) * tx + static_cast<f64>(sfPx.y - atPx.y) * ty < 0.0) {
                tx = -tx;
                ty = -ty;
            }
        }
    }
    outState.tangent = {tx, ty};
}

f64 evalRotateAngleRad(RotateTrackState& state,
                       f32 mouseX,
                       f32 mouseY,
                       f32 uiScale,
                       bool quantize,
                       Vec2f pivotScreenPx) noexcept {
    f64 angle = 0.0;
    if (state.useEllipse) {
        const f64 mx = static_cast<f64>(mouseX - state.atPx.x);
        const f64 my = static_cast<f64>(mouseY - state.atPx.y);
        f64 raw = state.lastRawAngle;
        if (std::hypot(mx, my) >= 4.0) {
            const f64 cu = (state.dv.y * mx - state.dv.x * my) / state.det;
            const f64 cv = (-state.du.y * mx + state.du.x * my) / state.det;
            raw = std::atan2(cv, cu) - state.startAngle;
            while (raw > kPiD)   raw -= 2.0 * kPiD;
            while (raw <= -kPiD) raw += 2.0 * kPiD;
            if (state.hasLastAngle) {
                const f64 d = raw - state.lastRawAngle;
                if (d > kPiD)  --state.turns;
                if (d < -kPiD) ++state.turns;
            }
            state.lastRawAngle = raw;
            state.hasLastAngle = true;
        }
        angle = raw + static_cast<f64>(state.turns) * (2.0 * kPiD);
    } else {
        const f64 pxStep = 75.0 * static_cast<f64>(std::max(uiScale, 0.5f));
        angle = (static_cast<f64>(mouseX - state.startMousePx.x) * state.tangent.x +
                 static_cast<f64>(mouseY - state.startMousePx.y) * state.tangent.y) / pxStep;
    }
    if (quantize) {
        const f32 rPx = std::hypot(mouseX - pivotScreenPx.x, mouseY - pivotScreenPx.y);
        const f64 step = computeRadialRotateStepDeg(rPx, uiScale) * (kPiD / 180.0);
        angle = std::round(angle / step) * step;
    }
    return angle;
}

int pickSkewOtherAxisIndex(Vec3d pivot,
                           const Mat4d& basis,
                           int axisIdx,
                           f64 worldPerPixelAtPivot,
                           f32 uiScale,
                           GizmoProjectCallback projector) noexcept {
    Vec2f atPx{};
    const bool atOk = projector.project(pivot, atPx);
    const f64 probe = 80.0 * worldPerPixelAtPivot * static_cast<f64>(std::max(uiScale, 0.5f));
    int bestIdx = (axisIdx + 1) % 3;
    f64 bestLen = -1.0;
    for (int i = 0; i < 3; ++i) {
        if (i == axisIdx) continue;
        Vec2f pPx{};
        f64 len = 0.0;
        if (atOk && projector.project(pivot + basisAxis(basis, i) * probe, pPx)) {
            len = std::hypot(static_cast<f64>(pPx.x - atPx.x), static_cast<f64>(pPx.y - atPx.y));
        }
        if (len > bestLen) {
            bestLen = len;
            bestIdx = i;
        }
    }
    return bestIdx;
}

Mat4d makeShearMatrix(Vec3d axis, Vec3d other, f64 amount) noexcept {
    // M = I + amount * (axis * other^T), column-major: col c gets axis * (amount * other[c]).
    Mat4d m = Mat4d::identity();
    m.m[0]  += axis.x * (amount * other.x);
    m.m[1]  += axis.y * (amount * other.x);
    m.m[2]  += axis.z * (amount * other.x);
    m.m[4]  += axis.x * (amount * other.y);
    m.m[5]  += axis.y * (amount * other.y);
    m.m[6]  += axis.z * (amount * other.y);
    m.m[8]  += axis.x * (amount * other.z);
    m.m[9]  += axis.y * (amount * other.z);
    m.m[10] += axis.z * (amount * other.z);
    return m;
}

SkewResult evalSkewDelta(Vec3d pivot,
                         Vec3d axis,
                         Vec3d other,
                         Vec3d startHit,
                         Vec3d curHit,
                         f64 extent,
                         bool quantize) noexcept {
    f64 amount = dot(curHit - startHit, axis) / std::max(extent, 1e-9);
    if (!std::isfinite(amount)) return {};
    if (quantize) amount = std::round(amount * 10.0) / 10.0;
    const Mat4d shear = makeShearMatrix(axis, other, amount);
    const Mat4d delta = Mat4d::mulAffine(Mat4d::translation(pivot),
                                         Mat4d::mulAffine(shear, Mat4d::translation(-pivot)));
    return {delta, amount, std::abs(amount) > 1e-9};
}

ScaleResult evalAxisScaleDelta(Vec3d pivot,
                               Vec3d axis,
                               Vec3d startHit,
                               Vec3d curHit,
                               f64 extent,
                               f64 rate,
                               f64 minSize,
                               bool quantize,
                               bool snap,
                               f64 qStep,
                               ScaleTrackState& state) noexcept {
    if (!(extent > 0.0) || !std::isfinite(extent)) return {};
    const f64 safeExtent = std::max(extent, 1e-30);
    const f64 safeMin    = std::min(safeExtent, std::max(minSize, 1e-30));
    const f64 safeRate   = (rate > 0.0 && std::isfinite(rate)) ? rate : 2.0;
    const f64 travel     = dot(curHit - startHit, axis);
    if (!state.initialized) {
        state.scaleRaw    = safeExtent;
        state.scaleLast   = 0.0;
        state.initialized = true;
    }
    state.scaleRaw  = std::max(safeMin, state.scaleRaw + safeRate * (travel - state.scaleLast));
    state.scaleLast = travel;

    f64 size = state.scaleRaw;
    if ((quantize || snap) && qStep > 0.0 && std::isfinite(qStep)) {
        if (quantize) size = safeExtent + std::round((size - safeExtent) / qStep) * qStep;
        if (snap)     size = std::round(size / qStep) * qStep;
    }
    const f64 factor = std::max(safeMin, size) / safeExtent;
    const Mat4d sMat = makeStretchAboutOrigin(axis, factor);
    const Mat4d delta = Mat4d::mulAffine(Mat4d::translation(pivot),
                                         Mat4d::mulAffine(sMat, Mat4d::translation(-pivot)));
    return {delta, factor, std::abs(factor - 1.0) > 1e-9};
}

ScaleResult evalUniformScaleDelta(Vec3d pivot,
                                  f32 startMouseX,
                                  f32 startMouseY,
                                  f32 mouseX,
                                  f32 mouseY,
                                  f64 worldPerPixelAtPivot,
                                  f64 extent,
                                  f64 minSize,
                                  bool quantize,
                                  bool snap,
                                  f64 qStep,
                                  ScaleTrackState& state) noexcept {
    constexpr f64 kInvSqrt2 = 0.70710678118654752440;
    const f64 safeExtent = std::max(extent, 1e-30);
    const f64 safeMin    = std::min(safeExtent, std::max(minSize, 1e-30));
    const f64 travel     = (static_cast<f64>(mouseX - startMouseX) - static_cast<f64>(mouseY - startMouseY)) *
                           worldPerPixelAtPivot * kInvSqrt2;
    if (!state.initialized) {
        state.scaleRaw    = safeExtent;
        state.scaleLast   = 0.0;
        state.initialized = true;
    }
    state.scaleRaw  = std::max(safeMin, state.scaleRaw + 2.0 * (travel - state.scaleLast));
    state.scaleLast = travel;

    f64 size = state.scaleRaw;
    if ((quantize || snap) && qStep > 0.0 && std::isfinite(qStep)) {
        if (quantize) size = safeExtent + std::round((size - safeExtent) / qStep) * qStep;
        if (snap)     size = std::round(size / qStep) * qStep;
    }
    const f64 factor = std::max(safeMin, size) / safeExtent;
    const Mat4d delta = Mat4d::mulAffine(Mat4d::translation(pivot),
                                         Mat4d::mulAffine(Mat4d::scale({factor, factor, factor}),
                                                          Mat4d::translation(-pivot)));
    return {delta, factor, std::abs(factor - 1.0) > 1e-9};
}

ArrowNudgeResult computeArrowKeyDelta(const ArrowNudgeInput& in) noexcept {
    ArrowNudgeResult out{};
    if (!std::isfinite(in.step) || in.step <= 0.0 || !std::isfinite(in.sign) || in.sign == 0.0) {
        return out;
    }
    if (in.op == GizmoOp::Move) {
        out.worldDelta = Mat4d::translation(in.axis * (in.sign * in.step));
        out.valid = true;
        return out;
    }
    if (in.op == GizmoOp::Rotate) {
        const f64 rad = in.sign * in.step * (kPiD / 180.0);
        out.worldDelta = Mat4d::mulAffine(Mat4d::translation(in.pivot),
                                          Mat4d::mulAffine(Mat4d::rotationAxisAngle(normalize(in.axis), rad),
                                                           Mat4d::translation(-in.pivot)));
        out.valid = std::abs(rad) > 1e-12;
        return out;
    }
    const f64 baseExtent = std::max(in.maxExtent, 1e-9);
    const f64 factor = std::max(in.minScale, 1.0 + (in.sign * in.step) / baseExtent);
    out.scaleFactor = factor;
    out.worldDelta = Mat4d::mulAffine(Mat4d::translation(in.pivot),
                                      Mat4d::mulAffine(Mat4d::scale({factor, factor, factor}),
                                                       Mat4d::translation(-in.pivot)));
    out.valid = std::abs(factor - 1.0) > 1e-9;
    return out;
}

void clipProjectedBoundsFlash(const std::array<BoundsClipCorner, 8>& corners,
                              f64 nearP,
                              f64 farP,
                              f64 rectX0,
                              f64 rectY0,
                              f64 rectW,
                              f64 rectH,
                              f32 insetPx,
                              bool allowSurroundingFallback,
                              std::vector<BoundsFlashSegment>& outSegments) {
    outSegments.clear();
    auto evalPlanes = [&](const BoundsClipCorner& p, f64 outP[6]) noexcept {
        outP[0] = p.w + p.x;
        outP[1] = p.w - p.x;
        outP[2] = p.w + p.y;
        outP[3] = p.w - p.y;
        outP[4] = p.z - nearP;
        outP[5] = farP - p.z;
    };
    auto isFiniteCorner = [](const BoundsClipCorner& p) noexcept {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(p.w);
    };

    constexpr u32 kEdges[12][2] = {
        {0,1},{0,2},{0,4},{1,3},{1,5},{2,3},
        {2,6},{3,7},{4,5},{4,6},{5,7},{6,7}
    };
    for (const auto& e : kEdges) {
        const BoundsClipCorner& p = corners[e[0]];
        const BoundsClipCorner& q = corners[e[1]];
        if (!isFiniteCorner(p) || !isFiniteCorner(q)) continue;
        f64 A[6]{}, B[6]{};
        evalPlanes(p, A);
        evalPlanes(q, B);
        f64 tLo = 0.0, tHi = 1.0;
        for (int k = 0; k < 6; ++k) {
            if (A[k] < 0.0 && B[k] < 0.0) { tHi = -1.0; break; }
            if (A[k] < 0.0) tLo = std::max(tLo, A[k] / (A[k] - B[k]));
            else if (B[k] < 0.0) tHi = std::min(tHi, A[k] / (A[k] - B[k]));
        }
        if (tLo > tHi) continue;
        auto toPx = [&](f64 t) noexcept -> Vec2d {
            const f64 x = p.x + (q.x - p.x) * t;
            const f64 y = p.y + (q.y - p.y) * t;
            const f64 w = p.w + (q.w - p.w) * t;
            const f64 invW = (std::abs(w) > 1e-12) ? (1.0 / w) : 0.0;
            return {
                rectX0 + (x * invW * 0.5 + 0.5) * rectW,
                rectY0 + (0.5 - y * invW * 0.5) * rectH
            };
        };
        const Vec2d p0 = toPx(tLo);
        const Vec2d p1 = toPx(tHi);
        if (std::isfinite(p0.x) && std::isfinite(p0.y) && std::isfinite(p1.x) && std::isfinite(p1.y)) {
            outSegments.push_back({p0, p1});
        }
    }

    if (!outSegments.empty() || !allowSurroundingFallback) return;

    f64 cp[8][6]{};
    for (u32 i = 0u; i < 8u; ++i) {
        if (!isFiniteCorner(corners[i])) return;
        evalPlanes(corners[i], cp[i]);
    }
    for (int k = 0; k < 6; ++k) {
        bool allOut = true;
        for (u32 i = 0u; i < 8u; ++i) {
            if (cp[i][k] >= 0.0) { allOut = false; break; }
        }
        if (allOut) return;
    }

    bool intersects = false;
    constexpr u32 kFaces[6][4] = {
        {0,1,3,2},{4,5,7,6},{0,1,5,4},{2,3,7,6},{0,2,6,4},{1,3,7,5}
    };
    for (const auto& face : kFaces) {
        BoundsClipCorner poly[16]{};
        BoundsClipCorner next[16]{};
        int count = 4;
        for (int i = 0; i < 4; ++i) poly[i] = corners[face[i]];
        for (int k = 0; k < 6 && count > 0; ++k) {
            int nextCount = 0;
            for (int i = 0; i < count; ++i) {
                const BoundsClipCorner& a = poly[i];
                const BoundsClipCorner& b = poly[(i + 1) % count];
                f64 pa[6]{}, pb[6]{};
                evalPlanes(a, pa);
                evalPlanes(b, pb);
                const f64 da = pa[k];
                const f64 db = pb[k];
                if (da >= 0.0 && nextCount < 16) next[nextCount++] = a;
                if ((da >= 0.0) != (db >= 0.0) && nextCount < 16) {
                    const f64 t = da / (da - db);
                    next[nextCount++] = {
                        a.x + (b.x - a.x) * t,
                        a.y + (b.y - a.y) * t,
                        a.z + (b.z - a.z) * t,
                        a.w + (b.w - a.w) * t
                    };
                }
            }
            count = nextCount;
            for (int i = 0; i < count; ++i) poly[i] = next[i];
        }
        if (count >= 3) { intersects = true; break; }
    }

    if (!intersects) {
        const BoundsClipCorner& v0 = corners[0];
        const Vec3d e0{corners[1].x - v0.x, corners[1].y - v0.y, corners[1].z - v0.z};
        const Vec3d e1{corners[2].x - v0.x, corners[2].y - v0.y, corners[2].z - v0.z};
        const Vec3d e2{corners[4].x - v0.x, corners[4].y - v0.y, corners[4].z - v0.z};
        const Vec3d d{-v0.x, -v0.y, 0.5 * (nearP + farP) - v0.z};
        auto det3 = [](Vec3d a, Vec3d b, Vec3d c) noexcept {
            return a.x * (b.y * c.z - b.z * c.y)
                 - b.x * (a.y * c.z - a.z * c.y)
                 + c.x * (a.y * b.z - a.z * b.y);
        };
        const f64 det = det3(e0, e1, e2);
        if (std::abs(det) > 1e-30) {
            const f64 uC = det3(d, e1, e2) / det;
            const f64 vC = det3(e0, d, e2) / det;
            const f64 wC = det3(e0, e1, d) / det;
            if (uC >= 0.0 && uC <= 1.0 && vC >= 0.0 && vC <= 1.0 && wC >= 0.0 && wC <= 1.0) {
                intersects = true;
            }
        }
    }

    if (intersects) {
        const f64 insetD = static_cast<f64>(insetPx);
        const f64 x0 = rectX0 + insetD;
        const f64 y0 = rectY0 + insetD;
        const f64 x1 = std::max(x0, rectX0 + rectW - insetD);
        const f64 y1 = std::max(y0, rectY0 + rectH - insetD);
        outSegments.push_back({{x0, y0}, {x1, y0}});
        outSegments.push_back({{x1, y0}, {x1, y1}});
        outSegments.push_back({{x1, y1}, {x0, y1}});
        outSegments.push_back({{x0, y1}, {x0, y0}});
    }
}

bool clipSegmentTo6Planes(const std::array<f64, 4>& a,
                          const std::array<f64, 4>& b,
                          const std::array<std::array<f64, 4>, 6>& planes) noexcept {
    f64 lo = 0.0;
    f64 hi = 1.0;
    for (const auto& p : planes) {
        const f64 da = p[0] * a[0] + p[1] * a[1] + p[2] * a[2] + p[3] * a[3];
        const f64 db = p[0] * b[0] + p[1] * b[1] + p[2] * b[2] + p[3] * b[3];
        if (da < 0.0 && db < 0.0) return false;
        if (da < 0.0) lo = std::max(lo, da / (da - db));
        else if (db < 0.0) hi = std::min(hi, da / (da - db));
        if (lo > hi) return false;
    }
    return true;
}

NativeHelperWireframe buildNativeHelperWireframe(NativeHelperKind kind,
                                                 const Mat4d& worldFrame,
                                                 f64 worldPerCssPixel,
                                                 f64 resX,
                                                 f64 resY) noexcept {
    NativeHelperWireframe out{};
    const Vec3d p = worldFrame.transformPoint({0.0, 0.0, 0.0});
    if (kind == NativeHelperKind::Target) {
        out.points[0]  = p;
        out.pointCount = 1u;
        out.radiusPx   = 7.0f;
        return out;
    }
    if (kind == NativeHelperKind::Camera) {
        const f64 size = worldPerCssPixel * 44.0;
        const f64 h = size * std::tan(kPiD / 8.0);
        const f64 w = (resY > 0.0) ? (h * (resX / resY)) : (h * (16.0 / 9.0));
        out.points[0] = p;
        out.points[1] = worldFrame.transformPoint({size, -h, -w});
        out.points[2] = worldFrame.transformPoint({size, -h,  w});
        out.points[3] = worldFrame.transformPoint({size,  h,  w});
        out.points[4] = worldFrame.transformPoint({size,  h, -w});
        out.pointCount = 5u;
        out.edges = {{{0,1},{0,2},{0,3},{0,4},{1,2},{2,3},{3,4},{4,1}}};
        out.edgeCount = 8u;
        return out;
    }
    if (kind == NativeHelperKind::Light) {
        const Vec3d z = normalize(worldFrame.transformVector({1.0, 0.0, 0.0}));
        const Vec3d x = normalize(worldFrame.transformVector({0.0, 0.0, 1.0}));
        const f64 len = worldPerCssPixel * 62.0;
        const Vec3d tip = p + z * len;
        out.points[0] = p;
        out.points[1] = tip;
        out.points[2] = tip - z * (len * 0.2) + x * (len * 0.08);
        out.points[3] = tip - z * (len * 0.2) - x * (len * 0.08);
        out.pointCount = 4u;
        out.edges[0] = {0, 1};
        out.edges[1] = {1, 2};
        out.edges[2] = {1, 3};
        out.edgeCount = 3u;
        return out;
    }
    return out;
}

} // namespace frame::editor::gizmo_math
