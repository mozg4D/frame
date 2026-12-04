#include "io/gltf_io.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace frame::io {

namespace {

// Minimal strict RFC-8259 JSON DOM for glTF 2.0 header parsing (zero external deps)
struct JsonVal {
    enum class Kind : u8 { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool bVal = false;
    f64  nVal = 0.0;
    std::string sVal;
    std::vector<JsonVal> arr;
    std::vector<std::pair<std::string, JsonVal>> obj;

    const JsonVal* get(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : obj) {
            if (k == key) return &v;
        }
        return nullptr;
    }
    f64 asNum(f64 def = 0.0) const { return kind == Kind::Number ? nVal : def; }
    i64 asInt(i64 def = 0) const { return kind == Kind::Number ? static_cast<i64>(std::llround(nVal)) : def; }
    std::string asStr(std::string_view def = "") const { return kind == Kind::String ? sVal : std::string(def); }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view s) : src_(s) {}

    bool parse(JsonVal& out) {
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        return pos_ == src_.size();
    }

private:
    void skipWs() {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool parseString(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                const char e = src_[pos_++];
                switch (e) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > src_.size()) return false;
                    u32 cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = src_[pos_++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<u32>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<u32>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<u32>(h - 'A' + 10);
                        else return false;
                    }
                    if (cp < 0x80) out.push_back(static_cast<char>(cp));
                    else out.push_back('?');
                    break;
                }
                default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(f64& out) {
        const size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ == start) return false;
        std::string tmp(src_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        out = std::strtod(tmp.c_str(), &endPtr);
        return endPtr != tmp.c_str() && std::isfinite(out);
    }

    bool parseValue(JsonVal& out, int depth) {
        if (depth > 64) return false;
        skipWs();
        if (pos_ >= src_.size()) return false;
        const char c = src_[pos_];
        if (c == '"') {
            out.kind = JsonVal::Kind::String;
            return parseString(out.sVal);
        }
        if (c == '{') {
            ++pos_;
            out.kind = JsonVal::Kind::Object;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
            while (pos_ < src_.size()) {
                skipWs();
                std::string key;
                if (!parseString(key)) return false;
                skipWs();
                if (pos_ >= src_.size() || src_[pos_] != ':') return false;
                ++pos_;
                JsonVal val;
                if (!parseValue(val, depth + 1)) return false;
                out.obj.emplace_back(std::move(key), std::move(val));
                skipWs();
                if (pos_ < src_.size() && src_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos_;
            out.kind = JsonVal::Kind::Array;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return true; }
            while (pos_ < src_.size()) {
                JsonVal item;
                if (!parseValue(item, depth + 1)) return false;
                out.arr.push_back(std::move(item));
                skipWs();
                if (pos_ < src_.size() && src_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return true; }
                return false;
            }
            return false;
        }
        if (src_.substr(pos_, 4) == "true")  { pos_ += 4; out.kind = JsonVal::Kind::Bool; out.bVal = true; return true; }
        if (src_.substr(pos_, 5) == "false") { pos_ += 5; out.kind = JsonVal::Kind::Bool; out.bVal = false; return true; }
        if (src_.substr(pos_, 4) == "null")  { pos_ += 4; out.kind = JsonVal::Kind::Null; return true; }
        out.kind = JsonVal::Kind::Number;
        return parseNumber(out.nVal);
    }

    std::string_view src_;
    size_t           pos_ = 0;
};

void linearRgbToHsl(f64 lr, f64 lg, f64 lb, f64& outH, f64& outS, f64& outL) {
    const f64 r = std::pow(std::clamp(lr, 0.0, 1.0), 1.0 / 2.2);
    const f64 g = std::pow(std::clamp(lg, 0.0, 1.0), 1.0 / 2.2);
    const f64 b = std::pow(std::clamp(lb, 0.0, 1.0), 1.0 / 2.2);
    const f64 mx = std::max({r, g, b});
    const f64 mn = std::min({r, g, b});
    const f64 d  = mx - mn;
    outL = (mx + mn) * 0.5;
    if (d < 1e-9) { outH = 0.0; outS = 0.0; }
    else {
        outS = (outL > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
        if (mx == r)      outH = (g - b) / d + (g < b ? 6.0 : 0.0);
        else if (mx == g) outH = (b - r) / d + 2.0;
        else              outH = (r - g) / d + 4.0;
        outH *= 60.0;
    }
    outS *= 100.0;
    outL *= 100.0;
}

Mat4d quatToMat4d(f64 qx, f64 qy, f64 qz, f64 qw) {
    const f64 len = std::sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
    if (len < 1e-12) return Mat4d::identity();
    qx /= len; qy /= len; qz /= len; qw /= len;
    Mat4d r{};
    r.m[0]  = 1.0 - 2.0 * (qy * qy + qz * qz);
    r.m[1]  = 2.0 * (qx * qy + qz * qw);
    r.m[2]  = 2.0 * (qx * qz - qy * qw);
    r.m[4]  = 2.0 * (qx * qy - qz * qw);
    r.m[5]  = 1.0 - 2.0 * (qx * qx + qz * qz);
    r.m[6]  = 2.0 * (qy * qz + qx * qw);
    r.m[8]  = 2.0 * (qx * qz + qy * qw);
    r.m[9]  = 2.0 * (qy * qz - qx * qw);
    r.m[10] = 1.0 - 2.0 * (qx * qx + qy * qy);
    return r;
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (c >= 32) out.push_back(c);
    }
    return out;
}

} // namespace

// =============================================================================
// GLB Importer
// =============================================================================

