#include "editor/material_edit.hpp"
#include "editor/component_selection.hpp"
#include "editor/fields_contract.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace frame::editor::material {

namespace {

constexpr u32 kMaxBatchItems = 1u << 22;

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

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

void writeU32Le(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v & 0xffu));
    out.push_back(static_cast<u8>((v >> 8u) & 0xffu));
    out.push_back(static_cast<u8>((v >> 16u) & 0xffu));
    out.push_back(static_cast<u8>((v >> 24u) & 0xffu));
}

bool readU32Le(std::span<const u8> in, size_t& off, u32& out) noexcept {
    if (in.size() - off < 4u) return false;
    out = static_cast<u32>(in[off]) |
          (static_cast<u32>(in[off + 1u]) << 8u) |
          (static_cast<u32>(in[off + 2u]) << 16u) |
          (static_cast<u32>(in[off + 3u]) << 24u);
    off += 4u;
    return true;
}

void writeStr(std::vector<u8>& out, std::string_view s) {
    writeU32Le(out, static_cast<u32>(s.size()));
    out.insert(out.end(), reinterpret_cast<const u8*>(s.data()), reinterpret_cast<const u8*>(s.data()) + s.size());
}

bool readStr(std::span<const u8> in, size_t& off, std::string& out) {
    u32 len = 0;
    if (!readU32Le(in, off, len) || len > in.size() - off) return false;
    out.assign(reinterpret_cast<const char*>(in.data() + off), len);
    off += len;
    return true;
}

} // namespace

