#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "scene/animation_eval.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace frame::morph_math {

// =============================================================================
// Canonical FrameMorphMath Data Model (1:1 parity across PWA WASM & Frame.exe)
// =============================================================================

enum class InterpKind : u8 {
    Linear = 0,
    Arc    = 1,
    Spline = 2,
};

// Native poses use vertex indices and named handles. Packed GPU controls
// use dense slots. Both bind the same relative deltas to Float64 rows.
struct SplineDelta {
    Vec3d* control;
    Vec3d offset;
};

inline f64 poseAmount(f64 min, f64 max, f64 fraction) {
    if (!std::isfinite(fraction)) return fraction;
    if (!std::isfinite(min)) min = 0.;
    if (!std::isfinite(max)) max = 1.;
    return max > min ? std::lerp(min, max, fraction) : fraction;
}

inline f64 posePercentage(f64 min, f64 max, f64 value) {
    return anim::relativeTime(min, max, value) * 100.;
}

inline f64 poseTrackFrame(f64 min, f64 max, f64 q) {
    const f64 frame = posePercentage(min, max, q);
    // Recover an authored integer frame only if it reproduces this exact key.
    const f64 whole = std::round(frame);
    return whole != frame && poseAmount(min, max, whole / 100.) == q ? whole : frame;
}

// A new key must have a representable position that reopens on the same
// frame. A narrow interval may map several authored frames to one value.
inline std::optional<f64> poseKeyAmount(f64 min, f64 max, f64 frame) {
    const f64 q = poseAmount(min, max, frame / 100.);
    if (!std::isfinite(q) || poseTrackFrame(min, max, q) != frame) return std::nullopt;
    return q;
}

template<class Binding>
bool applyLinearSplinePose(f64 min, f64 max, f64 fraction, size_t count, Binding bind) {
    const f64 weight = poseAmount(min, max, fraction);
    if (!std::isfinite(weight)) return false;
    if (weight != 0.) {
        for (size_t i = 0; i < count; ++i) {
            const SplineDelta term = bind(i);
            if (term.control) *term.control = *term.control + term.offset * weight;
        }
    }
    return true;
}

struct SegmentDef {
    std::string id;
    std::string a;
    std::string b;
    Vec3d       ha{0.0, 0.0, 0.0};
    Vec3d       hb{0.0, 0.0, 0.0};
};

struct FreeHandleDef {
    std::string vertexId;
    bool        hasIn  = false;
    bool        hasOut = false;
    Vec3d       in{0.0, 0.0, 0.0};
    Vec3d       out{0.0, 0.0, 0.0};
};

struct ReferenceData {
    std::vector<std::pair<std::string, Vec3d>> vertices;
    std::vector<SegmentDef>                    segments;
    std::vector<FreeHandleDef>                 freeHandles;
};

// Insertion-ordered map from control point ID to 3D Float64 position.
struct PointMap {
    std::vector<std::string>             ids;
    std::vector<Vec3d>                   pts;
    std::unordered_map<std::string, u32> lookup;

    bool empty() const { return ids.empty(); }
    size_t size() const { return ids.size(); }

    void clear() {
        ids.clear();
        pts.clear();
        lookup.clear();
    }

    void reserve(size_t n) {
        ids.reserve(n);
        pts.reserve(n);
        lookup.reserve(n * 2u);
    }

    u32 set(const std::string& id, Vec3d p) {
        auto [it, inserted] = lookup.emplace(id, static_cast<u32>(ids.size()));
        if (inserted) {
            ids.push_back(id);
            pts.push_back(p);
        } else {
            pts[it->second] = p;
        }
        return it->second;
    }

    bool contains(const std::string& id) const {
        return lookup.find(id) != lookup.end();
    }

    const Vec3d* find(const std::string& id) const {
        auto it = lookup.find(id);
        return it != lookup.end() ? &pts[it->second] : nullptr;
    }

    Vec3d* findMut(const std::string& id) {
        auto it = lookup.find(id);
        return it != lookup.end() ? &pts[it->second] : nullptr;
    }
};

struct MorphAnchor {
    std::vector<std::string> ids;
    std::vector<f64>         w;
    bool                     hasOffset = false;
    Vec3d                    offset{0.0, 0.0, 0.0};
};

struct MorphFrame {
    MorphAnchor                anchor;
    std::array<std::string, 3> axes{};
};

struct MorphBasis {
    Vec3d o{0.0, 0.0, 0.0};
    Vec3d x{1.0, 0.0, 0.0};
    Vec3d y{0.0, 1.0, 0.0};
    Vec3d z{0.0, 0.0, 1.0};
    f64   length = 1.0;
};

