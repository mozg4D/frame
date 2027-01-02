#include "editor/material_edit.hpp"
#include "core/sha256.hpp"
#include "core/text_encoding.hpp"
#include "editor/component_selection.hpp"
#include "editor/ungroup.hpp"
#include "editor/fields_contract.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace frame::editor::material {

namespace {

size_t utf8SpaceLen(std::string_view s, size_t i) noexcept {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') return 1u;
    if (i + 1u < s.size() && c == 0xC2u && static_cast<unsigned char>(s[i + 1u]) == 0xA0u) return 2u; // U+00A0 NBSP
    if (i + 2u < s.size()) {
        const unsigned char c1 = static_cast<unsigned char>(s[i + 1u]);
        const unsigned char c2 = static_cast<unsigned char>(s[i + 2u]);
        if (c == 0xEFu && c1 == 0xBBu && c2 == 0xBFu) return 3u; // U+FEFF BOM
        if (c == 0xE3u && c1 == 0x80u && c2 == 0x80u) return 3u; // U+3000 Ideographic space
        if (c == 0xE1u && c1 == 0x9Au && c2 == 0x80u) return 3u; // U+1680 Ogham space
        if (c == 0xE2u && c1 == 0x80u && ((c2 >= 0x80u && c2 <= 0x8Au) || c2 == 0xA8u || c2 == 0xA9u || c2 == 0xAFu)) return 3u;
        if (c == 0xE2u && c1 == 0x81u && c2 == 0x9Fu) return 3u; // U+205F
    }
    return 0u;
}

std::string_view trimWhitespace(std::string_view s) noexcept {
    size_t b = 0;
    size_t e = s.size();
    while (b < e) {
        const size_t n = utf8SpaceLen(s, b);
        if (n == 0u) break;
        b += n;
    }
    while (e > b) {
        size_t step = 0u;
        if (utf8SpaceLen(s, e - 1u) == 1u) step = 1u;
        else if (e - b >= 2u && utf8SpaceLen(s, e - 2u) == 2u) step = 2u;
        else if (e - b >= 3u && utf8SpaceLen(s, e - 3u) == 3u) step = 3u;
        if (step == 0u) break;
        e -= step;
    }
    return s.substr(b, e - b);
}

} // namespace

NumericOptions numericOptions(std::string_view key) noexcept {
    NumericOptions opt{};
    if (key == "ior") {
        opt.min = 1.0; opt.max = 4.0; opt.minStep = 0.01; opt.stepFixed = 0.01;
        opt.prec = 3; opt.hasStepFixed = true; opt.valid = true;
        return opt;
    }
    if (key == "sssRadius") {
        opt.min = MaterialRecord::minRadius; opt.max = MaterialRecord::maxRadius;
        opt.minStep = 0.01; opt.stepFixed = 0.0; opt.prec = 3; opt.hasStepFixed = false; opt.valid = true;
        return opt;
    }
    if (auto sc = MaterialRecord::scalar(key); sc.member != nullptr) {
        opt.min = sc.min;
        opt.max = sc.max;
        opt.minStep = 1.0;
        opt.stepFixed = 1.0;
        opt.prec = 1;
        opt.hasStepFixed = !(key == "emm" || key == "emission");
        opt.valid = true;
        return opt;
    }
    if (key == "normalY") {
        opt.min = -1.0; opt.max = 1.0; opt.minStep = 2.0; opt.stepFixed = 2.0;
        opt.prec = 0; opt.hasStepFixed = true; opt.valid = true;
        return opt;
    }
    if (key == "alphaMode") {
        opt.min = 0.0; opt.max = 2.0; opt.minStep = 1.0; opt.stepFixed = 1.0;
        opt.prec = 0; opt.hasStepFixed = true; opt.valid = true;
        return opt;
    }
    if (key == "opacityChannel" || key == "roughChannel" || key == "metalChannel" || key == "aoChannel") {
        opt.min = 0.0; opt.max = 4.0; opt.minStep = 1.0; opt.stepFixed = 1.0;
        opt.prec = 0; opt.hasStepFixed = true; opt.valid = true;
        return opt;
    }
    return opt;
}

Status setCreateParameter(std::string_view key, f64 value, MaterialRecord& out, std::string& outError) {
    if (out.setNumber(key, value)) return Status::Ok;
    outError = "Invalid material parameter: ";
    outError.append(key);
    return Status::InvalidArgument;
}

