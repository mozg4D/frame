#pragma once

#include "core/math.hpp"
#include "core/slot_map.hpp"
#include "core/types.hpp"
#include "scene/animation_eval.hpp"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame {

class SceneStore;
struct CanonicalMesh;

enum class AnimChannelKind : u8 {
    // Position values and handle deltas use authored millimetres. Handle times stay in frames.
    PosX = 0,
    PosY = 1,
    PosZ = 2,
    RotX = 3, // Degrees
    RotY = 4,
    RotZ = 5,
    SclX = 6,
    SclY = 7,
    SclZ = 8,
    LightIntensity = 9,
    ExtrudeDepth   = 10,
    MatHue         = 11,
    MatRough       = 12,
    MatMetal       = 13,
    MatOpac        = 14,
    CustomProperty = 15, // Generic property path (e.g. "morph.0", "camera.fov", "plant.growth", "lathe.angle")
};

inline const char* animChannelName(AnimChannelKind ch) {
    switch (ch) {
    case AnimChannelKind::PosX:           return "Pos.X";
    case AnimChannelKind::PosY:           return "Pos.Y";
    case AnimChannelKind::PosZ:           return "Pos.Z";
    case AnimChannelKind::RotX:           return "Rot.X";
    case AnimChannelKind::RotY:           return "Rot.Y";
    case AnimChannelKind::RotZ:           return "Rot.Z";
    case AnimChannelKind::SclX:           return "Scl.X";
    case AnimChannelKind::SclY:           return "Scl.Y";
    case AnimChannelKind::SclZ:           return "Scl.Z";
    case AnimChannelKind::LightIntensity: return "Light.Int";
    case AnimChannelKind::ExtrudeDepth:   return "Extrude.Depth";
    case AnimChannelKind::MatHue:         return "Mat.Hue";
    case AnimChannelKind::MatRough:       return "Mat.Rough";
    case AnimChannelKind::MatMetal:       return "Mat.Metal";
    case AnimChannelKind::MatOpac:        return "Mat.Opac";
    case AnimChannelKind::CustomProperty: return "Prop";
    }
    return "Ch";
}

enum class InterpMode : u8 {
    CubicBezier = 0,
    Linear      = 1,
    Step        = 2,
};

struct Keyframe {
    f64        frame        = 0.0;
    f64        value        = 0.0;
    InterpMode interp       = InterpMode::CubicBezier;
    Vec2d      inTangent{-5.0, 0.0};  // Relative (dt <= 0, dv) in frame/value space
    Vec2d      outTangent{+5.0, 0.0}; // Relative (dt >= 0, dv) in frame/value space
    bool       autoTangent  = true;
    bool       hasInTangent = false;  // Explicit tin/hin authored on this key
    bool       hasOutTangent = false; // Explicit tout/hout authored on this key

    // A hold starts at the left key. A straight segment needs two linear
    // endpoints, since the next key can still have an incoming tangent.
    constexpr InterpMode segmentModeTo(const Keyframe& next) const {
        if (interp == InterpMode::Step) return InterpMode::Step;
        return interp == InterpMode::Linear && next.interp == InterpMode::Linear
            ? InterpMode::Linear : InterpMode::CubicBezier;
    }
};

struct AnimationTrack {
    Guid128               targetGuid{};
    AnimChannelKind       channel = AnimChannelKind::PosX;
    std::vector<Keyframe> keys;
    std::string           propertyPath; // Populated when channel == AnimChannelKind::CustomProperty

    void rebindTag(std::string_view from, std::string_view to);
    void recomputeAutoTangents();
    bool curveHandles(size_t index, const anim::CurveChange& change, anim::CurveHandles& out) const;
    bool setCurveHandles(size_t index, const anim::CurveHandles& handles);
    f64  evaluate(f64 frame) const;
    void extendValueBounds(f64& lo, f64& hi) const;
    anim::SegmentHull dependencyHull(size_t index) const;
    bool hasKeyNear(f64 frame, f64 tol = 0.25) const;
};

// Keyframed point/vertex deformation track for polygon meshes & spline cages
struct PointDeformKey {
    f64                frame  = 0.0;
    InterpMode         interp = InterpMode::Linear;
    std::vector<Vec3f> positions;
};

struct PointDeformTrack {
    Guid128                     targetGuid{};
    bool                        isSpline = false;
    std::vector<PointDeformKey> keys;

    bool evaluate(f64 frame, std::vector<Vec3f>& outPos) const;
};

struct TimelineState {
    // The next integer frame must remain distinct in binary64 and in JavaScript.
    static constexpr f64 maxExactFrame = kMaxExactTimelineFrame;
    f64  fps          = 60.0;
    f64  startFrame   = 0.0;
    f64  endFrame     = 120.0;
    f64  currentFrame = 0.0;
    bool playing      = false;
    bool loop         = false;
    bool autoKey      = false;
};

