#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/parent_edit.hpp"
#include "scene/animation_eval.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame { struct TimelineState; namespace anim { struct CurvePlot; } }

namespace frame::editor::view { struct OrbitProjection; }
namespace frame::editor::anim_edit {

// =============================================================================
// Portable C++23 Animation, Timeline, Curves & Timed-Graph Core (U6a)
// Shared identically across Desktop (Frame.exe) and WASM/PWA (frame-core.wasm).
// Zero JSON, zero exceptions, exact Float64 millimetre authoring semantics.
// =============================================================================

enum class Status : u32 {
    Ok              = 0,
    NoOp            = 1,
    InvalidArgument = 2,
    Busy            = 3,
    StaleFrame      = 4,
    NotFound        = 5,
    Overflow        = 6,
};

inline const char* statusErrorCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:
    case Status::NoOp:            return "";
    case Status::InvalidArgument: return "INVALID_ARGUMENT";
    case Status::Busy:            return "BUSY";
    case Status::StaleFrame:      return "STALE_FRAME";
    case Status::NotFound:        return "NOT_FOUND";
    case Status::Overflow:        return "INVALID_ARGUMENT";
    }
    return "INVALID_ARGUMENT";
}

enum class KeyOp : u32 {
    PutKey             = 0,
    DeleteKey          = 1,
    InsertDeCasteljau  = 2,
    EditSpatialTangent = 3,
    CommandTangents    = 4,
    FreezeAxes         = 5,
};

enum class PhysicsClockAction : u32 {
    None        = 0,
    ResetAtZero = 1,
    StepOne     = 2,
};

// TimelineClock bit flags
inline constexpr u32 kClockPlaying      = 1u << 0;
inline constexpr u32 kClockLoop         = 1u << 1;
inline constexpr u32 kClockMorphEdit    = 1u << 2;
inline constexpr u32 kClockWrappedLoop  = 1u << 3;
inline constexpr u32 kClockSteppedFrame = 1u << 4;

struct alignas(8) TimelineClock {
    f64 fps          = 60.0;
    f64 startFrame   = 0.0;
    f64 endFrame     = 120.0;
    f64 currentFrame = 0.0;
    f64 accumSec     = 0.0;
    u32 flags        = 0u;
    u32 reserved     = 0u;
    f64 savedFrame   = 0.0;
    f64 savedStart   = 0.0;
    f64 savedEnd     = 120.0;
    u32 savedLoop    = 0u;
    u32 pad          = 0u;
};

struct CurvesViewState {
    bool               open         = false;
    u8                 mode         = 0u; // 0=time, 1=2d, 2=3d
    std::array<u32, 3> axes{0u, 1u, 2u};
    u32                depAxisCount = 0u;
    bool               fit          = false;
};

struct CurvesViewRequest {
    bool                 hasOpen = false;
    bool                 open    = false;
    bool                 hasMode = false;
    u8                   mode    = 0u; // 0=time, 1=2d, 2=3d
    bool                 hasAxes = false;
    std::span<const u32> axes;
    bool                 fit     = false;
    std::optional<u32>   cycleAxis;
};

// Exact safe nonnegative integer frame check ([0, 2^53 - 1]).
bool isExactFrame(f64 frame) noexcept;

// The channel ordinal is the same in AnimationTrack, the timed graph and
// the browser's borrowed axis windows. Accumulate before a single polar solve.
struct PsrSample {
    enum class ScalePolicy { Validate, PositivePlayback };
    std::array<f64, 9> value{};
    u16 mask = 0;

    bool set(u32 axis, f64 v, ScalePolicy policy = ScalePolicy::Validate) noexcept {
        if (axis >= value.size()) return false;
        value[axis] = axis >= 6 && policy == ScalePolicy::PositivePlayback ? std::max(v, 1e-9) : v;
        mask |= static_cast<u16>(1u << axis);
        return true;
    }
};

// Shear-preserving PSR affine composition in millimetres (M = R_polar * U_stretch).
// Uses balanced Mat4d::tryInverseAffine, enforces scale >= 1e-9 and finite outputs.
Status applyPsrToLocalMm(const Mat4d& localMm,
                         const PsrSample& sample,
                         Mat4d& outMm,
                         std::string* outError = nullptr) noexcept;

