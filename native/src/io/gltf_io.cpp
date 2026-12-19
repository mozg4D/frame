#include "io/gltf_io.hpp"
#include "io/extra_io.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <new>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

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
    i64 asInt(i64 def = 0) const {
        // JSON indices are integers, not rounded floating point values.  The
        // upper limit is exclusive because INT64_MAX rounds up in Float64.
        return kind == Kind::Number && std::isfinite(nVal) && std::trunc(nVal) == nVal &&
               nVal >= -9223372036854775808.0 && nVal < 9223372036854775808.0
            ? static_cast<i64>(nVal) : def;
    }
    std::string asStr(std::string_view def = "") const { return kind == Kind::String ? sVal : std::string(def); }
    JsonVal* get(std::string_view key) {
        return const_cast<JsonVal*>(std::as_const(*this).get(key));
    }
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
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 6 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') return false;
                        pos_ += 2;
                        u32 low = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = src_[pos_++];
                            low <<= 4;
                            if (h >= '0' && h <= '9') low |= static_cast<u32>(h - '0');
                            else if (h >= 'a' && h <= 'f') low |= static_cast<u32>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') low |= static_cast<u32>(h - 'A' + 10);
                            else return false;
                        }
                        if (low < 0xDC00 || low > 0xDFFF) return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + low - 0xDC00;
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
                    if (cp < 0x80) out.push_back(static_cast<char>(cp));
                    else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 63)));
                    } else if (cp < 0x10000) {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
                        out.push_back(static_cast<char>(0x80 | (cp & 63)));
                    } else {
                        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 63)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 63)));
                        out.push_back(static_cast<char>(0x80 | (cp & 63)));
                    }
                    break;
                }
                default: return false;
                }
            } else {
                if (static_cast<unsigned char>(c) < 0x20) return false;
                out.push_back(c);
                const u8 lead = static_cast<u8>(c);
                if (lead >= 0x80) {
                    const unsigned extra = lead >= 0xC2 && lead <= 0xDF ? 1u :
                                           (lead >= 0xE0 && lead <= 0xEF ? 2u :
                                           (lead >= 0xF0 && lead <= 0xF4 ? 3u : 0u));
                    if (!extra || extra > src_.size() - pos_) return false;
                    u32 cp = lead & (extra == 1 ? 31u : (extra == 2 ? 15u : 7u));
                    for (unsigned j = 0; j < extra; ++j) {
                        const u8 next = static_cast<u8>(src_[pos_++]);
                        if ((next & 0xC0u) != 0x80u) return false;
                        cp = (cp << 6) | (next & 63u);
                        out.push_back(static_cast<char>(next));
                    }
                    if (cp < (extra == 1 ? 0x80u : (extra == 2 ? 0x800u : 0x10000u)) ||
                        cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
                }
            }
        }
        return false;
    }

    bool parseNumber(f64& out) {
        const size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
        if (src_[pos_] == '0') ++pos_;
        else while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            const size_t fraction = pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
            if (fraction == pos_) return false;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            const size_t exponent = pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
            if (exponent == pos_) return false;
        }
        if (pos_ == start) return false;
        const auto result = std::from_chars(src_.data() + start, src_.data() + pos_, out);
        return result.ec == std::errc{} && result.ptr == src_.data() + pos_ && std::isfinite(out);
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
            std::unordered_set<std::string> keys;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
            while (pos_ < src_.size()) {
                skipWs();
                std::string key;
                if (!parseString(key)) return false;
                if (!keys.insert(key).second) return false;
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
    const f64 len = std::hypot(std::hypot(qx, qy), std::hypot(qz, qw));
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
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(c); }
        else if (c < 32) {
            out += "\\u00";
            out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]);
        } else out.push_back(static_cast<char>(c));
    }
    return out;
}

// Metadata has a separate, bounded budget from the binary geometry payload.
constexpr size_t kMaxGltfJsonBytes = 64u * 1024u * 1024u;
constexpr size_t kMaxImplicitAccessorBytes = 64u * 1024u * 1024u;

bool gltfError(std::string* error, std::string message) {
    if (error) *error = std::move(message);
    return false;
}

bool uintField(const JsonVal* value, size_t& out, size_t fallback = 0, bool required = true) {
    if (!value) { out = fallback; return !required; }
    const i64 n = value->asInt(-1);
    if (n < 0 || static_cast<u64>(n) > std::numeric_limits<u32>::max()) return false;
    out = static_cast<size_t>(n);
    return true;
}

bool finiteFloat(f64 value) {
    return std::isfinite(value) && std::abs(value) <= std::numeric_limits<f32>::max();
}

bool numericArray(const JsonVal* value, size_t count) {
    if (!value || value->kind != JsonVal::Kind::Array || value->arr.size() != count) return false;
    return std::all_of(value->arr.begin(), value->arr.end(), [](const JsonVal& x) {
        return x.kind == JsonVal::Kind::Number && std::isfinite(x.nVal);
    });
}

size_t componentSize(i64 type) {
    switch (type) {
    case 5120: case 5121: return 1;
    case 5122: case 5123: return 2;
    case 5125: case 5126: return 4;
    default: return 0;
    }
}

size_t typeComponents(std::string_view type) {
    if (type == "SCALAR") return 1;
    if (type == "VEC2") return 2;
    if (type == "VEC3") return 3;
    if (type == "VEC4" || type == "MAT2") return 4;
    if (type == "MAT3") return 9;
    if (type == "MAT4") return 16;
    return 0;
}

u32 unsignedComponent(const u8* p, size_t bytes) {
    u32 value = 0;
    std::memcpy(&value, p, bytes);
    return value;
}

struct AccessorLayout {
    std::span<const u8> data;
    size_t count = 0, offset = 0, stride = 0, elementBytes = 0, componentBytes = 0;
    i64 componentType = 0;
    std::string type;
    bool normalized = false;
    std::span<const u8> sparseIndices, sparseValues;
    size_t sparseCount = 0, sparseIndexBytes = 0;
};

template<class Fn>
bool eachAccessorElement(const AccessorLayout& a, Fn fn) {
    std::array<u8, 64> zero{};
    size_t sparse = 0;
    for (size_t i = 0; i < a.count; ++i) {
        const u8* value = a.data.empty() ? zero.data() : a.data.data() + a.offset + i * a.stride;
        if (sparse < a.sparseCount && unsignedComponent(a.sparseIndices.data() + sparse * a.sparseIndexBytes, a.sparseIndexBytes) == i) {
            value = a.sparseValues.data() + sparse * a.elementBytes;
            ++sparse;
        }
        if (!fn(i, value)) return false;
    }
    return true;
}

f32 floatComponent(const u8* p, const AccessorLayout& a) {
    if (a.componentType == 5126) { f32 f; std::memcpy(&f, p, 4); return f; }
    const u32 n = unsignedComponent(p, a.componentBytes);
    return a.normalized ? static_cast<f32>(n) / (a.componentBytes == 1 ? 255.0f : 65535.0f) : static_cast<f32>(n);
}

bool readGltfUri(std::string_view uri, const std::filesystem::path& base, std::vector<u8>& out, std::string* error);
std::string imageMime(std::span<const u8> data);

} // namespace

// =============================================================================
// GLB Importer
// =============================================================================

