#include "frame_wasm_abi.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#define FRAME_WASM_EXPORT extern "C" EMSCRIPTEN_KEEPALIVE
#else
#define FRAME_WASM_EXPORT extern "C"
#endif

namespace frame::wasm_abi {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;

inline uint32_t ptrToU32(const void* p) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));
}

bool readableRange(const void* ptr, size_t count, size_t width, size_t alignment = 1u) {
    if (!ptr) return count == 0u;
    if (count > std::numeric_limits<size_t>::max() / width) return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
    const size_t bytes = count * width;
    if (alignment > 1u && (start % alignment) != 0u) return false;
#ifdef __EMSCRIPTEN__
    const size_t heapSize = emscripten_get_heap_size();
    return start <= heapSize && bytes <= heapSize - start;
#else
    return bytes <= UINTPTR_MAX - start;
#endif
}

// =============================================================================
// Handle Tables
// =============================================================================

uint32_t gNextAccelHandle = 1u;

struct BlasSlot {
    std::vector<float>    nodes;
    std::vector<float>    triGeom;
    std::vector<uint32_t> triShading;
    WasmBlasHeader        header{};
};

struct TlasSlot {
    std::vector<float>    nodes;
    std::vector<uint32_t> order;
    std::vector<int32_t>  parents;
    std::vector<uint8_t>  childSide;
    std::vector<int32_t>  leafNode;
    std::vector<uint8_t>  leafSide;
    WasmTlasHeader        header{};
};

struct DeleteSlot {
    std::vector<float>    vertices;
    std::vector<uint32_t> indices;
    std::vector<float>    uv;
    std::vector<int32_t>  sourceFaces;
    WasmDeleteResultHeader header{};
};

struct FastPatchWireSlot {
    std::vector<uint32_t> lines;
    std::vector<uint32_t> triWireFlags;
    std::vector<uint32_t> wireMasks;
    std::vector<uint32_t> lineStream;
    std::vector<uint32_t> cageSubEdges;
    WasmFastPatchWireHeader header{};
};

struct ParsedMeshSlot {
    std::vector<float>    vertices;
    std::vector<uint32_t> indices;
    std::vector<float>    uv;
    std::string           metaJson;
    WasmParsedMeshHeader  header{};
};

std::unordered_map<uint32_t, std::unique_ptr<BlasSlot>>          gBlas;
std::unordered_map<uint32_t, std::unique_ptr<TlasSlot>>          gTlas;
std::unordered_map<uint32_t, std::unique_ptr<DeleteSlot>>        gDeletes;
std::unordered_map<uint32_t, std::unique_ptr<FastPatchWireSlot>> gFastPatchWires;
std::unordered_map<uint32_t, std::unique_ptr<ParsedMeshSlot>>    gParsedMeshes;

// =============================================================================
// Fast Open-Addressed 64-bit Hash Table (zero per-entry heap allocations)
// =============================================================================

inline uint64_t mix64(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return k;
}

inline uint64_t packUndirectedEdge(uint32_t a, uint32_t b) {
    const uint32_t lo = a < b ? a : b;
    const uint32_t hi = a < b ? b : a;
    return (static_cast<uint64_t>(lo) << 32) | static_cast<uint64_t>(hi);
}

struct FlatMapU64ToU64 {
    std::vector<uint64_t> keys;
    std::vector<uint64_t> vals;
    std::vector<uint8_t>  used;
    size_t mask = 0;

    explicit FlatMapU64ToU64(size_t expected) {
        size_t cap = 16;
        const size_t target = expected * 2u + 8u;
        while (cap < target) cap <<= 1u;
        keys.assign(cap, 0u);
        vals.assign(cap, 0u);
        used.assign(cap, 0u);
        mask = cap - 1u;
    }

    // Returns true if newly inserted; updates value on overwrite if overwrite==true.
    inline bool insert(uint64_t k, uint64_t v, bool overwrite, uint64_t* existingOut = nullptr) {
        size_t s = static_cast<size_t>(mix64(k)) & mask;
        while (used[s]) {
            if (keys[s] == k) {
                if (existingOut) *existingOut = vals[s];
                if (overwrite) vals[s] = v;
                return false;
            }
            s = (s + 1u) & mask;
        }
        used[s] = 1u;
        keys[s] = k;
        vals[s] = v;
        return true;
    }

    inline bool find(uint64_t k, uint64_t* out = nullptr) const {
        size_t s = static_cast<size_t>(mix64(k)) & mask;
        while (used[s]) {
            if (keys[s] == k) {
                if (out) *out = vals[s];
                return true;
            }
            s = (s + 1u) & mask;
        }
        return false;
    }
};

// =============================================================================
// Path Tracer Helpers: Binned-SAH Child-Pair BVH2 & Float16 / RGBE
// =============================================================================

inline float boxHalfArea(float x0, float y0, float z0, float x1, float y1, float z1) {
    const float dx = x1 - x0, dy = y1 - y0, dz = z1 - z0;
    return dx * dy + dy * dz + dz * dx;
}

inline uint16_t float32ToFloat16Finite(float v) {
    uint32_t x = 0;
    std::memcpy(&x, &v, 4);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = static_cast<int32_t>((x >> 23) & 0xffu) - 112;
    uint32_t mant = x & 0x007fffffu;
    if (exp <= 0) {
        if (exp < -10) return static_cast<uint16_t>(sign);
        mant = (mant | 0x00800000u) >> (1 - exp);
        return static_cast<uint16_t>(sign | ((mant + 0x00001000u) >> 13));
    }
    if (exp == 143) return static_cast<uint16_t>(mant ? (sign | 0x7e00u) : (sign | 0x7c00u));
    if (exp > 30) return static_cast<uint16_t>(sign | 0x7bffu);
    const uint32_t rounded = (static_cast<uint32_t>(exp) << 10) + ((mant + 0x00001000u) >> 13);
    return static_cast<uint16_t>(rounded >= 0x7c00u ? (sign | 0x7bffu) : (sign | rounded));
}

// =============================================================================
// XPBD Spline Physics Helpers (exact Float64 parity with FrameSplinePhysics)
// =============================================================================

inline void polarSO3(double s00, double s10, double s20,
                     double s01, double s11, double s21,
                     double s02, double s12, double s22,
                     double out[9]) {
    double r00 = s00, r10 = s10, r20 = s20;
    double r01 = s01, r11 = s11, r21 = s21;
    double r02 = s02, r12 = s12, r22 = s22;
    const double det = r00 * (r11 * r22 - r12 * r21) -
                       r01 * (r10 * r22 - r12 * r20) +
                       r02 * (r10 * r21 - r11 * r20);
    if (!std::isfinite(det) || std::abs(det) < 1e-12) {
        out[0] = 1; out[1] = 0; out[2] = 0;
        out[3] = 0; out[4] = 1; out[5] = 0;
        out[6] = 0; out[7] = 0; out[8] = 1;
        return;
    }
    if (det < 0.0) {
        r00 = -r00; r10 = -r10; r20 = -r20;
        r01 = -r01; r11 = -r11; r21 = -r21;
        r02 = -r02; r12 = -r12; r22 = -r22;
    }
    for (int it = 0; it < 5; ++it) {
        const double c00 = r11 * r22 - r12 * r21;
        const double c01 = r12 * r20 - r10 * r22;
        const double c02 = r10 * r21 - r11 * r20;
        const double c10 = r02 * r21 - r01 * r22;
        const double c11 = r00 * r22 - r02 * r20;
        const double c12 = r01 * r20 - r00 * r21;
        const double c20 = r01 * r12 - r02 * r11;
        const double c21 = r02 * r10 - r00 * r12;
        const double c22 = r00 * r11 - r01 * r10;
        const double d = r00 * c00 + r01 * c01 + r02 * c02;
        if (!std::isfinite(d) || std::abs(d) < 1e-12) break;
        const double inv = 0.5 / d;
        r00 = 0.5 * r00 + c00 * inv; r01 = 0.5 * r01 + c01 * inv; r02 = 0.5 * r02 + c02 * inv;
        r10 = 0.5 * r10 + c10 * inv; r11 = 0.5 * r11 + c11 * inv; r12 = 0.5 * r12 + c12 * inv;
        r20 = 0.5 * r20 + c20 * inv; r21 = 0.5 * r21 + c21 * inv; r22 = 0.5 * r22 + c22 * inv;
    }
    out[0] = r00; out[1] = r10; out[2] = r20;
    out[3] = r01; out[4] = r11; out[5] = r21;
    out[6] = r02; out[7] = r12; out[8] = r22;
}

inline void vecToVecRot(double ax, double ay, double az,
                        double bx, double by, double bz,
                        double out[9]) {
    const double al = std::sqrt(ax * ax + ay * ay + az * az);
    const double bl = std::sqrt(bx * bx + by * by + bz * bz);
    if (al < 1e-10 || bl < 1e-10) {
        out[0] = 1; out[1] = 0; out[2] = 0;
        out[3] = 0; out[4] = 1; out[5] = 0;
        out[6] = 0; out[7] = 0; out[8] = 1;
        return;
    }
    ax /= al; ay /= al; az /= al;
    bx /= bl; by /= bl; bz /= bl;
    const double vx = ay * bz - az * by;
    const double vy = az * bx - ax * bz;
    const double vz = ax * by - ay * bx;
    const double c = ax * bx + ay * by + az * bz;
    if (c < -0.999999) {
        const double px = std::abs(ax) < 0.9 ? 1.0 : 0.0;
        const double py = std::abs(ax) < 0.9 ? 0.0 : 1.0;
        const double pz = 0.0;
        double kx = ay * pz - az * py;
        double ky = az * px - ax * pz;
        double kz = ax * py - ay * px;
        const double kl = std::sqrt(kx * kx + ky * ky + kz * kz);
        const double inv = kl > 0.0 ? 1.0 / kl : 1.0;
        kx *= inv; ky *= inv; kz *= inv;
        out[0] = 2 * kx * kx - 1; out[1] = 2 * kx * ky;     out[2] = 2 * kx * kz;
        out[3] = 2 * kx * ky;     out[4] = 2 * ky * ky - 1; out[5] = 2 * ky * kz;
        out[6] = 2 * kx * kz;     out[7] = 2 * ky * kz;     out[8] = 2 * kz * kz - 1;
        return;
    }
    const double k = 1.0 / (1.0 + c);
    out[0] = 1.0 - (vy * vy + vz * vz) * k; out[1] = vz + vx * vy * k;             out[2] = -vy + vx * vz * k;
    out[3] = -vz + vx * vy * k;             out[4] = 1.0 - (vx * vx + vz * vz) * k; out[5] = vx + vy * vz * k;
    out[6] = vy + vx * vz * k;              out[7] = -vx + vy * vz * k;             out[8] = 1.0 - (vx * vx + vy * vy) * k;
}

inline void solveDistanceConstraint(double* pos, const double* invMass,
                                    int32_t a, int32_t b, double restLen, double compliance) {
    const double wa = invMass[a];
    const double wb = invMass[b];
    const double wSum = wa + wb;
    if (wSum <= 0.0) return;
    const size_t oa = static_cast<size_t>(a) * 3u;
    const size_t ob = static_cast<size_t>(b) * 3u;
    const double dx = pos[ob] - pos[oa];
    const double dy = pos[ob + 1] - pos[oa + 1];
    const double dz = pos[ob + 2] - pos[oa + 2];
    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1e-12) return;
    const double diff = (dist - restLen) / (dist * (wSum + compliance));
    if (wa > 0.0) {
        const double s = wa * diff;
        pos[oa] += dx * s; pos[oa + 1] += dy * s; pos[oa + 2] += dz * s;
    }
    if (wb > 0.0) {
        const double s = wb * diff;
        pos[ob] -= dx * s; pos[ob + 1] -= dy * s; pos[ob + 2] -= dz * s;
    }
}

// =============================================================================
// Shared Polygon Ear-Clipping Triangulator (exact parity with triangulatePolygon)
// =============================================================================

bool triangulatePolygon3D(const float* verts, const uint32_t* polyIds, size_t polyLen,
                          std::vector<uint32_t>& outLocalTris) {
    outLocalTris.clear();
    if (polyLen < 3u) return false;
    if (polyLen == 3u) {
        outLocalTris.push_back(0u);
        outLocalTris.push_back(1u);
        outLocalTris.push_back(2u);
        return true;
    }

    double normal[3] = {0.0, 0.0, 0.0};
    for (size_t i = 0; i < polyLen; ++i) {
        const size_t ia = static_cast<size_t>(polyIds[i]) * 3u;
        const size_t ib = static_cast<size_t>(polyIds[(i + 1u) % polyLen]) * 3u;
        const double ax = verts[ia], ay = verts[ia + 1], az = verts[ia + 2];
        const double bx = verts[ib], by = verts[ib + 1], bz = verts[ib + 2];
        normal[0] += (ay - by) * (az + bz);
        normal[1] += (az - bz) * (ax + bx);
        normal[2] += (ax - bx) * (ay + by);
    }

    uint32_t drops[3] = {0u, 1u, 2u};
    std::sort(drops, drops + 3, [&](uint32_t a, uint32_t b) {
        return std::abs(normal[a]) > std::abs(normal[b]);
    });

    std::vector<double> px(polyLen), py(polyLen);
    std::vector<uint32_t> rem(polyLen);
    std::vector<uint32_t> out;
    out.reserve((polyLen - 2u) * 3u);

    auto cross2 = [&](uint32_t a, uint32_t b, uint32_t c) -> double {
        return (px[b] - px[a]) * (py[c] - py[a]) - (py[b] - py[a]) * (px[c] - px[a]);
    };

    for (uint32_t drop : drops) {
        const uint32_t ax0 = (drop == 0u) ? 1u : 0u;
        const uint32_t ax1 = (drop == 2u) ? 1u : 2u;
        for (size_t i = 0; i < polyLen; ++i) {
            const size_t base = static_cast<size_t>(polyIds[i]) * 3u;
            px[i] = verts[base + ax0];
            py[i] = verts[base + ax1];
        }
        double area2 = 0.0;
        for (size_t i = 0; i < polyLen; ++i) {
            const size_t j = (i + 1u) % polyLen;
            area2 += px[i] * py[j] - py[i] * px[j];
        }
        const double orient = area2 > 0.0 ? 1.0 : (area2 < 0.0 ? -1.0 : 0.0);
        if (orient == 0.0) continue;

        rem.resize(polyLen);
        for (size_t i = 0; i < polyLen; ++i) rem[i] = static_cast<uint32_t>(i);
        out.clear();

        while (rem.size() > 3u) {
            bool clipped = false;
            const size_t n = rem.size();
            for (size_t i = 0; i < n; ++i) {
                const uint32_t a = rem[(i + n - 1u) % n];
                const uint32_t b = rem[i];
                const uint32_t c = rem[(i + 1u) % n];
                if (cross2(a, b, c) * orient <= 1e-14) continue;
                bool contains = false;
                for (size_t r = 0; r < n; ++r) {
                    const uint32_t j = rem[r];
                    if (j == a || j == b || j == c) continue;
                    if ((px[a] == px[j] && py[a] == py[j]) ||
                        (px[b] == px[j] && py[b] == py[j]) ||
                        (px[c] == px[j] && py[c] == py[j])) continue;
                    if (cross2(a, b, j) * orient >= 0.0 &&
                        cross2(b, c, j) * orient >= 0.0 &&
                        cross2(c, a, j) * orient >= 0.0) {
                        contains = true;
                        break;
                    }
                }
                if (contains) continue;
                out.push_back(a);
                out.push_back(b);
                out.push_back(c);
                rem.erase(rem.begin() + static_cast<ptrdiff_t>(i));
                clipped = true;
                break;
            }
            if (!clipped) break;
        }
        if (rem.size() == 3u) {
            out.push_back(rem[0]);
            out.push_back(rem[1]);
            out.push_back(rem[2]);
            outLocalTris = std::move(out);
            return true;
        }
    }
    return false;
}

// =============================================================================
// Fast ASCII & Binary Parsing Utilities for PLY / VTK / OBJ
// =============================================================================

inline bool parseStrictDouble(const char* ptr, size_t len, double& out) {
    if (len == 0u || len >= 127u) return false;
    // Clinger's exact IEEE-754 binary64 fast path: <=15 decimal digits and 0..15 fractional digits
    // has exact numerator (< 2^53) and exact denominator (10^k exact for k <= 22) -> 0 ULP vs strtod.
    {
        size_t i = 0u;
        bool neg = false;
        if (ptr[0] == '-') { neg = true; i = 1u; }
        if (i < len) {
            uint64_t mant = 0u;
            uint32_t sigDigits = 0u;
            uint32_t fracDigits = 0u;
            bool seenDot = false;
            bool seenDigit = false;
            bool fastOk = true;
            for (; i < len; ++i) {
                const unsigned char c = static_cast<unsigned char>(ptr[i]);
                if (c >= '0' && c <= '9') {
                    seenDigit = true;
                    const uint32_t d = static_cast<uint32_t>(c - '0');
                    if (mant != 0u || d != 0u) {
                        if (++sigDigits > 15u) { fastOk = false; break; }
                        mant = mant * 10u + d;
                    }
                    if (seenDot) {
                        if (++fracDigits > 15u) { fastOk = false; break; }
                    }
                } else if (c == '.' && !seenDot) {
                    seenDot = true;
                } else {
                    fastOk = false;
                    break;
                }
            }
            if (fastOk && seenDigit) {
                static constexpr double kPow10[16] = {
                    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7,
                    1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15
                };
                double v = static_cast<double>(mant);
                if (fracDigits > 0u) v /= kPow10[fracDigits];
                out = neg ? -v : v;
                return true;
            }
        }
    }
    char buf[128];
    std::memcpy(buf, ptr, len);
    buf[len] = '\0';
    char* end = nullptr;
    out = std::strtod(buf, &end);
    return end == buf + len && std::isfinite(out);
}

inline bool parseStrictInt64(const char* ptr, size_t len, int64_t& out) {
    if (len == 0u) return false;
    size_t i = 0;
    bool neg = false;
    if (ptr[0] == '-' || ptr[0] == '+') {
        neg = (ptr[0] == '-');
        i = 1;
        if (i >= len) return false;
    }
    uint64_t acc = 0;
    for (; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(ptr[i]);
        if (c < '0' || c > '9') return false;
        const uint64_t d = static_cast<uint64_t>(c - '0');
        if (acc > (std::numeric_limits<uint64_t>::max() - d) / 10u) return false;
        acc = acc * 10u + d;
    }
    if (neg) {
        if (acc > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ull) return false;
        out = (acc == static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ull)
                  ? std::numeric_limits<int64_t>::min()
                  : -static_cast<int64_t>(acc);
    } else {
        if (acc > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) return false;
        out = static_cast<int64_t>(acc);
    }
    return true;
}

inline uint16_t loadU16(const uint8_t* p, bool le) {
    uint16_t v = 0;
    std::memcpy(&v, p, 2);
    return le ? v : __builtin_bswap16(v);
}

inline uint32_t loadU32(const uint8_t* p, bool le) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return le ? v : __builtin_bswap32(v);
}

inline uint64_t loadU64(const uint8_t* p, bool le) {
    uint64_t v = 0;
    std::memcpy(&v, p, 8);
    return le ? v : __builtin_bswap64(v);
}

inline float loadF32(const uint8_t* p, bool le) {
    const uint32_t u = loadU32(p, le);
    float f = 0.0f;
    std::memcpy(&f, &u, 4);
    return f;
}

inline double loadF64(const uint8_t* p, bool le) {
    const uint64_t u = loadU64(p, le);
    double d = 0.0;
    std::memcpy(&d, &u, 8);
    return d;
}

inline std::string_view trimWS(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && static_cast<unsigned char>(s[a]) <= 32u) ++a;
    while (b > a && static_cast<unsigned char>(s[b - 1u]) <= 32u) --b;
    return s.substr(a, b - a);
}

inline void splitWS(std::string_view s, std::vector<std::string_view>& out) {
    out.clear();
    size_t i = 0, n = s.size();
    while (i < n) {
        while (i < n && static_cast<unsigned char>(s[i]) <= 32u) ++i;
        if (i >= n) break;
        const size_t start = i;
        while (i < n && static_cast<unsigned char>(s[i]) > 32u) ++i;
        out.push_back(s.substr(start, i - start));
    }
}