// Timeline state machine (Seek, Playback, Play, Pause, Loop, Morph Edit isolation).
TimelineClock makeTimelineClock(const TimelineState& timeline, bool morphEdit, f64 accumSec = 0.0) noexcept;
void writeTimelineClock(TimelineState& timeline, const TimelineClock& clock) noexcept;

constexpr PhysicsClockAction physicsAtFrame(f64 frame, bool advancing, bool morphEdit) noexcept {
    if (morphEdit) return PhysicsClockAction::None;
    if (frame <= 0.0) return PhysicsClockAction::ResetAtZero;
    return advancing ? PhysicsClockAction::StepOne : PhysicsClockAction::None;
}

// UI scrubs stay inside the visible span. Exact key jumps can be fractional.
// API seeks address integer frames and can extend the timeline.
Status planScrub(TimelineClock& clock, f64 targetFrame, bool snapToInteger, PhysicsClockAction& outPhys) noexcept;
Status planSeek(TimelineClock& clock,
                f64 targetFrame,
                std::optional<f64> fromFrame,
                PhysicsClockAction& outPhys,
                std::string* outError = nullptr) noexcept;

bool advancePlaybackStep(TimelineClock& clock,
                         f64 dtSec,
                         PhysicsClockAction& outPhys) noexcept;

enum class TransportOp : u8 {
    Play    = 0,
    Pause   = 1,
    SetLoop = 2,
};

void applyTimelineTransport(TimelineClock& clock,
                            TransportOp op,
                            bool loopEnabled = false) noexcept;

Status enterMorphEditClock(TimelineClock& clock, std::string* outError = nullptr) noexcept;
Status exitMorphEditClock(TimelineClock& clock, std::string* outError = nullptr) noexcept;

// Freeze auto/implicit Bezier handles into explicit tin/hin/tout/hout values on a sorted axis.
void freezeAxisHandles(std::span<anim::AxisKey> keys) noexcept;

// Exact de Casteljau cubic key insertion preserving curve shape (< 1e-12 error).
// Returns true if a new key was inserted at `frame` (false if `frame` already existed).
bool insertKeyDeCasteljau(std::vector<anim::AxisKey>& keys,
                          f64 frame,
                          std::optional<f64> overrideVal = std::nullopt,
                          anim::TrackKind kind = anim::TrackKind::Number,
                          f64 minVal = -1e308,
                          f64 maxVal = 1e308,
                          f64 baseVal = 0.0);

// Shared 3D spatial tangent edit (`animation.tangent` and viewport motion-path drag).
// Freezes all 3 axes, preserves opposite handle ratio |other|/|old| iff !independent && |old| > 1e-12,
// preserves existing handle dt or falls back to ((neighbor ?? frame +- 3) - frame) / 3.
Status editSpatialTangent(std::vector<anim::AxisKey> axes[3],
                          f64 frame,
                          bool isOut,
                          Vec3d vecMm,
                          bool independent,
                          bool& outChanged,
                          std::string* outError = nullptr,
                          const f64* baseVals = nullptr);

// Shared 3D spatial tangent command (0=hard, 1=soft, 2=equal).
Status commandSpatialTangents(std::vector<anim::AxisKey> axes[3],
                              f64 frame,
                              u32 cmd,
                              bool& outChanged,
                              std::string* outError = nullptr);

struct KeyEditRequest {
    KeyOp           op              = KeyOp::PutKey;
    u8              dims            = 1u; // 1..3
    anim::TrackKind trackKind       = anim::TrackKind::Number;
    anim::KeyMode   interp          = anim::KeyMode::Hard;
    bool            hasExplicitInterp = false;
    bool            isPsr           = false;
    u8              psrGroup        = 0u; // 0=position, 1=rotation, 2=scale (when isPsr)
    bool            isMorphPoseTrack = false;
    bool            morphEditActive = false;
    bool            isOut           = true;  // for EditSpatialTangent
    bool            independent     = false; // for EditSpatialTangent
    u32             tangentCmd      = 0u;    // for CommandTangents (0=hard,1=soft,2=equal)
    u32             axisMask        = 7u;    // bit a = edit axis a
    f64             frame           = 0.0;
    f64             endFrame        = 120.0;
    f64             minVal          = -1e308;
    f64             maxVal          = 1e308;
    bool            hasRangeBounds  = false;
    bool            hasBaseVals     = false;
    f64             baseVals[3]{0.0, 0.0, 0.0};
    f64             values[3]{0.0, 0.0, 0.0};
    bool            checkPsrWorld   = false;
    Mat4d           localMm         = Mat4d::identity();
    Mat4d           parentWorldMm   = Mat4d::identity();
};

