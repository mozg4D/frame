#include "editor/plugin_contract.hpp"

#include "core/pure_math.hpp"
#include "editor/fields_contract.hpp"
#include "scene/documentation.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <unordered_set>

namespace frame::editor::plugin {
namespace {

using FV = hash::FrameValue;
using K  = hash::FrameValue::Kind;

bool asFiniteNumber(const FV& v, f64& out) noexcept {
    if (v.kind == K::Double) {
        if (!std::isfinite(v.dblVal)) return false;
        out = v.dblVal;
        return true;
    }
    if (v.kind == K::Int) {
        out = static_cast<f64>(v.intVal);
        return true;
    }
    return false;
}

bool asSafeInteger(const FV& v, i64& out) noexcept {
    if (v.kind == K::Int) {
        if (v.intVal < -author::kMaxSafeInt || v.intVal > author::kMaxSafeInt) return false;
        out = v.intVal;
        return true;
    }
    if (v.kind == K::Double) {
        if (!std::isfinite(v.dblVal) || std::trunc(v.dblVal) != v.dblVal ||
            v.dblVal < -static_cast<f64>(author::kMaxSafeInt) ||
            v.dblVal > static_cast<f64>(author::kMaxSafeInt)) {
            return false;
        }
        out = static_cast<i64>(v.dblVal);
        return true;
    }
    return false;
}

bool isNumberKind(const FV& v) noexcept {
    f64 tmp = 0.0;
    return asFiniteNumber(v, tmp);
}

bool isWellFormedUtf8(std::string_view s) noexcept {
    return fields::utf16LengthUtf8(s).has_value();
}

bool isBadTagFieldKey(std::string_view k) noexcept {
    if (k.empty() || doc::isWhitespaceOnlyUtf8(k) || !isWellFormedUtf8(k)) return true;
    return k == "__proto__" || k == "prototype" || k == "constructor";
}

bool sameScalarType(const FV& a, const FV& b) noexcept {
    if (isNumberKind(a) && isNumberKind(b)) return true;
    return a.kind == b.kind;
}

bool sameScalarValue(const FV& a, const FV& b) noexcept {
    f64 na = 0.0, nb = 0.0;
    if (asFiniteNumber(a, na) && asFiniteNumber(b, nb)) return na == nb;
    if (a.kind != b.kind) return false;
    if (a.kind == K::Bool) return a.boolVal == b.boolVal;
    if (a.kind == K::String) return a.strVal == b.strVal;
    return false;
}

bool arrayContainsScalar(const FV& arr, const FV& v) noexcept {
    if (arr.kind != K::Array) return false;
    for (const auto& el : arr.arrayVal) {
        if (sameScalarValue(el, v)) return true;
    }
    return false;
}

bool isAllowedKey(std::string_view k, std::initializer_list<std::string_view> allowed) noexcept {
    for (auto a : allowed) if (k == a) return true;
    return false;
}

bool validateObjectFieldOptions(const FV& fieldsObj, const FV* fieldOptionsFv, std::string& outError) {
    if (!fieldOptionsFv || fieldOptionsFv->kind == K::Undefined) return true;
    if (fieldOptionsFv->kind != K::Object) {
        outError = "Invalid plugin field options";
        return false;
    }
    for (const auto& [key, o] : fieldOptionsFv->objectVal) {
        const FV* def = fieldsObj.findKey(key);
        if (!def || o.kind != K::Object) {
            outError = "Invalid field option " + key;
            return false;
        }
        bool hasMin = false, hasMax = false;
        f64 minV = 0.0, maxV = 0.0;
        const bool isNumDef = isNumberKind(*def);
        for (const auto& [ok, ov] : o.objectVal) {
            if (!isAllowedKey(ok, {"unit", "minimum", "maximum", "integer", "access"})) {
                outError = "Invalid field option " + key;
                return false;
            }
            if (ov.kind == K::Undefined) continue;
            if (ok == "unit") {
                if (ov.kind != K::String || !isWellFormedUtf8(ov.strVal)) {
                    outError = "Invalid field option " + key;
                    return false;
                }
            } else if (ok == "integer") {
                if (ov.kind != K::Bool || (ov.boolVal && !isNumDef)) {
                    outError = "Invalid field option " + key;
                    return false;
                }
            } else if (ok == "minimum") {
                if (!isNumDef || !asFiniteNumber(ov, minV)) {
                    outError = "Invalid field option " + key;
                    return false;
                }
                hasMin = true;
            } else if (ok == "maximum") {
                if (!isNumDef || !asFiniteNumber(ov, maxV)) {
                    outError = "Invalid field option " + key;
                    return false;
                }
                hasMax = true;
            } else if (ok == "access") {
                if (ov.kind != K::String || ov.strVal != "read-write") {
                    outError = "Invalid field option " + key;
                    return false;
                }
            }
        }
        if (hasMin && hasMax && minV > maxV) {
            outError = "Invalid field option " + key;
            return false;
        }
    }
    return true;
}

void setOrReplaceKey(FV& obj, std::string key, FV val) {
    if (auto* ex = obj.findKeyMut(key)) {
        *ex = std::move(val);
    } else {
        obj.objectVal.emplace_back(std::move(key), std::move(val));
    }
}

} // namespace

bool isValidPluginId(std::string_view id) noexcept {
    const auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    return !id.empty() && alnum(id.front()) &&
           std::all_of(id.begin(), id.end(), [&](char c) { return alnum(c) || c == '-'; });
}

bool isValidObjectType(std::string_view type) noexcept {
    return !type.empty() && type.front() >= 'a' && type.front() <= 'z' &&
           std::all_of(type.begin(), type.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
           });
}