struct MorphRegion {
    std::vector<std::string> ids;
    std::string              supportKey; // Canonical `_key` or `ids` joined by '|'
    MorphFrame               frame;
    bool                     referenceFrame = false;
    std::array<f64, 4>       r{0.0, 0.0, 0.0, 1.0}; // Quaternion (x, y, z, w)
    Vec3d                    t{0.0, 0.0, 0.0};      // Local translation / basis.length
    Vec3d                    s{1.0, 1.0, 1.0};      // Local scale
};

struct MorphKey {
    f64                      q           = 0.0;
    bool                     hasSlopeIn  = false;
    f64                      slopeIn     = 1.0;
    bool                     hasSlopeOut = false;
    f64                      slopeOut    = 1.0;
    std::vector<MorphRegion> regions;
};

struct MorphTransformGroup {
    std::vector<std::string> ids;
    MorphFrame               frame;
};

// Native Curves per-key metadata for `curveMeta[path] = [[frame, fields], ...]`
struct MorphCurveKeyMeta {
    f64                      frame     = 0.;
    bool                     hasAxes   = false;
    std::vector<u8>          axes; // Subset of {0, 1, 2}
    bool                     hasInterp = false;
    bool                     interpSoft = true; // true="soft", false="hard"
    bool                     hasModes  = false;
    std::array<bool, 3>      modesSoft{true, true, true};
    bool                     hasAuto   = false;
    std::array<bool, 3>      autoFlags{false, false, false};
    // Per-axis optional handles (hasX = key had field in curveMeta; mask bit a = axis a is finite/non-null)
    bool                     hasTin    = false;
    u8                       tinMask   = 0u;
    std::array<f64, 3>       tin{0.0, 0.0, 0.0};
    bool                     hasTout   = false;
    u8                       toutMask  = 0u;
    std::array<f64, 3>       tout{0.0, 0.0, 0.0};
    bool                     hasHin    = false;
    u8                       hinMask   = 0u;
    std::array<f64, 3>       hin{0.0, 0.0, 0.0};
    bool                     hasHout   = false;
    u8                       houtMask  = 0u;
    std::array<f64, 3>       hout{0.0, 0.0, 0.0};
};

struct MorphCurveMetaEntry {
    std::string                    path; // e.g. "point:v1", "handle:s1:ha", "handle:free:v1:in"
    std::vector<MorphCurveKeyMeta> keys;
};

struct MorphChannel {
    std::string                                id;
    std::string                                name;
    f64                                        minVal        = 0.0;
    f64                                        maxVal        = 1.0;
    f64                                        value         = 0.0;
    InterpKind                                 interpolation = InterpKind::Arc;
    bool                                       nativeCurves  = false;
    bool                                       directDeltas  = false;
    bool                                       relativeHandles = false;
    std::vector<std::pair<std::string, Vec3d>> deltas; // mathKey -> delta
    std::vector<MorphKey>                      keys;
    std::vector<MorphCurveMetaEntry>           curveMeta;
    std::vector<MorphTransformGroup>           transformGroups;
};

// An unchanged value must retain the exact authored percentage. Inverting
// the rounded result of interpolation could otherwise change it on replay.
inline std::optional<f64> solvedPercentage(const MorphChannel& pose, f64 value) {
    if (value == pose.value) return std::nullopt;
    return posePercentage(pose.minVal, pose.maxVal, value);
}

struct MorphModel {
    ReferenceData             reference;
    std::vector<MorphChannel> morphs;
    bool                      hasSubsetPoints = false;
    std::vector<std::string>  subsetPoints;
};

struct RegionTransformInput {
    bool  hasCenter      = false;
    Vec3d center{0.0, 0.0, 0.0};
    Vec3d axis{0.0, 0.0, 1.0};
    f64   angleDeg       = 0.0;
    Vec3d position{0.0, 0.0, 0.0};
    Vec3d scale{1.0, 1.0, 1.0};
    bool  referenceFrame = false;
};

struct RigidFitResult {
    Vec3d              center{0.0, 0.0, 0.0};
    std::array<f64, 4> rotation{0.0, 0.0, 0.0, 1.0};
    Vec3d              translation{0.0, 0.0, 0.0};
    f64                error = 0.0;
};

struct InverseTarget {
    std::string id;
    Vec3d       position{0.0, 0.0, 0.0};
    f64         weight = 1.0;
};

