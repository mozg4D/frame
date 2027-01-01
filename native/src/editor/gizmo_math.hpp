#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace frame::editor {

enum class CoordSpace : u8 {
    World  = 0,
    Object = 1,
};

enum class GizmoPart : u8 {
    None = 0,
    MoveX,
    MoveY,
    MoveZ,
    PlaneXY,
    PlaneXZ,
    PlaneYZ,
    MoveScreen,
    RotateX,
    RotateY,
    RotateZ,
    RotateScreen,
    ScaleX,
    ScaleY,
    ScaleZ,
    ScaleUniform,
};

enum class GizmoOp : u8 {
    Move   = 0,
    Rotate = 1,
    Scale  = 2,
};

enum class GizmoFlatPlane : u8 {
    None = 0,
    XZ   = 1, // Top (-Y): +X right, +Z up -> [u, 0, -v]
    XY   = 2, // Right (-Z): +X right, +Y up -> [u, v, 0]
    YZ   = 3, // Front (+X): +Z right, +Y up -> [0, v, -u]
};

struct GizmoLabel {
    Vec2f       posPx{};
    std::string text;
    u32         colorRgba8 = 0xFFDDDDDDu;
    f32         fontSizePx = 11.0f;
};

struct GizmoLine {
    Vec2f p0{};
    Vec2f p1{};
    f32   thicknessPx = 2.0f;
    u32   colorRgba8  = 0xFFFFFFFFu;
};

struct GizmoQuad {
    Vec2f centerPx{};
    f32   halfSizePx  = 5.0f;
    f32   radiusPx    = 1.5f;
    f32   borderPx    = 1.0f;
    u32   fillRgba8   = 0xFFFFFFFFu;
    u32   borderRgba8 = 0;
};

struct GizmoTri {
    Vec2f a{};
    Vec2f b{};
    Vec2f c{};
    u32   colorRgba8 = 0xFFFFFFFFu;
};

// Pure screen-space 2D vector draw list produced by TransformGizmo (consumed by DX12 UiRenderer or SVG).
struct GizmoDrawList {
    std::vector<GizmoLine>  lines;
    std::vector<GizmoTri>   tris;
    std::vector<GizmoQuad>  quads;
    std::vector<GizmoLabel> labels;

    void clear() {
        lines.clear();
        tris.clear();
        quads.clear();
        labels.clear();
    }
    bool empty() const { return lines.empty() && tris.empty() && quads.empty() && labels.empty(); }
};

namespace gizmo_math {

inline constexpr f32 kGizmoArmDip      = 75.0f;
inline constexpr f64 kGizmoFlatExtent  = 3.35;
inline constexpr f64 kGizmo3DExtent    = 10.0;
inline constexpr f32 kIdleAlphaNormal  = 0.40f;
inline constexpr f32 kIdleAlphaPlane   = 0.50f;
inline constexpr f32 kIdleAlphaRot     = 0.45f;
inline constexpr f32 kRotateRing1Dip   = 205.0f;
inline constexpr f32 kRotateRing2Dip   = 410.0f;
inline constexpr f32 kSnapToleranceDip = 10.0f;

struct GizmoMeshSpec {
    GizmoPart  part;
    u32        hexRgb;
    f32        idleAlpha;
    const f32* pos;
    u32        posCount;
    const u8*  idx;
    u32        idxCount;
};

struct CurveGizmoPartSpec {
    const char* name;      // "S", "X", "Y", "SX", "SY", "XY", "RZ"
    const f64*  xyPairs;   // 2 * pointCount doubles (triangles: pointCount % 3 == 0)
    u32         pointCount;
};

struct FlatGizmoSpec {
    const CurveGizmoPartSpec& curve;
    const GizmoMeshSpec&       mesh;

