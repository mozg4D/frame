#include "io/web_io.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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

inline u32 readU32LE(const u8* p) {
    u32 v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
inline i8 readI8(const u8* p) {
    i8 v = 0;
    std::memcpy(&v, p, 1);
    return v;
}
inline i16 readI16LE(const u8* p) {
    i16 v = 0;
    std::memcpy(&v, p, 2);
    return v;
}
inline u16 readU16LE(const u8* p) {
    u16 v = 0;
    std::memcpy(&v, p, 2);
    return v;
}
inline f32 readF32LE(const u8* p) {
    f32 v = 0.0f;
    std::memcpy(&v, p, 4);
    return v;
}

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

// =============================================================================
// Strict RFC-8259 JSON Parser (zero exceptions, zero external deps)
// =============================================================================

struct JVal {
    enum class Kind : u8 { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool b = false;
    f64 n = 0.0;
    std::string s;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;

    const JVal* get(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : obj) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    bool isSafeInt(i64& out) const {
        if (kind != Kind::Number || !std::isfinite(n) || std::trunc(n) != n) return false;
        if (n < -9007199254740991.0 || n > 9007199254740991.0) return false;
        out = static_cast<i64>(n);
        return true;
    }

    bool isFiniteNum(f64& out) const {
        if (kind != Kind::Number || !std::isfinite(n)) return false;
        out = n;
        return true;
    }
};

class JParser {
public:
    explicit JParser(std::string_view s) : src_(s) {}

    bool parse(JVal& out) {
        skipWs();
        if (!parseVal(out, 0)) return false;
        skipWs();
        return pos_ == src_.size();
    }

private:
    std::string_view src_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    static int hexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool parseHex4(u32& out) {
        if (pos_ + 4 > src_.size()) return false;
        u32 v = 0;
        for (int i = 0; i < 4; ++i) {
            const int d = hexDigit(src_[pos_++]);
            if (d < 0) return false;
            v = (v << 4) | static_cast<u32>(d);
        }
        out = v;
        return true;
    }

    static void appendUtf8(std::string& out, u32 cp) {
        if (cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool parseStr(std::string& out) {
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
                    u32 cp = 0;
                    if (!parseHex4(cp)) return false;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos_ + 6 <= src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            u32 lo = 0;
                            if (!parseHex4(lo)) return false;
                            if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                                cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                            } else {
                                appendUtf8(out, 0xFFFDu);
                                cp = 0xFFFDu;
                            }
                        } else {
                            cp = 0xFFFDu;
                        }
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        cp = 0xFFFDu;
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return false;
                }
            } else {
                if (static_cast<u8>(c) < 0x20u) return false;
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNum(f64& out) {
        const size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
        if (src_[pos_] == '0') ++pos_;
        else while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            const size_t fStart = pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
            if (fStart == pos_) return false;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            const size_t eStart = pos_;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
            if (eStart == pos_) return false;
        }
        const auto res = std::from_chars(src_.data() + start, src_.data() + pos_, out);
        return res.ec == std::errc{} && res.ptr == src_.data() + pos_;
    }

    bool parseVal(JVal& out, int depth) {
        if (depth > 64) return false;
        skipWs();
        if (pos_ >= src_.size()) return false;
        const char c = src_[pos_];
        if (c == '"') {
            out.kind = JVal::Kind::String;
            return parseStr(out.s);
        }
        if (c == '{') {
            ++pos_;
            out.kind = JVal::Kind::Object;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
            for (;;) {
                skipWs();
                std::string key;
                if (!parseStr(key)) return false;
                skipWs();
                if (pos_ >= src_.size() || src_[pos_] != ':') return false;
                ++pos_;
                JVal val{};
                if (!parseVal(val, depth + 1)) return false;
                out.obj.emplace_back(std::move(key), std::move(val));
                skipWs();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == '}') { ++pos_; return true; }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
        }
        if (c == '[') {
            ++pos_;
            out.kind = JVal::Kind::Array;
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return true; }
            for (;;) {
                JVal val{};
                if (!parseVal(val, depth + 1)) return false;
                out.arr.push_back(std::move(val));
                skipWs();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == ']') { ++pos_; return true; }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
        }
        if (c == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4; out.kind = JVal::Kind::Bool; out.b = true; return true;
        }
        if (c == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5; out.kind = JVal::Kind::Bool; out.b = false; return true;
        }
        if (c == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4; out.kind = JVal::Kind::Null; return true;
        }
        out.kind = JVal::Kind::Number;
        return parseNum(out.n);
    }
};

// =============================================================================
// Base64 & Data URI Decoder
// =============================================================================