Status validateCreate(const hash::FrameValue* paramsObj,
                      std::optional<std::string_view> rawName,
                      bool shelfDefault,
                      u32 existingCount,
                      MaterialRecord& out,
                      std::string& outError) {
    out = MaterialRecord{};
    outError.clear();
    if (rawName && !rawName->empty()) {
        if (!fields::validateNativeNameUtf8(*rawName)) {
            outError = "Invalid material name";
            return Status::InvalidArgument;
        }
        out.name.assign(*rawName);
    } else if (shelfDefault) {
        out.name = ShelfInsert{0, existingCount}.name(0);
    }
    if (paramsObj != nullptr && paramsObj->kind != hash::FrameValue::Kind::Null) {
        if (paramsObj->kind != hash::FrameValue::Kind::Object) {
            outError = "material.create params must be an object";
            return Status::InvalidArgument;
        }
        for (const auto& [key, val] : paramsObj->objectVal) {
            const auto status = setCreateParameter(key, val.asNumber(std::numeric_limits<f64>::quiet_NaN()), out, outError);
            if (status != Status::Ok) return status;
        }
    }
    return Status::Ok;
}

Status validateRename(std::string_view rawName,
                      bool isDefault,
                      std::string& outTrimmed,
                      std::string& outError) {
    outTrimmed.clear();
    outError.clear();
    const std::string_view trimmed = trimWhitespace(rawName);
    if (isDefault || trimmed.empty()) {
        outError = "Choose an editable material and a nonempty name";
        return isDefault ? Status::ImmutableDefault : Status::InvalidArgument;
    }
    if (!fields::validateNativeNameUtf8(trimmed)) {
        outError = "Invalid material name";
        return Status::InvalidArgument;
    }
    outTrimmed.assign(trimmed);
    return Status::Ok;
}

u32 resolveMaterialToken(std::span<const LookupRow> materials, std::string_view token) noexcept {
    if (token.empty()) return kInvalidU32;
    if (auto g = Guid128::fromHex(token)) {
        for (u32 i = 0; i < static_cast<u32>(materials.size()); ++i) {
            if (materials[i].uid == *g) return i;
        }
    }
    u32 idx = 0;
    if (comp_sel::parseStrictU32(token, idx) && idx < materials.size()) {
        return idx;
    }
    for (u32 i = 0; i < static_cast<u32>(materials.size()); ++i) {
        if (materials[i].name == token) return i;
    }
    return kInvalidU32;
}

bool parseTextureSlot(std::string_view raw, u32& outSlot, bool& outNumeric) noexcept {
    outSlot = kInvalidU32;
    outNumeric = false;
    if (raw.size() == 1u && raw[0] >= '0' && raw[0] <= '7') {
        outSlot = static_cast<u32>(raw[0] - '0');
        outNumeric = true;
        return true;
    }
    const std::string s = toLowerAscii(raw);
    if (s == "basecolor" || s == "color" || s == "albedo" || s == "map") outSlot = kMapColor;
    else if (s == "opacity" || s == "alpha" || s == "opacitymap") outSlot = kMapOpacity;
    else if (s == "emissive" || s == "emission" || s == "emissionasset") outSlot = kMapEmission;
    else if (s == "metalrough" || s == "metalroughness" || s == "mr" || s == "metalroughasset") outSlot = kMapMetalRough;
    else if (s == "roughness" || s == "rough" || s == "roughasset") outSlot = kMapRough;
    else if (s == "metalness" || s == "metallic" || s == "metal" || s == "metalasset") outSlot = kMapMetal;
    else if (s == "normal" || s == "bump" || s == "normalasset") outSlot = kMapNormal;
    else if (s == "ao" || s == "occlusion" || s == "aoasset") outSlot = kMapAo;
    else return false;
    return true;
}

bool parseTextureChannel(std::string_view raw, u32& outChannel) noexcept {
    outChannel = kInvalidU32;
    const std::string s = toLowerAscii(raw);
    if (s == "r" || s == "0") outChannel = 0u;
    else if (s == "g" || s == "1") outChannel = 1u;
    else if (s == "b" || s == "2") outChannel = 2u;
    else if (s == "a" || s == "3") outChannel = 3u;
    else if (s == "luminance" || s == "l" || s == "luma" || s == "4") outChannel = 4u;
    else return false;
    return true;
}