    Vec3d point(GizmoFlatPlane plane, u32 i) const noexcept {
        const f64 u = curve.xyPairs[i * 2u], v = curve.xyPairs[i * 2u + 1u];
        if (plane == GizmoFlatPlane::XY) return {u, v, 0.0};
        if (plane == GizmoFlatPlane::XZ) return {u, 0.0, -v};
        return {0.0, v, -u};
    }
};

struct ProjectedGizmoShape {
    GizmoPart                         part;
    u32                               hexRgb;
    f32                               idleAlpha;
    std::vector<std::array<Vec2f, 3>> tris;
};

inline constexpr bool isScalePart(GizmoPart p) noexcept {
    return p == GizmoPart::ScaleX || p == GizmoPart::ScaleY ||
           p == GizmoPart::ScaleZ || p == GizmoPart::ScaleUniform;
}

inline constexpr bool isAxisScalePart(GizmoPart p) noexcept {
    return p == GizmoPart::ScaleX || p == GizmoPart::ScaleY || p == GizmoPart::ScaleZ;
}

inline constexpr bool isRotatePart(GizmoPart p) noexcept {
    return p == GizmoPart::RotateX || p == GizmoPart::RotateY ||
           p == GizmoPart::RotateZ || p == GizmoPart::RotateScreen;
}

inline constexpr bool isMovePart(GizmoPart p) noexcept {
    return p == GizmoPart::MoveX || p == GizmoPart::MoveY || p == GizmoPart::MoveZ ||
           p == GizmoPart::PlaneXY || p == GizmoPart::PlaneXZ || p == GizmoPart::PlaneYZ ||
           p == GizmoPart::MoveScreen;
}

inline constexpr int axisIndexForPart(GizmoPart p) noexcept {
    switch (p) {
    case GizmoPart::MoveX: case GizmoPart::ScaleX: case GizmoPart::RotateX: return 0;
    case GizmoPart::MoveY: case GizmoPart::ScaleY: case GizmoPart::RotateY: return 1;
    case GizmoPart::MoveZ: case GizmoPart::ScaleZ: case GizmoPart::RotateZ: return 2;
    default: return 0;
    }
}

inline Vec3d basisAxis(const Mat4d& b, int idx) noexcept {
    return {b.m[idx * 4 + 0], b.m[idx * 4 + 1], b.m[idx * 4 + 2]};
}

inline u32 packHexRgb(u32 hex, f32 alpha) noexcept {
    const long a = static_cast<long>(alpha * 255.0f + 0.5f);
    const u8 ab = static_cast<u8>(a < 0 ? 0 : (a > 255 ? 255 : a));
    return packRgba8(static_cast<u8>((hex >> 16) & 0xFFu),
                     static_cast<u8>((hex >> 8) & 0xFFu),
                     static_cast<u8>(hex & 0xFFu),
                     ab);
}

std::span<const GizmoMeshSpec> canonical3DGizmoSpecs() noexcept;
std::span<const CurveGizmoPartSpec> canonicalCurveGizmo2DSpecs() noexcept;
std::span<const FlatGizmoSpec> canonicalFlatGizmoSpecs(GizmoFlatPlane plane) noexcept;

bool pointInTriangle2D(Vec2f p, Vec2f a, Vec2f b, Vec2f c) noexcept;
GizmoPart hitTestShapes2D(std::span<const ProjectedGizmoShape> shapes, f32 mouseX, f32 mouseY) noexcept;

// A flat gizmo never reflects. A 3D gizmo faces the supplied camera direction.
std::array<f64, 3> computeReflectionSigns(bool mode3D, Vec3d toEye, const Mat4d& basis) noexcept;

// Unit-homogeneous projection callback adapter for building 3D OR flat 2D ortho gizmo shapes (D1).
struct GizmoProjectCallback {
    using Fn = bool (*)(const void* user, Vec3d worldPt, Vec2f& outPx);
    Fn          fn   = nullptr;
    const void* user = nullptr;
    bool project(Vec3d p, Vec2f& outPx) const noexcept { return fn && fn(user, p, outPx); }
};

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
                               std::vector<ProjectedGizmoShape>& outShapes);

// Quantization & Snap step math (unit-homogeneous: pixel is world-units per pixel).
f64 computeSnapGuideStep(f64 worldPerPixel) noexcept;
f64 computeOrthoGridMinorStep(f64 worldPerCssPixel) noexcept;
f64 computePerspQuantStep(f64 distToPivot, f64 fovYRad, f64 viewHeightCss) noexcept;
f64 computeRadialRotateStepDeg(f32 distFromPivotPx, f32 uiScale) noexcept;

// Ray-plane intersection & camera-aligned 1-axis drag plane normal (D12).
bool intersectRayPlane(Vec3d rayOrigin,
                       Vec3d rayDir,
                       Vec3d planePt,
                       Vec3d planeNormal,
                       Vec3d& outHit,
                       bool requireFront = false) noexcept;

// Computes normalized camera-aligned plane normal containing `axis` (for 1-axis Move/Scale).
// viewAxis should point toward camera (-camForward); falls back cleanly if axis || viewAxis.
bool computeAxisDragPlaneNormal(Vec3d axis, Vec3d viewAxis, Vec3d& outNormal) noexcept;

// Orthographic grid candidate projection (1-axis or 2-axis) onto screen-right/up grid.
Vec3d orthographicGridCandidate(Vec3d pivot,
                                std::span<const Vec3d> axes,
                                Vec3d target,
                                f64 step,
                                Vec3d camRight,
                                Vec3d camUp,
                                GizmoProjectCallback projector);

// Move snap resolution (vertex snap beats grid snap, 10 DIP tolerance: <= for vertex, < for grid).
struct MoveSnapResult {
    Vec3d target{};
    bool  snapped = false;
};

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
                               GizmoProjectCallback projector);

// Rotate gesture tracking (ellipse Jacobian + edge-on screen-tangent fallback + turn unwrapping).
struct RotateTrackState {
    bool  useEllipse   = false;
    bool  hasLastAngle = false;
    Vec2f atPx{};
    Vec2d du{};
    Vec2d dv{};
    f64   det          = 0.0;
    f64   startAngle   = 0.0;
    f64   lastRawAngle = 0.0;
    i32   turns        = 0;
    Vec2d tangent{0.0, 1.0};
    Vec2f startMousePx{};
};

