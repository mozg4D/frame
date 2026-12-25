#include "io/web_io.hpp"

#include "io/dxf_codepages.hpp"

#include <algorithm>
#include <array>
#include <cctype>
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

constexpr f64 kF32MaxD = 3.402823466e38;

inline u16 readU16LE(const u8* p) { u16 v = 0; std::memcpy(&v, p, 2); return v; }
inline i16 readI16LE(const u8* p) { i16 v = 0; std::memcpy(&v, p, 2); return v; }
inline i32 readI32LE(const u8* p) { i32 v = 0; std::memcpy(&v, p, 4); return v; }
inline i64 readI64LE(const u8* p) { i64 v = 0; std::memcpy(&v, p, 8); return v; }
inline f64 readF64LE(const u8* p) { f64 v = 0; std::memcpy(&v, p, 8); return v; }

inline bool isAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

inline char toUpperAscii(char c) {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c;
}

std::string toUpperCopy(std::string_view s) {
    std::string out(s.size(), '\0');
    for (size_t i = 0; i < s.size(); ++i) out[i] = toUpperAscii(s[i]);
    return out;
}

std::string_view trimAscii(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && isAsciiSpace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && isAsciiSpace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

void appendUtf8(std::string& out, u32 cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        appendUtf8(out, 0xFFFDu);
    }
}

std::string decodeUtf8Lossy(std::span<const u8> bytes) {
    std::string out;
    out.reserve(bytes.size());
    size_t i = 0;
    const size_t n = bytes.size();
    while (i < n) {
        const u8 b0 = bytes[i];
        if (b0 < 0x80u) { out.push_back(static_cast<char>(b0)); ++i; continue; }
        if (b0 >= 0xC2u && b0 <= 0xDFu && i + 1 < n && (bytes[i + 1] & 0xC0u) == 0x80u) {
            out.push_back(static_cast<char>(b0));
            out.push_back(static_cast<char>(bytes[i + 1]));
            i += 2;
            continue;
        }
        if (b0 >= 0xE0u && b0 <= 0xEFu && i + 2 < n &&
            (bytes[i + 1] & 0xC0u) == 0x80u && (bytes[i + 2] & 0xC0u) == 0x80u &&
            !(b0 == 0xE0u && bytes[i + 1] < 0xA0u) &&
            !(b0 == 0xEDu && bytes[i + 1] >= 0xA0u)) {
            out.push_back(static_cast<char>(b0));
            out.push_back(static_cast<char>(bytes[i + 1]));
            out.push_back(static_cast<char>(bytes[i + 2]));
            i += 3;
            continue;
        }
        if (b0 >= 0xF0u && b0 <= 0xF4u && i + 3 < n &&
            (bytes[i + 1] & 0xC0u) == 0x80u && (bytes[i + 2] & 0xC0u) == 0x80u &&
            (bytes[i + 3] & 0xC0u) == 0x80u &&
            !(b0 == 0xF0u && bytes[i + 1] < 0x90u) &&
            !(b0 == 0xF4u && bytes[i + 1] > 0x8Fu)) {
            out.push_back(static_cast<char>(b0));
            out.push_back(static_cast<char>(bytes[i + 1]));
            out.push_back(static_cast<char>(bytes[i + 2]));
            out.push_back(static_cast<char>(bytes[i + 3]));
            i += 4;
            continue;
        }
        appendUtf8(out, 0xFFFDu);
        ++i;
    }
    return out;
}

std::string decodeUtf16(std::span<const u8> bytes, bool bigEndian) {
    std::string out;
    out.reserve(bytes.size());
    auto rd16 = [&](size_t off) -> u16 {
        return bigEndian
                   ? static_cast<u16>((static_cast<u16>(bytes[off]) << 8) | bytes[off + 1])
                   : static_cast<u16>((static_cast<u16>(bytes[off + 1]) << 8) | bytes[off]);
    };
    size_t i = 0;
    if (bytes.size() >= 2 && rd16(0) == 0xFEFFu) i = 2;
    while (i + 1 < bytes.size()) {
        const u16 w1 = rd16(i);
        i += 2;
        if (w1 >= 0xD800u && w1 <= 0xDBFFu && i + 1 < bytes.size()) {
            const u16 w2 = rd16(i);
            if (w2 >= 0xDC00u && w2 <= 0xDFFFu) {
                i += 2;
                const u32 cp = 0x10000u + ((static_cast<u32>(w1 - 0xD800u) << 10) | (w2 - 0xDC00u));
                appendUtf8(out, cp);
                continue;
            }
            appendUtf8(out, 0xFFFDu);
            continue;
        }
        if (w1 >= 0xDC00u && w1 <= 0xDFFFu) {
            appendUtf8(out, 0xFFFDu);
            continue;
        }
        appendUtf8(out, w1);
    }
    return out;
}

std::string decodeSingleByte(std::span<const u8> bytes, const uint16_t* table) {
    std::string out;
    out.reserve(bytes.size());
    for (u8 b : bytes) {
        if (b < 0x80u) out.push_back(static_cast<char>(b));
        else appendUtf8(out, table[b - 128u]);
    }
    return out;
}

std::string decodeDxfUnicodeEscapes(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    auto hv = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    size_t i = 0;
    while (i < s.size()) {
        if (i + 6 < s.size() && s[i] == '\\' && (s[i + 1] == 'U' || s[i + 1] == 'u') && s[i + 2] == '+') {
            const int d0 = hv(s[i + 3]), d1 = hv(s[i + 4]), d2 = hv(s[i + 5]), d3 = hv(s[i + 6]);
            if (d0 >= 0 && d1 >= 0 && d2 >= 0 && d3 >= 0) {
                const u32 cp = static_cast<u32>((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
                appendUtf8(out, cp);
                i += 7;
                continue;
            }
        }
        out.push_back(s[i++]);
    }
    return out;
}

enum class DxfTagKind : u8 { String, Binary, Double, Short, Int, Long, Bool };

DxfTagKind dxfTagKind(int c) {
    if ((c >= 310 && c <= 319) || c == 1004) return DxfTagKind::Binary;
    if ((c >= 10 && c <= 59) || (c >= 110 && c <= 149) || (c >= 210 && c <= 239) ||
        (c >= 460 && c <= 469) || (c >= 1010 && c <= 1059)) return DxfTagKind::Double;
    if ((c >= 60 && c <= 79) || (c >= 170 && c <= 179) || (c >= 270 && c <= 289) ||
        (c >= 370 && c <= 389) || (c >= 400 && c <= 409) || (c >= 1060 && c <= 1070)) return DxfTagKind::Short;
    if ((c >= 90 && c <= 99) || (c >= 420 && c <= 429) || (c >= 440 && c <= 459) || c == 1071) return DxfTagKind::Int;
    if (c >= 160 && c <= 169) return DxfTagKind::Long;
    if (c >= 290 && c <= 299) return DxfTagKind::Bool;
    return DxfTagKind::String;
}

bool parseDxfAsciiNumber(std::string_view v, DxfTagKind kind, f64& out) {
    if (v.empty()) return false;
    size_t i = 0;
    const size_t n = v.size();
    if (v[i] == '+' || v[i] == '-') ++i;
    const size_t d1 = i;
    while (i < n && v[i] >= '0' && v[i] <= '9') ++i;
    const bool hasInt = (i > d1);
    bool hasFrac = false;
    if (i < n && v[i] == '.') {
        ++i;
        const size_t d2 = i;
        while (i < n && v[i] >= '0' && v[i] <= '9') ++i;
        hasFrac = (i > d2);
    }
    if (!hasInt && !hasFrac) return false;
    if (i < n && (v[i] == 'e' || v[i] == 'E' || v[i] == 'd' || v[i] == 'D')) {
        ++i;
        if (i < n && (v[i] == '+' || v[i] == '-')) ++i;
        const size_t ed = i;
        while (i < n && v[i] >= '0' && v[i] <= '9') ++i;
        if (i == ed) return false;
    }
    if (i != n) return false;

    std::string buf(v);
    for (char& c : buf) {
        if (c == 'd' || c == 'D') c = 'e';
    }
    char* end = nullptr;
    out = std::strtod(buf.c_str(), &end);
    if (end != buf.c_str() + buf.size() || !std::isfinite(out)) return false;
    if (kind != DxfTagKind::Double && out != std::trunc(out)) return false;
    return true;
}

// Finds header variable in raw ASCII/Latin-1 DXF text (`$KEY \n code \n value`)
std::string scanHeaderVarAscii(std::string_view text, std::string_view varUpper, std::string_view expectedCode) {
    const size_t n = text.size();
    size_t pos = 0;
    while (pos < n) {
        size_t nl = pos;
        while (nl < n && text[nl] != '\n' && text[nl] != '\r') ++nl;
        const std::string_view line = trimAscii(text.substr(pos, nl - pos));
        pos = nl;
        if (pos < n && text[pos] == '\r') ++pos;
        if (pos < n && text[pos] == '\n') ++pos;
        if (toUpperCopy(line) == varUpper) {
            // Next line should be expectedCode, then value
            if (pos >= n) break;
            size_t nl2 = pos;
            while (nl2 < n && text[nl2] != '\n' && text[nl2] != '\r') ++nl2;
            const std::string_view codeLine = trimAscii(text.substr(pos, nl2 - pos));
            pos = nl2;
            if (pos < n && text[pos] == '\r') ++pos;
            if (pos < n && text[pos] == '\n') ++pos;
            if (codeLine == expectedCode && pos < n) {
                size_t nl3 = pos;
                while (nl3 < n && text[nl3] != '\n' && text[nl3] != '\r') ++nl3;
                return std::string(trimAscii(text.substr(pos, nl3 - pos)));
            }
        }
    }
    return {};
}

// Exact port of index.html triangulatePolygon(vertices, polygon)
bool triangulatePolygon3D(const std::vector<f32>& verts, size_t polyCount, std::vector<u32>& outTris) {
    outTris.clear();
    if (polyCount < 3) return false;
    if (polyCount == 3) {
        outTris = {0u, 1u, 2u};
        return true;
    }
    f64 normal[3] = {0.0, 0.0, 0.0};
    for (size_t i = 0; i < polyCount; ++i) {
        const size_t ni = (i + 1) % polyCount;
        const f64 a[3] = {verts[i * 3], verts[i * 3 + 1], verts[i * 3 + 2]};
        const f64 b[3] = {verts[ni * 3], verts[ni * 3 + 1], verts[ni * 3 + 2]};
        for (int k = 0; k < 3; ++k) {
            normal[k] += (a[(k + 1) % 3] - b[(k + 1) % 3]) * (a[(k + 2) % 3] + b[(k + 2) % 3]);
        }
    }
    std::array<int, 3> order = {0, 1, 2};
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return std::abs(normal[a]) > std::abs(normal[b]);
    });

    auto cross2 = [](Vec2d a, Vec2d b, Vec2d c) -> f64 {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };

    for (int drop : order) {
        const int ax0 = (drop == 0) ? 1 : 0;
        const int ax1 = (drop == 2) ? 1 : 2;
        std::vector<Vec2d> xy(polyCount);
        for (size_t i = 0; i < polyCount; ++i) {
            xy[i] = {static_cast<f64>(verts[i * 3 + static_cast<size_t>(ax0)]),
                     static_cast<f64>(verts[i * 3 + static_cast<size_t>(ax1)])};
        }
        f64 signedArea = 0.0;
        for (size_t i = 0; i < polyCount; ++i) {
            const size_t ni = (i + 1) % polyCount;
            signedArea += xy[i].x * xy[ni].y - xy[i].y * xy[ni].x;
        }
        if (signedArea == 0.0) continue;
        const f64 orient = (signedArea > 0.0) ? 1.0 : -1.0;
        std::vector<u32> rem(polyCount);
        for (size_t i = 0; i < polyCount; ++i) rem[i] = static_cast<u32>(i);
        std::vector<u32> tris;
        tris.reserve((polyCount - 2) * 3);
        while (rem.size() > 3) {
            bool clipped = false;
            const size_t m = rem.size();
            for (size_t i = 0; i < m; ++i) {
                const u32 a = rem[(i + m - 1) % m];
                const u32 b = rem[i];
                const u32 c = rem[(i + 1) % m];
                if (cross2(xy[a], xy[b], xy[c]) * orient <= 1e-14) continue;
                bool contains = false;
                for (u32 j : rem) {
                    if (j == a || j == b || j == c) continue;
                    if ((xy[a].x == xy[j].x && xy[a].y == xy[j].y) ||
                        (xy[b].x == xy[j].x && xy[b].y == xy[j].y) ||
                        (xy[c].x == xy[j].x && xy[c].y == xy[j].y)) {
                        continue;
                    }
                    if (cross2(xy[a], xy[b], xy[j]) * orient >= 0.0 &&
                        cross2(xy[b], xy[c], xy[j]) * orient >= 0.0 &&
                        cross2(xy[c], xy[a], xy[j]) * orient >= 0.0) {
                        contains = true;
                        break;
                    }
                }
                if (contains) continue;
                tris.push_back(a);
                tris.push_back(b);
                tris.push_back(c);
                rem.erase(rem.begin() + static_cast<std::ptrdiff_t>(i));
                clipped = true;
                break;
            }
            if (!clipped) break;
        }
        if (rem.size() == 3) {
            tris.push_back(rem[0]);
            tris.push_back(rem[1]);
            tris.push_back(rem[2]);
            outTris = std::move(tris);
            return true;
        }
    }
    return false;
}