bool importGlbBytes(std::span<const u8> bytes,
                    const std::string& fallbackName,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge,
                    std::string* outError) {
    outResult = MeshImportResult{};
    if (bytes.size() < 20) {
        if (outError) *outError = "GLB buffer too small";
        return false;
    }

    u32 magic = 0, version = 0, totalLen = 0;
    std::memcpy(&magic,    bytes.data() + 0, 4);
    std::memcpy(&version,  bytes.data() + 4, 4);
    std::memcpy(&totalLen, bytes.data() + 8, 4);
    if (magic != 0x46546C67u || version != 2u || totalLen > bytes.size()) {
        if (outError) *outError = "Invalid GLB header (expected glTF 2.0)";
        return false;
    }

    std::string_view jsonText;
    std::span<const u8> binChunk;
    size_t offset = 12;
    while (offset + 8 <= totalLen) {
        u32 chunkLen = 0, chunkType = 0;
        std::memcpy(&chunkLen,  bytes.data() + offset + 0, 4);
        std::memcpy(&chunkType, bytes.data() + offset + 4, 4);
        offset += 8;
        if (offset + chunkLen > totalLen) {
            if (outError) *outError = "Truncated GLB chunk";
            return false;
        }
        if (chunkType == 0x4E4F534Au) { // JSON
            jsonText = std::string_view(reinterpret_cast<const char*>(bytes.data() + offset), chunkLen);
        } else if (chunkType == 0x004E4942u) { // BIN
            binChunk = bytes.subspan(offset, chunkLen);
        }
        offset += chunkLen;
    }

    if (jsonText.empty()) {
        if (outError) *outError = "GLB missing JSON chunk";
        return false;
    }

    JsonVal root;
    JsonParser parser(jsonText);
    if (!parser.parse(root) || root.kind != JsonVal::Kind::Object) {
        if (outError) *outError = "Failed to parse glTF JSON";
        return false;
    }

    // Check required extensions
    if (const JsonVal* reqExt = root.get("extensionsRequired"); reqExt && reqExt->kind == JsonVal::Kind::Array) {
        for (const auto& ext : reqExt->arr) {
            const std::string en = ext.asStr();
            if (en != "KHR_materials_transmission" && en != "KHR_materials_ior" && en != "KHR_materials_unlit") {
                if (outError) *outError = "Unsupported required glTF extension: " + en;
                return false;
            }
        }
    }

    if (!merge) {
        scene.clear();
        meshes.clear();
    }

    const JsonVal* bufferViews = root.get("bufferViews");
    const JsonVal* accessors   = root.get("accessors");

    auto getBufferViewSlice = [&](i64 bvIdx, u32& outStride) -> std::span<const u8> {
        outStride = 0;
        if (!bufferViews || bufferViews->kind != JsonVal::Kind::Array || bvIdx < 0 || static_cast<size_t>(bvIdx) >= bufferViews->arr.size()) return {};
        const JsonVal& bv = bufferViews->arr[static_cast<size_t>(bvIdx)];
        const size_t bOff = static_cast<size_t>(std::max<i64>(bv.get("byteOffset") ? bv.get("byteOffset")->asInt(0) : 0, 0));
        const size_t bLen = static_cast<size_t>(std::max<i64>(bv.get("byteLength") ? bv.get("byteLength")->asInt(0) : 0, 0));
        if (const JsonVal* st = bv.get("byteStride")) outStride = static_cast<u32>(std::max<i64>(st->asInt(0), 0));
        if (bOff + bLen > binChunk.size()) return {};
        return binChunk.subspan(bOff, bLen);
    };

    // 1. Embedded Images -> SceneStore::textureAssets()
    std::vector<u32> imageToAssetIdx;
    if (const JsonVal* images = root.get("images"); images && images->kind == JsonVal::Kind::Array) {
        imageToAssetIdx.assign(images->arr.size(), kInvalidU32);
        for (size_t i = 0; i < images->arr.size(); ++i) {
            const JsonVal& img = images->arr[i];
            if (const JsonVal* bvi = img.get("bufferView")) {
                u32 unusedStride = 0;
                auto slice = getBufferViewSlice(bvi->asInt(-1), unusedStride);
                if (!slice.empty()) {
                    TextureAssetRecord rec{};
                    rec.path = img.get("name") ? img.get("name")->asStr() : ("glb_image_" + std::to_string(i));
                    rec.encodedBytes.assign(slice.begin(), slice.end());
                    imageToAssetIdx[i] = scene.addTextureAsset(std::move(rec));
                    ++outResult.importedAssets;
                }
            }
        }
    }

    auto resolveTextureAsset = [&](const JsonVal* texInfo) -> u32 {
        if (!texInfo || texInfo->kind != JsonVal::Kind::Object) return kInvalidU32;
        const JsonVal* idxVal = texInfo->get("index");
        const JsonVal* textures = root.get("textures");
        if (!idxVal || !textures || textures->kind != JsonVal::Kind::Array) return kInvalidU32;
        const i64 ti = idxVal->asInt(-1);
        if (ti < 0 || static_cast<size_t>(ti) >= textures->arr.size()) return kInvalidU32;
        const JsonVal* src = textures->arr[static_cast<size_t>(ti)].get("source");
        if (!src) return kInvalidU32;
        const i64 si = src->asInt(-1);
        if (si < 0 || static_cast<size_t>(si) >= imageToAssetIdx.size()) return kInvalidU32;
        return imageToAssetIdx[static_cast<size_t>(si)];
    };

    // 2. Materials -> SceneStore::materials()
    std::vector<u32> gltfMatToSceneMat;
    if (const JsonVal* mats = root.get("materials"); mats && mats->kind == JsonVal::Kind::Array) {
        gltfMatToSceneMat.assign(mats->arr.size(), kInvalidU32);
        for (size_t i = 0; i < mats->arr.size(); ++i) {
            const JsonVal& gm = mats->arr[i];
            MaterialRecord mr{};
            mr.name = gm.get("name") ? gm.get("name")->asStr("Material") : ("Mat_" + std::to_string(i + 1));

            if (const JsonVal* pbr = gm.get("pbrMetallicRoughness")) {
                if (const JsonVal* bcf = pbr->get("baseColorFactor"); bcf && bcf->arr.size() >= 3) {
                    linearRgbToHsl(bcf->arr[0].asNum(1.0), bcf->arr[1].asNum(1.0), bcf->arr[2].asNum(1.0), mr.h, mr.s, mr.l);
                    if (bcf->arr.size() >= 4) {
                        mr.opac = std::clamp((1.0 - bcf->arr[3].asNum(1.0)) * 100.0, 0.0, 100.0);
                    }
                } else {
                    mr.h = 0.0; mr.s = 0.0; mr.l = 100.0;
                }
                if (const JsonVal* mf = pbr->get("metallicFactor"))  mr.metal = std::clamp(mf->asNum(1.0) * 100.0, 0.0, 100.0);
                else mr.metal = 100.0;
                if (const JsonVal* rf = pbr->get("roughnessFactor")) mr.rough = std::clamp(rf->asNum(1.0) * 100.0, 0.0, 100.0);
                else mr.rough = 100.0;

                const u32 cAsset = resolveTextureAsset(pbr->get("baseColorTexture"));
                if (cAsset != kInvalidU32) mr.mapAssets[kMapColor] = cAsset;
                const u32 mrAsset = resolveTextureAsset(pbr->get("metallicRoughnessTexture"));
                if (mrAsset != kInvalidU32) mr.mapAssets[kMapMetalRough] = mrAsset;
            }

            if (const JsonVal* nt = gm.get("normalTexture")) {
                const u32 nAsset = resolveTextureAsset(nt);
                if (nAsset != kInvalidU32) {
                    mr.mapAssets[kMapNormal] = nAsset;
                    mr.bump = std::clamp((nt->get("scale") ? nt->get("scale")->asNum(1.0) : 1.0) * 100.0, 0.0, 500.0);
                }
            }
            if (const JsonVal* ot = gm.get("occlusionTexture")) {
                const u32 aAsset = resolveTextureAsset(ot);
                if (aAsset != kInvalidU32) {
                    mr.mapAssets[kMapAo] = aAsset;
                    mr.aoStrength = std::clamp((ot->get("strength") ? ot->get("strength")->asNum(1.0) : 1.0) * 100.0, 0.0, 100.0);
                }
            }
            if (const JsonVal* et = gm.get("emissiveTexture")) {
                const u32 eAsset = resolveTextureAsset(et);
                if (eAsset != kInvalidU32) mr.mapAssets[kMapEmission] = eAsset;
            }
            if (const JsonVal* ef = gm.get("emissiveFactor"); ef && ef->arr.size() >= 3) {
                const f64 maxE = std::max({ef->arr[0].asNum(0.0), ef->arr[1].asNum(0.0), ef->arr[2].asNum(0.0)});
                if (maxE > 1e-4) mr.emm = maxE * 100.0;
            }
            if (const JsonVal* am = gm.get("alphaMode")) {
                const std::string s = am->asStr();
                if (s == "OPAQUE")     mr.alphaMode = 1;
                else if (s == "MASK")  mr.alphaMode = 2;
                else if (s == "BLEND") mr.alphaMode = 3;
            }
            if (const JsonVal* ac = gm.get("alphaCutoff")) mr.alphaCutoff = std::clamp(ac->asNum(0.5) * 100.0, 0.0, 100.0);
            if (const JsonVal* exts = gm.get("extensions")) {
                if (const JsonVal* tr = exts->get("KHR_materials_transmission")) {
                    if (const JsonVal* tf = tr->get("transmissionFactor")) {
                        mr.opac = std::max(mr.opac, std::clamp(tf->asNum(0.0) * 100.0, 0.0, 100.0));
                    }
                }
                if (const JsonVal* ir = exts->get("KHR_materials_ior")) {
                    if (const JsonVal* iv = ir->get("ior")) mr.ior = std::clamp(iv->asNum(1.5), 1.0, 4.0);
                }
            }

            gltfMatToSceneMat[i] = scene.addMaterial(std::move(mr));
            ++outResult.importedMaterials;
        }
    }

    // Accessor readers
    auto readVec3Accessor = [&](i64 accIdx, std::vector<Vec3f>& out) -> bool {
        if (!accessors || accIdx < 0 || static_cast<size_t>(accIdx) >= accessors->arr.size()) return false;
        const JsonVal& acc = accessors->arr[static_cast<size_t>(accIdx)];
        if (acc.get("componentType")->asInt(0) != 5126) return false; // FLOAT
        const size_t count = static_cast<size_t>(std::max<i64>(acc.get("count")->asInt(0), 0));
        const size_t accOff = static_cast<size_t>(std::max<i64>(acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0, 0));
        u32 stride = 0;
        auto slice = getBufferViewSlice(acc.get("bufferView")->asInt(-1), stride);
        if (stride == 0) stride = 12;
        if (accOff + (count > 0 ? (count - 1) * stride + 12 : 0) > slice.size()) return false;
        out.resize(count);
        for (size_t i = 0; i < count; ++i) {
            std::memcpy(&out[i], slice.data() + accOff + i * stride, 12);
        }
        return true;
    };

    auto readVec2Accessor = [&](i64 accIdx, std::vector<Vec2f>& out) -> bool {
        if (!accessors || accIdx < 0 || static_cast<size_t>(accIdx) >= accessors->arr.size()) return false;
        const JsonVal& acc = accessors->arr[static_cast<size_t>(accIdx)];
        if (acc.get("componentType")->asInt(0) != 5126) return false;
        const size_t count = static_cast<size_t>(std::max<i64>(acc.get("count")->asInt(0), 0));
        const size_t accOff = static_cast<size_t>(std::max<i64>(acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0, 0));
        u32 stride = 0;
        auto slice = getBufferViewSlice(acc.get("bufferView")->asInt(-1), stride);
        if (stride == 0) stride = 8;
        if (accOff + (count > 0 ? (count - 1) * stride + 8 : 0) > slice.size()) return false;
        out.resize(count);
        for (size_t i = 0; i < count; ++i) {
            std::memcpy(&out[i], slice.data() + accOff + i * stride, 8);
        }
        return true;
    };

    auto readIndexAccessor = [&](i64 accIdx, std::vector<u32>& out) -> bool {
        if (!accessors || accIdx < 0 || static_cast<size_t>(accIdx) >= accessors->arr.size()) return false;
        const JsonVal& acc = accessors->arr[static_cast<size_t>(accIdx)];
        const i64 compType = acc.get("componentType")->asInt(0);
        const size_t elemSz = (compType == 5121) ? 1 : ((compType == 5123) ? 2 : ((compType == 5125) ? 4 : 0));
        if (elemSz == 0) return false;
        const size_t count = static_cast<size_t>(std::max<i64>(acc.get("count")->asInt(0), 0));
        const size_t accOff = static_cast<size_t>(std::max<i64>(acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0, 0));
        u32 stride = 0;
        auto slice = getBufferViewSlice(acc.get("bufferView")->asInt(-1), stride);
        if (stride == 0) stride = static_cast<u32>(elemSz);
        if (accOff + (count > 0 ? (count - 1) * stride + elemSz : 0) > slice.size()) return false;
        out.resize(count);
        for (size_t i = 0; i < count; ++i) {
            const u8* p = slice.data() + accOff + i * stride;
            if (elemSz == 1) out[i] = *p;
            else if (elemSz == 2) { u16 v = 0; std::memcpy(&v, p, 2); out[i] = v; }
            else { u32 v = 0; std::memcpy(&v, p, 4); out[i] = v; }
        }
        return true;
    };

    // 3. Meshes -> CanonicalMesh (combining primitives with per-triangle K.faces slots & optional skin weights!)
    struct SkinVertWeight {
        std::array<u16, 4> joints{0, 0, 0, 0};
        std::array<f32, 4> weights{0, 0, 0, 0};
    };
    struct ImportedMeshInfo {
        u32                         meshIndex = kInvalidU32;
        u32                         baseMatId = kInvalidU32;
        BoundingSphere4f            sphere{};
        std::vector<SkinVertWeight> skinVerts; // Parallel to pre-crease-split mesh positions when JOINTS_0/WEIGHTS_0 present
    };
    auto readJointsAccessor = [&](i64 accIdx, std::vector<std::array<u16, 4>>& out) -> bool {
        out.clear();
        if (!accessors || accIdx < 0 || static_cast<size_t>(accIdx) >= accessors->arr.size()) return false;
        const auto& acc = accessors->arr[static_cast<size_t>(accIdx)];
        const i64 bvi = acc.get("bufferView") ? acc.get("bufferView")->asInt(-1) : -1;
        const i64 ct  = acc.get("componentType") ? acc.get("componentType")->asInt(5123) : 5123;
        const u32 cnt = static_cast<u32>(acc.get("count") ? acc.get("count")->asInt(0) : 0);
        const u32 aOff = static_cast<u32>(acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0);
        const JsonVal* bvs = root.get("bufferViews");
        if (!bvs || bvi < 0 || static_cast<size_t>(bvi) >= bvs->arr.size()) return false;
        const auto& bv = bvs->arr[static_cast<size_t>(bvi)];
        const u32 bvOff = static_cast<u32>(bv.get("byteOffset") ? bv.get("byteOffset")->asInt(0) : 0);
        const u32 elemSz = (ct == 5121) ? 4u : 8u;
        const u32 stride = static_cast<u32>(bv.get("byteStride") ? bv.get("byteStride")->asInt(elemSz) : elemSz);
        const size_t base = static_cast<size_t>(bvOff) + aOff;
        out.reserve(cnt);
        for (u32 k = 0; k < cnt && base + static_cast<size_t>(k) * stride + elemSz <= binChunk.size(); ++k) {
            const u8* p = binChunk.data() + base + static_cast<size_t>(k) * stride;
            std::array<u16, 4> j{};
            if (ct == 5121) {
                for (int c = 0; c < 4; ++c) j[c] = p[c];
            } else {
                for (int c = 0; c < 4; ++c) std::memcpy(&j[c], p + c * 2, 2);
            }
            out.push_back(j);
        }
        return !out.empty();
    };
    auto readWeightsAccessor = [&](i64 accIdx, std::vector<std::array<f32, 4>>& out) -> bool {
        out.clear();
        if (!accessors || accIdx < 0 || static_cast<size_t>(accIdx) >= accessors->arr.size()) return false;
        const auto& acc = accessors->arr[static_cast<size_t>(accIdx)];
        const i64 bvi = acc.get("bufferView") ? acc.get("bufferView")->asInt(-1) : -1;
        const i64 ct  = acc.get("componentType") ? acc.get("componentType")->asInt(5126) : 5126;
        const u32 cnt = static_cast<u32>(acc.get("count") ? acc.get("count")->asInt(0) : 0);
        const u32 aOff = static_cast<u32>(acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0);
        const JsonVal* bvs = root.get("bufferViews");
        if (!bvs || bvi < 0 || static_cast<size_t>(bvi) >= bvs->arr.size()) return false;
        const auto& bv = bvs->arr[static_cast<size_t>(bvi)];
        const u32 bvOff = static_cast<u32>(bv.get("byteOffset") ? bv.get("byteOffset")->asInt(0) : 0);
        const u32 elemSz = (ct == 5126) ? 16u : ((ct == 5123) ? 8u : 4u);
        const u32 stride = static_cast<u32>(bv.get("byteStride") ? bv.get("byteStride")->asInt(elemSz) : elemSz);
        const size_t base = static_cast<size_t>(bvOff) + aOff;
        out.reserve(cnt);
        for (u32 k = 0; k < cnt && base + static_cast<size_t>(k) * stride + elemSz <= binChunk.size(); ++k) {
            const u8* p = binChunk.data() + base + static_cast<size_t>(k) * stride;
            std::array<f32, 4> w{};
            if (ct == 5126) {
                for (int c = 0; c < 4; ++c) std::memcpy(&w[c], p + c * 4, 4);
            } else if (ct == 5123) {
                for (int c = 0; c < 4; ++c) { u16 u = 0; std::memcpy(&u, p + c * 2, 2); w[c] = u / 65535.0f; }
            } else {
                for (int c = 0; c < 4; ++c) w[c] = p[c] / 255.0f;
            }
            out.push_back(w);
        }
        return !out.empty();
    };

    std::vector<ImportedMeshInfo> gltfMeshInfos;
    if (const JsonVal* gMeshes = root.get("meshes"); gMeshes && gMeshes->kind == JsonVal::Kind::Array) {
        gltfMeshInfos.resize(gMeshes->arr.size());
        for (size_t mi = 0; mi < gMeshes->arr.size(); ++mi) {
            const JsonVal& gm = gMeshes->arr[mi];
            const JsonVal* prims = gm.get("primitives");
            if (!prims || prims->kind != JsonVal::Kind::Array) continue;

            CanonicalMesh cm{};
            cm.name = gm.get("name") ? gm.get("name")->asStr() : (fallbackName + "_" + std::to_string(mi));
            std::vector<Vec2f> cornerUvs;
            std::vector<SkinVertWeight> primSkins;
            bool anySkin = false;
            bool anyUv = false;
            u32 baseMat = kInvalidU32;
            std::unordered_map<u32, u16> matToLocalSlot;
            bool useTriMats = (prims->arr.size() > 1);

            for (const JsonVal& prim : prims->arr) {
                const i64 mode = prim.get("mode") ? prim.get("mode")->asInt(4) : 4;
                if (mode != 4) continue; // TRIANGLES
                const JsonVal* attrs = prim.get("attributes");
                if (!attrs || !attrs->get("POSITION")) continue;

                std::vector<Vec3f> pPos;
                if (!readVec3Accessor(attrs->get("POSITION")->asInt(-1), pPos) || pPos.empty()) continue;

                std::vector<Vec2f> pUv;
                const bool primHasUv = attrs->get("TEXCOORD_0") && readVec2Accessor(attrs->get("TEXCOORD_0")->asInt(-1), pUv) && pUv.size() == pPos.size();
                if (primHasUv) anyUv = true;

                std::vector<std::array<u16, 4>> pJoints;
                std::vector<std::array<f32, 4>> pWeights;
                const bool primHasSkin = attrs->get("JOINTS_0") && attrs->get("WEIGHTS_0") &&
                                         readJointsAccessor(attrs->get("JOINTS_0")->asInt(-1), pJoints) &&
                                         readWeightsAccessor(attrs->get("WEIGHTS_0")->asInt(-1), pWeights) &&
                                         pJoints.size() == pPos.size() && pWeights.size() == pPos.size();
                if (primHasSkin) anySkin = true;

                std::vector<u32> pIdx;
                if (const JsonVal* idxAcc = prim.get("indices")) {
                    if (!readIndexAccessor(idxAcc->asInt(-1), pIdx)) continue;
                } else {
                    pIdx.resize(pPos.size());
                    for (size_t k = 0; k < pPos.size(); ++k) pIdx[k] = static_cast<u32>(k);
                }

                u32 primMat = kInvalidU32;
                if (const JsonVal* mIdx = prim.get("material")) {
                    const i64 gmIdx = mIdx->asInt(-1);
                    if (gmIdx >= 0 && static_cast<size_t>(gmIdx) < gltfMatToSceneMat.size()) {
                        primMat = gltfMatToSceneMat[static_cast<size_t>(gmIdx)];
                    }
                }
                if (baseMat == kInvalidU32 && primMat != kInvalidU32) baseMat = primMat;

                u16 localMatSlot = 0;
                if (useTriMats && primMat != kInvalidU32) {
                    if (auto it = matToLocalSlot.find(primMat); it != matToLocalSlot.end()) {
                        localMatSlot = it->second;
                    } else if (cm.materialPalette.size() < 254) {
                        cm.materialPalette.push_back(primMat);
                        localMatSlot = static_cast<u16>(cm.materialPalette.size());
                        matToLocalSlot.emplace(primMat, localMatSlot);
                    }
                }

                const u32 vBase = static_cast<u32>(cm.positions.size());
                cm.positions.insert(cm.positions.end(), pPos.begin(), pPos.end());
                primSkins.resize(cm.positions.size());
                if (primHasSkin) {
                    for (size_t k = 0; k < pPos.size(); ++k) {
                        primSkins[vBase + k] = {pJoints[k], pWeights[k]};
                    }
                }

                const size_t tc = pIdx.size() / 3;
                for (size_t t = 0; t < tc; ++t) {
                    const u32 i0 = pIdx[t * 3 + 0], i1 = pIdx[t * 3 + 1], i2 = pIdx[t * 3 + 2];
                    if (i0 >= pPos.size() || i1 >= pPos.size() || i2 >= pPos.size()) continue;
                    cm.indices.push_back(vBase + i0);
                    cm.indices.push_back(vBase + i1);
                    cm.indices.push_back(vBase + i2);
                    cornerUvs.push_back(primHasUv ? pUv[i0] : Vec2f{0.0f, 0.0f});
                    cornerUvs.push_back(primHasUv ? pUv[i1] : Vec2f{0.0f, 0.0f});
                    cornerUvs.push_back(primHasUv ? pUv[i2] : Vec2f{0.0f, 0.0f});
                    if (useTriMats) cm.triMaterialIds.push_back(localMatSlot);
                }
            }

            if (cm.indices.size() >= 3) {
                // Save vertex positions before crease-splitting so skin weights remap accurately to split aliases!
                std::vector<Vec3f> preSplitPos = cm.positions;
                cm.creaseAngleDeg = 44.0f;
                cm.computeCreaseNormals(anyUv ? std::span<const Vec2f>(cornerUvs) : std::span<const Vec2f>{});
                cm.recomputeBounds();
                if (anySkin && !primSkins.empty()) {
                    // Remap each post-split vertex alias to nearest original vertex skin weight (exact position match)
                    auto& outSk = gltfMeshInfos[mi].skinVerts;
                    outSk.resize(cm.positions.size());
                    std::unordered_map<u64, u32> posHash;
                    posHash.reserve(preSplitPos.size() * 2u);
                    auto qKey = [](Vec3f p) -> u64 {
                        const u64 x = static_cast<u64>(static_cast<i64>(std::llround(p.x * 1e4f)) & 0x1FFFFFull);
                        const u64 y = static_cast<u64>(static_cast<i64>(std::llround(p.y * 1e4f)) & 0x1FFFFFull);
                        const u64 z = static_cast<u64>(static_cast<i64>(std::llround(p.z * 1e4f)) & 0x1FFFFFull);
                        return (x << 42) | (y << 21) | z;
                    };
                    for (u32 k = 0; k < preSplitPos.size(); ++k) posHash.try_emplace(qKey(preSplitPos[k]), k);
                    for (size_t k = 0; k < cm.positions.size(); ++k) {
                        if (auto it = posHash.find(qKey(cm.positions[k])); it != posHash.end()) {
                            outSk[k] = primSkins[it->second];
                        }
                    }
                }
                gltfMeshInfos[mi].meshIndex = static_cast<u32>(meshes.size());
                gltfMeshInfos[mi].baseMatId = baseMat;
                gltfMeshInfos[mi].sphere    = cm.sphere;
                meshes.push_back(std::move(cm));
                ++outResult.importedMeshes;
            }
        }
    }

    // 4. Nodes -> SceneStore Hierarchy (exact Float64 TRS / Matrix)
    const JsonVal* nodes = root.get("nodes");
    if (!nodes || nodes->kind != JsonVal::Kind::Array || nodes->arr.empty()) {
        if (outError) *outError = "GLB has no scene nodes";
        return false;
    }

    std::vector<i64> parentNodeIdx(nodes->arr.size(), -1);
    for (size_t i = 0; i < nodes->arr.size(); ++i) {
        if (const JsonVal* kids = nodes->arr[i].get("children"); kids && kids->kind == JsonVal::Kind::Array) {
            for (const auto& c : kids->arr) {
                const i64 ci = c.asInt(-1);
                if (ci >= 0 && static_cast<size_t>(ci) < nodes->arr.size()) parentNodeIdx[static_cast<size_t>(ci)] = static_cast<i64>(i);
            }
        }
    }

    HistoryEntry mergeHist{};
    mergeHist.label = "Import GLB";
    std::vector<EntityId> nodeEntity(nodes->arr.size(), EntityId::invalid());

    auto createNodeRec = [&](auto& self, size_t ni) -> EntityId {
        if (nodeEntity[ni].isValid()) return nodeEntity[ni];
        EntityId parentEid = EntityId::invalid();
        if (parentNodeIdx[ni] >= 0) parentEid = self(self, static_cast<size_t>(parentNodeIdx[ni]));

        const JsonVal& nd = nodes->arr[ni];
        Mat4d local = Mat4d::identity();
        if (const JsonVal* matArr = nd.get("matrix"); matArr && matArr->arr.size() == 16) {
            for (int k = 0; k < 16; ++k) local.m[k] = matArr->arr[static_cast<size_t>(k)].asNum(k % 5 == 0 ? 1.0 : 0.0);
        } else {
            Vec3d t{0, 0, 0};
            Vec3d s{1, 1, 1};
            Mat4d rot = Mat4d::identity();
            if (const JsonVal* tv = nd.get("translation"); tv && tv->arr.size() >= 3) {
                t = {tv->arr[0].asNum(0.0), tv->arr[1].asNum(0.0), tv->arr[2].asNum(0.0)};
            }
            if (const JsonVal* rv = nd.get("rotation"); rv && rv->arr.size() >= 4) {
                rot = quatToMat4d(rv->arr[0].asNum(0.0), rv->arr[1].asNum(0.0), rv->arr[2].asNum(0.0), rv->arr[3].asNum(1.0));
            }
            if (const JsonVal* sv = nd.get("scale"); sv && sv->arr.size() >= 3) {
                s = {sv->arr[0].asNum(1.0), sv->arr[1].asNum(1.0), sv->arr[2].asNum(1.0)};
            }
            local = Mat4d::mulAffine(Mat4d::translation(t), Mat4d::mulAffine(rot, Mat4d::scale(s)));
        }

        EntityCreateDesc desc{};
        desc.name   = nd.get("name") ? nd.get("name")->asStr() : ("Node_" + std::to_string(ni));
        desc.parent = parentEid;
        desc.local  = local;
        desc.kind   = EntityKind::Group;

        if (const JsonVal* mIdx = nd.get("mesh")) {
            const i64 mi = mIdx->asInt(-1);
            if (mi >= 0 && static_cast<size_t>(mi) < gltfMeshInfos.size() && gltfMeshInfos[static_cast<size_t>(mi)].meshIndex != kInvalidU32) {
                const auto& info = gltfMeshInfos[static_cast<size_t>(mi)];
                desc.kind        = EntityKind::Mesh;
                desc.meshIndex   = info.meshIndex;
                desc.materialId  = info.baseMatId;
                desc.localSphere = info.sphere;
                if (info.baseMatId != kInvalidU32 && info.baseMatId < scene.materials().size()) {
                    desc.colorRgba8 = scene.materials()[info.baseMatId].previewRgba8();
                }
            }
        }

        const EntityId eid = scene.createEntity(desc);
        nodeEntity[ni] = eid;
        if (merge) mergeHist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(eid)});
        if (!parentEid.isValid()) outResult.rootEntities.push_back(eid);
        ++outResult.importedEntities;
        return eid;
    };

    for (size_t i = 0; i < nodes->arr.size(); ++i) createNodeRec(createNodeRec, i);
    if (merge && !mergeHist.ops.empty()) scene.commitHistory(std::move(mergeHist));

    // 5. Optional glTF Morph Targets (`primitives[].targets[].POSITION`) -> native MorphTag poses!
    if (const JsonVal* gltfMeshesVal = root.get("meshes"); gltfMeshesVal && gltfMeshesVal->kind == JsonVal::Kind::Array) {
        for (size_t ni = 0; ni < nodes->arr.size(); ++ni) {
            const JsonVal* mIdxVal = nodes->arr[ni].get("mesh");
            if (!mIdxVal || !nodeEntity[ni].isValid()) continue;
            const i64 mi = mIdxVal->asInt(-1);
            if (mi < 0 || static_cast<size_t>(mi) >= gltfMeshesVal->arr.size()) continue;
            const JsonVal* prims = gltfMeshesVal->arr[static_cast<size_t>(mi)].get("primitives");
            if (!prims || prims->kind != JsonVal::Kind::Array || prims->arr.empty()) continue;
            const JsonVal* targets = prims->arr[0].get("targets");
            if (!targets || targets->kind != JsonVal::Kind::Array || targets->arr.empty()) continue;
            const u32 slot = scene.toDense(nodeEntity[ni]);
            const u32 sceneMeshIdx = scene.meshIndices()[slot];
            if (sceneMeshIdx >= meshes.size()) continue;
            auto& mt = scene.ensureMorphTag(nodeEntity[ni]);
            mt.capturePolygonRest(meshes[sceneMeshIdx]);
            for (size_t ti = 0; ti < targets->arr.size(); ++ti) {
                const JsonVal* posAcc = targets->arr[ti].get("POSITION");
                if (!posAcc) continue;
                std::vector<Vec3f> deltas;
                if (!readVec3Accessor(posAcc->asInt(-1), deltas)) continue;
                MorphPose mp{};
                mp.id   = "gltf_target_" + std::to_string(ti);
                mp.name = "Target " + std::to_string(ti + 1);
                const size_t nv = std::min(deltas.size(), mt.restPositions.size());
                for (size_t vi = 0; vi < nv; ++vi) {
                    if (dot(deltas[vi], deltas[vi]) > 1e-12f) mp.deltas.push_back({static_cast<u32>(vi), deltas[vi]});
                }
                mt.poses.push_back(std::move(mp));
            }
        }
    }

    // 6. Optional glTF Animations (`translation`, `rotation`, `scale`, `weights`) -> native 60fps AnimationSystem!
    auto readScalarFloatAccessor = [&](i64 accIdx, std::vector<f32>& out) -> bool {
        out.clear();
        if (!accessors || accIdx < 0 || static_cast<size_t>(accIdx) >= accessors->arr.size()) return false;
        const auto& acc = accessors->arr[static_cast<size_t>(accIdx)];
        const i64 bvi = acc.get("bufferView") ? acc.get("bufferView")->asInt(-1) : -1;
        const u32 cnt = static_cast<u32>(acc.get("count") ? acc.get("count")->asInt(0) : 0);
        const u32 aOff = static_cast<u32>(acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0);
        const JsonVal* bvs = root.get("bufferViews");
        if (!bvs || bvi < 0 || static_cast<size_t>(bvi) >= bvs->arr.size()) return false;
        const auto& bv = bvs->arr[static_cast<size_t>(bvi)];
        const u32 bvOff = static_cast<u32>(bv.get("byteOffset") ? bv.get("byteOffset")->asInt(0) : 0);
        const u32 stride = static_cast<u32>(bv.get("byteStride") ? bv.get("byteStride")->asInt(4) : 4);
        const size_t base = static_cast<size_t>(bvOff) + aOff;
        out.reserve(cnt);
        for (u32 k = 0; k < cnt && base + static_cast<size_t>(k) * stride + 4 <= binChunk.size(); ++k) {
            f32 v = 0.0f;
            std::memcpy(&v, binChunk.data() + base + static_cast<size_t>(k) * stride, 4);
            out.push_back(v);
        }
        return !out.empty();
    };
    auto readVec4Accessor = [&](i64 accIdx, std::vector<Vec4f>& out) -> bool {
        out.clear();
        if (!accessors || accIdx < 0 || static_cast<size_t>(accIdx) >= accessors->arr.size()) return false;
        const auto& acc = accessors->arr[static_cast<size_t>(accIdx)];
        const i64 bvi = acc.get("bufferView") ? acc.get("bufferView")->asInt(-1) : -1;
        const u32 cnt = static_cast<u32>(acc.get("count") ? acc.get("count")->asInt(0) : 0);
        const u32 aOff = static_cast<u32>(acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0);
        const JsonVal* bvs = root.get("bufferViews");
        if (!bvs || bvi < 0 || static_cast<size_t>(bvi) >= bvs->arr.size()) return false;
        const auto& bv = bvs->arr[static_cast<size_t>(bvi)];
        const u32 bvOff = static_cast<u32>(bv.get("byteOffset") ? bv.get("byteOffset")->asInt(0) : 0);
        const u32 stride = static_cast<u32>(bv.get("byteStride") ? bv.get("byteStride")->asInt(16) : 16);
        const size_t base = static_cast<size_t>(bvOff) + aOff;
        out.reserve(cnt);
        for (u32 k = 0; k < cnt && base + static_cast<size_t>(k) * stride + 16 <= binChunk.size(); ++k) {
            Vec4f v{};
            std::memcpy(&v, binChunk.data() + base + static_cast<size_t>(k) * stride, 16);
            out.push_back(v);
        }
        return !out.empty();
    };
    auto readMat4Accessor = [&](i64 accIdx, std::vector<Mat4d>& out) -> bool {
        out.clear();
        if (!accessors || accIdx < 0 || static_cast<size_t>(accIdx) >= accessors->arr.size()) return false;
        const auto& acc = accessors->arr[static_cast<size_t>(accIdx)];
        const i64 bvi = acc.get("bufferView") ? acc.get("bufferView")->asInt(-1) : -1;
        const u32 cnt = static_cast<u32>(acc.get("count") ? acc.get("count")->asInt(0) : 0);
        const u32 aOff = static_cast<u32>(acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0);
        const JsonVal* bvs = root.get("bufferViews");
        if (!bvs || bvi < 0 || static_cast<size_t>(bvi) >= bvs->arr.size()) return false;
        const auto& bv = bvs->arr[static_cast<size_t>(bvi)];
        const u32 bvOff = static_cast<u32>(bv.get("byteOffset") ? bv.get("byteOffset")->asInt(0) : 0);
        const u32 stride = static_cast<u32>(bv.get("byteStride") ? bv.get("byteStride")->asInt(64) : 64);
        const size_t base = static_cast<size_t>(bvOff) + aOff;
        out.reserve(cnt);
        for (u32 k = 0; k < cnt && base + static_cast<size_t>(k) * stride + 64 <= binChunk.size(); ++k) {
            f32 fm[16];
            std::memcpy(fm, binChunk.data() + base + static_cast<size_t>(k) * stride, 64);
            Mat4d m{};
            for (int c = 0; c < 16; ++c) m.m[c] = static_cast<f64>(fm[c]);
            out.push_back(m);
        }
        return !out.empty();
    };

    f64 importedAnimMaxSec = 0.0;
    if (const JsonVal* anims = root.get("animations"); anims && anims->kind == JsonVal::Kind::Array && !anims->arr.empty()) {
        const auto& anim0 = anims->arr[0];
        const JsonVal* channels = anim0.get("channels");
        const JsonVal* samplers = anim0.get("samplers");
        if (channels && channels->kind == JsonVal::Kind::Array && samplers && samplers->kind == JsonVal::Kind::Array) {
            f64 maxFrame = 60.0;
            for (const auto& ch : channels->arr) {
                const JsonVal* target = ch.get("target");
                const i64 sampIdx = ch.get("sampler") ? ch.get("sampler")->asInt(-1) : -1;
                if (!target || sampIdx < 0 || static_cast<size_t>(sampIdx) >= samplers->arr.size()) continue;
                const i64 targetNode = target->get("node") ? target->get("node")->asInt(-1) : -1;
                const std::string pathStr = target->get("path") ? target->get("path")->asStr() : std::string{};
                if (targetNode < 0 || static_cast<size_t>(targetNode) >= nodeEntity.size() || !nodeEntity[static_cast<size_t>(targetNode)].isValid()) continue;
                const auto& samp = samplers->arr[static_cast<size_t>(sampIdx)];
                const i64 inAcc = samp.get("input") ? samp.get("input")->asInt(-1) : -1;
                const i64 outAcc = samp.get("output") ? samp.get("output")->asInt(-1) : -1;
                if (inAcc < 0 || outAcc < 0) continue;

                std::vector<f32> times;
                if (!readScalarFloatAccessor(inAcc, times)) continue;
                for (f32 t : times) importedAnimMaxSec = std::max(importedAnimMaxSec, static_cast<f64>(t));
                const EntityId teid = nodeEntity[static_cast<size_t>(targetNode)];
                const Guid128 tg = scene.guids()[scene.toDense(teid)];

                if (pathStr == "translation" || pathStr == "scale") {
                    std::vector<Vec3f> vals;
                    if (readVec3Accessor(outAcc, vals)) {
                        const size_t nk = std::min(times.size(), vals.size());
                        const AnimChannelKind cx = (pathStr == "translation") ? AnimChannelKind::PosX : AnimChannelKind::SclX;
                        const AnimChannelKind cy = (pathStr == "translation") ? AnimChannelKind::PosY : AnimChannelKind::SclY;
                        const AnimChannelKind cz = (pathStr == "translation") ? AnimChannelKind::PosZ : AnimChannelKind::SclZ;
                        for (size_t k = 0; k < nk; ++k) {
                            const f64 fr = static_cast<f64>(times[k]) * 60.0;
                            maxFrame = std::max(maxFrame, fr);
                            scene.animation().setKey(tg, cx, fr, vals[k].x);
                            scene.animation().setKey(tg, cy, fr, vals[k].y);
                            scene.animation().setKey(tg, cz, fr, vals[k].z);
                        }
                    }
                } else if (pathStr == "rotation") {
                    std::vector<Vec4f> quats;
                    if (readVec4Accessor(outAcc, quats)) {
                        const size_t nk = std::min(times.size(), quats.size());
                        for (size_t k = 0; k < nk; ++k) {
                            const f64 fr = static_cast<f64>(times[k]) * 60.0;
                            maxFrame = std::max(maxFrame, fr);
                            const Mat4d rm = quatToMat4d(quats[k].x, quats[k].y, quats[k].z, quats[k].w);
                            const Vec3d deg = Mat4d::extractEulerXYZ(rm) * (180.0 / kPiD);
                            scene.animation().setKey(tg, AnimChannelKind::RotX, fr, deg.x);
                            scene.animation().setKey(tg, AnimChannelKind::RotY, fr, deg.y);
                            scene.animation().setKey(tg, AnimChannelKind::RotZ, fr, deg.z);
                        }
                    }
                } else if (pathStr == "weights") {
                    std::vector<f32> wvals;
                    const MorphTag* mt = scene.morphTag(teid);
                    if (mt && !mt->poses.empty() && readScalarFloatAccessor(outAcc, wvals)) {
                        const size_t nTargets = mt->poses.size();
                        for (size_t k = 0; k < times.size(); ++k) {
                            const f64 fr = static_cast<f64>(times[k]) * 60.0;
                            maxFrame = std::max(maxFrame, fr);
                            for (size_t p = 0; p < nTargets && k * nTargets + p < wvals.size(); ++p) {
                                scene.animation().setPropertyKey(tg, "morph." + std::to_string(p), fr, wvals[k * nTargets + p] * 100.0);
                            }
                        }
                    }
                }
            }
            scene.animation().timeline().endFrame = std::max(scene.animation().timeline().endFrame, std::ceil(maxFrame));
        }
    }

    // 7. glTF Skeletal Skins + Joint Animations -> MorphTag Pose Baking (Frame `morph.importSkeleton` parity!)
    if (const JsonVal* skinsVal = root.get("skins"); skinsVal && skinsVal->kind == JsonVal::Kind::Array) {
        scene.evaluateHierarchy(jobs);
        for (size_t ni = 0; ni < nodes->arr.size(); ++ni) {
            const JsonVal* skIdxVal = nodes->arr[ni].get("skin");
            const JsonVal* mIdxVal  = nodes->arr[ni].get("mesh");
            if (!skIdxVal || !mIdxVal || !nodeEntity[ni].isValid()) continue;
            const i64 si = skIdxVal->asInt(-1);
            const i64 mi = mIdxVal->asInt(-1);
            if (si < 0 || static_cast<size_t>(si) >= skinsVal->arr.size()) continue;
            if (mi < 0 || static_cast<size_t>(mi) >= gltfMeshInfos.size()) continue;
            const auto& info = gltfMeshInfos[static_cast<size_t>(mi)];
            if (info.meshIndex >= meshes.size() || info.skinVerts.size() != meshes[info.meshIndex].positions.size()) continue;

            const auto& skJson = skinsVal->arr[static_cast<size_t>(si)];
            const JsonVal* jointsJson = skJson.get("joints");
            if (!jointsJson || jointsJson->kind != JsonVal::Kind::Array || jointsJson->arr.empty()) continue;

            std::vector<EntityId> jointEntities;
            jointEntities.reserve(jointsJson->arr.size());
            for (const auto& jv : jointsJson->arr) {
                const i64 jni = jv.asInt(-1);
                jointEntities.push_back((jni >= 0 && static_cast<size_t>(jni) < nodeEntity.size()) ? nodeEntity[static_cast<size_t>(jni)] : EntityId::invalid());
            }
            std::vector<Mat4d> invBinds;
            if (const JsonVal* ibmAcc = skJson.get("inverseBindMatrices")) {
                readMat4Accessor(ibmAcc->asInt(-1), invBinds);
            }
            while (invBinds.size() < jointEntities.size()) invBinds.push_back(Mat4d::identity());

            const EntityId skinnedEid = nodeEntity[ni];
            const Guid128 skinnedGuid = scene.guids()[scene.toDense(skinnedEid)];
            const CanonicalMesh& restMesh = meshes[info.meshIndex];
            auto& mt = scene.ensureMorphTag(skinnedEid);
            if (mt.restPositions.empty()) mt.capturePolygonRest(restMesh);

            // Sample skeletal animation into up to 12 Morph poses + keyframed triangular blend weights!
            const u32 numSamples = (importedAnimMaxSec > 1e-4) ? 10u : 1u;
            const f64 maxFr = std::max(importedAnimMaxSec * 60.0, 1.0);
            std::vector<f64> sampleFrames;
            for (u32 s = 0; s < numSamples; ++s) {
                const f64 fr = (numSamples == 1u) ? 0.0 : (maxFr * static_cast<f64>(s) / static_cast<f64>(numSamples - 1u));
                sampleFrames.push_back(fr);
            }

            std::vector<u32> bakedPoseIndices;
            for (u32 s = 0; s < numSamples; ++s) {
                scene.animation().evaluateIntoScene(scene, sampleFrames[s]);
                scene.evaluateHierarchy(jobs);
                const Mat4d invMeshW = Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(skinnedEid)]);

                // Build skinning matrices per joint in skinned mesh local space
                std::vector<Mat4d> skinMats(jointEntities.size(), Mat4d::identity());
                for (size_t j = 0; j < jointEntities.size(); ++j) {
                    if (jointEntities[j].isValid() && scene.isAlive(jointEntities[j])) {
                        const Mat4d& jW = scene.worldTransforms()[scene.toDense(jointEntities[j])];
                        skinMats[j] = Mat4d::mulAffine(invMeshW, Mat4d::mulAffine(jW, invBinds[j]));
                    }
                }

                // Evaluate Linear Blend Skinning (LBS) per vertex
                CanonicalMesh posed = restMesh;
                for (size_t vi = 0; vi < posed.positions.size(); ++vi) {
                    const auto& sw = info.skinVerts[vi];
                    const f32 wSum = sw.weights[0] + sw.weights[1] + sw.weights[2] + sw.weights[3];
                    if (wSum <= 1e-5f) continue;
                    const Vec3d vp{restMesh.positions[vi].x, restMesh.positions[vi].y, restMesh.positions[vi].z};
                    Vec3d acc{0.0, 0.0, 0.0};
                    for (int k = 0; k < 4; ++k) {
                        if (sw.weights[k] <= 1e-6f || sw.joints[k] >= skinMats.size()) continue;
                        acc = acc + skinMats[sw.joints[k]].transformPoint(vp) * (static_cast<f64>(sw.weights[k]) / static_cast<f64>(wSum));
                    }
                    posed.positions[vi] = {static_cast<f32>(acc.x), static_cast<f32>(acc.y), static_cast<f32>(acc.z)};
                }
                const u32 pIdx = mt.addPoseFromPolygon(posed, "Skel_" + std::to_string(s + 1), MorphInterp::Linear);
                bakedPoseIndices.push_back(pIdx);
            }

            // Keyframe hat/triangular blend weights across timeline so playback smoothly animates the baked skeleton!
            if (numSamples > 1u) {
                for (u32 p = 0; p < bakedPoseIndices.size(); ++p) {
                    const std::string prop = "morph." + std::to_string(bakedPoseIndices[p]);
                    for (u32 s = 0; s < numSamples; ++s) {
                        scene.animation().setPropertyKey(skinnedGuid, prop, sampleFrames[s], (s == p) ? 100.0 : 0.0, InterpMode::Linear);
                    }
                }
                scene.animation().evaluateIntoScene(scene, 0.0);
            } else if (!bakedPoseIndices.empty()) {
                mt.setPoseWeight(bakedPoseIndices[0], 100.0);
            }
        }
    }

    scene.evaluateHierarchy(jobs);
    for (u32 i = 0; i < scene.count(); ++i) {
        if (scene.meshIndices()[i] == kInvalidU32) continue;
        const auto& ls = scene.localSpheres()[i];
        const Mat4d& w = scene.worldTransforms()[i];
        const Vec3d wc = w.transformPoint({ls.x, ls.y, ls.z});
        const f32 r = static_cast<f32>(static_cast<f64>(ls.r) * w.maxAxisScale());
        outResult.worldBounds.expand({static_cast<f32>(wc.x) - r, static_cast<f32>(wc.y) - r, static_cast<f32>(wc.z) - r});
        outResult.worldBounds.expand({static_cast<f32>(wc.x) + r, static_cast<f32>(wc.y) + r, static_cast<f32>(wc.z) + r});
    }
    return outResult.importedEntities > 0;
}