void initRotateTracking(Vec3d pivot,
                        Vec3d axisDir,
                        bool isOrtho,
                        Vec3d camEye,
                        Vec3d camForward,
                        f64 worldPerPixelAtPivot,
                        f32 mouseX,
                        f32 mouseY,
                        GizmoProjectCallback projector,
                        RotateTrackState& outState) noexcept;

f64 evalRotateAngleRad(RotateTrackState& state,
                       f32 mouseX,
                       f32 mouseY,
                       f32 uiScale,
                       bool quantize,
                       Vec2f pivotScreenPx) noexcept;

// Skew math (D10: Alt + ScaleX/Y/Z with 0.1 quantization).
// Picks the basis axis != axisIdx whose projected length at pivot + 80*unit is largest.
int pickSkewOtherAxisIndex(Vec3d pivot,
                           const Mat4d& basis,
                           int axisIdx,
                           f64 worldPerPixelAtPivot,
                           f32 uiScale,
                           GizmoProjectCallback projector) noexcept;

Mat4d makeShearMatrix(Vec3d axis, Vec3d other, f64 amount) noexcept;

struct SkewResult {
    Mat4d worldDelta = Mat4d::identity();
    f64   amount     = 0.0;
    bool  valid      = false;
};

SkewResult evalSkewDelta(Vec3d pivot,
                         Vec3d axis,
                         Vec3d other,
                         Vec3d startHit,
                         Vec3d curHit,
                         f64 extent,
                         bool quantize) noexcept;

// Scale math (D11 world-proportional uniform scale + D12 incremental zero-deadzone scaleRaw/scaleLast).
struct ScaleTrackState {
    f64 scaleRaw  = 0.0;
    f64 scaleLast = 0.0;
    bool initialized = false;
};

struct ScaleResult {
    Mat4d worldDelta = Mat4d::identity();
    f64   factor     = 1.0;
    bool  valid      = false;
};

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
                               ScaleTrackState& state) noexcept;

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
                                  ScaleTrackState& state) noexcept;

// Unified Arrow-key nudge delta (Move / Rotate / Scale).
struct ArrowNudgeInput {
    GizmoOp op          = GizmoOp::Move;
    Vec3d   pivot{};
    Vec3d   axis{};          // normalized move axis (camRight/camUp) or rotate axis (-camForward)
    f64     sign        = 1.0; // +1 or -1
    f64     step        = 1.0; // world-units (Move/Scale) or degrees (Rotate)
    f64     maxExtent   = 1.0; // max(boxSpan, minExtent) for Scale
    f64     minScale    = 0.001;
};

struct ArrowNudgeResult {
    Mat4d worldDelta = Mat4d::identity();
    f64   scaleFactor = 1.0;
    bool  valid       = false;
};

ArrowNudgeResult computeArrowKeyDelta(const ArrowNudgeInput& in) noexcept;

// 6-plane homogeneous frustum bounds flash clipper + surrounding-box fallback (unifies viewport_bounds.cpp & index.html).
struct BoundsClipCorner {
    f64 x = 0.0;
    f64 y = 0.0;
    f64 z = 0.0;
    f64 w = 1.0;
};

struct BoundsFlashSegment {
    Vec2d p0{};
    Vec2d p1{};
};

// Clips 8 homogeneous clip-space corners against [-w,+w] x [-w,+w] x [nearP,farP].
// Emits 2D pane-local or screen-space segments into outSegments (offset by rectX0/rectY0).
// If no edge intersects and allowSurroundingFallback is true, tests 6-face Sutherland-Hodgman + det3 containment
// and emits the 4 inset viewport-border segments when the box surrounds the frustum.
void clipProjectedBoundsFlash(const std::array<BoundsClipCorner, 8>& corners,
                              f64 nearP,
                              f64 farP,
                              f64 rectX0,
                              f64 rectY0,
                              f64 rectW,
                              f64 rectH,
                              f32 insetPx,
                              bool allowSurroundingFallback,
                              std::vector<BoundsFlashSegment>& outSegments);

// 6-plane homogeneous marquee segment clipper (D19: matches index.html::marqueeSegmentHit).
// Each plane is (a, b, c, d) testing dot(plane, pt) >= 0 with pt = (x, y, z, 1).
bool clipSegmentTo6Planes(const std::array<f64, 4>& a,
                          const std::array<f64, 4>& b,
                          const std::array<std::array<f64, 4>, 6>& planes) noexcept;

// Native helper wireframe geometry (Camera frustum 44px, Target 7px, Light arrow 62px).
enum class NativeHelperKind : u8 {
    None   = 0,
    Camera = 1,
    Target = 2,
    Light  = 3,
};

struct NativeHelperWireframe {
    std::array<Vec3d, 5>       points{};
    u32                        pointCount = 0;
    std::array<std::array<u8, 2>, 8> edges{};
    u32                        edgeCount  = 0;
    f32                        radiusPx   = 0.0f;
};

NativeHelperWireframe buildNativeHelperWireframe(NativeHelperKind kind,
                                                 const Mat4d& worldFrame,
                                                 f64 worldPerCssPixel,
                                                 f64 resX = 16.0,
                                                 f64 resY = 9.0) noexcept;

} // namespace gizmo_math
} // namespace frame::editor
