#pragma once

#include "core/frame_value.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "editor/fields_contract.hpp"
#include "geometry/frame_parametric.hpp"
#include "scene/entity_kind.hpp"
#include "scene/scene_frame.hpp"
#include "scene/viewport_camera.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor::creation {

inline constexpr PackedFrame kIdentityPackedFrame{
    1.0, 0.0, 0.0,
    0.0, 1.0, 0.0,
    0.0, 0.0, 1.0,
    0.0, 0.0, 0.0
};

// Authoritative 33-type canonical object catalog (matching index.html `definitions`
// and `fields_contract.cpp` `kTypeCatalog`).
enum class ObjectType : u8 {
    Group = 0,
    Mesh,
    Cube,
    Cylinder,
    Tube,
    Sphere,
    Capsule,
    Nut,
    Washer,
    Bolt,
    Spline,
    Square,
    Circle,
    Polyhedron,
    Text,
    Helix,
    Gear,
    Pulley,
    SplinePatch,
    Extrude,
    Lathe,
    Sweep,
    Unite,
    Boolean,
    Symmetry,
    Cloner,
    Instance,
    Car,
    Tree,
    Human,
    Render,
    Target,
    Infinite,
    Count,
    Unknown = 0xFFu,
};

enum TypeFlags : u32 {
    kTypeNone             = 0u,
    kTypeCreatable        = 1u << 0,
    kTypeSolid            = 1u << 1,
    kTypeCurve            = 1u << 2,
    kTypeSplineGenerator  = 1u << 3,
    kTypeGeneratorInputs  = 1u << 4,
    kTypeShapeOnlyInputs  = 1u << 5,
    kTypeDynamicHardware  = 1u << 6,
    kTypeDynamicPlant     = 1u << 7,
    kTypeStockAsset       = 1u << 8,
    kTypeCreaseAngle      = 1u << 9,
    kTypeObjectRefField   = 1u << 10,
    kTypeCameraPlacement  = 1u << 11,
    kTypeLightPlacement   = 1u << 12,
};

enum class PivotPolicy : u8 {
    AuthoredOrigin = 0, // [0, 0, 0] primitivePivot (20 canonical types)
    Identity       = 1, // Group, Target, Symmetry, Instance, Cloner, Infinite, Render
    BoundsMin      = 2, // Extrude
    BoundsCenter   = 3, // Mesh, SplinePatch, Sweep, Boolean, Unite
};

struct TypeSpec {
    ObjectType       type        = ObjectType::Unknown;
    EntityKind       kind        = EntityKind::Unknown;
    std::string_view key;
    std::string_view defaultName;
    PivotPolicy      pivotPolicy = PivotPolicy::Identity;
    u32              flags       = kTypeNone;
};

struct DefaultParamValue {
    std::string_view  key;
    fields::ValueKind kind    = fields::ValueKind::Number;
    f64               numVal  = 0.0;
    bool              boolVal = false;
    std::string_view  strVal;
};

enum class ParamStatus : u32 {
    Ok                 = 0u,
    UnsupportedType    = 1u,
    InvalidArgument    = 2u,
    UnknownParam       = 3u,
    TypeMismatch       = 4u,
    OutOfRange         = 5u,
    NotInteger         = 6u,
    InvalidEnum        = 7u,
    InvalidString      = 8u,
    HardwareInvalidType= 9u,
    HardwareInvalidSize= 10u,
    HardwareInvalidLen = 11u,
    TubeInverted       = 12u,
    InstanceConflict   = 13u,
    PlantExceedsBudget = 14u,
    UniteExceedsBudget = 15u,
    PatchExceedsBudget = 16u,
    InvalidName        = 17u,
    InvalidInputs      = 18u,
    DuplicateInput     = 19u,
    NonGeneratorInputs = 20u,
    InvalidShapeInput  = 21u,
    InvalidFrame       = 22u,
};

enum class ParamMode : u32 {
    Create    = 0u,
    Update    = 1u,
    Catalogue = 2u,
};