int b64Digit(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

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
    if (isBase64) {
        std::string clean;
        clean.reserve(body.size());
        for (char c : body) {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
            clean.push_back(c);
        }
        while (clean.size() % 4 != 0) clean.push_back('=');
        out.reserve((clean.size() / 4) * 3);
        for (size_t i = 0; i < clean.size(); i += 4) {
            const int a = b64Digit(clean[i]);
            const int b = b64Digit(clean[i + 1]);
            const bool pad2 = (clean[i + 2] == '=');
            const bool pad1 = (clean[i + 3] == '=');
            const int c = pad2 ? 0 : b64Digit(clean[i + 2]);
            const int d = pad1 ? 0 : b64Digit(clean[i + 3]);
            if (a < 0 || b < 0 || c < 0 || d < 0) return false;
            out.push_back(static_cast<u8>((a << 2) | (b >> 4)));
            if (!pad2) out.push_back(static_cast<u8>(((b & 15) << 4) | (c >> 2)));
            if (!pad1) out.push_back(static_cast<u8>(((c & 3) << 6) | d));
        }
        return true;
    }
    // Percent-encoded data URI
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.reserve(body.size());
    for (size_t i = 0; i < body.size(); ++i) {
        if (body[i] == '%' && i + 2 < body.size()) {
            const int hi = hex(body[i + 1]), lo = hex(body[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<u8>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(static_cast<u8>(body[i]));
    }
    return true;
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
    case 5120: x = static_cast<f64>(readI8(p)); break;
    case 5121: x = static_cast<f64>(p[0]); break;
    case 5122: x = static_cast<f64>(readI16LE(p)); break;
    case 5123: x = static_cast<f64>(readU16LE(p)); break;
    case 5125: x = static_cast<f64>(readU32LE(p)); break;
    case 5126: x = static_cast<f64>(readF32LE(p)); break;
    default: break;
    }
    return normalized ? std::max(-1.0, x / c.normDiv) : x;
}

struct F32TripleHash {
    size_t operator()(const std::array<u32, 3>& k) const noexcept {
        u64 h = static_cast<u64>(k[0]) * 73856093ull;
        h ^= static_cast<u64>(k[1]) * 19349663ull + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        h ^= static_cast<u64>(k[2]) * 83492791ull + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

inline u32 canonicalF32Bits(f32 v) {
    return (v == 0.0f) ? 0u : std::bit_cast<u32>(v);
}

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

bool readFiniteArray(const JVal* v, size_t n, f64* dst) {
    if (!v || v->kind != JVal::Kind::Array || v->arr.size() != n) return false;
    for (size_t i = 0; i < n; ++i) {
        if (!v->arr[i].isFiniteNum(dst[i])) return false;
    }
    return true;
}

} // namespace

bool extractGltfExternalUris(std::span<const u8> primaryBytes,
                             std::vector<std::string>& outUris) {
    outUris.clear();
    auto stripSpan = [](std::span<const u8> chunk) -> std::string_view {
        size_t off = 0, end = chunk.size();
        if (end >= 3 && chunk[0] == 0xEFu && chunk[1] == 0xBBu && chunk[2] == 0xBFu) off = 3;
        while (end > off && chunk[end - 1] == 0u) --end;
        return std::string_view(reinterpret_cast<const char*>(chunk.data() + off), end - off);
    };
    std::string_view jsonText;
    if (primaryBytes.size() >= 12 && readU32LE(primaryBytes.data()) == 0x46546C67u) {
        const u32 total = readU32LE(primaryBytes.data() + 8);
        const size_t limit = std::min<size_t>(primaryBytes.size(), total);
        size_t at = 12;
        while (at + 8 <= limit) {
            const u32 n = readU32LE(primaryBytes.data() + at);
            const u32 kind = readU32LE(primaryBytes.data() + at + 4);
            at += 8;
            if (n > primaryBytes.size() - at) return false;
            if (kind == 0x4E4F534Au) { jsonText = stripSpan(primaryBytes.subspan(at, n)); break; }
            at += n;
        }
    } else {
        jsonText = stripSpan(primaryBytes);
    }
    if (jsonText.empty()) return false;
    JVal doc{};
    if (!JParser(jsonText).parse(doc) || doc.kind != JVal::Kind::Object) return false;
    std::unordered_set<std::string> seen;
    auto collectFrom = [&](const char* key) {
        const JVal* arr = doc.get(key);
        if (!arr || arr->kind != JVal::Kind::Array) return;
        for (const auto& item : arr->arr) {
            const JVal* u = item.get("uri");
            if (u && u->kind == JVal::Kind::String && !u->s.empty() && !u->s.starts_with("data:")) {
                if (seen.insert(u->s).second) outUris.push_back(u->s);
            }
        }
    };
    collectFrom("buffers");
    collectFrom("images");
    return true;
}

bool decodeGltfWeb(std::span<const u8> primaryBytes,
                   std::span<const GltfExternalResource> externalResources,
                   ParsedGltfScene& out,
                   std::string* outError,
                   const GltfDecodeOptions& options) {
    out = ParsedGltfScene{};
    if (outError) outError->clear();

    auto fail = [&](std::string_view msg) -> bool {
        if (outError) *outError = std::string(msg);
        return false;
    };

    auto stripJsonSpan = [](std::span<const u8> chunk) -> std::string_view {
        size_t off = 0, end = chunk.size();
        if (end >= 3 && chunk[0] == 0xEFu && chunk[1] == 0xBBu && chunk[2] == 0xBFu) off = 3;
        while (end > off && chunk[end - 1] == 0u) --end;
        return std::string_view(reinterpret_cast<const char*>(chunk.data() + off), end - off);
    };

    std::string_view jsonText;
    std::span<const u8> binChunk;
    bool hasBin = false;
    bool isGlb = false;

    if (primaryBytes.size() >= 12 && readU32LE(primaryBytes.data()) == 0x46546C67u) {
        isGlb = true;
        const u32 version = readU32LE(primaryBytes.data() + 4);
        const u32 total = readU32LE(primaryBytes.data() + 8);
        const size_t limit = std::min<size_t>(primaryBytes.size(), total);
        if (version != 2u || total < 12u || total > primaryBytes.size()) return fail("Invalid GLB header");
        if (options.strictValidation && (total != primaryBytes.size() || total < 20u)) return fail("Invalid GLB header");
        size_t at = 12;
        while (at + 8 <= limit) {
            const u32 n = readU32LE(primaryBytes.data() + at);
            const u32 kind = readU32LE(primaryBytes.data() + at + 4);
            at += 8;
            if (n > primaryBytes.size() - at) return fail("Invalid GLB chunk");
            if (options.strictValidation && ((n & 3u) != 0u || at + n > limit)) return fail("Truncated GLB chunk");
            if (kind == 0x4E4F534Au) {
                if (options.strictValidation && (!jsonText.empty() || at != 20u)) return fail("Invalid GLB JSON chunk");
                if (jsonText.empty()) jsonText = stripJsonSpan(primaryBytes.subspan(at, n));
            } else if (kind == 0x004E4942u) {
                if (options.strictValidation && (hasBin || jsonText.empty())) return fail("Invalid GLB BIN chunk order");
                if (!hasBin) {
                    binChunk = primaryBytes.subspan(at, n);
                    hasBin = true;
                }
            }
            at += n;
        }
        if (options.strictValidation && at != limit) return fail("Truncated GLB chunk header");
        if (jsonText.empty()) return fail("GLB missing JSON chunk");
    } else {
        jsonText = stripJsonSpan(primaryBytes);
    }

    JVal doc{};
    JParser parser(jsonText);
    if (!parser.parse(doc) || doc.kind != JVal::Kind::Object) return fail("Failed to parse glTF JSON");

    const JVal* asset = doc.get("asset");
    const JVal* ver = asset ? asset->get("version") : nullptr;
    if (!ver || ver->kind != JVal::Kind::String || ver->s.size() < 2 || ver->s[0] != '2' || ver->s[1] != '.') {
        return fail("Expected glTF 2.0");
    }

    if (options.strictValidation) {
        for (const char* key : {"buffers", "bufferViews", "accessors", "nodes", "meshes", "materials", "textures", "images", "skins", "animations", "scenes", "extensionsRequired"}) {
            if (const JVal* v = doc.get(key); v && v->kind != JVal::Kind::Array) {
                return fail(std::string("glTF ") + key + " must be an array");
            }
        }
    }

    // Required extensions check
    if (const JVal* req = doc.get("extensionsRequired"); req && req->kind == JVal::Kind::Array) {
        for (const auto& e : req->arr) {
            if (e.kind == JVal::Kind::String && !isSupportedExtension(e.s)) {
                out.report.unsupportedExtensions.push_back(e.s);
                if (options.strictExtensions) return fail("Unsupported required glTF extension: " + e.s);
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
        if (auto it = extMap.find(uri); it != extMap.end()) {
            if (it->second->missing) return false;
            outSpan = it->second->bytes;
            return true;
        }
        return false;
    };

    // Buffers
    struct ResolvedBuffer {
        bool valid = false;
        std::vector<u8> owned;
        std::span<const u8> view;
    };
    std::vector<ResolvedBuffer> buffers;
    const JVal* buffersVal = doc.get("buffers");
    if (buffersVal && buffersVal->kind == JVal::Kind::Array) {
        buffers.resize(buffersVal->arr.size());
        for (size_t i = 0; i < buffersVal->arr.size(); ++i) {
            const JVal& b = buffersVal->arr[i];
            const JVal* uriVal = b.get("uri");
            const JVal* blVal = b.get("byteLength");
            i64 byteLen = -1;
            const bool hasValidLen = blVal && blVal->isSafeInt(byteLen) && byteLen >= 0;
            std::span<const u8> data;
            bool ok = false;
            if (uriVal && uriVal->kind == JVal::Kind::String) {
                ok = resolveUri(uriVal->s, buffers[i].owned, data);
            } else if (i == 0 && hasBin) {
                data = binChunk;
                ok = true;
            }
            if (!ok || !hasValidLen) {
                if (options.strictValidation) return fail("Invalid or missing glTF buffer");
                const std::string label = (uriVal && uriVal->kind == JVal::Kind::String) ? uriVal->s : ("buffer:" + std::to_string(i));
                out.report.missingBuffers.push_back(label);
                continue;
            }
            if (options.strictValidation && static_cast<size_t>(byteLen) > data.size()) {
                return fail("Invalid or truncated glTF buffer");
            }
            buffers[i].valid = true;
            buffers[i].view = data.subspan(0, std::min<size_t>(static_cast<size_t>(byteLen), data.size()));
        }
    } else if (options.strictValidation && hasBin && !binChunk.empty()) {
        return fail("GLB BIN chunk has no buffer declaration");
    }

    const JVal* bufferViewsVal = doc.get("bufferViews");
    const JVal* accessorsVal = doc.get("accessors");
    const JVal* imagesVal = doc.get("images");
    const JVal* texturesVal = doc.get("textures");
    const JVal* materialsVal = doc.get("materials");
    const JVal* meshesVal = doc.get("meshes");
    const JVal* nodesVal = doc.get("nodes");

    struct BVSlice {
        const JVal* def = nullptr;
        std::span<const u8> data;
        size_t stride = 0;
    };
    auto getBufferView = [&](i64 id, BVSlice& outBv, std::string& err) -> bool {
        if (!bufferViewsVal || bufferViewsVal->kind != JVal::Kind::Array || id < 0 ||
            static_cast<size_t>(id) >= bufferViewsVal->arr.size()) {
            err = "Invalid glTF bufferView";
            return false;
        }
        const JVal& b = bufferViewsVal->arr[static_cast<size_t>(id)];
        i64 bufIdx = -1, at = 0, len = -1;
        if (!b.get("buffer") || !b.get("buffer")->isSafeInt(bufIdx) || bufIdx < 0 ||
            static_cast<size_t>(bufIdx) >= buffers.size() || !buffers[static_cast<size_t>(bufIdx)].valid) {
            err = "Invalid glTF bufferView";
            return false;
        }
        if (const JVal* bo = b.get("byteOffset")) {
            if (!bo->isSafeInt(at) || at < 0) { err = "Invalid glTF bufferView"; return false; }
        }
        if (!b.get("byteLength") || !b.get("byteLength")->isSafeInt(len) || len < 0) {
            err = "Invalid glTF bufferView";
            return false;
        }
        const auto data = buffers[static_cast<size_t>(bufIdx)].view;
        if (static_cast<size_t>(at) > data.size() || static_cast<size_t>(len) > data.size() - static_cast<size_t>(at)) {
            err = "Invalid glTF bufferView";
            return false;
        }
        i64 stride = 0;
        if (const JVal* bs = b.get("byteStride")) {
            if (!bs->isSafeInt(stride) || stride < 0) { err = "Invalid glTF bufferView"; return false; }
        }
        outBv = {&b, data.subspan(static_cast<size_t>(at), static_cast<size_t>(len)), static_cast<size_t>(stride)};
        return true;
    };

    auto readAccessor = [&](i64 id, std::string_view reqType, bool allowNonFinite,
                            std::vector<f64>& dst, u32& outComps, std::string& err) -> bool {
        if (!accessorsVal || accessorsVal->kind != JVal::Kind::Array || id < 0 ||
            static_cast<size_t>(id) >= accessorsVal->arr.size()) {
            err = "Invalid glTF accessor";
            return false;
        }
        const JVal& a = accessorsVal->arr[static_cast<size_t>(id)];
        i64 ct = -1, count = -1;
        CompSpec c{};
        const JVal* typeVal = a.get("type");
        const u32 size = (typeVal && typeVal->kind == JVal::Kind::String) ? typeDims(typeVal->s) : 0u;
        if (!a.get("componentType") || !a.get("componentType")->isSafeInt(ct) || !getCompSpec(ct, c) ||
            size == 0u || (!reqType.empty() && typeVal->s != reqType) ||
            !a.get("count") || !a.get("count")->isSafeInt(count) || count < 0 ||
            static_cast<u64>(count) * static_cast<u64>(size) > 100000000ull) {
            err = "Invalid glTF accessor";
            return false;
        }
        const bool normalized = a.get("normalized") && a.get("normalized")->kind == JVal::Kind::Bool && a.get("normalized")->b;
        const size_t total = static_cast<size_t>(count) * static_cast<size_t>(size);
        dst.assign(total, 0.0);
        outComps = size;

        if (const JVal* bvi = a.get("bufferView")) {
            i64 bvIdx = -1;
            if (!bvi->isSafeInt(bvIdx)) { err = "Invalid glTF bufferView"; return false; }
            BVSlice bv{};
            if (!getBufferView(bvIdx, bv, err)) return false;
            const size_t elemBytes = c.bytes * static_cast<size_t>(size);
            const size_t stride = bv.stride ? bv.stride : elemBytes;
            i64 offset = 0;
            if (const JVal* ao = a.get("byteOffset")) {
                if (!ao->isSafeInt(offset) || offset < 0) { err = "glTF accessor exceeds bufferView"; return false; }
            }
            if (stride < elemBytes ||
                (count > 0 && (static_cast<size_t>(offset) > bv.data.size() ||
                               elemBytes > bv.data.size() - static_cast<size_t>(offset) ||
                               static_cast<size_t>(count - 1) > (bv.data.size() - static_cast<size_t>(offset) - elemBytes) / stride))) {
                err = "glTF accessor exceeds bufferView";
                return false;
            }
            for (size_t i = 0; i < static_cast<size_t>(count); ++i) {
                const u8* row = bv.data.data() + static_cast<size_t>(offset) + i * stride;
                for (u32 k = 0; k < size; ++k) {
                    dst[i * size + k] = readCompVal(row + k * c.bytes, c, normalized);
                }
            }
        }

        if (const JVal* sparse = a.get("sparse"); sparse && sparse->kind == JVal::Kind::Object) {
            const JVal* si = sparse->get("indices");
            const JVal* sv = sparse->get("values");
            i64 sCount = -1, ict = -1, ibv = -1, vbv = -1, ioff = 0, voff = 0;
            CompSpec ic{};
            if (!si || !sv || !sparse->get("count") || !sparse->get("count")->isSafeInt(sCount) ||
                sCount < 0 || sCount > count ||
                !si->get("componentType") || !si->get("componentType")->isSafeInt(ict) ||
                (ict != 5121 && ict != 5123 && ict != 5125) || !getCompSpec(ict, ic) ||
                !si->get("bufferView") || !si->get("bufferView")->isSafeInt(ibv) ||
                !sv->get("bufferView") || !sv->get("bufferView")->isSafeInt(vbv)) {
                err = "Invalid sparse glTF accessor";
                return false;
            }
            if (const JVal* o = si->get("byteOffset")) { if (!o->isSafeInt(ioff) || ioff < 0) { err = "Invalid sparse glTF accessor"; return false; } }
            if (const JVal* o = sv->get("byteOffset")) { if (!o->isSafeInt(voff) || voff < 0) { err = "Invalid sparse glTF accessor"; return false; } }
            BVSlice iSlice{}, vSlice{};
            if (!getBufferView(ibv, iSlice, err) || !getBufferView(vbv, vSlice, err)) return false;
            if (static_cast<size_t>(ioff) > iSlice.data.size() ||
                static_cast<size_t>(sCount) * ic.bytes > iSlice.data.size() - static_cast<size_t>(ioff) ||
                static_cast<size_t>(voff) > vSlice.data.size() ||
                static_cast<size_t>(sCount) * size * c.bytes > vSlice.data.size() - static_cast<size_t>(voff)) {
                err = "Invalid sparse glTF accessor";
                return false;
            }
            for (size_t i = 0; i < static_cast<size_t>(sCount); ++i) {
                const f64 nF = readCompVal(iSlice.data.data() + static_cast<size_t>(ioff) + i * ic.bytes, ic, false);
                const i64 nIdx = static_cast<i64>(nF);
                if (nIdx < 0 || nIdx >= count) continue;
                const u8* vp = vSlice.data.data() + static_cast<size_t>(voff) + i * size * c.bytes;
                for (u32 k = 0; k < size; ++k) {
                    dst[static_cast<size_t>(nIdx) * size + k] = readCompVal(vp + k * c.bytes, c, normalized);
                }
            }
        }

        if (!allowNonFinite) {
            for (f64 v : dst) {
                if (!std::isfinite(v)) { err = "Nonfinite glTF accessor"; return false; }
            }
        }
        return true;
    };

    // Images
    if (imagesVal && imagesVal->kind == JVal::Kind::Array) {
        out.images.resize(imagesVal->arr.size());
        for (size_t i = 0; i < imagesVal->arr.size(); ++i) {
            const JVal& img = imagesVal->arr[i];
            if (img.kind != JVal::Kind::Object) {
                out.report.skippedImages.push_back("image:" + std::to_string(i));
                continue;
            }
            const JVal* uriVal = img.get("uri");
            const JVal* mimeVal = img.get("mimeType");
            const JVal* bvVal = img.get("bufferView");
            const std::string imgUri = (uriVal && uriVal->kind == JVal::Kind::String) ? uriVal->s : std::string{};
            const std::string mime = (mimeVal && mimeVal->kind == JVal::Kind::String) ? mimeVal->s : std::string{};
            const std::string label = !imgUri.empty() ? imgUri : (!mime.empty() ? mime : ("image:" + std::to_string(i)));

            if (!isSupportedImageMime(mime)) {
                out.report.skippedImages.push_back(label);
                continue;
            }

            std::vector<u8> owned;
            std::span<const u8> rawSpan;
            bool fetched = false;
            if (uriVal && uriVal->kind == JVal::Kind::String) {
                fetched = resolveUri(imgUri, owned, rawSpan);
                if (!fetched) {
                    out.report.missingImages.push_back(!imgUri.empty() ? imgUri : ("image:" + std::to_string(i)));
                    continue;
                }
            } else if (bvVal) {
                i64 bvIdx = -1;
                BVSlice bv{};
                std::string bvErr;
                if (bvVal->isSafeInt(bvIdx) && getBufferView(bvIdx, bv, bvErr)) {
                    rawSpan = bv.data;
                    fetched = true;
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
            if (const JVal* nm = img.get("name"); nm && nm->kind == JVal::Kind::String && !nm->s.empty()) {
                out.images[i].name = nm->s;
            } else if (!imgUri.empty() && !imgUri.starts_with("data:")) {
                out.images[i].name = imgUri;
            } else {
                out.images[i].name = "glb_image_" + std::to_string(i);
            }
            if (!owned.empty() && rawSpan.data() == owned.data() && rawSpan.size() == owned.size()) {
                out.images[i].bytes = std::move(owned);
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

    auto parseTexTransform = [](const JVal* t, bool& hasTx, GltfWebTexTransform& outTx) {
        hasTx = false;
        outTx = GltfWebTexTransform{};
        if (!t || t->kind != JVal::Kind::Object) return;
        f64 pair[2]{};
        if (readFiniteArray(t->get("offset"), 2, pair)) {
            outTx.hasOffset = true; outTx.offset[0] = pair[0]; outTx.offset[1] = pair[1]; hasTx = true;
        }
        if (readFiniteArray(t->get("scale"), 2, pair)) {
            outTx.hasScale = true; outTx.scale[0] = pair[0]; outTx.scale[1] = pair[1]; hasTx = true;
        }
        f64 rot = 0.0;
        if (const JVal* rv = t->get("rotation"); rv && rv->isFiniteNum(rot)) {
            outTx.hasRotation = true; outTx.rotation = rot; hasTx = true;
        }
        i64 tc = -1;
        if (const JVal* tcv = t->get("texCoord"); tcv && tcv->isSafeInt(tc) && tc >= 0) {
            outTx.hasTexCoord = true; outTx.texCoord = static_cast<i32>(tc); hasTx = true;
        }
    };

    auto resolveTex = [&](const JVal* info) -> TexRef {
        TexRef res{};
        if (!info || info->kind != JVal::Kind::Object || !texturesVal || texturesVal->kind != JVal::Kind::Array) return res;
        i64 ti = -1;
        if (!info->get("index") || !info->get("index")->isSafeInt(ti) || ti < 0 ||
            static_cast<size_t>(ti) >= texturesVal->arr.size()) return res;
        const JVal& tex = texturesVal->arr[static_cast<size_t>(ti)];
        if (tex.kind != JVal::Kind::Object) return res;
        i64 src = -1;
        if (const JVal* sv = tex.get("source"); sv && sv->isSafeInt(src)) {
            // primary source
        } else if (const JVal* ex = tex.get("extensions")) {
            if (const JVal* wp = ex->get("EXT_texture_webp")) {
                if (const JVal* ws = wp->get("source")) ws->isSafeInt(src);
            }
        }
        if (src < 0 || static_cast<size_t>(src) >= out.images.size() || !out.images[static_cast<size_t>(src)].valid) return res;
        res.source = static_cast<i32>(src);
        i64 tc = 0;
        if (const JVal* tcv = info->get("texCoord"); tcv && tcv->isSafeInt(tc) && tc >= 0) res.texCoord = static_cast<i32>(tc);
        if (const JVal* ex = info->get("extensions")) {
            parseTexTransform(ex->get("KHR_texture_transform"), res.hasTransform, res.tx);
        }
        return res;
    };

    if (materialsVal && materialsVal->kind == JVal::Kind::Array) {
        out.materials.reserve(materialsVal->arr.size());
        for (size_t i = 0; i < materialsVal->arr.size(); ++i) {
            const JVal& m = materialsVal->arr[i];
            GltfWebMaterial gm{};
            const bool isObj = (m.kind == JVal::Kind::Object);
            if (isObj && m.get("name") && m.get("name")->kind == JVal::Kind::String && !m.get("name")->s.empty()) {
                gm.name = m.get("name")->s;
            } else {
                gm.name = "Material " + std::to_string(i + 1u);
            }
            const JVal* pbr = isObj ? m.get("pbrMetallicRoughness") : nullptr;
            const JVal* exts = isObj ? m.get("extensions") : nullptr;
            const JVal* sg = (!pbr && exts) ? exts->get("KHR_materials_pbrSpecularGlossiness") : nullptr;

            f64 c[4] = {1.0, 1.0, 1.0, 1.0};
            const JVal* rawColor = (pbr && pbr->get("baseColorFactor") && pbr->get("baseColorFactor")->kind == JVal::Kind::Array)
                ? pbr->get("baseColorFactor")
                : (sg && sg->get("diffuseFactor") && sg->get("diffuseFactor")->kind == JVal::Kind::Array
                    ? sg->get("diffuseFactor") : nullptr);
            if (rawColor) {
                for (size_t k = 0; k < 4; ++k) {
                    if (k < rawColor->arr.size()) {
                        f64 v = 1.0;
                        if (rawColor->arr[k].isFiniteNum(v)) c[k] = clamp01(v);
                        else c[k] = 0.0;
                    }
                }
            }

            const TexRef baseTex = resolveTex((pbr && pbr->get("baseColorTexture")) ? pbr->get("baseColorTexture")
                                                                                    : (sg ? sg->get("diffuseTexture") : nullptr));
            const TexRef mrTex = resolveTex(pbr ? pbr->get("metallicRoughnessTexture") : nullptr);
            const TexRef normTex = resolveTex(isObj ? m.get("normalTexture") : nullptr);
            const TexRef aoTex = resolveTex(isObj ? m.get("occlusionTexture") : nullptr);
            const TexRef emTex = resolveTex(isObj ? m.get("emissiveTexture") : nullptr);

            f64 roughFactor = 1.0;
            if (sg) {
                f64 g = 1.0;
                if (const JVal* gf = sg->get("glossinessFactor"); gf && gf->isFiniteNum(g)) g = clamp01(g);
                roughFactor = 1.0 - g;
            } else if (pbr) {
                f64 rf = 1.0;
                if (const JVal* rv = pbr->get("roughnessFactor"); rv && rv->isFiniteNum(rf)) roughFactor = clamp01(rf);
            }

            f64 metalFactor = sg ? 0.0 : 1.0;
            if (!sg && pbr) {
                f64 mf = 1.0;
                if (const JVal* mv = pbr->get("metallicFactor"); mv && mv->isFiniteNum(mf)) metalFactor = clamp01(mf);
            }

            f64 emStrength = 1.0;
            if (exts) {
                if (const JVal* es = exts->get("KHR_materials_emissive_strength")) {
                    f64 v = 1.0;
                    if (const JVal* sv = es->get("emissiveStrength"); sv && sv->isFiniteNum(v)) emStrength = std::max(0.0, v);
                }
                if (const JVal* ir = exts->get("KHR_materials_ior")) {
                    f64 v = 1.5;
                    if (const JVal* iv = ir->get("ior"); iv && iv->isFiniteNum(v)) gm.ior = std::clamp(v, 1.0, 4.0);
                }
                if (const JVal* tr = exts->get("KHR_materials_transmission")) {
                    f64 v = 0.0;
                    if (const JVal* tv = tr->get("transmissionFactor"); tv && tv->isFiniteNum(v)) gm.transmission = clamp01(v) * 100.0;
                }
            }

            bool hasEmRaw = false;
            f64 emRaw[3] = {0.0, 0.0, 0.0};
            if (isObj) {
                if (const JVal* ef = m.get("emissiveFactor"); ef && ef->kind == JVal::Kind::Array && ef->arr.size() >= 3) {
                    hasEmRaw = true;
                    for (size_t k = 0; k < 3; ++k) {
                        f64 v = 0.0;
                        ef->arr[k].isFiniteNum(v);
                        emRaw[k] = std::max(0.0, v) * emStrength;
                    }
                    gm.hasEmissionFactor = true;
                    gm.emissionFactor = {std::min(1.0, emRaw[0]), std::min(1.0, emRaw[1]), std::min(1.0, emRaw[2])};
                }
            }

            u8 alphaMode = 1;
            if (isObj && m.get("alphaMode") && m.get("alphaMode")->kind == JVal::Kind::String) {
                const auto& am = m.get("alphaMode")->s;
                if (am == "BLEND") alphaMode = 3;
                else if (am == "MASK") alphaMode = 2;
            }
            f64 alphaCutoff = 0.5;
            if (isObj && m.get("alphaCutoff")) {
                f64 v = 0.5;
                if (m.get("alphaCutoff")->isFiniteNum(v)) alphaCutoff = clamp01(v);
            }
            f64 normalScale = 1.0;
            if (isObj && m.get("normalTexture") && m.get("normalTexture")->get("scale")) {
                f64 v = 1.0;
                if (m.get("normalTexture")->get("scale")->isFiniteNum(v)) normalScale = std::abs(v);
            }
            f64 aoStrength = 1.0;
            if (isObj && m.get("occlusionTexture") && m.get("occlusionTexture")->get("strength")) {
                f64 v = 1.0;
                if (m.get("occlusionTexture")->get("strength")->isFiniteNum(v)) aoStrength = clamp01(v);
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
    const size_t gltfMeshCount = (meshesVal && meshesVal->kind == JVal::Kind::Array) ? meshesVal->arr.size() : 0u;
    std::vector<i32> builtMesh(gltfMeshCount, -2); // -2 = unbuilt, -1 = skipped/null, >=0 = out.meshes idx

    auto buildMesh = [&](i64 id) -> i32 {
        if (id < 0 || static_cast<size_t>(id) >= gltfMeshCount) return -1;
        if (builtMesh[static_cast<size_t>(id)] != -2) return builtMesh[static_cast<size_t>(id)];
        const JVal& def = meshesVal->arr[static_cast<size_t>(id)];
        const JVal* prims = (def.kind == JVal::Kind::Object) ? def.get("primitives") : nullptr;
        if (!prims || prims->kind != JVal::Kind::Array || prims->arr.empty()) {
            out.report.skippedMeshes.push_back(static_cast<i32>(id));
            builtMesh[static_cast<size_t>(id)] = -1;
            return -1;
        }

        GltfWebMesh gm{};
        if (const JVal* nm = def.get("name"); nm && nm->kind == JVal::Kind::String) gm.name = nm->s;
        std::unordered_map<std::array<u32, 3>, u32, F32TripleHash> weld;
        std::vector<f32> uvAccum;
        bool hasUV = false;
        bool hasSkin = false;

        for (size_t pi = 0; pi < prims->arr.size(); ++pi) {
            const JVal& prim = prims->arr[pi];
            if (prim.kind != JVal::Kind::Object) {
                out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), "invalid primitive"});
                continue;
            }
            const JVal* attrs = prim.get("attributes");
            const JVal* posRef = attrs ? attrs->get("POSITION") : nullptr;
            i64 posId = -1;
            const bool hasPosId = posRef && posRef->isSafeInt(posId);
            if (const JVal* ex = prim.get("extensions"); ex && ex->get("KHR_draco_mesh_compression")) {
                bool noBv = true;
                if (hasPosId && accessorsVal && posId >= 0 && static_cast<size_t>(posId) < accessorsVal->arr.size()) {
                    if (accessorsVal->arr[static_cast<size_t>(posId)].get("bufferView")) noBv = false;
                }
                if (noBv) {
                    out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), "draco"});
                    continue;
                }
            }
            i64 mode = 4;
            if (const JVal* mv = prim.get("mode")) {
                if (!mv->isSafeInt(mode)) mode = -1;
            }
            if (mode != 4 && mode != 5 && mode != 6) {
                out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), "mode:" + std::to_string(mode)});
                continue;
            }

            std::vector<f64> p;
            u32 pComps = 0;
            std::string pErr;
            if (!hasPosId || !readAccessor(posId, "VEC3", true, p, pComps, pErr)) {
                out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), pErr.empty() ? "Invalid glTF accessor" : pErr});
                continue;
            }
            const size_t count = p.size() / 3u;
            if (count == 0u) continue;

            std::vector<f64> idxArr;
            if (const JVal* idxRef = prim.get("indices")) {
                i64 idxId = -1;
                u32 ic = 0;
                if (!idxRef->isSafeInt(idxId) || !readAccessor(idxId, "SCALAR", false, idxArr, ic, pErr)) {
                    out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), pErr.empty() ? "Invalid glTF accessor" : pErr});
                    continue;
                }
                i64 ict = -1;
                if (accessorsVal && idxId >= 0 && static_cast<size_t>(idxId) < accessorsVal->arr.size()) {
                    if (const JVal* ctv = accessorsVal->arr[static_cast<size_t>(idxId)].get("componentType")) ctv->isSafeInt(ict);
                }
                if (ict != 5120 && ict != 5121 && ict != 5122 && ict != 5123 && ict != 5125) {
                    out.report.skippedPrimitives.push_back({static_cast<i32>(id), static_cast<i32>(pi), "Invalid glTF index component type"});
                    continue;
                }
            } else {
                idxArr.resize(count);
                for (size_t k = 0; k < count; ++k) idxArr[k] = static_cast<f64>(k);
            }

            i32 matIdx = -1;
            const GltfWebMaterial* material = nullptr;
            if (const JVal* mr = prim.get("material")) {
                i64 mi = -1;
                if (mr->isSafeInt(mi) && mi >= 0 && static_cast<size_t>(mi) < out.materials.size()) {
                    matIdx = static_cast<i32>(mi);
                    material = &out.materials[static_cast<size_t>(mi)];
                }
            }

            std::vector<f64> tex;
            bool hasTex = false;
            const std::string tcKey = "TEXCOORD_" + std::to_string(material ? material->texcoord : 0);
            if (const JVal* tr = attrs->get(tcKey)) {
                i64 tid = -1;
                u32 tc = 0;
                std::string tErr;
                if (tr->isSafeInt(tid) && readAccessor(tid, "VEC2", true, tex, tc, tErr) && tex.size() == count * 2u) {
                    hasTex = true;
                }
            }

            std::vector<f64> jAttr, wAttr;
            bool primSkin = false;
            if (const JVal* jr = attrs->get("JOINTS_0"); jr && attrs->get("WEIGHTS_0")) {
                i64 jid = -1, wid = -1;
                u32 jc = 0, wc = 0;
                std::string sErr;
                if (jr->isSafeInt(jid) && attrs->get("WEIGHTS_0")->isSafeInt(wid) &&
                    readAccessor(jid, "VEC4", true, jAttr, jc, sErr) &&
                    readAccessor(wid, "VEC4", true, wAttr, wc, sErr) &&
                    jAttr.size() == count * 4u && wAttr.size() == count * 4u) {
                    primSkin = true;
                    hasSkin = true;
                }
            }

            const bool matHasAnyTex = material && (material->image >= 0 || material->emissionImage >= 0 ||
                                                   material->metalRoughImage >= 0 || material->normalImage >= 0 ||
                                                   material->aoImage >= 0);
            if (hasTex && matHasAnyTex) hasUV = true;

            std::vector<u32> remap(count, 0xFFFFFFFFu);
            for (size_t i = 0; i < count; ++i) {
                const f32 x = static_cast<f32>(p[i * 3u] * options.units);
                const f32 y = static_cast<f32>(p[i * 3u + 1u] * options.units);
                const f32 z = static_cast<f32>(p[i * 3u + 2u] * options.units);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
                const std::array<u32, 3> key{canonicalF32Bits(x), canonicalF32Bits(y), canonicalF32Bits(z)};
                auto [it, inserted] = weld.emplace(key, static_cast<u32>(gm.positions.size() / 3u));
                if (inserted) {
                    gm.positions.push_back(x);
                    gm.positions.push_back(y);
                    gm.positions.push_back(z);
                    if (primSkin) {
                        f64 w0 = std::max(0.0, std::isfinite(wAttr[i * 4u + 0u]) ? wAttr[i * 4u + 0u] : 0.0);
                        f64 w1 = std::max(0.0, std::isfinite(wAttr[i * 4u + 1u]) ? wAttr[i * 4u + 1u] : 0.0);
                        f64 w2 = std::max(0.0, std::isfinite(wAttr[i * 4u + 2u]) ? wAttr[i * 4u + 2u] : 0.0);
                        f64 w3 = std::max(0.0, std::isfinite(wAttr[i * 4u + 3u]) ? wAttr[i * 4u + 3u] : 0.0);
                        const f64 ws = w0 + w1 + w2 + w3;
                        if (ws > 1e-12) { w0 /= ws; w1 /= ws; w2 /= ws; w3 /= ws; }
                        else { w0 = 1.0; w1 = 0.0; w2 = 0.0; w3 = 0.0; }
                        auto clampJ = [](f64 v) -> u16 {
                            if (!std::isfinite(v) || v <= 0.0) return 0u;
                            const f64 r = std::floor(v + 0.5);
                            return r >= 65535.0 ? 65535u : static_cast<u16>(r);
                        };
                        gm.skinJoints.push_back(clampJ(jAttr[i * 4u + 0u]));
                        gm.skinJoints.push_back(clampJ(jAttr[i * 4u + 1u]));
                        gm.skinJoints.push_back(clampJ(jAttr[i * 4u + 2u]));
                        gm.skinJoints.push_back(clampJ(jAttr[i * 4u + 3u]));
                        gm.skinWeights.push_back(static_cast<f32>(w0));
                        gm.skinWeights.push_back(static_cast<f32>(w1));
                        gm.skinWeights.push_back(static_cast<f32>(w2));
                        gm.skinWeights.push_back(static_cast<f32>(w3));
                    } else {
                        gm.skinJoints.insert(gm.skinJoints.end(), {0u, 0u, 0u, 0u});
                        gm.skinWeights.insert(gm.skinWeights.end(), {1.0f, 0.0f, 0.0f, 0.0f});
                    }
                }
                remap[i] = it->second;
            }

            // Optional primitive[0].targets[].POSITION morph targets (shared with desktop MorphTag)
            if (pi == 0) {
                if (const JVal* targets = prim.get("targets"); targets && targets->kind == JVal::Kind::Array) {
                    for (const auto& tgt : targets->arr) {
                        const JVal* tp = (tgt.kind == JVal::Kind::Object) ? tgt.get("POSITION") : nullptr;
                        i64 tid = -1;
                        std::vector<f64> deltas;
                        u32 dc = 0;
                        std::string dErr;
                        if (tp && tp->isSafeInt(tid) && readAccessor(tid, "VEC3", false, deltas, dc, dErr) &&
                            deltas.size() == count * 3u) {
                            GltfWebMorphTarget mt{};
                            std::unordered_set<u32> seenVert;
                            for (size_t i = 0; i < count; ++i) {
                                const u32 rv = remap[i];
                                if (rv == 0xFFFFFFFFu || !seenVert.insert(rv).second) continue;
                                const Vec3f d{
                                    static_cast<f32>(deltas[i * 3u + 0u] * options.units),
                                    static_cast<f32>(deltas[i * 3u + 1u] * options.units),
                                    static_cast<f32>(deltas[i * 3u + 2u] * options.units)
                                };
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

            auto emitTri = [&](f64 xf, f64 yf, f64 zf) {
                if (!std::isfinite(xf) || !std::isfinite(yf) || !std::isfinite(zf) ||
                    std::trunc(xf) != xf || std::trunc(yf) != yf || std::trunc(zf) != zf) return;
                const i64 x = static_cast<i64>(xf), y = static_cast<i64>(yf), z = static_cast<i64>(zf);
                if (x < 0 || y < 0 || z < 0 ||
                    static_cast<size_t>(x) >= count || static_cast<size_t>(y) >= count || static_cast<size_t>(z) >= count) return;
                const u32 rx = remap[static_cast<size_t>(x)];
                const u32 ry = remap[static_cast<size_t>(y)];
                const u32 rz = remap[static_cast<size_t>(z)];
                if (rx == 0xFFFFFFFFu || ry == 0xFFFFFFFFu || rz == 0xFFFFFFFFu || rx == ry || ry == rz || rz == rx) return;
                const std::pair<size_t, u32> corners[3] = {
                    {static_cast<size_t>(x), rx}, {static_cast<size_t>(y), ry}, {static_cast<size_t>(z), rz}
                };
                for (const auto& [vi, rvi] : corners) {
                    gm.indices.push_back(rvi);
                    f64 u = (hasTex && std::isfinite(tex[vi * 2u])) ? tex[vi * 2u] : 0.0;
                    f64 t = (hasTex && std::isfinite(tex[vi * 2u + 1u])) ? tex[vi * 2u + 1u] : 0.0;
                    if (hasTx) {
                        const f64 ux = u * txSx, ty = t * txSy;
                        u = txOx + txCos * ux - txSin * ty;
                        t = txOy + txSin * ux + txCos * ty;
                    }
                    uvAccum.push_back(std::isfinite(u) ? static_cast<f32>(u) : 0.0f);
                    uvAccum.push_back(std::isfinite(t) ? static_cast<f32>(t) : 0.0f);
                }
            };

            if (mode == 4) {
                const size_t end = idxArr.size() - (idxArr.size() % 3u);
                for (size_t i = 0; i < end; i += 3) emitTri(idxArr[i], idxArr[i + 1u], idxArr[i + 2u]);
            } else {
                for (size_t i = 2; i < idxArr.size(); ++i) {
                    if (mode == 6) emitTri(idxArr[0], idxArr[i - 1u], idxArr[i]);
                    else if ((i & 1u) != 0u) emitTri(idxArr[i - 1u], idxArr[i - 2u], idxArr[i]);
                    else emitTri(idxArr[i - 2u], idxArr[i - 1u], idxArr[i]);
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
        if (!hasSkin) {
            gm.skinJoints.clear();
            gm.skinWeights.clear();
        }
        const i32 meshIdx = static_cast<i32>(out.meshes.size());
        out.meshes.push_back(std::move(gm));
        builtMesh[static_cast<size_t>(id)] = meshIdx;
        return meshIdx;
    };

    // Nodes & Hierarchy
    const size_t nodeCount = (nodesVal && nodesVal->kind == JVal::Kind::Array) ? nodesVal->arr.size() : 0u;
    std::vector<i32> roots;
    bool hasSceneRoots = false;
    if (const JVal* scenes = doc.get("scenes"); scenes && scenes->kind == JVal::Kind::Array) {
        i64 sceneIdx = 0;
        if (const JVal* sc = doc.get("scene"); sc && sc->isSafeInt(sceneIdx)) {}
        if (sceneIdx >= 0 && static_cast<size_t>(sceneIdx) < scenes->arr.size()) {
            if (const JVal* rn = scenes->arr[static_cast<size_t>(sceneIdx)].get("nodes"); rn && rn->kind == JVal::Kind::Array) {
                hasSceneRoots = true;
                for (const auto& rv : rn->arr) {
                    i64 ri = -1;
                    if (rv.isSafeInt(ri)) roots.push_back(static_cast<i32>(ri));
                }
            }
        }
    }
    if (!hasSceneRoots) {
        std::vector<u8> isChild(nodeCount, 0u);
        for (size_t i = 0; i < nodeCount; ++i) {
            const JVal& n = nodesVal->arr[i];
            if (const JVal* ch = n.get("children"); ch && ch->kind == JVal::Kind::Array) {
                for (const auto& cv : ch->arr) {
                    i64 ci = -1;
                    if (cv.isSafeInt(ci) && ci >= 0 && static_cast<size_t>(ci) < nodeCount) {
                        isChild[static_cast<size_t>(ci)] = 1u;
                    }
                }
            }
        }
        for (size_t i = 0; i < nodeCount; ++i) if (!isChild[i]) roots.push_back(static_cast<i32>(i));
    }

    std::vector<u8> seenNode(nodeCount, 0u);
    struct NodeTask { i32 id; i32 parentObjIdx; };
    std::vector<NodeTask> stack;
    stack.reserve(roots.size() + 64u);
    for (size_t ri = roots.size(); ri-- > 0;) stack.push_back({roots[ri], -1});

    while (!stack.empty()) {
        const NodeTask task = stack.back();
        stack.pop_back();
        const i32 id = task.id;
        const i32 parentObjIdx = task.parentObjIdx;
        if (id < 0 || static_cast<size_t>(id) >= nodeCount || seenNode[static_cast<size_t>(id)]) continue;
        if (out.objects.size() >= 1000000u) break;
        seenNode[static_cast<size_t>(id)] = 1u;
        const JVal& n = nodesVal->arr[static_cast<size_t>(id)];
        if (n.kind != JVal::Kind::Object) continue;
        if (n.get("skin") && std::find(out.report.ignoredFeatures.begin(), out.report.ignoredFeatures.end(), "skin") == out.report.ignoredFeatures.end()) {
            out.report.ignoredFeatures.push_back("skin");
        }

        std::array<f64, 16> matrix = identityMat16();
        f64 rawM[16]{};
        if (readFiniteArray(n.get("matrix"), 16, rawM)) {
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
            const bool ht = readFiniteArray(n.get("translation"), 3, t);
            const bool hr = readFiniteArray(n.get("rotation"), 4, r);
            const bool hs = readFiniteArray(n.get("scale"), 3, s);
            matrix = trsMatrix(ht ? t : nullptr, hr ? r : nullptr, hs ? s : nullptr, options.units);
        }

        const bool singular = !allFinite16(matrix) || std::abs(det3x3(matrix)) < 1e-18;
        i64 meshRef = -1;
        i32 rawMeshIdx = -1;
        if (const JVal* mv = n.get("mesh"); mv && mv->isSafeInt(meshRef)) rawMeshIdx = buildMesh(meshRef);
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
        if (const JVal* nm = n.get("name"); nm && nm->kind == JVal::Kind::String && !nm->s.empty()) {
            objName = nm->s;
        } else if (meshRef >= 0 && static_cast<size_t>(meshRef) < gltfMeshCount) {
            const JVal& mDef = meshesVal->arr[static_cast<size_t>(meshRef)];
            if (const JVal* mn = mDef.get("name"); mn && mn->kind == JVal::Kind::String && !mn->s.empty()) objName = mn->s;
        }
        if (objName.empty()) objName = "Object " + std::to_string(id + 1);

        const i32 thisObjIdx = static_cast<i32>(out.objects.size());
        const JVal* instAttrs = nullptr;
        if (rawMeshIdx >= 0) {
            if (const JVal* ex = n.get("extensions")) {
                if (const JVal* gi = ex->get("EXT_mesh_gpu_instancing")) {
                    instAttrs = gi->get("attributes");
                }
            }
        }

        bool emittedInstances = false;
        if (instAttrs && instAttrs->kind == JVal::Kind::Object) {
            std::vector<f64> tr, ro, sc;
            u32 dummy = 0;
            std::string iErr;
            bool ok = true;
            if (const JVal* v = instAttrs->get("TRANSLATION")) {
                i64 aid = -1;
                if (!v->isSafeInt(aid) || !readAccessor(aid, "VEC3", false, tr, dummy, iErr)) ok = false;
            }
            if (ok && instAttrs->get("ROTATION")) {
                i64 aid = -1;
                if (!instAttrs->get("ROTATION")->isSafeInt(aid) || !readAccessor(aid, "VEC4", false, ro, dummy, iErr)) ok = false;
            }
            if (ok && instAttrs->get("SCALE")) {
                i64 aid = -1;
                if (!instAttrs->get("SCALE")->isSafeInt(aid) || !readAccessor(aid, "VEC3", false, sc, dummy, iErr)) ok = false;
            }
            const size_t cnt = !tr.empty() ? tr.size() / 3u : (!ro.empty() ? ro.size() / 4u : sc.size() / 3u);
            if (ok && cnt > 0) {
                out.objects.push_back({parentObjIdx, objName, packMat12(matrix), -1, id});
                size_t emitted = 0;
                for (size_t k = 0; k < cnt; ++k) {
                    const f64* tp = (k * 3u + 2u < tr.size()) ? &tr[k * 3u] : nullptr;
                    const f64* rp = (k * 4u + 3u < ro.size()) ? &ro[k * 4u] : nullptr;
                    const f64* sp = (k * 3u + 2u < sc.size()) ? &sc[k * 3u] : nullptr;
                    const auto im = trsMatrix(tp, rp, sp, options.units);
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

        if (const JVal* ch = n.get("children"); ch && ch->kind == JVal::Kind::Array) {
            for (size_t ci = ch->arr.size(); ci-- > 0;) {
                i64 cid = -1;
                if (ch->arr[ci].isSafeInt(cid)) stack.push_back({static_cast<i32>(cid), thisObjIdx});
            }
        }
    }

    auto anyObjHasMesh = [&]() {
        for (const auto& o : out.objects) if (o.meshIndex >= 0) return true;
        return false;
    };

    if (!anyObjHasMesh() && nodeCount == 0u && gltfMeshCount > 0u) {
        for (size_t i = 0; i < gltfMeshCount; ++i) {
            const i32 mi = buildMesh(static_cast<i64>(i));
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
    const JVal* skinsVal = doc.get("skins");
    const JVal* animsVal = doc.get("animations");
    const bool hasSkins = skinsVal && skinsVal->kind == JVal::Kind::Array && !skinsVal->arr.empty();
    const bool hasAnims = animsVal && animsVal->kind == JVal::Kind::Array && !animsVal->arr.empty();
    if (hasSkins || hasAnims) {
        out.hasSkeletonData = true;
        out.skeletonData.units = options.units;
        std::vector<i32> nodeParents(nodeCount, -1);
        for (size_t i = 0; i < nodeCount; ++i) {
            const JVal& n = nodesVal->arr[i];
            if (const JVal* ch = n.get("children"); ch && ch->kind == JVal::Kind::Array) {
                for (const auto& cv : ch->arr) {
                    i64 ci = -1;
                    if (cv.isSafeInt(ci) && ci >= 0 && static_cast<size_t>(ci) < nodeCount) {
                        nodeParents[static_cast<size_t>(ci)] = static_cast<i32>(i);
                    }
                }
            }
        }
        out.skeletonData.nodes.reserve(nodeCount);
        for (size_t i = 0; i < nodeCount; ++i) {
            const JVal& n = nodesVal->arr[i];
            GltfSkelNode sn{};
            sn.index = static_cast<i32>(i);
            sn.name = (n.get("name") && n.get("name")->kind == JVal::Kind::String && !n.get("name")->s.empty())
                ? n.get("name")->s : ("Node " + std::to_string(i));
            sn.parent = nodeParents[i];
            if (const JVal* ch = n.get("children"); ch && ch->kind == JVal::Kind::Array) {
                for (const auto& cv : ch->arr) {
                    i64 ci = -1;
                    if (cv.isSafeInt(ci)) sn.children.push_back(static_cast<i32>(ci));
                }
            }
            f64 rawM[16]{};
            if (readFiniteArray(n.get("matrix"), 16, rawM)) {
                sn.hasMatrix = true;
                std::copy(rawM, rawM + 16, sn.matrix.begin());
                sn.matrix[12] *= options.units;
                sn.matrix[13] *= options.units;
                sn.matrix[14] *= options.units;
            }
            f64 t[3]{}, r[4]{}, s[3]{};
            if (readFiniteArray(n.get("translation"), 3, t)) {
                sn.t = {t[0] * options.units, t[1] * options.units, t[2] * options.units};
            }
            if (readFiniteArray(n.get("rotation"), 4, r)) {
                sn.r = {r[0], r[1], r[2], r[3]};
            }
            if (readFiniteArray(n.get("scale"), 3, s)) {
                sn.s = {s[0], s[1], s[2]};
            }
            i64 sk = -1, ms = -1;
            if (const JVal* sv = n.get("skin"); sv && sv->isSafeInt(sk)) sn.skin = static_cast<i32>(sk);
            if (const JVal* mv = n.get("mesh"); mv && mv->isSafeInt(ms)) sn.mesh = static_cast<i32>(ms);
            out.skeletonData.nodes.push_back(std::move(sn));
        }

        if (hasSkins) {
            out.skeletonData.skins.reserve(skinsVal->arr.size());
            for (size_t si = 0; si < skinsVal->arr.size(); ++si) {
                const JVal& sk = skinsVal->arr[si];
                GltfSkelSkin gs{};
                gs.index = static_cast<i32>(si);
                gs.name = (sk.get("name") && sk.get("name")->kind == JVal::Kind::String && !sk.get("name")->s.empty())
                    ? sk.get("name")->s : ("Skin " + std::to_string(si));
                i64 skelRoot = -1;
                if (const JVal* sr = sk.get("skeleton"); sr && sr->isSafeInt(skelRoot)) gs.skeleton = static_cast<i32>(skelRoot);
                if (const JVal* jv = sk.get("joints"); jv && jv->kind == JVal::Kind::Array) {
                    for (const auto& j : jv->arr) {
                        i64 ji = -1;
                        if (j.isSafeInt(ji)) gs.joints.push_back(static_cast<i32>(ji));
                    }
                }
                bool loadedIbms = false;
                if (const JVal* iv = sk.get("inverseBindMatrices")) {
                    i64 iid = -1;
                    std::vector<f64> rawIbm;
                    u32 ic = 0;
                    std::string iErr;
                    if (iv->isSafeInt(iid) && readAccessor(iid, "MAT4", true, rawIbm, ic, iErr) &&
                        rawIbm.size() == gs.joints.size() * 16u) {
                        gs.inverseBindMatrices.resize(gs.joints.size());
                        for (size_t j = 0; j < gs.joints.size(); ++j) {
                            auto& m = gs.inverseBindMatrices[j];
                            std::copy(rawIbm.begin() + static_cast<std::ptrdiff_t>(j * 16u),
                                      rawIbm.begin() + static_cast<std::ptrdiff_t>((j + 1u) * 16u), m.begin());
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
            out.skeletonData.animations.reserve(animsVal->arr.size());
            for (size_t ai = 0; ai < animsVal->arr.size(); ++ai) {
                const JVal& anim = animsVal->arr[ai];
                GltfSkelAnimation ga{};
                ga.index = static_cast<i32>(ai);
                ga.name = (anim.get("name") && anim.get("name")->kind == JVal::Kind::String && !anim.get("name")->s.empty())
                    ? anim.get("name")->s : ("Animation " + std::to_string(ai + 1u));
                if (const JVal* samps = anim.get("samplers"); samps && samps->kind == JVal::Kind::Array) {
                    ga.samplers.resize(samps->arr.size());
                    for (size_t spIdx = 0; spIdx < samps->arr.size(); ++spIdx) {
                        const JVal& sp = samps->arr[spIdx];
                        i64 inId = -1, outId = -1;
                        std::vector<f64> times, vals;
                        u32 tc = 0, vc = 0;
                        std::string aErr;
                        if (sp.get("input") && sp.get("input")->isSafeInt(inId) &&
                            sp.get("output") && sp.get("output")->isSafeInt(outId) &&
                            readAccessor(inId, "SCALAR", false, times, tc, aErr) &&
                            readAccessor(outId, "", true, vals, vc, aErr)) {
                            ga.samplers[spIdx].valid = true;
                            ga.samplers[spIdx].times = std::move(times);
                            ga.samplers[spIdx].values = std::move(vals);
                            ga.samplers[spIdx].comps = vc ? vc : 1u;
                            if (const JVal* itp = sp.get("interpolation"); itp && itp->kind == JVal::Kind::String && !itp->s.empty()) {
                                ga.samplers[spIdx].interpolation = itp->s;
                            }
                            if (!ga.samplers[spIdx].times.empty()) {
                                ga.duration = std::max(ga.duration, ga.samplers[spIdx].times.back());
                            }
                        }
                    }
                }
                if (const JVal* chs = anim.get("channels"); chs && chs->kind == JVal::Kind::Array) {
                    for (const auto& ch : chs->arr) {
                        const JVal* tgt = ch.get("target");
                        i64 nodeId = -1, sampId = -1;
                        if (tgt && tgt->get("node") && tgt->get("node")->isSafeInt(nodeId) &&
                            ch.get("sampler") && ch.get("sampler")->isSafeInt(sampId) &&
                            sampId >= 0 && static_cast<size_t>(sampId) < ga.samplers.size() &&
                            ga.samplers[static_cast<size_t>(sampId)].valid) {
                            const std::string path = (tgt->get("path") && tgt->get("path")->kind == JVal::Kind::String) ? tgt->get("path")->s : std::string{};
                            ga.channels.push_back({static_cast<i32>(nodeId), path, static_cast<i32>(sampId)});
                        }
                    }
                }
                out.skeletonData.animations.push_back(std::move(ga));
            }
        }

        for (size_t i = 0; i < nodeCount; ++i) {
            const JVal& nd = nodesVal->arr[i];
            i64 sk = -1, gmIdx = -1;
            if (nd.get("skin") && nd.get("skin")->isSafeInt(sk) &&
                nd.get("mesh") && nd.get("mesh")->isSafeInt(gmIdx)) {
                const i32 mi = buildMesh(gmIdx);
                if (mi >= 0) {
                    std::string nm;
                    if (nd.get("name") && nd.get("name")->kind == JVal::Kind::String && !nd.get("name")->s.empty()) nm = nd.get("name")->s;
                    else if (!out.meshes[static_cast<size_t>(mi)].name.empty()) nm = out.meshes[static_cast<size_t>(mi)].name;
                    else nm = "Skinned " + std::to_string(i);
                    out.skeletonData.skinnedMeshes.push_back({static_cast<i32>(i), mi, static_cast<i32>(gmIdx), static_cast<i32>(sk), std::move(nm)});
                }
            }
        }
    }

    (void)isGlb;
    return true;
}

} // namespace frame::io