struct InverseOptions {
    f64  tolerance  = 0.05;
    f64  damping    = 1e-5;
    u32  iterations = 32u;
    bool restart    = true;
    f64 residualScale = 1.; // Solver distance per authored unit, before all tolerances and damping.
};

struct InverseResult {
    std::vector<f64> values{};
    u32              iterations = 0u;
    f64              error      = 0.0;
    bool             converged  = false;
    u32              active     = 0u;
    bool             hasRestarts = false;
    u32              restarts    = 0u;
    const char*      failure = nullptr;
};

// Materialized curve keys retain subframes and positions outside the active interval.
struct PoseCurveKey {
    f64                 frame = 0.;
    Vec3d               v{0.0, 0.0, 0.0};
    std::vector<u8>     axes{0, 1, 2};
    bool                interpSoft = true;
    std::array<bool, 3> modesSoft{true, true, true};
    std::array<bool, 3> autoFlags{false, false, false};
    u8                  tinMask  = 7u;
    std::array<f64, 3>  tin{0.0, 0.0, 0.0};
    u8                  toutMask = 7u;
    std::array<f64, 3>  tout{0.0, 0.0, 0.0};
    u8                  hinMask  = 7u;
    std::array<f64, 3>  hin{0.0, 0.0, 0.0};
    u8                  houtMask = 7u;
    std::array<f64, 3>  hout{0.0, 0.0, 0.0};
};

struct PoseCurveTrack {
    std::string               path;
    Vec3d                     base{0.0, 0.0, 0.0};
    std::vector<PoseCurveKey> keys; // Sorted ascending by `frame`
};

struct PoseTracksResult {
    std::vector<PoseCurveTrack> tracks;
    std::vector<std::string>    affected; // Control point IDs
    const char*                 failure = nullptr;
};

struct AdaptPolygonResult {
    std::vector<std::string> vertexIds;
    ReferenceData            nextReference;
    // Adapted morphs (preserving directDeltas remapped to surviving IDs and adapted region keys)
    std::vector<MorphChannel> morphs;
};

// =============================================================================
// Skeletal Animation Baking (`morph.importSkeleton`)
// =============================================================================

enum class GltfSamplerInterp : u8 {
    Linear      = 0,
    Step        = 1,
    CubicSpline = 2,
};

enum class GltfChannelPath : u8 {
    Translation = 0,
    Rotation    = 1,
    Scale       = 2,
};

struct SkeletonNode {
    i32                 parent    = -1;
    Vec3d               t{0.0, 0.0, 0.0};
    std::array<f64, 4>  r{0.0, 0.0, 0.0, 1.0};
    Vec3d               s{1.0, 1.0, 1.0};
    bool                hasMatrix = false;
    std::array<f64, 16> matrix{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
};

struct SkeletonSkin {
    std::vector<i32>                 joints;
    std::vector<std::array<f64, 16>> inverseBindMatrices; // Col-major, already in target units
};

struct SkeletonSampler {
    GltfSamplerInterp interpolation = GltfSamplerInterp::Linear;
    u32               comps         = 3u;
    std::vector<f64>  times;
    std::vector<f64>  values;
};

struct SkeletonChannel {
    i32             node    = -1;
    i32             sampler = -1;
    GltfChannelPath path    = GltfChannelPath::Translation;
};

struct SkeletonAnimation {
    std::vector<SkeletonSampler> samplers;
    std::vector<SkeletonChannel> channels;
};

struct SkeletonSourceSkin {
    std::vector<f32> positions; // 3 * vertexCount in target units
    std::vector<u16> joints;    // 4 * vertexCount
    std::vector<f32> weights;   // 4 * vertexCount
};

struct SkeletonSegmentTarget {
    std::string id;
    u32         aIdx = 0u;
    u32         bIdx = 0u;
    Vec3d       ha{0.0, 0.0, 0.0};
    Vec3d       hb{0.0, 0.0, 0.0};
};

struct SkeletonSampling {
    f64 duration = 1, fps = 60, frameStart = 0, frameEnd = -1;
    f64 samples = 0; // zero derives the count from duration and rate
    bool keyframes = false;
};

struct SkeletonBakeInput {
    f64                              units         = 1000.0; // 1000.0 = mm (PWA), 1.0 = meters (EXE)
    std::vector<SkeletonNode>        nodes;
    SkeletonSkin                     skin;
    bool                             hasAnimation  = false;
    SkeletonAnimation                animation;
    i32                              meshNodeIndex = -1;
    bool                             hasSourceSkin = false;
    SkeletonSourceSkin               sourceSkin;
    bool                             isSpline      = false;
    std::vector<std::string>         targetVertexIds;
    std::vector<Vec3d>               targetPositions;
    std::vector<SkeletonSegmentTarget> targetSegments;
    std::vector<f64>                 sampleTimes;
    std::optional<SkeletonSampling>  sampling;
};

struct SkeletonBakedPose {
    std::vector<std::pair<u32, Vec3d>> points;
    std::vector<std::pair<std::string, Vec3d>> handles;
};

struct SkeletonBakeResult {
    std::vector<SkeletonBakedPose> poses{};
    std::vector<f64> frames{};
    const char* error = nullptr;

