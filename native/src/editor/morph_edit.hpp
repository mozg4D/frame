#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "scene/morph_math.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::editor::morph_edit {

// =============================================================================
// Portable C++23 Morph Validation, Action Planning, Pose Sync & Skeleton Import (U6a)
// Shared identically across Desktop (Frame.exe) and WASM/PWA (frame-core.wasm).
// Canonical authoring unit is millimetres. Zero JSON, zero exceptions.
// =============================================================================

enum class Status : u32 {
    Ok              = 0,
    NoOp            = 1,
    InvalidArgument = 2,
    Unsupported     = 3,
    NotFound        = 4,
    Overflow        = 5,
};

inline const char* statusErrorCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:
    case Status::NoOp:            return "";
    case Status::InvalidArgument: return "INVALID_ARGUMENT";
    case Status::Unsupported:     return "UNSUPPORTED";
    case Status::NotFound:        return "NOT_FOUND";
    case Status::Overflow:        return "INVALID_ARGUMENT";
    }
    return "INVALID_ARGUMENT";
}

enum class Action : u32 {
    Create  = 0,
    Add     = 1,
    Capture = 2,
    Mode    = 3,
    Set     = 4,
    Solve   = 5,
    Key     = 6,
    Options = 7,
    Inspect = 8,
    Remove  = 9,
};

enum class EditSessionOp : u32 {
    None      = 0,
    EnterEdit = 1,
    ExitEdit  = 2,
};

struct RawDelta {
    std::string key;
    Vec3d       deltaMm{};
};

struct RawRegionInput {
    std::vector<std::string> controls;
    Vec3d                    centerMm{};
    Vec3d                    axis{0.0, 0.0, 1.0};
    f64                      angleDeg       = 0.0;
    bool                     hasPosition    = false;
    Vec3d                    positionMm{};
    bool                     hasScale       = false;
    Vec3d                    scale{1.0, 1.0, 1.0};
    bool                     referenceFrame = false;
};

struct RawGroupInput {
    std::vector<std::string>   controls;
    std::array<std::string, 3> axes{};
    bool                       hasCenter = false;
    Vec3d                      centerMm{};
};

struct MorphPoseSummary {
    std::string id;
    std::string name;
    f64         minVal = 0.0;
    f64         maxVal = 1.0;
    f64         weightPct = 0.0;
    std::vector<f64> keyPositions;
    std::vector<morph_math::MorphCurveMetaEntry> curveMeta;
};

struct MorphTagSnapshot {
    bool                          exists   = false;
    bool                          isSpline = false;
    u8                            mode     = 1u; // 0=Solve, 1=Modelling, 2=Edit
    std::string                   activeId;
    std::vector<MorphPoseSummary> poses;
};

struct MorphEditRequest {
    Action                                      action           = Action::Inspect;
    bool                                        supportedOwner   = true;
    bool                                        hasMode          = false;
    u8                                          reqMode          = 0u; // 0=Solve, 1=Modelling, 2=Edit
    bool                                        hasName          = false;
    std::string                                 name;
    bool                                        hasPoseToken     = false;
    std::string                                 poseToken;
    bool                                        hasMin           = false;
    f64                                         minVal           = 0.0;
    bool                                        hasMax           = false;
    f64                                         maxVal           = 1.0;
    bool                                        hasInterp        = false;
    morph_math::InterpKind                      interp           = morph_math::InterpKind::Arc;
    bool                                        hasNativeCurves  = false;
    bool                                        nativeCurves     = false;
    bool                                        hasRegions       = false;
    bool                                        hasDeltas        = false;
    bool                                        hasGroups        = false;
    std::vector<std::pair<std::string, f64>>    valueUpdates;
    std::vector<RawDelta>                       deltas;
    f64                                         frame = 100.;
    std::vector<RawRegionInput>                 regions;
    std::vector<RawGroupInput>                  groups;
};

struct KeyEdit {
    morph_math::MorphKey key;
    std::vector<u32> order; // Prior key indices, kInvalidU32 inserts key.
    std::vector<morph_math::MorphTransformGroup> groups;
};

struct MorphEditPlan {
    KeyEdit                              authored;
    EditSessionOp                       sessionOp       = EditSessionOp::None;
    u32                                 resolvedPoseIdx = kInvalidU32;
    f64                                 resolvedMin     = 0.0;
    f64                                 resolvedMax     = 1.0;
    std::vector<std::pair<u32, f64>>    resolvedWeights; // (poseIdx, weightPct)
};

bool parseMode(std::string_view raw, u8& out) noexcept;
bool parseInterp(std::string_view raw, morph_math::InterpKind& out) noexcept;

Status validateMorphLimits(f64 minVal, f64 maxVal, std::string* outError = nullptr) noexcept;

Status validateMorphDeltas(const std::unordered_set<std::string_view>& validKeys,
                           std::span<const RawDelta> deltas,
                           std::string* outError = nullptr);

Status validateMorphKeys(std::span<const morph_math::MorphKey> keys,
                         std::string* outError = nullptr);

// Point coordinates use the owner's units. Inputs from the authoring
// protocol are millimetres. Positions stay in the authored pose interval.
Status prepareKeyEdit(bool spline, const morph_math::PointMap& points, f64 unitsPerMm,
                      const MorphEditRequest& req, f64 min, f64 max, std::span<const f64> positions,
                      KeyEdit& out, std::string* error = nullptr);

// The caller owns the pending tracks. Their frame positions and horizontal
// tangents are percentages. MorphKey::q remains in the original pose units.
Status updatePoseTracks(f64 beforeMin, f64 beforeMax, f64 min, f64 max,
                        std::span<const f64> positions,
                        std::span<morph_math::MorphCurveMetaEntry> tracks,
                        const morph_math::MorphKey* inserted, std::string* error);

Status planMorphEdit(const MorphTagSnapshot& current,
                     const MorphEditRequest& req,
                     const std::unordered_set<std::string_view>* validKeys,
                     const morph_math::PointMap* points,
                     MorphEditPlan& out,
                     std::string* outError = nullptr);

// Exact C++23 port of PWA FrameMorph.syncTracks: folds edited 0..100 PoseCurveTracks
// back into MorphChannel::keys (referenceFrame single-point delta accumulation) and curveMeta.
bool syncMorphPoseTracks(const morph_math::ReferenceData& ref,
                         const morph_math::MorphModel& model,
                         u32 poseIdx,
                         std::span<const morph_math::PoseCurveTrack> editedTracks,
                         std::vector<morph_math::MorphKey>& outKeys,
                         std::vector<morph_math::MorphCurveMetaEntry>& outMeta,
                         std::string* outError = nullptr);

struct SkeletonTentKey {
    u32 poseIndex = 0u;
    f64 frame     = 0.0;
    f64 valuePct  = 0.0;
};

struct SkeletonTrackPlan {
    std::vector<std::string>     poseNames;
    std::vector<SkeletonTentKey> tentKeys;
    f64                          nextTimelineTotal = 120.0;
};

Status planSkeletonImportTracks(u32 poseCount,
                                std::span<const f64> frames,
                                std::string_view clipPrefix,
                                std::span<const std::string_view> existingNames,
                                bool clearExisting,
                                bool keyframeMode,
                                f64 currentTimelineTotal,
                                SkeletonTrackPlan& out,
                                std::string* outError = nullptr);

} // namespace frame::editor::morph_edit