Status planAndApplyTextureEdit(MaterialRecord& mat,
                               const TextureEditRequest& req,
                               bool& outChanged,
                               bool& outInitBump,
                               std::string& outError) {
    outChanged = false;
    outInitBump = false;
    outError.clear();
    if (req.slot >= kMapSlotCount) {
        outError = "Unsupported texture slot";
        return Status::InvalidArgument;
    }
    if (req.hasChannel && req.channel > 4u) {
        outError = "Unsupported texture channel";
        return Status::InvalidArgument;
    }
    if (req.isDefault) {
        outError = "Default material is immutable";
        return Status::ImmutableDefault;
    }
    const bool orm = (req.slot == kMapRough || req.slot == kMapMetal || req.slot == kMapAo);
    if ((req.packed && !orm && req.slot != kMapMetalRough) ||
        (req.hasChannel && !orm && req.slot != kMapOpacity)) {
        outError = "This slot does not take a packed/channel option";
        return Status::InvalidArgument;
    }
    if (req.remove) {
        if (req.sourceCount != 0u || req.packed || req.hasChannel) {
            outError = "Remove takes no texture source";
            return Status::InvalidArgument;
        }
    } else if (req.sourceCount != 1u) {
        outError = "Provide exactly one texture URL, base64 or asset UID";
        return Status::InvalidArgument;
    }
    if (req.slot == kMapAo && !req.remove && !req.hasUv && !req.numeric) {
        outError = "AO requires a UV tag";
        return Status::InvalidArgument;
    }
    const f64 prevBump = mat.bump;
    MaterialMapEdit op{};
    op.channel    = req.hasChannel ? req.channel : kInvalidU32;
    op.packed     = req.packed;
    op.uv         = req.hasUv;
    op.load       = req.load;
    op.alpha      = req.alpha;
    op.initNormal = !req.numeric;
    outChanged = mat.editMap(req.slot, req.remove ? kInvalidU32 : req.imageToken,
                             req.remove ? Guid128{} : req.imageGuid, op);
    outInitBump = (prevBump == 0.0 && mat.bump == 100.0);
    return Status::Ok;
}

std::string canonicalPatchCellKey(std::span<const std::string_view> edges) {
    if (edges.empty()) return {};
    std::vector<std::string_view> sorted(edges.begin(), edges.end());
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    size_t total = sorted.size() > 1u ? (sorted.size() - 1u) : 0u;
    for (std::string_view e : sorted) total += e.size();
    std::string out;
    out.reserve(total);
    for (size_t i = 0; i < sorted.size(); ++i) {
        if (i != 0u) out.push_back(',');
        out.append(sorted[i]);
    }
    return out;
}

std::string stripPatchCellKeyPrefix(std::string_view key) {
    std::string result;
    result.reserve(key.size());
    while (!key.empty()) {
        const size_t comma = key.find(',');
        const std::string_view edge = (comma == std::string_view::npos) ? key : key.substr(0u, comma);
        if (!result.empty()) result.push_back(',');
        const size_t bar = edge.find('|');
        result.append(bar == std::string_view::npos ? edge : edge.substr(bar + 1u));
        if (comma == std::string_view::npos) break;
        key.remove_prefix(comma + 1u);
    }
    return result;
}

bool remapPatchCellKey(std::string& key,
                       const std::unordered_map<Guid128, Guid128, Guid128Hash>& guidRemap) {
    if (key.empty() || guidRemap.empty()) return false;
    if (key.find('|') == std::string::npos) return false;
    std::vector<std::string> remappedEdges;
    bool changed = false;
    std::string_view rest(key);
    while (!rest.empty()) {
        const size_t comma = rest.find(',');
        const std::string_view edge = (comma == std::string_view::npos) ? rest : rest.substr(0u, comma);
        const size_t bar = edge.find('|');
        if (bar == std::string_view::npos) {
            remappedEdges.emplace_back(edge);
        } else {
            std::string_view prefix = edge.substr(0u, bar);
            const std::string_view suffix = edge.substr(bar);
            std::string newEdge;
            newEdge.reserve(edge.size());
            bool edgeChanged = false;
            while (!prefix.empty()) {
                const size_t slash = prefix.find('/');
                const std::string_view seg = (slash == std::string_view::npos) ? prefix : prefix.substr(0u, slash);
                if (!newEdge.empty()) newEdge.push_back('/');
                if (const auto parsed = Guid128::fromHex(seg)) {
                    if (const auto it = guidRemap.find(*parsed); it != guidRemap.end() && it->second != *parsed) {
                        newEdge.append(it->second.toHex());
                        edgeChanged = true;
                    } else {
                        newEdge.append(seg);
                    }
                } else {
                    newEdge.append(seg);
                }
                if (slash == std::string_view::npos) break;
                prefix.remove_prefix(slash + 1u);
            }
            newEdge.append(suffix);
            if (edgeChanged) changed = true;
            remappedEdges.push_back(std::move(newEdge));
        }
        if (comma == std::string_view::npos) break;
        rest.remove_prefix(comma + 1u);
    }
    if (!changed) return false;
    std::vector<std::string_view> views;
    views.reserve(remappedEdges.size());
    for (const auto& e : remappedEdges) views.emplace_back(e);
    key = canonicalPatchCellKey(views);
    return true;
}