std::string sha256Hex(const u8* data, size_t len) {
    static constexpr u32 kK[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    u32 h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    auto rotr = [](u32 x, u32 n) noexcept { return (x >> n) | (x << (32u - n)); };
    auto processBlock = [&](const u8 blk[64]) noexcept {
        u32 w[64];
        for (u32 i = 0; i < 16u; ++i) {
            w[i] = (static_cast<u32>(blk[i * 4u + 0u]) << 24u) |
                   (static_cast<u32>(blk[i * 4u + 1u]) << 16u) |
                   (static_cast<u32>(blk[i * 4u + 2u]) << 8u) |
                   static_cast<u32>(blk[i * 4u + 3u]);
        }
        for (u32 i = 16u; i < 64u; ++i) {
            const u32 s0 = rotr(w[i - 15u], 7u) ^ rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
            const u32 s1 = rotr(w[i - 2u], 17u) ^ rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (u32 i = 0; i < 64u; ++i) {
            const u32 S1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
            const u32 ch = (e & f) ^ ((~e) & g);
            const u32 t1 = hh + S1 + ch + kK[i] + w[i];
            const u32 S0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
            const u32 maj = (a & b) ^ (a & c) ^ (b & c);
            const u32 t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };
    size_t pos = 0;
    while (pos + 64u <= len) {
        processBlock(data + pos);
        pos += 64u;
    }
    u8 tail[128]{};
    const size_t rem = len - pos;
    if (rem > 0u && data) std::memcpy(tail, data + pos, rem);
    tail[rem] = 0x80u;
    const size_t totalBlocks = (rem < 56u) ? 1u : 2u;
    const u64 bitLen = static_cast<u64>(len) * 8ull;
    const size_t lenOff = totalBlocks * 64u - 8u;
    for (u32 i = 0; i < 8u; ++i) tail[lenOff + i] = static_cast<u8>((bitLen >> (56u - i * 8u)) & 0xffu);
    processBlock(tail);
    if (totalBlocks == 2u) processBlock(tail + 64u);
    char hex[64];
    static constexpr char kHex[] = "0123456789abcdef";
    for (u32 i = 0; i < 8u; ++i) {
        for (u32 j = 0; j < 8u; ++j) {
            hex[i * 8u + j] = kHex[(h[i] >> (28u - j * 4u)) & 0xfu];
        }
    }
    return std::string(hex, 64u);
}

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
    } else {
        out.name = shelfDefault ? ("mat" + std::to_string(existingCount)) : "Material";
    }
    if (paramsObj != nullptr && paramsObj->kind != hash::FrameValue::Kind::Null) {
        if (paramsObj->kind != hash::FrameValue::Kind::Object) {
            outError = "material.create params must be an object";
            return Status::InvalidArgument;
        }
        for (const auto& [key, val] : paramsObj->objectVal) {
            if (!val.isNumber() || !out.setNumber(key, val.asNumber(std::numeric_limits<f64>::quiet_NaN()))) {
                outError = "Invalid material parameter: " + key;
                return Status::InvalidArgument;
            }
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

void planMaterialAliases(std::span<ShelfAliasRow> rows) {
    if (rows.empty()) return;
    const u32 n = static_cast<u32>(rows.size());
    material_aliases::plan(
        n,
        [&](u32 i) -> const auto& { return rows[i].params; },
        [&](u32 i) { return rows[i].bindingGroup; },
        [&](u32 i, u32 j) { return rows[i].bindingGroup == rows[j].bindingGroup; },
        [&](u32 i, u32 alias) { rows[i].alias = alias; });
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
                         std::span<const u8> isUsed,
                         CleanupPlan& out) {
    const u32 n = static_cast<u32>(allRows.size());
    out.remap.resize(n);
    out.toDelete.assign(n, 0u);
    for (u32 i = 0; i < n; ++i) out.remap[i] = i;
    if (n == 0u) return;

    std::vector<u32> order;
    std::vector<u32> unused;
    order.reserve(n);
    unused.reserve(n);
    if (defaultIdx < n) order.push_back(defaultIdx);
    for (u32 i = 0; i < n; ++i) {
        if (i == defaultIdx) continue;
        const bool used = (i < isUsed.size() && isUsed[i] != 0u);
        if (used) order.push_back(i);
        else unused.push_back(i);
    }
    for (u32 u : unused) {
        order.push_back(u);
        out.toDelete[u] = 1u;
    }
    if (order.size() >= 2u) {
        std::vector<ShelfAliasRow> packed(order.size());
        for (size_t i = 0; i < order.size(); ++i) packed[i] = allRows[order[i]];
        planMaterialAliases(packed);
        for (size_t i = 0; i < order.size(); ++i) {
            if (packed[i].alias != i) {
                const u32 orig = order[i];
                const u32 target = order[packed[i].alias];
                out.remap[orig] = target;
                if (orig != defaultIdx) out.toDelete[orig] = 1u;
            }
        }
    }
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

bool encodeMaterialBatch(const MaterialBatchRecord& rec, std::vector<u8>& outBytes) {
    outBytes.clear();
    if (rec.beforeCells.size() > kMaxBatchItems || rec.afterCells.size() > kMaxBatchItems ||
        rec.beforeCellKeys.size() > kMaxBatchItems || rec.afterCellKeys.size() > kMaxBatchItems) {
        return false;
    }
    // Header: "MTB\x01" + kind(u8) + flags(u8) + reserved(u16) + targetGuid(16B)
    outBytes.push_back('M'); outBytes.push_back('T'); outBytes.push_back('B'); outBytes.push_back(1u);
    outBytes.push_back(static_cast<u8>(rec.kind));
    outBytes.push_back(static_cast<u8>((rec.hadBefore ? 1u : 0u) | (rec.hasAfter ? 2u : 0u)));
    outBytes.push_back(0u); outBytes.push_back(0u);
    u8 guidWire[16]{};
    rec.targetGuid.toWireBytes(guidWire);
    outBytes.insert(outBytes.end(), guidWire, guidWire + 16u);
    writeStr(outBytes, rec.beforeName);
    writeStr(outBytes, rec.afterName);
    writeU32Le(outBytes, static_cast<u32>(rec.beforeCells.size()));
    for (u32 c : rec.beforeCells) writeU32Le(outBytes, c);
    writeU32Le(outBytes, static_cast<u32>(rec.afterCells.size()));
    for (u32 c : rec.afterCells) writeU32Le(outBytes, c);
    writeU32Le(outBytes, static_cast<u32>(rec.beforeCellKeys.size()));
    for (const auto& k : rec.beforeCellKeys) writeStr(outBytes, k);
    writeU32Le(outBytes, static_cast<u32>(rec.afterCellKeys.size()));
    for (const auto& k : rec.afterCellKeys) writeStr(outBytes, k);
    return true;
}

bool decodeMaterialBatch(std::span<const u8> bytes, MaterialBatchRecord& outRec) {
    outRec = {};
    if (bytes.size() < 24u) return false;
    if (bytes[0] != 'M' || bytes[1] != 'T' || bytes[2] != 'B' || bytes[3] != 1u) return false;
    const u8 kindByte = bytes[4];
    if (kindByte != static_cast<u8>(BatchKind::Rename) && kindByte != static_cast<u8>(BatchKind::Surface)) {
        return false;
    }
    outRec.kind = static_cast<BatchKind>(kindByte);
    outRec.hadBefore = (bytes[5] & 1u) != 0u;
    outRec.hasAfter  = (bytes[5] & 2u) != 0u;
    outRec.targetGuid = Guid128::fromWireBytes(bytes.data() + 8u);
    size_t off = 24u;
    if (!readStr(bytes, off, outRec.beforeName)) return false;
    if (!readStr(bytes, off, outRec.afterName)) return false;
    u32 nBefore = 0, nAfter = 0, nBeforeK = 0, nAfterK = 0;
    if (!readU32Le(bytes, off, nBefore) || nBefore > kMaxBatchItems || (bytes.size() - off) / 4u < nBefore) return false;
    outRec.beforeCells.resize(nBefore);
    for (u32 i = 0; i < nBefore; ++i) readU32Le(bytes, off, outRec.beforeCells[i]);
    if (!readU32Le(bytes, off, nAfter) || nAfter > kMaxBatchItems || (bytes.size() - off) / 4u < nAfter) return false;
    outRec.afterCells.resize(nAfter);
    for (u32 i = 0; i < nAfter; ++i) readU32Le(bytes, off, outRec.afterCells[i]);
    if (!readU32Le(bytes, off, nBeforeK) || nBeforeK > kMaxBatchItems || (bytes.size() - off) / 4u < nBeforeK) return false;
    outRec.beforeCellKeys.resize(nBeforeK);
    for (u32 i = 0; i < nBeforeK; ++i) if (!readStr(bytes, off, outRec.beforeCellKeys[i])) return false;
    if (!readU32Le(bytes, off, nAfterK) || nAfterK > kMaxBatchItems || (bytes.size() - off) / 4u < nAfterK) return false;
    outRec.afterCellKeys.resize(nAfterK);
    for (u32 i = 0; i < nAfterK; ++i) if (!readStr(bytes, off, outRec.afterCellKeys[i])) return false;
    return off == bytes.size();
}

} // namespace frame::editor::material