bool loadGlbFile(const std::filesystem::path& path,
                 SceneStore& scene,
                 std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs,
                 MeshImportResult& outResult,
                 bool merge,
                 std::string* outError) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        if (outError) *outError = "Failed to open GLB: " + pathToUtf8(path);
        return false;
    }
    const auto sz = f.tellg();
    if (sz <= 0) return false;
    std::vector<u8> bytes(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(bytes.data()), sz);
    return importGlbBytes(bytes, pathToUtf8(path.stem()), scene, meshes, jobs, outResult, merge, outError);
}

// =============================================================================
// GLB Exporter (Spec-compliant binary glTF 2.0 with PBR materials & UVs)
// =============================================================================

bool exportSceneToGlbBytes(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes) {
    std::vector<EvaluatedOccurrence> occs;
    scene.collectEvaluatedOccurrences(occs, false);
    if (occs.empty()) return false;

    std::vector<u8> bin;
    struct BvDesc { u32 offset, length, target; };
    struct AccDesc {
        u32 bv, count, compType;
        std::string type;
        bool hasMinMax = false;
        Vec3f mn{}, mx{};
    };
    struct PrimDesc { u32 posAcc, normAcc, uvAcc, idxAcc; i32 matIdx; bool hasUv; };
    struct MeshOutDesc { std::vector<PrimDesc> prims; };
    struct NodeDesc { std::string name; u32 meshIdx; };

    std::vector<BvDesc>      bvs;
    std::vector<AccDesc>     accs;
    std::vector<MeshOutDesc> outMeshes;
    std::vector<NodeDesc>    nodes;

    auto appendBin = [&](const void* data, size_t len, u32 target) -> u32 {
        while (bin.size() & 3u) bin.push_back(0u);
        const u32 off = static_cast<u32>(bin.size());
        bin.resize(off + len);
        if (len > 0) std::memcpy(bin.data() + off, data, len);
        const u32 bvIdx = static_cast<u32>(bvs.size());
        bvs.push_back({off, static_cast<u32>(len), target});
        return bvIdx;
    };

    for (size_t oi = 0; oi < occs.size(); ++oi) {
        const auto& occ = occs[oi];
        if (occ.meshIndex >= meshes.size()) continue;
        const CanonicalMesh& m = meshes[occ.meshIndex];
        const size_t vc = m.positions.size();
        const size_t tc = m.indices.size() / 3;
        if (vc == 0 || tc == 0) continue;

        const bool flipWinding = (occ.world.determinant3x3() < 0.0);
        const Mat4d invT = Mat4d::inverseAffine(occ.world);

        std::vector<Vec3f> wPos(vc);
        std::vector<Vec3f> wNorm(vc);
        Aabb3f box{};
        for (size_t v = 0; v < vc; ++v) {
            wPos[v] = occ.world.transformPoint({m.positions[v].x, m.positions[v].y, m.positions[v].z}).toFloat();
            box.expand(wPos[v]);
            const Vec3f ln = (v < m.normals.size()) ? m.normals[v] : Vec3f{0, 1, 0};
            Vec3d wn{
                invT.m[0] * ln.x + invT.m[1] * ln.y + invT.m[2]  * ln.z,
                invT.m[4] * ln.x + invT.m[5] * ln.y + invT.m[6]  * ln.z,
                invT.m[8] * ln.x + invT.m[9] * ln.y + invT.m[10] * ln.z
            };
            if (flipWinding) wn = -wn;
            wNorm[v] = normalize(wn).toFloat();
        }

        const u32 posBv = appendBin(wPos.data(),  wPos.size() * 12, 34962u);
        const u32 nrmBv = appendBin(wNorm.data(), wNorm.size() * 12, 34962u);

        const u32 posAcc = static_cast<u32>(accs.size());
        accs.push_back({posBv, static_cast<u32>(vc), 5126u, "VEC3", true, box.min, box.max});
        const u32 nrmAcc = static_cast<u32>(accs.size());
        accs.push_back({nrmBv, static_cast<u32>(vc), 5126u, "VEC3", false, {}, {}});

        u32 uvAcc = 0;
        const bool hasUv = (m.uvs.size() == vc);
        if (hasUv) {
            const u32 uvBv = appendBin(m.uvs.data(), m.uvs.size() * 8, 34962u);
            uvAcc = static_cast<u32>(accs.size());
            accs.push_back({uvBv, static_cast<u32>(vc), 5126u, "VEC2", false, {}, {}});
        }

        const i32 baseMatIdx = (occ.materialId != kInvalidU32 && occ.materialId < scene.materials().size())
                                   ? static_cast<i32>(occ.materialId)
                                   : -1;
        MeshOutDesc meshOut{};
        const bool hasFaceMasks = (m.triMaterialIds.size() == tc && !m.materialPalette.empty());
        if (!hasFaceMasks) {
            std::vector<u32> idx(tc * 3);
            for (size_t t = 0; t < tc; ++t) {
                idx[t * 3 + 0] = m.indices[t * 3 + 0];
                idx[t * 3 + 1] = m.indices[t * 3 + (flipWinding ? 2 : 1)];
                idx[t * 3 + 2] = m.indices[t * 3 + (flipWinding ? 1 : 2)];
            }
            const u32 idxBv  = appendBin(idx.data(), idx.size() * 4, 34963u);
            const u32 idxAcc = static_cast<u32>(accs.size());
            accs.push_back({idxBv, static_cast<u32>(idx.size()), 5125u, "SCALAR", false, {}, {}});
            meshOut.prims.push_back({posAcc, nrmAcc, uvAcc, idxAcc, baseMatIdx, hasUv});
        } else {
            // Preserve per-face material masks as distinct glTF primitives (BUG-P025).
            std::vector<i32> matOrder;
            std::unordered_map<i32, std::vector<u32>> buckets;
            for (size_t t = 0; t < tc; ++t) {
                const u16 slot = m.triMaterialIds[t];
                i32 triMat = baseMatIdx;
                if (slot > 0u && static_cast<size_t>(slot - 1u) < m.materialPalette.size()) {
                    const u32 gMat = m.materialPalette[slot - 1u];
                    triMat = (gMat < scene.materials().size()) ? static_cast<i32>(gMat) : -1;
                }
                auto [it, inserted] = buckets.emplace(triMat, std::vector<u32>{});
                if (inserted) matOrder.push_back(triMat);
                it->second.push_back(m.indices[t * 3 + 0]);
                it->second.push_back(m.indices[t * 3 + (flipWinding ? 2 : 1)]);
                it->second.push_back(m.indices[t * 3 + (flipWinding ? 1 : 2)]);
            }
            for (i32 matIdx : matOrder) {
                const auto& bucket = buckets[matIdx];
                if (bucket.empty()) continue;
                const u32 idxBv  = appendBin(bucket.data(), bucket.size() * 4, 34963u);
                const u32 idxAcc = static_cast<u32>(accs.size());
                accs.push_back({idxBv, static_cast<u32>(bucket.size()), 5125u, "SCALAR", false, {}, {}});
                meshOut.prims.push_back({posAcc, nrmAcc, uvAcc, idxAcc, matIdx, hasUv});
            }
        }
        if (meshOut.prims.empty()) continue;
        const u32 meshOutIdx = static_cast<u32>(outMeshes.size());
        outMeshes.push_back(std::move(meshOut));
        nodes.push_back({m.name.empty() ? ("Mesh_" + std::to_string(oi)) : m.name, meshOutIdx});
    }

    if (outMeshes.empty()) return false;
    while (bin.size() & 3u) bin.push_back(0u);

    std::ostringstream js;
    js << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Frame Native\"},";
    js << "\"scene\":0,\"scenes\":[{\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); ++i) js << (i ? "," : "") << i;
    js << "]}],";

    js << "\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); ++i) {
        js << (i ? "," : "") << "{\"name\":\"" << jsonEscape(nodes[i].name) << "\",\"mesh\":" << nodes[i].meshIdx << "}";
    }
    js << "],";

    if (!scene.materials().empty()) {
        js << "\"materials\":[";
        for (size_t i = 0; i < scene.materials().size(); ++i) {
            const auto& m = scene.materials()[i];
            const Vec3f lin = MaterialRecord::hslToLinear(m.h, m.s, m.l);
            const f64 alpha = std::clamp(1.0 - m.opac * 0.01, 0.0, 1.0);
            js << (i ? "," : "") << "{\"name\":\"" << jsonEscape(m.name) << "\",\"pbrMetallicRoughness\":{"
               << "\"baseColorFactor\":[" << lin.x << "," << lin.y << "," << lin.z << "," << alpha << "],"
               << "\"metallicFactor\":" << std::clamp(m.metal * 0.01, 0.0, 1.0) << ","
               << "\"roughnessFactor\":" << std::clamp(m.rough * 0.01, 0.02, 1.0) << "}";
            if (m.opac > 0.5) js << ",\"alphaMode\":\"BLEND\"";
            js << "}";
        }
        js << "],";
    }

    js << "\"meshes\":[";
    for (size_t i = 0; i < outMeshes.size(); ++i) {
        js << (i ? "," : "") << "{\"primitives\":[";
        for (size_t pi = 0; pi < outMeshes[i].prims.size(); ++pi) {
            const auto& p = outMeshes[i].prims[pi];
            js << (pi ? "," : "") << "{\"attributes\":{\"POSITION\":" << p.posAcc
               << ",\"NORMAL\":" << p.normAcc;
            if (p.hasUv) js << ",\"TEXCOORD_0\":" << p.uvAcc;
            js << "},\"indices\":" << p.idxAcc;
            if (p.matIdx >= 0) js << ",\"material\":" << p.matIdx;
            js << "}";
        }
        js << "]}";
    }
    js << "],";

    js << "\"accessors\":[";
    for (size_t i = 0; i < accs.size(); ++i) {
        const auto& a = accs[i];
        js << (i ? "," : "") << "{\"bufferView\":" << a.bv << ",\"componentType\":" << a.compType
           << ",\"count\":" << a.count << ",\"type\":\"" << a.type << "\"";
        if (a.hasMinMax) {
            js << ",\"min\":[" << a.mn.x << "," << a.mn.y << "," << a.mn.z << "]"
               << ",\"max\":[" << a.mx.x << "," << a.mx.y << "," << a.mx.z << "]";
        }
        js << "}";
    }
    js << "],";

    js << "\"bufferViews\":[";
    for (size_t i = 0; i < bvs.size(); ++i) {
        js << (i ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << bvs[i].offset
           << ",\"byteLength\":" << bvs[i].length << ",\"target\":" << bvs[i].target << "}";
    }
    js << "],";

    js << "\"buffers\":[{\"byteLength\":" << bin.size() << "}]}";

    std::string jsonStr = js.str();
    while (jsonStr.size() & 3u) jsonStr.push_back(' ');

    const u32 jsonLen  = static_cast<u32>(jsonStr.size());
    const u32 binLen   = static_cast<u32>(bin.size());
    const u32 totalLen = 12u + 8u + jsonLen + 8u + binLen;

    outBytes.resize(totalLen);
    auto writeU32 = [&](size_t off, u32 v) { std::memcpy(outBytes.data() + off, &v, 4); };
    writeU32(0, 0x46546C67u); // "glTF"
    writeU32(4, 2u);
    writeU32(8, totalLen);

    writeU32(12, jsonLen);
    writeU32(16, 0x4E4F534Au); // "JSON"
    std::memcpy(outBytes.data() + 20, jsonStr.data(), jsonLen);

    const size_t binOff = 20u + jsonLen;
    writeU32(binOff + 0, binLen);
    writeU32(binOff + 4, 0x004E4942u); // "BIN\0"
    if (binLen > 0) std::memcpy(outBytes.data() + binOff + 8, bin.data(), binLen);
    return true;
}

bool saveGlbFile(const std::filesystem::path& path,
                 const SceneStore& scene,
                 std::span<const CanonicalMesh> meshes,
                 std::string* outError) {
    std::vector<u8> bytes;
    if (!exportSceneToGlbBytes(scene, meshes, bytes)) {
        if (outError) *outError = "No visible geometry to export as GLB";
        return false;
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) {
        if (outError) *outError = "Failed to create GLB file: " + pathToUtf8(path);
        return false;
    }
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return f.good();
}

} // namespace frame::io
