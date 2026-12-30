#include "editor/fields_contract.hpp"

#include "core/pure_math.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/spline_primitives.hpp"
#include "geometry/unite_kernel.hpp"
#include "scene/lighting.hpp"
#include "scene/cloner.hpp"

#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace frame::editor::fields {
namespace {

using SV = std::string_view;

bool isSafeIntegerDouble(f64 v) {
    return std::isfinite(v) && std::trunc(v) == v && v >= -9007199254740991.0 && v <= 9007199254740991.0;
}

constexpr SV kPulleyProfiles[] = {"GT2", "GT3", "GT5", "H3M", "H5M"};
constexpr SV kPatchModes[]     = {"cad", "organic"};
constexpr SV kFilletTypes[]    = {"flat", "round"};
constexpr SV kSweepMovements[] = {"parallel", "tangent"};
constexpr SV kBooleanOps[]     = {"subtract", "intersect", "union"};
constexpr SV kClonerTypes[]    = {"radial", "matrix", "object"};
constexpr SV kClonerAligns[]   = {"parallel", "tangent"};
constexpr SV kHumanTypes[]     = {"man", "woman"};
constexpr SV kHumanPoses[]     = {"stand", "sit", "walk"};
constexpr SV kRenderers[]      = {"Path tracer", "Viewport"};
constexpr SV kOnOff[]          = {"on", "off"};
constexpr SV kEnvironments[]   = {"off", "default", "image"};
constexpr SV kTreeDetails[]    = {"procedural"};
constexpr SV kTreeTypes[]      = {
    "bush", "spruce", "oak", "poplar", "pine", "birch", "palm", "willow",
    "fern", "shrub", "grass", "tall-grass", "daisy", "poppy", "lavender", "iris"
};

constexpr NativeParamSpec kMeshParams[] = {
    {"crease angle", "deg", ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 180.0, {}},
};
constexpr NativeParamSpec kCubeParams[] = {
    {"size x", "mm", ValueKind::Number, kFieldHasMin | kFieldHasUnit | kFieldReadWrite, 0.0, 0.0, {}},
    {"size y", "mm", ValueKind::Number, kFieldHasMin | kFieldHasUnit | kFieldReadWrite, 0.0, 0.0, {}},
    {"size z", "mm", ValueKind::Number, kFieldHasMin | kFieldHasUnit | kFieldReadWrite, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kCylinderParams[] = {
    {"diameter",            "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"height",              "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kTubeParams[] = {
    {"outer diameter",      "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"inner diameter",      "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"height",              "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kSphereParams[] = {
    {"diameter",            "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kCapsuleParams[] = {
    {"diameter",            "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"cylinder height",     "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"total height",        "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kNutParams[] = {
    {"type",                "", ValueKind::Enum,   kFieldDynNutType, 0.0, 0.0, {}},
    {"size",                "", ValueKind::Enum,   kFieldDynHwSize,  0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone,       0.0, 0.0, {}},
};
constexpr NativeParamSpec kWasherParams[] = {
    {"type",                "", ValueKind::Enum,   kFieldDynWasherType, 0.0, 0.0, {}},
    {"size",                "", ValueKind::Enum,   kFieldDynHwSize,     0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone,          0.0, 0.0, {}},
};
constexpr NativeParamSpec kBoltParams[] = {
    {"type",                "", ValueKind::Enum,   kFieldDynBoltType, 0.0, 0.0, {}},
    {"size",                "", ValueKind::Enum,   kFieldDynHwSize,   0.0, 0.0, {}},
    {"length",              "", ValueKind::Number, kFieldNone,        0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone,        0.0, 0.0, {}},
};
constexpr NativeParamSpec kSplineParams[] = {
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kSquareParams[] = {
    {"side 1", "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"side 2", "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kCircleParams[] = {
    {"diameter",            "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kPolyhedronParams[] = {
    {"faces",    "", ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldIsInteger, 3.0, kCageSpanCapacity, {}},
    {"diameter", "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kTextParams[] = {
    {"text",                "", ValueKind::String, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kHelixParams[] = {
    {"start diameter",      "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"end diameter",        "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"pitch",               "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"turns",               "", ValueKind::Number, kFieldHasMin | kFieldHasMax, std::numeric_limits<f64>::denorm_min(), spline_primitives::kMaxTurns, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kGearParams[] = {
    {"teeth",               "", ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldIsInteger, 4.0, spline_primitives::kMaxGearTeeth, {}},
    {"module",              "", ValueKind::Number, kFieldHasMin, std::numeric_limits<f64>::denorm_min(), 0.0, {}},
    {"bore diameter",       "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kPulleyParams[] = {
    {"profile",             "", ValueKind::Enum,   kFieldNone, 0.0, 0.0, kPulleyProfiles},
    {"teeth",               "", ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldIsInteger, 8.0, spline_primitives::kMaxPulleyTeeth, {}},
    {"bore diameter",       "", ValueKind::Number, kFieldHasMin, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kSplinePatchParams[] = {
    {"mode",        "", ValueKind::Enum,    kFieldReadWrite, 0.0, 0.0, kPatchModes},
    {"subdivision", "", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 1.0, patch_lod::maxPackedSubdivision, {}},
    {"auto lod",    "", ValueKind::Boolean, kFieldReadWrite, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kExtrudeParams[] = {
    {"offset",            "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"start cap",         "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"end cap",           "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"start fillet",      "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"start fillet type", "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kFilletTypes},
    {"end fillet",        "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"end fillet type",   "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kFilletTypes},
};
constexpr NativeParamSpec kLatheParams[] = {
    {"angle", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kSweepParams[] = {
    {"movement", "", ValueKind::Enum, kFieldNone, 0.0, 0.0, kSweepMovements},
};
constexpr NativeParamSpec kUniteParams[] = {
    {"resolution", "",  ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 1.0, unite_kernel::maxResolution, {}},
    {"smoothing",  "mm",ValueKind::Number,  kFieldHasMin | kFieldHasUnit | kFieldReadWrite, 0.0, 0.0, {}},
    {"optimize",   "%", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"fast",       "",  ValueKind::Boolean, kFieldReadWrite, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kBooleanParams[] = {
    {"op", "", ValueKind::Enum, kFieldNone, 0.0, 0.0, kBooleanOps},
};
constexpr NativeParamSpec kSymmetryParams[] = {
    {"Morph symmetry", "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"X",              "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"Y",              "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"Z",              "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kClonerParams[] = {
    {"type",              "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kClonerTypes},
    {"count",             "", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger, 1.0, UINT32_MAX, {}},
    {"radius",            "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"angle",             "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"count x",           "", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger, 1.0, UINT32_MAX, {}},
    {"count y",           "", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger, 1.0, UINT32_MAX, {}},
    {"count z",           "", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger, 1.0, UINT32_MAX, {}},
    {"spacing x",         "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"spacing y",         "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"spacing z",         "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"step",              "", ValueKind::Number,  kFieldHasMin, kClonerMinStep * 1000.0, 0.0, {}},
    {"offset",            "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"align",             "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kClonerAligns},
    {"random position x", "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"random position y", "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"random position z", "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"random angle x",    "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"random angle y",    "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"random angle z",    "", ValueKind::Number,  kFieldHasMin, 0.0, 0.0, {}},
    {"uniform scale",     "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"random scale x",    "", ValueKind::Number,  kFieldHasMin | kFieldHasMax, 0.0, 99.9, {}},
    {"random scale y",    "", ValueKind::Number,  kFieldHasMin | kFieldHasMax, 0.0, 99.9, {}},
    {"random scale z",    "", ValueKind::Number,  kFieldHasMin | kFieldHasMax, 0.0, 99.9, {}},
    {"seed",              "", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger, 0.0, UINT32_MAX, {}},
};
constexpr NativeParamSpec kInstanceParams[] = {
    {"file", "", ValueKind::String, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kCarParams[] = {
    {"color preset", "",    ValueKind::Enum,   kFieldDynCarPreset, 0.0, 0.0, {}},
    {"crease angle", "deg", ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 180.0, {}},
};
constexpr NativeParamSpec kTreeParams[] = {
    {"type",             "",    ValueKind::Enum,   kFieldReadWrite, 0.0, 0.0, kTreeTypes},
    {"detail",           "",    ValueKind::Enum,   kFieldReadWrite, 0.0, 0.0, kTreeDetails},
    {"height",           "mm",  ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, std::numeric_limits<f32>::min()*1000.0, std::numeric_limits<f32>::max(), {}},
    {"trunks",           "",    ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 1.0, UINT32_MAX, {}},
    {"spread",           "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"conifer shape",    "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"branching",        "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"crookedness",      "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"trunk thickness",  "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"seed",             "",    ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 0.0, UINT32_MAX, {}},
    {"growth",           "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"day of year",      "",    ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 1.0, 365.0, {}},
    {"twig thickness",   "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"leaf density",     "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"leaf slenderness", "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"crease angle",     "deg", ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 180.0, {}},
};
constexpr NativeParamSpec kHumanParams[] = {
    {"type",         "",    ValueKind::Enum,   kFieldNone, 0.0, 0.0, kHumanTypes},
    {"pose",         "",    ValueKind::Enum,   kFieldNone, 0.0, 0.0, kHumanPoses},
    {"crease angle", "deg", ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 180.0, {}},
};
constexpr NativeParamSpec kRenderParams[] = {
    {"resolution x",               "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"resolution y",               "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"samples",                    "", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 1.0, 4294967295.0, {}},
    {"renderer",                   "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kRenderers},
    {"realtime",                   "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kOnOff},
    {"realtime during navigation", "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"environment",                "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kEnvironments},
    {"environment image",          "", ValueKind::String,  kFieldNone, 0.0, 0.0, {}},
    {"fov", "deg", ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit, kMinFovDeg, kMaxFovDeg, {}},
};
constexpr NativeParamSpec kInfiniteParams[] = {
    {"intensity",     "", ValueKind::Number, kFieldHasMin | kFieldHasMax, 0.0, maxLightPercent, {}},
    {"temperature K", "", ValueKind::Number, kFieldHasMin | kFieldHasMax, 1000.0, 40000.0, {}},
    {"angular size",  "", ValueKind::Number, kFieldHasMin | kFieldHasMax, 0.0, 180.0, {}},
};

struct TypeCatalogEntry {
    SV                              type;
    std::span<const NativeParamSpec> params;
};

constexpr TypeCatalogEntry kTypeCatalog[] = {
    {"group",        {}},
    {"mesh",         kMeshParams},
    {"cube",         kCubeParams},
    {"cylinder",     kCylinderParams},
    {"tube",         kTubeParams},
    {"sphere",       kSphereParams},
    {"capsule",      kCapsuleParams},
    {"nut",          kNutParams},
    {"washer",       kWasherParams},
    {"bolt",         kBoltParams},
    {"spline",       kSplineParams},
    {"square",       kSquareParams},
    {"circle",       kCircleParams},
    {"polyhedron",   kPolyhedronParams},
    {"text",         kTextParams},
    {"helix",        kHelixParams},
    {"gear",         kGearParams},
    {"pulley",       kPulleyParams},
    {"spline_patch", kSplinePatchParams},
    {"extrude",      kExtrudeParams},
    {"lathe",        kLatheParams},
    {"sweep",        kSweepParams},
    {"unite",        kUniteParams},
    {"boolean",      kBooleanParams},
    {"symmetry",     kSymmetryParams},
    {"cloner",       kClonerParams},
    {"instance",     kInstanceParams},
    {"car",          kCarParams},
    {"tree",         kTreeParams},
    {"human",        kHumanParams},
    {"render",       kRenderParams},
    {"target",       {}},
    {"infinite",     kInfiniteParams},
};

const TypeCatalogEntry* findTypeEntry(SV typeName) {
    for (const auto& entry : kTypeCatalog) {
        if (entry.type == typeName) return &entry;
    }
    return nullptr;
}

} // namespace

std::optional<size_t> utf16LengthUtf8(SV utf8) {
    size_t units = 0u;
    for (size_t i = 0u; i < utf8.size();) {
        const u8 first = static_cast<u8>(utf8[i++]);
        if (first < 0x80u) {
            ++units;
            continue;
        }
        size_t count = 0u;
        u32 cp = 0u;
        u32 minimum = 0u;
        if (first >= 0xC2u && first <= 0xDFu) { count = 1u; cp = first & 0x1Fu; minimum = 0x80u; }
        else if (first >= 0xE0u && first <= 0xEFu) { count = 2u; cp = first & 0x0Fu; minimum = 0x800u; }
        else if (first >= 0xF0u && first <= 0xF4u) { count = 3u; cp = first & 0x07u; minimum = 0x10000u; }
        else return std::nullopt;
        if (count > utf8.size() - i) return std::nullopt;
        for (size_t j = 0u; j < count; ++j) {
            const u8 next = static_cast<u8>(utf8[i++]);
            if ((next & 0xC0u) != 0x80u) return std::nullopt;
            cp = (cp << 6u) | (next & 0x3Fu);
        }
        if (cp < minimum || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return std::nullopt;
        units += (cp >= 0x10000u) ? 2u : 1u;
    }
    return units;
}

bool isValidUtf16WellFormed(std::span<const u16> utf16) {
    for (size_t i = 0u; i < utf16.size(); ++i) {
        const u16 unit = utf16[i];
        if (unit >= 0xD800u && unit <= 0xDBFFu) {
            if (i + 1u >= utf16.size()) return false;
            const u16 low = utf16[i + 1u];
            if (low < 0xDC00u || low > 0xDFFFu) return false;
            ++i;
        } else if (unit >= 0xDC00u && unit <= 0xDFFFu) {
            return false;
        }
    }
    return true;
}

bool validateNativeNameUtf8(SV utf8) {
    if (utf8.find('\0') != SV::npos) return false;
    return utf16LengthUtf8(utf8).has_value();
}

bool validateNativeNameUtf16(std::span<const u16> utf16) {
    for (u16 unit : utf16) {
        if (unit == 0u) return false;
    }
    return isValidUtf16WellFormed(utf16);
}

bool validateFieldIdUtf8(SV utf8) {
    return author_rules::isValidFieldName(utf8);
}

bool validateFieldIdUtf16(std::span<const u16> utf16) {
    if (utf16.empty()) return false;
    for (u16 unit : utf16) {
        if (unit < 0x20u) return false;
    }
    // Check forbidden JS prototype property keys directly in UTF-16.
    auto eqAscii = [&](SV ascii) -> bool {
        if (utf16.size() != ascii.size()) return false;
        for (size_t i = 0u; i < ascii.size(); ++i) {
            if (utf16[i] != static_cast<u8>(ascii[i])) return false;
        }
        return true;
    };
    if (eqAscii("__proto__") || eqAscii("prototype") || eqAscii("constructor")) return false;
    return isValidUtf16WellFormed(utf16);
}

bool validateParamStringUtf8(SV utf8) {
    return utf16LengthUtf8(utf8).has_value();
}

bool validateParamStringUtf16(std::span<const u16> utf16) {
    return isValidUtf16WellFormed(utf16);
}

bool isKnownNativeType(SV typeName) {
    return findTypeEntry(typeName) != nullptr;
}

std::span<const NativeParamSpec> nativeParamsForType(SV typeName) {
    const auto* entry = findTypeEntry(typeName);
    return entry ? entry->params : std::span<const NativeParamSpec>{};
}

const NativeParamSpec* findNativeParam(SV typeName, SV paramKey) {
    for (const auto& p : nativeParamsForType(typeName)) {
        if (p.key == paramKey) return &p;
    }
    return nullptr;
}

bool resolveParamChoices(SV typeName,
                         const NativeParamSpec& spec,
                         SV currentHardwareType,
                         std::vector<std::string>& outChoices) {
    outChoices.clear();
    if (spec.kind != ValueKind::Enum) return false;
    if (!spec.staticChoices.empty()) {
        outChoices.reserve(spec.staticChoices.size());
        for (SV s : spec.staticChoices) outChoices.emplace_back(s);
        return true;
    }
    if ((spec.flags & kFieldDynNutType) != 0u) {
        outChoices = parametric::hardwareTypesForShape(SplineShapeType::Nut);
        return !outChoices.empty();
    }
    if ((spec.flags & kFieldDynWasherType) != 0u) {
        outChoices = parametric::hardwareTypesForShape(SplineShapeType::Washer);
        return !outChoices.empty();
    }
    if ((spec.flags & kFieldDynBoltType) != 0u) {
        outChoices = parametric::hardwareTypesForShape(SplineShapeType::Bolt);
        return !outChoices.empty();
    }
    if ((spec.flags & kFieldDynCarPreset) != 0u) {
        const auto presets = parametric::carPaintPresets();
        outChoices.reserve(presets.size());
        for (const auto& preset : presets) outChoices.emplace_back(preset.name);
        return !outChoices.empty();
    }
    if ((spec.flags & kFieldDynHwSize) != 0u) {
        SplineShapeType st = SplineShapeType::Nut;
        if (typeName == "washer") st = SplineShapeType::Washer;
        else if (typeName == "bolt") st = SplineShapeType::Bolt;
        outChoices = parametric::hardwareSizesForType(st, currentHardwareType);
        return !outChoices.empty();
    }
    return false;
}

FieldClassification classifyField(SV typeName,
                                  SV fieldId,
                                  bool isPluginOrIgnored,
                                  bool isAnimated,
                                  bool isReferenceField) {
    FieldClassification out{};
    if (fieldId == "name") {
        out.supported = true;
        out.isMetadata = true;
        out.isReadWrite = true;
        out.schemaAvail = true;
        out.access = FieldAccess::ReadWrite;
        out.phase = FieldPhase::Authoring;
        out.kind = ValueKind::String;
        return out;
    }
    if (fieldId == "visible") {
        out.supported = true;
        out.isMetadata = true;
        out.isReadWrite = true;
        out.schemaAvail = true;
        out.access = FieldAccess::ReadWrite;
        out.phase = FieldPhase::Authoring;
        out.kind = ValueKind::Boolean;
        return out;
    }
    if (!fieldId.starts_with("param:") || !validateFieldIdUtf8(fieldId)) return out;
    const SV key = fieldId.substr(6);
    if (key.empty() || key == "object" || isPluginOrIgnored || isReferenceField) return out;
    const NativeParamSpec* spec = findNativeParam(typeName, key);
    if (!spec) return out;
    const bool declaredRW = (spec->flags & kFieldReadWrite) != 0u;
    const bool writable = declaredRW && !isAnimated;
    out.supported = true;
    out.isMetadata = false;
    out.isAnimated = isAnimated;
    out.isReadWrite = writable;
    out.schemaAvail = true;
    out.access = writable ? FieldAccess::ReadWrite : FieldAccess::ReadOnly;
    out.phase = writable ? FieldPhase::Authoring : FieldPhase::Current;
    out.kind = spec->kind;
    out.spec = spec;
    if (declaredRW && isAnimated) out.unavailableReason = "animated-field";
    return out;
}

FieldStatus validateNumericValue(bool hasMin, f64 minVal, bool hasMax, f64 maxVal, bool isInt, f64 value) {
    if (!std::isfinite(value)) return FieldStatus::TypeMismatch;
    if (hasMin && value < minVal) return FieldStatus::OutOfRange;
    if (hasMax && value > maxVal) return FieldStatus::OutOfRange;
    if (isInt && !isSafeIntegerDouble(value)) return FieldStatus::NotInteger;
    return FieldStatus::Ok;
}

FieldStatus validateWriteBatch(std::span<const FieldWriteCheckRow> rows, u32& outFailedIndex) {
    outFailedIndex = 0u;
    if (rows.empty()) return FieldStatus::BatchLimitExceeded;
    for (size_t i = 0u; i < rows.size(); ++i) {
        const FieldWriteCheckRow& r = rows[i];
        const u32 f = r.flags;
        outFailedIndex = static_cast<u32>(i);
        if ((f & kWriteFlagDuplicate) != 0u)      return FieldStatus::DuplicateTarget;
        if ((f & kWriteFlagOwnerInvalid) != 0u)   return FieldStatus::InvalidArgument;
        if ((f & kWriteFlagFieldInvalid) != 0u)   return FieldStatus::InvalidArgument;
        if ((f & kWriteFlagMissingOwner) != 0u)   return FieldStatus::MissingOwner;
        if ((f & kWriteFlagAmbiguousOwner) != 0u) return FieldStatus::AmbiguousOwner;
        if ((f & kWriteFlagUnsupported) != 0u)    return FieldStatus::UnsupportedField;
        if ((f & kWriteFlagReadWrite) == 0u) {
            return ((f & kWriteFlagAnimated) != 0u) ? FieldStatus::ReadOnlyAnimated : FieldStatus::ReadOnlyField;
        }
        if ((f & kWriteFlagEpochMatch) == 0u)     return FieldStatus::EpochConflict;
        if ((f & kWriteFlagRevisionMatch) == 0u)  return FieldStatus::RevisionConflict;
        if ((f & kWriteFlagIsMetadata) != 0u) {
            if ((f & kWriteFlagIsName) != 0u) {
                if ((f & kWriteFlagTypeOk) == 0u || (f & kWriteFlagValueValid) == 0u) return FieldStatus::InvalidName;
            } else {
                if ((f & kWriteFlagTypeOk) == 0u || (f & kWriteFlagValueValid) == 0u) return FieldStatus::TypeMismatch;
            }
            continue;
        }
        if ((f & kWriteFlagValueAvail) == 0u) return FieldStatus::ValueUnavailable;
        if ((f & kWriteFlagTypeOk) == 0u)     return FieldStatus::TypeMismatch;
        if (r.valueKind == static_cast<u32>(ValueKind::Enum)) {
            if ((f & kWriteFlagEnumOk) == 0u) return FieldStatus::InvalidEnum;
        } else if (r.valueKind == static_cast<u32>(ValueKind::Number)) {
            const FieldStatus ns = validateNumericValue(
                (f & kWriteFlagHasMin) != 0u, r.minVal,
                (f & kWriteFlagHasMax) != 0u, r.maxVal,
                (f & kWriteFlagIsInteger) != 0u, r.numValue);
            if (ns != FieldStatus::Ok) return ns;
        } else if (r.valueKind == static_cast<u32>(ValueKind::String)) {
            if ((f & kWriteFlagParamStringOk) == 0u) return FieldStatus::InvalidParamString;
        } else if (r.valueKind != static_cast<u32>(ValueKind::Boolean)) {
            return FieldStatus::TypeMismatch;
        }
    }
    outFailedIndex = 0u;
    return FieldStatus::Ok;
}

const char* availabilityName(FieldAvailability a) noexcept {
    switch (a) {
    case FieldAvailability::Available:        return "available";
    case FieldAvailability::MissingOwner:     return "missing-owner";
    case FieldAvailability::AmbiguousOwner:   return "ambiguous-owner";
    case FieldAvailability::UnsupportedField: return "unsupported-field";
    case FieldAvailability::MissingValue:     return "missing-value";
    case FieldAvailability::InvalidValue:     return "invalid-value";
    }
    return "unsupported-field";
}

const char* accessName(FieldAccess a) noexcept {
    switch (a) {
    case FieldAccess::Unsupported: return "unsupported";
    case FieldAccess::ReadOnly:    return "read-only";
    case FieldAccess::ReadWrite:   return "read-write";
    }
    return "read-only";
}

const char* phaseName(FieldPhase p) noexcept {
    switch (p) {
    case FieldPhase::None:      return "none";
    case FieldPhase::Current:   return "current";
    case FieldPhase::Authoring: return "authoring";
    }
    return "current";
}

const char* writeUnavailableName(WriteUnavailableReason r) noexcept {
    switch (r) {
    case WriteUnavailableReason::None:          return "";
    case WriteUnavailableReason::AnimatedField: return "animated-field";
    }
    return "";
}

void planFieldReadBatch(std::span<const FieldObserveInput> inputs,
                        std::span<FieldDescriptorOut> outputs) noexcept {
    const size_t n = std::min(inputs.size(), outputs.size());
    for (size_t i = 0u; i < n; ++i) {
        const FieldObserveInput& in = inputs[i];
        FieldDescriptorOut out{};
        const u32 f = in.flags;
        if ((f & kObsOwnerMissing) != 0u) {
            out.availability = static_cast<u8>(FieldAvailability::MissingOwner);
            outputs[i] = out;
            continue;
        }
        if ((f & kObsOwnerAmbiguous) != 0u) {
            out.availability = static_cast<u8>(FieldAvailability::AmbiguousOwner);
            outputs[i] = out;
            continue;
        }
        if ((f & kObsSupported) == 0u) {
            out.availability = static_cast<u8>(FieldAvailability::UnsupportedField);
            outputs[i] = out;
            continue;
        }
        out.schemaAvailable = 1u;
        out.valueKind = static_cast<u8>(in.valueKind <= 3u ? in.valueKind : 2u);
        if ((f & kObsIsMetadata) != 0u) {
            out.availability = static_cast<u8>(FieldAvailability::Available);
            out.access = static_cast<u8>(FieldAccess::ReadWrite);
            out.phase = static_cast<u8>(FieldPhase::Authoring);
            out.runtimeLoaded = 1u;
            out.outFlags = (1u << 3) | (1u << 4); // hasRevision | emitValue
            outputs[i] = out;
            continue;
        }
        const bool declaredRW = (f & kObsDeclaredRW) != 0u;
        const bool animated   = (f & kObsAnimated) != 0u;
        const bool writable   = declaredRW && !animated;
        out.access = static_cast<u8>(writable ? FieldAccess::ReadWrite : FieldAccess::ReadOnly);
        out.phase  = static_cast<u8>(writable ? FieldPhase::Authoring : FieldPhase::Current);
        out.writeUnavailable = static_cast<u8>((declaredRW && animated) ? WriteUnavailableReason::AnimatedField : WriteUnavailableReason::None);
        out.runtimeLoaded = (f & kObsRuntimeLoaded) != 0u ? 1u : 0u;
        out.unitKnown     = (f & kObsUnitKnown) != 0u ? 1u : 0u;
        out.minVal        = in.minVal;
        out.maxVal        = in.maxVal;
        if ((f & kObsHasMin) != 0u)    out.outFlags |= (1u << 0);
        if ((f & kObsHasMax) != 0u)    out.outFlags |= (1u << 1);
        if ((f & kObsIsInteger) != 0u) out.outFlags |= (1u << 2);
        if (writable)                  out.outFlags |= (1u << 3);
        if ((f & kObsValuePresent) == 0u) {
            out.availability = static_cast<u8>(FieldAvailability::MissingValue);
        } else if ((f & kObsValueValid) == 0u) {
            out.availability = static_cast<u8>(FieldAvailability::InvalidValue);
        } else {
            out.availability = static_cast<u8>(FieldAvailability::Available);
            out.outFlags |= (1u << 4);
        }
        outputs[i] = out;
    }
}

const char* statusErrorCode(FieldStatus status) {
    switch (status) {
    case FieldStatus::Ok:                 return nullptr;
    case FieldStatus::MissingOwner:
    case FieldStatus::AmbiguousOwner:     return "NOT_FOUND";
    case FieldStatus::EpochConflict:
    case FieldStatus::RevisionConflict:   return "CONFLICT";
    case FieldStatus::UnsupportedField:
    case FieldStatus::ReadOnlyField:
    case FieldStatus::ReadOnlyAnimated:   return "UNSUPPORTED";
    case FieldStatus::ValueUnavailable:   return "NOT_READY";
    default:                              return "INVALID_ARGUMENT";
    }
}

const char* statusErrorMessage(FieldStatus status) {
    switch (status) {
    case FieldStatus::Ok:                 return "";
    case FieldStatus::InvalidArgument:    return "Invalid field write item";
    case FieldStatus::InvalidName:        return "Invalid native name";
    case FieldStatus::DuplicateTarget:    return "Duplicate field target";
    case FieldStatus::MissingOwner:       return "Native owner is missing";
    case FieldStatus::AmbiguousOwner:     return "Native owner is ambiguous";
    case FieldStatus::UnsupportedField:   return "Unsupported native field";
    case FieldStatus::ReadOnlyField:      return "Field is read-only";
    case FieldStatus::ReadOnlyAnimated:   return "Field is read-only: animated-field";
    case FieldStatus::EpochConflict:      return "Native field changed; read current revision";
    case FieldStatus::RevisionConflict:   return "Native field changed; read current revision";
    case FieldStatus::ValueUnavailable:   return "Parameter value is unavailable";
    case FieldStatus::TypeMismatch:       return "Invalid native field value";
    case FieldStatus::OutOfRange:         return "Parameter outside declared range";
    case FieldStatus::NotInteger:         return "Parameter requires an integer value";
    case FieldStatus::InvalidEnum:        return "Invalid parameter choice";
    case FieldStatus::InvalidParamString: return "Invalid parameter string";
    case FieldStatus::BatchLimitExceeded: return "Invalid field write batch";
    }
    return "Invalid field write item";
}

std::span<const NativeFieldOption> nativeFieldOptions() {
    static constexpr auto rows = [] {
        constexpr u16 mask = kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldHasUnit | kFieldReadWrite;
        constexpr size_t count = [] {
            size_t n = 0;
            for (const auto& entry : kTypeCatalog)
                for (const auto& p : entry.params)
                    n += (p.flags & mask) != 0u;
            return n;
        }();
        std::array<NativeFieldOption, count> result{};
        size_t i = 0;
        for (const auto& entry : kTypeCatalog) {
            for (const auto& p : entry.params) {
                if ((p.flags & mask) == 0u) continue;
                const bool unit = (p.flags & kFieldHasUnit) && !p.unit.empty();
                result[i++] = {entry.type.data(), p.key.data(), unit ? p.unit.data() : nullptr, &p};
            }
        }
        return result;
    }();
    return rows;
}

} // namespace frame::editor::fields