using Affine12 = std::array<f64, 12>; // Col-major 3x3 + translation [m0..m8, tx, ty, tz]
constexpr Affine12 kIdent12 = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};

inline Vec3d dxfTransform(const Affine12& m, Vec3d p) {
    return {
        m[0] * p.x + m[3] * p.y + m[6] * p.z + m[9],
        m[1] * p.x + m[4] * p.y + m[7] * p.z + m[10],
        m[2] * p.x + m[5] * p.y + m[8] * p.z + m[11],
    };
}

inline Affine12 dxfMul(const Affine12& a, const Affine12& b) {
    Affine12 out{};
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) {
            out[static_cast<size_t>(j * 3 + i)] =
                a[static_cast<size_t>(i)]     * b[static_cast<size_t>(j * 3 + 0)] +
                a[static_cast<size_t>(i + 3)] * b[static_cast<size_t>(j * 3 + 1)] +
                a[static_cast<size_t>(i + 6)] * b[static_cast<size_t>(j * 3 + 2)];
        }
    }
    const Vec3d t = dxfTransform(a, {b[9], b[10], b[11]});
    out[9] = t.x; out[10] = t.y; out[11] = t.z;
    return out;
}

struct DxfTag {
    int         code = 0;
    std::string str;
    f64         num  = 0.0;
    bool        isNum = false;
};

struct DxfRecord {
    std::string         type;
    std::vector<DxfTag> tags;
};

struct WeldKey {
    u32 x = 0, y = 0, z = 0;
    bool operator==(const WeldKey&) const = default;
};
struct WeldKeyHash {
    size_t operator()(const WeldKey& k) const noexcept {
        u64 h = static_cast<u64>(k.x) * 0x9E3779B185EBCA87ull;
        h ^= static_cast<u64>(k.y) * 0xC2B2AE3D27D4EB4Full;
        h ^= static_cast<u64>(k.z) * 0x165667B19E3779F9ull;
        h ^= h >> 33;
        return static_cast<size_t>(h);
    }
};

inline u32 canonicalF32Bits(f32 v) {
    if (v == 0.0f) v = 0.0f; // Canonicalize -0.0f -> +0.0f (matches JS String(-0) === "0")
    u32 bits = 0;
    std::memcpy(&bits, &v, 4);
    return bits;
}

enum class DxfStatus : u8 { Ok, EntityError, Fatal };

} // namespace