static bool importGlbBytesImpl(std::span<const u8> bytes,
                    const std::string& fallbackName,
                    SceneStore& scene,
                    std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs,
                    MeshImportResult& outResult,
                    bool merge,
                    std::string* outError, size_t meshBase) {
    outResult = MeshImportResult{};
    if (bytes.size() < 20) {
        if (outError) *outError = "GLB buffer too small";
        return false;
    }

    u32 magic = 0, version = 0, totalLen = 0;
    std::memcpy(&magic,    bytes.data() + 0, 4);
    std::memcpy(&version,  bytes.data() + 4, 4);
    std::memcpy(&totalLen, bytes.data() + 8, 4);
    if (magic != 0x46546C67u || version != 2u || totalLen != bytes.size() || totalLen < 20u) {
        if (outError) *outError = "Invalid GLB header (expected glTF 2.0)";
        return false;
    }

    std::string_view jsonText;
    std::span<const u8> binChunk;
    size_t offset = 12;
    bool sawBin = false;
    while (offset + 8 <= totalLen) {
        u32 chunkLen = 0, chunkType = 0;
        std::memcpy(&chunkLen,  bytes.data() + offset + 0, 4);
        std::memcpy(&chunkType, bytes.data() + offset + 4, 4);
        offset += 8;
        if (chunkLen > totalLen - offset || (chunkLen & 3u)) {
            if (outError) *outError = "Truncated GLB chunk";
            return false;
        }
        if (chunkType == 0x4E4F534Au) { // JSON
            if (!jsonText.empty() || offset != 20 || chunkLen > kMaxGltfJsonBytes) return gltfError(outError, "Invalid or oversized GLB JSON chunk");
            jsonText = std::string_view(reinterpret_cast<const char*>(bytes.data() + offset), chunkLen);
        } else if (chunkType == 0x004E4942u) { // BIN
            if (sawBin || jsonText.empty()) return gltfError(outError, "Invalid GLB BIN chunk order");
            sawBin = true;
            binChunk = bytes.subspan(offset, chunkLen);
        }
        offset += chunkLen;
    }

    if (offset != totalLen) return gltfError(outError, "Truncated GLB chunk header");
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

    const JsonVal* asset = root.get("asset");
    if (!asset || !asset->get("version") || asset->get("version")->asStr() != "2.0")
        return gltfError(outError, "glTF asset.version must be 2.0");
    for (const char* key : {"buffers", "bufferViews", "accessors", "nodes", "meshes", "materials", "textures", "images", "skins", "animations", "scenes", "extensionsRequired"}) {
        if (const JsonVal* value = root.get(key); value && value->kind != JsonVal::Kind::Array)
            return gltfError(outError, std::string("glTF ") + key + " must be an array");
    }
    const JsonVal* buffers = root.get("buffers");
    const JsonVal* bufferViews = root.get("bufferViews");
    const JsonVal* accessors = root.get("accessors");
    size_t bufferLength = 0;
    if (buffers && !buffers->arr.empty()) {
        if (buffers->arr.size() != 1 || !uintField(buffers->arr[0].get("byteLength"), bufferLength) ||
            bufferLength > binChunk.size() || binChunk.size() - bufferLength > 3)
            return gltfError(outError, "Invalid or missing GLB buffer data");
        if (buffers->arr[0].get("uri")) return gltfError(outError, "External GLB buffers require the glTF file importer");
    } else if (!binChunk.empty()) return gltfError(outError, "GLB BIN chunk has no buffer declaration");

    struct BufferViewLayout { std::span<const u8> data; size_t stride = 0, offset = 0; };
    std::vector<BufferViewLayout> views;
    if (bufferViews) {
        views.reserve(bufferViews->arr.size());
        for (const JsonVal& bv : bufferViews->arr) {
            size_t index = 0, off = 0, len = 0, stride = 0;
            if (!buffers || buffers->arr.empty() || !uintField(bv.get("buffer"), index) || index != 0 ||
                !uintField(bv.get("byteOffset"), off, 0, false) || !uintField(bv.get("byteLength"), len) ||
                len == 0 || off > bufferLength || len > bufferLength - off ||
                !uintField(bv.get("byteStride"), stride, 0, false) ||
                (bv.get("byteStride") && (stride < 4 || stride > 252 || stride % 4)))
                return gltfError(outError, "Invalid glTF bufferView range or stride");
            views.push_back({binChunk.subspan(off, len), stride, off});
        }
    }
    auto getBufferViewSlice = [&](i64 bvIdx, u32& outStride) -> std::span<const u8> {
        outStride = 0;
        if (bvIdx < 0 || static_cast<size_t>(bvIdx) >= views.size()) return {};
        outStride = static_cast<u32>(views[static_cast<size_t>(bvIdx)].stride);
        return views[static_cast<size_t>(bvIdx)].data;
    };

    std::vector<AccessorLayout> layouts;
    if (accessors) {
        layouts.reserve(accessors->arr.size());
        for (const JsonVal& acc : accessors->arr) {
            AccessorLayout a;
            size_t ct = 0;
            if (!uintField(acc.get("componentType"), ct) || !uintField(acc.get("count"), a.count) ||
                a.count == 0 || !uintField(acc.get("byteOffset"), a.offset, 0, false) || !acc.get("type"))
                return gltfError(outError, "glTF accessor is missing a required field or has an invalid count");
            a.componentType = static_cast<i64>(ct);
            a.componentBytes = componentSize(a.componentType);
            a.type = acc.get("type")->asStr();
            const size_t components = typeComponents(a.type);
            if (!components || !a.componentBytes || a.offset % a.componentBytes)
                return gltfError(outError, "Invalid glTF accessor component/type/alignment");
            a.elementBytes = a.componentBytes * components;
            if (a.type == "MAT2" || a.type == "MAT3") {
                const size_t columns = a.type == "MAT2" ? 2 : 3;
                a.elementBytes = columns * ((columns * a.componentBytes + 3) & ~size_t(3));
            }
            a.stride = a.elementBytes;
            if (const JsonVal* norm = acc.get("normalized")) {
                if (norm->kind != JsonVal::Kind::Bool || (norm->bVal && (ct == 5126 || ct == 5125)))
                    return gltfError(outError, "Invalid normalized glTF accessor");
                a.normalized = norm->bVal;
            }
            if (const JsonVal* bvi = acc.get("bufferView")) {
                size_t index = 0;
                if (!uintField(bvi, index) || index >= views.size()) return gltfError(outError, "Invalid glTF accessor bufferView");
                const auto& view = views[index];
                a.data = view.data;
                if (view.stride) a.stride = view.stride;
                if (a.stride < a.elementBytes || a.stride % a.componentBytes ||
                    (view.offset + a.offset) % a.componentBytes || a.offset > a.data.size() ||
                    a.elementBytes > a.data.size() - a.offset ||
                    a.count - 1 > (a.data.size() - a.offset - a.elementBytes) / a.stride)
                    return gltfError(outError, "glTF accessor exceeds its bufferView");
            } else if (a.offset != 0 || a.count > kMaxImplicitAccessorBytes / a.elementBytes) {
                // An absent bufferView means zero data, but cannot justify an
                // unbounded allocation from a tiny metadata-only document.
                return gltfError(outError, "Oversized or offset zero-initialized glTF accessor");
            }
            if (const JsonVal* sparse = acc.get("sparse")) {
                const JsonVal* si = sparse->get("indices");
                const JsonVal* sv = sparse->get("values");
                size_t ibv = 0, vbv = 0, ioff = 0, voff = 0, ict = 0;
                if (!si || !sv || !uintField(sparse->get("count"), a.sparseCount) || !a.sparseCount || a.sparseCount > a.count ||
                    !uintField(si->get("componentType"), ict) || (ict != 5121 && ict != 5123 && ict != 5125) ||
                    !uintField(si->get("bufferView"), ibv) || ibv >= views.size() ||
                    !uintField(sv->get("bufferView"), vbv) || vbv >= views.size() ||
                    !uintField(si->get("byteOffset"), ioff, 0, false) || !uintField(sv->get("byteOffset"), voff, 0, false))
                    return gltfError(outError, "Invalid sparse glTF accessor");
                a.sparseIndexBytes = componentSize(static_cast<i64>(ict));
                const auto& iv = views[ibv]; const auto& vv = views[vbv];
                if (iv.stride || vv.stride || ioff > iv.data.size() || voff > vv.data.size() ||
                    (iv.offset + ioff) % a.sparseIndexBytes || (vv.offset + voff) % a.componentBytes ||
                    a.sparseCount > (iv.data.size() - ioff) / a.sparseIndexBytes ||
                    a.sparseCount > (vv.data.size() - voff) / a.elementBytes)
                    return gltfError(outError, "Sparse glTF accessor exceeds its bufferViews");
                a.sparseIndices = iv.data.subspan(ioff, a.sparseCount * a.sparseIndexBytes);
                a.sparseValues = vv.data.subspan(voff, a.sparseCount * a.elementBytes);
                u32 previous = 0;
                for (size_t j = 0; j < a.sparseCount; ++j) {
                    const u32 index = unsignedComponent(a.sparseIndices.data() + j * a.sparseIndexBytes, a.sparseIndexBytes);
                    if (index >= a.count || (j && index <= previous)) return gltfError(outError, "Invalid sparse glTF index order/range");
                    previous = index;
                }
            }
            for (const char* key : {"min", "max"}) if (const JsonVal* values = acc.get(key); values && !numericArray(values, components))
                return gltfError(outError, "Invalid glTF accessor bounds");
            if (a.componentType == 5126 && !eachAccessorElement(a, [&](size_t, const u8* values) {
                for (size_t c = 0; c < a.elementBytes; c += 4) { f32 f; std::memcpy(&f, values + c, 4); if (!std::isfinite(f)) return false; }
                return true;
            })) return gltfError(outError, "Non-finite glTF accessor data");
            layouts.push_back(a);
        }
    }

    const JsonVal* nodes = root.get("nodes");
    if (!nodes || nodes->arr.empty() || nodes->arr.size() > kInvalidU32 - scene.count())
        return gltfError(outError, "GLB has no scene nodes or too many nodes");
    std::vector<i64> parentNodeIdx(nodes->arr.size(), -1);
    for (size_t i = 0; i < nodes->arr.size(); ++i) {
        const JsonVal& nd = nodes->arr[i];
        if (nd.kind != JsonVal::Kind::Object) return gltfError(outError, "Invalid glTF node");
        if (const JsonVal* kids = nd.get("children")) {
            if (kids->kind != JsonVal::Kind::Array) return gltfError(outError, "Invalid glTF children array");
            for (const auto& child : kids->arr) {
                size_t ci = 0;
                if (!uintField(&child, ci) || ci >= nodes->arr.size() || parentNodeIdx[ci] != -1)
                    return gltfError(outError, "Invalid or multiply parented glTF child");
                parentNodeIdx[ci] = static_cast<i64>(i);
            }
        }
        if (const JsonVal* matrix = nd.get("matrix")) {
            if (!numericArray(matrix, 16) || nd.get("translation") || nd.get("rotation") || nd.get("scale") ||
                matrix->arr[3].nVal != 0 || matrix->arr[7].nVal != 0 || matrix->arr[11].nVal != 0 || matrix->arr[15].nVal != 1)
                return gltfError(outError, "Invalid glTF affine node matrix");
        }
        for (const char* key : {"translation", "rotation", "scale"})
            if (const JsonVal* value = nd.get(key); value && !numericArray(value, std::string_view(key) == "rotation" ? 4 : 3))
                return gltfError(outError, "Invalid glTF node TRS");
        if (const JsonVal* q = nd.get("rotation")) {
            const f64 norm = std::hypot(std::hypot(q->arr[0].nVal, q->arr[1].nVal), std::hypot(q->arr[2].nVal, q->arr[3].nVal));
            if (!std::isfinite(norm) || norm <= 1e-12) return gltfError(outError, "Invalid glTF node quaternion");
        }
        for (const char* key : {"mesh", "skin", "camera"}) {
            if (const JsonVal* ref = nd.get(key)) {
                const char* arrayKey = std::string_view(key) == "mesh" ? "meshes" : (std::string_view(key) == "skin" ? "skins" : "cameras");
                const JsonVal* array = root.get(arrayKey); size_t index = 0;
                if (!uintField(ref, index) || !array || array->kind != JsonVal::Kind::Array || index >= array->arr.size())
                    return gltfError(outError, std::string("Invalid glTF node ") + key + " reference");
            }
        }
    }
    std::vector<size_t> nodeOrder;
    std::vector<u32> nodeDepth(nodes->arr.size(), 0);
    nodeOrder.reserve(nodes->arr.size());
    for (size_t i = 0; i < parentNodeIdx.size(); ++i) if (parentNodeIdx[i] < 0) nodeOrder.push_back(i);
    for (size_t q = 0; q < nodeOrder.size(); ++q) {
        const size_t ni = nodeOrder[q];
        if (const JsonVal* kids = nodes->arr[ni].get("children")) for (const auto& child : kids->arr) {
            const size_t ci = static_cast<size_t>(child.asInt());
            nodeDepth[ci] = nodeDepth[ni] + 1;
            if (nodeDepth[ci] > std::numeric_limits<u16>::max()) return gltfError(outError, "glTF hierarchy exceeds native depth range");
            nodeOrder.push_back(ci);
        }
    }
    if (nodeOrder.size() != nodes->arr.size()) return gltfError(outError, "Cyclic glTF node hierarchy");
    if (const JsonVal* scenes = root.get("scenes")) {
        for (const JsonVal& s : scenes->arr) {
            if (s.kind != JsonVal::Kind::Object) return gltfError(outError, "Invalid glTF scene");
            if (const JsonVal* roots = s.get("nodes")) {
                if (roots->kind != JsonVal::Kind::Array) return gltfError(outError, "Invalid glTF scene roots");
                for (const JsonVal& ref : roots->arr) {
                    size_t ri = 0;
                    if (!uintField(&ref, ri) || ri >= nodes->arr.size() || parentNodeIdx[ri] >= 0)
                        return gltfError(outError, "Invalid glTF scene root reference");
                }
            }
        }
        if (const JsonVal* selected = root.get("scene")) {
            size_t si = 0;
            if (!uintField(selected, si) || si >= scenes->arr.size()) return gltfError(outError, "Invalid glTF default scene");
        }
    } else if (root.get("scene")) return gltfError(outError, "glTF default scene has no scenes array");

    // 1. Embedded images are retained byte-for-byte; absent optional external
    // images produce a diagnostic rather than a fabricated texture.
    std::vector<u32> imageToAssetIdx;
    if (const JsonVal* images = root.get("images")) {
        imageToAssetIdx.assign(images->arr.size(), kInvalidU32);
        for (size_t i = 0; i < images->arr.size(); ++i) {
            const JsonVal& img = images->arr[i];
            if (img.kind != JsonVal::Kind::Object) return gltfError(outError, "Invalid glTF image");
            std::span<const u8> slice;
            std::vector<u8> inlineBytes;
            if (const JsonVal* bvi = img.get("bufferView")) {
                if (img.get("uri")) return gltfError(outError, "glTF image has both URI and bufferView");
                u32 unusedStride = 0;
                slice = getBufferViewSlice(bvi->asInt(-1), unusedStride);
                if (slice.empty()) return gltfError(outError, "Invalid glTF image bufferView");
            } else {
                const JsonVal* uri = img.get("uri");
                if (!uri || uri->kind != JsonVal::Kind::String || uri->sVal.empty()) return gltfError(outError, "glTF image has no valid resource");
                if (!uri->sVal.starts_with("data:")) {
                    if (outError) { if (!outError->empty()) *outError += "; "; *outError += "Unresolved optional image: " + uri->sVal; }
                    continue;
                }
                if (!readGltfUri(uri->sVal, {}, inlineBytes, outError) || inlineBytes.empty()) return gltfError(outError, "Invalid glTF inline image");
                slice = inlineBytes;
            }
            TextureAssetRecord rec{};
            rec.uid = nextImportGuid();
            rec.path = img.get("name") ? img.get("name")->asStr() : ("glb_image_" + std::to_string(i));
            rec.encodedBytes.assign(slice.begin(), slice.end());
            imageToAssetIdx[i] = scene.addTextureAsset(std::move(rec));
            ++outResult.importedAssets;
        }
    }

    bool invalidTextureReference = false;
    if (const JsonVal* textures = root.get("textures")) {
        const JsonVal* images = root.get("images");
        for (const JsonVal& texture : textures->arr) {
            size_t source = 0;
            if (texture.kind != JsonVal::Kind::Object ||
                (texture.get("source") && (!uintField(texture.get("source"), source) || !images || source >= images->arr.size())))
                return gltfError(outError, "Invalid glTF texture image reference");
        }
    }
    auto resolveTextureAsset = [&](const JsonVal* texInfo) -> u32 {
        if (!texInfo) return kInvalidU32;
        if (texInfo->kind != JsonVal::Kind::Object) { invalidTextureReference = true; return kInvalidU32; }
        const JsonVal* idxVal = texInfo->get("index");
        const JsonVal* textures = root.get("textures");
        if (!idxVal || !textures || textures->kind != JsonVal::Kind::Array) { invalidTextureReference = true; return kInvalidU32; }
        const i64 ti = idxVal->asInt(-1);
        if (ti < 0 || static_cast<size_t>(ti) >= textures->arr.size()) { invalidTextureReference = true; return kInvalidU32; }
        const JsonVal* src = textures->arr[static_cast<size_t>(ti)].get("source");
        if (!src) return kInvalidU32;
        const i64 si = src->asInt(-1);
        if (si < 0 || static_cast<size_t>(si) >= imageToAssetIdx.size()) { invalidTextureReference = true; return kInvalidU32; }
        return imageToAssetIdx[static_cast<size_t>(si)];
    };

    // 2. Materials -> SceneStore::materials()
    std::vector<u32> gltfMatToSceneMat;
    if (const JsonVal* mats = root.get("materials"); mats && mats->kind == JsonVal::Kind::Array) {
        gltfMatToSceneMat.assign(mats->arr.size(), kInvalidU32);
        for (size_t i = 0; i < mats->arr.size(); ++i) {
            const JsonVal& gm = mats->arr[i];
            MaterialRecord mr{};
            mr.uid = nextImportGuid();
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

            if (invalidTextureReference) return gltfError(outError, "Invalid glTF material texture reference");
            gltfMatToSceneMat[i] = scene.addMaterial(std::move(mr));
            ++outResult.importedMaterials;
        }
    }

    // All accessor families share the same validated ranges (including sparse
    // overrides and the legal implicit-zero case).
    auto getAccessor = [&](i64 index, std::string_view type) -> const AccessorLayout* {
        if (index < 0 || static_cast<size_t>(index) >= layouts.size()) return nullptr;
        const auto& a = layouts[static_cast<size_t>(index)];
        return a.type == type ? &a : nullptr;
    };
    auto readFloatValues = [&](i64 index, std::string_view type, auto& out, bool normalizedIntegers = false) -> bool {
        const AccessorLayout* a = getAccessor(index, type);
        if (!a || (a->componentType != 5126 && !(normalizedIntegers && a->normalized && (a->componentType == 5121 || a->componentType == 5123)))) return false;
        using Value = typename std::decay_t<decltype(out)>::value_type;
        const size_t components = typeComponents(type);
        if (sizeof(Value) != components * sizeof(f32) || a->count > out.max_size()) return false;
        out.resize(a->count);
        return eachAccessorElement(*a, [&](size_t i, const u8* p) {
            std::array<f32, 16> values{};
            for (size_t c = 0; c < components; ++c) {
                values[c] = floatComponent(p + c * a->componentBytes, *a);
                if (!std::isfinite(values[c])) return false;
            }
            if constexpr (std::is_same_v<Value, Vec2f>) out[i] = {values[0], values[1]};
            else if constexpr (std::is_same_v<Value, Vec3f>) out[i] = {values[0], values[1], values[2]};
            else if constexpr (std::is_same_v<Value, Vec4f>) out[i] = {values[0], values[1], values[2], values[3]};
            else if constexpr (std::is_same_v<Value, f32>) out[i] = values[0];
            else for (size_t c = 0; c < components; ++c) out[i][c] = values[c];
            return true;
        });
    };
    auto readVec3Accessor = [&](i64 index, std::vector<Vec3f>& out) { return readFloatValues(index, "VEC3", out); };
    auto readVec2Accessor = [&](i64 index, std::vector<Vec2f>& out) { return readFloatValues(index, "VEC2", out, true); };
    auto readIndexAccessor = [&](i64 index, std::vector<u32>& out) -> bool {
        const AccessorLayout* a = getAccessor(index, "SCALAR");
        if (!a || a->normalized || (a->componentType != 5121 && a->componentType != 5123 && a->componentType != 5125) || a->count > out.max_size()) return false;
        out.resize(a->count);
        return eachAccessorElement(*a, [&](size_t i, const u8* p) { out[i] = unsignedComponent(p, a->componentBytes); return true; });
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
    auto readJointsAccessor = [&](i64 index, std::vector<std::array<u16, 4>>& out) -> bool {
        const AccessorLayout* a = getAccessor(index, "VEC4");
        if (!a || a->normalized || (a->componentType != 5121 && a->componentType != 5123) || a->count > out.max_size()) return false;
        out.resize(a->count);
        return eachAccessorElement(*a, [&](size_t i, const u8* p) {
            for (size_t c = 0; c < 4; ++c) out[i][c] = static_cast<u16>(unsignedComponent(p + c * a->componentBytes, a->componentBytes));
            return true;
        });
    };
    auto readWeightsAccessor = [&](i64 index, std::vector<std::array<f32, 4>>& out) { return readFloatValues(index, "VEC4", out, true); };

    std::vector<ImportedMeshInfo> gltfMeshInfos;
    if (const JsonVal* gMeshes = root.get("meshes"); gMeshes && gMeshes->kind == JsonVal::Kind::Array) {
        gltfMeshInfos.resize(gMeshes->arr.size());
        for (size_t mi = 0; mi < gMeshes->arr.size(); ++mi) {
            const JsonVal& gm = gMeshes->arr[mi];
            const JsonVal* prims = gm.get("primitives");
            if (!prims || prims->kind != JsonVal::Kind::Array || prims->arr.empty()) return gltfError(outError, "glTF mesh has no primitives");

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
                const i64 mode = prim.get("mode") ? prim.get("mode")->asInt(-1) : 4;
                if (mode != 4 && mode != 5 && mode != 6) return gltfError(outError, "Unsupported glTF primitive mode (expected triangles, strip or fan)");
                const JsonVal* attrs = prim.get("attributes");
                if (!attrs || attrs->kind != JsonVal::Kind::Object || !attrs->get("POSITION")) return gltfError(outError, "glTF primitive lacks POSITION");
                for (const auto& [semantic, ref] : attrs->obj) {
                    const i64 ai = ref.asInt(-1);
                    if (ai < 0 || static_cast<size_t>(ai) >= layouts.size()) return gltfError(outError, "Invalid glTF attribute accessor reference");

                }

                std::vector<Vec3f> pPos;
                if (!readVec3Accessor(attrs->get("POSITION")->asInt(-1), pPos) || pPos.empty()) return gltfError(outError, "Invalid glTF POSITION accessor");
                for (const auto& [semantic, ref] : attrs->obj) if (layouts[static_cast<size_t>(ref.asInt(-1))].count != pPos.size())
                    return gltfError(outError, "glTF attribute counts disagree");

                std::vector<Vec2f> pUv;
                const bool primHasUv = attrs->get("TEXCOORD_0") && readVec2Accessor(attrs->get("TEXCOORD_0")->asInt(-1), pUv) && pUv.size() == pPos.size();
                if (attrs->get("TEXCOORD_0") && !primHasUv) return gltfError(outError, "Invalid glTF TEXCOORD_0 accessor");
                if (primHasUv) anyUv = true;

                std::vector<std::array<u16, 4>> pJoints;
                std::vector<std::array<f32, 4>> pWeights;
                const bool primHasSkin = attrs->get("JOINTS_0") && attrs->get("WEIGHTS_0") &&
                                         readJointsAccessor(attrs->get("JOINTS_0")->asInt(-1), pJoints) &&
                                         readWeightsAccessor(attrs->get("WEIGHTS_0")->asInt(-1), pWeights) &&
                                         pJoints.size() == pPos.size() && pWeights.size() == pPos.size();
                if ((attrs->get("JOINTS_0") || attrs->get("WEIGHTS_0")) && !primHasSkin) return gltfError(outError, "Invalid glTF skin vertex attributes");
                if (primHasSkin) anySkin = true;

                std::vector<u32> pIdx;
                if (const JsonVal* idxAcc = prim.get("indices")) {
                    if (!readIndexAccessor(idxAcc->asInt(-1), pIdx)) return gltfError(outError, "Invalid glTF index accessor");
                } else {
                    pIdx.resize(pPos.size());
                    for (size_t k = 0; k < pPos.size(); ++k) pIdx[k] = static_cast<u32>(k);
                }

                if (pIdx.size() < 3 || (mode == 4 && pIdx.size() % 3)) return gltfError(outError, "Invalid glTF triangle index count");
                for (u32 index : pIdx) if (index >= pPos.size()) return gltfError(outError, "glTF index exceeds POSITION count");
                if (mode != 4) {
                    std::vector<u32> triangles;
                    if (pIdx.size() - 2 > triangles.max_size() / 3) return gltfError(outError, "glTF triangle count overflow");
                    triangles.reserve((pIdx.size() - 2) * 3);
                    for (size_t k = 2; k < pIdx.size(); ++k) {
                        const u32 a = mode == 6 ? pIdx[0] : pIdx[k - ((k & 1) ? 1 : 2)];
                        const u32 b = mode == 6 ? pIdx[k - 1] : pIdx[k - ((k & 1) ? 2 : 1)];
                        triangles.insert(triangles.end(), {a, b, pIdx[k]});
                    }
                    pIdx = std::move(triangles);
                }
                if (pPos.size() > kInvalidU32 - cm.positions.size() || pIdx.size() > kInvalidU32 - cm.indices.size())
                    return gltfError(outError, "glTF mesh exceeds native index range");

                u32 primMat = kInvalidU32;
                if (const JsonVal* mIdx = prim.get("material")) {
                    const i64 gmIdx = mIdx->asInt(-1);
                    if (gmIdx < 0 || static_cast<size_t>(gmIdx) >= gltfMatToSceneMat.size()) return gltfError(outError, "Invalid glTF primitive material");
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
                    if (i0 >= pPos.size() || i1 >= pPos.size() || i2 >= pPos.size()) return gltfError(outError, "Invalid glTF triangle index");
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
                if (!std::isfinite(cm.sphere.x) || !std::isfinite(cm.sphere.y) || !std::isfinite(cm.sphere.z) || !std::isfinite(cm.sphere.r))
                    return gltfError(outError, "glTF mesh bounds exceed finite geometry range");
                if (anySkin && !primSkins.empty()) {
                    // Remap each post-split vertex alias to nearest original vertex skin weight (exact position match)
                    auto& outSk = gltfMeshInfos[mi].skinVerts;
                    outSk.resize(cm.positions.size());
                    struct PositionHash {
                        size_t operator()(const std::array<u32, 3>& p) const {
                            return (static_cast<size_t>(p[0]) * 73856093u) ^ (static_cast<size_t>(p[1]) * 19349663u) ^ (static_cast<size_t>(p[2]) * 83492791u);
                        }
                    };
                    std::unordered_map<std::array<u32, 3>, u32, PositionHash> posHash;
                    posHash.reserve(preSplitPos.size());
                    auto qKey = [](Vec3f p) {
                        return std::array<u32, 3>{std::bit_cast<u32>(p.x == 0 ? 0.0f : p.x), std::bit_cast<u32>(p.y == 0 ? 0.0f : p.y), std::bit_cast<u32>(p.z == 0 ? 0.0f : p.z)};
                    };
                    for (u32 k = 0; k < preSplitPos.size(); ++k) posHash.try_emplace(qKey(preSplitPos[k]), k);
                    for (size_t k = 0; k < cm.positions.size(); ++k) {
                        if (auto it = posHash.find(qKey(cm.positions[k])); it != posHash.end()) {
                            outSk[k] = primSkins[it->second];
                        }
                    }
                }
                if (meshBase + meshes.size() >= kInvalidU32) return gltfError(outError, "Too many glTF meshes");
                gltfMeshInfos[mi].meshIndex = static_cast<u32>(meshBase + meshes.size());
                gltfMeshInfos[mi].baseMatId = baseMat;
                gltfMeshInfos[mi].sphere    = cm.sphere;
                meshes.push_back(std::move(cm));
                ++outResult.importedMeshes;
            }
        }
    }

    // 4. Nodes -> SceneStore Hierarchy (exact Float64 TRS / Matrix)
    HistoryEntry mergeHist{};
    mergeHist.label = "Import GLB";
    std::vector<EntityId> nodeEntity(nodes->arr.size(), EntityId::invalid());

    auto createNode = [&](size_t ni) -> EntityId {
        if (nodeEntity[ni].isValid()) return nodeEntity[ni];
        EntityId parentEid = EntityId::invalid();
        if (parentNodeIdx[ni] >= 0) parentEid = nodeEntity[static_cast<size_t>(parentNodeIdx[ni])];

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

        for (f64 value : local.m) if (!std::isfinite(value)) return EntityId::invalid();
        EntityCreateDesc desc{};
        desc.guid = nextImportGuid();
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

    for (size_t i : nodeOrder) if (!createNode(i).isValid()) return gltfError(outError, "Non-finite glTF node transform");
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
            const size_t sceneMeshIdx = scene.meshIndices()[slot] - meshBase;
            if (sceneMeshIdx >= meshes.size()) continue;
            auto& mt = scene.ensureMorphTag(nodeEntity[ni]);
            mt.capturePolygonRest(meshes[sceneMeshIdx]);
            for (size_t ti = 0; ti < targets->arr.size(); ++ti) {
                const JsonVal* posAcc = targets->arr[ti].get("POSITION");
                if (!posAcc) continue;
                std::vector<Vec3f> deltas;
                if (!readVec3Accessor(posAcc->asInt(-1), deltas)) return gltfError(outError, "Invalid glTF morph target accessor");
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
    auto readScalarFloatAccessor = [&](i64 index, std::vector<f32>& out) { return readFloatValues(index, "SCALAR", out); };
    auto readVec4Accessor = [&](i64 index, std::vector<Vec4f>& out) { return readFloatValues(index, "VEC4", out); };
    auto readMat4Accessor = [&](i64 index, std::vector<Mat4d>& out) -> bool {
        const AccessorLayout* a = getAccessor(index, "MAT4");
        if (!a || a->componentType != 5126 || a->count > out.max_size()) return false;
        out.resize(a->count);
        return eachAccessorElement(*a, [&](size_t i, const u8* p) {
            for (size_t c = 0; c < 16; ++c) {
                f32 value; std::memcpy(&value, p + 4 * c, 4);
                if (!std::isfinite(value)) return false;
                out[i].m[c] = value;
            }
            return true;
        });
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
                if (!target || sampIdx < 0 || static_cast<size_t>(sampIdx) >= samplers->arr.size()) return gltfError(outError, "Invalid glTF animation sampler");
                const i64 targetNode = target->get("node") ? target->get("node")->asInt(-1) : -1;
                const std::string pathStr = target->get("path") ? target->get("path")->asStr() : std::string{};
                if (targetNode < 0 || static_cast<size_t>(targetNode) >= nodeEntity.size() || !nodeEntity[static_cast<size_t>(targetNode)].isValid()) return gltfError(outError, "Invalid glTF animation target");
                const auto& samp = samplers->arr[static_cast<size_t>(sampIdx)];
                const i64 inAcc = samp.get("input") ? samp.get("input")->asInt(-1) : -1;
                const i64 outAcc = samp.get("output") ? samp.get("output")->asInt(-1) : -1;
                if (inAcc < 0 || outAcc < 0 || static_cast<size_t>(outAcc) >= layouts.size()) return gltfError(outError, "Invalid glTF animation accessor reference");

                std::vector<f32> times;
                if (!readScalarFloatAccessor(inAcc, times)) return gltfError(outError, "Invalid glTF animation times");
                for (size_t k = 0; k < times.size(); ++k) if (times[k] < 0 || (k && times[k] <= times[k - 1])) return gltfError(outError, "glTF animation times are not strictly increasing");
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
            if (si < 0 || static_cast<size_t>(si) >= skinsVal->arr.size()) return gltfError(outError, "Invalid glTF skin reference");
            if (mi < 0 || static_cast<size_t>(mi) >= gltfMeshInfos.size()) return gltfError(outError, "Invalid skinned glTF mesh reference");
            const auto& info = gltfMeshInfos[static_cast<size_t>(mi)];
            if (info.meshIndex < meshBase || info.meshIndex - meshBase >= meshes.size() || info.skinVerts.size() != meshes[info.meshIndex - meshBase].positions.size()) return gltfError(outError, "glTF skin lacks valid vertex weights");

            const auto& skJson = skinsVal->arr[static_cast<size_t>(si)];
            const JsonVal* jointsJson = skJson.get("joints");
            if (!jointsJson || jointsJson->kind != JsonVal::Kind::Array || jointsJson->arr.empty()) return gltfError(outError, "Invalid glTF skin joints");

            std::vector<EntityId> jointEntities;
            jointEntities.reserve(jointsJson->arr.size());
            for (const auto& jv : jointsJson->arr) {
                const i64 jni = jv.asInt(-1);
                if (jni < 0 || static_cast<size_t>(jni) >= nodeEntity.size()) return gltfError(outError, "Invalid glTF joint node reference");
                jointEntities.push_back(nodeEntity[static_cast<size_t>(jni)]);
            }
            std::vector<Mat4d> invBinds;
            if (const JsonVal* ibmAcc = skJson.get("inverseBindMatrices")) {
                if (!readMat4Accessor(ibmAcc->asInt(-1), invBinds) || invBinds.size() != jointEntities.size()) return gltfError(outError, "Invalid glTF inverse bind matrix accessor");
            }
            while (invBinds.size() < jointEntities.size()) invBinds.push_back(Mat4d::identity());
            for (const auto& weight : info.skinVerts) for (size_t c = 0; c < 4; ++c)
                if (weight.weights[c] < 0 || weight.weights[c] > 1 || (weight.weights[c] > 0 && weight.joints[c] >= jointEntities.size()))
                    return gltfError(outError, "Invalid glTF skin weight/joint index");

            const EntityId skinnedEid = nodeEntity[ni];
            const Guid128 skinnedGuid = scene.guids()[scene.toDense(skinnedEid)];
            const CanonicalMesh& restMesh = meshes[info.meshIndex - meshBase];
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
                    if (!finiteFloat(acc.x) || !finiteFloat(acc.y) || !finiteFloat(acc.z)) return gltfError(outError, "Non-finite skinned glTF position");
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
    for (EntityId eid : nodeEntity) {
        const u32 i = scene.toDense(eid);
        const Mat4d& world = scene.worldTransforms()[i];
        for (f64 value : world.m) if (!std::isfinite(value)) return gltfError(outError, "Non-finite glTF world transform");
        const u32 meshIndex = scene.meshIndices()[i];
        if (meshIndex == kInvalidU32) continue;
        if (meshIndex < meshBase || meshIndex - meshBase >= meshes.size()) return gltfError(outError, "Invalid imported mesh index");
        for (const Vec3f p : meshes[meshIndex - meshBase].positions) {
            const Vec3d wp = world.transformPoint({p.x, p.y, p.z});
            if (!finiteFloat(wp.x) || !finiteFloat(wp.y) || !finiteFloat(wp.z)) return gltfError(outError, "glTF world coordinates exceed finite Float32 geometry range");
            outResult.worldBounds.expand(wp.toFloat());
        }
    }
    return outResult.importedEntities > 0;
}

bool importGlbBytes(std::span<const u8> bytes, const std::string& fallbackName,
                    SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                    JobSystem& jobs, MeshImportResult& outResult, bool merge, std::string* outError) {
    outResult = {};
    if (outError) outError->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        // Stage authoring only; existing polygon buffers are never duplicated.
        // Failed validation/allocation leaves the destination and history intact.
        SceneStore staged = scene;
        if (!merge) staged.clear();
        staged.setCanonicalMeshesRef(nullptr);
        staged.setSurfaceClonerMeshes({});
        std::vector<CanonicalMesh> importedMeshes;
        MeshImportResult importedResult;
        const size_t meshBase = merge ? meshes.size() : 0;
        if (!importGlbBytesImpl(bytes, fallbackName, staged, importedMeshes, jobs, importedResult, merge, outError, meshBase)) return false;
        for (const auto& mesh : importedMeshes) if (!finiteImportMeshMetrics(mesh))
            return gltfError(outError, "glTF mesh normals or bounds exceed finite geometry range");
        if (merge) {
            if (importedMeshes.size() > meshes.max_size() - meshes.size()) return gltfError(outError, "glTF mesh array overflow");
            meshes.reserve(meshes.size() + importedMeshes.size());
            for (auto& mesh : importedMeshes) meshes.push_back(std::move(mesh));
        } else meshes = std::move(importedMeshes);
        scene = std::move(staged);
        scene.setCanonicalMeshesRef(&meshes);
        scene.setSurfaceClonerMeshes(meshes);
        outResult = std::move(importedResult);
        return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) {
        return gltfError(outError, "Insufficient memory for glTF import");
    } catch (const std::length_error&) {
        return gltfError(outError, "glTF allocation exceeds the supported container size");
    }
#endif
}

namespace {

bool readGltfFileBytes(const std::filesystem::path& path, std::vector<u8>& bytes,
                       size_t limit, std::string* error) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return gltfError(error, "Failed to open glTF resource: " + pathToUtf8(path));
    const auto size = file.tellg();
    if (size < 0 || static_cast<u64>(size) > limit || static_cast<u64>(size) > bytes.max_size())
        return gltfError(error, "glTF resource size is invalid or exceeds its format limit");
    bytes.resize(static_cast<size_t>(size));
    file.seekg(0, std::ios::beg);
    if (!bytes.empty() && !file.read(reinterpret_cast<char*>(bytes.data()), size))
        return gltfError(error, "Truncated glTF resource: " + pathToUtf8(path));
    return true;
}

int base64Digit(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

bool decodeGltfBase64(std::string_view input, std::vector<u8>& out) {
    out.clear();
    if (input.size() % 4) return false;
    if (input.size() / 4 > out.max_size() / 3) return false;
    out.reserve(input.size() / 4 * 3);
    for (size_t i = 0; i < input.size(); i += 4) {
        const int a = base64Digit(input[i]), b = base64Digit(input[i + 1]);
        const int c = input[i + 2] == '=' ? 0 : base64Digit(input[i + 2]);
        const int d = input[i + 3] == '=' ? 0 : base64Digit(input[i + 3]);
        const bool pad2 = input[i + 2] == '=', pad1 = input[i + 3] == '=';
        if (a < 0 || b < 0 || c < 0 || d < 0 || (pad2 && !pad1) ||
            ((pad1 || pad2) && i + 4 != input.size()) || (pad2 && (b & 15)) || (pad1 && !pad2 && (c & 3))) return false;
        out.push_back(static_cast<u8>((a << 2) | (b >> 4)));
        if (!pad2) out.push_back(static_cast<u8>((b << 4) | (c >> 2)));
        if (!pad1) out.push_back(static_cast<u8>((c << 6) | d));
    }
    return true;
}

bool readGltfUri(std::string_view uri, const std::filesystem::path& base, std::vector<u8>& out, std::string* error) {
    if (uri.starts_with("data:")) {
        const size_t comma = uri.find(',');
        if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64") ||
            !decodeGltfBase64(uri.substr(comma + 1), out)) return gltfError(error, "Invalid glTF base64 data URI");
        return true;
    }
    if (uri.empty() || uri.find("://") != std::string_view::npos) return gltfError(error, "Unsupported glTF resource URI");
    std::string decoded;
    decoded.reserve(uri.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < uri.size(); ++i) {
        char c = uri[i];
        if (c == '%') {
            if (i + 2 >= uri.size() || hex(uri[i + 1]) < 0 || hex(uri[i + 2]) < 0) return gltfError(error, "Malformed escaped glTF URI");
            c = static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2])); i += 2;
        }
        if (!c) return gltfError(error, "NUL in glTF resource URI");
        decoded.push_back(c);
    }
    return readGltfFileBytes(base / pathFromUtf8(decoded), out, std::numeric_limits<u32>::max(), error);
}