bool remapPatchCellKeys(std::vector<std::string>& keys,
                        const std::unordered_map<Guid128, Guid128, Guid128Hash>& guidRemap) {
    if (keys.empty() || guidRemap.empty()) return false;
    bool any = false;
    for (auto& k : keys) {
        if (remapPatchCellKey(k, guidRemap)) any = true;
    }
    return any;
}

PatchCellIndex::PatchCellIndex(std::vector<std::string> source) : keys(std::move(source)) {
    byKey.reserve(keys.size() * 2u);
    for (u32 i = 0; i < static_cast<u32>(keys.size()); ++i) {
        if (keys[i].empty()) continue;
        const auto insert = [&](const std::string& k) {
            auto [it, added] = byKey.emplace(k, i);
            if (!added && it->second != i) it->second = kInvalidU32;
        };
        insert(keys[i]);
        if (keys[i].find('|') != std::string::npos) {
            insert(stripPatchCellKeyPrefix(keys[i]));
        }
    }
}

u32 PatchCellIndex::find(std::string_view key) const {
    if (key.empty()) return kInvalidU32;
    const std::string owned(key);
    auto it = byKey.find(owned);
    // A deleted Instance must not transfer its tint to a surviving sibling.
    const size_t edge = key.find('|');
    if (it == byKey.end() && edge != std::string_view::npos && key.find('/') > edge) {
        it = byKey.find(stripPatchCellKeyPrefix(key));
    }
    return it == byKey.end() ? kInvalidU32 : it->second;
}

void resolveTagCells(const PatchCellIndex& index,
                     std::span<const NamedSurfaceSpec> namedSurfaces,
                     std::string_view surfaceName,
                     std::span<const std::string_view> surfaceNames,
                     std::span<const u32> cellIndices,
                     std::span<const std::string_view> cellKeys,
                     ResolvedTagCells& out) {
    out = {};
    std::unordered_set<u32> resolved;
    auto resolveKeyList = [&](std::span<const std::string_view> reqKeys, std::span<const u32> reqCells) {
        if (!reqKeys.empty()) {
            for (std::string_view key : reqKeys) {
                const u32 ci = index.find(key);
                if (ci != kInvalidU32) resolved.insert(ci);
                else out.missingKeys.emplace_back(key);
            }
        } else {
            for (u32 ci : reqCells) {
                if (ci < index.keys.size()) resolved.insert(ci);
                else out.outOfRangeCells.push_back(ci);
            }
        }
    };

    std::vector<std::string_view> surfNames;
    if (!surfaceName.empty()) surfNames.push_back(surfaceName);
    for (std::string_view sn : surfaceNames) {
        if (!sn.empty() && std::find(surfNames.begin(), surfNames.end(), sn) == surfNames.end()) {
            surfNames.push_back(sn);
        }
    }
    for (std::string_view sn : surfNames) {
        const NamedSurfaceSpec* found = nullptr;
        for (const auto& def : namedSurfaces) {
            if (def.name == sn) { found = &def; break; }
        }
        if (!found) {
            out.missingSurfaces.emplace_back(sn);
        } else {
            resolveKeyList(found->cellKeys, found->cellIndices);
        }
    }
    if (!cellKeys.empty() || !cellIndices.empty()) {
        resolveKeyList(cellKeys, cellIndices);
    }

    out.cellIndices.assign(resolved.begin(), resolved.end());
    std::sort(out.cellIndices.begin(), out.cellIndices.end());
}