bool isValidTagKind(std::string_view kind) noexcept {
    if (kind.empty() || kind == "quad_patch" || kind.front() < 'a' || kind.front() > 'z') return false;
    return std::all_of(kind.begin(), kind.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

bool isValidHex32(std::string_view hex) noexcept {
    if (hex.size() != 32u) return false;
    for (char c : hex) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool isValidRecordType(i64 recordType) noexcept {
    return recordType == 0 || (recordType >= 3 && recordType <= 7);
}

bool isValidCommandName(std::string_view name) noexcept {
    return !name.empty() &&
           std::all_of(name.begin(), name.end(), [](unsigned char c) { return c > 0x20u && c < 0x7fu; });
}

bool isSafeLocalAssetPath(std::string_view path) noexcept {
    if (path.empty() || path.front() == '/' || path.find_first_of("\\:?#") != std::string_view::npos) {
        return false;
    }
    size_t start = 0u;
    while (start < path.size()) {
        const size_t end = path.find('/', start);
        const auto part = path.substr(start, end == std::string_view::npos ? path.size() - start : end - start);
        if (part.empty() || part == ".." ||
            std::any_of(part.begin(), part.end(), [](unsigned char c) { return c < 0x20u || c == 0x7fu; })) {
            return false;
        }
        if (end == std::string_view::npos) return true;
        start = end + 1u;
    }
    return false;
}

PluginStatus validatePluginTagDeclaration(const FV& tagFv, FV& outMetaFv, std::string& outError) {
    outMetaFv = FV{};
    outError.clear();
    if (tagFv.kind != K::Object) {
        outError = "Invalid plugin tag declaration";
        return PluginStatus::InvalidManifest;
    }
    if (const FV* r = tagFv.findKey("ranges"); r && r->kind != K::Undefined) {
        outError = "Plugin tag ranges are unsupported; use fieldOptions";
        return PluginStatus::InvalidTagOption;
    }
    bool multiple = false;
    if (const FV* m = tagFv.findKey("multiple"); m && m->kind != K::Undefined) {
        if (m->kind != K::Bool) {
            outError = "Invalid plugin tag multiple flag";
            return PluginStatus::InvalidTagOption;
        }
        multiple = m->boolVal;
    }
    std::string inherit = "none";
    if (const FV* inh = tagFv.findKey("inherit"); inh && inh->kind != K::Undefined) {
        if (inh->kind != K::String ||
            (inh->strVal != "none" && inh->strVal != "nearest" && inh->strVal != "additive")) {
            outError = "Invalid plugin tag inheritance mode";
            return PluginStatus::InvalidTagOption;
        }
        inherit = inh->strVal;
    }

    // 1. Validate fields
    FV normFields{};
    normFields.kind = K::Object;
    if (const FV* fIn = tagFv.findKey("fields"); fIn && fIn->kind != K::Undefined) {
        if (fIn->kind != K::Object) {
            outError = "Invalid plugin tag fields";
            return PluginStatus::InvalidManifest;
        }
        for (const auto& [key, val] : fIn->objectVal) {
            if (isBadTagFieldKey(key)) {
                outError = "Invalid plugin tag field key";
                return PluginStatus::InvalidManifest;
            }
            if (isNumberKind(val) || val.kind == K::Bool) {
                normFields.objectVal.emplace_back(key, val);
            } else if (val.kind == K::Array && !val.arrayVal.empty()) {
                const FV& first = val.arrayVal.front();
                const bool firstIsNum = isNumberKind(first);
                const bool firstIsStr = (first.kind == K::String && !first.strVal.empty() && isWellFormedUtf8(first.strVal));
                if (!firstIsNum && !firstIsStr) {
                    outError = "Invalid plugin tag field: " + key;
                    return PluginStatus::InvalidManifest;
                }
                for (size_t i = 0u; i < val.arrayVal.size(); ++i) {
                    const FV& el = val.arrayVal[i];
                    if (firstIsNum) {
                        if (!isNumberKind(el)) {
                            outError = "Invalid plugin tag field: " + key;
                            return PluginStatus::InvalidManifest;
                        }
                    } else {
                        if (el.kind != K::String || el.strVal.empty() || !isWellFormedUtf8(el.strVal)) {
                            outError = "Invalid plugin tag field: " + key;
                            return PluginStatus::InvalidManifest;
                        }
                    }
                    for (size_t j = 0u; j < i; ++j) {
                        if (sameScalarValue(val.arrayVal[j], el)) {
                            outError = "Invalid plugin tag field: " + key;
                            return PluginStatus::InvalidManifest;
                        }
                    }
                }
                normFields.objectVal.emplace_back(key, val);
            } else {
                outError = "Invalid plugin tag field: " + key;
                return PluginStatus::InvalidManifest;
            }
        }
    }

    // 2. Validate fieldOptions and derive ranges & units
    FV normFieldOpts{};
    normFieldOpts.kind = K::Object;
    FV normRanges{};
    normRanges.kind = K::Object;
    FV normUnits{};
    normUnits.kind = K::Object;

    if (const FV* foIn = tagFv.findKey("fieldOptions"); foIn && foIn->kind != K::Undefined) {
        if (foIn->kind != K::Object) {
            outError = "Invalid plugin tag field options";
            return PluginStatus::InvalidTagOption;
        }
        for (const auto& [key, o] : foIn->objectVal) {
            const FV* def = normFields.findKey(key);
            if (!def || o.kind != K::Object) {
                outError = "Invalid plugin tag field option: " + key;
                return PluginStatus::InvalidTagOption;
            }
            const bool isNumDef = isNumberKind(*def);
            bool hasMin = false, hasMax = false, isInt = false;
            f64 minV = 0.0, maxV = 0.0;
            FV entry{};
            entry.kind = K::Object;

            for (const auto& [ok, ov] : o.objectVal) {
                if (!isAllowedKey(ok, {"unit", "minimum", "maximum", "integer", "visibleWhen"})) {
                    outError = "Invalid plugin tag field option: " + key;
                    return PluginStatus::InvalidTagOption;
                }
                if (ov.kind == K::Undefined) continue;
                if (ok == "unit") {
                    if (ov.kind != K::String || !isWellFormedUtf8(ov.strVal)) {
                        outError = "Invalid plugin tag field option: " + key;
                        return PluginStatus::InvalidTagOption;
                    }
                    entry.objectVal.emplace_back(ok, ov);
                    normUnits.objectVal.emplace_back(key, ov);
                } else if (ok == "integer") {
                    if (ov.kind != K::Bool || (ov.boolVal && !isNumDef)) {
                        outError = "Invalid plugin tag field option: " + key;
                        return PluginStatus::InvalidTagOption;
                    }
                    isInt = ov.boolVal;
                    entry.objectVal.emplace_back(ok, ov);
                } else if (ok == "minimum") {
                    if (!isNumDef || !asFiniteNumber(ov, minV)) {
                        outError = "Invalid plugin tag field option: " + key;
                        return PluginStatus::InvalidTagOption;
                    }
                    hasMin = true;
                    entry.objectVal.emplace_back(ok, ov);
                } else if (ok == "maximum") {
                    if (!isNumDef || !asFiniteNumber(ov, maxV)) {
                        outError = "Invalid plugin tag field option: " + key;
                        return PluginStatus::InvalidTagOption;
                    }
                    hasMax = true;
                    entry.objectVal.emplace_back(ok, ov);
                } else if (ok == "visibleWhen") {
                    if (ov.kind != K::Object) {
                        outError = "Invalid plugin tag visibleWhen: " + key;
                        return PluginStatus::InvalidTagOption;
                    }
                    const FV* wf = ov.findKey("field");
                    const FV* weq = ov.findKey("equals");
                    const FV* win = ov.findKey("in");
                    const bool hasEq = weq != nullptr;
                    const bool hasIn = win != nullptr;
                    for (const auto& [wk, _] : ov.objectVal) {
                        if (!isAllowedKey(wk, {"field", "equals", "in"})) {
                            outError = "Invalid plugin tag visibleWhen: " + key;
                            return PluginStatus::InvalidTagOption;
                        }
                    }
                    if (!wf || wf->kind != K::String || wf->strVal == key || hasEq == hasIn) {
                        outError = "Invalid plugin tag visibleWhen: " + key;
                        return PluginStatus::InvalidTagOption;
                    }
                    const FV* refDef = normFields.findKey(wf->strVal);
                    if (!refDef) {
                        outError = "Invalid plugin tag visibleWhen: " + key;
                        return PluginStatus::InvalidTagOption;
                    }
                    auto validVal = [&](const FV& v) -> bool {
                        if (refDef->kind == K::Array) return arrayContainsScalar(*refDef, v);
                        if (isNumberKind(*refDef)) return isNumberKind(v);
                        return v.kind == refDef->kind;
                    };
                    FV normW{};
                    normW.kind = K::Object;
                    normW.objectVal.emplace_back("field", *wf);
                    if (hasEq) {
                        if (!validVal(*weq)) {
                            outError = "Invalid plugin tag visibleWhen value: " + key;
                            return PluginStatus::InvalidTagOption;
                        }
                        normW.objectVal.emplace_back("equals", *weq);
                    } else {
                        if (win->kind != K::Array || win->arrayVal.empty()) {
                            outError = "Invalid plugin tag visibleWhen value: " + key;
                            return PluginStatus::InvalidTagOption;
                        }
                        for (const auto& iv : win->arrayVal) {
                            if (!validVal(iv)) {
                                outError = "Invalid plugin tag visibleWhen value: " + key;
                                return PluginStatus::InvalidTagOption;
                            }
                        }
                        normW.objectVal.emplace_back("in", *win);
                    }
                    entry.objectVal.emplace_back("visibleWhen", std::move(normW));
                }
            }
            if (hasMin && hasMax && minV > maxV) {
                outError = "Invalid plugin tag field option: " + key;
                return PluginStatus::InvalidTagOption;
            }
            if (hasMin || hasMax || isInt) {
                FV rng{};
                rng.kind = K::Object;
                if (hasMin) rng.objectVal.emplace_back("min", FV::makeNumber(minV));
                if (hasMax) rng.objectVal.emplace_back("max", FV::makeNumber(maxV));
                if (isInt) rng.objectVal.emplace_back("int", FV::makeBool(true));
                normRanges.objectVal.emplace_back(key, std::move(rng));
            }
            normFieldOpts.objectVal.emplace_back(key, std::move(entry));
        }
    }

    // 3. Validate vectors
    FV normVectors{};
    normVectors.kind = K::Array;
    if (const FV* vIn = tagFv.findKey("vectors"); vIn && vIn->kind != K::Undefined) {
        if (vIn->kind != K::Array) {
            outError = "Invalid plugin tag vectors";
            return PluginStatus::InvalidTagOption;
        }
        std::unordered_set<std::string_view> used;
        for (const auto& v : vIn->arrayVal) {
            if (v.kind != K::Object) {
                outError = "Invalid plugin tag vector";
                return PluginStatus::InvalidTagOption;
            }
            for (const auto& [vk, vv] : v.objectVal) {
                if (!isAllowedKey(vk, {"label", "unit", "fields"})) {
                    outError = "Invalid plugin tag vector";
                    return PluginStatus::InvalidTagOption;
                }
                if (vv.kind == K::Undefined) continue;
            }
            const FV* lbl = v.findKey("label");
            const FV* unit = v.findKey("unit");
            const FV* flds = v.findKey("fields");
            if (!lbl || lbl->kind != K::String || doc::isWhitespaceOnlyUtf8(lbl->strVal) || !isWellFormedUtf8(lbl->strVal)) {
                outError = "Invalid plugin tag vector";
                return PluginStatus::InvalidTagOption;
            }
            if (unit && unit->kind != K::Undefined && (unit->kind != K::String || !isWellFormedUtf8(unit->strVal))) {
                outError = "Invalid plugin tag vector";
                return PluginStatus::InvalidTagOption;
            }
            if (!flds || flds->kind != K::Array || flds->arrayVal.size() != 3u) {
                outError = "Invalid plugin tag vector";
                return PluginStatus::InvalidTagOption;
            }
            std::string_view fnames[3];
            for (size_t i = 0u; i < 3u; ++i) {
                if (flds->arrayVal[i].kind != K::String) {
                    outError = "Invalid plugin tag vector";
                    return PluginStatus::InvalidTagOption;
                }
                fnames[i] = flds->arrayVal[i].strVal;
                const FV* def = normFields.findKey(fnames[i]);
                if (!def || !isNumberKind(*def) || used.contains(fnames[i])) {
                    outError = "Invalid plugin tag vector";
                    return PluginStatus::InvalidTagOption;
                }
            }
            if (fnames[0] == fnames[1] || fnames[0] == fnames[2] || fnames[1] == fnames[2]) {
                outError = "Invalid plugin tag vector";
                return PluginStatus::InvalidTagOption;
            }
            for (auto fn : fnames) used.insert(fn);
            FV nv{};
            nv.kind = K::Object;
            nv.objectVal.emplace_back("label", *lbl);
            if (unit && unit->kind == K::String) nv.objectVal.emplace_back("unit", *unit);
            nv.objectVal.emplace_back("fields", *flds);
            normVectors.arrayVal.push_back(std::move(nv));
        }
    }

    outMetaFv.kind = K::Object;
    outMetaFv.objectVal.emplace_back("fields", std::move(normFields));
    outMetaFv.objectVal.emplace_back("fieldOptions", std::move(normFieldOpts));
    outMetaFv.objectVal.emplace_back("ranges", std::move(normRanges));
    outMetaFv.objectVal.emplace_back("units", std::move(normUnits));
    outMetaFv.objectVal.emplace_back("vectors", std::move(normVectors));
    outMetaFv.objectVal.emplace_back("multiple", FV::makeBool(multiple));
    outMetaFv.objectVal.emplace_back("inherit", FV::makeString(std::move(inherit)));
    return PluginStatus::Ok;
}

PluginStatus validatePluginTagParams(const FV& tagDeclFv,
                                     const FV& valuesFv,
                                     bool bestEffort,
                                     FV& outNormalized,
                                     std::string& outError) {
    outNormalized = FV{};
    outError.clear();
    if (tagDeclFv.kind != K::Object || valuesFv.kind != K::Object) {
        outError = "Invalid plugin tag parameters";
        return PluginStatus::InvalidTagParams;
    }
    const FV* fields = tagDeclFv.findKey("fields");
    const FV* ranges = tagDeclFv.findKey("ranges");
    const FV* fieldOptions = tagDeclFv.findKey("fieldOptions");

    outNormalized.kind = K::Object;
    if (fields && fields->kind == K::Object) {
        outNormalized.objectVal.reserve(fields->objectVal.size());
        for (const auto& [k, def] : fields->objectVal) {
            if (def.kind == K::Array && !def.arrayVal.empty()) {
                outNormalized.objectVal.emplace_back(k, def.arrayVal.front());
            } else {
                outNormalized.objectVal.emplace_back(k, def);
            }
        }
    }

    auto checkValue = [&](const std::string& k, const FV& def, const FV& v, bool& skip) -> PluginStatus {
        skip = false;
        if (def.kind == K::Array) {
            if (!arrayContainsScalar(def, v)) {
                if (bestEffort && !def.arrayVal.empty() && sameScalarType(v, def.arrayVal.front())) {
                    skip = true;
                    return PluginStatus::Ok;
                }
                outError = "Invalid plugin tag parameter: " + k;
                return PluginStatus::InvalidTagParams;
            }
        } else {
            if (isNumberKind(def)) {
                if (!isNumberKind(v)) {
                    outError = "Invalid plugin tag parameter: " + k;
                    return PluginStatus::InvalidTagParams;
                }
            } else if (v.kind != def.kind) {
                outError = "Invalid plugin tag parameter: " + k;
                return PluginStatus::InvalidTagParams;
            }
        }
        f64 num = 0.0;
        const bool isNum = asFiniteNumber(v, num);
        if (ranges && ranges->kind == K::Object) {
            if (const FV* r = ranges->findKey(k); r && r->kind == K::Object && isNum) {
                f64 b = 0.0;
                if (const FV* mn = r->findKey("min"); mn && asFiniteNumber(*mn, b) && num < b) {
                    outError = "Plugin tag parameter outside range: " + k;
                    return PluginStatus::InvalidTagParams;
                }
                if (const FV* mx = r->findKey("max"); mx && asFiniteNumber(*mx, b) && num > b) {
                    outError = "Plugin tag parameter outside range: " + k;
                    return PluginStatus::InvalidTagParams;
                }
                if (const FV* iv = r->findKey("int"); iv && iv->kind == K::Bool && iv->boolVal && std::trunc(num) != num) {
                    outError = "Plugin tag parameter outside range: " + k;
                    return PluginStatus::InvalidTagParams;
                }
            }
        }
        if (fieldOptions && fieldOptions->kind == K::Object) {
            if (const FV* o = fieldOptions->findKey(k); o && o->kind == K::Object && isNum) {
                f64 b = 0.0;
                if (const FV* mn = o->findKey("minimum"); mn && asFiniteNumber(*mn, b) && num < b) {
                    outError = "Plugin tag parameter outside range: " + k;
                    return PluginStatus::InvalidTagParams;
                }
                if (const FV* mx = o->findKey("maximum"); mx && asFiniteNumber(*mx, b) && num > b) {
                    outError = "Plugin tag parameter outside range: " + k;
                    return PluginStatus::InvalidTagParams;
                }
                if (const FV* iv = o->findKey("integer"); iv && iv->kind == K::Bool && iv->boolVal) {
                    i64 si = 0;
                    if (!asSafeInteger(v, si)) {
                        outError = "Plugin tag parameter outside range: " + k;
                        return PluginStatus::InvalidTagParams;
                    }
                }
            }
        }
        return PluginStatus::Ok;
    };

    for (const auto& [k, v] : valuesFv.objectVal) {
        const FV* def = (fields && fields->kind == K::Object) ? fields->findKey(k) : nullptr;
        if (!def) {
            if (bestEffort) continue;
            outError = "Unknown plugin tag parameter: " + k;
            return PluginStatus::InvalidTagParams;
        }
        bool skip = false;
        const auto st = checkValue(k, *def, v, skip);
        if (st != PluginStatus::Ok) return st;
        if (!skip) setOrReplaceKey(outNormalized, k, v);
    }

    return PluginStatus::Ok;
}

PluginStatus validateManifest(const FV& manifestFv,
                              std::string_view expectedDirId,
                              std::span<const std::string_view> existingObjectTypes,
                              std::span<const std::string_view> existingTagKinds,
                              std::string& outError,
                              bool requireCanonical) {
    outError.clear();
    if (manifestFv.kind != K::Object) {
        outError = "Invalid plugin manifest";
        return PluginStatus::InvalidManifest;
    }
    auto readOptStr = [&](std::string_view key, std::string_view& out, bool& present) -> bool {
        const FV* v = manifestFv.findKey(key);
        if (!v || v->kind == K::Undefined) { present = false; out = {}; return true; }
        if (v->kind != K::String) return false;
        present = true;
        out = v->strVal;
        return true;
    };

    std::string_view id, name, version, description, entry, icon, color, module;
    bool hasId = false, hasName = false, hasVer = false, hasDesc = false;
    bool hasEntry = false, hasIcon = false, hasColor = false, hasModule = false;
    if (!readOptStr("id", id, hasId) || !readOptStr("name", name, hasName) ||
        !readOptStr("version", version, hasVer) || !readOptStr("description", description, hasDesc) ||
        !readOptStr("entry", entry, hasEntry) || !readOptStr("icon", icon, hasIcon) ||
        !readOptStr("color", color, hasColor) || !readOptStr("module", module, hasModule)) {
        outError = "Invalid plugin manifest string property";
        return PluginStatus::InvalidManifest;
    }
    if (!hasId || !isValidPluginId(id)) {
        outError = "Invalid plugin id";
        return PluginStatus::InvalidManifest;
    }
    if (!expectedDirId.empty() && id != expectedDirId) {
        outError = "Plugin id must match its directory";
        return PluginStatus::InvalidManifest;
    }
    const bool canonical = requireCanonical || hasModule;
    if (canonical) {
        if (!hasModule || module.empty() || !isSafeLocalAssetPath(module) || (hasEntry && !entry.empty() && entry != module)) {
            outError = "Invalid plugin module";
            return PluginStatus::InvalidManifest;
        }
        if (!hasName || name.empty() || doc::isWhitespaceOnlyUtf8(name)) {
            outError = "Invalid plugin manifest";
            return PluginStatus::InvalidManifest;
        }
    }
    if (hasEntry && !entry.empty() && !isSafeLocalAssetPath(entry)) {
        outError = "Invalid plugin asset path";
        return PluginStatus::InvalidManifest;
    }
    if (hasIcon && !icon.empty() && !isSafeLocalAssetPath(icon)) {
        outError = "Invalid plugin asset path";
        return PluginStatus::InvalidManifest;
    }
    if (const FV* en = manifestFv.findKey("enabled"); en && en->kind != K::Undefined && en->kind != K::Bool) {
        outError = "Invalid plugin enabled flag";
        return PluginStatus::InvalidManifest;
    }
    if (const FV* assets = manifestFv.findKey("assets"); assets && assets->kind != K::Undefined) {
        if (assets->kind != K::Array) {
            outError = "Invalid plugin assets";
            return PluginStatus::InvalidManifest;
        }
        for (const auto& a : assets->arrayVal) {
            if (a.kind != K::String || !isSafeLocalAssetPath(a.strVal)) {
                outError = "Invalid plugin asset path";
                return PluginStatus::InvalidManifest;
            }
        }
    }
    if (const FV* rts = manifestFv.findKey("recordTypes"); rts && rts->kind != K::Undefined) {
        if (rts->kind != K::Object) {
            outError = "Invalid plugin record types";
            return PluginStatus::InvalidManifest;
        }
        for (const auto& [rk, rv] : rts->objectVal) {
            i64 rt = -1;
            if (!isValidHex32(rk) || !asSafeInteger(rv, rt) || !isValidRecordType(rt)) {
                outError = "Invalid plugin record types";
                return PluginStatus::InvalidManifest;
            }
        }
    }
    if (const FV* cmds = manifestFv.findKey("commands"); cmds && cmds->kind != K::Undefined) {
        if (cmds->kind != K::Array) {
            outError = "Invalid plugin commands";
            return PluginStatus::InvalidManifest;
        }
        std::unordered_set<std::string_view> seenCmds;
        for (const auto& c : cmds->arrayVal) {
            std::string_view cname, targetCmd;
            if (c.kind == K::String) {
                cname = c.strVal;
            } else if (c.kind == K::Object) {
                const FV* nm = c.findKey("name");
                if (!nm || nm->kind != K::String) {
                    outError = "Invalid plugin command property";
                    return PluginStatus::InvalidManifest;
                }
                cname = nm->strVal;
                if (const FV* d = c.findKey("description"); d && d->kind != K::Undefined && d->kind != K::String) {
                    outError = "Invalid plugin command property";
                    return PluginStatus::InvalidManifest;
                }
                if (const FV* tc = c.findKey("targetCommand"); tc && tc->kind != K::Undefined) {
                    if (tc->kind != K::String) {
                        outError = "Invalid plugin command property";
                        return PluginStatus::InvalidManifest;
                    }
                    targetCmd = tc->strVal;
                }
                if (const FV* t = c.findKey("target"); t && t->kind != K::Undefined) {
                    if (t->kind != K::String || (!targetCmd.empty() && targetCmd != t->strVal)) {
                        outError = "Invalid plugin command target";
                        return PluginStatus::InvalidManifest;
                    }
                    targetCmd = t->strVal;
                }
                if (const FV* sch = c.findKey("inputSchema"); sch && sch->kind != K::Undefined && sch->kind != K::Object) {
                    outError = "Invalid plugin command schema";
                    return PluginStatus::InvalidManifest;
                }
                if (const FV* ro = c.findKey("readOnly"); ro && ro->kind != K::Undefined && ro->kind != K::Bool) {
                    outError = "Invalid plugin command readOnly flag";
                    return PluginStatus::InvalidManifest;
                }
            } else {
                outError = "Invalid plugin command declaration";
                return PluginStatus::InvalidManifest;
            }
            if (!isValidCommandName(cname) || !seenCmds.insert(cname).second ||
                (!targetCmd.empty() && !isValidCommandName(targetCmd))) {
                outError = "Invalid or duplicate plugin command";
                return PluginStatus::DuplicateDeclaration;
            }
        }
    }

    // Validate objects
    const FV* objs = manifestFv.findKey("objects");
    if (canonical && (!objs || objs->kind != K::Array)) {
        outError = "Invalid plugin object declarations";
        return PluginStatus::InvalidManifest;
    }
    if (objs && objs->kind != K::Undefined) {
        if (objs->kind != K::Array) {
            outError = "Invalid plugin object declarations";
            return PluginStatus::InvalidManifest;
        }
        std::unordered_set<std::string_view> seenTypes;
        for (const auto& o : objs->arrayVal) {
            std::string_view typeName;
            if (o.kind == K::String) {
                if (canonical) {
                    outError = "Invalid plugin object type";
                    return PluginStatus::InvalidManifest;
                }
                typeName = o.strVal;
            } else if (o.kind == K::Object) {
                const FV* tp = o.findKey("type");
                if (!tp && !canonical) tp = o.findKey("kind");
                if (!tp || tp->kind != K::String) {
                    outError = "Invalid plugin object type";
                    return PluginStatus::InvalidManifest;
                }
                typeName = tp->strVal;
                if (canonical || o.findKey("fields")) {
                    const FV* oname = o.findKey("name");
                    const FV* ofields = o.findKey("fields");
                    if (!oname || oname->kind != K::String || doc::isWhitespaceOnlyUtf8(oname->strVal) ||
                        !ofields || ofields->kind != K::Object) {
                        outError = "Invalid plugin object definition";
                        return PluginStatus::InvalidManifest;
                    }
                    if (!validateObjectFieldOptions(*ofields, o.findKey("fieldOptions"), outError)) {
                        return PluginStatus::InvalidTagOption;
                    }
                    if (const FV* dis = o.findKey("disable"); dis && dis->kind != K::Undefined && dis->kind != K::Bool) {
                        outError = "Invalid plugin disable control";
                        return PluginStatus::InvalidManifest;
                    }
                    if (const FV* tf = o.findKey("textFields"); tf && tf->kind != K::Undefined) {
                        if (tf->kind != K::Array) {
                            outError = "Invalid plugin text fields";
                            return PluginStatus::InvalidManifest;
                        }
                        for (const auto& fk : tf->arrayVal) {
                            if (fk.kind != K::String) {
                                outError = "Invalid plugin text fields";
                                return PluginStatus::InvalidManifest;
                            }
                            const FV* fv = ofields->findKey(fk.strVal);
                            if (!fv || fv->kind != K::String) {
                                outError = "Invalid plugin text fields";
                                return PluginStatus::InvalidManifest;
                            }
                        }
                    }
                    if (const FV* ba = o.findKey("breakAfter"); ba && ba->kind != K::Undefined) {
                        if (ba->kind != K::Array) {
                            outError = "Invalid plugin spacing";
                            return PluginStatus::InvalidManifest;
                        }
                        for (const auto& bk : ba->arrayVal) {
                            if (bk.kind != K::String || !ofields->findKey(bk.strVal)) {
                                outError = "Invalid plugin spacing";
                                return PluginStatus::InvalidManifest;
                            }
                        }
                    }
                    if (const FV* pr = o.findKey("parameterResets"); pr && pr->kind != K::Undefined) {
                        if (pr->kind != K::Object) {
                            outError = "Invalid plugin parameter resets";
                            return PluginStatus::InvalidManifest;
                        }
                        for (const auto& [pk, patch] : pr->objectVal) {
                            if (!ofields->findKey(pk) || patch.kind != K::Object) {
                                outError = "Invalid plugin parameter reset";
                                return PluginStatus::InvalidManifest;
                            }
                            for (const auto& [rk, rv] : patch.objectVal) {
                                const FV* def = ofields->findKey(rk);
                                if (!def || !sameScalarType(rv, *def) || (isNumberKind(*def) && !isNumberKind(rv))) {
                                    outError = "Invalid plugin parameter reset";
                                    return PluginStatus::InvalidManifest;
                                }
                            }
                        }
                    }
                    for (const auto& [_, fv] : ofields->objectVal) {
                        const bool validScalar = isNumberKind(fv) || fv.kind == K::Bool || fv.kind == K::String;
                        bool validArr = false;
                        if (fv.kind == K::Array && !fv.arrayVal.empty()) {
                            validArr = std::all_of(fv.arrayVal.begin(), fv.arrayVal.end(), [](const FV& el) {
                                return el.kind == K::String || isNumberKind(el);
                            });
                        }
                        if (!validScalar && !validArr) {
                            outError = "Invalid plugin field";
                            return PluginStatus::InvalidManifest;
                        }
                    }
                }
            } else {
                outError = "Invalid plugin object declaration";
                return PluginStatus::InvalidManifest;
            }
            if (!isValidObjectType(typeName) || !seenTypes.insert(typeName).second) {
                outError = "Invalid or duplicate plugin object type";
                return PluginStatus::DuplicateDeclaration;
            }
            for (auto ex : existingObjectTypes) {
                if (ex == typeName) {
                    outError = "Plugin object type is already registered: " + std::string(typeName);
                    return PluginStatus::DuplicateDeclaration;
                }
            }
        }
    }

    // Validate tags
    if (const FV* tags = manifestFv.findKey("tags"); tags && tags->kind != K::Undefined) {
        if (tags->kind != K::Array) {
            outError = "Invalid plugin tags";
            return PluginStatus::InvalidManifest;
        }
        std::unordered_set<std::string_view> seenTags;
        for (const auto& t : tags->arrayVal) {
            std::string_view kind;
            if (t.kind == K::String) {
                if (canonical) {
                    outError = "Invalid plugin tags";
                    return PluginStatus::InvalidManifest;
                }
                kind = t.strVal;
            } else if (t.kind == K::Object) {
                const FV* kv = t.findKey("kind");
                if (!kv || kv->kind != K::String) {
                    outError = "Invalid plugin tag kind";
                    return PluginStatus::InvalidManifest;
                }
                kind = kv->strVal;
                if (canonical) {
                    const FV* tn = t.findKey("name");
                    const FV* tt = t.findKey("text");
                    const auto u16Len = (tt && tt->kind == K::String) ? fields::utf16LengthUtf8(tt->strVal) : std::nullopt;
                    if (!tn || tn->kind != K::String || doc::isWhitespaceOnlyUtf8(tn->strVal) ||
                        !u16Len || *u16Len > 2u) {
                        outError = "Invalid plugin tags";
                        return PluginStatus::InvalidManifest;
                    }
                    FV metaOut{};
                    const auto st = validatePluginTagDeclaration(t, metaOut, outError);
                    if (st != PluginStatus::Ok) return st;
                } else if (t.findKey("fields") || t.findKey("fieldOptions") || t.findKey("ranges") ||
                           t.findKey("vectors") || t.findKey("multiple") || t.findKey("inherit")) {
                    FV metaOut{};
                    const auto st = validatePluginTagDeclaration(t, metaOut, outError);
                    if (st != PluginStatus::Ok) return st;
                }
            } else {
                outError = "Invalid plugin tag declaration";
                return PluginStatus::InvalidManifest;
            }
            if (!isValidTagKind(kind) || !seenTags.insert(kind).second) {
                outError = "Invalid or duplicate plugin tag kind";
                return PluginStatus::DuplicateDeclaration;
            }
            for (auto ex : existingTagKinds) {
                if (ex == kind) {
                    outError = "Plugin tag kind is already registered: " + std::string(kind);
                    return PluginStatus::DuplicateDeclaration;
                }
            }
        }
    }

    return PluginStatus::Ok;
}

PluginStatus validatePluginCatalogue(const FV& pathsFv, std::string& outError) {
    outError.clear();
    if (pathsFv.kind != K::Array || pathsFv.arrayVal.size() > 256u) {
        outError = "Invalid plugin catalogue";
        return PluginStatus::InvalidManifest;
    }
    std::unordered_set<std::string_view> seen;
    for (const auto& item : pathsFv.arrayVal) {
        if (item.kind != K::String) {
            outError = "Invalid plugin catalogue";
            return PluginStatus::InvalidManifest;
        }
        const std::string_view p = item.strVal;
        constexpr std::string_view suffix = "/plugin.json";
        if (p.size() <= suffix.size() || !p.ends_with(suffix)) {
            outError = "Invalid plugin catalogue";
            return PluginStatus::InvalidManifest;
        }
        const std::string_view pid = p.substr(0u, p.size() - suffix.size());
        if (!isValidPluginId(pid) || !seen.insert(p).second) {
            outError = "Invalid plugin catalogue";
            return PluginStatus::InvalidManifest;
        }
    }
    return PluginStatus::Ok;
}

PluginStatus validatePluginIconCatalogue(const FV& rowsFv, std::string& outError) {
    outError.clear();
    if (rowsFv.kind != K::Array || rowsFv.arrayVal.size() > 256u) {
        outError = "Invalid plugin icon catalogue";
        return PluginStatus::InvalidManifest;
    }
    std::unordered_set<std::string_view> seen;
    for (const auto& row : rowsFv.arrayVal) {
        if (row.kind != K::Object) {
            outError = "Invalid plugin icon entry";
            return PluginStatus::InvalidManifest;
        }
        const FV* id = row.findKey("id");
        const FV* name = row.findKey("name");
        const FV* icon = row.findKey("icon");
        if (!id || id->kind != K::String || !isValidPluginId(id->strVal) || !seen.insert(id->strVal).second ||
            !name || name->kind != K::String || doc::isWhitespaceOnlyUtf8(name->strVal) ||
            !icon || icon->kind != K::String || !isSafeLocalAssetPath(icon->strVal) ||
            !icon->strVal.starts_with(id->strVal + "/") || !icon->strVal.ends_with(".svg")) {
            outError = "Invalid plugin icon entry";
            return PluginStatus::InvalidManifest;
        }
    }
    return PluginStatus::Ok;
}

PluginStatus validatePluginRecordValue(std::string_view keyHex32,
                                       i64 recordType,
                                       const FV* manifestRecordTypes,
                                       const FV& valueFv,
                                       std::string& outError) {
    outError.clear();
    if (!isValidHex32(keyHex32) || !isValidRecordType(recordType)) {
        outError = "Invalid plugin record";
        return PluginStatus::InvalidRecord;
    }
    if (manifestRecordTypes && manifestRecordTypes->kind == K::Object) {
        if (const FV* declared = manifestRecordTypes->findKey(keyHex32)) {
            i64 dt = -1;
            if (!asSafeInteger(*declared, dt) || dt != recordType) {
                outError = "Wrong plugin HASH record type";
                return PluginStatus::RecordTypeMismatch;
            }
        }
    }
    if (recordType == 7) {
        if (valueFv.kind != K::String) {
            outError = "Invalid plugin record value";
            return PluginStatus::InvalidRecord;
        }
        return PluginStatus::Ok;
    }
    if (recordType == 0 && valueFv.kind == K::TypedBytes && valueFv.typedVal.arrayKind == 0u) {
        return PluginStatus::Ok;
    }
    if (valueFv.kind != K::Array) {
        outError = "Invalid plugin record value";
        return PluginStatus::InvalidRecord;
    }
    for (const auto& el : valueFv.arrayVal) {
        if (recordType == 4) {
            if (el.kind != K::String || !isValidHex32(el.strVal)) {
                outError = "Invalid plugin record value";
                return PluginStatus::InvalidRecord;
            }
        } else {
            f64 num = 0.0;
            if (!asFiniteNumber(el, num)) {
                outError = "Invalid plugin record value";
                return PluginStatus::InvalidRecord;
            }
            if (recordType == 0 && (std::trunc(num) != num || num < 0.0 || num > 255.0)) {
                outError = "Invalid plugin record value";
                return PluginStatus::InvalidRecord;
            }
            if (recordType == 3 && (std::trunc(num) != num || num < 0.0 || num > 4294967295.0)) {
                outError = "Invalid plugin record value";
                return PluginStatus::InvalidRecord;
            }
        }
    }
    return PluginStatus::Ok;
}

PluginStatus planPluginTagSet(const FV& tagDeclFv,
                              std::string_view kind,
                              u32 targetCount,
                              bool enabled,
                              bool add,
                              std::optional<std::string_view> uidHex32,
                              const FV* changesFv,
                              std::span<const ExistingTagSummary> existingTags,
                              std::vector<TagTargetPlan>& outPlan,
                              std::string& outError) {
    outPlan.clear();
    outError.clear();
    if (targetCount == 0u || tagDeclFv.kind != K::Object || !isValidTagKind(kind)) {
        outError = "Invalid plugin tag targets";
        return PluginStatus::InvalidTagParams;
    }
    if (!enabled && changesFv != nullptr && changesFv->kind != K::Undefined) {
        outError = "Removing a tag cannot set parameters";
        return PluginStatus::InvalidTagParams;
    }
    if (uidHex32 && !isValidHex32(*uidHex32)) {
        outError = "Invalid plugin tag UID";
        return PluginStatus::InvalidTagParams;
    }
    const FV* multFv = tagDeclFv.findKey("multiple");
    const bool multiple = (multFv && multFv->kind == K::Bool && multFv->boolVal);
    if (add && (!enabled || !multiple || uidHex32.has_value())) {
        outError = "Adding another tag instance requires a multiple-instance tag";
        return PluginStatus::InvalidTagParams;
    }
    FV emptyObj{};
    emptyObj.kind = K::Object;
    if (changesFv && changesFv->kind != K::Undefined) {
        FV checkOut{};
        const auto st = validatePluginTagParams(tagDeclFv, *changesFv, false, checkOut, outError);
        if (st != PluginStatus::Ok) return st;
    }

    // Index existing tags matching `kind` by targetIndex in O(N + M)
    std::vector<u32> bucketHead(targetCount, kInvalidU32);
    std::vector<u32> bucketTail(targetCount, kInvalidU32);
    std::vector<u32> nextSame(existingTags.size(), kInvalidU32);
    for (u32 ei = 0u; ei < existingTags.size(); ++ei) {
        const auto& ex = existingTags[ei];
        if (ex.kind != kind || ex.targetIndex >= targetCount) continue;
        if (bucketHead[ex.targetIndex] == kInvalidU32) {
            bucketHead[ex.targetIndex] = bucketTail[ex.targetIndex] = ei;
        } else {
            nextSame[bucketTail[ex.targetIndex]] = ei;
            bucketTail[ex.targetIndex] = ei;
        }
    }

    auto findMatched = [&](u32 ti) -> u32 {
        for (u32 ei = bucketHead[ti]; ei != kInvalidU32; ei = nextSame[ei]) {
            if (!uidHex32 || existingTags[ei].uid == *uidHex32) return ei;
        }
        return kInvalidU32;
    };

    outPlan.reserve(targetCount);
    for (u32 ti = 0u; ti < targetCount; ++ti) {
        TagTargetPlan row{};
        row.targetIndex = ti;
        if (enabled) {
            if (add) {
                const auto st = validatePluginTagParams(tagDeclFv, changesFv ? *changesFv : emptyObj, false, row.normalizedParams, outError);
                if (st != PluginStatus::Ok) return st;
                row.action = TagPlanAction::Add;
                outPlan.push_back(std::move(row));
                continue;
            }
            const u32 matched = findMatched(ti);
            if (uidHex32 && matched == kInvalidU32) {
                outError = "Plugin tag not found";
                return PluginStatus::TagNotFound;
            }
            FV merged{};
            merged.kind = K::Object;
            if (matched != kInvalidU32 && existingTags[matched].params && existingTags[matched].params->kind == K::Object) {
                merged = *existingTags[matched].params;
            }
            if (changesFv && changesFv->kind == K::Object) {
                for (const auto& [ck, cv] : changesFv->objectVal) {
                    setOrReplaceKey(merged, ck, cv);
                }
            }
            const auto st = validatePluginTagParams(tagDeclFv, merged, false, row.normalizedParams, outError);
            if (st != PluginStatus::Ok) return st;
            if (matched == kInvalidU32) {
                row.action = TagPlanAction::Add;
            } else {
                row.matchedTag = matched;
                const FV& prev = existingTags[matched].params ? *existingTags[matched].params : emptyObj;
                row.action = author::sameFrameValue(prev, row.normalizedParams) ? TagPlanAction::Noop : TagPlanAction::Update;
            }
            outPlan.push_back(std::move(row));
        } else {
            const u32 matched = findMatched(ti);
            if (matched != kInvalidU32) {
                row.action = TagPlanAction::Remove;
                row.matchedTag = matched;
            } else {
                row.action = TagPlanAction::Noop;
            }
            outPlan.push_back(std::move(row));
        }
    }
    return PluginStatus::Ok;
}

PluginStatus remapPluginAuthoring(FV& authoringFv,
                                  const author::StringMap& idMap,
                                  const author::StringMap& authorOwnerMap,
                                  const author::StringMap& rootRecordMap,
                                  bool hasRootMap,
                                  const author::StringMap& tagIdMap,
                                  std::span<const std::string_view> availablePluginRefFields,
                                  bool pluginAvailable,
                                  std::span<const std::string_view> availableTagKinds,
                                  std::string& outError) {
    outError.clear();
    if (authoringFv.kind != K::Object) {
        outError = "Invalid authoring object";
        return PluginStatus::InvalidManifest;
    }

    if (FV* ad = authoringFv.findKeyMut("authorData"); ad && ad->kind == K::Object) {
        const auto st = author::remapAuthorEnvelope(*ad, authorOwnerMap, rootRecordMap, hasRootMap, outError);
        if (st != author::AuthorStatus::Ok) return PluginStatus::InvalidRecord;
    }

    if (FV* ic = authoringFv.findKeyMut("instanceCloud"); ic && ic->kind == K::Array) {
        for (auto& row : ic->arrayVal) {
            if (row.kind != K::Object) continue;
            if (FV* src = row.findKeyMut("source"); src && src->kind == K::String) {
                if (const auto* mapped = author::findStringMap(idMap, src->strVal)) {
                    src->strVal = *mapped;
                }
            }
        }
    }

    if (FV* rvs = authoringFv.findKeyMut("recordValues"); rvs && rvs->kind == K::Object) {
        for (auto& [_, r] : rvs->objectVal) {
            if (r.kind != K::Object) continue;
            const FV* tp = r.findKey("type");
            i64 rt = -1;
            if (!tp || !asSafeInteger(*tp, rt) || rt != 4) continue;
            if (FV* val = r.findKeyMut("value"); val && val->kind == K::Array) {
                for (auto& el : val->arrayVal) {
                    if (el.kind == K::String) {
                        if (const auto* mapped = author::findStringMap(idMap, el.strVal)) {
                            el.strVal = *mapped;
                        }
                    }
                }
            }
        }
    }

    if (FV* tags = authoringFv.findKeyMut("tags"); tags && tags->kind == K::Array) {
        for (auto& t : tags->arrayVal) {
            if (t.kind != K::Object) continue;
            if (FV* uid = t.findKeyMut("uid"); uid && uid->kind == K::String) {
                if (const auto* tm = author::findStringMap(tagIdMap, uid->strVal)) {
                    uid->strVal = *tm;
                    continue;
                }
            }
            const FV* kv = t.findKey("kind");
            const std::string_view kstr = (kv && kv->kind == K::String) ? std::string_view(kv->strVal) : std::string_view{};
            const FV* unres = t.findKey("referencesUnresolved");
            const bool alreadyUnres = (unres && unres->kind == K::Bool && unres->boolVal);
            bool knownKind = (kstr == "quad_patch");
            if (!knownKind) {
                for (auto ak : availableTagKinds) {
                    if (ak == kstr) { knownKind = true; break; }
                }
            }
            if (!knownKind || alreadyUnres) {
                if (FV* uid = t.findKeyMut("uid"); uid && uid->kind == K::String) {
                    if (const auto* mapped = author::findStringMap(idMap, uid->strVal)) {
                        uid->strVal = *mapped;
                    }
                }
                if (!idMap.empty()) {
                    setOrReplaceKey(t, "referencesUnresolved", FV::makeBool(true));
                }
            }
        }
    }

    if (FV* plug = authoringFv.findKeyMut("plugin"); plug && plug->kind == K::Object) {
        const FV* unres = authoringFv.findKey("pluginReferencesUnresolved");
        const bool alreadyUnres = (unres && unres->kind == K::Bool && unres->boolVal);
        if (pluginAvailable && !alreadyUnres) {
            if (FV* params = plug->findKeyMut("params"); params && params->kind == K::Object) {
                for (auto& [pk, pv] : params->objectVal) {
                    if (pv.kind != K::String) continue;
                    bool isRef = false;
                    for (auto rf : availablePluginRefFields) {
                        if (rf == pk) { isRef = true; break; }
                    }
                    if (!isRef) continue;
                    if (const auto* mapped = author::findStringMap(idMap, pv.strVal)) {
                        pv.strVal = *mapped;
                    }
                }
            }
        } else if (!idMap.empty()) {
            setOrReplaceKey(authoringFv, "pluginReferencesUnresolved", FV::makeBool(true));
        }
    }

    return PluginStatus::Ok;
}

} // namespace frame::editor::plugin