JsonVal jsonNumber(size_t n) { JsonVal v; v.kind = JsonVal::Kind::Number; v.nVal = static_cast<f64>(n); return v; }
JsonVal jsonString(std::string s) { JsonVal v; v.kind = JsonVal::Kind::String; v.sVal = std::move(s); return v; }
void setJson(JsonVal& value, std::string key, JsonVal item) {
    if (JsonVal* found = value.get(key)) *found = std::move(item);
    else value.obj.emplace_back(std::move(key), std::move(item));
}
void eraseJson(JsonVal& value, std::string_view key) {
    std::erase_if(value.obj, [&](const auto& member) { return member.first == key; });
}
void writeJson(std::ostream& out, const JsonVal& value) {
    switch (value.kind) {
    case JsonVal::Kind::Null: out << "null"; break;
    case JsonVal::Kind::Bool: out << (value.bVal ? "true" : "false"); break;
    case JsonVal::Kind::Number: out << value.nVal; break;
    case JsonVal::Kind::String: out << '"' << jsonEscape(value.sVal) << '"'; break;
    case JsonVal::Kind::Array:
        out << '[';
        for (size_t i = 0; i < value.arr.size(); ++i) { if (i) out << ','; writeJson(out, value.arr[i]); }
        out << ']'; break;
    case JsonVal::Kind::Object:
        out << '{';
        for (size_t i = 0; i < value.obj.size(); ++i) {
            if (i) out << ',';
            out << '"' << jsonEscape(value.obj[i].first) << "\":";
            writeJson(out, value.obj[i].second);
        }
        out << '}'; break;
    }
}