Status resolveCellsArgument(const PatchCellIndex& index,
                            std::span<const CellArgItem> items,
                            std::vector<u32>& outCells,
                            std::vector<std::string>& outKeys,
                            std::string& outError) {
    outCells.clear();
    outKeys.clear();
    outError.clear();
    if (index.keys.empty()) {
        outError = "Target object has no Spline Patch cells";
        return Status::Unsupported;
    }
    if (items.empty()) {
        outError = "cells must be a non-empty array of cell indices or cell keys";
        return Status::InvalidArgument;
    }
    std::unordered_set<u32> seen;
    seen.reserve(items.size());
    for (const auto& it : items) {
        u32 ci = kInvalidU32;
        if (it.isString) {
            if (it.strVal.empty()) {
                outError = "cells elements must be integer indices or edge-key strings";
                return Status::InvalidArgument;
            }
            ci = index.find(it.strVal);
            if (ci == kInvalidU32) {
                outError = "Unknown or ambiguous cell key: " + std::string(it.strVal);
                return Status::NotFound;
            }
        } else {
            if (it.intVal < 0 || static_cast<u64>(it.intVal) >= index.keys.size()) {
                outError = "Cell index out of range";
                return Status::InvalidArgument;
            }
            ci = static_cast<u32>(it.intVal);
        }
        if (seen.insert(ci).second) {
            outCells.push_back(ci);
            if (!index.keys[ci].empty()) outKeys.push_back(index.keys[ci]);
        }
    }
    std::sort(outCells.begin(), outCells.end());
    return Status::Ok;
}

bool validateNamedSurfaceName(std::string_view name, std::string& outError) {
    outError.clear();
    if (trimWhitespace(name).empty()) {
        outError = "Surface name is required";
        return false;
    }
    if (name == "__proto__" || name == "constructor" || name == "prototype") {
        outError = "Invalid surface name: " + std::string(name);
        return false;
    }
    if (!fields::validateNativeNameUtf8(name)) {
        outError = "Invalid surface name";
        return false;
    }
    return true;
}