struct CapacityContext {
    bool hasPatch          = false;
    u32  patchCells        = 1u;
    u32  patchEdges        = 4u;
    u32  patchVertices     = 4u;
    bool patchHasUv        = false;

    bool hasUnite          = false;
    f64  uniteDx           = 0.0;
    f64  uniteDy           = 0.0;
    f64  uniteDz           = 0.0;
    u32  uniteBindingBytes = UINT32_MAX;
};

struct ParamValidationResult {
    ParamStatus                  status = ParamStatus::Ok;
    const char*                  errorCode = nullptr;
    std::string                  errorMessage;
    hash::FrameValue             normalizedPatch;
    hash::FrameValue             effectiveParams;
    parametric::HardwareSelection hardware;
    bool                         hasHardware = false;
};

struct PlacementInput {
    ObjectType  type                 = ObjectType::Group;
    bool        hasParent            = false;
    bool        parentIsCloner       = false;
    bool        hasBoundSource       = false;
    bool        hasDrawingPlane      = false;
    ViewKind    viewKind             = ViewKind::Perspective;
    u32         existingDirLights    = 0u;
    PackedFrame parentWorldMm        = kIdentityPackedFrame;
    PackedFrame sourceOrPlaneOrCamMm = kIdentityPackedFrame;
    PackedFrame sourcePivotMm        = kIdentityPackedFrame;
};

struct PlacementResult {
    PackedFrame localMm          = kIdentityPackedFrame;
    PackedFrame pivotMm          = kIdentityPackedFrame;
    bool        hasExplicitPivot = false;
    PivotPolicy pivotPolicy      = PivotPolicy::Identity;
};

struct CreateInputRow {
    u32  slot         = kInvalidU32;
    bool alive        = true;
    bool acceptsShape = false;
};

// Catalog queries (zero allocations).
ObjectType                        parseCanonicalType(std::string_view key) noexcept;
const TypeSpec*                   typeSpec(ObjectType type) noexcept;
std::span<const TypeSpec>         allTypeSpecs() noexcept;
bool                              hasPrimitivePivot(ObjectType type) noexcept;
PivotPolicy                       pivotPolicyFor(ObjectType type) noexcept;
std::span<const DefaultParamValue> creationDefaultsForType(ObjectType type) noexcept;
hash::FrameValue                  defaultParamsObject(ObjectType type);
bool                              isCanonicalParamKey(ObjectType type, std::string_view key) noexcept;

// Canonical parameter validation, normalization, dependent clamping & capacity preflight.
ParamStatus validateAndNormalizeParams(ObjectType type,
                                       const hash::FrameValue* baseParams,
                                       const hash::FrameValue& incomingPatch,
                                       ParamMode mode,
                                       const CapacityContext& cap,
                                       ParamValidationResult& out);

// Authoritative auto-naming (Nut/Washer/Bolt via DIN catalogue, Tree via plant preset).
std::string dynamicAutoName(ObjectType type, const hash::FrameValue& params);

ParamStatus resolveCreateName(ObjectType type,
                              std::optional<std::string_view> explicitName,
                              const hash::FrameValue& finalParams,
                              bool hasInstanceSource,
                              std::string_view instanceSourceName,
                              std::string& outName);

std::optional<std::string> resolveUpdateAutoName(ObjectType type,
                                                 std::string_view currentName,
                                                 bool hasExplicitName,
                                                 const hash::FrameValue& beforeParams,
                                                 const hash::FrameValue& afterParams);

// Canonical creation local frame & pivot placement in millimetres using balanced tryInverseAffine.
bool planCreationPlacement(const PlacementInput& in, PlacementResult& out) noexcept;

// Canonical input eligibility for scene.create & Instance ancestor checks.
ParamStatus validateCreateInputs(ObjectType type, std::span<const CreateInputRow> inputs);
bool        instanceAllowedUnderAncestor(ObjectType nearestNonGroupAncestor,
                                         bool instanceAcceptsShape) noexcept;

const char* paramStatusCode(ParamStatus status) noexcept;
const char* paramStatusMessage(ParamStatus status) noexcept;

} // namespace frame::editor::creation