std::string imageMime(std::span<const u8> data) {
    if (data.size() >= 8 && data[0] == 137 && std::memcmp(data.data() + 1, "PNG\r\n\x1a\n", 7) == 0) return "image/png";
    if (data.size() >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff) return "image/jpeg";
    if (data.size() >= 12 && std::memcmp(data.data(), "RIFF", 4) == 0 && std::memcmp(data.data() + 8, "WEBP", 4) == 0) return "image/webp";
    if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M') return "image/bmp";
    return {};
}

} // namespace

bool importGltfJsonFile(const std::filesystem::path& path, SceneStore& scene,
                        std::vector<CanonicalMesh>& meshes, JobSystem& jobs, MeshImportResult& outResult,
                        bool merge, std::string* outError) {
    outResult = {};
    if (outError) outError->clear();
#if defined(__cpp_exceptions)
    try {
#endif
        std::vector<u8> jsonBytes;
        if (!readGltfFileBytes(path, jsonBytes, kMaxGltfJsonBytes, outError)) return false;
        JsonVal root;
        if (!JsonParser(std::string_view(reinterpret_cast<const char*>(jsonBytes.data()), jsonBytes.size())).parse(root) || root.kind != JsonVal::Kind::Object)
            return gltfError(outError, "Failed to parse glTF JSON");
        std::vector<u8> bin;
        std::vector<size_t> bufferOffsets, bufferLengths;
        if (JsonVal* buffers = root.get("buffers")) {
            if (buffers->kind != JsonVal::Kind::Array) return gltfError(outError, "glTF buffers must be an array");
            for (const JsonVal& buffer : buffers->arr) {
                size_t length = 0;
                const JsonVal* uri = buffer.get("uri");
                if (!uintField(buffer.get("byteLength"), length) || !uri || uri->kind != JsonVal::Kind::String)
                    return gltfError(outError, "glTF buffer lacks byteLength or URI");
                std::vector<u8> bytes;
                if (!readGltfUri(uri->sVal, path.parent_path(), bytes, outError)) return false;
                if (bytes.size() < length) return gltfError(outError, "glTF buffer is shorter than its byteLength");
                while (bin.size() % 4) bin.push_back(0);
                if (length > std::numeric_limits<u32>::max() - bin.size()) return gltfError(outError, "glTF buffers exceed GLB address range");
                bufferOffsets.push_back(bin.size()); bufferLengths.push_back(length);
                bin.insert(bin.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(length));
            }
        }
        if (JsonVal* views = root.get("bufferViews")) {
            if (views->kind != JsonVal::Kind::Array) return gltfError(outError, "glTF bufferViews must be an array");
            for (JsonVal& view : views->arr) {
                size_t index = 0, offset = 0, length = 0;
                if (!uintField(view.get("buffer"), index) || index >= bufferOffsets.size() ||
                    !uintField(view.get("byteOffset"), offset, 0, false) || !uintField(view.get("byteLength"), length) ||
                    offset > bufferLengths[index] || length > bufferLengths[index] - offset)
                    return gltfError(outError, "glTF bufferView exceeds its declared buffer");
                setJson(view, "byteOffset", jsonNumber(bufferOffsets[index] + offset));
                setJson(view, "buffer", jsonNumber(0));
            }
        }
        std::string warnings;
        if (JsonVal* images = root.get("images")) {
            if (images->kind != JsonVal::Kind::Array) return gltfError(outError, "glTF images must be an array");
            // root.obj may reallocate when adding bufferViews, so resolve images again.
            if (!root.get("bufferViews")) { JsonVal views; views.kind = JsonVal::Kind::Array; setJson(root, "bufferViews", std::move(views)); }
            images = root.get("images");
            JsonVal* views = root.get("bufferViews");
            for (JsonVal& image : images->arr) {
                if (image.kind != JsonVal::Kind::Object) return gltfError(outError, "Invalid glTF image");
                const JsonVal* uri = image.get("uri");
                if (!uri) continue;
                if (uri->kind != JsonVal::Kind::String || image.get("bufferView")) return gltfError(outError, "Invalid glTF image resource");
                const std::string imageUri = uri->sVal;
                std::vector<u8> bytes;
                std::string error;
                if (!readGltfUri(imageUri, path.parent_path(), bytes, &error)) {
                    if (imageUri.starts_with("data:") || !error.starts_with("Failed to open")) return gltfError(outError, error);
                    if (!warnings.empty()) warnings += "; ";
                    warnings += "Missing optional image: " + imageUri;
                    continue;
                }
                if (bytes.empty()) return gltfError(outError, "Empty glTF image resource");
                while (bin.size() % 4) bin.push_back(0);
                if (bytes.size() > std::numeric_limits<u32>::max() - bin.size()) return gltfError(outError, "glTF images exceed GLB address range");
                JsonVal view; view.kind = JsonVal::Kind::Object;
                setJson(view, "buffer", jsonNumber(0)); setJson(view, "byteOffset", jsonNumber(bin.size())); setJson(view, "byteLength", jsonNumber(bytes.size()));
                setJson(image, "bufferView", jsonNumber(views->arr.size()));
                if (!image.get("name")) setJson(image, "name", jsonString(imageUri));
                if (!image.get("mimeType")) setJson(image, "mimeType", jsonString(imageMime(bytes)));
                eraseJson(image, "uri");
                views->arr.push_back(std::move(view));
                bin.insert(bin.end(), bytes.begin(), bytes.end());
            }
        }
        if (!bin.empty() || !bufferOffsets.empty()) {
            JsonVal buffer; buffer.kind = JsonVal::Kind::Object;
            setJson(buffer, "byteLength", jsonNumber(bin.size()));
            JsonVal buffers; buffers.kind = JsonVal::Kind::Array; buffers.arr.push_back(std::move(buffer));
            setJson(root, "buffers", std::move(buffers));
        }
        std::ostringstream json;
        json.imbue(std::locale::classic()); json << std::setprecision(std::numeric_limits<f64>::max_digits10);
        writeJson(json, root);
        std::string content = json.str();
        while (content.size() % 4) content.push_back(' ');
        while (bin.size() % 4) bin.push_back(0);
        const size_t overhead = bin.empty() ? 20 : 28;
        if (content.size() > kMaxGltfJsonBytes || bin.size() > std::numeric_limits<u32>::max() - overhead ||
            content.size() > std::numeric_limits<u32>::max() - overhead - bin.size())
            return gltfError(outError, "glTF package exceeds the GLB format size range");
        std::vector<u8> glb(overhead + content.size() + bin.size());
        auto put = [&](size_t offset, u32 value) { std::memcpy(glb.data() + offset, &value, 4); };
        put(0, 0x46546c67u); put(4, 2); put(8, static_cast<u32>(glb.size()));
        put(12, static_cast<u32>(content.size())); put(16, 0x4e4f534au);
        std::memcpy(glb.data() + 20, content.data(), content.size());
        if (!bin.empty()) {
            const size_t offset = 20 + content.size();
            put(offset, static_cast<u32>(bin.size())); put(offset + 4, 0x004e4942u);
            std::memcpy(glb.data() + offset + 8, bin.data(), bin.size());
        }
        if (!importGlbBytes(glb, pathToUtf8(path.stem()), scene, meshes, jobs, outResult, merge, outError)) return false;
        if (outError && !warnings.empty()) *outError = std::move(warnings);
        return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return gltfError(outError, "Insufficient memory for glTF resources"); }
      catch (const std::length_error&) { return gltfError(outError, "Oversized glTF resource allocation"); }
      catch (const std::filesystem::filesystem_error& e) { return gltfError(outError, e.what()); }
#endif
}

