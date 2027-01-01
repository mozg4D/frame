#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <string_view>
#include <unordered_map>

namespace frame {

// Finite arithmetic for desktop fields and WASM. Normalize Unicode digits,
// operators and decimal commas, then evaluate without recursive descent.
// Invalid or incomplete input leaves outValue unchanged.
// Scene Control supplies named, case-sensitive inputs and uses its saved
// formula grammar. Fields use display normalization and built-in constants.
using FormulaVariables = std::unordered_map<std::string, f64>;
bool parseFiniteExpression(std::string_view input, f64& outValue, const FormulaVariables* variables = nullptr);

// Also used when dropping an identity matrix from an animated HASH record.
inline bool valuesEqual(std::span<const f64> a, std::span<const f64> b, f64 tolerance) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!(std::abs(a[i] - b[i]) <= tolerance * std::max({1., std::abs(a[i]), std::abs(b[i])}))) return false;
    }
    return true;
}

// Scale-relative computed-zero display tolerance (16 * DBL_EPSILON * max finite |value|).
f64 numericRoundoffTolerance(std::span<const f64> values);

// Change the basis while keeping a local point fixed in the parent frame.
void preservePivotTranslation(Mat4d& frame, const Mat4d& original, Vec3d pivot);

// Unified Target shortest-rotation (+X aims at goal about world pivot, preserving stretch/shear)
// and Camera horizon leveling (levels the polar rigid basis about its +X axis while keeping the world pivot fixed).
Mat4d orientTargetWorldFrame(const Mat4d& world,
                             const Mat4d& localPivot,
                             bool hasGoal,
                             Vec3d goal,
                             bool isCamera);

// Recover an affine parameter from a screen-space fraction and clip weights.
// Equal weights are orthographic. Invalid or eye-crossing chords return -1.
f64 projectedChordParameter(f64 t, f64 wa, f64 wb);

// Screen XY and positive camera depth. A strict limit retains the first
// chord when two projected samples have equal depth.
struct ProjectedChordHit { f64 parameter, depth, distance; };
bool pickProjectedChord(Vec2d cursor, Vec3d a, Vec3d b, bool ortho, f64 radius,
                        f64 limit, ProjectedChordHit& hit);

// Ignore absent or non-positive hits. Equal depth favors visible curves,
// then overlaid plugin surfaces, then ordinary meshes.
enum class NavigationHit : u32 { Miss, Mesh, Curve, Plugin };
NavigationHit navigationWinner(f64 mesh, f64 curve, f64 plugin);

// Both the scale and its reciprocal must be normal Float32 GPU values.
constexpr bool projectionScaleFits(f64 value) {
    constexpr f64 minimum = std::numeric_limits<f32>::min();
    return value >= minimum && value <= 1.0 / minimum;
}

// Preserve every perspective angle whose half-angle tangent and reciprocal
// are representable on the GPU. 180 degrees has no finite projection.
inline constexpr f64 kMinFovDeg = std::numeric_limits<f32>::min() * 360.0 / kPiD;
inline constexpr f64 kMaxFovDeg = 180.0 - 128.0 * std::numeric_limits<f64>::epsilon();
constexpr bool validFovDeg(f64 degrees) { return degrees >= kMinFovDeg && degrees <= kMaxFovDeg; }

// Pixel origin is the pane top-left. Pan is the translation applied in view
// space. Wheel events use logical pixels or Win32 notches. Pinch and drag
// use the absolute scale captured at the start of the gesture.
enum class ZoomSource : u32 { WheelPixels, Drag, Pinch, WheelNotches };

struct ZoomMotion {
    ZoomSource source;
    f64 x, y = 0.0;

    static ZoomMotion notches(f64 steps) { return {ZoomSource::WheelNotches, steps}; }
    static ZoomMotion drag(f64 dx, f64 dy) { return {ZoomSource::Drag, dx, dy}; }
};