DiagnosticReport diagnoseMaterials(std::span<const DiagnosticObjectInput> objects) {
    DiagnosticReport report{};
    const PatchCellIndex emptyIndex;
    for (const auto& obj : objects) {
        ++report.checkedObjects;
        report.checkedSurfaces += static_cast<u32>(obj.surfaces.size());
        report.checkedTags += static_cast<u32>(obj.tags.size());
        const PatchCellIndex& idx = obj.cellIndex ? *obj.cellIndex : emptyIndex;

        for (const auto& def : obj.surfaces) {
            ResolvedTagCells res;
            resolveTagCells(idx, obj.surfaces, def.name, {}, {}, {}, res);
            if (!res.missingKeys.empty() || !res.outOfRangeCells.empty()) {
                DiagnosticWarning w{};
                w.entityHash      = std::string(obj.entityHash);
                w.entityName      = std::string(obj.entityName);
                w.kind            = !res.missingKeys.empty() ? "missing-cell-key" : "out-of-range-cell";
                w.surface         = std::string(def.name);
                w.message         = "Named surface '" + w.surface + "' has unresolved patch cells";
                w.missingKeys     = std::move(res.missingKeys);
                w.outOfRangeCells = std::move(res.outOfRangeCells);
                report.warnings.push_back(std::move(w));
            }
        }

        const u32 expectedBytes = static_cast<u32>((static_cast<u64>(obj.triangleCount) + 7ull) / 8ull);
        for (const auto& tag : obj.tags) {
            if (!tag.validMaterial) {
                DiagnosticWarning w{};
                w.entityHash = std::string(obj.entityHash);
                w.entityName = std::string(obj.entityName);
                w.kind       = "missing-material";
                w.tagUid     = std::string(tag.tagUid);
                w.message    = "Material tag references missing material slot";
                report.warnings.push_back(std::move(w));
                continue;
            }
            if (tag.hasPersistentCells) {
                ResolvedTagCells res;
                resolveTagCells(idx, obj.surfaces, tag.surfaceName, tag.surfaceNames, tag.cellIndices, tag.cellKeys, res);
                for (const auto& ms : res.missingSurfaces) {
                    DiagnosticWarning w{};
                    w.entityHash = std::string(obj.entityHash);
                    w.entityName = std::string(obj.entityName);
                    w.kind       = "missing-surface";
                    w.tagUid     = std::string(tag.tagUid);
                    w.surface    = ms;
                    w.message    = "Material tag references undefined named surface '" + ms + "'";
                    report.warnings.push_back(std::move(w));
                }
                if (!res.missingKeys.empty()) {
                    DiagnosticWarning w{};
                    w.entityHash  = std::string(obj.entityHash);
                    w.entityName  = std::string(obj.entityName);
                    w.kind        = "missing-cell-key";
                    w.tagUid      = std::string(tag.tagUid);
                    w.surface     = std::string(tag.surfaceName);
                    w.message     = "Material tag references patch cell keys missing after rebuild";
                    w.missingKeys = std::move(res.missingKeys);
                    report.warnings.push_back(std::move(w));
                }
                if (!res.outOfRangeCells.empty()) {
                    DiagnosticWarning w{};
                    w.entityHash      = std::string(obj.entityHash);
                    w.entityName      = std::string(obj.entityName);
                    w.kind            = "out-of-range-cell";
                    w.tagUid          = std::string(tag.tagUid);
                    w.surface         = std::string(tag.surfaceName);
                    w.message         = "Material tag references patch cell indices out of range";
                    w.outOfRangeCells = std::move(res.outOfRangeCells);
                    report.warnings.push_back(std::move(w));
                }
            } else if (tag.hasFaceMask && obj.hasMesh) {
                const bool stale = tag.stalePatch || tag.anyFaceOob ||
                                   (tag.maskTriangleCount != 0u && tag.maskTriangleCount != obj.triangleCount) ||
                                   (expectedBytes > 0u && tag.maskActualBytes != 0u && tag.maskActualBytes != expectedBytes);
                if (stale) {
                    DiagnosticWarning w{};
                    w.entityHash = std::string(obj.entityHash);
                    w.entityName = std::string(obj.entityName);
                    w.kind       = "stale-face-mask";
                    w.tagUid     = std::string(tag.tagUid);
                    w.message    = tag.stalePatch
                        ? "Partial patch face mask cannot follow the new tessellation"
                        : ("Triangle material mask size (" + std::to_string(tag.maskActualBytes) +
                           " B) does not match current mesh (" + std::to_string(expectedBytes) + " B / " +
                           std::to_string(obj.triangleCount) + " tris)");
                    report.warnings.push_back(std::move(w));
                }
            }
        }
    }
    report.ok = report.warnings.empty();
    return report;
}

ShelfCommand shelfShortcut(u32 key, bool ctrl, bool active, bool hovered) noexcept {
    if (key == 8 || key == 46) return hovered ? ShelfCommand::Delete : ShelfCommand::None;
    if (!ctrl || !active) return ShelfCommand::None;
    switch (key) {
        case 'A': return ShelfCommand::SelectAll;
        case 'C': return ShelfCommand::Copy;
        case 'V': return ShelfCommand::Paste;
        case 'D': return ShelfCommand::Duplicate;
        default: return ShelfCommand::None;
    }
}

ShelfInsert shelfInsert(u32 count, u32 requested, u64 serial) noexcept {
    return {std::min(count, requested == kInvalidU32 ? 1u : requested), serial + 1u};
}
std::string ShelfInsert::name(u32 offset) const {
    return "mat" + std::to_string(serial + offset);
}

