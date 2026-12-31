#include "io/field_reader.hpp"
#include "io/web_io.hpp"
#include "io/uri.hpp"
#include "geometry/position_index.hpp"
#include "core/base64.hpp"
#include "core/protocol_json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::io {

namespace {

inline f64 clamp01(f64 v) {
    if (!std::isfinite(v)) return 0.0;
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

inline void rgbToHslWeb(f64 r, f64 g, f64 b, f64& outH, f64& outS, f64& outL) {
    const f64 hi = std::max({r, g, b});
    const f64 lo = std::min({r, g, b});
    const f64 d = hi - lo;
    const f64 l = (hi + lo) * 0.5;
    f64 h = 0.0;
    if (d != 0.0) {
        if (hi == r) h = ((g - b) / d + (g < b ? 6.0 : 0.0)) * 60.0;
        else if (hi == g) h = ((b - r) / d + 2.0) * 60.0;
        else h = ((r - g) / d + 4.0) * 60.0;
    }
    const f64 den = 1.0 - std::abs(2.0 * l - 1.0);
    outH = h;
    outS = (d != 0.0 && den > 0.0) ? (d / den) * 100.0 : 0.0;
    outL = l * 100.0;
}

using hash::FrameValue;

bool safeInt(const FrameValue* value, i64& out) {
    if (!value || !value->isNumber()) return false;
    const f64 n = value->asNumber();
    if (std::trunc(n) != n || std::abs(n) > 9007199254740991.0) return false;
    out = static_cast<i64>(n);
    return true;
}

bool finiteNumber(const FrameValue* value, f64& out) {
    if (!value || !value->isNumber()) return false;
    out = value->asNumber();
    return true;
}

// =============================================================================
// Base64 & Data URI Decoder
// =============================================================================

bool decodeDataUri(std::string_view uri, std::vector<u8>& out) {
    out.clear();
    if (uri.size() < 5 || uri.substr(0, 5) != "data:") return false;
    const size_t comma = uri.find(',', 5);
    if (comma == std::string_view::npos) return false;
    const std::string_view meta = uri.substr(5, comma - 5);
    const std::string_view body = uri.substr(comma + 1);
    bool isBase64 = false;
    if (meta.size() >= 7) {
        std::string tail(meta.substr(meta.size() - 7));
        for (char& c : tail) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (tail == ";base64") isBase64 = true;
    }
    if (isBase64) return decodeBase64Any(body, out);
    return decodeUriComponent(body, out);
}

bool isSupportedImageMime(std::string_view mime) {
    if (mime.empty()) return true;
    std::string lo(mime);
    for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lo == "image/png" || lo == "image/jpeg" || lo == "image/jpg" || lo == "image/webp" ||
           lo == "image/gif" || lo == "image/bmp" || lo == "image/avif" || lo == "image/svg+xml";
}

bool isUnsupportedImageMagic(std::span<const u8> d) {
    if (d.size() < 4) return false;
    return (d[0] == 0xABu && d[1] == 0x4Bu && d[2] == 0x54u && d[3] == 0x58u) || // KTX2
           (d[0] == 0x44u && d[1] == 0x44u && d[2] == 0x53u && d[3] == 0x20u);   // DDS
}

bool isSupportedExtension(std::string_view ext) {
    static constexpr std::string_view kSupported[] = {
        "KHR_materials_unlit",
        "KHR_texture_transform",
        "KHR_mesh_quantization",
        "EXT_texture_webp",
        "KHR_materials_pbrSpecularGlossiness",
        "KHR_materials_ior",
        "KHR_materials_transmission",
        "KHR_materials_emissive_strength",
        "KHR_materials_clearcoat",
        "KHR_materials_specular",
        "KHR_materials_sheen",
        "KHR_materials_volume",
        "EXT_mesh_gpu_instancing",
    };
    for (auto s : kSupported) if (s == ext) return true;
    return false;
}

struct CompSpec {
    size_t bytes = 0;
    f64 normDiv = 1.0;
    i32 code = 0;
};

bool getCompSpec(i64 ct, CompSpec& out) {
    switch (ct) {
    case 5120: out = {1, 127.0, 5120}; return true;
    case 5121: out = {1, 255.0, 5121}; return true;
    case 5122: out = {2, 32767.0, 5122}; return true;
    case 5123: out = {2, 65535.0, 5123}; return true;
    case 5125: out = {4, 4294967295.0, 5125}; return true;
    case 5126: out = {4, 1.0, 5126}; return true;
    default: return false;
    }
}

u32 typeDims(std::string_view t) {
    if (t == "SCALAR") return 1;
    if (t == "VEC2") return 2;
    if (t == "VEC3") return 3;
    if (t == "VEC4") return 4;
    if (t == "MAT4") return 16;
    return 0;
}

f64 readCompVal(const u8* p, const CompSpec& c, bool normalized) {
    f64 x = 0.0;
    switch (c.code) {
    case 5120: x = static_cast<f64>(loadField<i8>(p)); break;
    case 5121: x = static_cast<f64>(p[0]); break;
    case 5122: x = static_cast<f64>(loadField<i16>(p)); break;
    case 5123: x = static_cast<f64>(loadField<u16>(p)); break;
    case 5125: x = static_cast<f64>(loadField<u32>(p)); break;
    case 5126: x = static_cast<f64>(loadField<f32>(p)); break;
    default: break;
    }
    return normalized ? std::max(-1.0, x / c.normDiv) : x;
}

// Read packed and interleaved values in place. Sparse-only accessors can describe
// a large implicit zero range with just a few stored rows.
struct Accessor {
    CompSpec format{};
    size_t count = 0, stride = 0;
    u32 width = 0; // Zero denotes sequential indices for an unindexed primitive.
    bool normalized = false;
    const u8* base = nullptr;
    struct Override { u32 index; const u8* data; };
    std::vector<Override> sparse;

    size_t size() const { return count * (width ? width : 1u); }
    size_t lower(size_t row) const {
        const auto it = std::lower_bound(sparse.begin(), sparse.end(), row,
            [](const Override& a, size_t b) { return a.index < b; });
        return static_cast<size_t>(it - sparse.begin());
    }
    const u8* data(size_t row) const {
        if (!sparse.empty()) {
            const size_t i = lower(row);
            if (i < sparse.size() && sparse[i].index == row) return sparse[i].data;
        }
        return base ? base + row * stride : nullptr;
    }
    f64 index(size_t i) const {
        if (!width) return static_cast<f64>(i);
        const auto* p = data(i);
        return p ? readCompVal(p, format, normalized) : 0.0;
    }
    const f64* readRow(size_t row, f64* dst) const {
        if (row >= count) return nullptr;
        const auto* p = data(row);
        for (u32 k = 0; k < width; ++k)
            dst[k] = p ? readCompVal(p + k * format.bytes, format, normalized) : 0.0;
        return dst;
    }
    void copyTo(std::vector<f64>& dst) const {
        dst.resize(size());
        for (size_t i = 0; i < count; ++i) readRow(i, dst.data() + i * width);
    }
};

inline std::array<f64, 16> identityMat16() {
    return {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
}

inline std::array<f64, 12> packMat12(const std::array<f64, 16>& m) {
    return {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14]};
}

inline f64 det3x3(const std::array<f64, 16>& m) {
    return m[0] * (m[5] * m[10] - m[6] * m[9]) -
           m[4] * (m[1] * m[10] - m[2] * m[9]) +
           m[8] * (m[1] * m[6]  - m[2] * m[5]);
}

inline bool allFinite16(const std::array<f64, 16>& m) {
    for (f64 v : m) if (!std::isfinite(v)) return false;
    return true;
}

std::array<f64, 16> trsMatrix(const f64* tr, const f64* ro, const f64* sc, f64 units) {
    f64 x = 0.0, y = 0.0, z = 0.0, w = 1.0;
    if (ro && std::isfinite(ro[0]) && std::isfinite(ro[1]) && std::isfinite(ro[2]) && std::isfinite(ro[3])) {
        const f64 qLen = std::hypot(std::hypot(ro[0], ro[1]), std::hypot(ro[2], ro[3]));
        if (qLen > 1e-12) { x = ro[0] / qLen; y = ro[1] / qLen; z = ro[2] / qLen; w = ro[3] / qLen; }
    }
    f64 sx = 1.0, sy = 1.0, sz = 1.0;
    if (sc && std::isfinite(sc[0]) && std::isfinite(sc[1]) && std::isfinite(sc[2])) {
        sx = sc[0]; sy = sc[1]; sz = sc[2];
    }
    f64 tx = 0.0, ty = 0.0, tz = 0.0;
    if (tr && std::isfinite(tr[0]) && std::isfinite(tr[1]) && std::isfinite(tr[2])) {
        tx = tr[0]; ty = tr[1]; tz = tr[2];
    }
    std::array<f64, 16> m = identityMat16();
    m[0] = (1.0 - 2.0 * (y * y + z * z)) * sx;
    m[1] = (2.0 * (x * y + z * w)) * sx;
    m[2] = (2.0 * (x * z - y * w)) * sx;
    m[4] = (2.0 * (x * y - z * w)) * sy;
    m[5] = (1.0 - 2.0 * (x * x + z * z)) * sy;
    m[6] = (2.0 * (y * z + x * w)) * sy;
    m[8] = (2.0 * (x * z + y * w)) * sz;
    m[9] = (2.0 * (y * z - x * w)) * sz;
    m[10] = (1.0 - 2.0 * (x * x + y * y)) * sz;
    m[12] = tx * units;
    m[13] = ty * units;
    m[14] = tz * units;
    return m;
}

bool readFiniteArray(const FrameValue* v, size_t n, f64* dst) {
    if (!v || !v->isArray() || v->arrayVal.size() != n) return false;
    for (size_t i = 0; i < n; ++i) {
        if (!finiteNumber(&v->arrayVal[i], dst[i])) return false;
    }
    return true;
}

} // namespace

bool GltfDocument::read(std::span<const u8> primaryBytes, std::string* error) {
    *this = {};
    if (error) error->clear();
    auto fail = [&](const char* msg) {
        if (error) *error = msg;
        return false;
    };
    if (primaryBytes.empty()) return fail("Failed to parse glTF JSON");
    auto stripJsonSpan = [](std::span<const u8> chunk) -> std::string_view {
        size_t off = 0, end = chunk.size();
        if (end >= 3 && chunk[0] == 0xEFu && chunk[1] == 0xBBu && chunk[2] == 0xBFu) off = 3;
        while (end > off && chunk[end - 1] == 0u) --end;
        return std::string_view(reinterpret_cast<const char*>(chunk.data() + off), end - off);
    };

    std::string_view jsonText;

    if (primaryBytes.size() >= 12 && loadField<u32>(primaryBytes.data()) == 0x46546C67u) {
        const u32 version = loadField<u32>(primaryBytes.data() + 4);
        const u32 total = loadField<u32>(primaryBytes.data() + 8);
        const size_t limit = total;
        if (version != 2u || total != primaryBytes.size() || total < 20u) return fail("Invalid GLB header");
        size_t at = 12;
        while (limit - at >= 8u) {
            const u32 n = loadField<u32>(primaryBytes.data() + at);
            const u32 kind = loadField<u32>(primaryBytes.data() + at + 4);
            at += 8;
            if (n > limit - at) return fail("Invalid GLB chunk");
            if ((n & 3u) != 0u) return fail("Truncated GLB chunk");
            if (kind == 0x4E4F534Au) {
                if (!jsonText.empty() || at != 20u) return fail("Invalid GLB JSON chunk");
                jsonText = stripJsonSpan(primaryBytes.subspan(at, n));
            } else if (kind == 0x004E4942u) {
                if (hasBin || jsonText.empty()) return fail("Invalid GLB BIN chunk order");
                binChunk = primaryBytes.subspan(at, n);
                hasBin = true;
            }
            at += n;
        }
        if (at != limit) return fail("Truncated GLB chunk header");
        if (jsonText.empty()) return fail("GLB missing JSON chunk");
    } else {
        jsonText = stripJsonSpan(primaryBytes);
    }

    if (!protocol::JsonParser(jsonText, true).parse(doc, nullptr, true) || !doc.isObject()) return fail("Failed to parse glTF JSON");
    return true;
}

std::vector<std::string_view> GltfDocument::externalUris() const {
    std::vector<std::string_view> outUris;
    std::unordered_set<std::string_view> seen;
    auto collectFrom = [&](const char* key) {
        const FrameValue* arr = doc.findKey(key);
        if (!arr || !arr->isArray()) return;
        for (const auto& item : arr->arrayVal) {
            const FrameValue* u = item.findKey("uri");
            if (u && u->isString() && !u->strVal.starts_with("data:")) {
                if (seen.insert(u->strVal).second) outUris.push_back(u->strVal);
            }
        }
    };
    collectFrom("buffers");
    collectFrom("images");
    return outUris;
}

bool decodeGltfWeb(std::span<const u8> primaryBytes,
                   std::span<const GltfExternalResource> externalResources,
                   ParsedGltfScene& out,
                   std::string* outError,
                   const GltfDecodeOptions& options) {
    GltfDocument input;
    if (!input.read(primaryBytes, outError)) {
        out = {};
        return false;
    }
    return input.decode(externalResources, out, outError, options);
}

bool GltfDocument::decode(std::span<const GltfExternalResource> externalResources,
                          ParsedGltfScene& out, std::string* outError, const GltfDecodeOptions& options) const {
    out = {};
    if (outError) outError->clear();

    auto fail = [&](std::string_view msg) -> bool {
        if (outError) *outError = std::string(msg);
        return false;
    };

    const FrameValue* asset = doc.findKey("asset");
    const FrameValue* ver = asset ? asset->findKey("version") : nullptr;
    if (!ver || !ver->isString() || ver->strVal.size() < 2 || ver->strVal[0] != '2' || ver->strVal[1] != '.') {
        return fail("Expected glTF 2.0");
    }

    for (const char* key : {"buffers", "bufferViews", "accessors", "nodes", "meshes", "materials", "textures", "images", "skins", "animations", "scenes", "extensionsRequired"}) {
        if (const FrameValue* v = doc.findKey(key); v && !v->isArray())
            return fail(std::string("glTF ") + key + " must be an array");
    }

    // Required extensions check
    if (const FrameValue* req = doc.findKey("extensionsRequired"); req && req->isArray()) {
        for (const auto& e : req->arrayVal) {
            if (e.isString() && !isSupportedExtension(e.strVal)) {
                out.report.unsupportedExtensions.push_back(e.strVal);
            }
        }
    }

    // Lookup external resource by exact URI
    std::unordered_map<std::string_view, const GltfExternalResource*> extMap;
    extMap.reserve(externalResources.size());
    for (const auto& r : externalResources) extMap.emplace(r.uri, &r);

    auto resolveUri = [&](const std::string& uri, std::vector<u8>& ownedBuf, std::span<const u8>& outSpan) -> bool {
        if (uri.starts_with("data:")) {
            if (!decodeDataUri(uri, ownedBuf)) return false;
            outSpan = ownedBuf;
            return true;
        }
        if (const auto it = extMap.find(uri); it != extMap.end()) {
            if (it->second->missing) return false;
            outSpan = it->second->bytes;
            return true;
        }
        return options.externalResource && options.externalResource(uri, outSpan);
    };

    ExpansionBudget storage;

    // Buffers
    struct ResolvedBuffer {
        bool valid = false;
        std::vector<u8> owned;
        std::span<const u8> view;
    };
    std::vector<ResolvedBuffer> buffers;
    const FrameValue* buffersVal = doc.findKey("buffers");
    if (buffersVal && buffersVal->isArray()) {
        buffers.resize(buffersVal->arrayVal.size());
        for (size_t i = 0; i < buffersVal->arrayVal.size(); ++i) {
            const FrameValue& b = buffersVal->arrayVal[i];
            const FrameValue* uriVal = b.findKey("uri");
            const FrameValue* blVal = b.findKey("byteLength");
            i64 byteLen = -1;
            const bool hasValidLen = safeInt(blVal, byteLen) && byteLen >= 0;
            std::span<const u8> data;
            bool ok = false;
            if (hasValidLen && uriVal && uriVal->isString()) {
                ok = resolveUri(uriVal->strVal, buffers[i].owned, data);
            } else if (i == 0 && hasBin) {
                data = binChunk;
                ok = true;
            }
            if (!ok || !hasValidLen) {
                const std::string label = (uriVal && uriVal->isString()) ? uriVal->strVal : ("buffer:" + std::to_string(i));
                out.report.missingBuffers.push_back(label);
                continue;
            }
            if (static_cast<u64>(byteLen) > data.size()) {
                return fail("Invalid or truncated glTF buffer");
            }
            buffers[i].valid = true;
            buffers[i].view = data.first(static_cast<size_t>(byteLen));
        }
    } else if (hasBin && !binChunk.empty()) {
        return fail("GLB BIN chunk has no buffer declaration");
    }

    const FrameValue* bufferViewsVal = doc.findKey("bufferViews");
    const FrameValue* accessorsVal = doc.findKey("accessors");
    const FrameValue* imagesVal = doc.findKey("images");
    const FrameValue* texturesVal = doc.findKey("textures");
    const FrameValue* materialsVal = doc.findKey("materials");
    const FrameValue* meshesVal = doc.findKey("meshes");
    const FrameValue* nodesVal = doc.findKey("nodes");

    struct BVSlice {
        std::span<const u8> data;
        size_t stride = 0;
    };
    auto getBufferView = [&](i64 id, BVSlice& outBv, std::string& err, bool* fromInput = nullptr) -> bool {
        if (!bufferViewsVal || !bufferViewsVal->isArray() || id < 0 ||
            static_cast<u64>(id) >= bufferViewsVal->arrayVal.size()) {
            err = "Invalid glTF bufferView";
            return false;
        }
        const FrameValue& b = bufferViewsVal->arrayVal[static_cast<size_t>(id)];
        i64 bufIdx = -1, at = 0, len = -1;
        if (!safeInt(b.findKey("buffer"), bufIdx) || bufIdx < 0 ||
            static_cast<u64>(bufIdx) >= buffers.size() || !buffers[static_cast<size_t>(bufIdx)].valid) {
            err = "Invalid glTF bufferView";
            return false;
        }
        if (const FrameValue* bo = b.findKey("byteOffset")) {
            if (!safeInt(bo, at) || at < 0) { err = "Invalid glTF bufferView"; return false; }
        }
        if (!safeInt(b.findKey("byteLength"), len) || len < 0) {
            err = "Invalid glTF bufferView";
            return false;
        }
        const auto& buffer = buffers[static_cast<size_t>(bufIdx)];
        const auto data = buffer.view;
        if (fromInput) *fromInput = buffer.owned.empty();
        if (static_cast<u64>(at) > data.size() || static_cast<u64>(len) > data.size() - static_cast<size_t>(at)) {
            err = "Invalid glTF bufferView";
            return false;
        }
        i64 stride = 0;
        if (const FrameValue* bs = b.findKey("byteStride")) {
            if (!safeInt(bs, stride) || stride < 0 || static_cast<u64>(stride) > SIZE_MAX) { err = "Invalid glTF bufferView"; return false; }
        }
        outBv = {data.subspan(static_cast<size_t>(at), static_cast<size_t>(len)), static_cast<size_t>(stride)};
        return true;
    };

    auto readAccessor = [&](i64 id, std::string_view reqType, bool allowNonFinite,
                            Accessor& dst, std::string& err) -> bool {
        if (!accessorsVal || !accessorsVal->isArray() || id < 0 ||
            static_cast<u64>(id) >= accessorsVal->arrayVal.size()) {
            err = "Invalid glTF accessor";
            return false;
        }
        const FrameValue& a = accessorsVal->arrayVal[static_cast<size_t>(id)];
        i64 ct = -1, count = -1;
        CompSpec c{};
        const FrameValue* typeVal = a.findKey("type");
        const u32 size = (typeVal && typeVal->isString()) ? typeDims(typeVal->strVal) : 0u;
        if (!safeInt(a.findKey("componentType"), ct) || !getCompSpec(ct, c) ||
            size == 0u || (!reqType.empty() && typeVal->strVal != reqType) ||
            !safeInt(a.findKey("count"), count) || count < 0 ||
            static_cast<u64>(count) > SIZE_MAX / size) {
            err = "Invalid glTF accessor";
            return false;
        }
        dst.format = c;
        dst.count = static_cast<size_t>(count);
        dst.width = size;
        dst.normalized = a.getBool("normalized");

        if (const FrameValue* bvi = a.findKey("bufferView")) {
            i64 bvIdx = -1;
            if (!safeInt(bvi, bvIdx)) { err = "Invalid glTF bufferView"; return false; }
            BVSlice bv{};
            if (!getBufferView(bvIdx, bv, err)) return false;
            const size_t elemBytes = c.bytes * static_cast<size_t>(size);
            const size_t stride = bv.stride ? bv.stride : elemBytes;
            i64 offset = 0;
            if (const FrameValue* ao = a.findKey("byteOffset")) {
                if (!safeInt(ao, offset) || offset < 0) { err = "glTF accessor exceeds bufferView"; return false; }
            }
            if (stride < elemBytes || static_cast<u64>(offset) > bv.data.size() ||
                (count > 0 && (elemBytes > bv.data.size() - static_cast<size_t>(offset) ||
                    dst.count - 1 > (bv.data.size() - static_cast<size_t>(offset) - elemBytes) / stride))) {
                err = "glTF accessor exceeds bufferView";
                return false;
            }
            if (count) dst.base = bv.data.data() + static_cast<size_t>(offset);
            dst.stride = stride;
        }

        if (const FrameValue* sparse = a.findKey("sparse"); sparse && sparse->isObject()) {
            const FrameValue* si = sparse->findKey("indices");
            const FrameValue* sv = sparse->findKey("values");
            i64 sCount = -1, ict = -1, ibv = -1, vbv = -1, ioff = 0, voff = 0;
            CompSpec ic{};
            if (!si || !sv || !safeInt(sparse->findKey("count"), sCount) ||
                sCount < 0 || sCount > count ||
                !safeInt(si->findKey("componentType"), ict) ||
                (ict != 5121 && ict != 5123 && ict != 5125) || !getCompSpec(ict, ic) ||
                !safeInt(si->findKey("bufferView"), ibv) ||
                !safeInt(sv->findKey("bufferView"), vbv)) {
                err = "Invalid sparse glTF accessor";
                return false;
            }
            if (const FrameValue* o = si->findKey("byteOffset")) { if (!safeInt(o, ioff) || ioff < 0) { err = "Invalid sparse glTF accessor"; return false; } }
            if (const FrameValue* o = sv->findKey("byteOffset")) { if (!safeInt(o, voff) || voff < 0) { err = "Invalid sparse glTF accessor"; return false; } }
            BVSlice iSlice{}, vSlice{};
            if (!getBufferView(ibv, iSlice, err) || !getBufferView(vbv, vSlice, err)) return false;
            if (static_cast<u64>(ioff) > iSlice.data.size() ||
                static_cast<u64>(sCount) > (iSlice.data.size() - static_cast<size_t>(ioff)) / ic.bytes ||
                static_cast<u64>(voff) > vSlice.data.size() ||
                static_cast<u64>(sCount) > (vSlice.data.size() - static_cast<size_t>(voff)) / (size * c.bytes) ||
                static_cast<u64>(sCount) > dst.sparse.max_size() ||
                static_cast<u64>(sCount) > storage.remaining / sizeof(Accessor::Override)) {
                err = "Invalid sparse glTF accessor";
                return false;
            }
            dst.sparse.reserve(static_cast<size_t>(sCount));
            for (size_t i = 0; i < static_cast<size_t>(sCount); ++i) {
                const auto* ip = iSlice.data.data() + static_cast<size_t>(ioff) + i * ic.bytes;
                const u32 index = static_cast<u32>(readCompVal(ip, ic, false));
                if (index >= dst.count || (!dst.sparse.empty() && index <= dst.sparse.back().index)) {
                    err = "Invalid sparse glTF index";
                    return false;
                }
                dst.sparse.push_back({index, vSlice.data.data() + static_cast<size_t>(voff) + i * size * c.bytes});
            }
        }

        if (!allowNonFinite && c.code == 5126) {
            const size_t rows = dst.base ? dst.count : dst.sparse.size();
            for (size_t i = 0; i < rows; ++i) {
                const u8* p = dst.base ? dst.data(i) : dst.sparse[i].data;
                for (u32 k = 0; k < size; ++k) {
                    if (!std::isfinite(readCompVal(p + k * c.bytes, c, dst.normalized))) {
                        err = "Nonfinite glTF accessor";
                        return false;
                    }
                }
            }
        }
        return true;
    };

    // Images
    if (imagesVal && imagesVal->isArray()) {
        out.images.resize(imagesVal->arrayVal.size());
        for (size_t i = 0; i < imagesVal->arrayVal.size(); ++i) {
            const FrameValue& img = imagesVal->arrayVal[i];
            if (!img.isObject()) {
                out.report.skippedImages.push_back("image:" + std::to_string(i));
                continue;
            }
            const FrameValue* uriVal = img.findKey("uri");
            const FrameValue* mimeVal = img.findKey("mimeType");
            const FrameValue* bvVal = img.findKey("bufferView");
            const std::string empty;
            const auto& imgUri = (uriVal && uriVal->isString()) ? uriVal->strVal : empty;
            const auto& mime = (mimeVal && mimeVal->isString()) ? mimeVal->strVal : empty;
            if (!isSupportedImageMime(mime)) {
                out.report.skippedImages.push_back(imgUri.empty() ? mime : imgUri);
                continue;
            }

            std::vector<u8> owned;
            std::span<const u8> rawSpan;
            bool fromInput = true;
            if (uriVal && uriVal->isString()) {
                if (!resolveUri(imgUri, owned, rawSpan)) {
                    out.report.missingImages.push_back(!imgUri.empty() ? imgUri : ("image:" + std::to_string(i)));
                    continue;
                }
            } else if (bvVal) {
                i64 bvIdx = -1;
                BVSlice bv{};
                std::string bvErr;
                if (safeInt(bvVal, bvIdx) && getBufferView(bvIdx, bv, bvErr, &fromInput)) {
                    rawSpan = bv.data;
                } else {
                    out.report.missingImages.push_back("image:" + std::to_string(i));
                    continue;
                }
            } else {
                out.report.skippedImages.push_back("image:" + std::to_string(i));
                continue;
            }

            if (rawSpan.empty() || isUnsupportedImageMagic(rawSpan)) {
                out.report.skippedImages.push_back(!imgUri.empty() ? imgUri : ("image:" + std::to_string(i)));
                continue;
            }

            out.images[i].valid = true;
            if (const FrameValue* nm = img.findKey("name"); nm && nm->isString() && !nm->strVal.empty()) {
                out.images[i].name = nm->strVal;
            } else if (!imgUri.empty() && !imgUri.starts_with("data:")) {
                out.images[i].name = imgUri;
            } else {
                out.images[i].name = "glb_image_" + std::to_string(i);
            }
            if (!owned.empty()) {
                out.images[i].bytes = std::move(owned);
            } else if (fromInput && options.borrowInputImages && !options.externalResource) {
                out.images[i].borrowed = rawSpan;
            } else {
                out.images[i].bytes.assign(rawSpan.begin(), rawSpan.end());
            }
        }
    }

    // Materials
    struct TexRef {
        i32 source = -1;
        i32 texCoord = 0;
        bool hasTransform = false;
        GltfWebTexTransform tx{};
    };

    auto parseTexTransform = [](const FrameValue* t, bool& hasTx, GltfWebTexTransform& outTx) {
        hasTx = false;
        outTx = GltfWebTexTransform{};
        if (!t || !t->isObject()) return;
        f64 pair[2]{};
        if (readFiniteArray(t->findKey("offset"), 2, pair)) {
            outTx.hasOffset = true; outTx.offset[0] = pair[0]; outTx.offset[1] = pair[1]; hasTx = true;
        }
        if (readFiniteArray(t->findKey("scale"), 2, pair)) {
            outTx.hasScale = true; outTx.scale[0] = pair[0]; outTx.scale[1] = pair[1]; hasTx = true;
        }
        f64 rot = 0.0;
        if (finiteNumber(t->findKey("rotation"), rot)) {
            outTx.hasRotation = true; outTx.rotation = rot; hasTx = true;
        }
        i64 tc = -1;
        if (safeInt(t->findKey("texCoord"), tc) && tc >= 0 && tc <= INT32_MAX) {
            outTx.hasTexCoord = true; outTx.texCoord = static_cast<i32>(tc); hasTx = true;
        }
    };

    auto resolveTex = [&](const FrameValue* info) -> TexRef {
        TexRef res{};
        if (!info || !info->isObject() || !texturesVal || !texturesVal->isArray()) return res;
        i64 ti = -1;
        if (!safeInt(info->findKey("index"), ti) || ti < 0 ||
            static_cast<u64>(ti) >= texturesVal->arrayVal.size()) return res;
        const FrameValue& tex = texturesVal->arrayVal[static_cast<size_t>(ti)];
        if (!tex.isObject()) return res;
        i64 src = -1;
        if (safeInt(tex.findKey("source"), src)) {
            // primary source
        } else if (const FrameValue* ex = tex.findKey("extensions")) {
            if (const FrameValue* wp = ex->findKey("EXT_texture_webp")) {
                if (const FrameValue* ws = wp->findKey("source")) safeInt(ws, src);
            }
        }
        if (src < 0 || static_cast<u64>(src) >= out.images.size() || !out.images[static_cast<size_t>(src)].valid) return res;
        res.source = static_cast<i32>(src);
        i64 tc = 0;
        if (safeInt(info->findKey("texCoord"), tc) && tc >= 0 && tc <= INT32_MAX) res.texCoord = static_cast<i32>(tc);
        if (const FrameValue* ex = info->findKey("extensions")) {
            parseTexTransform(ex->findKey("KHR_texture_transform"), res.hasTransform, res.tx);
        }
        return res;
    };

    if (materialsVal && materialsVal->isArray()) {
        out.materials.reserve(materialsVal->arrayVal.size());
        for (size_t i = 0; i < materialsVal->arrayVal.size(); ++i) {
            const FrameValue& m = materialsVal->arrayVal[i];
            GltfWebMaterial gm{};
            const bool isObj = (m.isObject());
            if (isObj && m.findKey("name") && m.findKey("name")->isString() && !m.findKey("name")->strVal.empty()) {
                gm.name = m.findKey("name")->strVal;
            } else {
                gm.name = "Material " + std::to_string(i + 1u);
            }
            const FrameValue* pbr = isObj ? m.findKey("pbrMetallicRoughness") : nullptr;
            const FrameValue* exts = isObj ? m.findKey("extensions") : nullptr;
            const FrameValue* sg = (!pbr && exts) ? exts->findKey("KHR_materials_pbrSpecularGlossiness") : nullptr;

            f64 c[4] = {1.0, 1.0, 1.0, 1.0};
            const FrameValue* rawColor = (pbr && pbr->findKey("baseColorFactor") && pbr->findKey("baseColorFactor")->isArray())
                ? pbr->findKey("baseColorFactor")
                : (sg && sg->findKey("diffuseFactor") && sg->findKey("diffuseFactor")->isArray()
                    ? sg->findKey("diffuseFactor") : nullptr);
            if (rawColor) {
                for (size_t k = 0; k < 4; ++k) {
                    if (k < rawColor->arrayVal.size()) {
                        f64 v = 1.0;
                        if (finiteNumber(&rawColor->arrayVal[k], v)) c[k] = clamp01(v);
                        else c[k] = 0.0;
                    }
                }
            }

            const TexRef baseTex = resolveTex((pbr && pbr->findKey("baseColorTexture")) ? pbr->findKey("baseColorTexture")
                                                                                    : (sg ? sg->findKey("diffuseTexture") : nullptr));
            const TexRef mrTex = resolveTex(pbr ? pbr->findKey("metallicRoughnessTexture") : nullptr);
            const TexRef normTex = resolveTex(isObj ? m.findKey("normalTexture") : nullptr);
            const TexRef aoTex = resolveTex(isObj ? m.findKey("occlusionTexture") : nullptr);
            const TexRef emTex = resolveTex(isObj ? m.findKey("emissiveTexture") : nullptr);

            f64 roughFactor = 1.0;
            if (sg) {
                f64 g = 1.0;
                if (finiteNumber(sg->findKey("glossinessFactor"), g)) g = clamp01(g);
                roughFactor = 1.0 - g;
            } else if (pbr) {
                f64 rf = 1.0;
                if (finiteNumber(pbr->findKey("roughnessFactor"), rf)) roughFactor = clamp01(rf);
            }

            f64 metalFactor = sg ? 0.0 : 1.0;
            if (!sg && pbr) {
                f64 mf = 1.0;
                if (finiteNumber(pbr->findKey("metallicFactor"), mf)) metalFactor = clamp01(mf);
            }

            f64 emStrength = 1.0;
            if (exts) {
                if (const FrameValue* es = exts->findKey("KHR_materials_emissive_strength")) {
                    f64 v = 1.0;
                    if (finiteNumber(es->findKey("emissiveStrength"), v)) emStrength = std::max(0.0, v);
                }
                if (const FrameValue* ir = exts->findKey("KHR_materials_ior")) {
                    f64 v = 1.5;
                    if (finiteNumber(ir->findKey("ior"), v)) gm.ior = std::clamp(v, 1.0, 4.0);
                }
                if (const FrameValue* tr = exts->findKey("KHR_materials_transmission")) {
                    f64 v = 0.0;
                    if (finiteNumber(tr->findKey("transmissionFactor"), v)) gm.transmission = clamp01(v) * 100.0;
                }
            }

            bool hasEmRaw = false;
            f64 emRaw[3] = {0.0, 0.0, 0.0};
            if (isObj) {
                if (const FrameValue* ef = m.findKey("emissiveFactor"); ef && ef->isArray() && ef->arrayVal.size() >= 3) {
                    hasEmRaw = true;
                    for (size_t k = 0; k < 3; ++k) {
                        f64 v = 0.0;
                        finiteNumber(&ef->arrayVal[k], v);
                        emRaw[k] = std::max(0.0, v) * emStrength;
                    }
                    gm.hasEmissionFactor = true;
                    gm.emissionFactor = {std::min(1.0, emRaw[0]), std::min(1.0, emRaw[1]), std::min(1.0, emRaw[2])};
                }
            }

            u8 alphaMode = 1;
            if (isObj && m.findKey("alphaMode") && m.findKey("alphaMode")->isString()) {
                const auto& am = m.findKey("alphaMode")->strVal;
                if (am == "BLEND") alphaMode = 3;
                else if (am == "MASK") alphaMode = 2;
            }
            f64 alphaCutoff = 0.5;
            if (isObj && m.findKey("alphaCutoff")) {
                f64 v = 0.5;
                if (finiteNumber(m.findKey("alphaCutoff"), v)) alphaCutoff = clamp01(v);
            }
            f64 normalScale = 1.0;
            if (isObj && m.findKey("normalTexture") && m.findKey("normalTexture")->findKey("scale")) {
                f64 v = 1.0;
                if (finiteNumber(m.findKey("normalTexture")->findKey("scale"), v)) normalScale = std::abs(v);
            }
            f64 aoStrength = 1.0;
            if (isObj && m.findKey("occlusionTexture") && m.findKey("occlusionTexture")->findKey("strength")) {
                f64 v = 1.0;
                if (finiteNumber(m.findKey("occlusionTexture")->findKey("strength"), v)) aoStrength = clamp01(v);
            }

            const f64 sr = std::pow(std::max(0.0, c[0]), 1.0 / 2.2);
            const f64 sgC = std::pow(std::max(0.0, c[1]), 1.0 / 2.2);
            const f64 sb = std::pow(std::max(0.0, c[2]), 1.0 / 2.2);
            rgbToHslWeb(sr, sgC, sb, gm.h, gm.s, gm.l);

            gm.rough = roughFactor * 100.0;
            gm.metal = metalFactor * 100.0;
            const f64 maxEm = hasEmRaw ? std::max({emRaw[0], emRaw[1], emRaw[2]}) : 0.0;
            gm.emm = (emTex.source >= 0) ? 0.0 : (std::min(1.0, maxEm) * 100.0);
            gm.opac = (alphaMode == 2 || alphaMode == 3) ? (1.0 - c[3]) * 100.0 : 0.0;
            gm.bump = normalScale * 100.0;
            gm.aoStrength = aoStrength * 100.0;
            gm.alphaMode = alphaMode;
            gm.alphaCutoff = alphaCutoff * 100.0;
            gm.normalImage = normTex.source;
            gm.aoImage = aoTex.source;
            gm.image = baseTex.source;
            const bool emPositive = hasEmRaw && (emRaw[0] > 0.0 || emRaw[1] > 0.0 || emRaw[2] > 0.0);
            gm.emissionImage = (emTex.source >= 0 && emPositive) ? emTex.source : -1;
            gm.metalRoughImage = mrTex.source;

            const TexRef* primaryTex = baseTex.source >= 0 ? &baseTex
                                     : normTex.source >= 0 ? &normTex
                                     : mrTex.source >= 0   ? &mrTex
                                     : aoTex.source >= 0   ? &aoTex
                                     : emTex.source >= 0   ? &emTex : nullptr;
            if (primaryTex) {
                gm.hasTransform = primaryTex->hasTransform;
                gm.transform = primaryTex->tx;
                gm.texcoord = (primaryTex->hasTransform && primaryTex->tx.hasTexCoord)
                    ? primaryTex->tx.texCoord : primaryTex->texCoord;
            }
            out.materials.push_back(std::move(gm));
        }
    }

    // Meshes (lazy cached by glTF mesh index -> index in out.meshes, or -1 if null/skipped)
    // Frame exports explicit UV tags before an image is assigned. Other
    // producers may supply unused accessors, which do not create UV tags.
    const auto* generator = asset->findKey("generator");
    const bool frameExport = generator && generator->isString() &&
                             (generator->strVal == "Frame" || generator->strVal == "Frame Native");
    const size_t gltfMeshCount = (meshesVal && meshesVal->isArray()) ? meshesVal->arrayVal.size() : 0u;
    if (gltfMeshCount > INT32_MAX) return fail("glTF mesh index overflow");
    std::vector<i32> builtMesh(gltfMeshCount, -2); // -2 = unbuilt, -1 = skipped/null, >=0 = out.meshes idx

    bool meshOverflow = false;
    auto buildMesh = [&](i64 id) -> i32 {
        if (id < 0 || static_cast<u64>(id) >= gltfMeshCount) return -1;
        if (builtMesh[static_cast<size_t>(id)] != -2) return builtMesh[static_cast<size_t>(id)];
        const FrameValue& def = meshesVal->arrayVal[static_cast<size_t>(id)];
        const FrameValue* prims = (def.isObject()) ? def.findKey("primitives") : nullptr;
        if (!prims || !prims->isArray() || prims->arrayVal.empty()) {
            out.report.skippedMeshes.push_back(static_cast<i32>(id));
            builtMesh[static_cast<size_t>(id)] = -1;
            return -1;
        }

        GltfWebMesh gm{};
        if (const FrameValue* nm = def.findKey("name"); nm && nm->isString()) gm.name = nm->strVal;
        geometry::PositionIndex weld;
        std::vector<f32> uvAccum;
        bool hasUV = false;
        bool hasSkin = false;

        for (size_t pi = 0; pi < prims->arrayVal.size(); ++pi) {
            const FrameValue& prim = prims->arrayVal[pi];
            if (!prim.isObject()) {
                out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), "invalid primitive"});
                continue;
            }
            const FrameValue* attrs = prim.findKey("attributes");
            const FrameValue* posRef = attrs ? attrs->findKey("POSITION") : nullptr;
            i64 posId = -1;
            const bool hasPosId = safeInt(posRef, posId);
            if (const FrameValue* ex = prim.findKey("extensions"); ex && ex->findKey("KHR_draco_mesh_compression")) {
                bool noBv = true;
                if (hasPosId && accessorsVal && posId >= 0 && static_cast<u64>(posId) < accessorsVal->arrayVal.size()) {
                    if (accessorsVal->arrayVal[static_cast<size_t>(posId)].findKey("bufferView")) noBv = false;
                }
                if (noBv) {
                    out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), "draco"});
                    continue;
                }
            }
            i64 mode = 4;
            if (const FrameValue* mv = prim.findKey("mode")) {
                if (!safeInt(mv, mode)) mode = -1;
            }
            if (mode != 4 && mode != 5 && mode != 6) {
                out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), "mode:" + std::to_string(mode)});
                continue;
            }

            Accessor p;
            std::string pErr;
            if (!hasPosId || !readAccessor(posId, "VEC3", true, p, pErr)) {
                out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), pErr.empty() ? "Invalid glTF accessor" : pErr});
                continue;
            }
            const size_t count = p.count;
            if (count == 0u) continue;

            Accessor idxArr;
            if (const FrameValue* idxRef = prim.findKey("indices")) {
                i64 idxId = -1;
                if (!safeInt(idxRef, idxId) || !readAccessor(idxId, "SCALAR", false, idxArr, pErr)) {
                    out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), pErr.empty() ? "Invalid glTF accessor" : pErr});
                    continue;
                }
                const auto ict = idxArr.format.code;
                if (ict != 5120 && ict != 5121 && ict != 5122 && ict != 5123 && ict != 5125) {
                    out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), "Invalid glTF index component type"});
                    continue;
                }
            } else {
                idxArr.count = count;
            }

            i32 matIdx = -1;
            const GltfWebMaterial* material = nullptr;
            if (const FrameValue* mr = prim.findKey("material")) {
                i64 mi = -1;
                if (safeInt(mr, mi) && mi >= 0 && static_cast<u64>(mi) < out.materials.size()) {
                    matIdx = static_cast<i32>(mi);
                    material = &out.materials[static_cast<size_t>(mi)];
                }
            }

            Accessor tex;
            bool hasTex = false;
            const std::string tcKey = "TEXCOORD_" + std::to_string(material ? material->texcoord : 0);
            if (const FrameValue* tr = attrs->findKey(tcKey)) {
                i64 tid = -1;
                std::string tErr;
                if (safeInt(tr, tid) && readAccessor(tid, "VEC2", true, tex, tErr) && tex.count == count) {
                    hasTex = true;
                }
            }

            Accessor jAttr, wAttr;
            bool primSkin = false;
            if (const FrameValue* jr = attrs->findKey("JOINTS_0"); jr && attrs->findKey("WEIGHTS_0")) {
                i64 jid = -1, wid = -1;
                std::string sErr;
                if (safeInt(jr, jid) && safeInt(attrs->findKey("WEIGHTS_0"), wid) &&
                    readAccessor(jid, "VEC4", true, jAttr, sErr) &&
                    readAccessor(wid, "VEC4", true, wAttr, sErr) &&
                    jAttr.count == count && wAttr.count == count) {
                    primSkin = true;
                    if (!hasSkin) {
                        const size_t n = gm.positions.size() / 3u * 4u;
                        gm.skinJoints.resize(n);
                        gm.skinWeights.resize(n);
                        for (size_t k = 0; k < n; k += 4) gm.skinWeights[k] = 1.0f;
                        hasSkin = true;
                    }
                }
            }

            const bool matHasAnyTex = material && (material->image >= 0 || material->emissionImage >= 0 ||
                                                   material->metalRoughImage >= 0 || material->normalImage >= 0 ||
                                                   material->aoImage >= 0);
            if (hasTex && (matHasAnyTex || frameExport)) hasUV = true;

            // A POSITION accessor may intentionally leave its base uninitialized.
            // Keep just the rows referenced by explicit topology. Such vertices
            // can carry different morph deltas or skin weights at the same origin.
            std::vector<u32> logical;
            if (!p.base && p.sparse.empty() && idxArr.base) {
                if (idxArr.count > logical.max_size() || idxArr.count > storage.remaining / sizeof(u32)) {
                    meshOverflow = true;
                    return -1;
                }
                logical.reserve(idxArr.count);
                for (size_t i = 0; i < idxArr.count; ++i) {
                    const double index = idxArr.index(i);
                    if (index >= 0 && index < count && std::trunc(index) == index)
                        logical.push_back(static_cast<u32>(index));
                }
                std::sort(logical.begin(), logical.end());
                logical.erase(std::unique(logical.begin(), logical.end()), logical.end());
                if (logical.size() > (gm.positions.max_size() - gm.positions.size()) / 3 ||
                    logical.size() > UINT32_MAX - gm.positions.size() / 3 ||
                    !storage.take(u64(logical.size()) * 3 * sizeof(f32))) {
                    meshOverflow = true;
                    return -1;
                }
            }
            // Missing rows of a sparse POSITION share the first zero vertex.
            size_t zero = 0;
            while (!p.base && zero < p.sparse.size() && p.sparse[zero].index == zero) ++zero;
            const size_t rows = !logical.empty() ? logical.size() : p.base ? count : p.sparse.size() + (p.sparse.size() < count);
            auto sourceIndex = [&](size_t slot) -> size_t {
                if (!logical.empty()) return logical[slot];
                if (p.base || slot <= zero) return slot;
                return p.sparse[slot - 1].index;
            };
            std::vector<u32> remap;
            if (rows > remap.max_size() || rows > storage.remaining / sizeof(u32)) {
                meshOverflow = true;
                return -1;
            }
            remap.assign(rows, UINT32_MAX);
            auto vertex = [&](size_t index) {
                if (!logical.empty()) return remap[std::lower_bound(logical.begin(), logical.end(), index) - logical.begin()];
                if (p.base || index <= zero) return remap[index];
                const auto i = p.lower(index);
                return remap[i < p.sparse.size() && p.sparse[i].index == index ? i + 1 : zero];
            };
            for (size_t slot = 0; slot < rows; ++slot) {
                const size_t i = sourceIndex(slot);
                f64 xyz[3];
                p.readRow(i, xyz);
                const f32 x = static_cast<f32>(xyz[0] * options.units);
                const f32 y = static_cast<f32>(xyz[1] * options.units);
                const f32 z = static_cast<f32>(xyz[2] * options.units);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
                const size_t oldCount = gm.positions.size() / 3u;
                const u32 row = logical.empty() ? weld.insert({x, y, z}, gm.positions) : static_cast<u32>(oldCount);
                if (!logical.empty()) gm.positions.insert(gm.positions.end(), {x, y, z});
                if (row == kInvalidU32) { meshOverflow = true; return -1; }
                if (row == oldCount) {
                    if (primSkin) {
                        f64 weights[4], joints[4];
                        wAttr.readRow(i, weights);
                        jAttr.readRow(i, joints);
                        f64 sum = 0;
                        for (auto& w : weights) {
                            w = std::isfinite(w) ? std::max(0.0, w) : 0.0;
                            sum += w;
                        }
                        for (u32 k = 0; k < 4; ++k) {
                            const auto joint = std::isfinite(joints[k]) ? std::clamp(joints[k], 0.0, 65535.0) : 0.0;
                            gm.skinJoints.push_back(static_cast<u16>(std::floor(joint + 0.5)));
                            gm.skinWeights.push_back(sum > 1e-12 ? static_cast<f32>(weights[k] / sum) : (k ? 0.f : 1.f));
                        }
                    } else if (hasSkin) {
                        gm.skinJoints.insert(gm.skinJoints.end(), {0u, 0u, 0u, 0u});
                        gm.skinWeights.insert(gm.skinWeights.end(), {1.0f, 0.0f, 0.0f, 0.0f});
                    }
                }
                remap[slot] = row;
            }

            // Optional primitive[0].targets[].POSITION morph targets (shared with desktop MorphTag)
            if (pi == 0) {
                if (const FrameValue* targets = prim.findKey("targets"); targets && targets->isArray()) {
                    for (const auto& tgt : targets->arrayVal) {
                        const FrameValue* tp = (tgt.isObject()) ? tgt.findKey("POSITION") : nullptr;
                        i64 tid = -1;
                        Accessor deltas;
                        std::string dErr;
                        if (safeInt(tp, tid) && readAccessor(tid, "VEC3", false, deltas, dErr) &&
                            deltas.count == count) {
                            GltfWebMorphTarget mt{};
                            std::unordered_set<u32> seenVert;
                            for (size_t slot = 0; slot < rows; ++slot) {
                                const auto i = sourceIndex(slot);
                                const u32 rv = remap[slot];
                                if (rv == 0xFFFFFFFFu || !seenVert.insert(rv).second) continue;
                                f64 delta[3];
                                deltas.readRow(i, delta);
                                const Vec3f d{static_cast<f32>(delta[0] * options.units),
                                              static_cast<f32>(delta[1] * options.units),
                                              static_cast<f32>(delta[2] * options.units)};
                                if (dot(d, d) > 1e-12f) mt.deltas.push_back({rv, d});
                            }
                            gm.morphTargets.push_back(std::move(mt));
                        }
                    }
                }
            }

            const u32 startTri = static_cast<u32>(gm.indices.size() / 3u);
            const bool hasTx = material && material->hasTransform;
            const GltfWebTexTransform tx = hasTx ? material->transform : GltfWebTexTransform{};
            const f64 txCos = hasTx && tx.hasRotation ? std::cos(tx.rotation) : 1.0;
            const f64 txSin = hasTx && tx.hasRotation ? std::sin(tx.rotation) : 0.0;
            const f64 txSx = hasTx && tx.hasScale ? tx.scale[0] : 1.0;
            const f64 txSy = hasTx && tx.hasScale ? tx.scale[1] : 1.0;
            const f64 txOx = hasTx && tx.hasOffset ? tx.offset[0] : 0.0;
            const f64 txOy = hasTx && tx.hasOffset ? tx.offset[1] : 0.0;

            const bool writeUV = hasTex || hasTx || !uvAccum.empty();
            if (writeUV && uvAccum.empty()) uvAccum.resize(gm.indices.size() * 2u);
            auto emitTri = [&](f64 xf, f64 yf, f64 zf) {
                if (!std::isfinite(xf) || !std::isfinite(yf) || !std::isfinite(zf) ||
                    std::trunc(xf) != xf || std::trunc(yf) != yf || std::trunc(zf) != zf) return;
                const i64 x = static_cast<i64>(xf), y = static_cast<i64>(yf), z = static_cast<i64>(zf);
                if (x < 0 || y < 0 || z < 0 ||
                    static_cast<u64>(x) >= count || static_cast<u64>(y) >= count || static_cast<u64>(z) >= count) return;
                const u32 rx = vertex(static_cast<size_t>(x));
                const u32 ry = vertex(static_cast<size_t>(y));
                const u32 rz = vertex(static_cast<size_t>(z));
                if (rx == 0xFFFFFFFFu || ry == 0xFFFFFFFFu || rz == 0xFFFFFFFFu || rx == ry || ry == rz || rz == rx) return;
                const std::pair<size_t, u32> corners[3] = {
                    {static_cast<size_t>(x), rx}, {static_cast<size_t>(y), ry}, {static_cast<size_t>(z), rz}
                };
                if (gm.indices.size() / 3u >= UINT32_MAX) { meshOverflow = true; return; }
                for (const auto& [vi, rvi] : corners) {
                    gm.indices.push_back(rvi);
                    if (!writeUV) continue;
                    f64 uv[2]{};
                    if (hasTex) tex.readRow(vi, uv);
                    f64 u = std::isfinite(uv[0]) ? uv[0] : 0.0;
                    f64 t = std::isfinite(uv[1]) ? uv[1] : 0.0;
                    if (hasTx) {
                        const f64 ux = u * txSx, ty = t * txSy;
                        u = txOx + txCos * ux - txSin * ty;
                        t = txOy + txSin * ux + txCos * ty;
                    }
                    uvAccum.push_back(std::isfinite(u) ? static_cast<f32>(u) : 0.0f);
                    uvAccum.push_back(std::isfinite(t) ? static_cast<f32>(t) : 0.0f);
                }
            };

            auto emitAt = [&](size_t i) {
                if (mode == 6) emitTri(idxArr.index(0), idxArr.index(i - 1u), idxArr.index(i));
                else if (mode == 5 && (i & 1u) != 0u) emitTri(idxArr.index(i - 1u), idxArr.index(i - 2u), idxArr.index(i));
                else emitTri(idxArr.index(i - 2u), idxArr.index(i - 1u), idxArr.index(i));
            };
            // A triangle entirely inside an implicit-zero run is degenerate.
            const auto& elements = idxArr.width ? idxArr : p;
            if (elements.base) {
                const size_t step = mode == 4 ? 3 : 1;
                for (size_t i = 2; i < idxArr.count; i += step) emitAt(i);
            } else {
                u64 next = 2;
                for (const auto& row : elements.sparse) {
                    const u64 k = row.index;
                    const u64 end = mode == 4 ? k - k % 3 + 2 : k + (mode == 5 ? 2 : 1);
                    next = std::max(next, mode == 4 ? end : k);
                    for (; next <= end && next < idxArr.count; ++next) emitAt(static_cast<size_t>(next));
                }
            }
            const u32 endTri = static_cast<u32>(gm.indices.size() / 3u);
            if (endTri > startTri) gm.ranges.push_back({startTri, endTri - startTri, matIdx});
        }

        if (gm.indices.empty()) {
            out.report.skippedMeshes.push_back(static_cast<i32>(id));
            builtMesh[static_cast<size_t>(id)] = -1;
            return -1;
        }
        gm.hasUV = hasUV;
        if (hasUV) gm.uv = std::move(uvAccum);
        gm.hasSkin = hasSkin;
        const i32 meshIdx = static_cast<i32>(out.meshes.size());
        out.meshes.push_back(std::move(gm));
        builtMesh[static_cast<size_t>(id)] = meshIdx;
        return meshIdx;
    };

    // Nodes & Hierarchy
    const size_t nodeCount = (nodesVal && nodesVal->isArray()) ? nodesVal->arrayVal.size() : 0u;
    if (nodeCount > INT32_MAX) return fail("glTF node index overflow");
    const FrameValue* skinsVal = doc.findKey("skins");
    const FrameValue* animsVal = doc.findKey("animations");
    const bool hasSkins = skinsVal && skinsVal->isArray() && !skinsVal->arrayVal.empty();
    const bool hasAnims = animsVal && animsVal->isArray() && !animsVal->arrayVal.empty();
    const auto nodeRef = [&](const FrameValue& v) -> i32 {
        i64 id = -1;
        return safeInt(&v, id) && id >= 0 && static_cast<u64>(id) < nodeCount ? static_cast<i32>(id) : -1;
    };
    std::vector<i32> nodeParents;
    std::vector<u8> state;
    if (!storage.reserve(nodeParents, nodeCount) || !storage.reserve(state, nodeCount))
        return fail("Insufficient storage for glTF hierarchy");
    nodeParents.assign(nodeCount, -1);
    state.assign(nodeCount, 0);
    for (size_t i = 0; i < nodeCount; ++i) {
        const auto& node = nodesVal->arrayVal[i];
        if (!node.isObject()) return fail("Invalid glTF node");
        const auto* list = node.findKey("children");
        if (!list) continue;
        if (!list->isArray()) return fail("Invalid glTF children");
        for (const auto& child : list->arrayVal) {
            const i32 id = nodeRef(child);
            if (id < 0 || nodeParents[id] >= 0) return fail("Invalid glTF child reference");
            nodeParents[id] = static_cast<i32>(i);
        }
    }
    // glTF nodes form a forest. Check all components, including disconnected
    // cycles, using the same parent list needed by the skeleton importer.
    for (i32 i = 0; i < static_cast<i32>(nodeCount); ++i) {
        if (state[i]) continue;
        i32 node = i;
        for (; node >= 0 && !state[node]; node = nodeParents[node]) state[node] = 1;
        if (node >= 0 && state[node] == 1) return fail("Cyclic glTF node hierarchy");
        for (node = i; node >= 0 && state[node] == 1; node = nodeParents[node]) state[node] = 2;
    }
    struct NodeTask { i32 id; i32 parentObjIdx; };
    std::vector<NodeTask> stack;
    auto pushNodes = [&](const FrameValue* list, i32 parent) {
        if (!list) return true;
        if (!list->isArray()) return false;
        for (size_t i = list->arrayVal.size(); i-- > 0;) {
            const i32 id = nodeRef(list->arrayVal[i]);
            if (id < 0) return false;
            stack.push_back({id, parent});
        }
        return true;
    };
    const auto* scenes = doc.findKey("scenes");
    if (scenes && !scenes->arrayVal.empty()) {
        i64 id = 0;
        if ((doc.findKey("scene") && !safeInt(doc.findKey("scene"), id)) ||
            id < 0 || static_cast<u64>(id) >= scenes->arrayVal.size())
            return fail("Invalid glTF scene index");
        const auto& scene = scenes->arrayVal[static_cast<size_t>(id)];
        if (!scene.isObject() || !pushNodes(scene.findKey("nodes"), -1)) return fail("Invalid glTF scene roots");
    } else {
        for (size_t i = nodeCount; i-- > 0;)
            if (nodeParents[i] < 0) stack.push_back({static_cast<i32>(i), -1});
    }
    while (!stack.empty()) {
        const NodeTask task = stack.back();
        stack.pop_back();
        const i32 id = task.id;
        const i32 parentObjIdx = task.parentObjIdx;
        if (!state[id]) continue;
        if (out.objects.size() >= INT32_MAX || !storage.take(sizeof(GltfWebObject)))
            return fail("Insufficient storage for glTF objects");
        state[id] = 0;
        const FrameValue& n = nodesVal->arrayVal[static_cast<size_t>(id)];
        if (n.findKey("skin") && std::find(out.report.ignoredFeatures.begin(), out.report.ignoredFeatures.end(), "skin") == out.report.ignoredFeatures.end()) {
            out.report.ignoredFeatures.push_back("skin");
        }

        std::array<f64, 16> matrix = identityMat16();
        f64 rawM[16]{};
        if (readFiniteArray(n.findKey("matrix"), 16, rawM)) {
            std::copy(rawM, rawM + 16, matrix.begin());
            if (std::abs(matrix[3]) < 1e-4 && std::abs(matrix[7]) < 1e-4 &&
                std::abs(matrix[11]) < 1e-4 && std::abs(matrix[15] - 1.0) < 1e-4) {
                matrix[3] = matrix[7] = matrix[11] = 0.0;
                matrix[15] = 1.0;
            } else {
                matrix = identityMat16();
            }
            matrix[12] *= options.units;
            matrix[13] *= options.units;
            matrix[14] *= options.units;
        } else {
            f64 t[3]{}, r[4]{}, s[3]{};
            const bool ht = readFiniteArray(n.findKey("translation"), 3, t);
            const bool hr = readFiniteArray(n.findKey("rotation"), 4, r);
            const bool hs = readFiniteArray(n.findKey("scale"), 3, s);
            matrix = trsMatrix(ht ? t : nullptr, hr ? r : nullptr, hs ? s : nullptr, options.units);
        }

        const bool singular = !allFinite16(matrix) || std::abs(det3x3(matrix)) < 1e-18;
        i64 meshRef = -1;
        i32 rawMeshIdx = -1;
        if (safeInt(n.findKey("mesh"), meshRef)) rawMeshIdx = buildMesh(meshRef);
        if (meshOverflow) return fail("glTF geometry exceeds available storage");
        if (singular) {
            out.report.skippedNodes.push_back({id, "singular-transform"});
            rawMeshIdx = -1;
            const f64 tx = std::isfinite(matrix[12]) ? matrix[12] : 0.0;
            const f64 ty = std::isfinite(matrix[13]) ? matrix[13] : 0.0;
            const f64 tz = std::isfinite(matrix[14]) ? matrix[14] : 0.0;
            matrix = identityMat16();
            matrix[12] = tx; matrix[13] = ty; matrix[14] = tz;
        }

        std::string objName;
        if (const FrameValue* nm = n.findKey("name"); nm && nm->isString() && !nm->strVal.empty()) {
            objName = nm->strVal;
        } else if (meshRef >= 0 && static_cast<u64>(meshRef) < gltfMeshCount) {
            const FrameValue& mDef = meshesVal->arrayVal[static_cast<size_t>(meshRef)];
            if (const FrameValue* mn = mDef.findKey("name"); mn && mn->isString() && !mn->strVal.empty()) objName = mn->strVal;
        }
        if (objName.empty()) objName = "Object " + std::to_string(id + 1);

        const i32 thisObjIdx = static_cast<i32>(out.objects.size());
        const FrameValue* instAttrs = nullptr;
        if (rawMeshIdx >= 0) {
            if (const FrameValue* ex = n.findKey("extensions")) {
                if (const FrameValue* gi = ex->findKey("EXT_mesh_gpu_instancing")) {
                    instAttrs = gi->findKey("attributes");
                }
            }
        }

        bool emittedInstances = false;
        if (instAttrs && instAttrs->isObject()) {
            Accessor tr, ro, sc;
            std::string iErr;
            bool ok = true;
            if (const FrameValue* v = instAttrs->findKey("TRANSLATION")) {
                i64 aid = -1;
                if (!safeInt(v, aid) || !readAccessor(aid, "VEC3", false, tr, iErr)) ok = false;
            }
            if (ok && instAttrs->findKey("ROTATION")) {
                i64 aid = -1;
                if (!safeInt(instAttrs->findKey("ROTATION"), aid) || !readAccessor(aid, "VEC4", false, ro, iErr)) ok = false;
            }
            if (ok && instAttrs->findKey("SCALE")) {
                i64 aid = -1;
                if (!safeInt(instAttrs->findKey("SCALE"), aid) || !readAccessor(aid, "VEC3", false, sc, iErr)) ok = false;
            }
            const size_t cnt = tr.count ? tr.count : (ro.count ? ro.count : sc.count);
            if (ok && cnt > 0) {
                const u64 perInstance = sizeof(GltfWebObject) + u64(objName.size()) + 12u;
                if (cnt >= INT32_MAX - out.objects.size() || cnt >= out.objects.max_size() - out.objects.size() ||
                    cnt > storage.remaining / perInstance)
                    return fail("Insufficient storage for glTF instances");
                storage.take(cnt * perInstance);
                out.objects.push_back({parentObjIdx, objName, packMat12(matrix), -1, id});
                size_t emitted = 0;
                for (size_t k = 0; k < cnt; ++k) {
                    f64 t[3], r[4], scale[3];
                    const auto im = trsMatrix(tr.readRow(k, t), ro.readRow(k, r), sc.readRow(k, scale), options.units);
                    if (!allFinite16(im) || std::abs(det3x3(im)) < 1e-18) continue;
                    out.objects.push_back({thisObjIdx, objName + " " + std::to_string(k + 1u), packMat12(im), rawMeshIdx, -1});
                    ++emitted;
                }
                if (emitted > 0) emittedInstances = true;
                else out.objects.pop_back();
            }
        }
        if (!emittedInstances) {
            out.objects.push_back({parentObjIdx, objName, packMat12(matrix), rawMeshIdx, id});
        }

        if (!pushNodes(n.findKey("children"), thisObjIdx)) return fail("Invalid glTF children");
    }

    auto anyObjHasMesh = [&]() {
        for (const auto& o : out.objects) if (o.meshIndex >= 0) return true;
        return false;
    };

    if (!anyObjHasMesh() && nodeCount == 0u && gltfMeshCount > 0u) {
        for (size_t i = 0; i < gltfMeshCount; ++i) {
            const i32 mi = buildMesh(static_cast<i64>(i));
            if (meshOverflow) return fail("glTF geometry exceeds available storage");
            if (mi >= 0) {
                std::string nm = out.meshes[static_cast<size_t>(mi)].name;
                if (nm.empty()) nm = "Object " + std::to_string(i + 1u);
                out.objects.push_back({-1, std::move(nm), packMat12(identityMat16()), mi, -1});
            }
        }
    }

    if (!anyObjHasMesh() && !options.allowSkeletonOnly) {
        return fail("glTF contains no supported mesh geometry");
    }

    // Skeleton & Animations data (shared between PWA morph.importSkeleton and desktop Frame.exe!)
    if (hasSkins || hasAnims) {
        out.hasSkeletonData = true;
        out.skeletonData.units = options.units;
        out.skeletonData.nodes.reserve(nodeCount);
        for (size_t i = 0; i < nodeCount; ++i) {
            const FrameValue& n = nodesVal->arrayVal[i];
            GltfSkelNode sn{};
            sn.index = static_cast<i32>(i);
            sn.name = (n.findKey("name") && n.findKey("name")->isString() && !n.findKey("name")->strVal.empty())
                ? n.findKey("name")->strVal : ("Node " + std::to_string(i));
            sn.parent = nodeParents[i];
            if (const FrameValue* ch = n.findKey("children"); ch && ch->isArray()) {
                for (const auto& cv : ch->arrayVal) {
                    if (const i32 id = nodeRef(cv); id >= 0) sn.children.push_back(id);
                }
            }
            f64 rawM[16]{};
            if (readFiniteArray(n.findKey("matrix"), 16, rawM)) {
                sn.hasMatrix = true;
                std::copy(rawM, rawM + 16, sn.matrix.begin());
                sn.matrix[12] *= options.units;
                sn.matrix[13] *= options.units;
                sn.matrix[14] *= options.units;
            }
            f64 t[3]{}, r[4]{}, s[3]{};
            if (readFiniteArray(n.findKey("translation"), 3, t)) {
                sn.t = {t[0] * options.units, t[1] * options.units, t[2] * options.units};
            }
            if (readFiniteArray(n.findKey("rotation"), 4, r)) {
                sn.r = {r[0], r[1], r[2], r[3]};
            }
            if (readFiniteArray(n.findKey("scale"), 3, s)) {
                sn.s = {s[0], s[1], s[2]};
            }
            i64 sk = -1, ms = -1;
            if (safeInt(n.findKey("skin"), sk) && sk >= 0 && sk <= INT32_MAX) sn.skin = static_cast<i32>(sk);
            if (safeInt(n.findKey("mesh"), ms) && ms >= 0 && ms <= INT32_MAX) sn.mesh = static_cast<i32>(ms);
            out.skeletonData.nodes.push_back(std::move(sn));
        }

        if (hasSkins) {
            out.skeletonData.skins.reserve(skinsVal->arrayVal.size());
            for (size_t si = 0; si < skinsVal->arrayVal.size(); ++si) {
                const FrameValue& sk = skinsVal->arrayVal[si];
                GltfSkelSkin gs{};
                gs.index = static_cast<i32>(si);
                gs.name = (sk.findKey("name") && sk.findKey("name")->isString() && !sk.findKey("name")->strVal.empty())
                    ? sk.findKey("name")->strVal : ("Skin " + std::to_string(si));
                if (const auto* sr = sk.findKey("skeleton")) gs.skeleton = nodeRef(*sr);
                if (const FrameValue* jv = sk.findKey("joints"); jv && jv->isArray()) {
                    for (const auto& j : jv->arrayVal) {
                        gs.joints.push_back(nodeRef(j));
                    }
                }
                bool loadedIbms = false;
                if (const FrameValue* iv = sk.findKey("inverseBindMatrices")) {
                    i64 iid = -1;
                    Accessor rawIbm;
                    std::string iErr;
                    if (safeInt(iv, iid) && readAccessor(iid, "MAT4", true, rawIbm, iErr) &&
                        rawIbm.count == gs.joints.size()) {
                        gs.inverseBindMatrices.resize(gs.joints.size());
                        for (size_t j = 0; j < gs.joints.size(); ++j) {
                            auto& m = gs.inverseBindMatrices[j];
                            rawIbm.readRow(j, m.data());
                            m[12] *= options.units;
                            m[13] *= options.units;
                            m[14] *= options.units;
                        }
                        loadedIbms = true;
                    }
                }
                if (!loadedIbms) {
                    gs.inverseBindMatrices.assign(gs.joints.size(), identityMat16());
                }
                out.skeletonData.skins.push_back(std::move(gs));
            }
        }

        if (hasAnims) {
            out.skeletonData.animations.reserve(animsVal->arrayVal.size());
            for (size_t ai = 0; ai < animsVal->arrayVal.size(); ++ai) {
                const FrameValue& anim = animsVal->arrayVal[ai];
                GltfSkelAnimation ga{};
                ga.index = static_cast<i32>(ai);
                ga.name = (anim.findKey("name") && anim.findKey("name")->isString() && !anim.findKey("name")->strVal.empty())
                    ? anim.findKey("name")->strVal : ("Animation " + std::to_string(ai + 1u));
                if (const FrameValue* samps = anim.findKey("samplers"); samps && samps->isArray()) {
                    ga.samplers.resize(samps->arrayVal.size());
                    for (size_t spIdx = 0; spIdx < samps->arrayVal.size(); ++spIdx) {
                        const FrameValue& sp = samps->arrayVal[spIdx];
                        i64 inId = -1, outId = -1;
                        Accessor times, vals;
                        std::string aErr;
                        if (safeInt(sp.findKey("input"), inId) &&
                            safeInt(sp.findKey("output"), outId) &&
                            readAccessor(inId, "SCALAR", false, times, aErr) &&
                            readAccessor(outId, "", true, vals, aErr)) {
                            auto& sampler = ga.samplers[spIdx];
                            if (times.size() > sampler.times.max_size() || vals.size() > sampler.values.max_size() ||
                                !storage.take((u64(times.size()) + vals.size()) * sizeof(f64)))
                                return fail("Insufficient memory for glTF animation");
                            times.copyTo(sampler.times);
                            vals.copyTo(sampler.values);
                            sampler.valid = true;
                            sampler.comps = vals.width;
                            if (const FrameValue* itp = sp.findKey("interpolation"); itp && itp->isString() && !itp->strVal.empty()) {
                                ga.samplers[spIdx].interpolation = itp->strVal;
                            }
                            if (!ga.samplers[spIdx].times.empty()) {
                                ga.duration = std::max(ga.duration, ga.samplers[spIdx].times.back());
                            }
                        }
                    }
                }
                if (const FrameValue* chs = anim.findKey("channels"); chs && chs->isArray()) {
                    for (const auto& ch : chs->arrayVal) {
                        const FrameValue* tgt = ch.findKey("target");
                        i64 nodeId = -1, sampId = -1;
                        if (tgt && safeInt(tgt->findKey("node"), nodeId) && nodeId >= 0 && static_cast<u64>(nodeId) < nodeCount &&
                            safeInt(ch.findKey("sampler"), sampId) &&
                            sampId >= 0 && static_cast<u64>(sampId) < ga.samplers.size() &&
                            ga.samplers[static_cast<size_t>(sampId)].valid) {
                            const auto path = tgt->getString("path");
                            ga.channels.push_back({static_cast<i32>(nodeId), path, static_cast<i32>(sampId)});
                        }
                    }
                }
                out.skeletonData.animations.push_back(std::move(ga));
            }
        }

        for (size_t i = 0; i < nodeCount; ++i) {
            const FrameValue& nd = nodesVal->arrayVal[i];
            i64 sk = -1, gmIdx = -1;
            if (safeInt(nd.findKey("skin"), sk) && sk >= 0 && sk <= INT32_MAX &&
                safeInt(nd.findKey("mesh"), gmIdx)) {
                const i32 mi = buildMesh(gmIdx);
                if (meshOverflow) return fail("glTF geometry exceeds available storage");
                if (mi >= 0) {
                    std::string nm;
                    if (nd.findKey("name") && nd.findKey("name")->isString() && !nd.findKey("name")->strVal.empty()) nm = nd.findKey("name")->strVal;
                    else if (!out.meshes[static_cast<size_t>(mi)].name.empty()) nm = out.meshes[static_cast<size_t>(mi)].name;
                    else nm = "Skinned " + std::to_string(i);
                    out.skeletonData.skinnedMeshes.push_back({static_cast<i32>(i), mi, static_cast<i32>(gmIdx), static_cast<i32>(sk), std::move(nm)});
                }
            }
        }
    }

    return true;
}

} // namespace frame::io