void appendJsonEscaped(std::string& dst, std::string_view s) {
    dst.push_back('"');
    for (unsigned char c : s) {
        if (c == '"') dst += "\\\"";
        else if (c == '\\') dst += "\\\\";
        else if (c == '\b') dst += "\\b";
        else if (c == '\f') dst += "\\f";
        else if (c == '\n') dst += "\\n";
        else if (c == '\r') dst += "\\r";
        else if (c == '\t') dst += "\\t";
        else if (c < 0x20u) {
            static const char hex[] = "0123456789abcdef";
            dst += "\\u00";
            dst.push_back(hex[(c >> 4) & 0xfu]);
            dst.push_back(hex[c & 0xfu]);
        } else {
            dst.push_back(static_cast<char>(c));
        }
    }
    dst.push_back('"');
}

uint32_t storeParsedMesh(std::unique_ptr<ParsedMeshSlot> slot) {
    WasmParsedMeshHeader& h = slot->header;
    h = WasmParsedMeshHeader{};
    h.vertexCount = static_cast<uint32_t>(slot->vertices.size() / 3u);
    h.triCount    = static_cast<uint32_t>(slot->indices.size() / 3u);
    h.verticesPtr = slot->vertices.empty() ? 0u : ptrToU32(slot->vertices.data());
    h.indicesPtr  = slot->indices.empty() ? 0u : ptrToU32(slot->indices.data());
    h.uvPtr       = slot->uv.empty() ? 0u : ptrToU32(slot->uv.data());
    h.metaJsonPtr = slot->metaJson.empty() ? 0u : ptrToU32(slot->metaJson.data());
    h.metaJsonLen = static_cast<uint32_t>(slot->metaJson.size());
    const uint32_t id = gNextAccelHandle++;
    gParsedMeshes.emplace(id, std::move(slot));
    return id;
}

} // namespace

} // namespace frame::wasm_abi

using namespace frame::wasm_abi;