bool parseDxfWeb(std::span<const u8> bytes,
                 ParsedDxfScene& out,
                 std::string* outError) {
    out = ParsedDxfScene{};
    auto bad = [&](const std::string& msg) -> bool {
        if (outError) *outError = "DXF: " + msg;
        return false;
    };
    if (bytes.size() > 256u * 1024u * 1024u) return bad("file exceeds 256 MiB");

    constexpr std::string_view kBinHeader("AutoCAD Binary DXF\r\n\x1a\0", 22);
    const bool binary = bytes.size() >= 22 &&
                        std::memcmp(bytes.data(), kBinHeader.data(), 22) == 0;

    std::string encoding = "windows-1252";
    struct RawBinTag {
        int    code = 0;
        size_t off  = 0;
        size_t len  = 0;
        f64    num  = 0.0;
        bool   isBytes = false;
    };
    std::vector<RawBinTag> binTags;
    std::vector<DxfTag> tags;
    std::string decodedAsciiText;

    if (binary) {
        if (bytes.size() <= 23) return bad("truncated binary tag at 22");
        const bool wide = (bytes[23] == 0);
        size_t at = 22;
        while (at < bytes.size()) {
            const size_t codeWidth = wide ? 2u : 1u;
            if (at + codeWidth > bytes.size()) return bad("truncated binary tag at " + std::to_string(at));
            u32 code = wide ? static_cast<u32>(readU16LE(bytes.data() + at)) : static_cast<u32>(bytes[at]);
            at += codeWidth;
            if (!wide && code == 255u) {
                if (at + 2 > bytes.size()) return bad("truncated binary tag at " + std::to_string(at));
                code = static_cast<u32>(readU16LE(bytes.data() + at));
                at += 2;
            }
            if (code > 1071u) return bad("invalid binary group code");
            const DxfTagKind tk = dxfTagKind(static_cast<int>(code));
            RawBinTag rt{};
            rt.code = static_cast<int>(code);
            if (tk == DxfTagKind::String) {
                const size_t start = at;
                while (at < bytes.size() && bytes[at] != 0) ++at;
                if (at >= bytes.size()) return bad("truncated binary tag at " + std::to_string(at));
                rt.off = start;
                rt.len = at - start;
                rt.isBytes = true;
                ++at; // skip NUL
            } else if (tk == DxfTagKind::Binary) {
                if (at + 1 > bytes.size()) return bad("truncated binary tag at " + std::to_string(at));
                const u8 n = bytes[at++];
                if (at + n > bytes.size()) return bad("truncated binary tag at " + std::to_string(at));
                rt.off = at;
                rt.len = n;
                rt.isBytes = true;
                at += n;
            } else {
                const size_t n = (tk == DxfTagKind::Double || tk == DxfTagKind::Long) ? 8u
                               : (tk == DxfTagKind::Int) ? 4u
                               : (tk == DxfTagKind::Short) ? 2u : 1u;
                if (at + n > bytes.size()) return bad("truncated binary tag at " + std::to_string(at));
                f64 val = 0.0;
                if (tk == DxfTagKind::Double) val = readF64LE(bytes.data() + at);
                else if (tk == DxfTagKind::Short) val = static_cast<f64>(readI16LE(bytes.data() + at));
                else if (tk == DxfTagKind::Int) val = static_cast<f64>(readI32LE(bytes.data() + at));
                else if (tk == DxfTagKind::Long) val = static_cast<f64>(readI64LE(bytes.data() + at));
                else val = static_cast<f64>(bytes[at]);
                at += n;
                if (!std::isfinite(val)) return bad("nonfinite numeric tag");
                rt.num = val;
            }
            binTags.push_back(rt);
            if (binTags.size() > 8000000u) return bad("tag limit");
            if (code == 0u && rt.isBytes && rt.len == 3u && std::memcmp(bytes.data() + rt.off, "EOF", 3) == 0) {
                break;
            }
        }
        for (size_t i = 0; i + 1 < binTags.size(); ++i) {
            if (binTags[i].code == 9 && binTags[i].isBytes && binTags[i + 1].isBytes) {
                const std::string_view key(reinterpret_cast<const char*>(bytes.data() + binTags[i].off), binTags[i].len);
                const std::string_view val(reinterpret_cast<const char*>(bytes.data() + binTags[i + 1].off), binTags[i + 1].len);
                if (key == "$ACADVER") out.report.version.assign(val);
                if (key == "$DWGCODEPAGE") encoding.assign(val);
            }
        }
    } else {
        const bool utf16le = bytes.size() >= 2 && bytes[0] == 0xFFu && bytes[1] == 0xFEu;
        const bool utf16be = bytes.size() >= 2 && bytes[0] == 0xFEu && bytes[1] == 0xFFu;
        std::string scanText;
        if (utf16le || utf16be) {
            encoding = utf16le ? "utf-16le" : "utf-16be";
            decodedAsciiText = decodeUtf16(bytes, utf16be);
            scanText = decodedAsciiText;
        } else {
            // Raw ASCII/single-byte scan for $ACADVER and $DWGCODEPAGE
            scanText.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }
        const std::string ver = scanHeaderVarAscii(scanText, "$ACADVER", "1");
        out.report.version = ver.empty() ? "AC1009" : ver;
        const std::string cp = scanHeaderVarAscii(scanText, "$DWGCODEPAGE", "3");
        if (!cp.empty() && !utf16le && !utf16be) encoding = cp;
    }

    // Normalize codepage name (matching index.html:61697-61712)
    {
        const std::string up = toUpperCopy(encoding);
        if (up == "DOS932" || up == "ANSI_932") encoding = "shift_jis";
        else if (up == "DOS936" || up == "ANSI_936") encoding = "gbk";
        else if (up == "DOS949" || up == "ANSI_949") encoding = "euc-kr";
        else if (up == "DOS950" || up == "ANSI_950") encoding = "big5";
        else if (up == "ANSI_874") encoding = "windows-874";
        else if (up == "DOS437") encoding = "DOS437";
        else if (up.starts_with("ANSI_")) encoding = "windows-" + encoding.substr(5);

        const bool isUtf16 = (encoding == "utf-16le" || encoding == "utf-16be");
        const bool hasUtf8Bom = bytes.size() >= 3 && bytes[0] == 0xEFu && bytes[1] == 0xBBu && bytes[2] == 0xBFu;
        if ((!out.report.version.empty() && out.report.version >= "AC1021" && !isUtf16) || hasUtf8Bom) {
            encoding = "utf-8";
        }
    }

    // Select decoder
    const uint16_t* cpTable = nullptr;
    bool useUtf8 = (encoding == "utf-8");
    const bool useUtf16 = (encoding == "utf-16le" || encoding == "utf-16be");
    if (!useUtf8 && !useUtf16) {
        const std::string up = toUpperCopy(encoding);
        cpTable = dxf_cp::findCodepage(up);
        if (!cpTable) {
            out.report.features["unknownCodepage"] = 1;
            encoding = "windows-1252";
            cpTable = dxf_cp::findCodepage("WINDOWS-1252");
        }
    }
    out.report.encoding = (binary ? "binary/" : "") + encoding;

    auto decodeBytesToUtf8 = [&](std::span<const u8> span) -> std::string {
        if (useUtf8) return decodeUtf8Lossy(span);
        if (useUtf16) return decodeUtf16(span, encoding == "utf-16be");
        return decodeSingleByte(span, cpTable);
    };

    if (binary) {
        tags.reserve(binTags.size());
        for (const auto& rt : binTags) {
            DxfTag t{};
            t.code = rt.code;
            const DxfTagKind tk = dxfTagKind(rt.code);
            if (tk == DxfTagKind::String) {
                t.str = decodeDxfUnicodeEscapes(decodeBytesToUtf8(bytes.subspan(rt.off, rt.len)));
            } else if (tk == DxfTagKind::Binary) {
                // Binary chunk not used for geometry
            } else {
                t.num = rt.num;
                t.isNum = true;
            }
            tags.push_back(std::move(t));
        }
        binTags.clear();
        binTags.shrink_to_fit();
    } else {
        if (!useUtf16) decodedAsciiText = decodeBytesToUtf8(bytes);
        std::string_view sv(decodedAsciiText);
        if (sv.starts_with("\xEF\xBB\xBF")) sv.remove_prefix(3);

        // Split lines on \r\n | \n | \r
        std::vector<std::string_view> lines;
        {
            size_t p = 0;
            const size_t n = sv.size();
            while (p <= n) {
                size_t nl = p;
                while (nl < n && sv[nl] != '\n' && sv[nl] != '\r') ++nl;
                lines.push_back(sv.substr(p, nl - p));
                if (nl >= n) break;
                if (sv[nl] == '\r' && nl + 1 < n && sv[nl + 1] == '\n') p = nl + 2;
                else p = nl + 1;
            }
        }
        size_t at = 0;
        while (at < lines.size()) {
            const std::string_view codeText = trimAscii(lines[at++]);
            if (codeText.empty()) continue;
            int code = 0;
            bool digitsOnly = true;
            for (char c : codeText) {
                if (c < '0' || c > '9') { digitsOnly = false; break; }
                code = code * 10 + (c - '0');
                if (code > 1071) { digitsOnly = false; break; }
            }
            if (!digitsOnly) return bad("invalid group code at line " + std::to_string(at));
            if (code > 1071 || at >= lines.size()) return bad("truncated tag");
            const std::string_view valTrim = trimAscii(lines[at++]);
            const DxfTagKind tk = dxfTagKind(code);
            DxfTag t{};
            t.code = code;
            if (tk != DxfTagKind::String && tk != DxfTagKind::Binary) {
                if (!parseDxfAsciiNumber(valTrim, tk, t.num)) return bad("invalid numeric tag");
                t.isNum = true;
            } else {
                t.str = decodeDxfUnicodeEscapes(valTrim);
            }
            tags.push_back(std::move(t));
            if (tags.size() > 8000000u) return bad("tag limit");
            if (code == 0 && !tags.back().isNum && tags.back().str == "EOF") break;
        }
        decodedAsciiText.clear();
        decodedAsciiText.shrink_to_fit();
    }

    // Partition tags into sections
    std::unordered_map<std::string, std::vector<DxfTag>> sections;
    std::string curSection;
    bool inSection = false;
    std::vector<DxfTag> curTags;
    bool eof = false;
    for (size_t i = 0; i < tags.size(); ++i) {
        const auto& tg = tags[i];
        if (tg.code == 999) continue;
        if (tg.code == 0 && tg.str == "EOF") {
            if (inSection) return bad("unclosed section");
            eof = true;
            break;
        }
        if (tg.code == 0 && tg.str == "SECTION") {
            if (inSection || i + 1 >= tags.size() || tags[i + 1].code != 2) return bad("invalid section");
            curSection = toUpperCopy(tags[++i].str);
            curTags.clear();
            inSection = true;
        } else if (tg.code == 0 && tg.str == "ENDSEC") {
            if (!inSection) return bad("unexpected ENDSEC");
            if (sections.contains(curSection)) return bad("duplicate section");
            sections.emplace(curSection, std::move(curTags));
            curTags.clear();
            inSection = false;
        } else if (inSection) {
            curTags.push_back(tg);
        } else {
            return bad("tag outside section");
        }
    }
    const bool endsWithEndsec = !tags.empty() && tags.back().code == 0 && tags.back().str == "ENDSEC";
    if (inSection || !sections.contains("ENTITIES") || (!eof && !endsWithEndsec)) {
        return bad("missing ENTITIES or section terminator");
    }
    if (!eof) out.report.features["missingEOF"] = 1;

    // HEADER variables
    if (auto it = sections.find("HEADER"); it != sections.end()) {
        const auto& hdr = it->second;
        for (size_t i = 0; i + 1 < hdr.size(); ++i) {
            if (hdr[i].code == 9) {
                if (hdr[i].str == "$ACADVER") out.report.version = hdr[i + 1].str;
                if (hdr[i].str == "$INSUNITS") {
                    out.report.hasUnits = true;
                    out.report.units = static_cast<i32>(hdr[i + 1].num);
                }
            }
        }
    }
    static constexpr f64 kScales[25] = {
        1.0, 25.4, 304.8, 1609344.0, 1.0, 10.0, 1000.0, 1000000.0, 0.0000254, 0.0254, 914.4,
        1e-7, 1e-6, 0.001, 100.0, 10000.0, 100000.0, 1e12, 1.495978707e14, 9.4607304725808e18,
        3.085677581491367e19, 1200000.0 / 3937.0, 100000.0 / 3937.0, 3600000.0 / 3937.0, 6336000000.0 / 3937.0
    };
    if (out.report.hasUnits) {
        if (out.report.units < 0 || out.report.units >= 25) return bad("unknown drawing units");
        out.report.scale = kScales[out.report.units];
    } else {
        out.report.scale = kScales[0];
    }

    // Strip reactors (102 { ... }) and XDATA (>= 1000)
    auto buildRecords = [](const std::vector<DxfTag>& sec) -> std::vector<DxfRecord> {
        std::vector<DxfRecord> recs;
        for (const auto& q : sec) {
            if (q.code == 0) {
                recs.push_back({toUpperCopy(q.str), {}});
            } else if (!recs.empty()) {
                recs.back().tags.push_back(q);
            }
        }
        for (auto& r : recs) {
            std::vector<DxfTag> cleaned;
            cleaned.reserve(r.tags.size());
            int depth = 0;
            for (const auto& q : r.tags) {
                if (q.code >= 1000) continue;
                if (q.code == 102) {
                    if (!q.str.empty() && q.str[0] == '{') ++depth;
                    else if (q.str == "}") depth = std::max(0, depth - 1);
                    continue;
                }
                if (depth == 0) cleaned.push_back(q);
            }
            r.tags = std::move(cleaned);
        }
        return recs;
    };

    auto oneNum = [](const std::vector<DxfTag>& a, int c, f64 def = 0.0) -> f64 {
        for (const auto& q : a) if (q.code == c) return q.num;
        return def;
    };
    auto oneStr = [](const std::vector<DxfTag>& a, int c, std::string_view def = "") -> std::string {
        for (const auto& q : a) if (q.code == c) return q.str;
        return std::string(def);
    };
    auto hasCode = [](const std::vector<DxfTag>& a, int c) -> bool {
        for (const auto& q : a) if (q.code == c) return true;
        return false;
    };
    auto allNums = [](const std::vector<DxfTag>& a, int c) -> std::vector<f64> {
        std::vector<f64> r;
        for (const auto& q : a) if (q.code == c) r.push_back(q.num);
        return r;
    };
    auto ptOf = [&](const std::vector<DxfTag>& a, int c = 10, Vec3d def = {0, 0, 0}) -> Vec3d {
        return {oneNum(a, c, def.x), oneNum(a, c + 10, def.y), oneNum(a, c + 20, def.z)};
    };
    auto pointsOf = [&](const std::vector<DxfTag>& a, int c, std::vector<Vec3d>& pts) -> bool {
        pts.clear();
        const auto xs = allNums(a, c);
        const auto ys = allNums(a, c + 10);
        const auto zs = allNums(a, c + 20);
        if (xs.size() != ys.size() || (!zs.empty() && zs.size() != xs.size())) return false;
        pts.reserve(xs.size());
        for (size_t i = 0; i < xs.size(); ++i) {
            pts.push_back({xs[i], ys[i], zs.empty() ? 0.0 : zs[i]});
        }
        return true;
    };

    // TABLES -> LAYER visibility
    struct LayerInfo {
        std::string name;
        bool        visible = true;
    };
    std::unordered_map<std::string, LayerInfo> layers;
    if (auto it = sections.find("TABLES"); it != sections.end()) {
        for (const auto& r : buildRecords(it->second)) {
            if (r.type == "LAYER") {
                const std::string nm = oneStr(r.tags, 2, "0");
                const f64 col = oneNum(r.tags, 62, 7.0);
                const int fl = static_cast<int>(oneNum(r.tags, 70, 0.0));
                layers[toUpperCopy(nm)] = {nm, col >= 0.0 && (fl & 1) == 0};
            }
        }
    }

    // BLOCKS
    struct DxfBlock {
        Vec3d                  base{};
        std::vector<DxfRecord> records;
        bool                   xref = false;
    };
    std::unordered_map<std::string, DxfBlock> blocks;
    if (auto it = sections.find("BLOCKS"); it != sections.end()) {
        std::string curBlockKey;
        bool inBlock = false;
        for (auto& r : buildRecords(it->second)) {
            if (r.type == "BLOCK") {
                std::string nm = oneStr(r.tags, 2, "");
                if (nm.empty()) nm = oneStr(r.tags, 3, "");
                const std::string key = toUpperCopy(nm);
                if (key.empty() || blocks.contains(key)) return bad("invalid block name");
                DxfBlock blk{};
                blk.base = ptOf(r.tags);
                blk.xref = (static_cast<int>(oneNum(r.tags, 70, 0.0)) & 12) != 0;
                blocks.emplace(key, std::move(blk));
                curBlockKey = key;
                inBlock = true;
            } else if (r.type == "ENDBLK") {
                inBlock = false;
                curBlockKey.clear();
            } else if (inBlock) {
                blocks[curBlockKey].records.push_back(std::move(r));
            }
        }
        if (inBlock) return bad("unclosed block");
    }

    // Vector helpers
    auto norm3 = [](Vec3d a) -> f64 { return std::hypot(a.x, a.y, a.z); };
    auto unit3 = [&](Vec3d a, Vec3d& u) -> bool {
        const f64 n = norm3(a);
        if (n == 0.0 || !std::isfinite(n)) return false;
        u = a * (1.0 / n);
        return true;
    };
    auto mix3 = [](Vec3d a, Vec3d b, f64 t) -> Vec3d {
        return a * (1.0 - t) + b * t;
    };
    auto ocsMatrix = [&](const std::vector<DxfTag>& a, Affine12& outM) -> bool {
        Vec3d z{};
        if (!unit3(ptOf(a, 210, {0, 0, 1}), z)) return false;
        const Vec3d ref = (std::abs(z.x) < 1.0 / 64.0 && std::abs(z.y) < 1.0 / 64.0)
                              ? Vec3d{0.0, 1.0, 0.0}
                              : Vec3d{0.0, 0.0, 1.0};
        Vec3d x{};
        if (!unit3(cross(ref, z), x)) return false;
        const Vec3d y = cross(z, x);
        outM = {x.x, x.y, x.z, y.x, y.y, y.z, z.x, z.y, z.z, 0.0, 0.0, 0.0};
        return true;
    };
    auto axisConvert = [&](Vec3d p, Vec3d& q) -> bool {
        const f64 s = out.report.scale;
        q = {p.x * s, p.z * s, -p.y * s};
        return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) &&
               std::abs(q.x) <= kF32MaxD && std::abs(q.y) <= kF32MaxD && std::abs(q.z) <= kF32MaxD;
    };

    struct Bucket {
        std::string                                     name;
        bool                                            visible = true;
        std::vector<DxfCurvePath>                       paths;
        std::vector<f32>                                vertices;
        std::vector<u32>                                indices;
        std::unordered_map<WeldKey, u32, WeldKeyHash>   weld;
    };
    std::vector<Bucket> buckets;
    std::unordered_map<std::string, size_t> bucketIndex;
    std::string fatalMsg;
    u64 segmentCount = 0;
    u64 triangleCount = 0;

    auto skip = [&](const std::string& type) { out.report.skipped[type]++; };
    auto feature = [&](const std::string& type) { out.report.features[type]++; };

    auto getBucket = [&](const std::string& layerName, bool vis, size_t& outIdx) -> DxfStatus {
        std::string key = layerName;
        key.push_back('\0');
        key.push_back(vis ? '1' : '0');
        if (auto it = bucketIndex.find(key); it != bucketIndex.end()) {
            outIdx = it->second;
            return DxfStatus::Ok;
        }
        if (buckets.size() >= 10000u) {
            fatalMsg = "layer limit";
            return DxfStatus::Fatal;
        }
        outIdx = buckets.size();
        bucketIndex.emplace(std::move(key), outIdx);
        Bucket b{};
        b.name = layerName;
        b.visible = vis;
        buckets.push_back(std::move(b));
        return DxfStatus::Ok;
    };

    auto makeLine = [&](Vec3d a, Vec3d b) -> std::array<Vec3d, 4> {
        return {a, mix3(a, b, 1.0 / 3.0), mix3(a, b, 2.0 / 3.0), b};
    };

    auto makeArc = [&](Vec3d center, Vec3d u, Vec3d v, f64 start, f64 delta,
                       std::vector<std::array<Vec3d, 4>>& outCurves) -> DxfStatus {
        const f64 countD = std::max(1.0, std::ceil(std::abs(delta) / (kPiD * 0.25)));
        if (!std::isfinite(countD) || countD > 10000.0) {
            fatalMsg = "arc limit";
            return DxfStatus::Fatal;
        }
        const int n = static_cast<int>(countD);
        auto pAt = [&](f64 t) -> Vec3d { return center + u * std::cos(t) + v * std::sin(t); };
        auto dAt = [&](f64 t) -> Vec3d { return u * (-std::sin(t)) + v * std::cos(t); };
        for (int i = 0; i < n; ++i) {
            const f64 a = start + delta * static_cast<f64>(i) / static_cast<f64>(n);
            const f64 b = start + delta * static_cast<f64>(i + 1) / static_cast<f64>(n);
            const f64 k = (4.0 / 3.0) * std::tan((b - a) * 0.25);
            const Vec3d pa = pAt(a), pb = pAt(b);
            outCurves.push_back({pa, pa + dAt(a) * k, pb - dAt(b) * k, pb});
        }
        return DxfStatus::Ok;
    };

    auto makePolyline = [&](const std::vector<Vec3d>& pts, const std::vector<f64>& bulges, bool closed,
                            std::vector<std::array<Vec3d, 4>>& outCurves) -> DxfStatus {
        outCurves.clear();
        if (pts.size() < 2) return DxfStatus::Ok;
        const size_t n = closed ? pts.size() : (pts.size() - 1);
        for (size_t i = 0; i < n; ++i) {
            const Vec3d a = pts[i];
            const Vec3d b = pts[(i + 1) % pts.size()];
            const f64 bulge = (i < bulges.size()) ? bulges[i] : 0.0;
            if (norm3(a - b) < 1e-14) continue;
            if (bulge == 0.0) {
                outCurves.push_back(makeLine(a, b));
                continue;
            }
            const f64 dx = b.x - a.x, dy = b.y - a.y;
            const f64 chord = std::hypot(dx, dy);
            if (chord == 0.0) return DxfStatus::EntityError;
            const f64 factor = (1.0 - bulge * bulge) / (4.0 * bulge);
            const Vec3d center{(a.x + b.x) * 0.5 - dy * factor, (a.y + b.y) * 0.5 + dx * factor, a.z};
            const f64 radius = std::hypot(a.x - center.x, a.y - center.y);
            std::vector<std::array<Vec3d, 4>> sub;
            const DxfStatus st = makeArc(center, {radius, 0.0, 0.0}, {0.0, radius, 0.0},
                                         std::atan2(a.y - center.y, a.x - center.x),
                                         4.0 * std::atan(bulge), sub);
            if (st != DxfStatus::Ok) return st;
            if (!sub.empty()) {
                sub.front()[0] = a;
                sub.back()[3]  = b;
                for (auto& c : sub) outCurves.push_back(c);
            }
        }
        return DxfStatus::Ok;
    };

    auto addPath = [&](Bucket& target, const std::vector<std::array<Vec3d, 4>>& curves,
                       const Affine12& m, bool closed) -> DxfStatus {
        if (curves.empty()) return DxfStatus::Ok;
        if (segmentCount + curves.size() > 1000000u) {
            fatalMsg = "curve segment limit";
            return DxfStatus::Fatal;
        }
        segmentCount += curves.size();

        std::vector<std::array<Vec3d, 4>> res(curves.size());
        for (size_t i = 0; i < curves.size(); ++i) {
            for (int k = 0; k < 4; ++k) {
                if (!axisConvert(dxfTransform(m, curves[i][k]), res[i][k])) {
                    return DxfStatus::EntityError;
                }
            }
        }
        auto sameP = [&](Vec3d a, Vec3d b) -> bool {
            return norm3(a - b) <= std::max(1e-6, norm3(a) * 1e-12);
        };
        std::vector<std::vector<std::array<Vec3d, 4>>> runs;
        std::vector<std::array<Vec3d, 4>> run;
        for (auto c : res) {
            if (!run.empty() && !sameP(c[0], run.back()[3])) {
                runs.push_back(std::move(run));
                run.clear();
            }
            if (!run.empty()) c[0] = run.back()[3];
            run.push_back(c);
        }
        if (!run.empty()) runs.push_back(std::move(run));
        if (runs.size() > 1) feature("disconnectedCurveSequences");
        for (auto& r : runs) {
            const bool join = sameP(r.front()[0], r.back()[3]);
            if (join && closed) r.back()[3] = r.front()[0];
            out.report.curves += r.size();
            target.paths.push_back({closed && join, std::move(r)});
            if (closed && !join) feature("openBoundaryPreserved");
        }
        return DxfStatus::Ok;
    };

    auto addFace = [&](Bucket& target, std::vector<Vec3d> p, const Affine12& m) -> DxfStatus {
        while (p.size() > 2 && norm3(p.back() - p.front()) < 1e-12) p.pop_back();
        std::vector<Vec3d> dedup;
        dedup.reserve(p.size());
        for (size_t i = 0; i < p.size(); ++i) {
            if (dedup.empty() || norm3(p[i] - dedup.back()) > 1e-12) dedup.push_back(p[i]);
        }
        if (dedup.size() < 3) return DxfStatus::Ok;
        if (dedup.size() > 10000u) {
            fatalMsg = "polygon size limit";
            return DxfStatus::Fatal;
        }
        std::vector<f32> verts(dedup.size() * 3u);
        for (size_t i = 0; i < dedup.size(); ++i) {
            Vec3d q{};
            if (!axisConvert(dxfTransform(m, dedup[i]), q)) return DxfStatus::EntityError;
            verts[i * 3u + 0u] = static_cast<f32>(q.x);
            verts[i * 3u + 1u] = static_cast<f32>(q.y);
            verts[i * 3u + 2u] = static_cast<f32>(q.z);
        }
        std::vector<u32> ix;
        if (!triangulatePolygon3D(verts, dedup.size(), ix)) return DxfStatus::EntityError;
        triangleCount += ix.size() / 3u;
        if (triangleCount > 5000000u) {
            fatalMsg = "triangle limit";
            return DxfStatus::Fatal;
        }
        std::vector<u32> ids(dedup.size());
        for (size_t i = 0; i < dedup.size(); ++i) {
            const f32 x = verts[i * 3u + 0u], y = verts[i * 3u + 1u], z = verts[i * 3u + 2u];
            const WeldKey wk{canonicalF32Bits(x), canonicalF32Bits(y), canonicalF32Bits(z)};
            auto it = target.weld.find(wk);
            if (it == target.weld.end()) {
                const u32 vid = static_cast<u32>(target.vertices.size() / 3u);
                target.weld.emplace(wk, vid);
                target.vertices.push_back(x);
                target.vertices.push_back(y);
                target.vertices.push_back(z);
                ids[i] = vid;
            } else {
                ids[i] = it->second;
            }
        }
        for (u32 idx : ix) target.indices.push_back(ids[idx]);
        out.report.triangles += ix.size() / 3u;
        return DxfStatus::Ok;
    };

    auto buildNaturalSpline = [&](const std::vector<Vec3d>& pts, const std::vector<DxfTag>& a,
                                  std::vector<std::array<Vec3d, 4>>& outCurves) -> DxfStatus {
        const size_t n = pts.size();
        std::vector<f64> h(n - 1);
        for (size_t i = 0; i + 1 < n; ++i) h[i] = std::max(1e-12, norm3(pts[i + 1] - pts[i]));
        std::vector<f64> lo(n, 0.0), diag(n, 0.0), hi(n, 0.0);
        std::vector<Vec3d> rhs(n, Vec3d{});
        diag[0] = diag[n - 1] = 1.0;
        for (size_t i = 1; i + 1 < n; ++i) {
            lo[i] = h[i - 1];
            diag[i] = 2.0 * (h[i - 1] + h[i]);
            hi[i] = h[i];
            rhs[i] = ((pts[i + 1] - pts[i]) * (1.0 / h[i]) - (pts[i] - pts[i - 1]) * (1.0 / h[i - 1])) * 6.0;
        }
        if (hasCode(a, 12)) {
            Vec3d t0{};
            if (!unit3(ptOf(a, 12), t0)) return DxfStatus::EntityError;
            diag[0] = 2.0 * h[0];
            hi[0] = h[0];
            rhs[0] = ((pts[1] - pts[0]) * (1.0 / h[0]) - t0) * 6.0;
        }
        if (hasCode(a, 13)) {
            Vec3d t1{};
            if (!unit3(ptOf(a, 13), t1)) return DxfStatus::EntityError;
            lo[n - 1] = h[n - 2];
            diag[n - 1] = 2.0 * h[n - 2];
            rhs[n - 1] = (t1 - (pts[n - 1] - pts[n - 2]) * (1.0 / h[n - 2])) * 6.0;
        }
        for (size_t i = 1; i < n; ++i) {
            const f64 q = lo[i] / diag[i - 1];
            diag[i] -= q * hi[i - 1];
            rhs[i] = rhs[i] - rhs[i - 1] * q;
        }
        std::vector<Vec3d> second(n, Vec3d{});
        for (size_t i = n; i > 0; --i) {
            const size_t k = i - 1;
            const Vec3d nextTerm = (k + 1 < n) ? (second[k + 1] * hi[k]) : Vec3d{};
            second[k] = (rhs[k] - nextTerm) * (1.0 / diag[k]);
        }
        outCurves.clear();
        outCurves.reserve(n - 1);
        for (size_t i = 0; i + 1 < n; ++i) {
            const f64 v = h[i];
            const Vec3d delta = (pts[i + 1] - pts[i]) * (1.0 / v);
            const Vec3d d0 = delta - (second[i] * 2.0 + second[i + 1]) * (v / 6.0);
            const Vec3d d1 = delta + (second[i] + second[i + 1] * 2.0) * (v / 6.0);
            outCurves.push_back({pts[i], pts[i] + d0 * (v / 3.0), pts[i + 1] - d1 * (v / 3.0), pts[i + 1]});
        }
        return DxfStatus::Ok;
    };

    auto buildDxfSpline = [&](const std::vector<DxfTag>& a, const Affine12& m,
                              std::vector<std::array<Vec3d, 4>>& outCurves, bool& outClosed) -> DxfStatus {
        outCurves.clear();
        std::vector<Vec3d> p;
        if (!pointsOf(a, 10, p)) return DxfStatus::EntityError;
        std::vector<f64> knots = allNums(a, 40);
        const std::vector<f64> weights = allNums(a, 41);
        f64 degF = oneNum(a, 71, 3.0);
        outClosed = (static_cast<int>(oneNum(a, 70, 0.0)) & 1) != 0;

        if (p.empty()) {
            std::vector<Vec3d> fit;
            if (!pointsOf(a, 11, fit) || fit.size() < 2) return DxfStatus::EntityError;
            feature("fitPointSplineInterpolation");
            outClosed = false;
            return buildNaturalSpline(fit, a, outCurves);
        }

        // Compatibility with minimal control-only Bezier records (no explicit basis codes 71/72/73/74/40/41/11).
        const bool hasExplicitBasis = hasCode(a, 71) || hasCode(a, 72) || hasCode(a, 73) ||
                                      hasCode(a, 74) || !knots.empty() || !weights.empty() || hasCode(a, 11);
        if (!hasExplicitBasis && p.size() >= 2 && p.size() <= 26) {
            degF = static_cast<f64>(p.size() - 1);
            const size_t d = p.size() - 1;
            knots.assign(d + 1, 0.0);
            knots.insert(knots.end(), d + 1, 1.0);
        }

        if (degF != std::trunc(degF) || degF < 1.0 || degF > 25.0) return DxfStatus::EntityError;
        const size_t degree = static_cast<size_t>(degF);
        if (p.size() <= degree || knots.size() != p.size() + degree + 1) return DxfStatus::EntityError;
        if (!weights.empty() && weights.size() != p.size()) return DxfStatus::EntityError;
        for (size_t i = 1; i < knots.size(); ++i) {
            if (knots[i] < knots[i - 1]) return DxfStatus::EntityError;
        }
        for (f64 w : weights) {
            if (w <= 0.0) return DxfStatus::EntityError;
        }
        const f64 startK = knots[degree], endK = knots[p.size()];
        if (!(endK > startK)) return DxfStatus::EntityError;

        struct Hom4 { f64 x, y, z, w; };
        std::vector<Hom4> qBuf(degree + 1);
        auto evalAt = [&](f64 t, size_t span, Vec3d& res) -> bool {
            for (size_t j = 0; j <= degree; ++j) {
                const size_t k = span - degree + j;
                const f64 w = weights.empty() ? 1.0 : weights[k];
                qBuf[j] = {p[k].x * w, p[k].y * w, p[k].z * w, w};
            }
            for (size_t r = 1; r <= degree; ++r) {
                for (size_t j = degree; j >= r; --j) {
                    const size_t k = span - degree + j;
                    const f64 den = knots[k + degree - r + 1] - knots[k];
                    const f64 alpha = (den != 0.0) ? (t - knots[k]) / den : 0.0;
                    const f64 om = 1.0 - alpha;
                    qBuf[j] = {
                        qBuf[j - 1].x * om + qBuf[j].x * alpha,
                        qBuf[j - 1].y * om + qBuf[j].y * alpha,
                        qBuf[j - 1].z * om + qBuf[j].z * alpha,
                        qBuf[j - 1].w * om + qBuf[j].w * alpha,
                    };
                }
            }
            const f64 denom = qBuf[degree].w;
            if (denom == 0.0 || !std::isfinite(denom)) return false;
            const f64 inv = 1.0 / denom;
            res = {qBuf[degree].x * inv, qBuf[degree].y * inv, qBuf[degree].z * inv};
            return true;
        };

        Vec3d bMin{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
        Vec3d bMax{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
        for (const auto& pt : p) {
            Vec3d q{};
            if (!axisConvert(dxfTransform(m, pt), q)) return DxfStatus::EntityError;
            bMin.x = std::min(bMin.x, q.x); bMax.x = std::max(bMax.x, q.x);
            bMin.y = std::min(bMin.y, q.y); bMax.y = std::max(bMax.y, q.y);
            bMin.z = std::min(bMin.z, q.z); bMax.z = std::max(bMax.z, q.z);
        }
        const f64 tolerance = std::max(1e-5, norm3(bMax - bMin) * 1e-7);

        auto fitSpan = [&](auto& self, f64 ta, f64 tb, size_t span, int depth) -> DxfStatus {
            Vec3d p0{}, p3{}, s1{}, s2{};
            if (!evalAt(ta, span, p0) || !evalAt(tb, span, p3) ||
                !evalAt(ta + (tb - ta) / 3.0, span, s1) ||
                !evalAt(ta + 2.0 * (tb - ta) / 3.0, span, s2)) {
                return DxfStatus::EntityError;
            }
            const Vec3d A = s1 * 27.0 - p0 * 8.0 - p3;
            const Vec3d B = s2 * 27.0 - p0 - p3 * 8.0;
            const std::array<Vec3d, 4> c = {p0, (A * 2.0 - B) * (1.0 / 18.0), (B * 2.0 - A) * (1.0 / 18.0), p3};
            f64 err = 0.0;
            for (int i = 1; i < 8; ++i) {
                const f64 t = static_cast<f64>(i) / 8.0;
                const f64 u = 1.0 - t;
                const Vec3d approx = c[0] * (u * u * u) + c[1] * (3.0 * u * u * t) +
                                     c[2] * (3.0 * u * t * t) + c[3] * (t * t * t);
                Vec3d exact{};
                if (!evalAt(ta + (tb - ta) * t, span, exact)) return DxfStatus::EntityError;
                Vec3d qA{}, qE{};
                if (!axisConvert(dxfTransform(m, approx), qA) || !axisConvert(dxfTransform(m, exact), qE)) {
                    return DxfStatus::EntityError;
                }
                err = std::max(err, norm3(qA - qE));
            }
            if (err > tolerance) {
                if (depth >= 20 || outCurves.size() > 100000u) {
                    fatalMsg = "NURBS approximation limit";
                    return DxfStatus::Fatal;
                }
                const f64 mid = (ta + tb) * 0.5;
                const DxfStatus sL = self(self, ta, mid, span, depth + 1);
                if (sL != DxfStatus::Ok) return sL;
                return self(self, mid, tb, span, depth + 1);
            }
            outCurves.push_back(c);
            return DxfStatus::Ok;
        };

        for (size_t span = degree; span < p.size(); ++span) {
            if (knots[span + 1] > knots[span]) {
                const DxfStatus st = fitSpan(fitSpan, knots[span], knots[span + 1], span, 0);
                if (st != DxfStatus::Ok) return st;
            }
        }
        return DxfStatus::Ok;
    };

    auto processHatch = [&](const std::vector<DxfTag>& a, Bucket& target, const Affine12& m) -> DxfStatus {
        size_t at = 0;
        while (at < a.size() && a[at].code != 91) ++at;
        if (at >= a.size()) return DxfStatus::EntityError;
        const i64 count = static_cast<i64>(a[at++].num);
        const f64 elevation = oneNum(a, 30, 0.0);
        Affine12 ocsM{};
        if (!ocsMatrix(a, ocsM)) return DxfStatus::EntityError;
        const Affine12 map = dxfMul(m, ocsM);
        if (count < 0 || count > 100000) {
            fatalMsg = "HATCH loop limit";
            return DxfStatus::Fatal;
        }
        auto take = [&](int c, f64& val) -> bool {
            if (at >= a.size() || a[at].code != c) return false;
            val = a[at++].num;
            return true;
        };
        auto edgePt = [&](int c, Vec3d& outP) -> bool {
            f64 x = 0, y = 0;
            if (!take(c, x) || !take(c + 10, y)) return false;
            outP = {x, y, elevation};
            return true;
        };
        for (i64 loop = 0; loop < count; ++loop) {
            f64 flagsF = 0;
            if (!take(92, flagsF)) return DxfStatus::EntityError;
            const int flags = static_cast<int>(flagsF);
            std::vector<std::array<Vec3d, 4>> curves;
            bool closed = true;
            if ((flags & 2) != 0) {
                f64 hasBulgeF = 0, closedF = 0, nF = 0;
                if (!take(72, hasBulgeF) || !take(73, closedF) || !take(93, nF)) return DxfStatus::EntityError;
                closed = (closedF != 0.0);
                if (nF < 0 || nF > 1000000) { fatalMsg = "HATCH vertex limit"; return DxfStatus::Fatal; }
                const size_t n = static_cast<size_t>(nF);
                std::vector<Vec3d> p;
                std::vector<f64> bulges;
                p.reserve(n);
                bulges.reserve(n);
                for (size_t i = 0; i < n; ++i) {
                    Vec3d pt{};
                    if (!edgePt(10, pt)) return DxfStatus::EntityError;
                    p.push_back(pt);
                    f64 b = 0.0;
                    if (at < a.size() && a[at].code == 42) b = a[at++].num;
                    bulges.push_back(b);
                }
                const DxfStatus st = makePolyline(p, bulges, closed, curves);
                if (st != DxfStatus::Ok) return st;
            } else {
                f64 nF = 0;
                if (!take(93, nF)) return DxfStatus::EntityError;
                if (nF < 0 || nF > 1000000) { fatalMsg = "HATCH edge limit"; return DxfStatus::Fatal; }
                const size_t n = static_cast<size_t>(nF);
                for (size_t i = 0; i < n; ++i) {
                    f64 kindF = 0;
                    if (!take(72, kindF)) return DxfStatus::EntityError;
                    const int kind = static_cast<int>(kindF);
                    if (kind == 1) {
                        Vec3d p0{}, p1{};
                        if (!edgePt(10, p0) || !edgePt(11, p1)) return DxfStatus::EntityError;
                        curves.push_back(makeLine(p0, p1));
                    } else if (kind == 2 || kind == 3) {
                        Vec3d center{};
                        if (!edgePt(10, center)) return DxfStatus::EntityError;
                        Vec3d u{};
                        f64 ratio = 1.0;
                        if (kind == 2) {
                            f64 r = 0;
                            if (!take(40, r)) return DxfStatus::EntityError;
                            u = {r, 0.0, 0.0};
                        } else {
                            Vec3d maj{};
                            if (!edgePt(11, maj) || !take(40, ratio)) return DxfStatus::EntityError;
                            u = {maj.x, maj.y, 0.0};
                        }
                        const Vec3d v{-u.y * ratio, u.x * ratio, 0.0};
                        f64 startDeg = 0, endDeg = 0, ccwF = 0;
                        if (!take(50, startDeg) || !take(51, endDeg) || !take(73, ccwF)) return DxfStatus::EntityError;
                        const bool ccw = (ccwF != 0.0);
                        const f64 startR = startDeg * (kPiD / 180.0);
                        const f64 endR = endDeg * (kPiD / 180.0);
                        auto toParam = [&](f64 x) -> f64 {
                            return (kind == 3) ? std::atan2(std::sin(x) / ratio, std::cos(x)) : x;
                        };
                        const f64 from = toParam(ccw ? startR : (2.0 * kPiD - endR));
                        const f64 to   = toParam(ccw ? endR   : (2.0 * kPiD - startR));
                        f64 delta = std::fmod(std::fmod(to - from, 2.0 * kPiD) + 2.0 * kPiD, 2.0 * kPiD);
                        if (delta == 0.0) delta = 2.0 * kPiD;
                        std::vector<std::array<Vec3d, 4>> sub;
                        const DxfStatus st = makeArc(center, u, v, from, delta, sub);
                        if (st != DxfStatus::Ok) return st;
                        if (!ccw) {
                            std::reverse(sub.begin(), sub.end());
                            for (auto& c : sub) std::reverse(c.begin(), c.end());
                        }
                        for (auto& c : sub) curves.push_back(c);
                    } else if (kind == 4) {
                        f64 degF = 0, ratF = 0, perF = 0, nkF = 0, npF = 0;
                        if (!take(94, degF) || !take(73, ratF) || !take(74, perF) ||
                            !take(95, nkF) || !take(96, npF)) return DxfStatus::EntityError;
                        if (nkF < 0 || npF < 0 || nkF + npF > 1000000) {
                            fatalMsg = "HATCH spline limit";
                            return DxfStatus::Fatal;
                        }
                        const size_t nk = static_cast<size_t>(nkF);
                        const size_t np = static_cast<size_t>(npF);
                        std::vector<DxfTag> s;
                        s.push_back({71, {}, degF, true});
                        for (size_t j = 0; j < nk; ++j) {
                            f64 kv = 0;
                            if (!take(40, kv)) return DxfStatus::EntityError;
                            s.push_back({40, {}, kv, true});
                        }
                        for (size_t j = 0; j < np; ++j) {
                            f64 x = 0, y = 0;
                            if (!take(10, x) || !take(20, y)) return DxfStatus::EntityError;
                            s.push_back({10, {}, x, true});
                            s.push_back({20, {}, y, true});
                            s.push_back({30, {}, elevation, true});
                            if (at < a.size() && a[at].code == 42) s.push_back({41, {}, a[at++].num, true});
                        }
                        if (at < a.size() && a[at].code == 97) {
                            const size_t nf = static_cast<size_t>(a[at++].num);
                            for (size_t j = 0; j < nf; ++j) {
                                Vec3d dummy{};
                                if (!edgePt(11, dummy)) return DxfStatus::EntityError;
                            }
                            for (int tc : {12, 13}) {
                                if (at < a.size() && a[at].code == tc) {
                                    Vec3d dummy{};
                                    if (!edgePt(tc, dummy)) return DxfStatus::EntityError;
                                }
                            }
                        }
                        std::vector<std::array<Vec3d, 4>> sub;
                        bool dummyClosed = false;
                        const DxfStatus st = buildDxfSpline(s, map, sub, dummyClosed);
                        if (st != DxfStatus::Ok) return st;
                        for (auto& c : sub) curves.push_back(c);
                    } else {
                        return DxfStatus::EntityError;
                    }
                }
            }
            if (at < a.size() && a[at].code == 97) {
                const i64 refs = static_cast<i64>(a[at++].num);
                for (i64 r = 0; r < refs; ++r) {
                    if (at >= a.size() || a[at].code != 330) return DxfStatus::EntityError;
                    ++at;
                }
            }
            const DxfStatus pst = addPath(target, curves, map, closed);
            if (pst != DxfStatus::Ok) return pst;
        }
        feature("hatchBoundariesOnly");
        return DxfStatus::Ok;
    };

    std::unordered_set<std::string> trail;
    auto visit = [&](auto& self, const std::vector<DxfRecord>& list, const Affine12& m,
                     const std::string& inherited, bool visible) -> DxfStatus {
        if (list.empty()) {
            if (++out.report.expanded > 2000000u) {
                fatalMsg = "expanded entity limit";
                return DxfStatus::Fatal;
            }
            return DxfStatus::Ok;
        }
        for (size_t i = 0; i < list.size(); ++i) {
            const auto& r = list[i];
            const auto& a = r.tags;
            const std::string& t = r.type;
            if (++out.report.expanded > 2000000u) {
                fatalMsg = "expanded entity limit";
                return DxfStatus::Fatal;
            }
            bool paperSpace = (oneNum(a, 67, 0.0) != 0.0);
            if (!paperSpace) {
                for (const auto& q : a) {
                    if (q.code == 410 && q.str != "Model") { paperSpace = true; break; }
                }
            }
            if (paperSpace) {
                skip("PAPERSPACE");
                continue;
            }
            std::string layer = oneStr(a, 8, "0");
            if (layer == "0") layer = inherited;
            const auto lit = layers.find(toUpperCopy(layer));
            const bool layerVis = (lit != layers.end()) ? lit->second.visible : true;
            const std::string& layerDisplay = (lit != layers.end()) ? lit->second.name : layer;
            const bool shown = visible && (oneNum(a, 60, 0.0) != 1.0) && layerVis;

            size_t bIdx = 0;
            const DxfStatus bst = getBucket(layerDisplay, shown, bIdx);
            if (bst != DxfStatus::Ok) return bst;

            std::vector<const DxfRecord*> polyVerts;
            if (t == "POLYLINE") {
                while (i + 1 < list.size() && list[i + 1].type == "VERTEX") {
                    polyVerts.push_back(&list[++i]);
                }
                if (i + 1 >= list.size() || list[i + 1].type != "SEQEND") {
                    skip("POLYLINE_UNTERMINATED");
                    continue;
                }
                ++i; // consume SEQEND
            }

            DxfStatus est = DxfStatus::Ok;
            if (t == "INSERT" || t == "DIMENSION") {
                const std::string bName = toUpperCopy(oneStr(a, 2, ""));
                const auto bit = blocks.find(bName);
                if (bit == blocks.end() || bit->second.xref) {
                    skip(t + (bit != blocks.end() && bit->second.xref ? "_XREF" : "_MISSING_BLOCK"));
                    continue;
                }
                if (trail.contains(bName) || trail.size() >= 64) {
                    fatalMsg = "cyclic/deep block reference";
                    return DxfStatus::Fatal;
                }
                trail.insert(bName);
                if (t == "INSERT") {
                    const f64 angle = oneNum(a, 50, 0.0) * (kPiD / 180.0);
                    const f64 c = std::cos(angle), s = std::sin(angle);
                    const f64 sx = oneNum(a, 41, 1.0), sy = oneNum(a, 42, 1.0), sz = oneNum(a, 43, 1.0);
                    const f64 colsF = oneNum(a, 70, 1.0), rowsF = oneNum(a, 71, 1.0);
                    if (sx == 0.0 || sy == 0.0 || sz == 0.0 || colsF < 1.0 || rowsF < 1.0 ||
                        colsF != std::trunc(colsF) || rowsF != std::trunc(rowsF) || colsF * rowsF > 100000.0) {
                        est = DxfStatus::EntityError;
                    } else {
                        const int cols = static_cast<int>(colsF);
                        const int rows = static_cast<int>(rowsF);
                        const f64 colSp = oneNum(a, 44, 0.0), rowSp = oneNum(a, 45, 0.0);
                        const Affine12 rotation = {c, s, 0, -s, c, 0, 0, 0, 1, 0, 0, 0};
                        const Affine12 scaleM   = {sx, 0, 0, 0, sy, 0, 0, 0, sz, 0, 0, 0};
                        const Vec3d insertPt = ptOf(a);
                        Affine12 ocsM{};
                        if (!ocsMatrix(a, ocsM)) {
                            est = DxfStatus::EntityError;
                        } else {
                            for (int row = 0; row < rows && est == DxfStatus::Ok; ++row) {
                                for (int col = 0; col < cols && est == DxfStatus::Ok; ++col) {
                                    if (++out.report.expanded > 2000000u) {
                                        fatalMsg = "expanded entity limit";
                                        est = DxfStatus::Fatal;
                                        break;
                                    }
                                    const Vec3d placement = insertPt + dxfTransform(rotation, {col * colSp, row * rowSp, 0.0});
                                    Affine12 basis = dxfMul(rotation, scaleM);
                                    const Vec3d shift = placement - dxfTransform(basis, bit->second.base);
                                    basis[9] = shift.x; basis[10] = shift.y; basis[11] = shift.z;
                                    const Affine12 local = dxfMul(m, dxfMul(ocsM, basis));
                                    est = self(self, bit->second.records, local, layer, shown);
                                }
                            }
                        }
                    }
                } else {
                    est = self(self, bit->second.records, m, layer, shown);
                }
                trail.erase(bName);
                if (est == DxfStatus::Fatal) return DxfStatus::Fatal;
                if (est == DxfStatus::EntityError) skip(t + "_INVALID");
                continue;
            }

            if (t == "LINE") {
                std::vector<std::array<Vec3d, 4>> c = {makeLine(ptOf(a), ptOf(a, 11))};
                est = addPath(buckets[bIdx], c, m, false);
            } else if (t == "CIRCLE" || t == "ARC") {
                const f64 radius = oneNum(a, 40, 0.0);
                if (radius <= 0.0) {
                    skip(t + "_NONPOSITIVE_RADIUS");
                    continue;
                }
                const f64 start = (t == "CIRCLE") ? 0.0 : oneNum(a, 50, 0.0) * (kPiD / 180.0);
                const f64 end   = (t == "CIRCLE") ? (2.0 * kPiD) : oneNum(a, 51, 0.0) * (kPiD / 180.0);
                f64 delta = std::fmod(std::fmod(end - start, 2.0 * kPiD) + 2.0 * kPiD, 2.0 * kPiD);
                if (delta == 0.0) delta = 2.0 * kPiD;
                Affine12 ocsM{};
                if (!ocsMatrix(a, ocsM)) est = DxfStatus::EntityError;
                else {
                    std::vector<std::array<Vec3d, 4>> curves;
                    est = makeArc(ptOf(a), {radius, 0, 0}, {0, radius, 0}, start, delta, curves);
                    if (est == DxfStatus::Ok) est = addPath(buckets[bIdx], curves, dxfMul(m, ocsM), t == "CIRCLE");
                }
            } else if (t == "ELLIPSE") {
                const Vec3d center = ptOf(a), u = ptOf(a, 11);
                Vec3d ext{}, perp{};
                if (!unit3(ptOf(a, 210, {0, 0, 1}), ext) || !unit3(cross(ext, u), perp)) {
                    est = DxfStatus::EntityError;
                } else {
                    const Vec3d v = perp * (norm3(u) * oneNum(a, 40, 1.0));
                    const f64 start = oneNum(a, 41, 0.0);
                    const f64 end   = oneNum(a, 42, 2.0 * kPiD);
                    f64 delta = std::fmod(std::fmod(end - start, 2.0 * kPiD) + 2.0 * kPiD, 2.0 * kPiD);
                    if (delta == 0.0) delta = 2.0 * kPiD;
                    std::vector<std::array<Vec3d, 4>> curves;
                    est = makeArc(center, u, v, start, delta, curves);
                    if (est == DxfStatus::Ok) {
                        est = addPath(buckets[bIdx], curves, m, std::abs(delta - 2.0 * kPiD) < 1e-10);
                    }
                }
            } else if (t == "LWPOLYLINE") {
                std::vector<Vec3d> pts;
                if (!pointsOf(a, 10, pts)) {
                    est = DxfStatus::EntityError;
                } else {
                    const f64 elev = oneNum(a, 38, 0.0);
                    for (auto& q : pts) q.z = elev;
                    std::vector<f64> bulges(pts.size(), 0.0);
                    i64 idx = -1;
                    for (const auto& q : a) {
                        if (q.code == 10) { ++idx; if (idx >= 0 && static_cast<size_t>(idx) < bulges.size()) bulges[static_cast<size_t>(idx)] = 0.0; }
                        else if (q.code == 42 && idx >= 0 && static_cast<size_t>(idx) < bulges.size()) bulges[static_cast<size_t>(idx)] = q.num;
                    }
                    if (hasCode(a, 90) && static_cast<size_t>(oneNum(a, 90, -1.0)) != pts.size()) {
                        est = DxfStatus::EntityError;
                    } else {
                        const bool closed = (static_cast<int>(oneNum(a, 70, 0.0)) & 1) != 0;
                        Affine12 ocsM{};
                        if (!ocsMatrix(a, ocsM)) est = DxfStatus::EntityError;
                        else {
                            std::vector<std::array<Vec3d, 4>> curves;
                            est = makePolyline(pts, bulges, closed, curves);
                            if (est == DxfStatus::Ok) est = addPath(buckets[bIdx], curves, dxfMul(m, ocsM), closed);
                        }
                        if (est == DxfStatus::Ok) {
                            for (const auto& q : a) {
                                if ((q.code == 40 || q.code == 41 || q.code == 43) && q.num != 0.0) {
                                    feature("polylineWidthsAsCenterlines");
                                    break;
                                }
                            }
                        }
                    }
                }
            } else if (t == "POLYLINE") {
                const int flags = static_cast<int>(oneNum(a, 70, 0.0));
                if ((flags & 64) != 0) {
                    std::vector<Vec3d> p;
                    for (const auto* vr : polyVerts) {
                        const int vf = static_cast<int>(oneNum(vr->tags, 70, 0.0));
                        if ((vf & 128) == 0 || (vf & 64) != 0) p.push_back(ptOf(vr->tags));
                    }
                    for (const auto* vr : polyVerts) {
                        const int vf = static_cast<int>(oneNum(vr->tags, 70, 0.0));
                        if ((vf & 128) != 0 && (vf & 64) == 0) {
                            std::vector<Vec3d> facePts;
                            bool okIdx = true;
                            for (int code : {71, 72, 73, 74}) {
                                const i64 rawIdx = static_cast<i64>(std::abs(oneNum(vr->tags, code, 0.0))) - 1;
                                if (rawIdx == -1) continue;
                                if (rawIdx < 0 || static_cast<size_t>(rawIdx) >= p.size()) { okIdx = false; break; }
                                facePts.push_back(p[static_cast<size_t>(rawIdx)]);
                            }
                            if (!okIdx) { est = DxfStatus::EntityError; break; }
                            est = addFace(buckets[bIdx], std::move(facePts), m);
                            if (est != DxfStatus::Ok) break;
                        }
                    }
                } else if ((flags & 16) != 0) {
                    const i64 rows = static_cast<i64>(oneNum(a, 71, 0.0));
                    const i64 cols = static_cast<i64>(oneNum(a, 72, 0.0));
                    if (rows < 2 || cols < 2 || static_cast<size_t>(rows * cols) != polyVerts.size()) {
                        est = DxfStatus::EntityError;
                    } else {
                        std::vector<Vec3d> p;
                        p.reserve(polyVerts.size());
                        for (const auto* vr : polyVerts) p.push_back(ptOf(vr->tags));
                        const i64 xLim = rows - ((flags & 1) ? 0 : 1);
                        const i64 yLim = cols - ((flags & 32) ? 0 : 1);
                        for (i64 x = 0; x < xLim && est == DxfStatus::Ok; ++x) {
                            for (i64 y = 0; y < yLim && est == DxfStatus::Ok; ++y) {
                                const size_t i00 = static_cast<size_t>(x * cols + y);
                                const size_t i10 = static_cast<size_t>(((x + 1) % rows) * cols + y);
                                const size_t i11 = static_cast<size_t>(((x + 1) % rows) * cols + (y + 1) % cols);
                                const size_t i01 = static_cast<size_t>(x * cols + (y + 1) % cols);
                                est = addFace(buckets[bIdx], {p[i00], p[i10], p[i11], p[i01]}, m);
                            }
                        }
                    }
                } else {
                    std::vector<const DxfRecord*> source = polyVerts;
                    if ((flags & 6) != 0) {
                        const int mask = (flags & 4) ? 8 : 1;
                        std::vector<const DxfRecord*> samples;
                        for (const auto* vr : polyVerts) {
                            if ((static_cast<int>(oneNum(vr->tags, 70, 0.0)) & mask) != 0) samples.push_back(vr);
                        }
                        if (samples.size() > 1) {
                            source = std::move(samples);
                            feature("legacyCurveFitSamples");
                        } else {
                            feature("legacyCurveFitAsControlPolygon");
                        }
                    }
                    std::vector<Vec3d> p;
                    std::vector<f64> bulges;
                    p.reserve(source.size());
                    bulges.reserve(source.size());
                    const f64 elev = oneNum(a, 30, 0.0);
                    for (const auto* vr : source) {
                        Vec3d pt = ptOf(vr->tags);
                        if ((flags & 8) == 0) pt.z = elev;
                        p.push_back(pt);
                        bulges.push_back(oneNum(vr->tags, 42, 0.0));
                    }
                    Affine12 xf = m;
                    if ((flags & 8) == 0) {
                        Affine12 ocsM{};
                        if (!ocsMatrix(a, ocsM)) est = DxfStatus::EntityError;
                        else xf = dxfMul(m, ocsM);
                    }
                    if (est == DxfStatus::Ok) {
                        std::vector<std::array<Vec3d, 4>> curves;
                        est = makePolyline(p, bulges, (flags & 1) != 0, curves);
                        if (est == DxfStatus::Ok) est = addPath(buckets[bIdx], curves, xf, (flags & 1) != 0);
                    }
                    if (est == DxfStatus::Ok) {
                        bool hasW = false;
                        for (const auto& q : a) if ((q.code == 40 || q.code == 41) && q.num != 0.0) { hasW = true; break; }
                        if (!hasW) {
                            for (const auto* vr : polyVerts) {
                                for (const auto& q : vr->tags) if ((q.code == 40 || q.code == 41) && q.num != 0.0) { hasW = true; break; }
                                if (hasW) break;
                            }
                        }
                        if (hasW) feature("polylineWidthsAsCenterlines");
                    }
                }
            } else if (t == "SPLINE") {
                std::vector<std::array<Vec3d, 4>> curves;
                bool closed = false;
                est = buildDxfSpline(a, m, curves, closed);
                if (est == DxfStatus::Ok) est = addPath(buckets[bIdx], curves, m, closed);
            } else if (t == "3DFACE" || t == "SOLID" || t == "TRACE") {
                const Vec3d p2 = ptOf(a, 12);
                std::vector<Vec3d> p = {ptOf(a), ptOf(a, 11), p2, ptOf(a, 13, p2)};
                if (t != "3DFACE") std::swap(p[2], p[3]);
                Affine12 xf = m;
                if (t != "3DFACE") {
                    Affine12 ocsM{};
                    if (!ocsMatrix(a, ocsM)) est = DxfStatus::EntityError;
                    else xf = dxfMul(m, ocsM);
                }
                if (est == DxfStatus::Ok) est = addFace(buckets[bIdx], std::move(p), xf);
            } else if (t == "MESH") {
                std::vector<Vec3d> p;
                size_t start = a.size();
                for (size_t k = 0; k < a.size(); ++k) if (a[k].code == 93) { start = k; break; }
                size_t end = a.size();
                if (start < a.size()) {
                    for (size_t k = start + 1; k < a.size(); ++k) if (a[k].code == 94) { end = k; break; }
                }
                std::vector<i64> items;
                if (start < a.size()) {
                    for (size_t k = start + 1; k < end; ++k) {
                        if (a[k].code == 90) items.push_back(static_cast<i64>(a[k].num));
                    }
                }
                if (!pointsOf(a, 10, p) || start >= a.size() ||
                    static_cast<size_t>(oneNum(a, 92, -1.0)) != p.size() ||
                    static_cast<size_t>(a[start].num) != items.size()) {
                    est = DxfStatus::EntityError;
                } else {
                    for (size_t j = 0; j < items.size() && est == DxfStatus::Ok;) {
                        const i64 n = items[j++];
                        if (n < 3 || n > 10000 || j + static_cast<size_t>(n) > items.size()) {
                            est = DxfStatus::EntityError;
                            break;
                        }
                        std::vector<Vec3d> fp;
                        fp.reserve(static_cast<size_t>(n));
                        for (i64 k = 0; k < n; ++k) {
                            const i64 vi = items[j++];
                            if (vi < 0 || static_cast<size_t>(vi) >= p.size()) { est = DxfStatus::EntityError; break; }
                            fp.push_back(p[static_cast<size_t>(vi)]);
                        }
                        if (est == DxfStatus::Ok) est = addFace(buckets[bIdx], std::move(fp), m);
                    }
                    if (est == DxfStatus::Ok && oneNum(a, 91, 0.0) != 0.0) feature("meshControlSurface");
                }
            } else if (t == "HATCH") {
                est = processHatch(a, buckets[bIdx], m);
            } else if (t == "LEADER") {
                std::vector<Vec3d> p;
                if (!pointsOf(a, 10, p)) est = DxfStatus::EntityError;
                else {
                    std::vector<std::array<Vec3d, 4>> curves;
                    est = makePolyline(p, {}, false, curves);
                    if (est == DxfStatus::Ok) {
                        est = addPath(buckets[bIdx], curves, m, false);
                        if (est == DxfStatus::Ok) feature("leaderWithoutArrowhead");
                    }
                }
            } else {
                skip(t);
            }

            if (est == DxfStatus::Fatal) return DxfStatus::Fatal;
            if (est == DxfStatus::EntityError) {
                skip(t + "_INVALID");
            } else if (oneNum(a, 39, 0.0) != 0.0) {
                feature("thicknessAsBaseGeometry");
            }
        }
        return DxfStatus::Ok;
    };

    const auto entities = buildRecords(sections.at("ENTITIES"));
    out.report.entities = entities.size();
    const DxfStatus vst = visit(visit, entities, kIdent12, "0", true);
    if (vst == DxfStatus::Fatal) return bad(fatalMsg.empty() ? "fatal error" : fatalMsg);

    for (auto& b : buckets) {
        if (!b.paths.empty()) {
            DxfItem it{};
            it.name = b.name;
            it.visible = b.visible;
            it.isMesh = false;
            it.paths = std::move(b.paths);
            out.items.push_back(std::move(it));
        }
        if (!b.indices.empty()) {
            DxfItem it{};
            it.name = b.name;
            it.visible = b.visible;
            it.isMesh = true;
            it.vertices = std::move(b.vertices);
            it.indices = std::move(b.indices);
            out.items.push_back(std::move(it));
        }
    }
    if (out.items.empty()) return bad("no supported curves or polygon surfaces");

    bool anyNonTrivialSkip = false;
    for (const auto& [k, _] : out.report.skipped) {
        if (k != "SEQEND" && k != "PAPERSPACE") { anyNonTrivialSkip = true; break; }
    }
    out.report.partial = anyNonTrivialSkip || !out.report.features.empty();
    return true;
}

} // namespace frame::io
