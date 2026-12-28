#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <cstddef>
#include <span>
#include <string_view>

namespace frame {

// Single-source finite numeric expression evaluator shared by Frame.exe UI/AI and PWA via WASM.
// Supports Unicode digits (Fullwidth, Arabic-Indic, Eastern Arabic/Persian), Unicode minus/dashes,
// pi/e/tau/phi, leading '=', scalar decimal comma, right-associative ^/**, %, nesting cap (128),
// raw length cap (4096 bytes/chars before trimming), and 26 standard math functions.
bool parseFiniteExpression(std::string_view input, f64& outValue);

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

// Pixel origin is the pane top-left. Pan is the translation applied in view
// space. The host supplies its absolute zoom scale and clipping limits.
struct CursorZoom {
    Vec2d pan{}, cursor{};
    f64 depth = 0.0;
};
bool solveCursorZoom(bool ortho, Vec2d pixel, Vec2d size, f64 zoom, f64 requested,
                     f64 focal, f64 depth, CursorZoom& result);

// A remembered surface contributes its depth only. A miss on the finite XZ
// guide leaves the caller's orbit pivot and surface memory untouched.
bool navigationPlaneMm(Vec3d origin, Vec3d direction, Vec3d normal, const Vec3d* remembered,
                       f64 unitsPerMm, Vec3d& point);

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

inline constexpr size_t kMaxAuthorBytes      = 4u * 1024u * 1024u;
inline constexpr size_t kMaxRecordsPerOwner  = 512;
inline constexpr size_t kMaxRetiredPerOwner  = 4096;
inline constexpr size_t kMaxNameLength       = 256;
inline constexpr size_t kMaxFieldNameLength  = 128;
inline constexpr size_t kMaxRecordIdLength   = 128;
inline constexpr size_t kMaxPayloadBytes     = 1048576;

// Owners keep the actual identities in their live or dormant store. A plan
// charges only distinct IDs per namespace, including those retained for Undo.
struct ReservationLedger {
    static constexpr size_t maxOwners = 4096;
    static constexpr size_t maxIds = 65536;
    static constexpr size_t perOwner = kMaxRecordsPerOwner + kMaxRetiredPerOwner;
    size_t owners = 0, ids = 0;

    enum class Status : u32 { Ok, Conflict, OwnerLimit, DocumentLimit };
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
    EpochConflict        = 1,
    EnvelopeRevConflict  = 2,
    RetiredIdConflict    = 3,
    NewRecordRevNonZero  = 4,
    RecordRevStepInvalid = 5,
    RecordLimitExceeded  = 6,
    RetiredLimitExceeded = 7,
};

bool isForbiddenPropertyKey(std::string_view key);
bool isValidHex32(std::string_view id);
bool isValidAuthorRecordId(std::string_view id, bool strictHex32 = false);
bool isValidOwnerRef(std::string_view owner);
bool isValidFieldName(std::string_view field);
bool isValidObjectName(std::string_view name);

CasStatus validateCasEnvelope(u64 currentEpoch,
                              u64 expectedEpoch,
                              u64 currentEnvRev,
                              u64 expectedEnvRev,
                              size_t activeCountAfter,
                              size_t retiredCountAfter);

CasStatus validateCasRecordStep(bool isNew,
                                bool isRetired,
                                bool sameContent,
                                u64 prevRecordRev,
                                u64 nextRecordRev);

} // namespace author_rules

} // namespace frame