// =============================================================================
// 1. Path Tracer 2-Level Child-Pair BVH2 BLAS Builder
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_bvh_build_blas(
    const float* posPtr, uint32_t posFloatCount,
    const uint32_t* packedNormalsPtr, uint32_t packedNormalsCount,
    const uint32_t* renderIndicesPtr, uint32_t renderIndicesCount,
    const uint32_t* partMetaPtr, uint32_t partCount) {
    setLastError("");
    if (!readableRange(posPtr, posFloatCount, sizeof(float), alignof(float)) ||
        !readableRange(packedNormalsPtr, packedNormalsCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(renderIndicesPtr, renderIndicesCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(partMetaPtr, static_cast<size_t>(partCount) * 4u, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid BVH BLAS input buffer range");
        return 0u;
    }

    uint64_t totalTris64 = 0;
    for (uint32_t p = 0; p < partCount; ++p) {
        const uint32_t idxOff = partMetaPtr[p * 4u + 1u];
        const uint32_t idxCnt = partMetaPtr[p * 4u + 3u];
        if (idxOff > renderIndicesCount || idxCnt > renderIndicesCount - idxOff) {
            setLastError("BVH BLAS part index range out of bounds");
            return 0u;
        }
        totalTris64 += idxCnt / 3u;
    }
    if (totalTris64 > 100000000ull) {
        setLastError("BVH BLAS triangle count exceeds limit");
        return 0u;
    }
    const uint32_t totalTris = static_cast<uint32_t>(totalTris64);

    auto slot = std::make_unique<BlasSlot>();
    if (totalTris == 0u) {
        slot->nodes.assign(16u, 0.0f);
        slot->triGeom.assign(12u, 0.0f);
        slot->triShading.assign(4u, 0u);
        slot->header.nodeCount = 1u;
        slot->header.triCount = 0u;
        slot->header.isClosed = 0u;
        slot->header.nodesPtr = ptrToU32(slot->nodes.data());
        slot->header.triGeomPtr = ptrToU32(slot->triGeom.data());
        slot->header.triShadingPtr = ptrToU32(slot->triShading.data());
        const uint32_t id = gNextAccelHandle++;
        gBlas.emplace(id, std::move(slot));
        return id;
    }

    const uint32_t vertCount = posFloatCount / 3u;
    std::vector<float> srcV0(static_cast<size_t>(totalTris) * 3u);
    std::vector<float> srcE1(static_cast<size_t>(totalTris) * 3u);
    std::vector<float> srcE2(static_cast<size_t>(totalTris) * 3u);
    std::vector<uint32_t> srcNorm(static_cast<size_t>(totalTris) * 3u);
    std::vector<uint32_t> srcFace(totalTris);
    std::vector<float> bMinX(totalTris), bMinY(totalTris), bMinZ(totalTris);
    std::vector<float> bMaxX(totalTris), bMaxY(totalTris), bMaxZ(totalTris);
    std::vector<float> centX(totalTris), centY(totalTris), centZ(totalTris);
    std::vector<uint32_t> perm(totalTris);

    const float kInf = std::numeric_limits<float>::infinity();
    float gMinX = kInf, gMinY = kInf, gMinZ = kInf;
    float gMaxX = -kInf, gMaxY = -kInf, gMaxZ = -kInf;
    uint32_t edgeSum1 = 0u, edgeSum2 = 0u;
    double signedVol6 = 0.0;
    uint32_t tOut = 0u;

    for (uint32_t p = 0; p < partCount; ++p) {
        const uint32_t packOff  = partMetaPtr[p * 4u + 0u];
        const uint32_t idxOff   = partMetaPtr[p * 4u + 1u];
        const uint32_t faceBase = partMetaPtr[p * 4u + 2u];
        const uint32_t tris     = partMetaPtr[p * 4u + 3u] / 3u;
        if (packOff > packedNormalsCount) {
            setLastError("BVH BLAS packedNormals offset out of bounds");
            return 0u;
        }
        const uint32_t packAvail = packedNormalsCount - packOff;
        const uint32_t* packed = packedNormalsPtr + packOff;
        const uint32_t* indices = renderIndicesPtr + idxOff;

        for (uint32_t f = 0; f < tris; ++f) {
            const uint32_t c = f * 3u;
            const uint32_t a0 = indices[c], a1 = indices[c + 1u], a2 = indices[c + 2u];
            if (a0 * 2u + 1u >= packAvail || a1 * 2u + 1u >= packAvail || a2 * 2u + 1u >= packAvail) {
                setLastError("BVH BLAS render index exceeds packedNormals");
                return 0u;
            }
            const uint32_t lv0 = packed[a0 * 2u], lv1 = packed[a1 * 2u], lv2 = packed[a2 * 2u];
            if (lv0 >= vertCount || lv1 >= vertCount || lv2 >= vertCount) {
                setLastError("BVH BLAS logical vertex index out of bounds");
                return 0u;
            }
            const uint32_t v0 = lv0 * 3u, v1 = lv1 * 3u, v2 = lv2 * 3u;
            const float x0 = posPtr[v0], y0 = posPtr[v0 + 1u], z0 = posPtr[v0 + 2u];
            const float x1 = posPtr[v1], y1 = posPtr[v1 + 1u], z1 = posPtr[v1 + 2u];
            const float x2 = posPtr[v2], y2 = posPtr[v2 + 1u], z2 = posPtr[v2 + 2u];

            const uint32_t triVerts[3] = {lv0, lv1, lv2};
            for (int e = 0; e < 3; ++e) {
                const uint32_t ea = triVerts[e];
                const uint32_t eb = triVerts[(e + 1) % 3];
                const bool fwd = ea < eb;
                const uint32_t lo = fwd ? ea : eb;
                const uint32_t hi = fwd ? eb : ea;
                uint32_t h1 = ((lo ^ 0x9e3779b9u) * 0x85ebca6bu) ^ ((hi ^ 0xc2b2ae35u) * 0x27d4eb2du);
                h1 = (h1 ^ (h1 >> 15)) * 0x2c1b3c6du;
                uint32_t h2 = ((hi ^ 0x517cc1b7u) * 0x1b873593u) ^ ((lo ^ 0x165667b1u) * 0xcc9e2d51u);
                h2 = (h2 ^ (h2 >> 16)) * 0x846ca68bu;
                edgeSum1 += fwd ? h1 : (0u - h1);
                edgeSum2 += fwd ? h2 : (0u - h2);
            }

            const double dx0 = x0, dy0 = y0, dz0 = z0;
            const double dx1 = x1, dy1 = y1, dz1 = z1;
            const double dx2 = x2, dy2 = y2, dz2 = z2;
            signedVol6 += dx0 * (dy1 * dz2 - dz1 * dy2) +
                          dy0 * (dz1 * dx2 - dx1 * dz2) +
                          dz0 * (dx1 * dy2 - dy1 * dx2);

            const size_t o3 = static_cast<size_t>(tOut) * 3u;
            srcV0[o3] = x0; srcV0[o3 + 1u] = y0; srcV0[o3 + 2u] = z0;
            srcE1[o3] = x1 - x0; srcE1[o3 + 1u] = y1 - y0; srcE1[o3 + 2u] = z1 - z0;
            srcE2[o3] = x2 - x0; srcE2[o3 + 1u] = y2 - y0; srcE2[o3 + 2u] = z2 - z0;
            srcNorm[o3]      = packed[a0 * 2u + 1u];
            srcNorm[o3 + 1u] = packed[a1 * 2u + 1u];
            srcNorm[o3 + 2u] = packed[a2 * 2u + 1u];
            srcFace[tOut] = faceBase + f;

            const float mnx = std::min(x0, std::min(x1, x2));
            const float mny = std::min(y0, std::min(y1, y2));
            const float mnz = std::min(z0, std::min(z1, z2));
            const float mxx = std::max(x0, std::max(x1, x2));
            const float mxy = std::max(y0, std::max(y1, y2));
            const float mxz = std::max(z0, std::max(z1, z2));
            bMinX[tOut] = mnx; bMinY[tOut] = mny; bMinZ[tOut] = mnz;
            bMaxX[tOut] = mxx; bMaxY[tOut] = mxy; bMaxZ[tOut] = mxz;
            centX[tOut] = (mnx + mxx) * 0.5f;
            centY[tOut] = (mny + mxy) * 0.5f;
            centZ[tOut] = (mnz + mxz) * 0.5f;
            if (mnx < gMinX) gMinX = mnx; if (mny < gMinY) gMinY = mny; if (mnz < gMinZ) gMinZ = mnz;
            if (mxx > gMaxX) gMaxX = mxx; if (mxy > gMaxY) gMaxY = mxy; if (mxz > gMaxZ) gMaxZ = mxz;
            perm[tOut] = tOut;
            ++tOut;
        }
    }

    constexpr int BINS = 12;
    constexpr uint32_t LEAF_MAX = 4u;
    constexpr float EMPTY_MIN = 1e30f;
    constexpr float EMPTY_MAX = -1e30f;
    constexpr uint32_t EMPTY_CNT = 0xffffffffu;

    int32_t binCount[BINS];
    float binMinX[BINS], binMinY[BINS], binMinZ[BINS];
    float binMaxX[BINS], binMaxY[BINS], binMaxZ[BINS];
    float rightArea[BINS];
    int32_t rightCnt[BINS];

    const size_t maxNodes = std::max<size_t>(1u, static_cast<size_t>(totalTris) * 2u);
    slot->nodes.resize(maxNodes * 16u, 0.0f);
    float* rawNodes = slot->nodes.data();
    auto setWord = [&](size_t idx, uint32_t w) {
        std::memcpy(&rawNodes[idx], &w, 4);
    };

    auto partition = [&](uint32_t start, uint32_t count) -> uint32_t {
        const uint32_t end = start + count;
        float cMinX = kInf, cMinY = kInf, cMinZ = kInf;
        float cMaxX = -kInf, cMaxY = -kInf, cMaxZ = -kInf;
        for (uint32_t i = start; i < end; ++i) {
            const uint32_t id = perm[i];
            const float cx = centX[id], cy = centY[id], cz = centZ[id];
            if (cx < cMinX) cMinX = cx; if (cy < cMinY) cMinY = cy; if (cz < cMinZ) cMinZ = cz;
            if (cx > cMaxX) cMaxX = cx; if (cy > cMaxY) cMaxY = cy; if (cz > cMaxZ) cMaxZ = cz;
        }
        const float ex = cMaxX - cMinX, ey = cMaxY - cMinY, ez = cMaxZ - cMinZ;
        double bestCost = std::numeric_limits<double>::infinity();
        int bestAxis = -1, bestSplit = 0;
        double bestScale = 0.0, bestMin = 0.0;

        for (int axis = 0; axis < 3; ++axis) {
            const double ext = axis == 0 ? ex : (axis == 1 ? ey : ez);
            if (!(ext > 1e-12)) continue;
            const double cMin = axis == 0 ? cMinX : (axis == 1 ? cMinY : cMinZ);
            const double scale = static_cast<double>(BINS) / ext;
            const float* cArr = axis == 0 ? centX.data() : (axis == 1 ? centY.data() : centZ.data());
            for (int b = 0; b < BINS; ++b) {
                binCount[b] = 0;
                binMinX[b] = binMinY[b] = binMinZ[b] = kInf;
                binMaxX[b] = binMaxY[b] = binMaxZ[b] = -kInf;
            }
            for (uint32_t i = start; i < end; ++i) {
                const uint32_t id = perm[i];
                const double bf = (static_cast<double>(cArr[id]) - cMin) * scale;
                int b = std::isfinite(bf) ? static_cast<int>(bf) : 0;
                if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
                binCount[b]++;
                const float x0 = bMinX[id], y0 = bMinY[id], z0 = bMinZ[id];
                const float x1 = bMaxX[id], y1 = bMaxY[id], z1 = bMaxZ[id];
                if (x0 < binMinX[b]) binMinX[b] = x0; if (y0 < binMinY[b]) binMinY[b] = y0; if (z0 < binMinZ[b]) binMinZ[b] = z0;
                if (x1 > binMaxX[b]) binMaxX[b] = x1; if (y1 > binMaxY[b]) binMaxY[b] = y1; if (z1 > binMaxZ[b]) binMaxZ[b] = z1;
            }
            float rMinX = kInf, rMinY = kInf, rMinZ = kInf, rMaxX = -kInf, rMaxY = -kInf, rMaxZ = -kInf;
            int32_t rC = 0;
            for (int b = BINS - 1; b > 0; --b) {
                rC += binCount[b];
                if (binCount[b] > 0) {
                    if (binMinX[b] < rMinX) rMinX = binMinX[b]; if (binMinY[b] < rMinY) rMinY = binMinY[b]; if (binMinZ[b] < rMinZ) rMinZ = binMinZ[b];
                    if (binMaxX[b] > rMaxX) rMaxX = binMaxX[b]; if (binMaxY[b] > rMaxY) rMaxY = binMaxY[b]; if (binMaxZ[b] > rMaxZ) rMaxZ = binMaxZ[b];
                }
                rightCnt[b] = rC;
                rightArea[b] = rC > 0 ? boxHalfArea(rMinX, rMinY, rMinZ, rMaxX, rMaxY, rMaxZ) : 0.0f;
            }
            float lMinX = kInf, lMinY = kInf, lMinZ = kInf, lMaxX = -kInf, lMaxY = -kInf, lMaxZ = -kInf;
            int32_t lC = 0;
            for (int b = 0; b < BINS - 1; ++b) {
                lC += binCount[b];
                if (binCount[b] > 0) {
                    if (binMinX[b] < lMinX) lMinX = binMinX[b]; if (binMinY[b] < lMinY) lMinY = binMinY[b]; if (binMinZ[b] < lMinZ) lMinZ = binMinZ[b];
                    if (binMaxX[b] > lMaxX) lMaxX = binMaxX[b]; if (binMaxY[b] > lMaxY) lMaxY = binMaxY[b]; if (binMaxZ[b] > lMaxZ) lMaxZ = binMaxZ[b];
                }
                const int32_t rc = rightCnt[b + 1];
                if (lC > 0 && rc > 0) {
                    const double cost = static_cast<double>(lC) * boxHalfArea(lMinX, lMinY, lMinZ, lMaxX, lMaxY, lMaxZ) +
                                        static_cast<double>(rc) * rightArea[b + 1];
                    if (cost < bestCost) {
                        bestCost = cost; bestAxis = axis; bestSplit = b + 1; bestScale = scale; bestMin = cMin;
                    }
                }
            }
        }

        uint32_t mid = start + (count >> 1u);
        if (bestAxis >= 0) {
            const float* cArr = bestAxis == 0 ? centX.data() : (bestAxis == 1 ? centY.data() : centZ.data());
            int64_t i = start, j = static_cast<int64_t>(end) - 1;
            while (i <= j) {
                const double bf = (static_cast<double>(cArr[perm[i]]) - bestMin) * bestScale;
                int b = std::isfinite(bf) ? static_cast<int>(bf) : 0;
                if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
                if (b < bestSplit) {
                    ++i;
                } else {
                    std::swap(perm[i], perm[j]);
                    --j;
                }
            }
            if (i > static_cast<int64_t>(start) && i < static_cast<int64_t>(end)) {
                mid = static_cast<uint32_t>(i);
            }
        }
        return mid;
    };

    auto rangeBounds = [&](uint32_t start, uint32_t count, float out[6]) {
        float x0 = kInf, y0 = kInf, z0 = kInf, x1 = -kInf, y1 = -kInf, z1 = -kInf;
        for (uint32_t i = start, end = start + count; i < end; ++i) {
            const uint32_t id = perm[i];
            if (bMinX[id] < x0) x0 = bMinX[id]; if (bMinY[id] < y0) y0 = bMinY[id]; if (bMinZ[id] < z0) z0 = bMinZ[id];
            if (bMaxX[id] > x1) x1 = bMaxX[id]; if (bMaxY[id] > y1) y1 = bMaxY[id]; if (bMaxZ[id] > z1) z1 = bMaxZ[id];
        }
        out[0] = x0; out[1] = y0; out[2] = z0; out[3] = x1; out[4] = y1; out[5] = z1;
    };

    uint32_t nodeCount = 0u;
    if (totalTris <= LEAF_MAX) {
        nodeCount = 1u;
        rawNodes[0] = gMinX; rawNodes[1] = gMinY; rawNodes[2] = gMinZ; setWord(3, 0u);
        rawNodes[4] = gMaxX; rawNodes[5] = gMaxY; rawNodes[6] = gMaxZ; setWord(7, totalTris);
        rawNodes[8] = EMPTY_MIN; rawNodes[9] = EMPTY_MIN; rawNodes[10] = EMPTY_MIN; setWord(11, 0u);
        rawNodes[12] = EMPTY_MAX; rawNodes[13] = EMPTY_MAX; rawNodes[14] = EMPTY_MAX; setWord(15, EMPTY_CNT);
    } else {
        struct StackItem { uint32_t node, start, count, depth; };
        StackItem stack[128];
        int sp = 0;
        nodeCount = 1u;
        stack[sp++] = {0u, 0u, totalTris, 0u};
        while (sp > 0) {
            const StackItem it = stack[--sp];
            const uint32_t mid = partition(it.start, it.count);
            const uint32_t lStart = it.start, lCount = mid - it.start;
            const uint32_t rStart = mid, rCount = it.start + it.count - mid;
            float lb[6], rb[6];
            rangeBounds(lStart, lCount, lb);
            rangeBounds(rStart, rCount, rb);
            const size_t off = static_cast<size_t>(it.node) * 16u;
            rawNodes[off + 0] = lb[0]; rawNodes[off + 1] = lb[1]; rawNodes[off + 2] = lb[2];
            rawNodes[off + 4] = lb[3]; rawNodes[off + 5] = lb[4]; rawNodes[off + 6] = lb[5];
            if (lCount <= LEAF_MAX || it.depth >= 26u) {
                setWord(off + 3, lStart);
                setWord(off + 7, lCount);
            } else {
                const uint32_t child = nodeCount++;
                setWord(off + 3, child);
                setWord(off + 7, 0u);
                stack[sp++] = {child, lStart, lCount, it.depth + 1u};
            }
            rawNodes[off + 8] = rb[0]; rawNodes[off + 9] = rb[1]; rawNodes[off + 10] = rb[2];
            rawNodes[off + 12] = rb[3]; rawNodes[off + 13] = rb[4]; rawNodes[off + 14] = rb[5];
            if (rCount <= LEAF_MAX || it.depth >= 26u) {
                setWord(off + 11, rStart);
                setWord(off + 15, rCount);
            } else {
                const uint32_t child = nodeCount++;
                setWord(off + 11, child);
                setWord(off + 15, 0u);
                stack[sp++] = {child, rStart, rCount, it.depth + 1u};
            }
        }
    }
    slot->nodes.resize(static_cast<size_t>(nodeCount) * 16u);

    slot->triGeom.resize(static_cast<size_t>(totalTris) * 12u, 0.0f);
    slot->triShading.resize(static_cast<size_t>(totalTris) * 4u, 0u);
    float* tg = slot->triGeom.data();
    uint32_t* ts = slot->triShading.data();
    for (uint32_t i = 0; i < totalTris; ++i) {
        const uint32_t id = perm[i];
        const size_t s3 = static_cast<size_t>(id) * 3u;
        const size_t g = static_cast<size_t>(i) * 12u;
        const size_t sh = static_cast<size_t>(i) * 4u;
        const uint32_t face = srcFace[id];
        tg[g + 0] = srcV0[s3];     tg[g + 1] = srcV0[s3 + 1u]; tg[g + 2] = srcV0[s3 + 2u];
        std::memcpy(&tg[g + 3], &face, 4);
        tg[g + 4] = srcE1[s3];     tg[g + 5] = srcE1[s3 + 1u]; tg[g + 6] = srcE1[s3 + 2u]; tg[g + 7] = 0.0f;
        tg[g + 8] = srcE2[s3];     tg[g + 9] = srcE2[s3 + 1u]; tg[g + 10] = srcE2[s3 + 2u]; tg[g + 11] = 0.0f;
        ts[sh + 0] = srcNorm[s3];  ts[sh + 1] = srcNorm[s3 + 1u]; ts[sh + 2] = srcNorm[s3 + 2u]; ts[sh + 3] = face;
    }

    WasmBlasHeader& h = slot->header;
    h.nodeCount = nodeCount;
    h.triCount = totalTris;
    h.isClosed = (totalTris >= 4u && edgeSum1 == 0u && edgeSum2 == 0u && std::abs(signedVol6) > 1e-6) ? 1u : 0u;
    h.nodesPtr = ptrToU32(slot->nodes.data());
    h.triGeomPtr = ptrToU32(slot->triGeom.data());
    h.triShadingPtr = ptrToU32(slot->triShading.data());
    h.boundsMin[0] = gMinX; h.boundsMin[1] = gMinY; h.boundsMin[2] = gMinZ;
    h.boundsMax[0] = gMaxX; h.boundsMax[1] = gMaxY; h.boundsMax[2] = gMaxZ;

    const uint32_t handle = gNextAccelHandle++;
    gBlas.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmBlasHeader* frame_wasm_bvh_blas_header(uint32_t handle) {
    auto it = gBlas.find(handle);
    return it != gBlas.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_bvh_blas_free(uint32_t handle) {
    gBlas.erase(handle);
}

// =============================================================================
// 2. Path Tracer 2-Level Child-Pair BVH2 TLAS Builder
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_bvh_build_tlas(
    const float* minX, const float* minY, const float* minZ,
    const float* maxX, const float* maxY, const float* maxZ,
    uint32_t count) {
    setLastError("");
    if (count > 0u && (!minX || !minY || !minZ || !maxX || !maxY || !maxZ ||
                       !readableRange(minX, count, sizeof(float), alignof(float)) ||
                       !readableRange(minY, count, sizeof(float), alignof(float)) ||
                       !readableRange(minZ, count, sizeof(float), alignof(float)) ||
                       !readableRange(maxX, count, sizeof(float), alignof(float)) ||
                       !readableRange(maxY, count, sizeof(float), alignof(float)) ||
                       !readableRange(maxZ, count, sizeof(float), alignof(float)))) {
        setLastError("Invalid BVH TLAS input bounds range");
        return 0u;
    }

    auto slot = std::make_unique<TlasSlot>();
    if (count == 0u) {
        slot->nodes.assign(16u, 0.0f);
        slot->parents.assign(1u, -1);
        slot->childSide.assign(1u, 0u);
        WasmTlasHeader& h = slot->header;
        h.nodeCount = 1u;
        h.count = 0u;
        h.nodesPtr = ptrToU32(slot->nodes.data());
        h.parentsPtr = ptrToU32(slot->parents.data());
        h.childSidePtr = ptrToU32(slot->childSide.data());
        const uint32_t id = gNextAccelHandle++;
        gTlas.emplace(id, std::move(slot));
        return id;
    }

    slot->order.resize(count);
    std::vector<float> cx(count), cy(count), cz(count);
    for (uint32_t i = 0; i < count; ++i) {
        slot->order[i] = i;
        cx[i] = (minX[i] + maxX[i]) * 0.5f;
        cy[i] = (minY[i] + maxY[i]) * 0.5f;
        cz[i] = (minZ[i] + maxZ[i]) * 0.5f;
    }
    uint32_t* perm = slot->order.data();

    constexpr int BINS = 12;
    const float kInf = std::numeric_limits<float>::infinity();
    int32_t binCount[BINS];
    float binMinX[BINS], binMinY[BINS], binMinZ[BINS];
    float binMaxX[BINS], binMaxY[BINS], binMaxZ[BINS];
    float rightArea[BINS];
    int32_t rightCnt[BINS];

    const size_t maxNodes = std::max<size_t>(1u, static_cast<size_t>(count) * 2u);
    slot->nodes.assign(maxNodes * 16u, 0.0f);
    slot->parents.assign(maxNodes, -1);
    slot->childSide.assign(maxNodes, 0u);
    slot->leafNode.assign(count, 0);
    slot->leafSide.assign(count, 0u);
    float* nodes = slot->nodes.data();
    auto setWord = [&](size_t idx, uint32_t w) { std::memcpy(&nodes[idx], &w, 4); };

    auto rangeBox = [&](uint32_t s, uint32_t c, float out[6]) {
        float x0 = kInf, y0 = kInf, z0 = kInf, x1 = -kInf, y1 = -kInf, z1 = -kInf;
        for (uint32_t i = s, e = s + c; i < e; ++i) {
            const uint32_t id = perm[i];
            if (minX[id] < x0) x0 = minX[id]; if (minY[id] < y0) y0 = minY[id]; if (minZ[id] < z0) z0 = minZ[id];
            if (maxX[id] > x1) x1 = maxX[id]; if (maxY[id] > y1) y1 = maxY[id]; if (maxZ[id] > z1) z1 = maxZ[id];
        }
        out[0] = x0; out[1] = y0; out[2] = z0; out[3] = x1; out[4] = y1; out[5] = z1;
    };

    uint32_t nodeCount = 1u;
    if (count == 1u) {
        nodes[0] = minX[0]; nodes[1] = minY[0]; nodes[2] = minZ[0]; setWord(3, 0u);
        nodes[4] = maxX[0]; nodes[5] = maxY[0]; nodes[6] = maxZ[0]; setWord(7, 1u);
        nodes[8] = 1e30f; nodes[9] = 1e30f; nodes[10] = 1e30f; setWord(11, 0u);
        nodes[12] = -1e30f; nodes[13] = -1e30f; nodes[14] = -1e30f; setWord(15, 0xffffffffu);
        slot->leafNode[0] = 0;
        slot->leafSide[0] = 0u;
    } else {
        struct StackItem { uint32_t node, start, cnt, dep; };
        StackItem stack[96];
        int sp = 0;
        stack[sp++] = {0u, 0u, count, 0u};
        while (sp > 0) {
            const StackItem it = stack[--sp];
            const uint32_t end = it.start + it.cnt;
            float cMinX = kInf, cMinY = kInf, cMinZ = kInf, cMaxX = -kInf, cMaxY = -kInf, cMaxZ = -kInf;
            for (uint32_t i = it.start; i < end; ++i) {
                const uint32_t id = perm[i];
                if (cx[id] < cMinX) cMinX = cx[id]; if (cy[id] < cMinY) cMinY = cy[id]; if (cz[id] < cMinZ) cMinZ = cz[id];
                if (cx[id] > cMaxX) cMaxX = cx[id]; if (cy[id] > cMaxY) cMaxY = cy[id]; if (cz[id] > cMaxZ) cMaxZ = cz[id];
            }
            double bestCost = std::numeric_limits<double>::infinity();
            int bestAxis = -1, bestSplit = 0;
            double bestScale = 0.0, bestMin = 0.0;
            const float ex = cMaxX - cMinX, ey = cMaxY - cMinY, ez = cMaxZ - cMinZ;
            for (int axis = 0; axis < 3; ++axis) {
                const double ext = axis == 0 ? ex : (axis == 1 ? ey : ez);
                if (!(ext > 1e-12)) continue;
                const double cMin = axis == 0 ? cMinX : (axis == 1 ? cMinY : cMinZ);
                const double scale = static_cast<double>(BINS) / ext;
                const float* cArr = axis == 0 ? cx.data() : (axis == 1 ? cy.data() : cz.data());
                for (int b = 0; b < BINS; ++b) {
                    binCount[b] = 0;
                    binMinX[b] = binMinY[b] = binMinZ[b] = kInf;
                    binMaxX[b] = binMaxY[b] = binMaxZ[b] = -kInf;
                }
                for (uint32_t i = it.start; i < end; ++i) {
                    const uint32_t id = perm[i];
                    const double bf = (static_cast<double>(cArr[id]) - cMin) * scale;
                    int b = std::isfinite(bf) ? static_cast<int>(bf) : 0;
                    if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
                    binCount[b]++;
                    if (minX[id] < binMinX[b]) binMinX[b] = minX[id]; if (minY[id] < binMinY[b]) binMinY[b] = minY[id]; if (minZ[id] < binMinZ[b]) binMinZ[b] = minZ[id];
                    if (maxX[id] > binMaxX[b]) binMaxX[b] = maxX[id]; if (maxY[id] > binMaxY[b]) binMaxY[b] = maxY[id]; if (maxZ[id] > binMaxZ[b]) binMaxZ[b] = maxZ[id];
                }
                float r0 = kInf, r1 = kInf, r2 = kInf, r3 = -kInf, r4 = -kInf, r5 = -kInf;
                int32_t rC = 0;
                for (int b = BINS - 1; b > 0; --b) {
                    rC += binCount[b];
                    if (binCount[b] > 0) {
                        if (binMinX[b] < r0) r0 = binMinX[b]; if (binMinY[b] < r1) r1 = binMinY[b]; if (binMinZ[b] < r2) r2 = binMinZ[b];
                        if (binMaxX[b] > r3) r3 = binMaxX[b]; if (binMaxY[b] > r4) r4 = binMaxY[b]; if (binMaxZ[b] > r5) r5 = binMaxZ[b];
                    }
                    rightCnt[b] = rC;
                    rightArea[b] = rC > 0 ? boxHalfArea(r0, r1, r2, r3, r4, r5) : 0.0f;
                }
                float l0 = kInf, l1 = kInf, l2 = kInf, l3 = -kInf, l4 = -kInf, l5 = -kInf;
                int32_t lC = 0;
                for (int b = 0; b < BINS - 1; ++b) {
                    lC += binCount[b];
                    if (binCount[b] > 0) {
                        if (binMinX[b] < l0) l0 = binMinX[b]; if (binMinY[b] < l1) l1 = binMinY[b]; if (binMinZ[b] < l2) l2 = binMinZ[b];
                        if (binMaxX[b] > l3) l3 = binMaxX[b]; if (binMaxY[b] > l4) l4 = binMaxY[b]; if (binMaxZ[b] > l5) l5 = binMaxZ[b];
                    }
                    const int32_t rc = rightCnt[b + 1];
                    if (lC > 0 && rc > 0) {
                        const double cost = static_cast<double>(lC) * boxHalfArea(l0, l1, l2, l3, l4, l5) +
                                            static_cast<double>(rc) * rightArea[b + 1];
                        if (cost < bestCost) {
                            bestCost = cost; bestAxis = axis; bestSplit = b + 1; bestScale = scale; bestMin = cMin;
                        }
                    }
                }
            }
            uint32_t mid = it.start + (it.cnt >> 1u);
            if (bestAxis >= 0) {
                const float* cArr = bestAxis == 0 ? cx.data() : (bestAxis == 1 ? cy.data() : cz.data());
                int64_t i = it.start, j = static_cast<int64_t>(end) - 1;
                while (i <= j) {
                    const double bf = (static_cast<double>(cArr[perm[i]]) - bestMin) * bestScale;
                    int b = std::isfinite(bf) ? static_cast<int>(bf) : 0;
                    if (b < 0) b = 0; else if (b >= BINS) b = BINS - 1;
                    if (b < bestSplit) ++i;
                    else { std::swap(perm[i], perm[j]); --j; }
                }
                if (i > static_cast<int64_t>(it.start) && i < static_cast<int64_t>(end)) mid = static_cast<uint32_t>(i);
            }
            const uint32_t lStart = it.start, lCnt = mid - it.start;
            const uint32_t rStart = mid, rCnt = end - mid;
            float lb[6], rb[6];
            rangeBox(lStart, lCnt, lb);
            rangeBox(rStart, rCnt, rb);
            const size_t off = static_cast<size_t>(it.node) * 16u;
            nodes[off + 0] = lb[0]; nodes[off + 1] = lb[1]; nodes[off + 2] = lb[2];
            nodes[off + 4] = lb[3]; nodes[off + 5] = lb[4]; nodes[off + 6] = lb[5];
            if (lCnt <= 1u || it.dep >= 22u) {
                setWord(off + 3, lStart); setWord(off + 7, lCnt);
                for (uint32_t k = lStart; k < lStart + lCnt; ++k) {
                    slot->leafNode[k] = static_cast<int32_t>(it.node);
                    slot->leafSide[k] = 0u;
                }
            } else {
                const uint32_t child = nodeCount++;
                setWord(off + 3, child); setWord(off + 7, 0u);
                slot->parents[child] = static_cast<int32_t>(it.node);
                slot->childSide[child] = 0u;
                stack[sp++] = {child, lStart, lCnt, it.dep + 1u};
            }
            nodes[off + 8] = rb[0]; nodes[off + 9] = rb[1]; nodes[off + 10] = rb[2];
            nodes[off + 12] = rb[3]; nodes[off + 13] = rb[4]; nodes[off + 14] = rb[5];
            if (rCnt <= 1u || it.dep >= 22u) {
                setWord(off + 11, rStart); setWord(off + 15, rCnt);
                for (uint32_t k = rStart; k < rStart + rCnt; ++k) {
                    slot->leafNode[k] = static_cast<int32_t>(it.node);
                    slot->leafSide[k] = 1u;
                }
            } else {
                const uint32_t child = nodeCount++;
                setWord(off + 11, child); setWord(off + 15, 0u);
                slot->parents[child] = static_cast<int32_t>(it.node);
                slot->childSide[child] = 1u;
                stack[sp++] = {child, rStart, rCnt, it.dep + 1u};
            }
        }
    }

    slot->nodes.resize(static_cast<size_t>(nodeCount) * 16u);
    slot->parents.resize(nodeCount);
    slot->childSide.resize(nodeCount);

    WasmTlasHeader& h = slot->header;
    h.nodeCount = nodeCount;
    h.count = count;
    h.nodesPtr = ptrToU32(slot->nodes.data());
    h.orderPtr = ptrToU32(slot->order.data());
    h.parentsPtr = ptrToU32(slot->parents.data());
    h.childSidePtr = ptrToU32(slot->childSide.data());
    h.leafNodePtr = ptrToU32(slot->leafNode.data());
    h.leafSidePtr = ptrToU32(slot->leafSide.data());

    const uint32_t handle = gNextAccelHandle++;
    gTlas.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmTlasHeader* frame_wasm_bvh_tlas_header(uint32_t handle) {
    auto it = gTlas.find(handle);
    return it != gTlas.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_bvh_tlas_free(uint32_t handle) {
    gTlas.erase(handle);
}

// =============================================================================
// 3. Radiance HDR (.hdr RGBE+RLE) Decoder & Env Float16 + 2D CDF Packer
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_decode_rgbe(const uint8_t* bytesPtr, uint32_t byteLen) {
    setLastError("");
    if (!bytesPtr || byteLen < 10u || !readableRange(bytesPtr, byteLen, 1u)) {
        setLastError("Invalid RGBE input bytes");
        return 0u;
    }
    size_t at = 0;
    auto readLine = [&]() -> std::string {
        std::string s;
        while (at < byteLen) {
            const uint8_t c = bytesPtr[at++];
            if (c == 10u) break;
            if (c != 13u) s.push_back(static_cast<char>(c));
        }
        return s;
    };
    const std::string header = readLine();
    if (header.size() < 2 || header[0] != '#' || header[1] != '?') {
        setLastError("Invalid RGBE header");
        return 0u;
    }
    while (at < byteLen) {
        if (readLine().empty()) break;
    }
    const std::string resLine = readLine();
    std::vector<std::string_view> tok;
    splitWS(resLine, tok);
    uint32_t height = 0u, width = 0u;
    for (size_t i = 0; i + 3u < tok.size(); ++i) {
        if (tok[i] == "-Y" && tok[i + 2u] == "+X") {
            int64_t h = 0, w = 0;
            if (parseStrictInt64(tok[i + 1u].data(), tok[i + 1u].size(), h) &&
                parseStrictInt64(tok[i + 3u].data(), tok[i + 3u].size(), w) &&
                w > 0 && h > 0 && w <= 8192 && h <= 4096) {
                height = static_cast<uint32_t>(h);
                width = static_cast<uint32_t>(w);
            }
            break;
        }
    }
    if (width == 0u || height == 0u) {
        setLastError("Invalid RGBE resolution");
        return 0u;
    }

    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::vector<uint8_t> out(8u + pixelCount * 16u, 0u);
    std::memcpy(out.data() + 0u, &width, 4u);
    std::memcpy(out.data() + 4u, &height, 4u);
    float* rgba = reinterpret_cast<float*>(out.data() + 8u);
    std::vector<uint8_t> scan(static_cast<size_t>(width) * 4u, 0u);

    for (uint32_t y = 0; y < height; ++y) {
        if (at + 4u > byteLen) break;
        const uint8_t b0 = bytesPtr[at], b1 = bytesPtr[at + 1u], b2 = bytesPtr[at + 2u], b3 = bytesPtr[at + 3u];
        if (b0 == 2u && b1 == 2u && ((static_cast<uint32_t>(b2) << 8) | b3) == width) {
            at += 4u;
            for (uint32_t ch = 0; ch < 4u; ++ch) {
                uint32_t x = 0u;
                while (x < width && at < byteLen) {
                    const uint8_t code = bytesPtr[at++];
                    if (code > 128u) {
                        if (at >= byteLen) break;
                        const uint32_t run = static_cast<uint32_t>(code) - 128u;
                        const uint8_t val = bytesPtr[at++];
                        for (uint32_t k = 0; k < run && x < width; ++k) scan[(x++) * 4u + ch] = val;
                    } else {
                        const uint32_t run = static_cast<uint32_t>(code);
                        for (uint32_t k = 0; k < run && x < width && at < byteLen; ++k) scan[(x++) * 4u + ch] = bytesPtr[at++];
                    }
                }
            }
        } else {
            const size_t avail = std::min<size_t>(static_cast<size_t>(width) * 4u, byteLen - at);
            std::memcpy(scan.data(), bytesPtr + at, avail);
            if (avail < scan.size()) std::memset(scan.data() + avail, 0, scan.size() - avail);
            at += static_cast<size_t>(width) * 4u;
        }
        const size_t rowOff = static_cast<size_t>(y) * static_cast<size_t>(width) * 4u;
        for (uint32_t x = 0; x < width; ++x) {
            const size_t o = static_cast<size_t>(x) * 4u;
            const uint8_t e = scan[o + 3u];
            if (e) {
                const float f = std::ldexp(1.0f, static_cast<int>(e) - 136);
                rgba[rowOff + o + 0u] = std::min(60000.0f, static_cast<float>(scan[o + 0u]) * f);
                rgba[rowOff + o + 1u] = std::min(60000.0f, static_cast<float>(scan[o + 1u]) * f);
                rgba[rowOff + o + 2u] = std::min(60000.0f, static_cast<float>(scan[o + 2u]) * f);
            } else {
                rgba[rowOff + o + 0u] = 0.0f;
                rgba[rowOff + o + 1u] = 0.0f;
                rgba[rowOff + o + 2u] = 0.0f;
            }
            rgba[rowOff + o + 3u] = 1.0f;
        }
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_env_pack_f16_cdf(
    const float* rgbaPtr, uint32_t width, uint32_t height) {
    setLastError("");
    if (!rgbaPtr || width == 0u || height == 0u || width > 8192u || height > 4096u) {
        setLastError("Invalid environment map dimensions");
        return 0u;
    }
    const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (!readableRange(rgbaPtr, pixels * 4u, sizeof(float), alignof(float))) {
        setLastError("Environment map buffer out of bounds");
        return 0u;
    }
    const size_t halfBytes = pixels * 8u;
    const size_t cdfLen = static_cast<size_t>(height) + pixels;
    const size_t cdfAligned = (cdfLen + 3u) & ~size_t(3u);
    std::vector<uint8_t> out(8u + halfBytes + cdfAligned * 4u, 0u);
    uint16_t* half = reinterpret_cast<uint16_t*>(out.data() + 8u);
    float* cdf = reinterpret_cast<float*>(out.data() + 8u + halfBytes);
    float* marginal = cdf;
    float* conditional = cdf + height;

    double totalWeight = 0.0;
    for (uint32_t y = 0; y < height; ++y) {
        const double sinT = std::max(1e-4, std::sin((static_cast<double>(y) + 0.5) * kPi / static_cast<double>(height)));
        double rowSum = 0.0;
        const size_t rowPx = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (uint32_t x = 0; x < width; ++x) {
            const size_t at = (rowPx + x) * 4u;
            const float r = rgbaPtr[at], g = rgbaPtr[at + 1u], b = rgbaPtr[at + 2u];
            half[at + 0u] = float32ToFloat16Finite(r);
            half[at + 1u] = float32ToFloat16Finite(g);
            half[at + 2u] = float32ToFloat16Finite(b);
            half[at + 3u] = 0x3c00u;
            const double w = std::max(1e-4, 0.2126 * r + 0.7152 * g + 0.0722 * b) * sinT;
            rowSum += w;
            conditional[rowPx + x] = static_cast<float>(rowSum);
        }
        if (rowSum > 0.0) {
            const float inv = static_cast<float>(1.0 / rowSum);
            for (uint32_t x = 0; x < width; ++x) conditional[rowPx + x] *= inv;
            conditional[rowPx + width - 1u] = 1.0f;
        }
        totalWeight += rowSum;
        marginal[y] = static_cast<float>(totalWeight);
    }
    if (totalWeight > 0.0) {
        const float inv = static_cast<float>(1.0 / totalWeight);
        for (uint32_t y = 0; y < height; ++y) marginal[y] *= inv;
        marginal[height - 1u] = 1.0f;
    }
    std::memcpy(out.data(), &totalWeight, 8u);
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 4. XPBD/Verlet Spline Cage Physics Solver + Polar Local-Star Handle Rotation
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_spline_physics_step(const WasmPhysicsStepDesc* desc) {
    setLastError("");
    if (!desc || !readableRange(desc, 1u, sizeof(WasmPhysicsStepDesc), alignof(WasmPhysicsStepDesc))) {
        setLastError("Invalid physics step descriptor");
        return 0u;
    }
    const uint32_t vCount = desc->vCount;
    const uint32_t eCount = desc->eCount;
    const uint32_t bendCount = desc->bendCount;
    const uint32_t adjDataCount = desc->adjDataCount;
    const uint32_t colCount = desc->colliderCount;
    if (vCount == 0u || !std::isfinite(desc->dt) || desc->dt <= 0.0) {
        setLastError("Invalid physics vertex count or dt");
        return 0u;
    }

    auto* pos         = reinterpret_cast<double*>(static_cast<uintptr_t>(desc->posPtr));
    auto* prevPos     = reinterpret_cast<double*>(static_cast<uintptr_t>(desc->prevPosPtr));
    auto* vel         = reinterpret_cast<double*>(static_cast<uintptr_t>(desc->velPtr));
    const auto* restP = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->restPosPtr));
    const auto* targP = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->targetPosPtr));
    const auto* invM  = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->invMassPtr));
    const auto* edges = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(desc->edgesPtr));
    const auto* restL = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->restEdgeLenPtr));
    const auto* restH = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->restHandlesPtr));
    const auto* bends = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(desc->bendPairsPtr));
    const auto* bendL = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->bendRestLenPtr));
    const auto* adjOff = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(desc->adjOffsetsPtr));
    const auto* adjDat = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(desc->adjDataPtr));
    const auto* stars  = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(desc->starPairsPtr));
    const auto* cols   = reinterpret_cast<const double*>(static_cast<uintptr_t>(desc->collidersPtr));
    auto* outPos       = reinterpret_cast<float*>(static_cast<uintptr_t>(desc->outPosPtr));
    auto* outHandles   = reinterpret_cast<float*>(static_cast<uintptr_t>(desc->outHandlesPtr));
    auto* outStats     = reinterpret_cast<double*>(static_cast<uintptr_t>(desc->outStatsPtr));

    if (!readableRange(pos, static_cast<size_t>(vCount) * 3u, sizeof(double), alignof(double)) ||
        !readableRange(prevPos, static_cast<size_t>(vCount) * 3u, sizeof(double), alignof(double)) ||
        !readableRange(vel, static_cast<size_t>(vCount) * 3u, sizeof(double), alignof(double)) ||
        !readableRange(restP, static_cast<size_t>(vCount) * 3u, sizeof(double), alignof(double)) ||
        !readableRange(targP, static_cast<size_t>(vCount) * 3u, sizeof(double), alignof(double)) ||
        !readableRange(invM, vCount, sizeof(double), alignof(double)) ||
        !readableRange(edges, static_cast<size_t>(eCount) * 2u, sizeof(int32_t), alignof(int32_t)) ||
        !readableRange(restL, eCount, sizeof(double), alignof(double)) ||
        !readableRange(restH, static_cast<size_t>(eCount) * 6u, sizeof(double), alignof(double)) ||
        !readableRange(bends, static_cast<size_t>(bendCount) * 2u, sizeof(int32_t), alignof(int32_t)) ||
        !readableRange(bendL, bendCount, sizeof(double), alignof(double)) ||
        !readableRange(adjOff, static_cast<size_t>(vCount) + 1u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(adjDat, adjDataCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(stars, static_cast<size_t>(vCount) * 2u, sizeof(int32_t), alignof(int32_t)) ||
        !readableRange(cols, static_cast<size_t>(colCount) * 8u, sizeof(double), alignof(double)) ||
        !readableRange(outPos, static_cast<size_t>(vCount) * 3u, sizeof(float), alignof(float)) ||
        !readableRange(outHandles, static_cast<size_t>(eCount) * 6u, sizeof(float), alignof(float)) ||
        !readableRange(outStats, 2u, sizeof(double), alignof(double))) {
        setLastError("Physics buffer pointer out of range");
        return 0u;
    }

    const int32_t vCountI = static_cast<int32_t>(vCount);
    for (uint32_t e = 0; e < eCount; ++e) {
        if (edges[e * 2u] < 0 || edges[e * 2u] >= vCountI || edges[e * 2u + 1u] < 0 || edges[e * 2u + 1u] >= vCountI) {
            setLastError("Physics edge index out of bounds");
            return 0u;
        }
    }
    for (uint32_t b = 0; b < bendCount; ++b) {
        if (bends[b * 2u] < 0 || bends[b * 2u] >= vCountI || bends[b * 2u + 1u] < 0 || bends[b * 2u + 1u] >= vCountI) {
            setLastError("Physics bend pair index out of bounds");
            return 0u;
        }
    }
    if (adjOff[vCount] > adjDataCount) {
        setLastError("Physics adjacency offsets exceed data");
        return 0u;
    }
    for (uint32_t i = 0; i < adjOff[vCount]; ++i) {
        if (adjDat[i] >= vCount) {
            setLastError("Physics adjacency vertex out of bounds");
            return 0u;
        }
    }

    const uint32_t substeps = std::max(1u, std::min(32u, desc->substeps));
    const double h = desc->dt / static_cast<double>(substeps);
    const double gx = desc->gravity[0], gy = desc->gravity[1], gz = desc->gravity[2];
    const double dampFactor = std::pow(std::max(0.0, 1.0 - desc->damping), 1.0 / static_cast<double>(substeps));
    const double stiff = std::max(0.0, std::min(1.0, desc->stiffness));
    const double stretchComp = stiff >= 0.999 ? 0.0 : (1.0 - stiff) * 1e-3 / (h * h);
    const double bendStiff = std::max(0.0, std::min(1.0, desc->bendStiffness));
    const double bendComp = bendStiff >= 0.999 ? 0.0 : (1.0 - bendStiff) * 5e-3 / (h * h);
    const double follow = std::max(0.0, std::min(1.0, desc->followStiffness));
    const double followStep = follow > 0.0 ? 1.0 - std::pow(1.0 - follow, 1.0 / static_cast<double>(substeps)) : 0.0;
    const bool hasGround = desc->hasGroundY != 0u;
    const double groundY = desc->groundY;

    for (uint32_t s = 0; s < substeps; ++s) {
        for (uint32_t i = 0; i < vCount; ++i) {
            const size_t o = static_cast<size_t>(i) * 3u;
            if (invM[i] <= 0.0) {
                pos[o] = prevPos[o] = targP[o];
                pos[o + 1] = prevPos[o + 1] = targP[o + 1];
                pos[o + 2] = prevPos[o + 2] = targP[o + 2];
                vel[o] = vel[o + 1] = vel[o + 2] = 0.0;
                continue;
            }
            prevPos[o] = pos[o]; prevPos[o + 1] = pos[o + 1]; prevPos[o + 2] = pos[o + 2];
            vel[o]     = (vel[o]     + gx * h) * dampFactor;
            vel[o + 1] = (vel[o + 1] + gy * h) * dampFactor;
            vel[o + 2] = (vel[o + 2] + gz * h) * dampFactor;
            pos[o]     += vel[o] * h;
            pos[o + 1] += vel[o + 1] * h;
            pos[o + 2] += vel[o + 2] * h;
        }
        if (stiff > 0.0) {
            for (uint32_t e = 0; e < eCount; ++e) {
                solveDistanceConstraint(pos, invM, edges[e * 2u], edges[e * 2u + 1u], restL[e], stretchComp);
            }
        }
        if (bendStiff > 0.0) {
            for (uint32_t b = 0; b < bendCount; ++b) {
                solveDistanceConstraint(pos, invM, bends[b * 2u], bends[b * 2u + 1u], bendL[b], bendComp);
            }
        }
        if (followStep > 0.0) {
            for (uint32_t i = 0; i < vCount; ++i) {
                if (invM[i] <= 0.0) continue;
                const size_t o = static_cast<size_t>(i) * 3u;
                pos[o]     += (targP[o]     - pos[o])     * followStep;
                pos[o + 1] += (targP[o + 1] - pos[o + 1]) * followStep;
                pos[o + 2] += (targP[o + 2] - pos[o + 2]) * followStep;
            }
        }
        if (hasGround || colCount > 0u) {
            for (uint32_t i = 0; i < vCount; ++i) {
                if (invM[i] <= 0.0) continue;
                const size_t o = static_cast<size_t>(i) * 3u;
                double px = pos[o], py = pos[o + 1], pz = pos[o + 2];
                if (hasGround && py < groundY) py = groundY;
                for (uint32_t ci = 0; ci < colCount; ++ci) {
                    const double* c = cols + static_cast<size_t>(ci) * 8u;
                    const double rad = c[7];
                    if (c[0] < 0.5) {
                        const double dx = px - c[1], dy = py - c[2], dz = pz - c[3];
                        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < rad) {
                            const double sc = d > 1e-9 ? rad / d : 1.0;
                            px = c[1] + (d > 1e-9 ? dx * sc : 0.0);
                            py = c[2] + (d > 1e-9 ? dy * sc : rad);
                            pz = c[3] + (d > 1e-9 ? dz * sc : 0.0);
                        }
                    } else {
                        const double abx = c[4] - c[1], aby = c[5] - c[2], abz = c[6] - c[3];
                        const double ab2 = abx * abx + aby * aby + abz * abz;
                        const double t = ab2 > 1e-12
                            ? std::max(0.0, std::min(1.0, ((px - c[1]) * abx + (py - c[2]) * aby + (pz - c[3]) * abz) / ab2))
                            : 0.0;
                        const double qx = c[1] + abx * t, qy = c[2] + aby * t, qz = c[3] + abz * t;
                        const double dx = px - qx, dy = py - qy, dz = pz - qz;
                        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < rad) {
                            const double sc = d > 1e-9 ? rad / d : 1.0;
                            px = qx + (d > 1e-9 ? dx * sc : 0.0);
                            py = qy + (d > 1e-9 ? dy * sc : rad);
                            pz = qz + (d > 1e-9 ? dz * sc : 0.0);
                        }
                    }
                }
                pos[o] = px; pos[o + 1] = py; pos[o + 2] = pz;
            }
        }
        const double invH = 1.0 / h;
        for (uint32_t i = 0; i < vCount; ++i) {
            if (invM[i] <= 0.0) continue;
            const size_t o = static_cast<size_t>(i) * 3u;
            vel[o]     = (pos[o]     - prevPos[o])     * invH;
            vel[o + 1] = (pos[o + 1] - prevPos[o + 1]) * invH;
            vel[o + 2] = (pos[o + 2] - prevPos[o + 2]) * invH;
        }
    }

    double ke = 0.0, maxDisp = 0.0;
    for (uint32_t i = 0; i < vCount; ++i) {
        const size_t o = static_cast<size_t>(i) * 3u;
        if (invM[i] > 0.0) {
            const double m = 1.0 / invM[i];
            ke += 0.5 * m * (vel[o] * vel[o] + vel[o + 1] * vel[o + 1] + vel[o + 2] * vel[o + 2]);
        }
        const double dx = pos[o] - restP[o], dy = pos[o + 1] - restP[o + 1], dz = pos[o + 2] - restP[o + 2];
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > maxDisp) maxDisp = d;
    }
    outStats[0] = ke;
    outStats[1] = maxDisp;

    // Local-star Kabsch/Higham polar rotations + rotated scaled handles
    std::vector<double> rotMats(static_cast<size_t>(vCount) * 9u);
    for (uint32_t i = 0; i < vCount; ++i) {
        const size_t o3 = static_cast<size_t>(i) * 3u;
        outPos[o3]     = static_cast<float>(pos[o3]);
        outPos[o3 + 1] = static_cast<float>(pos[o3 + 1]);
        outPos[o3 + 2] = static_cast<float>(pos[o3 + 2]);

        const uint32_t aBeg = adjOff[i], aEnd = adjOff[i + 1u];
        const uint32_t deg = aEnd - aBeg;
        double* R = rotMats.data() + static_cast<size_t>(i) * 9u;
        if (deg == 0u) {
            R[0] = 1; R[1] = 0; R[2] = 0; R[3] = 0; R[4] = 1; R[5] = 0; R[6] = 0; R[7] = 0; R[8] = 1;
            continue;
        }
        const double rx = restP[o3], ry = restP[o3 + 1], rz = restP[o3 + 2];
        const double px = pos[o3],   py = pos[o3 + 1],   pz = pos[o3 + 2];
        if (deg == 1u) {
            const size_t jo = static_cast<size_t>(adjDat[aBeg]) * 3u;
            vecToVecRot(restP[jo] - rx, restP[jo + 1] - ry, restP[jo + 2] - rz,
                        pos[jo] - px,   pos[jo + 1] - py,   pos[jo + 2] - pz, R);
            continue;
        }
        double s00 = 0, s10 = 0, s20 = 0, s01 = 0, s11 = 0, s21 = 0, s02 = 0, s12 = 0, s22 = 0, lSum = 0;
        for (uint32_t k = aBeg; k < aEnd; ++k) {
            const size_t jo = static_cast<size_t>(adjDat[k]) * 3u;
            const double d0x = restP[jo] - rx, d0y = restP[jo + 1] - ry, d0z = restP[jo + 2] - rz;
            const double d1x = pos[jo]   - px, d1y = pos[jo + 1]   - py, d1z = pos[jo + 2]   - pz;
            lSum += d0x * d0x + d0y * d0y + d0z * d0z;
            s00 += d1x * d0x; s10 += d1y * d0x; s20 += d1z * d0x;
            s01 += d1x * d0y; s11 += d1y * d0y; s21 += d1z * d0y;
            s02 += d1x * d0z; s12 += d1y * d0z; s22 += d1z * d0z;
        }
        const int32_t su = stars[i * 2u], sv = stars[i * 2u + 1u];
        if (su >= 0 && sv >= 0 && su < vCountI && sv < vCountI) {
            const size_t uo = static_cast<size_t>(su) * 3u, vo = static_cast<size_t>(sv) * 3u;
            const double a0x = restP[uo] - rx, a0y = restP[uo + 1] - ry, a0z = restP[uo + 2] - rz;
            const double b0x = restP[vo] - rx, b0y = restP[vo + 1] - ry, b0z = restP[vo + 2] - rz;
            const double n0x = a0y * b0z - a0z * b0y, n0y = a0z * b0x - a0x * b0z, n0z = a0x * b0y - a0y * b0x;
            const double n0l = std::sqrt(n0x * n0x + n0y * n0y + n0z * n0z);
            const double a1x = pos[uo] - px, a1y = pos[uo + 1] - py, a1z = pos[uo + 2] - pz;
            const double b1x = pos[vo] - px, b1y = pos[vo + 1] - py, b1z = pos[vo + 2] - pz;
            const double n1x = a1y * b1z - a1z * b1y, n1y = a1z * b1x - a1x * b1z, n1z = a1x * b1y - a1y * b1x;
            const double n1l = std::sqrt(n1x * n1x + n1y * n1y + n1z * n1z);
            if (n0l > 1e-10 && n1l > 1e-10) {
                const double scale = (lSum / static_cast<double>(deg)) / (n0l * n1l);
                s00 += n1x * n0x * scale; s10 += n1y * n0x * scale; s20 += n1z * n0x * scale;
                s01 += n1x * n0y * scale; s11 += n1y * n0y * scale; s21 += n1z * n0y * scale;
                s02 += n1x * n0z * scale; s12 += n1y * n0z * scale; s22 += n1z * n0z * scale;
            }
        }
        polarSO3(s00, s10, s20, s01, s11, s21, s02, s12, s22, R);
    }

    for (uint32_t e = 0; e < eCount; ++e) {
        const uint32_t a = static_cast<uint32_t>(edges[e * 2u]);
        const uint32_t b = static_cast<uint32_t>(edges[e * 2u + 1u]);
        const double l0 = restL[e];
        const size_t oa = static_cast<size_t>(a) * 3u, ob = static_cast<size_t>(b) * 3u;
        const double dx = pos[ob] - pos[oa], dy = pos[ob + 1] - pos[oa + 1], dz = pos[ob + 2] - pos[oa + 2];
        const double l1 = std::sqrt(dx * dx + dy * dy + dz * dz);
        const double sc = l0 > 1e-8 ? l1 / l0 : 1.0;
        const size_t ho = static_cast<size_t>(e) * 6u;
        const double hax = restH[ho], hay = restH[ho + 1], haz = restH[ho + 2];
        if (hax * hax + hay * hay + haz * haz > 1e-18) {
            const double* ra = rotMats.data() + static_cast<size_t>(a) * 9u;
            outHandles[ho]     = static_cast<float>((ra[0] * hax + ra[3] * hay + ra[6] * haz) * sc);
            outHandles[ho + 1] = static_cast<float>((ra[1] * hax + ra[4] * hay + ra[7] * haz) * sc);
            outHandles[ho + 2] = static_cast<float>((ra[2] * hax + ra[5] * hay + ra[8] * haz) * sc);
        } else {
            outHandles[ho] = outHandles[ho + 1] = outHandles[ho + 2] = 0.0f;
        }
        const double hbx = restH[ho + 3], hby = restH[ho + 4], hbz = restH[ho + 5];
        if (hbx * hbx + hby * hby + hbz * hbz > 1e-18) {
            const double* rb = rotMats.data() + static_cast<size_t>(b) * 9u;
            outHandles[ho + 3] = static_cast<float>((rb[0] * hbx + rb[3] * hby + rb[6] * hbz) * sc);
            outHandles[ho + 4] = static_cast<float>((rb[1] * hbx + rb[4] * hby + rb[7] * hbz) * sc);
            outHandles[ho + 5] = static_cast<float>((rb[2] * hbx + rb[5] * hby + rb[8] * hbz) * sc);
        } else {
            outHandles[ho + 3] = outHandles[ho + 4] = outHandles[ho + 5] = 0.0f;
        }
    }
    return 1u;
}