struct KeyEditResult {
    u32 changedMask  = 0u;
    f64 nextEndFrame = 120.0;
};

Status planKeyEdit(const KeyEditRequest& req,
                   std::vector<anim::AxisKey> axes[3],
                   KeyEditResult& out,
                   std::string* outError = nullptr);

// All distances are in logical pixels. Time uses a shared X range followed
// by one or more independent Y ranges (the plot and each visible channel).
enum class CurveAxis : u8 { Frame, Continuous, Plot, Value, DepX, DepY };
enum class CurveGesture : u8 { Pan, Zoom, Wheel, Orbit };

struct CurveRange {
    f64 lo = 0, hi = 1;
    bool valid() const noexcept;
    f64 value(f64 t) const noexcept;
    f64 unit(f64 x) const noexcept;
};
struct CurveOrbit {
    f64 yaw = -.68, pitch = .48, zoom = 1, panX = 0, panY = 0;
    bool valid() const noexcept;
};
struct CurveMotion {
    u8 mode;
    CurveGesture gesture;
    bool strip, shift, ctrl;
    f64 width, height, x, y, dx, dy;
};

CurveRange fitCurveRange(CurveRange data, CurveAxis axis) noexcept;
// Source and destination may alias. Unrepresentable input leaves the
// affected range unchanged, so a subsequent inverse gesture still works.
bool moveCurves(const CurveMotion& motion, std::span<CurveRange> ranges, CurveOrbit* orbit) noexcept;

struct CurvePlane {
    CurveRange x, y;
    f64 width, height;

    Vec2d project(Vec2d point) const noexcept;
    Vec2d unproject(Vec2d pixel) const noexcept;
};

struct CurveSurface {
    struct Face { u32 a, b, c, rgba; };
    struct Dot { Vec2d pixel; u32 rgba; };
    std::array<Vec2d, 8> corners;
    std::array<Vec2d, 20> grid;
    std::vector<Dot> dots;
    std::vector<Vec2d> drops;
    std::vector<Face> faces;
};

class CurveProjector {
public:
    CurveProjector(f64 width, f64 height, const CurveOrbit& orbit) noexcept;
    bool representable() const noexcept;
    Vec2d project(f64 x, f64 y, f64 z) const noexcept;
    CurveSurface surface(const anim::CurvePlot& plot) const;
private:
    Vec3d camera(f64 x, f64 y, f64 z) const noexcept;
    Vec2d pixel(Vec3d point) const noexcept;
    f64 cy, sy, cp, sp, scale;
    Vec2d center;
};

struct CurveTick {
    f64 value, pixel;
    u32 major, label;
};
struct CurveGrid {
    CurveRange range;
    f64 pixels, step, index, stride;
    bool next(CurveTick& tick) noexcept;
};
CurveGrid curveGrid(CurveRange range, CurveAxis axis, f64 pixels) noexcept;

// Curves dependency axis normalization & view planning.
u32 normalizeDepAxes(u32 channelCount,
                     u8 mode,
                     std::span<const u32> preferred,
                     u32 out3[3]) noexcept;

Status planCurvesView(CurvesViewState& state,
                      u32 openChannels,
                      const CurvesViewRequest& req,
                      std::string* outError = nullptr) noexcept;

// =============================================================================
// Portable Timed Graph Evaluator (`animation.sampleTransforms`, `animation.trajectory`,
// and `navigationOwnedByAnimation` Camera Lock)
// =============================================================================

