#include "editor/fields_contract.hpp"

#include "core/pure_math.hpp"
#include "geometry/frame_parametric.hpp"

#include <array>
#include <cmath>
#include <cstdio>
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
    {"diameter",            "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"height",              "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kTubeParams[] = {
    {"outer diameter",      "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"inner diameter",      "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"height",              "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kSphereParams[] = {
    {"diameter",            "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kCapsuleParams[] = {
    {"diameter",            "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"cylinder height",     "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"total height",        "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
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
    {"side 1", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"side 2", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kCircleParams[] = {
    {"diameter",            "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kPolyhedronParams[] = {
    {"faces",    "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"diameter", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kTextParams[] = {
    {"text",                "", ValueKind::String, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kHelixParams[] = {
    {"start diameter",      "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"end diameter",        "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"pitch",               "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"turns",               "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kGearParams[] = {
    {"teeth",               "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"module",              "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"bore diameter",       "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kPulleyParams[] = {
    {"profile",             "", ValueKind::Enum,   kFieldNone, 0.0, 0.0, kPulleyProfiles},
    {"teeth",               "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"bore diameter",       "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"angle approximation", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kSplinePatchParams[] = {
    {"mode",        "", ValueKind::Enum,    kFieldReadWrite, 0.0, 0.0, kPatchModes},
    {"subdivision", "", ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 1.0, 256.0, {}},
    {"auto lod",    "", ValueKind::Boolean, kFieldReadWrite, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kExtrudeParams[] = {
    {"offset",            "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"start cap",         "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"end cap",           "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"start fillet",      "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"start fillet type", "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kFilletTypes},
    {"end fillet",        "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"end fillet type",   "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kFilletTypes},
};
constexpr NativeParamSpec kLatheParams[] = {
    {"angle", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
};
constexpr NativeParamSpec kSweepParams[] = {
    {"movement", "", ValueKind::Enum, kFieldNone, 0.0, 0.0, kSweepMovements},
};
constexpr NativeParamSpec kUniteParams[] = {
    {"resolution", "",  ValueKind::Number,  kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 8.0, 2048.0, {}},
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
    {"count",             "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"radius",            "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"angle",             "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"count x",           "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"count y",           "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"count z",           "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"spacing x",         "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"spacing y",         "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"spacing z",         "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"step",              "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"offset",            "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"align",             "", ValueKind::Enum,    kFieldNone, 0.0, 0.0, kClonerAligns},
    {"random position x", "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"random position y", "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"random position z", "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"random angle x",    "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"random angle y",    "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"random angle z",    "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"uniform scale",     "", ValueKind::Boolean, kFieldNone, 0.0, 0.0, {}},
    {"random scale x",    "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"random scale y",    "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"random scale z",    "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
    {"seed",              "", ValueKind::Number,  kFieldNone, 0.0, 0.0, {}},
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
    {"height",           "mm",  ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 100.0, 100000.0, {}},
    {"trunks",           "",    ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 1.0, 8.0, {}},
    {"spread",           "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"conifer shape",    "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"branching",        "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"crookedness",      "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"trunk thickness",  "%",   ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldHasUnit | kFieldReadWrite, 0.0, 100.0, {}},
    {"seed",             "",    ValueKind::Number, kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldReadWrite, 0.0, 99999.0, {}},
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
};
constexpr NativeParamSpec kInfiniteParams[] = {
    {"intensity",     "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"temperature K", "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
    {"angular size",  "", ValueKind::Number, kFieldNone, 0.0, 0.0, {}},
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

void appendJsonNumber(std::string& out, f64 v) {
    char buf[64]{};
    const int n = std::snprintf(buf, sizeof(buf), "%.17g", v);
    if (n > 0) out.append(buf, static_cast<size_t>(n));
    else out.push_back('0');
}

void appendJsonQuoted(std::string& out, SV s) {
    out.push_back('"');
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else out.push_back(c);
    }
    out.push_back('"');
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
    const auto units = utf16LengthUtf8(utf8);
    return units.has_value() && *units <= kMaxNativeNameUtf16;
}

bool validateNativeNameUtf16(std::span<const u16> utf16) {
    if (utf16.size() > kMaxNativeNameUtf16) return false;
    for (u16 unit : utf16) {
        if (unit == 0u) return false;
    }
    return isValidUtf16WellFormed(utf16);
}

bool validateFieldIdUtf8(SV utf8) {
    if (utf8.empty() || author_rules::isForbiddenPropertyKey(utf8)) return false;
    for (char c : utf8) {
        if (static_cast<u8>(c) < 0x20u) return false;
    }
    const auto units = utf16LengthUtf8(utf8);
    return units.has_value() && *units >= 1u && *units <= kMaxFieldNameUtf16;
}

bool validateFieldIdUtf16(std::span<const u16> utf16) {
    if (utf16.empty() || utf16.size() > kMaxFieldNameUtf16) return false;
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
    const auto units = utf16LengthUtf8(utf8);
    return units.has_value() && *units <= kMaxParamStringUtf16;
}

bool validateParamStringUtf16(std::span<const u16> utf16) {
    return utf16.size() <= kMaxParamStringUtf16 && isValidUtf16WellFormed(utf16);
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
    if (rows.empty() || rows.size() > kMaxBatchRequests) return FieldStatus::BatchLimitExceeded;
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

FieldStatus validateResponse(size_t bytes, size_t values, size_t depth) {
    if (values > kMaxResponseValues || depth > kMaxResponseDepth) return FieldStatus::ResponseStructure;
    return bytes > kMaxResponseBytes ? FieldStatus::ResponseBytes : FieldStatus::Ok;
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
    case FieldStatus::ResponseStructure:
    case FieldStatus::ResponseBytes:      return "LIMIT_EXCEEDED";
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
    case FieldStatus::ResponseStructure:  return "Field response exceeds structural budget";
    case FieldStatus::ResponseBytes:      return "Field response exceeds byte budget";
    }
    return "Invalid field write item";
}

std::string nativeFieldOptionsJson() {
    std::string out;
    out.reserve(1536u);
    out.push_back('{');
    bool firstType = true;
    for (const auto& entry : kTypeCatalog) {
        bool hasAny = false;
        for (const auto& p : entry.params) {
            if ((p.flags & (kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldHasUnit | kFieldReadWrite)) != 0u) {
                hasAny = true;
                break;
            }
        }
        if (!hasAny) continue;
        if (!firstType) out.push_back(',');
        firstType = false;
        appendJsonQuoted(out, entry.type);
        out += ":{";
        bool firstParam = true;
        for (const auto& p : entry.params) {
            const u16 optMask = kFieldHasMin | kFieldHasMax | kFieldIsInteger | kFieldHasUnit | kFieldReadWrite;
            if ((p.flags & optMask) == 0u) continue;
            if (!firstParam) out.push_back(',');
            firstParam = false;
            appendJsonQuoted(out, p.key);
            out += ":{";
            bool firstProp = true;
            auto sep = [&]() { if (!firstProp) out.push_back(','); firstProp = false; };
            if ((p.flags & kFieldHasUnit) != 0u && !p.unit.empty()) {
                sep(); out += "\"unit\":"; appendJsonQuoted(out, p.unit);
            }
            if ((p.flags & kFieldHasMin) != 0u) {
                sep(); out += "\"minimum\":"; appendJsonNumber(out, p.minVal);
            }
            if ((p.flags & kFieldHasMax) != 0u) {
                sep(); out += "\"maximum\":"; appendJsonNumber(out, p.maxVal);
            }
            if ((p.flags & kFieldIsInteger) != 0u) {
                sep(); out += "\"integer\":true";
            }
            if ((p.flags & kFieldReadWrite) != 0u) {
                sep(); out += "\"access\":\"read-write\"";
            }
            out.push_back('}');
        }
        out.push_back('}');
    }
    out.push_back('}');
    return out;
}

} // namespace frame::editor::fields