// =============================================================================
// 5. Polygon Soft Selection Geodesic Dijkstra & Polygon Mesh Delete Compaction
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_soft_selection_weights(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const uint32_t* seedsPtr, uint32_t seedCount,
    double radius, const double* mat16Ptr) {
    setLastError("");
    if (!std::isfinite(radius) || !(radius > 0.0) || seedCount == 0u || vertCount == 0u) {
        setLastError("Soft Selection needs a positive radius and selected vertices");
        return 0u;
    }
    if (!readableRange(posPtr, static_cast<size_t>(vertCount) * 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(seedsPtr, seedCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (mat16Ptr && !readableRange(mat16Ptr, 16u, sizeof(double), alignof(double)))) {
        setLastError("Soft Selection input buffer out of bounds");
        return 0u;
    }
    for (uint32_t i = 0; i < seedCount; ++i) {
        if (seedsPtr[i] >= vertCount) {
            setLastError("Soft Selection needs a positive radius and selected vertices");
            return 0u;
        }
    }
    const uint32_t triCount = idxCount / 3u;
    for (uint32_t i = 0; i < triCount * 3u; ++i) {
        if (idxPtr[i] >= vertCount) {
            setLastError("Soft Selection mesh index out of bounds");
            return 0u;
        }
    }

    // Build compact CSR adjacency via counting sort (zero hash maps / zero strings)
    std::vector<uint32_t> deg(vertCount, 0u);
    for (uint32_t f = 0; f < triCount; ++f) {
        const uint32_t a = idxPtr[f * 3u], b = idxPtr[f * 3u + 1u], c = idxPtr[f * 3u + 2u];
        deg[a] += 2u; deg[b] += 2u; deg[c] += 2u;
    }
    std::vector<uint32_t> offsets(static_cast<size_t>(vertCount) + 1u, 0u);
    for (uint32_t v = 0; v < vertCount; ++v) offsets[v + 1u] = offsets[v] + deg[v];
    std::vector<uint32_t> cursor(offsets.begin(), offsets.begin() + vertCount);
    std::vector<uint32_t> adj(offsets[vertCount]);
    for (uint32_t f = 0; f < triCount; ++f) {
        const uint32_t a = idxPtr[f * 3u], b = idxPtr[f * 3u + 1u], c = idxPtr[f * 3u + 2u];
        adj[cursor[a]++] = b; adj[cursor[a]++] = c;
        adj[cursor[b]++] = a; adj[cursor[b]++] = c;
        adj[cursor[c]++] = a; adj[cursor[c]++] = b;
    }
    // Sort and deduplicate each vertex's adjacency slice in-place
    std::vector<uint32_t> adjEnd(vertCount);
    for (uint32_t v = 0; v < vertCount; ++v) {
        uint32_t* beg = adj.data() + offsets[v];
        uint32_t* end = adj.data() + offsets[v + 1u];
        if (end - beg > 1) {
            std::sort(beg, end);
            end = std::unique(beg, end);
        }
        adjEnd[v] = static_cast<uint32_t>(end - adj.data());
    }

    const bool hasMat = mat16Ptr != nullptr;
    double m00 = 1, m10 = 0, m20 = 0, m01 = 0, m11 = 1, m21 = 0, m02 = 0, m12 = 0, m22 = 1;
    if (hasMat) {
        m00 = mat16Ptr[0]; m10 = mat16Ptr[1]; m20 = mat16Ptr[2];
        m01 = mat16Ptr[4]; m11 = mat16Ptr[5]; m21 = mat16Ptr[6];
        m02 = mat16Ptr[8]; m12 = mat16Ptr[9]; m22 = mat16Ptr[10];
    }

    const double kInf = std::numeric_limits<double>::infinity();
    std::vector<double> dist(vertCount, kInf);
    struct HeapNode { double d; uint32_t v; };
    std::vector<HeapNode> heap;
    heap.reserve(std::min<size_t>(vertCount, 4096u));
    auto pushHeap = [&](double d, uint32_t v) {
        size_t i = heap.size();
        heap.push_back({d, v});
        while (i > 0u) {
            const size_t p = (i - 1u) >> 1u;
            if (heap[p].d <= d) break;
            heap[i] = heap[p];
            i = p;
        }
        heap[i] = {d, v};
    };
    auto popHeap = [&]() -> HeapNode {
        const HeapNode top = heap[0];
        const HeapNode last = heap.back();
        heap.pop_back();
        if (!heap.empty()) {
            size_t i = 0u, n = heap.size();
            heap[0] = last;
            while (i * 2u + 1u < n) {
                size_t j = i * 2u + 1u;
                if (j + 1u < n && heap[j + 1u].d < heap[j].d) ++j;
                if (heap[i].d <= heap[j].d) break;
                std::swap(heap[i], heap[j]);
                i = j;
            }
        }
        return top;
    };

    for (uint32_t i = 0; i < seedCount; ++i) {
        const uint32_t s = seedsPtr[i];
        if (dist[s] != 0.0) {
            dist[s] = 0.0;
            pushHeap(0.0, s);
        }
    }

    while (!heap.empty()) {
        const HeapNode cur = popHeap();
        if (cur.d != dist[cur.v] || cur.d > radius) continue;
        const size_t np = static_cast<size_t>(cur.v) * 3u;
        const double nx = posPtr[np], ny = posPtr[np + 1u], nz = posPtr[np + 2u];
        const uint32_t aBeg = offsets[cur.v], aEnd = adjEnd[cur.v];
        for (uint32_t k = aBeg; k < aEnd; ++k) {
            const uint32_t q = adj[k];
            const size_t qp = static_cast<size_t>(q) * 3u;
            double dx = nx - posPtr[qp], dy = ny - posPtr[qp + 1u], dz = nz - posPtr[qp + 2u];
            if (hasMat) {
                const double tx = m00 * dx + m01 * dy + m02 * dz;
                const double ty = m10 * dx + m11 * dy + m12 * dz;
                const double tz = m20 * dx + m21 * dy + m22 * dz;
                dx = tx; dy = ty; dz = tz;
            }
            const double nextD = cur.d + std::sqrt(dx * dx + dy * dy + dz * dz);
            if (nextD < dist[q] && nextD <= radius) {
                dist[q] = nextD;
                pushHeap(nextD, q);
            }
        }
    }

    std::vector<uint8_t> out(static_cast<size_t>(vertCount) * sizeof(float));
    float* w = reinterpret_cast<float*>(out.data());
    const double invR = kPi / radius;
    for (uint32_t i = 0; i < vertCount; ++i) {
        const double x = dist[i];
        w[i] = (x > radius) ? 0.0f : static_cast<float>(0.5 + 0.5 * std::cos(x * invR));
    }
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_mesh_delete(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const float* uvPtr, uint32_t uvFloatCount,
    uint32_t mode, const uint32_t* removeIdsPtr, uint32_t removeCount) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    const bool hasUv = uvPtr != nullptr && uvFloatCount >= static_cast<size_t>(triCount) * 6u;
    const size_t removeWordCount = (mode == 1u) ? static_cast<size_t>(removeCount) * 2u : static_cast<size_t>(removeCount);
    if (!readableRange(posPtr, static_cast<size_t>(vertCount) * 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, idxCount, sizeof(uint32_t), alignof(uint32_t)) ||
        (hasUv && !readableRange(uvPtr, static_cast<size_t>(triCount) * 6u, sizeof(float), alignof(float))) ||
        !readableRange(removeIdsPtr, removeWordCount, sizeof(uint32_t), alignof(uint32_t))) {
        setLastError("Invalid mesh delete input buffers");
        return 0u;
    }

    std::vector<uint8_t> removed(triCount, 0u);
    std::vector<uint8_t> used(vertCount, 0u);
    uint32_t keepCount = 0u;

    if (mode == 2u) {
        std::vector<uint8_t> faceDrop(triCount, 0u);
        for (uint32_t i = 0; i < removeCount; ++i) {
            if (removeIdsPtr[i] < triCount) faceDrop[removeIdsPtr[i]] = 1u;
        }
        for (uint32_t f = 0; f < triCount; ++f) {
            if (faceDrop[f]) { removed[f] = 1u; continue; }
            const uint32_t a = idxPtr[f * 3u], b = idxPtr[f * 3u + 1u], c = idxPtr[f * 3u + 2u];
            if (a >= vertCount || b >= vertCount || c >= vertCount) {
                setLastError("Mesh delete index out of bounds");
                return 0u;
            }
            used[a] = used[b] = used[c] = 1u;
            ++keepCount;
        }
    } else if (mode == 1u) {
        std::vector<uint8_t> endpointMask(vertCount, 0u);
        FlatMapU64ToU64 edgeSet(removeCount);
        for (uint32_t i = 0; i < removeCount; ++i) {
            const uint32_t u = removeIdsPtr[i * 2u], v = removeIdsPtr[i * 2u + 1u];
            if (u < vertCount) endpointMask[u] = 1u;
            if (v < vertCount) endpointMask[v] = 1u;
            edgeSet.insert(packUndirectedEdge(u, v), 1u, false);
        }
        for (uint32_t f = 0; f < triCount; ++f) {
            const uint32_t a = idxPtr[f * 3u], b = idxPtr[f * 3u + 1u], c = idxPtr[f * 3u + 2u];
            if (a >= vertCount || b >= vertCount || c >= vertCount) {
                setLastError("Mesh delete index out of bounds");
                return 0u;
            }
            const bool drop = (endpointMask[a] && endpointMask[b] && edgeSet.find(packUndirectedEdge(a, b))) ||
                              (endpointMask[b] && endpointMask[c] && edgeSet.find(packUndirectedEdge(b, c))) ||
                              (endpointMask[c] && endpointMask[a] && edgeSet.find(packUndirectedEdge(c, a)));
            if (drop) { removed[f] = 1u; continue; }
            used[a] = used[b] = used[c] = 1u;
            ++keepCount;
        }
    } else {
        std::vector<uint8_t> vertDrop(vertCount, 0u);
        for (uint32_t i = 0; i < removeCount; ++i) {
            if (removeIdsPtr[i] < vertCount) vertDrop[removeIdsPtr[i]] = 1u;
        }
        for (uint32_t f = 0; f < triCount; ++f) {
            const uint32_t a = idxPtr[f * 3u], b = idxPtr[f * 3u + 1u], c = idxPtr[f * 3u + 2u];
            if (a >= vertCount || b >= vertCount || c >= vertCount) {
                setLastError("Mesh delete index out of bounds");
                return 0u;
            }
            if (vertDrop[a] || vertDrop[b] || vertDrop[c]) { removed[f] = 1u; continue; }
            used[a] = used[b] = used[c] = 1u;
            ++keepCount;
        }
    }

    auto slot = std::make_unique<DeleteSlot>();
    slot->sourceFaces.resize(keepCount);
    if (keepCount == triCount) {
        slot->header.vertexCount = vertCount;
        slot->header.triCount = triCount;
        slot->header.unchanged = 1u;
        slot->header.sourceFacesPtr = slot->sourceFaces.empty() ? 0u : ptrToU32(slot->sourceFaces.data());
        const uint32_t handle = gNextAccelHandle++;
        gDeletes.emplace(handle, std::move(slot));
        return handle;
    }

    std::vector<uint32_t> remap(vertCount, 0u);
    uint32_t newVertCount = 0u;
    for (uint32_t i = 0; i < vertCount; ++i) {
        if (used[i]) remap[i] = newVertCount++;
    }
    slot->vertices.resize(static_cast<size_t>(newVertCount) * 3u);
    slot->indices.resize(static_cast<size_t>(keepCount) * 3u);
    if (hasUv) slot->uv.resize(static_cast<size_t>(keepCount) * 6u);

    for (uint32_t i = 0; i < vertCount; ++i) {
        if (used[i]) {
            const size_t dst = static_cast<size_t>(remap[i]) * 3u;
            const size_t src = static_cast<size_t>(i) * 3u;
            slot->vertices[dst]     = posPtr[src];
            slot->vertices[dst + 1] = posPtr[src + 1];
            slot->vertices[dst + 2] = posPtr[src + 2];
        }
    }
    uint32_t j = 0u;
    for (uint32_t f = 0; f < triCount; ++f) {
        if (!removed[f]) {
            slot->sourceFaces[j] = static_cast<int32_t>(f);
            slot->indices[j * 3u + 0u] = remap[idxPtr[f * 3u + 0u]];
            slot->indices[j * 3u + 1u] = remap[idxPtr[f * 3u + 1u]];
            slot->indices[j * 3u + 2u] = remap[idxPtr[f * 3u + 2u]];
            if (hasUv) {
                std::memcpy(&slot->uv[static_cast<size_t>(j) * 6u], &uvPtr[static_cast<size_t>(f) * 6u], 6u * sizeof(float));
            }
            ++j;
        }
    }

    WasmDeleteResultHeader& h = slot->header;
    h.vertexCount = newVertCount;
    h.triCount = keepCount;
    h.unchanged = 0u;
    h.verticesPtr = slot->vertices.empty() ? 0u : ptrToU32(slot->vertices.data());
    h.indicesPtr = slot->indices.empty() ? 0u : ptrToU32(slot->indices.data());
    h.uvPtr = slot->uv.empty() ? 0u : ptrToU32(slot->uv.data());
    h.sourceFacesPtr = slot->sourceFaces.empty() ? 0u : ptrToU32(slot->sourceFaces.data());

    const uint32_t handle = gNextAccelHandle++;
    gDeletes.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmDeleteResultHeader* frame_wasm_mesh_delete_header(uint32_t handle) {
    auto it = gDeletes.find(handle);
    return it != gDeletes.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_mesh_delete_free(uint32_t handle) {
    gDeletes.erase(handle);
}

// =============================================================================
// 6. Surface Cloner CDF Area Weighting & LCG Triangle Sampling
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_sample_areas(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const double* cols9Ptr) {
    setLastError("");
    const uint32_t triCount = idxCount / 3u;
    if (vertCount == 0u || triCount == 0u || !cols9Ptr ||
        !readableRange(posPtr, static_cast<size_t>(vertCount) * 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, static_cast<size_t>(triCount) * 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(cols9Ptr, 9u, sizeof(double), alignof(double))) {
        setLastError("Object Cloner needs a nondegenerate surface");
        return 0u;
    }

    std::vector<uint8_t> out(sizeof(double) * (static_cast<size_t>(triCount) + 1u));
    double* dst = reinterpret_cast<double*>(out.data());
    double* cum = dst + 1;
    const double m0 = cols9Ptr[0], m1 = cols9Ptr[1], m2 = cols9Ptr[2];
    const double m3 = cols9Ptr[3], m4 = cols9Ptr[4], m5 = cols9Ptr[5];
    const double m6 = cols9Ptr[6], m7 = cols9Ptr[7], m8 = cols9Ptr[8];
    double total = 0.0;

    for (uint32_t f = 0; f < triCount; ++f) {
        const uint32_t ia = idxPtr[f * 3u], ib = idxPtr[f * 3u + 1u], ic = idxPtr[f * 3u + 2u];
        if (ia >= vertCount || ib >= vertCount || ic >= vertCount) {
            setLastError("Surface sampler index out of bounds");
            return 0u;
        }
        const size_t a = static_cast<size_t>(ia) * 3u, b = static_cast<size_t>(ib) * 3u, c = static_cast<size_t>(ic) * 3u;
        const double ax = posPtr[a], ay = posPtr[a + 1], az = posPtr[a + 2];
        const double bx = posPtr[b], by = posPtr[b + 1], bz = posPtr[b + 2];
        const double cx = posPtr[c], cy = posPtr[c + 1], cz = posPtr[c + 2];
        const double ux = bx - ax, uy = by - ay, uz = bz - az;
        const double vx = cx - ax, vy = cy - ay, vz = cz - az;
        const double x = uy * vz - uz * vy, y = uz * vx - ux * vz, z = ux * vy - uy * vx;
        const double tx = m0 * x + m3 * y + m6 * z;
        const double ty = m1 * x + m4 * y + m7 * z;
        const double tz = m2 * x + m5 * y + m8 * z;
        total += std::sqrt(tx * tx + ty * ty + tz * tz);
        cum[f] = total;
    }
    if (!(total > 0.0) || !std::isfinite(total)) {
        setLastError("Object Cloner needs a nondegenerate surface");
        return 0u;
    }
    dst[0] = total;
    return storeBytesResult(std::move(out));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_surface_sample_points(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t idxCount,
    const double* cumulativePtr, uint32_t triCount,
    double totalArea, uint32_t count, uint32_t seed) {
    setLastError("");
    if (!std::isfinite(totalArea) || !(totalArea > 0.0) || triCount == 0u || triCount * 3u > idxCount ||
        !readableRange(posPtr, static_cast<size_t>(vertCount) * 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, static_cast<size_t>(triCount) * 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        !readableRange(cumulativePtr, triCount, sizeof(double), alignof(double))) {
        setLastError("Invalid surface sampling inputs");
        return 0u;
    }
    if (static_cast<uint64_t>(count) * 48ull > 512ull * 1024ull * 1024ull) {
        setLastError("Cloner sample storage exceeds addressable bytes");
        return 0u;
    }
    std::vector<uint8_t> out(static_cast<size_t>(count) * 6u * sizeof(double));
    double* dst = reinterpret_cast<double*>(out.data());
    auto nextRand = [&]() -> double {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<double>(seed) / 4294967296.0;
    };

    for (uint32_t i = 0; i < count; ++i) {
        const double area = nextRand() * totalArea;
        uint32_t lo = 0u, hi = triCount - 1u;
        while (lo < hi) {
            const uint32_t mid = (lo + hi) >> 1u;
            if (cumulativePtr[mid] <= area) lo = mid + 1u;
            else hi = mid;
        }
        const uint32_t ia = idxPtr[lo * 3u], ib = idxPtr[lo * 3u + 1u], ic = idxPtr[lo * 3u + 2u];
        if (ia >= vertCount || ib >= vertCount || ic >= vertCount) {
            setLastError("Surface sampler index out of bounds");
            return 0u;
        }
        const size_t a = static_cast<size_t>(ia) * 3u, b = static_cast<size_t>(ib) * 3u, c = static_cast<size_t>(ic) * 3u;
        const double u = std::sqrt(nextRand());
        const double v = nextRand();
        const double w0 = 1.0 - u, w1 = u * (1.0 - v), w2 = u * v;
        const double ax = posPtr[a], ay = posPtr[a + 1], az = posPtr[a + 2];
        const double bx = posPtr[b], by = posPtr[b + 1], bz = posPtr[b + 2];
        const double cx = posPtr[c], cy = posPtr[c + 1], cz = posPtr[c + 2];
        const double ux = bx - ax, uy = by - ay, uz = bz - az;
        const double vx = cx - ax, vy = cy - ay, vz = cz - az;
        const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        const double len = std::sqrt(nx * nx + ny * ny + nz * nz);
        const size_t o = static_cast<size_t>(i) * 6u;
        dst[o + 0] = ax * w0 + bx * w1 + cx * w2;
        dst[o + 1] = ay * w0 + by * w1 + cy * w2;
        dst[o + 2] = az * w0 + bz * w1 + cz * w2;
        dst[o + 3] = nx / len;
        dst[o + 4] = ny / len;
        dst[o + 5] = nz / len;
    }
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 7. FastPatch Unique-Edge & Wire-Mask Packer
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_fast_patch_wire_pack(
    const uint32_t* indicesPtr, uint32_t triCount,
    const uint32_t* cageEdgePairsPtr, const uint32_t* cageEdgeRefsPtr, uint32_t cagePairCount) {
    setLastError("");
    if ((triCount > 0u && !readableRange(indicesPtr, static_cast<size_t>(triCount) * 3u, sizeof(uint32_t), alignof(uint32_t))) ||
        (cagePairCount > 0u && (!readableRange(cageEdgePairsPtr, static_cast<size_t>(cagePairCount) * 2u, sizeof(uint32_t), alignof(uint32_t)) ||
                                !readableRange(cageEdgeRefsPtr, static_cast<size_t>(cagePairCount) * 2u, sizeof(uint32_t), alignof(uint32_t))))) {
        setLastError("Invalid FastPatch wire pack buffers");
        return 0u;
    }

    auto slot = std::make_unique<FastPatchWireSlot>();
    FlatMapU64ToU64 cageMap(cagePairCount);
    for (uint32_t i = 0; i < cagePairCount; ++i) {
        const uint64_t k = packUndirectedEdge(cageEdgePairsPtr[i * 2u], cageEdgePairsPtr[i * 2u + 1u]);
        const uint64_t ref = (static_cast<uint64_t>(cageEdgeRefsPtr[i * 2u]) << 32) |
                             static_cast<uint64_t>(cageEdgeRefsPtr[i * 2u + 1u]);
        cageMap.insert(k, ref, true);
    }

    // Reserve approximate unique edge count (~1.5x triCount for closed mesh)
    const size_t estEdges = std::max<size_t>(16u, static_cast<size_t>(triCount) * 2u);
    FlatMapU64ToU64 edgeMap(estEdges);
    slot->lines.reserve(estEdges * 2u);
    slot->triWireFlags.resize(triCount, 0u);

    uint32_t uniqueEdges = 0u;
    for (uint32_t f = 0; f < triCount; ++f) {
        const uint32_t a = indicesPtr[f * 3u];
        const uint32_t b = indicesPtr[f * 3u + 1u];
        const uint32_t c = indicesPtr[f * 3u + 2u];
        const uint64_t k0 = packUndirectedEdge(b, c);
        const uint64_t k1 = packUndirectedEdge(c, a);
        const uint64_t k2 = packUndirectedEdge(a, b);
        uint32_t mask = 0u;
        if (cageMap.find(k0)) mask |= 1u;
        if (cageMap.find(k1)) mask |= 2u;
        if (cageMap.find(k2)) mask |= 4u;
        slot->triWireFlags[f] = mask;

        const uint32_t eu[3] = {b, c, a};
        const uint32_t ev[3] = {c, a, b};
        const uint64_t ek[3] = {k0, k1, k2};
        for (int s = 0; s < 3; ++s) {
            if (edgeMap.insert(ek[s], uniqueEdges, false)) {
                const uint32_t u = eu[s], v = ev[s];
                slot->lines.push_back(u < v ? u : v);
                slot->lines.push_back(u < v ? v : u);
                ++uniqueEdges;
            }
        }
    }

    const uint32_t blocks = (uniqueEdges + 31u) / 32u;
    slot->wireMasks.assign(1u + static_cast<size_t>(triCount) + static_cast<size_t>(blocks) * 2u, 0u);
    slot->wireMasks[0] = 1u;
    if (triCount > 0u) {
        std::memcpy(slot->wireMasks.data() + 1u, slot->triWireFlags.data(), static_cast<size_t>(triCount) * sizeof(uint32_t));
    }

    std::vector<uint32_t> cageLineIndices;
    cageLineIndices.reserve(static_cast<size_t>(cagePairCount) * 2u);
    slot->cageSubEdges.reserve(static_cast<size_t>(cagePairCount) * 3u);
    for (uint32_t e = 0; e < uniqueEdges; ++e) {
        const uint64_t k = packUndirectedEdge(slot->lines[e * 2u], slot->lines[e * 2u + 1u]);
        uint64_t ref = 0u;
        if (cageMap.find(k, &ref)) {
            slot->wireMasks[1u + triCount + (e >> 5u)] |= (1u << (e & 31u));
            cageLineIndices.push_back(e * 2u);
            cageLineIndices.push_back(e * 2u + 1u);
            slot->cageSubEdges.push_back(e);
            slot->cageSubEdges.push_back(static_cast<uint32_t>(ref >> 32));
            slot->cageSubEdges.push_back(static_cast<uint32_t>(ref & 0xffffffffu));
        }
    }

    slot->lineStream.resize(5u + cageLineIndices.size(), 0u);
    slot->lineStream[0] = static_cast<uint32_t>(cageLineIndices.size());
    slot->lineStream[1] = 1u;
    if (!cageLineIndices.empty()) {
        std::memcpy(slot->lineStream.data() + 5u, cageLineIndices.data(), cageLineIndices.size() * sizeof(uint32_t));
    }

    WasmFastPatchWireHeader& h = slot->header;
    h.uniqueEdges = uniqueEdges;
    h.triCount = triCount;
    h.wireMasksLen = static_cast<uint32_t>(slot->wireMasks.size());
    h.lineStreamLen = static_cast<uint32_t>(slot->lineStream.size());
    h.cageSubEdgeCount = static_cast<uint32_t>(slot->cageSubEdges.size() / 3u);
    h.linesPtr = slot->lines.empty() ? 0u : ptrToU32(slot->lines.data());
    h.triWireFlagsPtr = slot->triWireFlags.empty() ? 0u : ptrToU32(slot->triWireFlags.data());
    h.wireMasksPtr = slot->wireMasks.empty() ? 0u : ptrToU32(slot->wireMasks.data());
    h.lineStreamPtr = slot->lineStream.empty() ? 0u : ptrToU32(slot->lineStream.data());
    h.cageSubEdgesPtr = slot->cageSubEdges.empty() ? 0u : ptrToU32(slot->cageSubEdges.data());

    const uint32_t handle = gNextAccelHandle++;
    gFastPatchWires.emplace(handle, std::move(slot));
    return handle;
}

FRAME_WASM_EXPORT const WasmFastPatchWireHeader* frame_wasm_fast_patch_wire_header(uint32_t handle) {
    auto it = gFastPatchWires.find(handle);
    return it != gFastPatchWires.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_fast_patch_wire_free(uint32_t handle) {
    gFastPatchWires.erase(handle);
}

// =============================================================================
// 8. Mesh UV Unwrap (6 Web methods) & UV Stats
// =============================================================================

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_unwrap_mesh(
    const float* posPtr, uint32_t vertCount,
    const uint32_t* idxPtr, uint32_t triCount,
    const uint32_t* subsetFacesPtr, uint32_t subsetCount,
    uint32_t method, uint32_t axis, double padding, double scale) {
    setLastError("");
    if (vertCount == 0u || triCount == 0u || !std::isfinite(padding) || !std::isfinite(scale) || !(scale > 0.0) ||
        !readableRange(posPtr, static_cast<size_t>(vertCount) * 3u, sizeof(float), alignof(float)) ||
        !readableRange(idxPtr, static_cast<size_t>(triCount) * 3u, sizeof(uint32_t), alignof(uint32_t)) ||
        (subsetFacesPtr && !readableRange(subsetFacesPtr, subsetCount, sizeof(uint32_t), alignof(uint32_t)))) {
        setLastError("Invalid UV unwrap inputs");
        return 0u;
    }
    const uint32_t count = subsetFacesPtr ? subsetCount : triCount;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
        if (f >= triCount) { setLastError("Invalid face index"); return 0u; }
        if (idxPtr[f * 3u] >= vertCount || idxPtr[f * 3u + 1u] >= vertCount || idxPtr[f * 3u + 2u] >= vertCount) {
            setLastError("UV unwrap mesh index out of bounds");
            return 0u;
        }
    }

    std::vector<uint8_t> out(static_cast<size_t>(count) * 6u * sizeof(float));
    float* dst = reinterpret_cast<float*>(out.data());
    if (count == 0u) return storeBytesResult(std::move(out));

    // method: 0=atlas, 1=box, 2=planar, 3=cylindrical, 4=spherical, 5=grid
    if (method == 5u) {
        const uint32_t cols = std::max(1u, static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<double>(count)))));
        const uint32_t rows = std::max(1u, static_cast<uint32_t>(std::ceil(static_cast<double>(count) / static_cast<double>(cols))));
        const double pad = std::max(0.0, std::min(0.4, padding));
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t col = i % cols, row = i / cols;
            const double u0 = (static_cast<double>(col) + pad) / cols;
            const double u1 = (static_cast<double>(col) + 1.0 - pad) / cols;
            const double v0 = (static_cast<double>(row) + pad) / rows;
            const double v1 = (static_cast<double>(row) + 1.0 - pad) / rows;
            const size_t o = static_cast<size_t>(i) * 6u;
            dst[o + 0] = static_cast<float>(u0); dst[o + 1] = static_cast<float>(v0);
            dst[o + 2] = static_cast<float>(u1); dst[o + 3] = static_cast<float>(v0);
            dst[o + 4] = static_cast<float>((u0 + u1) * 0.5); dst[o + 5] = static_cast<float>(v1);
        }
        return storeBytesResult(std::move(out));
    }

    if (method == 0u) {
        // Atlas: project each triangle to local 2D plane + shelf pack preserving relative 3D scale
        struct Rect { uint32_t idx; double minX, minY, w, h; };
        std::vector<double> charts(static_cast<size_t>(count) * 6u);
        std::vector<Rect> rects(count);
        double totalArea = 0.0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
            double p[3][3];
            for (int k = 0; k < 3; ++k) {
                const size_t vi = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
                p[k][0] = posPtr[vi]; p[k][1] = posPtr[vi + 1]; p[k][2] = posPtr[vi + 2];
            }
            double nx = 0, ny = 0, nz = 0;
            for (int k = 0; k < 3; ++k) {
                const int nk = (k + 1) % 3;
                nx += (p[k][1] - p[nk][1]) * (p[k][2] + p[nk][2]);
                ny += (p[k][2] - p[nk][2]) * (p[k][0] + p[nk][0]);
                nz += (p[k][0] - p[nk][0]) * (p[k][1] + p[nk][1]);
            }
            const double cx = (p[0][0] + p[1][0] + p[2][0]) / 3.0;
            const double cy = (p[0][1] + p[1][1] + p[2][1]) / 3.0;
            const double cz = (p[0][2] + p[1][2] + p[2][2]) / 3.0;
            const double nLen = std::sqrt(nx * nx + ny * ny + nz * nz);
            double ax, ay, az, bx, by, bz;
            if (nLen < 1e-12) {
                const double dx = p[1][0] - p[0][0], dy = p[1][1] - p[0][1], dz = p[1][2] - p[0][2];
                const double dl = std::sqrt(dx * dx + dy * dy + dz * dz);
                const double invDl = dl > 0.0 ? 1.0 / dl : 1.0;
                ax = dx * invDl; ay = dy * invDl; az = dz * invDl;
                const double tx = std::abs(ax) < 0.9 ? 1.0 : 0.0, ty = std::abs(ax) < 0.9 ? 0.0 : 1.0;
                bx = -az * ty; by = az * tx; bz = ax * ty - ay * tx;
                const double bl = std::sqrt(bx * bx + by * by + bz * bz);
                const double invBl = bl > 0.0 ? 1.0 / bl : 1.0;
                bx *= invBl; by *= invBl; bz *= invBl;
            } else {
                nx /= nLen; ny /= nLen; nz /= nLen;
                ax = p[1][0] - p[0][0]; ay = p[1][1] - p[0][1]; az = p[1][2] - p[0][2];
                const double ad = ax * nx + ay * ny + az * nz;
                ax -= nx * ad; ay -= ny * ad; az -= nz * ad;
                double aL = std::sqrt(ax * ax + ay * ay + az * az);
                if (aL < 1e-10) {
                    const double tx = std::abs(nx) < 0.9 ? 1.0 : 0.0, ty = std::abs(nx) < 0.9 ? 0.0 : 1.0;
                    ax = -nz * ty; ay = nz * tx; az = nx * ty - ny * tx;
                    aL = std::sqrt(ax * ax + ay * ay + az * az);
                    if (aL == 0.0) aL = 1.0;
                }
                ax /= aL; ay /= aL; az /= aL;
                bx = ny * az - nz * ay; by = nz * ax - nx * az; bz = nx * ay - ny * ax;
            }
            const size_t o = static_cast<size_t>(i) * 6u;
            double minX = std::numeric_limits<double>::infinity(), minY = minX;
            double maxX = -minX, maxY = -minX;
            for (int k = 0; k < 3; ++k) {
                const double rx = p[k][0] - cx, ry = p[k][1] - cy, rz = p[k][2] - cz;
                const double u = rx * ax + ry * ay + rz * az;
                const double v = rx * bx + ry * by + rz * bz;
                charts[o + k * 2] = u;
                charts[o + k * 2 + 1] = v;
                if (u < minX) minX = u; if (u > maxX) maxX = u;
                if (v < minY) minY = v; if (v > maxY) maxY = v;
            }
            const double w = std::max(1e-5, maxX - minX);
            const double h = std::max(1e-5, maxY - minY);
            rects[i] = {i, minX, minY, w, h};
            totalArea += w * h;
        }
        const double targetSide = std::max(1e-4, std::sqrt(totalArea) * 1.18);
        const double padWorld = targetSide * std::max(0.0, std::min(0.2, padding));
        std::stable_sort(rects.begin(), rects.end(), [](const Rect& a, const Rect& b) {
            if (a.h != b.h) return a.h > b.h;
            return a.w > b.w;
        });
        std::vector<double> ox(count), oy(count);
        double x = padWorld, y = padWorld, rowH = 0.0, maxW = padWorld, maxH = padWorld;
        for (const Rect& r : rects) {
            if (x > padWorld && x + r.w + padWorld > targetSide) {
                x = padWorld; y += rowH + padWorld; rowH = 0.0;
            }
            ox[r.idx] = x - r.minX;
            oy[r.idx] = y - r.minY;
            x += r.w + padWorld;
            if (r.h > rowH) rowH = r.h;
            if (x > maxW) maxW = x;
            if (y + rowH + padWorld > maxH) maxH = y + rowH + padWorld;
        }
        const double side = std::max({maxW, maxH, 1e-5});
        const double invSide = 1.0 / side;
        for (uint32_t i = 0; i < count; ++i) {
            const size_t o = static_cast<size_t>(i) * 6u;
            for (int k = 0; k < 3; ++k) {
                dst[o + k * 2]     = static_cast<float>((charts[o + k * 2]     + ox[i]) * invSide);
                dst[o + k * 2 + 1] = static_cast<float>((charts[o + k * 2 + 1] + oy[i]) * invSide);
            }
        }
        return storeBytesResult(std::move(out));
    }

    // Compute global bounding box over subset
    double bMin[3] = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    double bMax[3] = {-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
        for (int k = 0; k < 3; ++k) {
            const size_t vi = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
            for (int a = 0; a < 3; ++a) {
                const double v = posPtr[vi + a];
                if (v < bMin[a]) bMin[a] = v;
                if (v > bMax[a]) bMax[a] = v;
            }
        }
    }
    const double center[3] = {(bMin[0] + bMax[0]) * 0.5, (bMin[1] + bMax[1]) * 0.5, (bMin[2] + bMax[2]) * 0.5};
    const double span[3] = {std::max(1e-5, bMax[0] - bMin[0]), std::max(1e-5, bMax[1] - bMin[1]), std::max(1e-5, bMax[2] - bMin[2])};

    if (method == 2u) {
        // Planar: axis 0='x', 1='y', 2='z'
        const int ui = (axis == 0u) ? 2 : 0;
        const int vi = (axis == 1u) ? 2 : 1;
        const double denom = std::max(span[ui], span[vi]) / scale;
        const double pad = std::max(0.0, std::min(0.4, padding));
        const double avail = 1.0 - 2.0 * pad;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
            const size_t o = static_cast<size_t>(i) * 6u;
            for (int k = 0; k < 3; ++k) {
                const size_t pIdx = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
                const double u = pad + ((posPtr[pIdx + ui] - bMin[ui]) / denom) * avail;
                const double v = pad + (1.0 - (posPtr[pIdx + vi] - bMin[vi]) / denom) * avail;
                dst[o + k * 2] = static_cast<float>(u);
                dst[o + k * 2 + 1] = static_cast<float>(v);
            }
        }
        return storeBytesResult(std::move(out));
    }

    if (method == 1u) {
        // Box 3x2 non-overlapping tiles
        const double pad = std::max(0.0, std::min(0.2, padding));
        const double sMax = std::max({span[0], span[1], span[2]}) / scale;
        const double tw = (1.0 - 4.0 * pad) / 3.0;
        const double th = (1.0 - 3.0 * pad) / 2.0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
            double p[3][3];
            for (int k = 0; k < 3; ++k) {
                const size_t vi = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
                p[k][0] = posPtr[vi]; p[k][1] = posPtr[vi + 1]; p[k][2] = posPtr[vi + 2];
            }
            double nx = 0, ny = 0, nz = 0;
            for (int k = 0; k < 3; ++k) {
                const int nk = (k + 1) % 3;
                nx += (p[k][1] - p[nk][1]) * (p[k][2] + p[nk][2]);
                ny += (p[k][2] - p[nk][2]) * (p[k][0] + p[nk][0]);
                nz += (p[k][0] - p[nk][0]) * (p[k][1] + p[nk][1]);
            }
            const double ax = std::abs(nx), ay = std::abs(ny), az = std::abs(nz);
            int tile = 0;
            if (ax >= ay && ax >= az) tile = nx >= 0 ? 0 : 1;
            else if (ay >= az) tile = ny >= 0 ? 2 : 3;
            else tile = nz >= 0 ? 4 : 5;
            const double ox = pad + (tile % 3) * (tw + pad);
            const double oy = pad + (tile / 3) * (th + pad);
            const size_t o = static_cast<size_t>(i) * 6u;
            for (int k = 0; k < 3; ++k) {
                double u, v;
                if (tile == 0)      { u = (bMax[2] - p[k][2]) / sMax; v = (bMax[1] - p[k][1]) / sMax; }
                else if (tile == 1) { u = (p[k][2] - bMin[2]) / sMax; v = (bMax[1] - p[k][1]) / sMax; }
                else if (tile == 2) { u = (p[k][0] - bMin[0]) / sMax; v = (p[k][2] - bMin[2]) / sMax; }
                else if (tile == 3) { u = (p[k][0] - bMin[0]) / sMax; v = (bMax[2] - p[k][2]) / sMax; }
                else if (tile == 4) { u = (p[k][0] - bMin[0]) / sMax; v = (bMax[1] - p[k][1]) / sMax; }
                else                { u = (bMax[0] - p[k][0]) / sMax; v = (bMax[1] - p[k][1]) / sMax; }
                dst[o + k * 2] = static_cast<float>(ox + u * tw);
                dst[o + k * 2 + 1] = static_cast<float>(oy + v * th);
            }
        }
        return storeBytesResult(std::move(out));
    }

    if (method == 3u || method == 4u) {
        // Cylindrical (3) or Spherical (4)
        const int ai = (axis == 0u) ? 0 : (axis == 2u ? 2 : 1);
        const int bi = (ai + 1) % 3, ci = (ai + 2) % 3;
        const bool spherical = (method == 4u);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t f = subsetFacesPtr ? subsetFacesPtr[i] : i;
            double uu[3], vv[3];
            double minU = std::numeric_limits<double>::infinity(), maxU = -std::numeric_limits<double>::infinity();
            for (int k = 0; k < 3; ++k) {
                const size_t vi = static_cast<size_t>(idxPtr[f * 3u + k]) * 3u;
                const double dx = posPtr[vi + bi] - center[bi];
                const double dy = posPtr[vi + ai] - center[ai];
                const double dz = posPtr[vi + ci] - center[ci];
                double u = std::fmod(std::atan2(dz, dx) / kTwoPi + 1.0, 1.0);
                if (u < 0.0) u += 1.0;
                double v;
                if (spherical) {
                    const double len = std::max(1e-6, std::sqrt(dx * dx + dy * dy + dz * dz));
                    v = 0.5 - std::asin(std::max(-1.0, std::min(1.0, dy / len))) / kPi;
                } else {
                    v = 1.0 - (posPtr[vi + ai] - bMin[ai]) / span[ai];
                }
                uu[k] = u * scale;
                vv[k] = v * scale;
                if (uu[k] < minU) minU = uu[k];
                if (uu[k] > maxU) maxU = uu[k];
            }
            if (maxU - minU > 0.5 * scale) {
                for (int k = 0; k < 3; ++k) if (uu[k] < 0.5 * scale) uu[k] += scale;
            }
            const size_t o = static_cast<size_t>(i) * 6u;
            for (int k = 0; k < 3; ++k) {
                dst[o + k * 2] = static_cast<float>(uu[k]);
                dst[o + k * 2 + 1] = static_cast<float>(vv[k]);
            }
        }
        return storeBytesResult(std::move(out));
    }

    setLastError("Unsupported UV unwrap method");
    return 0u;
}