struct CursorZoom {
    Vec2d pan{}, cursor{};
    f64 depth = 0.0, scale = 0.0;
};
bool solveCursorZoom(bool ortho, Vec2d pixel, Vec2d size, f64 zoom, f64 start,
                     ZoomMotion motion, f64 focal, f64 depth, CursorZoom& result);

// Normalized UV center and screen fraction per UV unit survive pane resizes.
struct UvView {
    Vec2d center{0.5, 0.5};
    f64 scale = 0.86;
    bool fit(Vec2d lo, Vec2d hi);
    bool pan(Vec2d size, Vec2d delta);
    bool wheel(Vec2d size, Vec2d pixel, f64 pixels);
};

// A remembered surface contributes its depth only. A miss on the finite XZ
// guide leaves the caller's orbit pivot and surface memory untouched.
bool navigationPlaneMm(Vec3d origin, Vec3d direction, Vec3d normal, const Vec3d* remembered,
                       f64 unitsPerMm, Vec3d& point);

// Plane width follows the supplied pixel aspect. Perspective direction is
// per unit of camera depth so the raster depth and hit interval agree.
Vec2d viewPixel(f64 x, f64 y, f64 halfHeight, f64 width, f64 height) noexcept;
struct ViewRay {
    Vec3d origin, direction;
};
ViewRay screenRay(Vec2d pixel, Vec2d size, bool ortho, f64 halfHeight,
                  Vec3d eye, Vec3d right, Vec3d up, Vec3d forward) noexcept;

struct ProjectedPoint {
    Vec3d worldMm{};
    Vec2d screen{};
    f64   depthMm = 0.0;
    bool  visible = false;
};

// Stage 1: exact Float64 mm local->world transform (or pass-through if world12 is null).
// Stage 2+3: exact Float64 mm camera-relative projection (Perspective or Orthographic).
// Perspective points with depthMm <= 0 are not visible; orthographic points remain visible
// unless clipOrthoDepth is requested.
ProjectedPoint projectPointMm(const f64* world12,
                              Vec3d pointMm,
                              bool isOrtho,
                              Vec3d eyeOrOriginMm,
                              Vec3d right,
                              Vec3d up,
                              Vec3d forward,
                              f64 tanHalfFovYOrHalfHMm,
                              f64 viewLeft,
                              f64 viewTop,
                              f64 viewW,
                              f64 viewH,
                              bool clipOrthoDepth = false,
                              f64 orthoFarMm = 0.0);

// Canonical AuthorData / FrameFields validation & CAS rules shared by AuthorDataStore and index.html.
namespace author_rules {

// Owners keep the actual identities in their live or dormant store. A plan
// charges only distinct IDs per namespace, including those retained for Undo.
struct ReservationLedger {
    size_t owners = 0, ids = 0;

    enum class Status : u32 { Ok, Conflict, Overflow };
    static const char* message(Status status);
    Status admit(size_t before, size_t after);
    // Admitted swaps, including the inverse of an unpublished copy.
    void exchange(size_t before, size_t after) {
        owners = owners - (before != 0) + (after != 0);
        ids = ids - before + after;
    }
};

enum class CasStatus : u32 {
    Ok                   = 0,
    RetiredIdConflict    = 3,
    NewRecordRevNonZero  = 4,
    RecordRevStepInvalid = 5,
};

bool isForbiddenPropertyKey(std::string_view key);
bool isValidHex32(std::string_view id);
bool isValidAuthorRecordId(std::string_view id, bool strictHex32 = false);
bool isValidOwnerRef(std::string_view owner);
bool isValidFieldName(std::string_view field);
bool isValidObjectName(std::string_view name);

CasStatus validateCasRecordStep(bool isNew,
                                bool isRetired,
                                bool sameContent,
                                u64 prevRecordRev,
                                u64 nextRecordRev);

} // namespace author_rules

} // namespace frame