bool loadGlbFile(const std::filesystem::path& path,
                 SceneStore& scene,
                 std::vector<CanonicalMesh>& meshes,
                 JobSystem& jobs,
                 MeshImportResult& outResult,
                 bool merge,
                 std::string* outError) {
    outResult = {};
#if defined(__cpp_exceptions)
    try {
#endif
        std::vector<u8> bytes;
        if (!readGltfFileBytes(path, bytes, std::numeric_limits<u32>::max(), outError)) return false;
        return importGlbBytes(bytes, pathToUtf8(path.stem()), scene, meshes, jobs, outResult, merge, outError);
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return gltfError(outError, "Insufficient memory for GLB file"); }
      catch (const std::length_error&) { return gltfError(outError, "Oversized GLB file allocation"); }
#endif
}

// =============================================================================
// GLB Exporter (Spec-compliant binary glTF 2.0 with PBR materials & UVs)
// =============================================================================

static bool exportSceneToGlbBytesImpl(const SceneStore& scene,
                           std::span<const CanonicalMesh> meshes,
                           std::vector<u8>& outBytes) {
    std::vector<EvaluatedOccurrence> occs;
    if (!scene.collectEvaluatedOccurrences(occs, false)) return false;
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

    bool formatOverflow = false;
    auto appendBin = [&](const void* data, size_t len, u32 target) -> u32 {
        if (bin.size() > std::numeric_limits<u32>::max() - 3u || len > std::numeric_limits<u32>::max() - ((bin.size() + 3u) & ~size_t(3))) {
            formatOverflow = true; return kInvalidU32;
        }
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
        if (vc >= kInvalidU32 || m.indices.size() >= kInvalidU32 || m.indices.size() % 3) return false;
        for (u32 index : m.indices) if (index >= vc) return false;

        const bool flipWinding = (occ.world.determinant3x3() < 0.0);
        const Mat4d invT = Mat4d::inverseAffine(occ.world);

        std::vector<Vec3f> wPos(vc);
        std::vector<Vec3f> wNorm(vc);
        Aabb3f box{};
        for (size_t v = 0; v < vc; ++v) {
            wPos[v] = occ.world.transformPoint({m.positions[v].x, m.positions[v].y, m.positions[v].z}).toFloat();
            if (!std::isfinite(wPos[v].x) || !std::isfinite(wPos[v].y) || !std::isfinite(wPos[v].z)) return false;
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

        const i32 baseMatIdx = (occ.materialId != kInvalidU32 && occ.materialId < scene.materials().size())
                                   ? static_cast<i32>(occ.materialId)
                                   : -1;
        auto matHasTextures = [&](i32 mid) -> bool {
            if (mid < 0 || static_cast<size_t>(mid) >= scene.materials().size()) return false;
            const auto& mat = scene.materials()[static_cast<size_t>(mid)];
            for (u32 s = 0; s < kMapSlotCount; ++s) {
                if (mat.mapAssets[s] != kInvalidU32 || mat.mapGuids[s].isValid()) return true;
            }
            return false;
        };
        bool needsCubicUv = (!m.hasAuthoredUv || m.uvs.size() != vc) &&
                            (m.hasCustomUvProjection || matHasTextures(baseMatIdx));
        if (!needsCubicUv && (!m.hasAuthoredUv || m.uvs.size() != vc)) {
            for (u32 gMid : m.materialPalette) {
                if (matHasTextures(static_cast<i32>(gMid))) { needsCubicUv = true; break; }
            }
        }

        u32 posAcc = 0, nrmAcc = 0, uvAcc = 0;
        bool hasUv = (m.hasAuthoredUv && m.uvs.size() == vc);
        bool flatCorners = false;
        if (needsCubicUv && tc * 3 < kInvalidU32) {
            // Bake exact GPU cubic projection UVs into split corners so box seams stay crisp!
            const Mat4d proj = m.hasCustomUvProjection
                                   ? m.uvProjectionMatrix
                                   : SceneStore::initialCubicProjectionForWorld(occ.world);
            const Mat4d invProj = Mat4d::inverseAffine(proj);
            const Vec3d colLen = proj.columnLengths();
            const f64 maxCol = std::max({colLen.x, colLen.y, colLen.z, 1e-12});
            const f64 invMaxCol = 1.0 / maxCol;
            auto xformProjNorm = [&](Vec3d n) -> Vec3d {
                return {
                    (proj.m[0] * n.x + proj.m[1] * n.y + proj.m[2]  * n.z) * invMaxCol,
                    (proj.m[4] * n.x + proj.m[5] * n.y + proj.m[6]  * n.z) * invMaxCol,
                    (proj.m[8] * n.x + proj.m[9] * n.y + proj.m[10] * n.z) * invMaxCol
                };
            };
            const size_t cc = tc * 3;
            std::vector<Vec3f> cPos(cc);
            std::vector<Vec3f> cNorm(cc);
            std::vector<Vec2f> cUv(cc);
            for (size_t t = 0; t < tc; ++t) {
                const u32 i0 = m.indices[t * 3 + 0];
                const u32 i1 = m.indices[t * 3 + (flipWinding ? 2 : 1)];
                const u32 i2 = m.indices[t * 3 + (flipWinding ? 1 : 2)];
                const Vec3d lp0{m.positions[i0].x, m.positions[i0].y, m.positions[i0].z};
                const Vec3d lp1{m.positions[i1].x, m.positions[i1].y, m.positions[i1].z};
                const Vec3d lp2{m.positions[i2].x, m.positions[i2].y, m.positions[i2].z};
                Vec3d fn = cross(lp1 - lp0, lp2 - lp0);
                if (flipWinding) fn = -fn;
                const Vec3d pn = xformProjNorm(fn);
                const f64 ax = std::abs(pn.x), ay = std::abs(pn.y), az = std::abs(pn.z);
                const u32 axis = (ax >= ay && ax >= az) ? 0u : ((ay >= ax && ay >= az) ? 1u : 2u);
                const u32 idx3[3] = {i0, i1, i2};
                const Vec3d lp3[3] = {lp0, lp1, lp2};
                for (int c = 0; c < 3; ++c) {
                    const size_t outV = t * 3 + static_cast<size_t>(c);
                    cPos[outV]  = wPos[idx3[c]];
                    cNorm[outV] = wNorm[idx3[c]];
                    const Vec3d pp = invProj.transformPoint(lp3[c]);
                    if (axis == 0u)      cUv[outV] = {static_cast<f32>((pn.x < 0.0 ? pp.z : -pp.z) + 0.5), static_cast<f32>(-pp.y + 0.5)};
                    else if (axis == 1u) cUv[outV] = {static_cast<f32>(pp.x + 0.5), static_cast<f32>((pn.y < 0.0 ? -pp.z : pp.z) + 0.5)};
                    else                 cUv[outV] = {static_cast<f32>((pn.z < 0.0 ? -pp.x : pp.x) + 0.5), static_cast<f32>(-pp.y + 0.5)};
                }
            }
            const u32 posBv = appendBin(cPos.data(),  cPos.size() * 12, 34962u);
            const u32 nrmBv = appendBin(cNorm.data(), cNorm.size() * 12, 34962u);
            const u32 uvBv  = appendBin(cUv.data(),   cUv.size() * 8, 34962u);
            posAcc = static_cast<u32>(accs.size());
            accs.push_back({posBv, static_cast<u32>(cc), 5126u, "VEC3", true, box.min, box.max});
            nrmAcc = static_cast<u32>(accs.size());
            accs.push_back({nrmBv, static_cast<u32>(cc), 5126u, "VEC3", false, {}, {}});
            uvAcc  = static_cast<u32>(accs.size());
            accs.push_back({uvBv,  static_cast<u32>(cc), 5126u, "VEC2", false, {}, {}});
            hasUv = true;
            flatCorners = true;
        } else {
            const u32 posBv = appendBin(wPos.data(),  wPos.size() * 12, 34962u);
            const u32 nrmBv = appendBin(wNorm.data(), wNorm.size() * 12, 34962u);
            posAcc = static_cast<u32>(accs.size());
            accs.push_back({posBv, static_cast<u32>(vc), 5126u, "VEC3", true, box.min, box.max});
            nrmAcc = static_cast<u32>(accs.size());
            accs.push_back({nrmBv, static_cast<u32>(vc), 5126u, "VEC3", false, {}, {}});
            if (hasUv) {
                const u32 uvBv = appendBin(m.uvs.data(), m.uvs.size() * 8, 34962u);
                uvAcc = static_cast<u32>(accs.size());
                accs.push_back({uvBv, static_cast<u32>(vc), 5126u, "VEC2", false, {}, {}});
            }
        }

        MeshOutDesc meshOut{};
        const bool hasFaceMasks = (m.triMaterialIds.size() == tc && !m.materialPalette.empty());
        if (!hasFaceMasks) {
            std::vector<u32> idx(tc * 3);
            for (size_t t = 0; t < tc; ++t) {
                if (flatCorners) {
                    idx[t * 3 + 0] = static_cast<u32>(t * 3 + 0);
                    idx[t * 3 + 1] = static_cast<u32>(t * 3 + 1);
                    idx[t * 3 + 2] = static_cast<u32>(t * 3 + 2);
                } else {
                    idx[t * 3 + 0] = m.indices[t * 3 + 0];
                    idx[t * 3 + 1] = m.indices[t * 3 + (flipWinding ? 2 : 1)];
                    idx[t * 3 + 2] = m.indices[t * 3 + (flipWinding ? 1 : 2)];
                }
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
                if (flatCorners) {
                    it->second.push_back(static_cast<u32>(t * 3 + 0));
                    it->second.push_back(static_cast<u32>(t * 3 + 1));
                    it->second.push_back(static_cast<u32>(t * 3 + 2));
                } else {
                    it->second.push_back(m.indices[t * 3 + 0]);
                    it->second.push_back(m.indices[t * 3 + (flipWinding ? 2 : 1)]);
                    it->second.push_back(m.indices[t * 3 + (flipWinding ? 1 : 2)]);
                }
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

    if (outMeshes.empty() || formatOverflow) return false;
    struct ImageOut { u32 view = 0; std::string name, mime, uri; };
    std::vector<ImageOut> images;
    std::vector<u32> assetToImage(scene.textureAssets().size(), kInvalidU32);
    std::vector<bool> usedAssets(scene.textureAssets().size(), false);
    auto materialAsset = [&](const MaterialRecord& material, u32 slot) -> u32 {
        u32 index = material.mapAssets[slot];
        if (index >= scene.textureAssets().size() && material.mapGuids[slot].isValid()) index = scene.findTextureAssetByGuid(material.mapGuids[slot]);
        return index;
    };
    for (const auto& material : scene.materials()) for (u32 slot : {kMapColor, kMapMetalRough, kMapNormal, kMapAo, kMapEmission}) {
        const u32 index = materialAsset(material, slot);
        if (index < usedAssets.size()) usedAssets[index] = true;
    }
    for (size_t i = 0; i < usedAssets.size(); ++i) {
        if (!usedAssets[i]) continue;
        const auto& asset = scene.textureAssets()[i];
        std::vector<u8> externalBytes;
        std::span<const u8> data = asset.encodedBytes;
        if (data.empty()) {
            if (asset.path.empty()) return false;
            if (!readGltfFileBytes(pathFromUtf8(asset.path), externalBytes, std::numeric_limits<u32>::max(), nullptr)) {
                // A missing optional image cannot be embedded. Preserve its
                // authored URI so another host can resolve it, without losing
                // the other available textures in this export.
                assetToImage[i] = static_cast<u32>(images.size());
                images.push_back({0, asset.path, {}, asset.path});
                continue;
            }
            data = externalBytes;
        }
        const std::string mime = imageMime(data);
        if (mime.empty()) return false;
        const u32 view = appendBin(data.data(), data.size(), 0);
        assetToImage[i] = static_cast<u32>(images.size());
        images.push_back({view, asset.path, mime, {}});
    }
    auto textureIndex = [&](const MaterialRecord& material, u32 slot) -> u32 {
        const u32 asset = materialAsset(material, slot);
        return asset < assetToImage.size() ? assetToImage[asset] : kInvalidU32;
    };
    if (formatOverflow || bin.size() > std::numeric_limits<u32>::max() - 3u) return false;
    while (bin.size() & 3u) bin.push_back(0u);

    std::ostringstream js;
    js.imbue(std::locale::classic());
    js << std::setprecision(std::numeric_limits<f64>::max_digits10);
    js << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Frame Native\"},";
    js << "\"scene\":0,\"scenes\":[{\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); ++i) js << (i ? "," : "") << i;
    js << "]}],";

    js << "\"nodes\":[";
    for (size_t i = 0; i < nodes.size(); ++i) {
        js << (i ? "," : "") << "{\"name\":\"" << jsonEscape(nodes[i].name) << "\",\"mesh\":" << nodes[i].meshIdx << "}";
    }
    js << "],";

    if (!images.empty()) {
        js << "\"images\":[";
        for (size_t i = 0; i < images.size(); ++i) {
            js << (i ? "," : "") << "{";
            if (images[i].uri.empty()) js << "\"bufferView\":" << images[i].view << ",\"mimeType\":\"" << images[i].mime << "\"";
            else js << "\"uri\":\"" << jsonEscape(images[i].uri) << "\"";
            js << ",\"name\":\"" << jsonEscape(images[i].name) << "\"}";
        }
        js << "],\"textures\":[";
        for (size_t i = 0; i < images.size(); ++i) js << (i ? "," : "") << "{\"source\":" << i << "}";
        js << "],";
    }
    if (!scene.materials().empty()) {
        bool usesIor = false;
        js << "\"materials\":[";
        for (size_t i = 0; i < scene.materials().size(); ++i) {
            const auto& m = scene.materials()[i];
            const Vec3f lin = MaterialRecord::hslToLinear(m.h, m.s, m.l);
            const f64 alpha = std::clamp(1.0 - m.opac * 0.01, 0.0, 1.0);
            js << (i ? "," : "") << "{\"name\":\"" << jsonEscape(m.name) << "\",\"pbrMetallicRoughness\":{"
               << "\"baseColorFactor\":[" << lin.x << "," << lin.y << "," << lin.z << "," << alpha << "],"
               << "\"metallicFactor\":" << std::clamp(m.metal * 0.01, 0.0, 1.0) << ","
               << "\"roughnessFactor\":" << std::clamp(m.rough * 0.01, 0.0, 1.0);
            const u32 color = textureIndex(m, kMapColor), mr = textureIndex(m, kMapMetalRough);
            if (color != kInvalidU32) js << ",\"baseColorTexture\":{\"index\":" << color << "}";
            if (mr != kInvalidU32) js << ",\"metallicRoughnessTexture\":{\"index\":" << mr << "}";
            js << "}";
            const u32 normal = textureIndex(m, kMapNormal), ao = textureIndex(m, kMapAo), emission = textureIndex(m, kMapEmission);
            if (normal != kInvalidU32) js << ",\"normalTexture\":{\"index\":" << normal << ",\"scale\":" << m.bump * .01 << "}";
            if (ao != kInvalidU32) js << ",\"occlusionTexture\":{\"index\":" << ao << ",\"strength\":" << std::clamp(m.aoStrength * .01, 0.0, 1.0) << "}";
            if (emission != kInvalidU32) js << ",\"emissiveTexture\":{\"index\":" << emission << "}";
            if (m.emm > 0 || emission != kInvalidU32) {
                const f64 ef = (m.emm > 0) ? (m.emm * 0.01) : 1.0;
                js << ",\"emissiveFactor\":[" << ef << "," << ef << "," << ef << "]";
            }
            const u32 alphaMode = m.alphaMode ? m.alphaMode : (m.opac > 0.5 ? 3 : 1);
            js << ",\"alphaMode\":\"" << (alphaMode == 2 ? "MASK" : (alphaMode == 3 ? "BLEND" : "OPAQUE")) << "\"";
            if (alphaMode == 2) js << ",\"alphaCutoff\":" << std::clamp(m.alphaCutoff * .01, 0.0, 1.0);
            if (m.ior != 1.5) {
                usesIor = true;
                js << ",\"extensions\":{\"KHR_materials_ior\":{\"ior\":" << m.ior << "}}";
            }
            js << "}";
        }
        js << "],";
        if (usesIor) js << "\"extensionsUsed\":[\"KHR_materials_ior\"],";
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
           << ",\"byteLength\":" << bvs[i].length;
        if (bvs[i].target) js << ",\"target\":" << bvs[i].target;
        js << "}";
    }
    js << "],";

    js << "\"buffers\":[{\"byteLength\":" << bin.size() << "}]}";

    std::string jsonStr = js.str();
    while (jsonStr.size() & 3u) jsonStr.push_back(' ');

    if (jsonStr.size() > kMaxGltfJsonBytes || bin.size() > std::numeric_limits<u32>::max() - 28u ||
        jsonStr.size() > std::numeric_limits<u32>::max() - 28u - bin.size()) return false;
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

bool exportSceneToGlbBytes(const SceneStore& scene, std::span<const CanonicalMesh> meshes, std::vector<u8>& outBytes) {
#if defined(__cpp_exceptions)
    try {
#endif
        std::vector<u8> output;
        if (!exportSceneToGlbBytesImpl(scene, meshes, output)) return false;
        outBytes = std::move(output);
        return true;
#if defined(__cpp_exceptions)
    } catch (const std::bad_alloc&) { return false; }
      catch (const std::length_error&) { return false; }
#endif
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