FRAME_WASM_EXPORT uint32_t frame_wasm_uv_stats(const float* uvPtr, uint32_t triCount) {
    setLastError("");
    if (triCount > 0u && (!uvPtr || !readableRange(uvPtr, static_cast<size_t>(triCount) * 6u, sizeof(float), alignof(float)))) {
        setLastError("Invalid UV stats buffer");
        return 0u;
    }
    std::vector<uint8_t> out(9u * sizeof(double), 0u);
    double* res = reinterpret_cast<double*>(out.data());
    if (triCount == 0u) {
        res[0] = 0.0; res[1] = 0.0; res[2] = 0.0; res[3] = 1.0; res[4] = 1.0;
        return storeBytesResult(std::move(out));
    }

    std::vector<uint32_t> parent(triCount);
    for (uint32_t i = 0; i < triCount; ++i) parent[i] = i;
    auto findRoot = [&](uint32_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    auto unite = [&](uint32_t a, uint32_t b) {
        a = findRoot(a); b = findRoot(b);
        if (a != b) parent[a] = b;
    };

    FlatMapU64ToU64 vertToIsland(static_cast<size_t>(triCount) * 2u);
    double minU = std::numeric_limits<double>::infinity(), minV = minU;
    double maxU = -minU, maxV = -minU;
    double area = 0.0;
    uint32_t flipped = 0u, outOfRange = 0u;

    for (uint32_t i = 0; i < triCount; ++i) {
        const size_t o = static_cast<size_t>(i) * 6u;
        const double u[3] = {uvPtr[o], uvPtr[o + 2], uvPtr[o + 4]};
        const double v[3] = {uvPtr[o + 1], uvPtr[o + 3], uvPtr[o + 5]};
        double signed2 = 0.0;
        for (int k = 0; k < 3; ++k) {
            const int nk = (k + 1) % 3;
            const double pu = u[k], pv = v[k];
            if (pu < minU) minU = pu; if (pu > maxU) maxU = pu;
            if (pv < minV) minV = pv; if (pv > maxV) maxV = pv;
            if (pu < -1e-5 || pu > 1.0 + 1e-5 || pv < -1e-5 || pv > 1.0 + 1e-5) ++outOfRange;
            signed2 += pu * v[nk] - u[nk] * pv;
            const int32_t qu = static_cast<int32_t>(std::floor(pu * 1e5 + 0.5));
            const int32_t qv = static_cast<int32_t>(std::floor(pv * 1e5 + 0.5));
            const uint64_t vk = (static_cast<uint64_t>(static_cast<uint32_t>(qu)) << 32) |
                                static_cast<uint64_t>(static_cast<uint32_t>(qv));
            uint64_t prev = 0u;
            if (!vertToIsland.insert(vk, i, false, &prev)) {
                unite(static_cast<uint32_t>(prev), i);
            }
        }
        const double signedArea = signed2 * 0.5;
        if (signedArea < -1e-10) ++flipped;
        area += std::abs(signedArea);
    }

    uint32_t islands = 0u;
    for (uint32_t i = 0; i < triCount; ++i) {
        if (findRoot(i) == i) ++islands;
    }
    const bool finiteBounds = std::isfinite(minU);
    res[0] = finiteBounds ? 1.0 : 0.0;
    res[1] = finiteBounds ? minU : 0.0;
    res[2] = finiteBounds ? minV : 0.0;
    res[3] = finiteBounds ? maxU : 1.0;
    res[4] = finiteBounds ? maxV : 1.0;
    res[5] = area;
    res[6] = static_cast<double>(flipped);
    res[7] = static_cast<double>(outOfRange);
    res[8] = static_cast<double>(islands);
    return storeBytesResult(std::move(out));
}

// =============================================================================
// 9. Zero-Copy Web-Contract PLY / VTK / OBJ Importers
// =============================================================================

namespace {

enum class ScalarType : uint8_t {
    Invalid = 0,
    I8, U8, I16, U16, I32, U32, I64, U64, F32, F64
};

struct ScalarSpec {
    ScalarType type = ScalarType::Invalid;
    uint8_t bytes = 0;
    bool isFloat = false;
    bool isUnsigned = false;
    double minVal = 0.0;
    double maxVal = 0.0;
};

ScalarSpec parsePlyScalarType(std::string_view s) {
    if (s == "char" || s == "int8")      return {ScalarType::I8,  1, false, false, -128.0, 127.0};
    if (s == "uchar" || s == "uint8")    return {ScalarType::U8,  1, false, true,  0.0, 255.0};
    if (s == "short" || s == "int16")    return {ScalarType::I16, 2, false, false, -32768.0, 32767.0};
    if (s == "ushort" || s == "uint16")  return {ScalarType::U16, 2, false, true,  0.0, 65535.0};
    if (s == "int" || s == "int32")      return {ScalarType::I32, 4, false, false, -2147483648.0, 2147483647.0};
    if (s == "uint" || s == "uint32")    return {ScalarType::U32, 4, false, true,  0.0, 4294967295.0};
    if (s == "float" || s == "float32")  return {ScalarType::F32, 4, true,  false, 0.0, 0.0};
    if (s == "double" || s == "float64") return {ScalarType::F64, 8, true,  false, 0.0, 0.0};
    return {};
}

ScalarSpec parseVtkScalarType(std::string_view s) {
    if (s == "float")          return {ScalarType::F32, 4, true,  false, 0.0, 0.0};
    if (s == "double")         return {ScalarType::F64, 8, true,  false, 0.0, 0.0};
    if (s == "int" || s == "vtktypeint32") return {ScalarType::I32, 4, false, false, -2147483648.0, 2147483647.0};
    if (s == "unsigned_int")   return {ScalarType::U32, 4, false, true,  0.0, 4294967295.0};
    if (s == "short")          return {ScalarType::I16, 2, false, false, -32768.0, 32767.0};
    if (s == "unsigned_short") return {ScalarType::U16, 2, false, true,  0.0, 65535.0};
    if (s == "char")           return {ScalarType::I8,  1, false, false, -128.0, 127.0};
    if (s == "unsigned_char")  return {ScalarType::U8,  1, false, true,  0.0, 255.0};
    if (s == "vtktypeint64")   return {ScalarType::I64, 8, false, false, -9007199254740991.0, 9007199254740991.0};
    if (s == "vtktypeuint64")  return {ScalarType::U64, 8, false, true,  0.0, 9007199254740991.0};
    return {};
}

inline bool readBinaryScalar(const uint8_t* data, size_t len, size_t& offset, const ScalarSpec& spec, bool le, double& out) {
    if (offset + spec.bytes > len) return false;
    const uint8_t* p = data + offset;
    offset += spec.bytes;
    switch (spec.type) {
    case ScalarType::I8:  out = static_cast<double>(static_cast<int8_t>(p[0])); return true;
    case ScalarType::U8:  out = static_cast<double>(p[0]); return true;
    case ScalarType::I16: out = static_cast<double>(static_cast<int16_t>(loadU16(p, le))); return true;
    case ScalarType::U16: out = static_cast<double>(loadU16(p, le)); return true;
    case ScalarType::I32: out = static_cast<double>(static_cast<int32_t>(loadU32(p, le))); return true;
    case ScalarType::U32: out = static_cast<double>(loadU32(p, le)); return true;
    case ScalarType::I64: {
        const int64_t v = static_cast<int64_t>(loadU64(p, le));
        out = static_cast<double>(v);
        return std::abs(out) <= 9007199254740991.0;
    }
    case ScalarType::U64: {
        const uint64_t v = loadU64(p, le);
        out = static_cast<double>(v);
        return v <= 9007199254740991ull;
    }
    case ScalarType::F32: out = static_cast<double>(loadF32(p, le)); return std::isfinite(out);
    case ScalarType::F64: out = loadF64(p, le); return std::isfinite(out);
    default: return false;
    }
}

inline bool readAsciiToken(const uint8_t* data, size_t len, size_t& at, const char*& ptr, size_t& tlen) {
    while (at < len && data[at] <= 32u) ++at;
    const size_t start = at;
    while (at < len && data[at] > 32u) ++at;
    if (start == at) return false;
    ptr = reinterpret_cast<const char*>(data + start);
    tlen = at - start;
    return true;
}

} // namespace

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_ply(const uint8_t* dataPtr, uint32_t byteLen) {
    setLastError("");
    if (!dataPtr || byteLen == 0u || !readableRange(dataPtr, byteLen, 1u)) {
        setLastError("Missing PLY header");
        return 0u;
    }
    size_t offset = 0u;
    std::vector<std::string_view> headerLines;
    bool foundEnd = false;
    while (offset < byteLen) {
        const void* nl = std::memchr(dataPtr + offset, '\n', byteLen - offset);
        if (!nl) break;
        const size_t end = static_cast<size_t>(static_cast<const uint8_t*>(nl) - dataPtr);
        if (end > 1048576u) { setLastError("Missing PLY header"); return 0u; }
        size_t lineLen = end - offset;
        if (lineLen > 0u && dataPtr[offset + lineLen - 1u] == '\r') --lineLen;
        std::string_view line(reinterpret_cast<const char*>(dataPtr + offset), lineLen);
        headerLines.push_back(line);
        offset = end + 1u;
        if (line == "end_header") { foundEnd = true; break; }
    }
    if (!foundEnd || headerLines.empty()) { setLastError("Missing PLY header"); return 0u; }
    if (headerLines[0] != "ply") { setLastError("Invalid PLY signature"); return 0u; }

    enum class PlyFmt { None, Ascii, BinLE, BinBE } fmt = PlyFmt::None;
    struct PlyProp {
        ScalarSpec type;
        ScalarSpec countType;
        bool isList = false;
        std::string_view name;
        int8_t xyzAxis = -1; // 0=x, 1=y, 2=z (when inside vertex element)
        bool isFaceIndices = false;
    };
    struct PlyElem {
        std::string_view name;
        uint32_t count = 0u;
        bool isVertex = false;
        bool isFace = false;
        std::vector<PlyProp> props;
    };

    std::vector<PlyElem> elements;
    std::vector<std::string_view> tok;
    for (size_t li = 1; li + 1u < headerLines.size(); ++li) {
        splitWS(trimWS(headerLines[li]), tok);
        if (tok.empty() || tok[0] == "comment" || tok[0] == "obj_info") continue;
        if (tok[0] == "format") {
            if (fmt != PlyFmt::None || tok.size() < 3u || tok[2] != "1.0") {
                setLastError("Unsupported PLY format"); return 0u;
            }
            if (tok[1] == "ascii") fmt = PlyFmt::Ascii;
            else if (tok[1] == "binary_little_endian") fmt = PlyFmt::BinLE;
            else if (tok[1] == "binary_big_endian") fmt = PlyFmt::BinBE;
            else { setLastError("Unsupported PLY format"); return 0u; }
        } else if (tok[0] == "element") {
            if (tok.size() < 3u) { setLastError("Invalid PLY element count"); return 0u; }
            int64_t cnt = -1;
            if (!parseStrictInt64(tok[2].data(), tok[2].size(), cnt) || cnt < 0 || cnt > 100000000) {
                setLastError("Invalid PLY element count"); return 0u;
            }
            for (const auto& e : elements) {
                if (e.name == tok[1]) { setLastError("Invalid PLY element count"); return 0u; }
            }
            PlyElem el{};
            el.name = tok[1];
            el.count = static_cast<uint32_t>(cnt);
            el.isVertex = (el.name == "vertex");
            el.isFace = (el.name == "face");
            elements.push_back(std::move(el));
        } else if (tok[0] == "property") {
            if (elements.empty()) { setLastError("PLY property has no element"); return 0u; }
            auto& cur = elements.back();
            PlyProp pr{};
            if (tok.size() >= 2u && tok[1] == "list") {
                if (tok.size() < 5u) { setLastError("Invalid PLY property"); return 0u; }
                pr.isList = true;
                pr.countType = parsePlyScalarType(tok[2]);
                pr.type = parsePlyScalarType(tok[3]);
                pr.name = tok[4];
                if (pr.countType.type == ScalarType::Invalid || pr.countType.isFloat || pr.type.type == ScalarType::Invalid || pr.name.empty()) {
                    setLastError("Invalid PLY property"); return 0u;
                }
            } else {
                if (tok.size() < 3u) { setLastError("Invalid PLY property"); return 0u; }
                pr.type = parsePlyScalarType(tok[1]);
                pr.name = tok[2];
                if (pr.type.type == ScalarType::Invalid || pr.name.empty()) {
                    setLastError("Invalid PLY property"); return 0u;
                }
            }
            for (const auto& existing : cur.props) {
                if (existing.name == pr.name) { setLastError("Invalid PLY property"); return 0u; }
            }
            if (cur.isVertex && !pr.isList) {
                if (pr.name == "x") pr.xyzAxis = 0;
                else if (pr.name == "y") pr.xyzAxis = 1;
                else if (pr.name == "z") pr.xyzAxis = 2;
            }
            if (cur.isFace && pr.isList && (pr.name == "vertex_indices" || pr.name == "vertex_index")) {
                pr.isFaceIndices = true;
            }
            cur.props.push_back(pr);
        }
    }

    const PlyElem* ve = nullptr;
    const PlyElem* fe = nullptr;
    for (const auto& e : elements) {
        if (e.isVertex) ve = &e;
        if (e.isFace) fe = &e;
    }
    if (fmt == PlyFmt::None || !ve || !fe || fe->count == 0u) {
        setLastError("PLY needs vertices and polygon faces"); return 0u;
    }
    bool hasX = false, hasY = false, hasZ = false;
    for (const auto& p : ve->props) {
        if (p.xyzAxis == 0) hasX = true;
        else if (p.xyzAxis == 1) hasY = true;
        else if (p.xyzAxis == 2) hasZ = true;
    }
    uint32_t faceIdxProps = 0u;
    for (const auto& p : fe->props) if (p.isFaceIndices) ++faceIdxProps;
    if (!hasX || !hasY || !hasZ || faceIdxProps != 1u) {
        setLastError("PLY needs vertices and polygon faces"); return 0u;
    }

    const bool ascii = (fmt == PlyFmt::Ascii);
    const bool le = (fmt == PlyFmt::BinLE);
    uint64_t minBytes = 0u;
    for (const auto& e : elements) {
        uint64_t rowMin = 0u;
        for (const auto& p : e.props) {
            rowMin += ascii ? 1u : (p.isList ? p.countType.bytes : p.type.bytes);
        }
        minBytes += static_cast<uint64_t>(e.count) * rowMin;
    }
    if (minBytes > byteLen - offset) {
        setLastError("Truncated PLY elements"); return 0u;
    }

    auto slot = std::make_unique<ParsedMeshSlot>();
    slot->vertices.resize(static_cast<size_t>(ve->count) * 3u, 0.0f);
    std::vector<uint32_t> starts(static_cast<size_t>(fe->count) + 1u, 0u);
    std::vector<uint32_t> faceData;
    faceData.reserve(static_cast<size_t>(fe->count) * 3u);
    uint32_t faceCount = 0u;

    size_t cursor = offset;
    auto readScalar = [&](const ScalarSpec& spec, double& val) -> bool {
        if (ascii) {
            const char* tp = nullptr; size_t tl = 0u;
            if (!readAsciiToken(dataPtr, byteLen, cursor, tp, tl)) {
                setLastError("Truncated PLY"); return false;
            }
            if (!parseStrictDouble(tp, tl, val)) {
                setLastError("Invalid PLY scalar"); return false;
            }
        } else {
            if (cursor + spec.bytes > byteLen) {
                setLastError("Truncated PLY");
                return false;
            }
            if (!readBinaryScalar(dataPtr, byteLen, cursor, spec, le, val)) {
                setLastError("Invalid PLY scalar");
                return false;
            }
        }
        if (!spec.isFloat) {
            if (std::trunc(val) != val || val < spec.minVal || val > spec.maxVal) {
                setLastError("Invalid PLY scalar"); return false;
            }
        }
        return true;
    };

    for (const auto& e : elements) {
        for (uint32_t i = 0; i < e.count; ++i) {
            for (const auto& p : e.props) {
                if (p.isList) {
                    double nVal = 0.0;
                    if (!readScalar(p.countType, nVal)) return 0u;
                    if (nVal < 0.0 || nVal > 1000000.0) { setLastError("Invalid PLY list length"); return 0u; }
                    const uint32_t n = static_cast<uint32_t>(nVal);
                    const uint32_t startUsed = static_cast<uint32_t>(faceData.size());
                    bool valid = (n >= 3u);
                    for (uint32_t j = 0; j < n; ++j) {
                        double vVal = 0.0;
                        if (!readScalar(p.type, vVal)) return 0u;
                        if (p.isFaceIndices) {
                            if (std::trunc(vVal) != vVal || vVal < 0.0 || vVal >= static_cast<double>(ve->count)) {
                                valid = false;
                            } else if (valid) {
                                faceData.push_back(static_cast<uint32_t>(vVal));
                            }
                        }
                    }
                    if (p.isFaceIndices) {
                        if (valid) {
                            starts[faceCount] = startUsed;
                            starts[++faceCount] = static_cast<uint32_t>(faceData.size());
                        } else {
                            faceData.resize(startUsed);
                        }
                    }
                } else {
                    double vVal = 0.0;
                    if (!readScalar(p.type, vVal)) return 0u;
                    if (p.xyzAxis >= 0) {
                        const float f = static_cast<float>(vVal);
                        if (!std::isfinite(f)) { setLastError("PLY coordinate exceeds Float32 range"); return 0u; }
                        slot->vertices[static_cast<size_t>(i) * 3u + static_cast<size_t>(p.xyzAxis)] = f;
                    }
                }
            }
        }
    }

    slot->indices.reserve(static_cast<size_t>(faceCount) * 3u);
    std::vector<uint32_t> localTris;
    for (uint32_t f = 0; f < faceCount; ++f) {
        const uint32_t s0 = starts[f], s1 = starts[f + 1u];
        const uint32_t len = s1 - s0;
        const uint32_t* ids = faceData.data() + s0;
        if (len == 3u) {
            if (ids[0] != ids[1] && ids[1] != ids[2] && ids[0] != ids[2]) {
                slot->indices.push_back(ids[0]); slot->indices.push_back(ids[1]); slot->indices.push_back(ids[2]);
            }
        } else if (len > 3u) {
            if (triangulatePolygon3D(slot->vertices.data(), ids, len, localTris)) {
                for (uint32_t li : localTris) slot->indices.push_back(ids[li]);
            } else {
                for (uint32_t j = 1u; j + 1u < len; ++j) {
                    const uint32_t a = ids[0], b = ids[j], c = ids[j + 1u];
                    if (a != b && b != c && a != c) {
                        slot->indices.push_back(a); slot->indices.push_back(b); slot->indices.push_back(c);
                    }
                }
            }
        }
    }
    if (slot->indices.empty()) {
        setLastError("PLY has no valid polygon faces"); return 0u;
    }
    return storeParsedMesh(std::move(slot));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_vtk(const uint8_t* dataPtr, uint32_t byteLen) {
    setLastError("");
    if (!dataPtr || byteLen == 0u || !readableRange(dataPtr, byteLen, 1u)) {
        setLastError("Truncated VTK");
        return 0u;
    }
    size_t at = 0u;
    auto readLine = [&](std::string_view& out) -> bool {
        if (at >= byteLen) { setLastError("Truncated VTK"); return false; }
        const void* nl = std::memchr(dataPtr + at, '\n', byteLen - at);
        const size_t end = nl ? static_cast<size_t>(static_cast<const uint8_t*>(nl) - dataPtr) : byteLen;
        out = trimWS(std::string_view(reinterpret_cast<const char*>(dataPtr + at), end - at));
        at = std::min<size_t>(end + 1u, byteLen);
        return true;
    };
    auto readNonEmpty = [&](std::string_view& out) -> bool {
        do { if (!readLine(out)) return false; } while (out.empty());
        return true;
    };

    std::string_view line0, line1, line2, line3;
    if (!readLine(line0)) return 0u;
    // Match /^# vtk DataFile Version (\d+(?:\.\d+)?)$/i
    double version = 0.0;
    {
        const std::string_view prefix = "# vtk datafile version ";
        if (line0.size() <= prefix.size()) { setLastError("Invalid VTK signature"); return 0u; }
        for (size_t i = 0; i < prefix.size(); ++i) {
            char c = line0[i];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (c != prefix[i]) { setLastError("Invalid VTK signature"); return 0u; }
        }
        const std::string_view verStr = line0.substr(prefix.size());
        bool dotSeen = false;
        if (verStr.empty() || verStr[0] < '0' || verStr[0] > '9') { setLastError("Invalid VTK signature"); return 0u; }
        for (size_t i = 0; i < verStr.size(); ++i) {
            const char c = verStr[i];
            if (c == '.') {
                if (dotSeen || i + 1u >= verStr.size()) { setLastError("Invalid VTK signature"); return 0u; }
                dotSeen = true;
            } else if (c < '0' || c > '9') {
                setLastError("Invalid VTK signature"); return 0u;
            }
        }
        if (!parseStrictDouble(verStr.data(), verStr.size(), version)) { setLastError("Invalid VTK signature"); return 0u; }
    }
    if (!readLine(line1) || !readLine(line2)) return 0u;
    const bool binary = (line2 == "BINARY");
    if (!binary && line2 != "ASCII") { setLastError("Invalid VTK encoding"); return 0u; }
    if (!readNonEmpty(line3)) return 0u;
    if (line3 != "DATASET POLYDATA") { setLastError("VTK requires POLYDATA"); return 0u; }

    auto parseCount = [&](std::string_view s, uint32_t& out) -> bool {
        if (s.empty()) { setLastError("Invalid VTK count"); return false; }
        for (char c : s) if (c < '0' || c > '9') { setLastError("Invalid VTK count"); return false; }
        int64_t v = 0;
        if (!parseStrictInt64(s.data(), s.size(), v) || v < 0 || v > 100000000 || static_cast<uint64_t>(v) > byteLen) {
            setLastError("Invalid VTK count"); return false;
        }
        out = static_cast<uint32_t>(v);
        return true;
    };

    auto readScalar = [&](const ScalarSpec& spec, double& val) -> bool {
        if (spec.type == ScalarType::Invalid) { setLastError("Unsupported VTK scalar type"); return false; }
        if (binary) {
            if (at + spec.bytes > byteLen) { setLastError("Truncated VTK array"); return false; }
            if (!readBinaryScalar(dataPtr, byteLen, at, spec, false /* big-endian */, val)) {
                setLastError("Invalid VTK scalar"); return false;
            }
        } else {
            const char* tp = nullptr; size_t tl = 0u;
            if (!readAsciiToken(dataPtr, byteLen, at, tp, tl)) { setLastError("Truncated VTK array"); return false; }
            if (!parseStrictDouble(tp, tl, val)) { setLastError("Invalid VTK scalar"); return false; }
        }
        if (!spec.isFloat && (std::trunc(val) != val || std::abs(val) > 9007199254740991.0)) {
            setLastError("Invalid VTK scalar"); return false;
        }
        return true;
    };

    auto slot = std::make_unique<ParsedMeshSlot>();
    bool hasVertices = false;
    uint32_t vertCount = 0u;
    std::vector<std::string_view> tok;
    std::vector<uint32_t> cellIds;
    std::vector<uint32_t> localTris;

    auto emitCell = [&](bool surface, bool isPolygons) {
        if (!surface) return;
        const size_t len = cellIds.size();
        if (len < 3u || len > 1000000u) return;
        if (isPolygons) {
            if (len == 3u) {
                const uint32_t a = cellIds[0], b = cellIds[1], c = cellIds[2];
                if (a != b && b != c && a != c) {
                    slot->indices.push_back(a); slot->indices.push_back(b); slot->indices.push_back(c);
                }
            } else if (triangulatePolygon3D(slot->vertices.data(), cellIds.data(), len, localTris)) {
                for (uint32_t li : localTris) slot->indices.push_back(cellIds[li]);
            } else {
                for (size_t j = 1u; j + 1u < len; ++j) {
                    const uint32_t a = cellIds[0], b = cellIds[j], c = cellIds[j + 1u];
                    if (a != b && b != c && a != c) {
                        slot->indices.push_back(a); slot->indices.push_back(b); slot->indices.push_back(c);
                    }
                }
            }
        } else {
            for (size_t j = 2u; j < len; ++j) {
                const uint32_t a = cellIds[j - 2u + (j & 1u)];
                const uint32_t b = cellIds[j - 1u - (j & 1u)];
                const uint32_t c = cellIds[j];
                if (a != b && b != c && a != c) {
                    slot->indices.push_back(a); slot->indices.push_back(b); slot->indices.push_back(c);
                }
            }
        }
    };

    const ScalarSpec intSpec = parseVtkScalarType("int");
    while (at < byteLen) {
        std::string_view text;
        if (!readLine(text)) return 0u;
        if (text.empty()) continue;
        splitWS(text, tok);
        if (tok.empty()) continue;
        const std::string_view kind = tok[0];
        if (kind == "POINT_DATA" || kind == "CELL_DATA") break;
        if (kind == "POINTS") {
            if (tok.size() < 3u) { setLastError("Invalid VTK points"); return 0u; }
            uint32_t n = 0u;
            if (!parseCount(tok[1], n)) return 0u;
            const ScalarSpec sp = parseVtkScalarType(tok[2]);
            if (hasVertices || n == 0u || sp.type == ScalarType::Invalid ||
                static_cast<uint64_t>(n) * 3u * (binary ? sp.bytes : 1u) > byteLen - at) {
                setLastError("Invalid VTK points"); return 0u;
            }
            hasVertices = true;
            vertCount = n;
            slot->vertices.resize(static_cast<size_t>(n) * 3u);
            for (size_t i = 0; i < slot->vertices.size(); ++i) {
                double val = 0.0;
                if (!readScalar(sp, val)) return 0u;
                const float f = static_cast<float>(val);
                if (!std::isfinite(f)) { setLastError("VTK coordinate exceeds Float32 range"); return 0u; }
                slot->vertices[i] = f;
            }
        } else if (kind == "POLYGONS" || kind == "TRIANGLE_STRIPS" || kind == "LINES" || kind == "VERTICES") {
            if (!hasVertices) { setLastError("VTK cells precede points"); return 0u; }
            if (tok.size() < 3u) { setLastError("Invalid VTK count"); return 0u; }
            uint32_t n = 0u, size = 0u;
            if (!parseCount(tok[1], n) || !parseCount(tok[2], size)) return 0u;
            const bool isPolygons = (kind == "POLYGONS");
            const bool surface = isPolygons || (kind == "TRIANGLE_STRIPS");
            if (version >= 5.0) {
                std::string_view hline;
                if (!readNonEmpty(hline)) return 0u;
                std::vector<std::string_view> htok;
                splitWS(hline, htok);
                if (htok.size() < 2u || htok[0] != "OFFSETS" || n == 0u) { setLastError("Invalid VTK offsets"); return 0u; }
                const ScalarSpec offSpec = parseVtkScalarType(htok[1]);
                if (offSpec.type == ScalarType::Invalid) { setLastError("Invalid VTK offsets"); return 0u; }
                std::vector<uint32_t> offsets(n);
                for (uint32_t i = 0; i < n; ++i) {
                    double v = 0.0;
                    if (!readScalar(offSpec, v)) return 0u;
                    if (std::trunc(v) != v || v < 0.0 || v > static_cast<double>(size) ||
                        (i > 0u && static_cast<uint32_t>(v) < offsets[i - 1u])) {
                        setLastError("Invalid VTK offset"); return 0u;
                    }
                    offsets[i] = static_cast<uint32_t>(v);
                }
                if (offsets[0] != 0u || offsets[n - 1u] != size) { setLastError("Invalid VTK offsets extent"); return 0u; }
                std::string_view cline;
                if (!readNonEmpty(cline)) return 0u;
                std::vector<std::string_view> ctok;
                splitWS(cline, ctok);
                if (ctok.size() < 2u || ctok[0] != "CONNECTIVITY") { setLastError("Invalid VTK connectivity"); return 0u; }
                const ScalarSpec connSpec = parseVtkScalarType(ctok[1]);
                if (connSpec.type == ScalarType::Invalid) { setLastError("Invalid VTK connectivity"); return 0u; }
                for (uint32_t i = 1u; i < n; ++i) {
                    const uint32_t len = offsets[i] - offsets[i - 1u];
                    if (len > 1000000u) { setLastError("VTK cell too large"); return 0u; }
                    cellIds.clear();
                    bool valid = true;
                    for (uint32_t j = 0; j < len; ++j) {
                        double v = 0.0;
                        if (!readScalar(connSpec, v)) return 0u;
                        if (std::trunc(v) != v || v < 0.0 || v >= static_cast<double>(vertCount)) valid = false;
                        else if (valid) cellIds.push_back(static_cast<uint32_t>(v));
                    }
                    if (valid) emitCell(surface, isPolygons);
                }
            } else {
                uint64_t consumed = 0u;
                for (uint32_t i = 0; i < n; ++i) {
                    double lenVal = 0.0;
                    if (!readScalar(intSpec, lenVal)) return 0u;
                    if (std::trunc(lenVal) != lenVal || lenVal < 0.0 || lenVal > 1000000.0 ||
                        consumed + static_cast<uint64_t>(lenVal) + 1u > size) {
                        setLastError("Invalid VTK cell size"); return 0u;
                    }
                    const uint32_t len = static_cast<uint32_t>(lenVal);
                    cellIds.clear();
                    bool valid = true;
                    for (uint32_t j = 0; j < len; ++j) {
                        double v = 0.0;
                        if (!readScalar(intSpec, v)) return 0u;
                        if (std::trunc(v) != v || v < 0.0 || v >= static_cast<double>(vertCount)) valid = false;
                        else if (valid) cellIds.push_back(static_cast<uint32_t>(v));
                    }
                    consumed += static_cast<uint64_t>(len) + 1u;
                    if (valid) emitCell(surface, isPolygons);
                }
                if (consumed != size) { setLastError("Invalid VTK cell extent"); return 0u; }
            }
        } else if (kind == "FIELD") {
            if (tok.size() < 3u) { setLastError("Invalid VTK field"); return 0u; }
            uint32_t n = 0u;
            if (!parseCount(tok[2], n)) return 0u;
            for (uint32_t i = 0; i < n; ++i) {
                std::string_view fline;
                if (!readNonEmpty(fline)) return 0u;
                std::vector<std::string_view> ftok;
                splitWS(fline, ftok);
                if (ftok.size() < 4u) { setLastError("Invalid VTK field"); return 0u; }
                uint32_t c0 = 0u, c1 = 0u;
                if (!parseCount(ftok[1], c0) || !parseCount(ftok[2], c1)) return 0u;
                const uint64_t total = static_cast<uint64_t>(c0) * static_cast<uint64_t>(c1);
                if (total > byteLen - at) { setLastError("Invalid VTK field"); return 0u; }
                const ScalarSpec fsp = parseVtkScalarType(ftok[3]);
                for (uint64_t j = 0; j < total; ++j) {
                    double tmp = 0.0;
                    if (!readScalar(fsp, tmp)) return 0u;
                }
            }
        } else if (kind == "METADATA") {
            std::string_view mline;
            while (at < byteLen) {
                if (!readLine(mline)) return 0u;
                if (mline.empty()) break;
            }
        } else if (hasVertices && !slot->indices.empty()) {
            break;
        } else {
            setLastError("Unsupported VTK geometry directive: " + std::string(kind));
            return 0u;
        }
    }

    if (!hasVertices || slot->indices.empty()) {
        setLastError("VTK has no surface cells"); return 0u;
    }
    return storeParsedMesh(std::move(slot));
}

FRAME_WASM_EXPORT uint32_t frame_wasm_parse_obj(const uint8_t* dataPtr, uint32_t byteLen) {
    setLastError("");
    if (!dataPtr || byteLen == 0u || !readableRange(dataPtr, byteLen, 1u)) {
        setLastError("OBJ has no polygon faces");
        return 0u;
    }

    // Handle backslash line continuations \\\r?\n -> ' ' (only copy if present)
    std::vector<uint8_t> normalized;
    const char* src = reinterpret_cast<const char*>(dataPtr);
    size_t srcLen = byteLen;
    {
        bool hasCont = false;
        for (size_t i = 0; i + 1u < byteLen; ++i) {
            if (dataPtr[i] == '\\' && (dataPtr[i + 1u] == '\n' ||
                                       (dataPtr[i + 1u] == '\r' && i + 2u < byteLen && dataPtr[i + 2u] == '\n'))) {
                hasCont = true;
                break;
            }
        }
        if (hasCont) {
            normalized.reserve(byteLen);
            for (size_t i = 0; i < byteLen; ++i) {
                if (dataPtr[i] == '\\') {
                    if (i + 1u < byteLen && dataPtr[i + 1u] == '\n') {
                        normalized.push_back(' '); i += 1u; continue;
                    }
                    if (i + 2u < byteLen && dataPtr[i + 1u] == '\r' && dataPtr[i + 2u] == '\n') {
                        normalized.push_back(' '); i += 2u; continue;
                    }
                }
                normalized.push_back(dataPtr[i]);
            }
            src = reinterpret_cast<const char*>(normalized.data());
            srcLen = normalized.size();
        }
    }

    struct RawPos { float x, y, z; uint8_t valid; };
    struct RawUv  { float u, v; uint8_t valid; };
    struct MtlRange { uint32_t start, count; std::string name; };

    std::vector<RawPos> positions;
    std::vector<RawUv>  texcoords;
    std::vector<int32_t> vertRemap;
    std::vector<std::string> mtllibs;
    std::vector<MtlRange> ranges;
    std::string activeMtl;
    bool withUV = false;

    auto slot = std::make_unique<ParsedMeshSlot>();
    std::vector<std::string_view> tok;
    struct FaceCorner { uint32_t v; bool hasUv; float u, tv; };
    std::vector<FaceCorner> polygon;
    std::vector<uint32_t> polyVerts;
    std::vector<uint32_t> localTris;

    auto resolveIdx = [](std::string_view s, size_t len) -> int64_t {
        if (s.empty()) return -1;
        int64_t n = 0;
        if (!parseStrictInt64(s.data(), s.size(), n) || n == 0) return -1;
        const int64_t idx = n < 0 ? static_cast<int64_t>(len) + n : n - 1;
        if (idx < 0 || static_cast<uint64_t>(idx) >= len) return -1;
        return idx;
    };

    size_t pos = 0u;
    while (pos < srcLen) {
        const void* nl = std::memchr(src + pos, '\n', srcLen - pos);
        const size_t end = nl ? static_cast<size_t>(static_cast<const char*>(nl) - src) : srcLen;
        std::string_view raw(src + pos, end - pos);
        pos = nl ? (end + 1u) : srcLen;

        // Strip comment '#'
        const size_t hashPos = raw.find('#');
        if (hashPos != std::string_view::npos) raw = raw.substr(0u, hashPos);
        const std::string_view line = trimWS(raw);
        if (line.empty()) continue;

        splitWS(line, tok);
        if (tok.empty()) continue;
        const std::string_view kind = tok[0];

        if (kind == "v") {
            double x = 0, y = 0, z = 0;
            if (tok.size() >= 4u &&
                parseStrictDouble(tok[1].data(), tok[1].size(), x) &&
                parseStrictDouble(tok[2].data(), tok[2].size(), y) &&
                parseStrictDouble(tok[3].data(), tok[3].size(), z)) {
                positions.push_back({static_cast<float>(x), static_cast<float>(y), static_cast<float>(z), 1u});
            } else {
                positions.push_back({0.0f, 0.0f, 0.0f, 0u});
            }
        } else if (kind == "vt") {
            double u = 0, v = 0;
            if (tok.size() >= 3u &&
                parseStrictDouble(tok[1].data(), tok[1].size(), u) &&
                parseStrictDouble(tok[2].data(), tok[2].size(), v)) {
                texcoords.push_back({static_cast<float>(u), static_cast<float>(1.0 - v), 1u});
            } else {
                texcoords.push_back({0.0f, 0.0f, 0u});
            }
        } else if (kind == "mtllib") {
            if (line.size() > 6u) {
                const std::string_view name = trimWS(line.substr(6u));
                if (!name.empty()) mtllibs.emplace_back(name);
            }
        } else if (kind == "usemtl") {
            if (line.size() > 6u) activeMtl = std::string(trimWS(line.substr(6u)));
            else activeMtl.clear();
        } else if (kind == "f") {
            if (tok.size() < 4u) continue;
            polygon.clear();
            bool ok = true;
            for (size_t i = 1u; i < tok.size(); ++i) {
                const std::string_view part = tok[i];
                const size_t s1 = part.find('/');
                const std::string_view f0 = (s1 == std::string_view::npos) ? part : part.substr(0u, s1);
                const int64_t pi = resolveIdx(f0, positions.size());
                if (pi < 0 || !positions[static_cast<size_t>(pi)].valid) { ok = false; break; }
                bool hasT = false;
                float tu = 0.0f, tv = 0.0f;
                if (s1 != std::string_view::npos) {
                    const size_t s2 = part.find('/', s1 + 1u);
                    const std::string_view f1 = (s2 == std::string_view::npos)
                        ? part.substr(s1 + 1u)
                        : part.substr(s1 + 1u, s2 - s1 - 1u);
                    if (!f1.empty()) {
                        const int64_t ti = resolveIdx(f1, texcoords.size());
                        if (ti >= 0 && texcoords[static_cast<size_t>(ti)].valid) {
                            hasT = true;
                            tu = texcoords[static_cast<size_t>(ti)].u;
                            tv = texcoords[static_cast<size_t>(ti)].v;
                        }
                    }
                }
                polygon.push_back({static_cast<uint32_t>(pi), hasT, tu, tv});
            }
            if (!ok) continue;

            if (vertRemap.size() < positions.size()) vertRemap.resize(positions.size(), -1);
            polyVerts.resize(polygon.size());
            for (size_t i = 0; i < polygon.size(); ++i) {
                if (polygon[i].hasUv && !withUV) {
                    withUV = true;
                    slot->uv.assign(slot->indices.size() * 2u, 0.0f);
                }
                const uint32_t origP = polygon[i].v;
                int32_t mapped = vertRemap[origP];
                if (mapped < 0) {
                    mapped = static_cast<int32_t>(slot->vertices.size() / 3u);
                    vertRemap[origP] = mapped;
                    slot->vertices.push_back(positions[origP].x);
                    slot->vertices.push_back(positions[origP].y);
                    slot->vertices.push_back(positions[origP].z);
                }
                polygon[i].v = static_cast<uint32_t>(mapped);
                polyVerts[i] = static_cast<uint32_t>(mapped);
            }

            const uint32_t triStart = static_cast<uint32_t>(slot->indices.size() / 3u);
            if (!triangulatePolygon3D(slot->vertices.data(), polyVerts.data(), polyVerts.size(), localTris)) {
                localTris.clear();
                for (uint32_t k = 1u; k + 1u < polyVerts.size(); ++k) {
                    if (polyVerts[0] != polyVerts[k] && polyVerts[k] != polyVerts[k + 1u] && polyVerts[0] != polyVerts[k + 1u]) {
                        localTris.push_back(0u); localTris.push_back(k); localTris.push_back(k + 1u);
                    }
                }
            }
            for (uint32_t li : localTris) {
                slot->indices.push_back(polygon[li].v);
                if (withUV) {
                    slot->uv.push_back(polygon[li].hasUv ? polygon[li].u : 0.0f);
                    slot->uv.push_back(polygon[li].hasUv ? polygon[li].tv : 0.0f);
                }
            }
            const uint32_t added = static_cast<uint32_t>(slot->indices.size() / 3u) - triStart;
            if (added > 0u && !activeMtl.empty()) {
                if (!ranges.empty() && ranges.back().name == activeMtl &&
                    ranges.back().start + ranges.back().count == triStart) {
                    ranges.back().count += added;
                } else {
                    ranges.push_back({triStart, added, activeMtl});
                }
            }
        }
    }

    if (slot->indices.empty()) {
        setLastError("OBJ has no polygon faces");
        return 0u;
    }

    // Build compact JSON metadata for mtllibs and ranges
    std::string& js = slot->metaJson;
    js = "{\"mtllibs\":[";
    for (size_t i = 0; i < mtllibs.size(); ++i) {
        if (i) js.push_back(',');
        appendJsonEscaped(js, mtllibs[i]);
    }
    js += "],\"ranges\":[";
    for (size_t i = 0; i < ranges.size(); ++i) {
        if (i) js.push_back(',');
        js += "{\"start\":";
        js += std::to_string(ranges[i].start);
        js += ",\"count\":";
        js += std::to_string(ranges[i].count);
        js += ",\"materialName\":";
        appendJsonEscaped(js, ranges[i].name);
        js.push_back('}');
    }
    js += "]}";

    return storeParsedMesh(std::move(slot));
}

FRAME_WASM_EXPORT const WasmParsedMeshHeader* frame_wasm_parsed_mesh_header(uint32_t handle) {
    auto it = gParsedMeshes.find(handle);
    return it != gParsedMeshes.end() ? &it->second->header : nullptr;
}

FRAME_WASM_EXPORT void frame_wasm_parsed_mesh_free(uint32_t handle) {
    gParsedMeshes.erase(handle);
}