ShelfFocus selectShelf(const ShelfPick& p, std::vector<u32>& members, ShelfFocus focus) {
    using comp_sel::SetOp;
    const auto available = [&](u32 i) { return i < p.count && i != p.hidden; };
    if (p.scope == ShelfScope::All) {
        members.clear();
        members.reserve(p.count);
        for (u32 slot = 0; slot < p.count; ++slot) if (slot != p.hidden) members.push_back(slot);
        return focus;
    }
    std::erase_if(members, [&](u32 i) { return !available(i); });
    if (p.scope == ShelfScope::Selected) {
        std::ranges::sort(members);
        members.erase(std::unique(members.begin(), members.end()), members.end());
        return focus;
    }
    std::vector<u32> hits;
    if (p.clicked != kInvalidU32) {
        if (!available(p.clicked)) return focus;
        const auto anchor = available(focus.anchor) ? focus.anchor : p.clicked;
        const auto range = browserClick(p.count, p.clicked, anchor, p.shift, p.ctrl && !p.shift, false);
        if (range.after) {
            hits.reserve(range.after - range.first);
            for (u32 i = range.first; i < range.after; ++i) if (i != p.hidden) hits.push_back(i);
        } else hits.push_back(p.clicked);
        comp_sel::mergeOrderedIndices(members, hits, range.toggle ? SetOp::Toggle : range.retain ? SetOp::Add : SetOp::Replace);
        return {p.clicked, p.clicked};
    }
    const u32 count = p.count - u32(p.hidden < p.count);
    if (count && p.columns && p.cardWidth > 0 && p.cardHeight > 0) {
        const auto box = BrowserMarquee::clip(p.x, p.y, p.px, p.py, p.width, p.height, false);
        // Visit only intersecting rows and columns. Boundary contact counts.
        const auto span = [](double low, double high, double start, double step, u32 cells) {
            const auto clamp = [cells](double v) { return u32(std::clamp(v, 0., double(cells))); };
            return BrowserMarquee::Span{clamp(std::ceil((low - start) / step) - 1),
                                        clamp(std::floor((high - start) / step) + 1)};
        };
        const auto xs = span(box.left, box.right, p.left, p.cardWidth, p.columns);
        const auto ys = span(box.top, box.bottom, p.top, p.cardHeight, 1u + (count - 1u) / p.columns);
        if (box.left <= box.right && box.top <= box.bottom && xs.first < xs.after) {
            for (u32 y = ys.first; y < ys.after; ++y) {
                const u32 row = y * p.columns;
                const u32 after = std::min(xs.after, count - row);
                for (u32 x = xs.first; x < after; ++x) {
                    const u32 id = row + x;
                    hits.push_back(id + u32(id >= p.hidden));
                }
            }
        }
    }
    comp_sel::mergeOrderedIndices(members, hits, p.shift || p.ctrl ? SetOp::Add : SetOp::Replace);
    if (!members.empty()) focus.active = members.front();
    return focus;
}

bool shouldAutoSplitMaterial(const AutoSplitInput& in) noexcept {
    if (in.isDefault) return true;
    if (in.hasTargetTag) {
        if (in.ongoingEdit && !in.inBatch) return false;
        const u32 threshold = in.targetCount > 0u ? in.targetCount : 1u;
        return in.userCount > threshold;
    }
    // Editing an inherited or unassigned material on a selected owner splits only when targeting an owner without its own tag.
    if (in.hasTargetOwner) return true;
    return false;
}

void planMaterialCleanup(std::span<const ShelfAliasRow> allRows,
                         u32 defaultIdx,
                         CleanupPlan& out, bool aliasesOnly) {
    const auto n = static_cast<u32>(allRows.size());
    out.remap.resize(n);
    out.toDelete.resize(aliasesOnly ? 0u : n);
    const auto params = [&](u32 i) -> const auto& { return allRows[i].params; };
    const auto group = [&](u32 i) { return allRows[i].bindingGroup; };
    const auto equal = [&](u32 i, u32 j) { return group(i) == group(j); };
    if (aliasesOnly) {
        material_aliases::plan(n, params, group, equal, [&](u32 i, u32 j) { out.remap[i] = j; });
        return;
    }
    material_aliases::cleanup(n, defaultIdx,
        [&](u32 i) { return allRows[i].used ? material_aliases::Use::Live : material_aliases::Use::Unused; },
        params, group, equal,
        [&](u32 i, u32 j, bool drop) { out.remap[i] = j; out.toDelete[i] = u8(drop); });
}

