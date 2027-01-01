#include "editor/creation_edit.hpp"

#include "editor/position.hpp"
#include "geometry/patch_lod.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/unite_kernel.hpp"
#include "scene/lighting.hpp"
#include "io/file_policy.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_set>

namespace frame::editor::creation {
namespace {

using VK = fields::ValueKind;
using SV = std::string_view;

constexpr DefaultParamValue DNum(SV k, f64 v)  { return {k, VK::Number,  v,   false, {}}; }
constexpr DefaultParamValue DBool(SV k, bool v){ return {k, VK::Boolean, 0.0, v,     {}}; }
constexpr DefaultParamValue DStr(SV k, SV v)   { return {k, VK::String,  0.0, false, v}; }
constexpr DefaultParamValue DEnum(SV k, SV v)  { return {k, VK::Enum,    0.0, false, v}; }

constexpr DefaultParamValue kMeshDefaults[]        = { DNum("crease angle", 44.0) };
constexpr DefaultParamValue kCubeDefaults[]        = { DNum("size x", 100.0), DNum("size y", 100.0), DNum("size z", 100.0) };
constexpr DefaultParamValue kCylinderDefaults[]    = { DNum("diameter", 100.0), DNum("height", 100.0), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kTubeDefaults[]        = { DNum("outer diameter", 100.0), DNum("inner diameter", 50.0), DNum("height", 100.0), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kSphereDefaults[]      = { DNum("diameter", 100.0), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kCapsuleDefaults[]     = { DNum("diameter", 100.0), DNum("cylinder height", 100.0), DNum("total height", 200.0), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kNutDefaults[]         = { DEnum("type", "regular"), DEnum("size", "M6"), DNum("angle approximation", 20.0) };
constexpr DefaultParamValue kWasherDefaults[]      = { DEnum("type", "DIN 125"), DEnum("size", "M6"), DNum("angle approximation", 20.0) };
constexpr DefaultParamValue kBoltDefaults[]        = { DEnum("type", "DIN 912"), DEnum("size", "M6"), DNum("length", 20.0), DNum("angle approximation", 20.0) };
constexpr DefaultParamValue kSplineDefaults[]      = { DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kSquareDefaults[]      = { DNum("side 1", 100.0), DNum("side 2", 100.0) };
constexpr DefaultParamValue kCircleDefaults[]      = { DNum("diameter", 100.0), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kPolyhedronDefaults[]  = { DNum("faces", 6.0), DNum("diameter", 100.0) };
constexpr DefaultParamValue kTextDefaults[]        = { DStr("text", "Text"), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kHelixDefaults[]       = { DNum("start diameter", 20.0), DNum("end diameter", 20.0), DNum("pitch", 10.0), DNum("turns", 5.0), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kGearDefaults[]        = { DNum("teeth", 20.0), DNum("module", 2.0), DNum("bore diameter", 5.0), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kPulleyDefaults[]      = { DEnum("profile", "GT2"), DNum("teeth", 20.0), DNum("bore diameter", 5.0), DNum("angle approximation", 10.0) };
constexpr DefaultParamValue kSplinePatchDefaults[] = { DEnum("mode", "cad"), DNum("subdivision", 6.0), DBool("auto lod", true) };
constexpr DefaultParamValue kExtrudeDefaults[]     = {
    DNum("offset", 10.0), DBool("start cap", true), DBool("end cap", true),
    DNum("start fillet", 0.0), DEnum("start fillet type", "flat"),
    DNum("end fillet", 0.0), DEnum("end fillet type", "flat")
};
constexpr DefaultParamValue kLatheDefaults[]       = { DNum("angle", 360.0) };
constexpr DefaultParamValue kSweepDefaults[]       = { DEnum("movement", "tangent") };
constexpr DefaultParamValue kUniteDefaults[]       = { DNum("resolution", 512.0), DNum("smoothing", 0.0), DNum("optimize", 0.0), DBool("fast", true) };
constexpr DefaultParamValue kBooleanDefaults[]     = { DEnum("op", "subtract") };
constexpr DefaultParamValue kSymmetryDefaults[]    = { DBool("Morph symmetry", true), DBool("X", true), DBool("Y", false), DBool("Z", false) };
constexpr DefaultParamValue kClonerDefaults[]      = {
    DEnum("type", "matrix"), DNum("count", 5.0), DNum("radius", 100.0), DNum("angle", 360.0),
    DNum("count x", 3.0), DNum("count y", 3.0), DNum("count z", 3.0),
    DNum("spacing x", 100.0), DNum("spacing y", 100.0), DNum("spacing z", 100.0),
    DStr("object", "Drop object"), DNum("step", 100.0), DNum("offset", 0.0), DEnum("align", "parallel"),
    DNum("random position x", 0.0), DNum("random position y", 0.0), DNum("random position z", 0.0),
    DNum("random angle x", 0.0), DNum("random angle y", 0.0), DNum("random angle z", 0.0),
    DBool("uniform scale", true),
    DNum("random scale x", 0.0), DNum("random scale y", 0.0), DNum("random scale z", 0.0),
    DNum("seed", 1.0)
};
constexpr DefaultParamValue kInstanceDefaults[]    = { DStr("object", ""), DStr("file", "") };
constexpr DefaultParamValue kCarDefaults[]         = { DEnum("color preset", "blue"), DNum("crease angle", 44.0) };
constexpr DefaultParamValue kTreeDefaults[]        = {
    DEnum("type", "oak"), DEnum("detail", "procedural"),
    DNum("height", 10000.0), DNum("trunks", 1.0), DNum("spread", 86.0), DNum("conifer shape", 0.0),
    DNum("branching", 76.0), DNum("crookedness", 61.0), DNum("trunk thickness", 74.0), DNum("seed", 29.0),
    DNum("growth", 100.0), DNum("day of year", 172.0), DNum("twig thickness", 43.0),
    DNum("leaf density", 88.0), DNum("leaf slenderness", 40.0), DNum("crease angle", 44.0)
};
constexpr DefaultParamValue kHumanDefaults[]       = { DEnum("type", "man"), DEnum("pose", "stand"), DNum("crease angle", 44.0) };
constexpr DefaultParamValue kRenderDefaults[]      = {
    DNum("resolution x", 1920.0), DNum("resolution y", 1080.0), DNum("samples", 64.0),
    DEnum("renderer", "Path tracer"), DEnum("realtime", "on"), DBool("realtime during navigation", true),
    DEnum("environment", "default"), DStr("environment image", ""), DNum("fov", 45.0)
};
constexpr DefaultParamValue kTargetDefaults[]      = { DStr("object", "") };
constexpr DefaultParamValue kInfiniteDefaults[]    = { DNum("intensity", 100.0), DNum("temperature K", 6500.0), DNum("angular size", 30.0) };

constexpr TypeSpec kTypeSpecs[static_cast<size_t>(ObjectType::Count)] = {
    {ObjectType::Group,       EntityKind::Group,       "group",       "Group",              PivotPolicy::Identity,       kTypeCreatable},
    {ObjectType::Mesh,        EntityKind::Mesh,        "mesh",        "Polygon object",     PivotPolicy::BoundsCenter,   kTypeCreaseAngle},
    {ObjectType::Cube,        EntityKind::ParamSolid,  "cube",        "Cube",               PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSolid},
    {ObjectType::Cylinder,    EntityKind::ParamSolid,  "cylinder",    "Cylinder",           PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSolid},
    {ObjectType::Tube,        EntityKind::ParamSolid,  "tube",        "Tube",               PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSolid},
    {ObjectType::Sphere,      EntityKind::ParamSolid,  "sphere",      "Sphere",             PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSolid},
    {ObjectType::Capsule,     EntityKind::ParamSolid,  "capsule",     "Oil tank / Capsule", PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSolid},
    {ObjectType::Nut,         EntityKind::ParamSolid,  "nut",         "Nut",                PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSolid | kTypeDynamicHardware},
    {ObjectType::Washer,      EntityKind::ParamSolid,  "washer",      "Washer",             PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSolid | kTypeDynamicHardware},
    {ObjectType::Bolt,        EntityKind::ParamSolid,  "bolt",        "Bolt",               PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSolid | kTypeDynamicHardware},
    {ObjectType::Spline,      EntityKind::Spline,      "spline",      "Spline",             PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeCurve},
    {ObjectType::Square,      EntityKind::ParamSpline, "square",      "Square",             PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeCurve},
    {ObjectType::Circle,      EntityKind::ParamSpline, "circle",      "Circle",             PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeCurve},
    {ObjectType::Polyhedron,  EntityKind::ParamSpline, "polyhedron",  "Polyhedron",         PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeCurve},
    {ObjectType::Text,        EntityKind::ParamSpline, "text",        "Text",               PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeCurve},
    {ObjectType::Helix,       EntityKind::ParamSpline, "helix",       "Helix",              PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeCurve},
    {ObjectType::Gear,        EntityKind::ParamSpline, "gear",        "Gear",               PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeCurve},
    {ObjectType::Pulley,      EntityKind::ParamSpline, "pulley",      "Pulley",             PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeCurve},
    {ObjectType::SplinePatch, EntityKind::SplinePatch, "spline_patch","Spline patch",       PivotPolicy::BoundsCenter,   kTypeCreatable | kTypeSplineGenerator | kTypeGeneratorInputs | kTypeShapeOnlyInputs},
    {ObjectType::Extrude,     EntityKind::Extrude,     "extrude",     "Extrude",            PivotPolicy::BoundsMin,      kTypeCreatable | kTypeSplineGenerator | kTypeGeneratorInputs},
    {ObjectType::Lathe,       EntityKind::Lathe,       "lathe",       "Lathe",              PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeSplineGenerator | kTypeGeneratorInputs | kTypeShapeOnlyInputs},
    {ObjectType::Sweep,       EntityKind::Sweep,       "sweep",       "Sweep",              PivotPolicy::BoundsCenter,   kTypeCreatable | kTypeSplineGenerator | kTypeGeneratorInputs | kTypeShapeOnlyInputs},
    {ObjectType::Unite,       EntityKind::Unite,       "unite",       "Unite",              PivotPolicy::BoundsCenter,   kTypeCreatable | kTypeSplineGenerator | kTypeGeneratorInputs},
    {ObjectType::Boolean,     EntityKind::Boolean,     "boolean",     "Boolean",            PivotPolicy::BoundsCenter,   kTypeCreatable | kTypeSplineGenerator | kTypeGeneratorInputs},
    {ObjectType::Symmetry,    EntityKind::Symmetry,    "symmetry",    "Symmetry",           PivotPolicy::Identity,       kTypeCreatable | kTypeGeneratorInputs},
    {ObjectType::Cloner,      EntityKind::Cloner,      "cloner",      "Cloner",             PivotPolicy::Identity,       kTypeCreatable | kTypeGeneratorInputs | kTypeObjectRefField},
    {ObjectType::Instance,    EntityKind::Instance,    "instance",    "Instance",           PivotPolicy::Identity,       kTypeCreatable | kTypeObjectRefField},
    {ObjectType::Car,         EntityKind::StockAsset,  "car",         "Car",                PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeStockAsset | kTypeCreaseAngle},
    {ObjectType::Tree,        EntityKind::Plant,       "tree",        "Tree",               PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeDynamicPlant | kTypeCreaseAngle},
    {ObjectType::Human,       EntityKind::StockAsset,  "human",       "Human",              PivotPolicy::AuthoredOrigin, kTypeCreatable | kTypeStockAsset | kTypeCreaseAngle},
    {ObjectType::Render,      EntityKind::Camera,      "render",      "Camera",             PivotPolicy::Identity,       kTypeCreatable | kTypeCameraPlacement},
    {ObjectType::Target,      EntityKind::Target,      "target",      "Target",             PivotPolicy::Identity,       kTypeCreatable | kTypeObjectRefField},
    {ObjectType::Infinite,    EntityKind::Light,       "infinite",    "Infinite light",     PivotPolicy::Identity,       kTypeCreatable | kTypeLightPlacement},
};

hash::FrameValue makeFvNumber(f64 v) {
    hash::FrameValue fv;
    fv.kind = hash::FrameValue::Kind::Double;
    fv.dblVal = v;
    return fv;
}
hash::FrameValue makeFvBool(bool v) {
    hash::FrameValue fv;
    fv.kind = hash::FrameValue::Kind::Bool;
    fv.boolVal = v;
    return fv;
}
hash::FrameValue makeFvString(SV s) {
    hash::FrameValue fv;
    fv.kind = hash::FrameValue::Kind::String;
    fv.strVal = std::string(s);
    return fv;
}

void setObjectField(hash::FrameValue& obj, SV key, hash::FrameValue val) {
    for (auto& [k, v] : obj.objectVal) {
        if (k == key) {
            v = std::move(val);
            return;
        }
    }
    obj.objectVal.emplace_back(std::string(key), std::move(val));
}

bool fvNumericValue(const hash::FrameValue& v, f64& out) noexcept {
    if (v.kind == hash::FrameValue::Kind::Double) {
        out = v.dblVal;
        return true;
    }
    if (v.kind == hash::FrameValue::Kind::Int) {
        out = static_cast<f64>(v.intVal);
        return true;
    }
    return false;
}

bool fvKindsCompatible(const hash::FrameValue& a, const hash::FrameValue& b) noexcept {
    return (a.isNumber() && b.isNumber()) || a.kind == b.kind;
}

bool readNumber(const hash::FrameValue& obj, SV key, f64& out) {
    if (const auto* v = obj.findKey(key)) return fvNumericValue(*v, out);
    return false;
}
bool readString(const hash::FrameValue& obj, SV key, SV& out) {
    if (const auto* v = obj.findKey(key); v && v->kind == hash::FrameValue::Kind::String) {
        out = v->strVal;
        return true;
    }
    return false;
}

SplineShapeType hardwareShapeFor(ObjectType t) noexcept {
    if (t == ObjectType::Nut) return SplineShapeType::Nut;
    if (t == ObjectType::Washer) return SplineShapeType::Washer;
    return SplineShapeType::Bolt;
}

hash::FrameValue plantDefaultsObject(plants::PlantPreset preset) {
    const auto pp = plants::defaultPlantParams(preset, 0.001);
    hash::FrameValue obj;
    obj.kind = hash::FrameValue::Kind::Object;
    obj.objectVal.reserve(16);
    setObjectField(obj, "type",            makeFvString(plants::plantPresetId(pp.preset)));
    setObjectField(obj, "detail",          makeFvString(pp.detail));
    setObjectField(obj, "height",          makeFvNumber(pp.heightMm));
    setObjectField(obj, "trunks",          makeFvNumber(static_cast<f64>(pp.trunks)));
    setObjectField(obj, "spread",          makeFvNumber(pp.spread));
    setObjectField(obj, "conifer shape",   makeFvNumber(pp.coniferShape));
    setObjectField(obj, "branching",       makeFvNumber(pp.branching));
    setObjectField(obj, "crookedness",     makeFvNumber(pp.crookedness));
    setObjectField(obj, "trunk thickness", makeFvNumber(pp.trunkThickness));
    setObjectField(obj, "seed",            makeFvNumber(static_cast<f64>(pp.seed)));
    setObjectField(obj, "growth",          makeFvNumber(pp.growth));
    setObjectField(obj, "day of year",     makeFvNumber(pp.dayOfYear));
    setObjectField(obj, "twig thickness",  makeFvNumber(pp.twigThickness));
    setObjectField(obj, "leaf density",    makeFvNumber(pp.density));
    setObjectField(obj, "leaf slenderness",makeFvNumber(pp.leafSlenderness));
    setObjectField(obj, "crease angle",    makeFvNumber(pp.creaseAngleDeg));
    return obj;
}

plants::PlantParams plantParamsFromObject(const hash::FrameValue& obj) {
    SV typeStr = "oak";
    readString(obj, "type", typeStr);
    plants::PlantParams pp = plants::defaultPlantParams(plants::parsePlantPreset(typeStr), 0.001);
    SV detailStr;
    if (readString(obj, "detail", detailStr)) pp.detail = std::string(detailStr);
    f64 v = 0.0;
    if (readNumber(obj, "height", v))           pp.heightMm = v;
    if (readNumber(obj, "trunks", v))           pp.trunks = static_cast<u32>(v);
    if (readNumber(obj, "spread", v))           pp.spread = v;
    if (readNumber(obj, "conifer shape", v))    pp.coniferShape = v;
    if (readNumber(obj, "branching", v))        pp.branching = v;
    if (readNumber(obj, "crookedness", v))      pp.crookedness = v;
    if (readNumber(obj, "trunk thickness", v))  pp.trunkThickness = v;
    if (readNumber(obj, "seed", v))             pp.seed = static_cast<u32>(v);
    if (readNumber(obj, "growth", v))           pp.growth = v;
    if (readNumber(obj, "day of year", v))      pp.dayOfYear = v;
    if (readNumber(obj, "twig thickness", v))   pp.twigThickness = v;
    if (readNumber(obj, "leaf density", v))     pp.density = v;
    if (readNumber(obj, "leaf slenderness", v)) pp.leafSlenderness = v;
    if (readNumber(obj, "crease angle", v))     pp.creaseAngleDeg = v;
    return pp;
}

bool isFinitePackedFrame(const PackedFrame& pf) noexcept {
    for (f64 v : pf) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

Mat4d unpackFrame(const PackedFrame& pf) noexcept {
    Mat4d m = Mat4d::identity();
    m.m[0] = pf[0]; m.m[1] = pf[1]; m.m[2] = pf[2];
    m.m[4] = pf[3]; m.m[5] = pf[4]; m.m[6] = pf[5];
    m.m[8] = pf[6]; m.m[9] = pf[7]; m.m[10] = pf[8];
    m.m[12] = pf[9]; m.m[13] = pf[10]; m.m[14] = pf[11];
    return m;
}

PackedFrame packFrame(const Mat4d& m) noexcept {
    return {
        m.m[0], m.m[1], m.m[2],
        m.m[4], m.m[5], m.m[6],
        m.m[8], m.m[9], m.m[10],
        m.m[12], m.m[13], m.m[14]
    };
}

bool failParam(ParamValidationResult& out, ParamStatus st, std::string msg) {
    out.status = st;
    out.errorCode = paramStatusCode(st);
    out.errorMessage = std::move(msg);
    out.normalizedPatch = {};
    out.effectiveParams = {};
    out.hasHardware = false;
    return false;
}

} // namespace

ObjectType parseCanonicalType(std::string_view key) noexcept {
    for (const auto& spec : kTypeSpecs) {
        if (spec.key == key) return spec.type;
    }
    return ObjectType::Unknown;
}

const TypeSpec* typeSpec(ObjectType type) noexcept {
    const auto idx = static_cast<size_t>(type);
    if (idx >= static_cast<size_t>(ObjectType::Count)) return nullptr;
    return &kTypeSpecs[idx];
}

std::span<const TypeSpec> allTypeSpecs() noexcept {
    return kTypeSpecs;
}

bool hasPrimitivePivot(ObjectType type) noexcept {
    const auto* spec = typeSpec(type);
    return spec && spec->pivotPolicy == PivotPolicy::AuthoredOrigin;
}

PivotPolicy pivotPolicyFor(ObjectType type) noexcept {
    const auto* spec = typeSpec(type);
    return spec ? spec->pivotPolicy : PivotPolicy::Identity;
}

std::span<const DefaultParamValue> creationDefaultsForType(ObjectType type) noexcept {
    switch (type) {
    case ObjectType::Group:       return {};
    case ObjectType::Mesh:        return kMeshDefaults;
    case ObjectType::Cube:        return kCubeDefaults;
    case ObjectType::Cylinder:    return kCylinderDefaults;
    case ObjectType::Tube:        return kTubeDefaults;
    case ObjectType::Sphere:      return kSphereDefaults;
    case ObjectType::Capsule:     return kCapsuleDefaults;
    case ObjectType::Nut:         return kNutDefaults;
    case ObjectType::Washer:      return kWasherDefaults;
    case ObjectType::Bolt:        return kBoltDefaults;
    case ObjectType::Spline:      return kSplineDefaults;
    case ObjectType::Square:      return kSquareDefaults;
    case ObjectType::Circle:      return kCircleDefaults;
    case ObjectType::Polyhedron:  return kPolyhedronDefaults;
    case ObjectType::Text:        return kTextDefaults;
    case ObjectType::Helix:       return kHelixDefaults;
    case ObjectType::Gear:        return kGearDefaults;
    case ObjectType::Pulley:      return kPulleyDefaults;
    case ObjectType::SplinePatch: return kSplinePatchDefaults;
    case ObjectType::Extrude:     return kExtrudeDefaults;
    case ObjectType::Lathe:       return kLatheDefaults;
    case ObjectType::Sweep:       return kSweepDefaults;
    case ObjectType::Unite:       return kUniteDefaults;
    case ObjectType::Boolean:     return kBooleanDefaults;
    case ObjectType::Symmetry:    return kSymmetryDefaults;
    case ObjectType::Cloner:      return kClonerDefaults;
    case ObjectType::Instance:    return kInstanceDefaults;
    case ObjectType::Car:         return kCarDefaults;
    case ObjectType::Tree:        return kTreeDefaults;
    case ObjectType::Human:       return kHumanDefaults;
    case ObjectType::Render:      return kRenderDefaults;
    case ObjectType::Target:      return kTargetDefaults;
    case ObjectType::Infinite:    return kInfiniteDefaults;
    default:                      return {};
    }
}

hash::FrameValue defaultParamsObject(ObjectType type) {
    hash::FrameValue obj;
    obj.kind = hash::FrameValue::Kind::Object;
    const auto defs = creationDefaultsForType(type);
    obj.objectVal.reserve(defs.size());
    for (const auto& d : defs) {
        switch (d.kind) {
        case VK::Number:  obj.objectVal.emplace_back(std::string(d.key), makeFvNumber(d.numVal)); break;
        case VK::Boolean: obj.objectVal.emplace_back(std::string(d.key), makeFvBool(d.boolVal)); break;
        case VK::String:
        case VK::Enum:    obj.objectVal.emplace_back(std::string(d.key), makeFvString(d.strVal)); break;
        }
    }
    return obj;
}

bool isCanonicalParamKey(ObjectType type, std::string_view key) noexcept {
    const auto* spec = typeSpec(type);
    if (!spec) return false;
    if (key == "object" && (spec->flags & kTypeObjectRefField) != 0u) return true;
    return fields::findNativeParam(spec->key, key) != nullptr;
}

ParamStatus validateAndNormalizeParams(ObjectType type,
                                       const hash::FrameValue* baseParams,
                                       const hash::FrameValue& incomingPatch,
                                       ParamMode mode,
                                       const CapacityContext& cap,
                                       ParamValidationResult& out) {
    out = ParamValidationResult{};
    const auto* spec = typeSpec(type);
    if (!spec) {
        failParam(out, ParamStatus::UnsupportedType, "Unsupported object type");
        return out.status;
    }
    if (incomingPatch.kind != hash::FrameValue::Kind::Object &&
        incomingPatch.kind != hash::FrameValue::Kind::Null) {
        failParam(out, ParamStatus::InvalidArgument, "params must be an object");
        return out.status;
    }

    // Seed effective params from creation defaults + validated baseParams.
    hash::FrameValue effective = defaultParamsObject(type);
    if (baseParams && baseParams->kind == hash::FrameValue::Kind::Object) {
        for (const auto& [bk, bv] : baseParams->objectVal) {
            if (!isCanonicalParamKey(type, bk)) continue;
            const auto* existing = effective.findKey(bk);
            if (existing && !fvKindsCompatible(*existing, bv)) {
                if (incomingPatch.kind == hash::FrameValue::Kind::Object && incomingPatch.findKey(bk)) {
                    failParam(out, ParamStatus::TypeMismatch, "Invalid parameter " + bk);
                    return out.status;
                }
                continue;
            }
            if (bv.kind == hash::FrameValue::Kind::Int) {
                setObjectField(effective, bk, makeFvNumber(static_cast<f64>(bv.intVal)));
            } else {
                setObjectField(effective, bk, bv);
            }
        }
    }

    // On Tree creation with explicit species, start from that species' full authored defaults
    // (including Birch's seed=75, height=13000, leaf slenderness=65) before overlaying incoming keys.
    bool treePresetExpanded = false;
    SV prevTreeType = "oak";
    if (type == ObjectType::Tree) {
        readString(effective, "type", prevTreeType);
        if (mode == ParamMode::Create && incomingPatch.kind == hash::FrameValue::Kind::Object) {
            if (const auto* tv = incomingPatch.findKey("type")) {
                if (tv->kind != hash::FrameValue::Kind::String || !fields::validateParamStringUtf8(tv->strVal)) {
                    failParam(out, ParamStatus::InvalidString, "Invalid parameter type");
                    return out.status;
                }
                plants::PlantPreset preset = plants::PlantPreset::Oak;
                if (!plants::tryParsePlantPreset(tv->strVal, preset)) {
                    failParam(out, ParamStatus::InvalidEnum, "Invalid parameter type");
                    return out.status;
                }
                effective = plantDefaultsObject(preset);
                treePresetExpanded = true;
            }
        }
    }

    hash::FrameValue normalized;
    normalized.kind = hash::FrameValue::Kind::Object;
    if (treePresetExpanded) {
        // Expose preset-derived defaults on normalizedPatch for Create so callers applying
        // `{...n.params, ...normalizedPatch}` get the complete Birch/Pine/etc. preset.
        normalized = effective;
    }

    const bool isHardware = (spec->flags & kTypeDynamicHardware) != 0u;
    bool hwTouched = false;
    std::optional<SV> explicitHwType, explicitHwSize;
    std::optional<f64> explicitHwLen;

    bool hasExplicitInstObj = false, hasExplicitInstFile = false;
    SV instObjVal{}, instFileVal{};

    if (incomingPatch.kind == hash::FrameValue::Kind::Object) {
        for (const auto& [key, val] : incomingPatch.objectVal) {
            if (type == ObjectType::Render && key == "rays per pixel") {
                f64 rpp = 0.0;
                if (!fvNumericValue(val, rpp) || !std::isfinite(rpp)) {
                    failParam(out, ParamStatus::InvalidArgument, "Invalid Camera parameter rays per pixel");
                    return out.status;
                }
                continue; // Retired finite Camera parameter stripped cleanly.
            }

            if (key == "object" && (spec->flags & kTypeObjectRefField) != 0u) {
                if (val.kind != hash::FrameValue::Kind::String || !fields::validateParamStringUtf8(val.strVal)) {
                    failParam(out, ParamStatus::InvalidString, "Invalid parameter object");
                    return out.status;
                }
                if (type == ObjectType::Instance) {
                    hasExplicitInstObj = true;
                    instObjVal = val.strVal;
                }
                setObjectField(normalized, key, val);
                setObjectField(effective, key, val);
                continue;
            }

            const auto* pSpec = fields::findNativeParam(spec->key, key);
            if (!pSpec) {
                failParam(out, ParamStatus::UnknownParam,
                          "Unknown " + std::string(spec->key) + " parameter: " + key);
                return out.status;
            }

            hash::FrameValue storedVal = val;
            if (pSpec->kind == VK::Number) {
                f64 numVal = 0.0;
                if (!fvNumericValue(val, numVal)) {
                    failParam(out, ParamStatus::TypeMismatch, "Invalid parameter " + key);
                    return out.status;
                }
                const auto ns = fields::validateNumericValue(
                    (pSpec->flags & fields::kFieldHasMin) != 0u, pSpec->minVal,
                    (pSpec->flags & fields::kFieldHasMax) != 0u, pSpec->maxVal,
                    (pSpec->flags & fields::kFieldIsInteger) != 0u, numVal);
                if (ns != fields::FieldStatus::Ok) {
                    const ParamStatus ps = (ns == fields::FieldStatus::NotInteger) ? ParamStatus::NotInteger
                                         : (ns == fields::FieldStatus::OutOfRange) ? ParamStatus::OutOfRange
                                                                                   : ParamStatus::InvalidArgument;
                    const std::string prefix = (ns == fields::FieldStatus::TypeMismatch)
                        ? "Invalid parameter " : "Parameter outside declared range: ";
                    failParam(out, ps, prefix + key);
                    return out.status;
                }
                storedVal = makeFvNumber(numVal);
                if (type == ObjectType::Bolt && key == "length") {
                    hwTouched = true;
                    explicitHwLen = numVal;
                }
            } else if (pSpec->kind == VK::Boolean) {
                if (val.kind != hash::FrameValue::Kind::Bool) {
                    failParam(out, ParamStatus::TypeMismatch, "Invalid parameter " + key);
                    return out.status;
                }
            } else if (pSpec->kind == VK::String) {
                if (val.kind != hash::FrameValue::Kind::String || !fields::validateParamStringUtf8(val.strVal)) {
                    failParam(out, ParamStatus::InvalidString, "Invalid parameter " + key);
                    return out.status;
                }
                if (type == ObjectType::Instance && key == "file") {
                    if (!val.strVal.empty() && !io::policy::isSupportedModelExtension(val.strVal)) {
                        failParam(out, ParamStatus::InvalidArgument, "Unsupported instance file");
                        return out.status;
                    }
                    hasExplicitInstFile = true;
                    instFileVal = val.strVal;
                }
            } else if (pSpec->kind == VK::Enum) {
                if (val.kind != hash::FrameValue::Kind::String || !fields::validateParamStringUtf8(val.strVal)) {
                    failParam(out, ParamStatus::TypeMismatch, "Invalid parameter " + key);
                    return out.status;
                }
                const bool dynHw = (pSpec->flags & (fields::kFieldDynNutType | fields::kFieldDynWasherType |
                                                    fields::kFieldDynBoltType | fields::kFieldDynHwSize)) != 0u;
                if (dynHw) {
                    hwTouched = true;
                    if (key == "type") explicitHwType = val.strVal;
                    else if (key == "size") explicitHwSize = val.strVal;
                } else {
                    std::vector<std::string> choices;
                    if (fields::resolveParamChoices(spec->key, *pSpec, "", choices)) {
                        const bool found = std::any_of(choices.begin(), choices.end(),
                                                       [&](const std::string& c) { return c == val.strVal; });
                        if (!found) {
                            failParam(out, ParamStatus::InvalidEnum, "Invalid parameter " + key);
                            return out.status;
                        }
                    }
                }
            }

            setObjectField(normalized, key, storedVal);
            setObjectField(effective, key, std::move(storedVal));
        }
    }

    // Domain-specific cross-field invariants & normalization.
    if (type == ObjectType::Tube) {
        f64 outer = 100.0, inner = 50.0, height = 100.0;
        readNumber(effective, "outer diameter", outer);
        readNumber(effective, "inner diameter", inner);
        readNumber(effective, "height", height);
        if (!(outer > 0.0) || !(inner > 0.0) || !(inner < outer) || !(height >= 0.0)) {
            failParam(out, ParamStatus::TubeInverted,
                      "Tube requires 0 < inner diameter < outer diameter and height >= 0");
            return out.status;
        }
    } else if (isHardware) {
        const SplineShapeType shape = hardwareShapeFor(type);
        SV curType{}, curSize{};
        f64 curLen = 20.0;
        readString(effective, "type", curType);
        readString(effective, "size", curSize);
        if (type == ObjectType::Bolt) readNumber(effective, "length", curLen);
        const bool retainAuthoredType = mode == ParamMode::Update && !explicitHwType;
        auto choice = parametric::selectHardware(shape, curType, curSize, curLen, retainAuthoredType);
        if (explicitHwType && *explicitHwType != choice.type) {
            failParam(out, ParamStatus::HardwareInvalidType, "Type is not listed in this hardware catalogue");
            return out.status;
        }
        if (explicitHwSize && *explicitHwSize != choice.size) {
            failParam(out, ParamStatus::HardwareInvalidSize, "Size is not listed in this hardware catalogue");
            return out.status;
        }
        if (type == ObjectType::Bolt && explicitHwLen &&
            (choice.lengths.empty() || *explicitHwLen != choice.lengthMm)) {
            failParam(out, ParamStatus::HardwareInvalidLen, "Length is not listed in this hardware catalogue");
            return out.status;
        }
        setObjectField(effective, "type", makeFvString(choice.type));
        setObjectField(effective, "size", makeFvString(choice.size));
        if (type == ObjectType::Bolt) setObjectField(effective, "length", makeFvNumber(choice.lengthMm));
        if (hwTouched || mode == ParamMode::Catalogue) {
            setObjectField(normalized, "size", makeFvString(choice.size));
            if (type == ObjectType::Bolt) setObjectField(normalized, "length", makeFvNumber(choice.lengthMm));
        }
        out.hardware = std::move(choice);
        out.hasHardware = true;
    } else if (type == ObjectType::Instance) {
        if (hasExplicitInstObj && hasExplicitInstFile && !instObjVal.empty() && !instFileVal.empty()) {
            failParam(out, ParamStatus::InstanceConflict, "Choose either Object or File");
            return out.status;
        }
        if (hasExplicitInstObj && !instObjVal.empty() && !hasExplicitInstFile) {
            setObjectField(normalized, "file", makeFvString(""));
            setObjectField(effective, "file", makeFvString(""));
        } else if (hasExplicitInstFile && !instFileVal.empty() && !hasExplicitInstObj) {
            setObjectField(normalized, "object", makeFvString(""));
            setObjectField(effective, "object", makeFvString(""));
        }
    } else if (type == ObjectType::Tree) {
        if (mode == ParamMode::Update) {
            SV nextTreeType = prevTreeType;
            readString(effective, "type", nextTreeType);
            if (nextTreeType != prevTreeType) {
                // Species switch on existing Tree: apply new species defaults while preserving
                // user-authored seed, growth, day of year, twig thickness, leaf density, crease angle.
                plants::PlantPreset preset = plants::PlantPreset::Oak;
                if (plants::tryParsePlantPreset(nextTreeType, preset)) {
                    hash::FrameValue merged = plantDefaultsObject(preset);
                    static constexpr SV kPreservedKeys[] = {
                        "seed", "growth", "day of year", "twig thickness", "leaf density", "crease angle"
                    };
                    for (SV pk : kPreservedKeys) {
                        if (const auto* bv = effective.findKey(pk)) setObjectField(merged, pk, *bv);
                    }
                    // Overlay explicit incoming fields on top.
                    hash::FrameValue patchOut;
                    patchOut.kind = hash::FrameValue::Kind::Object;
                    static constexpr SV kPresetKeys[] = {
                        "height", "trunks", "spread", "conifer shape", "branching",
                        "crookedness", "trunk thickness", "leaf slenderness"
                    };
                    for (SV pk : kPresetKeys) {
                        if (const auto* pv = merged.findKey(pk)) setObjectField(patchOut, pk, *pv);
                    }
                    for (const auto& [k, v] : normalized.objectVal) {
                        setObjectField(patchOut, k, v);
                        setObjectField(merged, k, v);
                    }
                    normalized = std::move(patchOut);
                    effective = std::move(merged);
                }
            }
        }
        const auto pp = plantParamsFromObject(effective);
        if (!plants::plantExpansionFits(pp)) {
            failParam(out, ParamStatus::PlantExceedsBudget,
                      "Plant exceeds geometry precision or memory capacity");
            return out.status;
        }
    } else if (type == ObjectType::SplinePatch) {
        SV modeStr = "cad";
        readString(effective, "mode", modeStr);
        if (modeStr == "organic") {
            f64 subdiv = 6.0;
            readNumber(effective, "subdivision", subdiv);
            if (!patch_lod::validSubdivision(subdiv)) {
                failParam(out, ParamStatus::PatchExceedsBudget,
                          "Organic subdivision exceeds index or memory capacity");
                return out.status;
            }
            if (cap.hasPatch && !patch_lod::organicFits(
                    static_cast<u32>(subdiv), cap.patchCells, cap.patchEdges, cap.patchVertices, cap.patchHasUv)) {
                failParam(out, ParamStatus::PatchExceedsBudget,
                          "Organic subdivision exceeds index or memory capacity");
                return out.status;
            }
        }
    } else if (type == ObjectType::Unite) {
        f64 res = 512.0;
        readNumber(effective, "resolution", res);
        if (!unite_kernel::valid_resolution(res)) {
            failParam(out, ParamStatus::UniteExceedsBudget,
                      "Unite exceeds grid precision or memory capacity");
            return out.status;
        }
        if (cap.hasUnite && !unite_kernel::grid_fits(
                static_cast<u32>(res), cap.uniteDx, cap.uniteDy, cap.uniteDz, cap.uniteBindingBytes)) {
            failParam(out, ParamStatus::UniteExceedsBudget,
                      "Unite exceeds grid precision or memory capacity");
            return out.status;
        }
    }

    out.status = ParamStatus::Ok;
    out.errorCode = nullptr;
    out.errorMessage.clear();
    out.normalizedPatch = std::move(normalized);
    out.effectiveParams = std::move(effective);
    return ParamStatus::Ok;
}

std::string dynamicAutoName(ObjectType type, const hash::FrameValue& params) {
    if (type == ObjectType::Nut || type == ObjectType::Washer || type == ObjectType::Bolt) {
        parametric::ParamSolidDesc ps{};
        ps.shape = hardwareShapeFor(type);
        SV tStr{}, sStr{};
        f64 lenMm = 20.0;
        if (readString(params, "type", tStr)) ps.hardwareType = std::string(tStr);
        if (readString(params, "size", sStr)) ps.hardwareSize = std::string(sStr);
        if (type == ObjectType::Bolt && readNumber(params, "length", lenMm)) {
            ps.boltLength = lenMm * 0.001;
            ps.exactBoltLength.record(lenMm, ps.boltLength);
        }
        return parametric::hardwareAutoName(ps);
    }
    if (type == ObjectType::Tree) {
        SV tStr = "oak";
        readString(params, "type", tStr);
        return plants::plantPresetDisplayName(plants::parsePlantPreset(tStr));
    }
    return {};
}

ParamStatus resolveCreateName(ObjectType type,
                              std::optional<std::string_view> explicitName,
                              const hash::FrameValue& finalParams,
                              bool hasInstanceSource,
                              std::string_view instanceSourceName,
                              std::string& outName) {
    const auto* spec = typeSpec(type);
    if (!spec) return ParamStatus::UnsupportedType;
    if (explicitName.has_value()) {
        if (!fields::validateNativeNameUtf8(*explicitName)) return ParamStatus::InvalidName;
        outName.assign(explicitName->data(), explicitName->size());
        return ParamStatus::Ok;
    }
    if (type == ObjectType::Instance && hasInstanceSource) {
        outName.assign(instanceSourceName.data(), instanceSourceName.size());
        return ParamStatus::Ok;
    }
    const std::string dyn = dynamicAutoName(type, finalParams);
    outName = !dyn.empty() ? dyn : std::string(spec->defaultName);
    return ParamStatus::Ok;
}

std::optional<std::string> resolveUpdateAutoName(ObjectType type,
                                                 std::string_view currentName,
                                                 bool hasExplicitName,
                                                 const hash::FrameValue& beforeParams,
                                                 const hash::FrameValue& afterParams) {
    if (hasExplicitName) return std::nullopt;
    const std::string prior = dynamicAutoName(type, beforeParams);
    const std::string next  = dynamicAutoName(type, afterParams);
    if (!prior.empty() && !next.empty() && currentName == prior && next != prior) {
        return next;
    }
    return std::nullopt;
}

bool planCreationPlacement(const PlacementInput& in, PlacementResult& out) noexcept {
    out = PlacementResult{};
    const auto* spec = typeSpec(in.type);
    if (!spec) return false;
    out.pivotPolicy = spec->pivotPolicy;

    auto resolveInParent = [&](const Mat4d& worldTarget, Mat4d& outLocal) -> bool {
        if (!in.hasParent || in.parentIsCloner) {
            outLocal = worldTarget;
            return isFinitePackedFrame(packFrame(outLocal));
        }
        if (!isFinitePackedFrame(in.parentWorldMm)) return false;
        Mat4d invParent{};
        if (!Mat4d::tryInverseAffine(unpackFrame(in.parentWorldMm), invParent)) return false;
        outLocal = Mat4d::mulAffine(invParent, worldTarget);
        return isFinitePackedFrame(packFrame(outLocal));
    };

    if ((spec->flags & kTypeCurve) != 0u) {
        if (in.viewKind != ViewKind::Perspective && in.viewKind != ViewKind::Top &&
            in.viewKind != ViewKind::Front && in.viewKind != ViewKind::Right) return false;
        Mat4d drawPlane{};
        const Mat4d* planePtr = nullptr;
        if (in.hasDrawingPlane) {
            if (!isFinitePackedFrame(in.sourceOrPlaneOrCamMm)) return false;
            drawPlane = unpackFrame(in.sourceOrPlaneOrCamMm);
            planePtr = &drawPlane;
        }
        editor::SplinePlacement sp{};
        if (!editor::placeSpline(in.viewKind, sp, planePtr)) return false;
        out.localMm = packFrame(sp.local);
        out.pivotMm = packFrame(sp.pivot);
        out.hasExplicitPivot = (in.viewKind == ViewKind::Perspective);
        return isFinitePackedFrame(out.localMm) && isFinitePackedFrame(out.pivotMm);
    }

    if (in.type == ObjectType::Instance && in.hasBoundSource) {
        if (!isFinitePackedFrame(in.sourceOrPlaneOrCamMm) || !isFinitePackedFrame(in.sourcePivotMm)) {
            return false;
        }
        const Mat4d worldTarget = Mat4d::mulAffine(unpackFrame(in.sourceOrPlaneOrCamMm),
                                                   unpackFrame(in.sourcePivotMm));
        Mat4d local{};
        if (!resolveInParent(worldTarget, local)) return false;
        out.localMm = packFrame(local);
        out.pivotMm = kIdentityPackedFrame;
        out.hasExplicitPivot = false;
        return true;
    }

    if ((spec->flags & kTypeLightPlacement) != 0u) {
        const Mat4d worldLight = infiniteLightFrame(in.existingDirLights);
        Mat4d local{};
        if (!resolveInParent(worldLight, local)) return false;
        out.localMm = packFrame(local);
        out.pivotMm = kIdentityPackedFrame;
        out.hasExplicitPivot = false;
        return true;
    }

    if ((spec->flags & kTypeCameraPlacement) != 0u) {
        if (!isFinitePackedFrame(in.sourceOrPlaneOrCamMm)) return false;
        const Mat4d worldCam = unpackFrame(in.sourceOrPlaneOrCamMm);
        Mat4d local{};
        if (!resolveInParent(worldCam, local)) return false;
        out.localMm = packFrame(local);
        out.pivotMm = kIdentityPackedFrame;
        out.hasExplicitPivot = false;
        return true;
    }

    // Default: ParentOrigin (solids, assets, groups, targets, generators, unbound instances).
    out.localMm = kIdentityPackedFrame;
    out.pivotMm = kIdentityPackedFrame;
    out.hasExplicitPivot = false;
    return true;
}

ParamStatus validateCreateInputs(ObjectType type, std::span<const CreateInputRow> inputs) {
    const auto* spec = typeSpec(type);
    if (!spec) return ParamStatus::UnsupportedType;
    if (inputs.empty()) return ParamStatus::Ok;
    if ((spec->flags & kTypeGeneratorInputs) == 0u) return ParamStatus::NonGeneratorInputs;

    const bool shapeOnly = (spec->flags & kTypeShapeOnlyInputs) != 0u;
    if (inputs.size() <= 8u) {
        for (size_t i = 0; i < inputs.size(); ++i) {
            if (!inputs[i].alive || inputs[i].slot == kInvalidU32) return ParamStatus::InvalidInputs;
            for (size_t j = 0; j < i; ++j) {
                if (inputs[j].slot == inputs[i].slot) return ParamStatus::DuplicateInput;
            }
            if (shapeOnly && !inputs[i].acceptsShape) return ParamStatus::InvalidShapeInput;
        }
    } else {
        std::unordered_set<u32> seen;
        seen.reserve(inputs.size());
        for (const auto& row : inputs) {
            if (!row.alive || row.slot == kInvalidU32) return ParamStatus::InvalidInputs;
            if (!seen.insert(row.slot).second) return ParamStatus::DuplicateInput;
            if (shapeOnly && !row.acceptsShape) return ParamStatus::InvalidShapeInput;
        }
    }
    return ParamStatus::Ok;
}

bool instanceAllowedUnderAncestor(ObjectType nearestNonGroupAncestor,
                                  bool instanceAcceptsShape) noexcept {
    const auto* spec = typeSpec(nearestNonGroupAncestor);
    if (!spec) return true;
    return (spec->flags & kTypeShapeOnlyInputs) == 0u || instanceAcceptsShape;
}

const char* paramStatusCode(ParamStatus status) noexcept {
    switch (status) {
    case ParamStatus::Ok:                 return nullptr;
    case ParamStatus::UnsupportedType:    return "UNSUPPORTED";
    case ParamStatus::InvalidInputs:      return "NOT_FOUND";
    default:                              return "INVALID_ARGUMENT";
    }
}

const char* paramStatusMessage(ParamStatus status) noexcept {
    switch (status) {
    case ParamStatus::Ok:                  return "";
    case ParamStatus::UnsupportedType:     return "Unsupported object type";
    case ParamStatus::InvalidArgument:     return "Invalid parameter";
    case ParamStatus::UnknownParam:        return "Unknown parameter";
    case ParamStatus::TypeMismatch:        return "Invalid parameter type";
    case ParamStatus::OutOfRange:          return "Parameter outside declared range";
    case ParamStatus::NotInteger:          return "Parameter must be an integer";
    case ParamStatus::InvalidEnum:         return "Invalid parameter choice";
    case ParamStatus::InvalidString:       return "Invalid parameter string";
    case ParamStatus::HardwareInvalidType: return "Type is not listed in this hardware catalogue";
    case ParamStatus::HardwareInvalidSize: return "Size is not listed in this hardware catalogue";
    case ParamStatus::HardwareInvalidLen:  return "Length is not listed in this hardware catalogue";
    case ParamStatus::TubeInverted:        return "Tube requires 0 < inner diameter < outer diameter";
    case ParamStatus::InstanceConflict:    return "Choose either Object or File";
    case ParamStatus::PlantExceedsBudget:  return "Plant exceeds geometry precision or memory capacity";
    case ParamStatus::UniteExceedsBudget:  return "Unite exceeds grid precision or memory capacity";
    case ParamStatus::PatchExceedsBudget:  return "Organic subdivision exceeds index or memory capacity";
    case ParamStatus::InvalidName:         return "Invalid native name";
    case ParamStatus::InvalidInputs:       return "Input entity not alive";
    case ParamStatus::DuplicateInput:      return "Duplicate generator input";
    case ParamStatus::NonGeneratorInputs:  return "inputs require a generator";
    case ParamStatus::InvalidShapeInput:   return "Generator inputs must contain native splines, spline Instances or groups";
    case ParamStatus::InvalidFrame:        return "Invalid creation frame";
    }
    return "Invalid parameter";
}

} // namespace frame::editor::creation