// Keyframed channel evaluator & 60 fps CAD Timeline (100% WASM-clean, zero overhead when empty!).
class AnimationSystem {
public:
    void clear();

    TimelineState&       timeline() { return timeline_; }
    const TimelineState& timeline() const { return timeline_; }

    bool hasTracks() const { return !tracks_.empty() || !pointTracks_.empty(); }
    const std::vector<AnimationTrack>&   tracks() const { return tracks_; }
    std::vector<AnimationTrack>&         tracksMut() { ++revision_; return tracks_; }
    const std::vector<PointDeformTrack>& pointTracks() const { return pointTracks_; }
    std::vector<PointDeformTrack>&       pointTracksMut() { ++revision_; return pointTracks_; }
    u64                                  revision() const { return revision_; }

    AnimationTrack*       findTrack(Guid128 target, AnimChannelKind ch, std::string_view propertyPath = {});
    const AnimationTrack* findTrack(Guid128 target, AnimChannelKind ch, std::string_view propertyPath = {}) const;

    // Keyframe mutators (low-level, no Undo)
    void setKey(Guid128 target, AnimChannelKind ch, f64 frame, f64 value, InterpMode interp = InterpMode::CubicBezier, std::string_view propertyPath = {});
    void setPropertyKey(Guid128 target, std::string_view propertyPath, f64 frame, f64 value, InterpMode interp = InterpMode::CubicBezier) {
        setKey(target, AnimChannelKind::CustomProperty, frame, value, interp, propertyPath);
    }
    bool removeKey(Guid128 target, AnimChannelKind ch, f64 frame, f64 tol = 0.25, std::string_view propertyPath = {});
    bool setKeyInterpolation(Guid128 target, AnimChannelKind ch, f64 frame, InterpMode interp, f64 tol = 0.25, std::string_view propertyPath = {});
    void setPointDeformKey(Guid128 target, bool isSpline, f64 frame, std::vector<Vec3f> positions, InterpMode interp = InterpMode::Linear);
    void removeAllTracksFor(Guid128 target);
    bool removeAllTracksForWithUndo(SceneStore& scene, Guid128 target);
    void pruneEmptyTracks();
    void renameMorphPoseTracks(Guid128 target, std::string_view tagUid, std::string_view oldName, std::string_view newName);
    void removeMorphPoseTracks(Guid128 target, std::string_view tagUid, std::string_view poseName, u32 poseIdx);

    // High-level SceneStore Undo-aware authoring (preserves current playhead on Undo/Redo per Frame contract!)
    bool setEntityPsrKeysWithUndo(SceneStore& scene, EntityId id, f64 frame, InterpMode interp = InterpMode::CubicBezier);
    bool setEntitiesPsrKeysWithUndo(SceneStore& scene, std::span<const EntityId> ids, f64 frame, InterpMode interp = InterpMode::CubicBezier);
    bool setSingleChannelKeyWithUndo(SceneStore& scene, Guid128 target, AnimChannelKind ch, f64 frame, f64 value, std::string_view propertyPath = {});
    bool insertChannelKeyDeCasteljauWithUndo(SceneStore& scene, Guid128 target, AnimChannelKind ch, f64 frame, std::optional<f64> overrideVal = std::nullopt, std::string_view propertyPath = {});
    bool deleteSingleChannelKeyWithUndo(SceneStore& scene, Guid128 target, AnimChannelKind ch, f64 frame, std::string_view propertyPath = {});
    bool deleteEntityKeysAtFrameWithUndo(SceneStore& scene, EntityId id, f64 frame);

    static std::vector<anim::AxisKey> toAxisKeys(std::span<const Keyframe> keys);
    static std::vector<Keyframe>      fromAxisKeys(std::span<const anim::AxisKey> keys);

    // Evaluates all animated channels into SceneStore at `frame` (returns true if any entity/generator/material changed).
    // Optional `skipGuids` preserves explicit/manual transform overrides during history replay while still re-evaluating
    // unmodified animated entities at the current playhead.
    bool evaluateIntoScene(SceneStore& scene, f64 frame,
                           const std::unordered_set<Guid128, Guid128Hash>* skipGuids = nullptr);
    // Evaluates keyframed point deformation tracks onto CanonicalMesh / SplineCageData at `frame`
    bool evaluatePointDeforms(SceneStore& scene, std::vector<CanonicalMesh>& meshes, f64 frame, std::vector<u32>* outRebuiltMeshes = nullptr);