void resolveEffectiveMaterialChains(std::span<const EffectiveOwnerRow> rows,
                                    std::vector<EffectiveResolution>& out) {
    const u32 n = static_cast<u32>(rows.size());
    out.assign(n, EffectiveResolution{});
    if (n == 0u) return;

    auto findInherited = [&](u32 startIdx) -> u32 {
        u32 cur = rows[startIdx].parentIdx;
        u32 steps = 0;
        while (cur < n && steps++ < n) {
            if (cur == startIdx) break;
            if (rows[cur].hasUnmaskedTags != 0u) return cur;
            cur = rows[cur].parentIdx;
        }
        return kInvalidU32;
    };

    // Iterative memoized resolution supporting arbitrary chained replicas (B -> A -> S) with cycle safety.
    std::vector<u8> state(n, 0u); // 0=unvisited, 1=visiting, 2=done
    std::vector<u32> chain;
    for (u32 start = 0; start < n; ++start) {
        if (state[start] == 2u) continue;
        chain.clear();
        u32 cur = start;
        while (cur < n && state[cur] == 0u) {
            state[cur] = 1u;
            chain.push_back(cur);
            if (rows[cur].hasOwnTags != 0u) break;
            const u32 src = rows[cur].replicaSourceIdx;
            if (src >= n || state[src] != 0u) break;
            cur = src;
        }
        for (size_t k = chain.size(); k-- > 0u;) {
            const u32 i = chain[k];
            if (rows[i].hasOwnTags != 0u) {
                out[i] = {EffectiveSourceKind::Own, i};
            } else {
                const u32 src = rows[i].replicaSourceIdx;
                if (src < n && state[src] == 2u && out[src].kind != EffectiveSourceKind::None) {
                    out[i] = {EffectiveSourceKind::ReplicaSource, src};
                } else {
                    const u32 anc = findInherited(i);
                    if (anc < n) out[i] = {EffectiveSourceKind::Inherited, anc};
                    else out[i] = {EffectiveSourceKind::None, kInvalidU32};
                }
            }
            state[i] = 2u;
        }
    }
}

Status buildAppearanceReport(u32 meshCornerCount,
                             u32 meshTriangleCount,
                             std::span<const f32> cornerUvs,
                             std::span<const u32> reqCorners,
                             std::span<const u32> reqFaces,
                             std::span<const AppearanceTagInput> tags,
                             AppearanceReport& out,
                             std::string& outError) {
    out = {};
    outError.clear();
    for (u32 f : reqFaces) {
        if (f >= meshTriangleCount) {
            outError = "Sample is outside mesh";
            return Status::InvalidArgument;
        }
    }
    for (u32 c : reqCorners) {
        if (c >= meshCornerCount) {
            outError = "Sample is outside mesh";
            return Status::InvalidArgument;
        }
    }
    if (!cornerUvs.empty()) {
        if (cornerUvs.size() < static_cast<size_t>(meshCornerCount) * 2u) {
            outError = "UV buffer smaller than corner count";
            return Status::InvalidArgument;
        }
        const size_t uvFloatCount = static_cast<size_t>(meshCornerCount) * 2u;
        out.hasUv = true;
        out.uvCorners = meshCornerCount;
        out.uvSha256 = sha256Hex(reinterpret_cast<const u8*>(cornerUvs.data()), uvFloatCount * sizeof(f32));
        out.uvSamples.reserve(reqCorners.size());
        for (u32 c : reqCorners) {
            out.uvSamples.push_back({cornerUvs[static_cast<size_t>(c) * 2u + 0u],
                                     cornerUvs[static_cast<size_t>(c) * 2u + 1u]});
        }
    }
    out.materials.reserve(tags.size());
    for (const auto& t : tags) {
        AppearanceTagReport tr{};
        tr.tagUid = std::string(t.tagUid);
        tr.materialUid = std::string(t.materialUid);
        if (!t.hasMask) {
            tr.triangles = meshTriangleCount;
            tr.faceSamples.assign(reqFaces.size(), 1u);
        } else {
            u32 cnt = 0;
            const u32 fullWords = meshTriangleCount / 32u;
            const u32 tailBits = meshTriangleCount % 32u;
            for (u32 wi = 0; wi < t.maskWords.size() && wi <= fullWords; ++wi) {
                u32 w = t.maskWords[wi];
                if (wi == fullWords) {
                    if (tailBits == 0u) break;
                    w &= (1u << tailBits) - 1u;
                }
                cnt += static_cast<u32>(std::popcount(w));
            }
            tr.triangles = cnt;
            tr.faceSamples.reserve(reqFaces.size());
            for (u32 f : reqFaces) {
                const u32 wi = f >> 5u;
                const u32 bit = f & 31u;
                const u8 sel = (wi < t.maskWords.size() && ((t.maskWords[wi] >> bit) & 1u) != 0u) ? 1u : 0u;
                tr.faceSamples.push_back(sel);
            }
        }
        out.materials.push_back(std::move(tr));
    }
    return Status::Ok;
}

} // namespace frame::editor::material