enum class TimedGraphMode : u32 {
    SampleTransforms = 0,
    Trajectory       = 1,
    CameraLock       = 2,
    AuthorFrame      = 3,
    MotionPath       = 4,
};

inline constexpr u32 kGraphNodeCamera = 1u << 0;
inline constexpr u32 kGraphNodeTarget = 1u << 1;

struct TimedGraphNode {
    u32   parent      = TargetRow::none; // transform parent index or TargetRow::none
    u32   targetSlot  = TargetRow::none; // TargetRow::object: aimed owner index for Targets, TargetRow::unbound for empty Targets, TargetRow::none for ordinary owners
    u32   flags       = 0u;              // kGraphNodeCamera | kGraphNodeTarget
    u32   reserved    = 0u;
    Mat4d localMm     = Mat4d::identity();
    Mat4d pivotMm     = Mat4d::identity();
};

struct TimedGraphAxisTrack {
    u32                          nodeSlot = 0u;
    u8                           psrAxis  = 0u; // 0..2 Pos, 3..5 Rot, 6..8 Scl
    anim::TrackKind              kind     = anim::TrackKind::Number;
    std::span<const anim::AxisKey> keys;
};

bool validAxisKeys(std::span<const anim::AxisKey> keys) noexcept;
// ANTG track records are shared by synchronous graph queries and suspended
// session reads. The returned spans borrow keyStorage for the evaluation.
bool readTimedTracks(std::span<const u8> bytes, u32 count, u32 nodeCount,
                     std::vector<TimedGraphAxisTrack>& tracks, std::vector<anim::AxisKey>& keyStorage);

struct TimedGraphRequest {
    TimedGraphMode                        mode            = TimedGraphMode::SampleTransforms;
    bool                                  morphEditActive = false;
    f64                                   timeSecOrFrame  = 0.0; // timeSec in mode 0; query frame in mode 1
    bool                                  hasSampleFrame  = false;
    f64                                   fps             = 60.0;
    f64                                   startFrame      = 0.0;
    f64                                   endFrame        = 120.0;
    u32                                   sampleCount     = 32u;
    u32                                   cameraSlot      = TargetRow::none;
    std::span<const TimedGraphNode>       nodes;
    std::span<const u32>                  requestedSlots; // mode 0: target entities; mode 1: [ownerSlot]
    std::span<const TimedGraphAxisTrack>  tracks;

    // Desktop also draws property/point markers and inherited PSR motion.
    std::optional<std::span<const f64>>   markerFrames;
    const view::OrbitProjection*         tickView = nullptr;

    f64 frameFromSeconds() const noexcept;
};

struct TrajectoryKeySample {
    f64   frame = 0.0;
    Vec3d localPos{};
    Vec3d worldPos{};
    Vec3d inVec{};
    Vec3d outVec{};
};

struct AuthorPose {
    Mat4d local, parent, world;
};

struct TimedGraphResult {
    // Mode 0 (SampleTransforms)
    std::vector<Mat4d>               worldsMm;
    f64                              evaluatedFrame = 0.0;
    // Mode 1 (Trajectory)
    bool                             hasSample = false;
    Vec3d                            sampleLocal{};
    Vec3d                            sampleWorld{};
    std::vector<Vec3d>               trajectorySamples;
    std::vector<TrajectoryKeySample> trajectoryKeys;
    // Authoring and drag controls require the parent at the sampled frame.
    std::optional<AuthorPose>        pose;
    std::vector<Mat4d>               keyParents;
    std::vector<Vec3d>               ticks; // x, y in viewport pixels and integer frame
    struct Handles { Vec3d in, out; };
    Handles worldHandles(size_t i) const {
        const auto& k = trajectoryKeys[i];
        const auto& p = keyParents[i];
        return {k.worldPos + p.transformVector(k.inVec), k.worldPos + p.transformVector(k.outVec)};
    }
    // Mode 2 (CameraLock)
    bool                             cameraOwned = false;
    std::vector<u32>                 cameraDriverSlots;
};

Status evaluateTimedGraph(const TimedGraphRequest& req,
                          TimedGraphResult& out,
                          std::string* outError = nullptr);

} // namespace frame::editor::anim_edit