    void scrub(SceneStore& scene, f64 targetFrame, bool snapToInteger = true);
    // Advances fixed-60fps playback by `dtSec` and evaluates active tracks into SceneStore
    bool advancePlayback(SceneStore& scene, f64 dtSec);
    void stopPlayback() { timeline_.playing = false; resetPlaybackClock(); }
    void resetPlaybackClock() { playbackAccumSec_ = 0.0; lastAdvanceWrappedLoop_ = false; lastAdvanceSteppedFrame_ = false; lastAdvancePhysicsAction_ = 0u; }
    bool lastAdvanceWrappedLoop() const { return lastAdvanceWrappedLoop_; }
    bool lastAdvanceSteppedFrame() const { return lastAdvanceSteppedFrame_; }
    u8   lastAdvancePhysicsAction() const { return lastAdvancePhysicsAction_; }

    // Evaluates animated parent / entity world transform chain at `frame` read-only (preserving shear & reflection)
    Mat4d evaluateParentWorldMm(const SceneStore& scene, EntityId id, f64 frame) const;
    Mat4d evaluateEntityWorldMm(const SceneStore& scene, EntityId id, f64 frame) const;

    // Captures a GUID-keyed restorer for an unkeyed channel/property so Undo of the first keyframe restores authored values
    std::function<void(SceneStore&)> captureUnkeyedAuthoringRestorer(SceneStore& scene,
                                                                     Guid128 target,
                                                                     AnimChannelKind channel,
                                                                     std::string_view propertyPath = {}) const;

    // Samples 3D world motion path + keyframe marker world positions for viewport Motion Path helper
    bool sampleEntityMotionPath(const SceneStore& scene,
                                EntityId id,
                                u32 samples,
                                std::vector<Vec3d>& outWorldPts,
                                std::vector<Vec3d>& outKeyWorldPts,
                                std::vector<f64>* outKeyFrames = nullptr,
                                f64 mmToOutput = 0.001) const;

    // Navigation helpers for Timeline UI
    std::vector<f64> collectKeyFrames(Guid128 filterTarget = {}) const;
    std::vector<f64> collectKeyFrames(std::span<const Guid128> filterTargets) const;
    f64              findNextKeyFrame(f64 fromFrame, Guid128 filterTarget = {}) const;
    f64              findPrevKeyFrame(f64 fromFrame, Guid128 filterTarget = {}) const;
    f64              findNextKeyFrame(f64 fromFrame, std::span<const Guid128> filterTargets) const;
    f64              findPrevKeyFrame(f64 fromFrame, std::span<const Guid128> filterTargets) const;

    // Runtime provenance only: crease/UV aliases can split, merge and reorder
    // without changing authored point IDs. No duplicate positions are retained.
    struct PointDeformBinding {
        u32 meshIndex = kInvalidU32;
        size_t keyCount = 0;
        std::vector<u32> aliasToKey;
        std::vector<u32> publishedIndices;
        u64 geometryProvenanceId = 0;
        std::vector<u32> restAliasToKey;
        std::vector<u32> restIndices;
        bool visited = false;
    };

    const PointDeformBinding* findPointBinding(Guid128 target) const {
        auto it = pointBindings_.find(target);
        return (it != pointBindings_.end()) ? &it->second : nullptr;
    }

    void bindPointDeformAliases(Guid128 target,
                                u32 meshIndex,
                                size_t keyCount,
                                std::vector<u32> aliasToKey,
                                std::vector<u32> publishedIndices,
                                u64 provenanceId = 0) {
        PointDeformBinding binding{};
        binding.meshIndex            = meshIndex;
        binding.keyCount             = keyCount;
        binding.aliasToKey           = std::move(aliasToKey);
        binding.publishedIndices     = std::move(publishedIndices);
        binding.geometryProvenanceId = provenanceId;
        binding.restAliasToKey       = binding.aliasToKey;
        binding.restIndices          = binding.publishedIndices;
        binding.visited              = true;
        pointBindings_[target]       = std::move(binding);
    }

    using PointBindingMap = std::unordered_map<Guid128, PointDeformBinding, Guid128Hash>;
    const PointBindingMap& pointBindings() const { return pointBindings_; }
    PointBindingMap&       pointBindingsMut() { return pointBindings_; }

    // Per-entity track + frame fingerprint so unrelated-entity key edits do not
    // expire another entity's active manual pose override (C-73).
    u64 entityTrackFingerprint(Guid128 target, f64 frame) const;
    u64 entityTrackFingerprint(Guid128 target) const {
        return entityTrackFingerprint(target, timeline_.currentFrame);
    }

    static u64 trackSnapshotBytes(const std::vector<AnimationTrack>& tracks);

private:
    TimelineState                 timeline_{};
    std::vector<AnimationTrack>   tracks_;
    std::vector<PointDeformTrack> pointTracks_;
    PointBindingMap               pointBindings_;
    u64                           revision_ = 1;
    f64                           playbackAccumSec_ = 0.0;
    bool                          lastAdvanceWrappedLoop_ = false;
    bool                          lastAdvanceSteppedFrame_ = false;
    u8                            lastAdvancePhysicsAction_ = 0u; // 0=None, 1=ResetAtZero, 2=StepOne
};

} // namespace frame