    // Piecewise-linear tent with explicit clip endpoints. Each key is
    // visited once, including the one-sample case.
    template<class Emit>
    void poseKeys(size_t i, Emit emit) const {
        const auto n = frames.size();
        if (i >= n) return;
        if (i > 1) emit(0);
        if (i) emit(i - 1);
        emit(i);
        if (i + 1 < n) emit(i + 1);
        if (i + 2 < n) emit(n - 1);
    }
};

// =============================================================================
// Core Math Functions
// =============================================================================

std::string mathKeyFromRaw(std::string_view key);

PointMap extractPoints(const ReferenceData& data);
void putPoints(ReferenceData& data, const PointMap& p);

std::array<f64, 4> axisAngleQuat(Vec3d axis, f64 degrees);
Vec3d rotateByQuat(Vec3d p, const std::array<f64, 4>& q);
std::array<f64, 4> slerpQuat(std::array<f64, 4> a, std::array<f64, 4> b, f64 t);
std::array<f64, 9> polarRotation3x3ColMajor(const f64 colMajorMat4[16]);

bool computeAnchor(const PointMap& p, Vec3d center,
                   std::span<const std::string> preferred,
                   MorphAnchor& outAnchor, std::string* outError = nullptr);
Vec3d evalAnchorPoint(const MorphAnchor& a, const PointMap& p);

bool computeFrame(const PointMap& p, Vec3d center,
                  std::span<const std::string> excluded,
                  std::span<const std::string> allIdsOverride,
                  MorphFrame& outFrame, std::string* outError = nullptr);
MorphBasis computeBasis(const MorphFrame& f, const PointMap& p);
Vec3d toLocalBasis(Vec3d v, const MorphBasis& b);
Vec3d toWorldBasis(Vec3d v, const MorphBasis& b);

bool buildRegion(const PointMap& p,
                 std::span<const std::string> ids,
                 const RegionTransformInput& transform,
                 std::span<const std::string> allIdsOverride,
                 MorphRegion& outRegion, std::string* outError = nullptr);

RigidFitResult fitRigid(const PointMap& p, const PointMap& target,
                        std::span<const std::string> ids);

bool capturePoseKey(const ReferenceData& reference,
                    const PointMap& target,
                    f64 q,
                    MorphKey& outKey,
                    std::string* outError = nullptr);

// Arc and Spline deltas are relative to the rest controls. Tangents move
// with their vertex before the shared region fit generates both pose keys.
bool captureDeltaKeys(const ReferenceData& reference, const PointMap& deltas,
                      std::vector<MorphKey>& keys, std::string* outError = nullptr);

void adaptModel(MorphModel& model, const ReferenceData& next);

AdaptPolygonResult adaptPolygonModel(const MorphModel& beforeModel,
                                     std::span<const std::string> beforeVertexIds,
                                     std::span<const f32> positions,
                                     std::span<const u32> indices);

// Builds the cubic Bezier tracks used for both Curves and pose evaluation.
PoseTracksResult buildPoseTracks(const ReferenceData& reference, const MorphChannel& channel);

// Sample the same per-axis curve windows as Curves and timeline playback.
Vec3d samplePoseTrack(const PoseCurveTrack& track, f64 frame);
// Pure math omits non-finite channel contributions. Display paths reject them before publication.
PointMap evaluateModel(const MorphModel& model, std::span<const f64> values = {});
bool displayPoint(Vec3d point, f64 unitsPerMm);
bool evaluateForDisplay(const MorphModel& model, PointMap& out, f64 unitsPerMm, std::span<const f64> values = {});

// Bounded damped Gauss-Newton + multi-start IK solver (`FrameMorphMath.inverse`).
InverseResult solveInverse(const MorphModel& model,
                           std::span<const InverseTarget> targets,
                           const InverseOptions& options = {});

// Skeletal animation -> Morph Tag pose baker (polygon LBS + spline polar handle rotation).
SkeletonBakeResult bakeSkeletonPoses(const SkeletonBakeInput& input);

} // namespace frame::morph_math
