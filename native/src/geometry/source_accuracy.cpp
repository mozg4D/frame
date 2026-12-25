#include "geometry/source_accuracy.hpp"

#include "geometry/fast_patch_topology.hpp"
#include "geometry/spline_sampling.hpp"
#include "geometry/surface_builder.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::source_accuracy {

namespace {

constexpr f64 kEps = std::numeric_limits<f64>::epsilon();
constexpr f64 kSqrt3 = 1.7320508075688772935274463415059;
constexpr f64 kPow2Neg24 = 5.9604644775390625e-8;
constexpr f64 kPow2Neg110 = 7.7037197775489434122239117703398e-34;

// =============================================================================
// ExactInt: exact arbitrary-precision signed integer with 256-bit inline SBO
// (zero heap allocations for all shifted planar predicates & bisections).
// =============================================================================

struct ExactInt {
    static constexpr u32 kInlineCap = 8u;

    i8 sign = 0; // -1, 0, +1
    u32 len = 0u;
    u32 inlineLimbs[kInlineCap]{};
    std::vector<u32> heapLimbs;

    ExactInt() = default;

    explicit ExactInt(i64 v) {
        if (v == 0) return;
        u64 mag = 0;
        if (v < 0) {
            sign = -1;
            mag = static_cast<u64>(-(v + 1)) + 1ull;
        } else {
            sign = 1;
            mag = static_cast<u64>(v);
        }
        inlineLimbs[0] = static_cast<u32>(mag & 0xffffffffull);
        const u32 hi = static_cast<u32>(mag >> 32);
        if (hi) {
            inlineLimbs[1] = hi;
            len = 2u;
        } else {
            len = 1u;
        }
    }

    bool isZero() const { return sign == 0; }
    bool isPos() const { return sign > 0; }
    bool isNeg() const { return sign < 0; }

    const u32* data() const { return heapLimbs.empty() ? inlineLimbs : heapLimbs.data(); }
    u32* mutData() { return heapLimbs.empty() ? inlineLimbs : heapLimbs.data(); }

    void resizeZero(u32 n) {
        len = n;
        if (n <= kInlineCap) {
            heapLimbs.clear();
            for (u32 i = 0; i < n; ++i) inlineLimbs[i] = 0u;
        } else {
            heapLimbs.assign(n, 0u);
        }
    }

    void normalize() {
        u32* d = mutData();
        while (len > 0u && d[len - 1u] == 0u) --len;
        if (len == 0u) {
            sign = 0;
            heapLimbs.clear();
        } else if (!heapLimbs.empty() && len <= kInlineCap) {
            for (u32 i = 0; i < len; ++i) inlineLimbs[i] = heapLimbs[i];
            heapLimbs.clear();
        }
    }

    static bool fromDouble(f64 x, ExactInt& out) {
        out.sign = 0;
        out.len = 0u;
        out.heapLimbs.clear();
        const u64 bits = std::bit_cast<u64>(x);
        const u32 exp = static_cast<u32>((bits >> 52) & 0x7ffu);
        if (exp == 0x7ffu) return false;
        const u64 mant = (bits & ((1ull << 52) - 1ull)) | (exp ? (1ull << 52) : 0ull);
        if (mant == 0ull) return true;
        const u32 shift = exp ? (exp - 1u) : 0u;
        const i8 s = (bits >> 63) ? -1 : 1;
        out = fromU64Shifted(mant, shift, s);
        return true;
    }

    static ExactInt fromU64Shifted(u64 mag, u32 shiftBits, i8 s) {
        ExactInt r;
        if (mag == 0ull || s == 0) return r;
        const u32 wordShift = shiftBits >> 5u;
        const u32 bitShift = shiftBits & 31u;
        const u32 lo = static_cast<u32>(mag & 0xffffffffull);
        const u32 hi = static_cast<u32>(mag >> 32);
        const u32 totalWords = wordShift + 3u;
        r.resizeZero(totalWords);
        u32* d = r.mutData();
        if (bitShift == 0u) {
            d[wordShift] = lo;
            d[wordShift + 1u] = hi;
        } else {
            d[wordShift] = lo << bitShift;
            d[wordShift + 1u] = (lo >> (32u - bitShift)) | (hi << bitShift);
            d[wordShift + 2u] = hi >> (32u - bitShift);
        }
        r.sign = s;
        r.normalize();
        return r;
    }

    // Exact (integer(x) >> rightShift) << leftShift, valid whenever rightShift <= (e ? e-1 : 0) + ctz(mant).
    static bool fromDoubleShifted(f64 x, u32 rightShift, u32 leftShift, ExactInt& out) {
        out.sign = 0;
        out.len = 0u;
        out.heapLimbs.clear();
        const u64 bits = std::bit_cast<u64>(x);
        const u32 exp = static_cast<u32>((bits >> 52) & 0x7ffu);
        if (exp == 0x7ffu) return false;
        u64 mant = (bits & ((1ull << 52) - 1ull)) | (exp ? (1ull << 52) : 0ull);
        if (mant == 0ull) return true;
        const i8 s = (bits >> 63) ? -1 : 1;
        const u32 baseShift = exp ? (exp - 1u) : 0u;
        const i64 net = static_cast<i64>(baseShift) - static_cast<i64>(rightShift) + static_cast<i64>(leftShift);
        if (net >= 0) {
            out = fromU64Shifted(mant, static_cast<u32>(net), s);
        } else {
            const u32 rsh = static_cast<u32>(-net);
            if (rsh >= 64u) return true;
            mant >>= rsh;
            out = fromU64Shifted(mant, 0u, s);
        }
        return true;
    }

    static int cmpMag(const ExactInt& a, const ExactInt& b) {
        if (a.len != b.len) return a.len < b.len ? -1 : 1;
        const u32* da = a.data();
        const u32* db = b.data();
        for (u32 i = a.len; i > 0u; --i) {
            if (da[i - 1u] != db[i - 1u]) return da[i - 1u] < db[i - 1u] ? -1 : 1;
        }
        return 0;
    }

    static int cmp(const ExactInt& a, const ExactInt& b) {
        if (a.sign != b.sign) return a.sign < b.sign ? -1 : 1;
        if (a.sign == 0) return 0;
        const int m = cmpMag(a, b);
        return a.sign > 0 ? m : -m;
    }

    static ExactInt addMag(const ExactInt& a, const ExactInt& b, i8 s) {
        const u32 n = std::max(a.len, b.len);
        ExactInt r;
        r.resizeZero(n + 1u);
        const u32* da = a.data();
        const u32* db = b.data();
        u32* dr = r.mutData();
        u64 carry = 0ull;
        for (u32 i = 0; i < n; ++i) {
            const u64 va = i < a.len ? da[i] : 0ull;
            const u64 vb = i < b.len ? db[i] : 0ull;
            const u64 sum = va + vb + carry;
            dr[i] = static_cast<u32>(sum & 0xffffffffull);
            carry = sum >> 32;
        }
        dr[n] = static_cast<u32>(carry);
        r.sign = s;
        r.normalize();
        return r;
    }

    // Assumes |a| >= |b|.
    static ExactInt subMag(const ExactInt& a, const ExactInt& b, i8 s) {
        ExactInt r;
        r.resizeZero(a.len);
        const u32* da = a.data();
        const u32* db = b.data();
        u32* dr = r.mutData();
        u64 borrow = 0ull;
        for (u32 i = 0; i < a.len; ++i) {
            const u64 va = da[i];
            const u64 vb = (i < b.len ? db[i] : 0ull) + borrow;
            if (va >= vb) {
                dr[i] = static_cast<u32>(va - vb);
                borrow = 0ull;
            } else {
                dr[i] = static_cast<u32>((1ull << 32) + va - vb);
                borrow = 1ull;
            }
        }
        r.sign = s;
        r.normalize();
        return r;
    }

    ExactInt operator-() const {
        ExactInt r = *this;
        r.sign = static_cast<i8>(-r.sign);
        return r;
    }

    ExactInt operator+(const ExactInt& b) const {
        if (sign == 0) return b;
        if (b.sign == 0) return *this;
        if (sign == b.sign) return addMag(*this, b, sign);
        const int c = cmpMag(*this, b);
        if (c == 0) return ExactInt{};
        if (c > 0) return subMag(*this, b, sign);
        return subMag(b, *this, b.sign);
    }

    ExactInt operator-(const ExactInt& b) const {
        if (b.sign == 0) return *this;
        if (sign == 0) return -b;
        if (sign != b.sign) return addMag(*this, b, sign);
        const int c = cmpMag(*this, b);
        if (c == 0) return ExactInt{};
        if (c > 0) return subMag(*this, b, sign);
        return subMag(b, *this, static_cast<i8>(-sign));
    }

    ExactInt operator*(const ExactInt& b) const {
        if (sign == 0 || b.sign == 0) return ExactInt{};
        ExactInt r;
        r.resizeZero(len + b.len);
        const u32* da = data();
        const u32* db = b.data();
        u32* dr = r.mutData();
        for (u32 i = 0; i < len; ++i) {
            const u64 ai = da[i];
            if (ai == 0ull) continue;
            u64 carry = 0ull;
            for (u32 j = 0; j < b.len; ++j) {
                const u64 prod = ai * db[j] + dr[i + j] + carry;
                dr[i + j] = static_cast<u32>(prod & 0xffffffffull);
                carry = prod >> 32;
            }
            dr[i + b.len] += static_cast<u32>(carry);
        }
        r.sign = static_cast<i8>(sign * b.sign);
        r.normalize();
        return r;
    }

    ExactInt shl(u32 bits) const {
        if (sign == 0 || bits == 0u) return *this;
        const u32 wordShift = bits >> 5u;
        const u32 bitShift = bits & 31u;
        ExactInt r;
        r.resizeZero(len + wordShift + (bitShift ? 1u : 0u));
        const u32* da = data();
        u32* dr = r.mutData();
        if (bitShift == 0u) {
            for (u32 i = 0; i < len; ++i) dr[i + wordShift] = da[i];
        } else {
            u32 carry = 0u;
            for (u32 i = 0; i < len; ++i) {
                dr[i + wordShift] = (da[i] << bitShift) | carry;
                carry = da[i] >> (32u - bitShift);
            }
            dr[len + wordShift] = carry;
        }
        r.sign = sign;
        r.normalize();
        return r;
    }

    // Truncating division by 2 (matches JS BigInt x / 2n).
    ExactInt div2Trunc() const {
        if (sign == 0) return *this;
        ExactInt r;
        r.resizeZero(len);
        const u32* da = data();
        u32* dr = r.mutData();
        u32 carry = 0u;
        for (u32 i = len; i > 0u; --i) {
            const u32 v = da[i - 1u];
            dr[i - 1u] = (v >> 1u) | (carry << 31u);
            carry = v & 1u;
        }
        r.sign = sign;
        r.normalize();
        return r;
    }

    bool operator==(const ExactInt& b) const { return cmp(*this, b) == 0; }
    bool operator!=(const ExactInt& b) const { return cmp(*this, b) != 0; }
    bool operator<(const ExactInt& b) const { return cmp(*this, b) < 0; }
    bool operator>(const ExactInt& b) const { return cmp(*this, b) > 0; }
    bool operator<=(const ExactInt& b) const { return cmp(*this, b) <= 0; }
    bool operator>=(const ExactInt& b) const { return cmp(*this, b) >= 0; }
};

struct ExactVec3 {
    ExactInt x, y, z;
};

struct ExactVec2 {
    ExactInt x, y;
    bool operator==(const ExactVec2& o) const { return x == o.x && y == o.y; }
};

inline ExactVec3 esub(const ExactVec3& a, const ExactVec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline ExactVec3 ecross(const ExactVec3& a, const ExactVec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline ExactInt edot(const ExactVec3& a, const ExactVec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline bool ezero(const ExactVec3& v) { return v.x.isZero() && v.y.isZero() && v.z.isZero(); }

inline ExactVec2 e2sub(const ExactVec2& a, const ExactVec2& b) { return {a.x - b.x, a.y - b.y}; }
inline ExactInt e2dot(const ExactVec2& a, const ExactVec2& b) { return a.x * b.x + a.y * b.y; }
inline ExactVec2 e2mid(const ExactVec2& a, const ExactVec2& b) { return {(a.x + b.x).div2Trunc(), (a.y + b.y).div2Trunc()}; }

inline f64 vcomp(const Vec3d& p, int k) { return k == 0 ? p.x : (k == 1 ? p.y : p.z); }
inline const ExactInt& evcomp(const ExactVec3& p, int k) { return k == 0 ? p.x : (k == 1 ? p.y : p.z); }
inline bool samePt(const Vec3d& a, const Vec3d& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

inline u64 doubleKey(f64 x) {
    // Normalize -0.0 to +0.0 to match JS Map.has(x) SameValueZero semantics.
    if (x == 0.0) x = 0.0;
    return std::bit_cast<u64>(x);
}

struct ExactMemo {
    std::unordered_map<u64, ExactInt> cache;

    bool get(f64 x, ExactInt& out) {
        const u64 k = doubleKey(x);
        auto it = cache.find(k);
        if (it != cache.end()) {
            out = it->second;
            return true;
        }
        if (!ExactInt::fromDouble(x, out)) return false;
        cache.emplace(k, out);
        return true;
    }

    bool vec3(const Vec3d& p, ExactVec3& out) {
        return get(p.x, out.x) && get(p.y, out.y) && get(p.z, out.z);
    }
};

struct CellBound {
    bool isUnknown = false;
    std::string unknownReason;
    f64 shape = 0.0;
    f64 numeric = 0.0;
    bool matched = false;
};

struct EdgeCp {
    std::array<Vec3d, 4> cp{};
};

bool exactPlanarEdges(ExactMemo& memo, const std::vector<EdgeCp>& edges, bool& outPlanar, bool& outNumericErr) {
    outPlanar = false;
    std::vector<ExactVec3> pts;
    pts.reserve(edges.size() * 4u);
    for (const auto& e : edges) {
        for (int k = 0; k < 4; ++k) {
            ExactVec3 v;
            if (!memo.vec3(e.cp[k], v)) { outNumericErr = true; return false; }
            pts.push_back(std::move(v));
        }
    }
    if (pts.size() < 3u) return true;
    const ExactVec3& origin = pts[0];
    bool hasNormal = false;
    ExactVec3 normal{};
    for (size_t i = 1; i + 1 < pts.size(); ++i) {
        ExactVec3 n = ecross(esub(pts[i], origin), esub(pts[i + 1], origin));
        if (!ezero(n)) { normal = std::move(n); hasNormal = true; break; }
    }
    if (!hasNormal) return true;
    for (const auto& p : pts) {
        if (!edot(esub(p, origin), normal).isZero()) return true;
    }
    outPlanar = true;
    return true;
}

bool straightPlanarEdges(ExactMemo& memo, const std::vector<EdgeCp>& edges, bool& outStraight, bool& outNumericErr) {
    outStraight = false;
    bool hasOrigin = false, hasNormal = false;
    ExactVec3 origin{}, normal{};
    for (const auto& e : edges) {
        ExactVec3 a, b;
        if (!memo.vec3(e.cp[0], a) || !memo.vec3(e.cp[3], b)) { outNumericErr = true; return false; }
        const ExactVec3 d = esub(b, a);
        if (ezero(d)) return true;
        int axis = !d.x.isZero() ? 0 : (!d.y.isZero() ? 1 : 2);
        const f64 lo = std::min(vcomp(e.cp[0], axis), vcomp(e.cp[3], axis));
        const f64 hi = std::max(vcomp(e.cp[0], axis), vcomp(e.cp[3], axis));
        for (int k = 0; k < 4; ++k) {
            ExactVec3 pk;
            if (!memo.vec3(e.cp[k], pk)) { outNumericErr = true; return false; }
            if (!ezero(ecross(esub(pk, a), d))) return true;
            const f64 coord = vcomp(e.cp[k], axis);
            if (coord < lo || coord > hi) return true;
        }
        if (!hasOrigin) { origin = a; hasOrigin = true; }
        else if (!hasNormal) {
            ExactVec3 n = ecross(esub(a, origin), d);
            if (!ezero(n)) { normal = std::move(n); hasNormal = true; }
        }
    }
    if (!hasNormal) {
        std::vector<ExactVec3> pts;
        pts.reserve(edges.size() * 4u);
        for (const auto& e : edges) {
            for (int k = 0; k < 4; ++k) {
                ExactVec3 v;
                if (!memo.vec3(e.cp[k], v)) { outNumericErr = true; return false; }
                pts.push_back(std::move(v));
            }
        }
        for (size_t i = 1; i + 1 < pts.size(); ++i) {
            ExactVec3 n = ecross(esub(pts[i], pts[0]), esub(pts[i + 1], pts[0]));
            if (!ezero(n)) { normal = std::move(n); origin = pts[0]; hasNormal = true; break; }
        }
    }
    if (!hasNormal) return true;
    for (const auto& e : edges) {
        for (int k = 0; k < 4; ++k) {
            ExactVec3 pk;
            if (!memo.vec3(e.cp[k], pk)) { outNumericErr = true; return false; }
            if (!edot(esub(pk, origin), normal).isZero()) return true;
        }
    }
    outStraight = true;
    return true;
}

bool straightMonotoneEdge(ExactMemo& memo, const std::array<Vec3d, 4>& cp, bool& outResult, bool& outNumericErr) {
    outResult = false;
    ExactVec3 pts[4];
    for (int i = 0; i < 4; ++i) {
        if (!memo.vec3(cp[i], pts[i])) { outNumericErr = true; return false; }
    }
    const ExactVec3 d = esub(pts[3], pts[0]);
    if (ezero(d)) return true;
    for (int i = 0; i < 4; ++i) {
        if (!ezero(ecross(esub(pts[i], pts[0]), d))) return true;
    }
    for (int i = 0; i < 3; ++i) {
        if (edot(esub(pts[i + 1], pts[i]), d).isNeg()) return true;
    }
    outResult = true;
    return true;
}

inline f64 maxStep(const std::vector<f64>& a) {
    f64 m = 0.0;
    for (size_t i = 1; i < a.size(); ++i) m = std::max(m, a[i] - a[i - 1]);
    return m;
}

inline f64 edgeSecondDerivMax(const std::array<Vec3d, 4>& cp) {
    f64 best = 0.0;
    for (int i = 0; i < 2; ++i) {
        const f64 dx = 6.0 * (cp[i + 2].x - 2.0 * cp[i + 1].x + cp[i].x);
        const f64 dy = 6.0 * (cp[i + 2].y - 2.0 * cp[i + 1].y + cp[i].y);
        const f64 dz = 6.0 * (cp[i + 2].z - 2.0 * cp[i + 1].z + cp[i].z);
        best = std::max(best, std::hypot(dx, dy, dz));
    }
    return best;
}

u32 doubleTrailingShift(f64 x) {
    const u64 b = std::bit_cast<u64>(x);
    const u32 e = static_cast<u32>((b >> 52) & 0x7ffu);
    u64 m = (b & ((1ull << 52) - 1ull)) | (e ? (1ull << 52) : 0ull);
    if (m == 0ull) return 1074u;
    const u32 tail = static_cast<u32>(std::countr_zero(m));
    return (e ? (e - 1u) : 0u) + tail;
}

using Cubic2D = std::array<ExactVec2, 4>;

struct Box2D {
    ExactInt minX, maxX, minY, maxY;
};

template <size_t N>
Box2D boxOf(const ExactVec2 (&pts)[N]) {
    Box2D b{pts[0].x, pts[0].x, pts[0].y, pts[0].y};
    for (size_t i = 1; i < N; ++i) {
        if (pts[i].x < b.minX) b.minX = pts[i].x;
        if (pts[i].x > b.maxX) b.maxX = pts[i].x;
        if (pts[i].y < b.minY) b.minY = pts[i].y;
        if (pts[i].y > b.maxY) b.maxY = pts[i].y;
    }
    return b;
}

Box2D boxOfCubic(const Cubic2D& cp) {
    Box2D b{cp[0].x, cp[0].x, cp[0].y, cp[0].y};
    for (size_t i = 1; i < 4; ++i) {
        if (cp[i].x < b.minX) b.minX = cp[i].x;
        if (cp[i].x > b.maxX) b.maxX = cp[i].x;
        if (cp[i].y < b.minY) b.minY = cp[i].y;
        if (cp[i].y > b.maxY) b.maxY = cp[i].y;
    }
    return b;
}

SourceAccuracyResult makeUnknown(const std::string& reason) {
    SourceAccuracyResult r;
    r.version = 1u;
    r.reference = "cubic-surface-complex";
    r.surfaceCertified = false;
    r.hasErrors = false;
    r.solidEnvelopeCertified = false;
    r.reason = reason;
    return r;
}

} // namespace

SourceAccuracyResult computeSourceAccuracy(const SourceAccuracyInput& input) {
    if (!input.cage || !input.fills) return makeUnknown("SOURCE_EMPTY");
    const SplineCageData& cage = *input.cage;
    const auto& fills = *input.fills;
    if (input.mode == AccuracyMode::FastPatch && fills.empty()) return makeUnknown("SOURCE_EMPTY");
    if (fills.size() > 4096u || cage.segments.size() * 12u > 65536u) {
        return makeUnknown("SOURCE_ACCURACY_WORK_LIMIT");
    }
    auto fin3 = [](const Vec3d& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    for (const auto& v : cage.vertices) {
        if (!fin3(v.pos)) return makeUnknown("SOURCE_ACCURACY_NUMERIC");
    }
    for (const auto& s : cage.segments) {
        if (s.a >= cage.vertices.size() || s.b >= cage.vertices.size()) {
            return makeUnknown("SOURCE_INVALID_TOPOLOGY");
        }
        if (!fin3(s.ha) || !fin3(s.hb)) return makeUnknown("SOURCE_ACCURACY_NUMERIC");
    }
    for (const auto& fill : fills) {
        for (const auto& lp : fill.loops) {
            for (const auto& ref : lp) {
                if (ref.edge >= cage.segments.size()) return makeUnknown("SOURCE_INVALID_TOPOLOGY");
                if (input.mode == AccuracyMode::Worker && ref.edge >= input.edgeParams.size()) {
                    return makeUnknown("SOURCE_INVALID_TOPOLOGY");
                }
            }
        }
    }

    ExactMemo memo;
    bool workLimitHit = false;
    bool numericErrHit = false;
    u32 planarWork = 0u;
    auto spend = [&]() -> bool {
        if (++planarWork > 262144u) {
            workLimitHit = true;
            return false;
        }
        return true;
    };

    auto segmentCp = [&](u32 segIdx, bool reversed) -> EdgeCp {
        EdgeCp out{};
        const auto& s = cage.segments[segIdx];
        const Vec3d& pa = cage.vertices[s.a].pos;
        const Vec3d& pb = cage.vertices[s.b].pos;
        const Vec3d p1{pa.x + s.ha.x, pa.y + s.ha.y, pa.z + s.ha.z};
        const Vec3d p2{pb.x + s.hb.x, pb.y + s.hb.y, pb.z + s.hb.z};
        if (reversed) out.cp = {pb, p2, p1, pa};
        else out.cp = {pa, p1, p2, pb};
        return out;
    };

    // FastPatch mode on-demand edge sampler (reusing fast_patch::cadEdgeSamples & organicEdgeSamples)
    fast_patch::FastPatchCageInput fpCage;
    if (input.mode == AccuracyMode::FastPatch) {
        fpCage.approxAngle = cage.approxAngle;
        fpCage.vertices.resize(cage.vertices.size());
        for (size_t i = 0; i < cage.vertices.size(); ++i) fpCage.vertices[i] = cage.vertices[i].pos;
        fpCage.edges.resize(cage.segments.size());
        for (size_t i = 0; i < cage.segments.size(); ++i) {
            const auto& s = cage.segments[i];
            auto& e = fpCage.edges[i];
            e.id = s.id; e.a = s.a; e.b = s.b; e.ha = s.ha; e.hb = s.hb;
            if (s.approxAngle.has_value()) { e.hasApproxAngle = true; e.approxAngle = *s.approxAngle; }
        }
    }

    std::unordered_map<u32, std::vector<surface_builder::EdgeSamplePoint>> fpSampleCache;
    std::unordered_map<u32, std::vector<f64>> fpParamCache;

    auto getFpEdgeSamples = [&](u32 segIdx) -> const std::vector<surface_builder::EdgeSamplePoint>& {
        auto it = fpSampleCache.find(segIdx);
        if (it != fpSampleCache.end()) return it->second;
        const u32 n = (segIdx < input.edgeSubdivs.size() && input.edgeSubdivs[segIdx] >= 1u)
                          ? input.edgeSubdivs[segIdx]
                          : 1u;
        std::vector<fast_patch::EdgeArcSample> raw;
        if (input.fpMode == fast_patch::FastPatchMode::Cad) {
            fast_patch::cadEdgeSamples(fpCage, segIdx, n, raw);
        } else {
            const auto& s = cage.segments[segIdx];
            fast_patch::organicEdgeSamples(cage.vertices[s.a].pos, cage.vertices[s.b].pos, s.ha, s.hb, n, raw);
        }
        std::vector<surface_builder::EdgeSamplePoint> pts;
        pts.reserve(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) {
            pts.push_back({raw[i].bezierT, raw[i].position, raw[i].exactTangent, static_cast<u32>(i), false, false});
        }
        return fpSampleCache.emplace(segIdx, std::move(pts)).first->second;
    };

    auto getEdgeParams = [&](u32 segIdx, bool reversed) -> std::vector<f64> {
        const std::vector<f64>* base = nullptr;
        if (input.mode == AccuracyMode::Worker) {
            base = &input.edgeParams[segIdx];
        } else {
            auto it = fpParamCache.find(segIdx);
            if (it != fpParamCache.end()) {
                base = &it->second;
            } else {
                const u32 n = (segIdx < input.edgeSubdivs.size() && input.edgeSubdivs[segIdx] >= 1u)
                                  ? input.edgeSubdivs[segIdx]
                                  : 1u;
                std::vector<f64> ts;
                if (n <= 1u) {
                    ts = {0.0, 1.0};
                } else {
                    const auto& s = getFpEdgeSamples(segIdx);
                    ts.reserve(s.size());
                    for (const auto& pt : s) ts.push_back(pt.t);
                }
                base = &fpParamCache.emplace(segIdx, std::move(ts)).first->second;
            }
        }
        if (!reversed) return *base;
        std::vector<f64> rev(base->size());
        for (size_t i = 0; i < base->size(); ++i) rev[i] = 1.0 - (*base)[base->size() - 1u - i];
        return rev;
    };

    auto planarBound = [&](const cage_resolver::ResolvedCell& fill,
                           const std::vector<EdgeCp>& edges,
                           bool cellPlanar,
                           const std::vector<f64>& cellPositions,
                           const std::vector<u32>& cellIndices,
                           const std::vector<std::pair<std::string, u32>>& cellBoundary) -> CellBound {
        auto fail = [](const char* r) { return CellBound{true, r, 0.0, 0.0, false}; };
        if (!cellPlanar || cellPositions.empty() || cellIndices.empty()) return fail("SOURCE_PLANAR_TRIANGULATION");
        if (edges.size() > 64u || cellPositions.size() > 1536u) return fail("SOURCE_ACCURACY_WORK_LIMIT");

        const size_t ctrlCount = edges.size() * 4u;
        std::vector<Vec3d> controls;
        controls.reserve(ctrlCount);
        for (const auto& e : edges) {
            for (int k = 0; k < 4; ++k) controls.push_back(e.cp[k]);
        }
        ExactVec3 origin{};
        if (!memo.vec3(controls[0], origin)) { numericErrHit = true; return fail("SOURCE_ACCURACY_NUMERIC"); }
        bool hasNormal = false;
        ExactVec3 normal{};
        for (size_t i = 1; i + 1 < controls.size(); ++i) {
            ExactVec3 a, b;
            if (!memo.vec3(controls[i], a) || !memo.vec3(controls[i + 1], b)) {
                numericErrHit = true; return fail("SOURCE_ACCURACY_NUMERIC");
            }
            ExactVec3 n = ecross(esub(a, origin), esub(b, origin));
            if (!ezero(n)) { normal = std::move(n); hasNormal = true; break; }
        }
        if (!hasNormal) return fail("SOURCE_NONPLANAR_CONTROLS");
        for (const auto& p : controls) {
            ExactVec3 ep;
            if (!memo.vec3(p, ep)) { numericErrHit = true; return fail("SOURCE_ACCURACY_NUMERIC"); }
            if (!edot(esub(ep, origin), normal).isZero()) return fail("SOURCE_NONPLANAR_CONTROLS");
        }

        int drop = 0;
        for (int i = 1; i < 3; ++i) {
            if (ExactInt::cmpMag(evcomp(normal, i), evcomp(normal, drop)) > 0) drop = i;
        }
        const int ax0 = drop == 0 ? 1 : 0;
        const int ax1 = drop == 2 ? 1 : 2;

        u32 shift = 1074u;
        for (const auto& p : controls) {
            shift = std::min(shift, doubleTrailingShift(vcomp(p, ax0)));
            shift = std::min(shift, doubleTrailingShift(vcomp(p, ax1)));
        }
        const size_t nVerts = cellPositions.size() / 3u;
        for (size_t i = 0; i < nVerts; ++i) {
            const Vec3d p{cellPositions[3u * i], cellPositions[3u * i + 1u], cellPositions[3u * i + 2u]};
            shift = std::min(shift, doubleTrailingShift(vcomp(p, ax0)));
            shift = std::min(shift, doubleTrailingShift(vcomp(p, ax1)));
        }

        auto toPt2 = [&](const Vec3d& p, ExactVec2& out) -> bool {
            if (!ExactInt::fromDoubleShifted(vcomp(p, ax0), shift, 36u, out.x) ||
                !ExactInt::fromDoubleShifted(vcomp(p, ax1), shift, 36u, out.y)) {
                numericErrHit = true;
                return false;
            }
            return true;
        };

        auto turn2 = [&](const ExactVec2& a, const ExactVec2& b, const ExactVec2& c, ExactInt& out) -> bool {
            if (!spend()) return false;
            const ExactVec2 u = e2sub(b, a);
            const ExactVec2 v = e2sub(c, a);
            out = u.x * v.y - u.y * v.x;
            return true;
        };

        auto separate = [&](const Cubic2D& A, const Cubic2D& B, bool& outSep) -> bool {
            outSep = false;
            if (!spend()) return false;
            const Box2D a = boxOfCubic(A);
            const Box2D b = boxOfCubic(B);
            if (a.maxX < b.minX || b.maxX < a.minX || a.maxY < b.minY || b.maxY < a.minY) {
                outSep = true;
                return true;
            }
            const Cubic2D* pair[2] = {&A, &B};
            for (int which = 0; which < 2; ++which) {
                const Cubic2D& pts = *pair[which];
                for (int i = 0; i < 4; ++i) {
                    for (int j = i + 1; j < 4; ++j) {
                        if (pts[i] == pts[j]) continue;
                        bool xLe = true, xLt = true, xGe = true, xGt = true;
                        bool yLe = true, yLt = true, yGe = true, yGt = true;
                        for (int k = 0; k < 4; ++k) {
                            ExactInt t;
                            if (!turn2(pts[i], pts[j], A[k], t)) return false;
                            if (t.isPos()) { xLe = false; xLt = false; }
                            else if (t.isNeg()) { xGe = false; xGt = false; }
                            else { xLt = false; xGt = false; }
                        }
                        for (int k = 0; k < 4; ++k) {
                            ExactInt t;
                            if (!turn2(pts[i], pts[j], B[k], t)) return false;
                            if (t.isPos()) { yLe = false; yLt = false; }
                            else if (t.isNeg()) { yGe = false; yGt = false; }
                            else { yLt = false; yGt = false; }
                        }
                        if ((xLe && yGt) || (xLt && yGe) || (yLe && xGt) || (yLt && xGe)) {
                            outSep = true;
                            return true;
                        }
                    }
                }
            }
            return true;
        };

        auto splitCubic = [](const Cubic2D& cp, Cubic2D& left, Cubic2D& right) {
            const ExactVec2 a = e2mid(cp[0], cp[1]);
            const ExactVec2 b = e2mid(cp[1], cp[2]);
            const ExactVec2 c = e2mid(cp[2], cp[3]);
            const ExactVec2 d = e2mid(a, b);
            const ExactVec2 e = e2mid(b, c);
            const ExactVec2 f = e2mid(d, e);
            left = {cp[0], a, d, f};
            right = {f, e, c, cp[3]};
        };

        auto extentOf = [](const Cubic2D& cp) -> ExactInt {
            const Box2D b = boxOfCubic(cp);
            const ExactInt dx = b.maxX - b.minX;
            const ExactInt dy = b.maxY - b.minY;
            return dx >= dy ? dx : dy;
        };

        auto disjointRec = [&](auto&& self, const Cubic2D& A, const Cubic2D& B, int depth, bool& outDisj) -> bool {
            outDisj = false;
            bool sep = false;
            if (!separate(A, B, sep)) return false;
            if (sep) { outDisj = true; return true; }
            if (depth == 12) return true;
            if (extentOf(A) >= extentOf(B)) {
                Cubic2D a0, a1;
                splitCubic(A, a0, a1);
                bool d0 = false, d1 = false;
                if (!self(self, a0, B, depth + 1, d0)) return false;
                if (!d0) return true;
                if (!self(self, a1, B, depth + 1, d1)) return false;
                outDisj = d1;
                return true;
            } else {
                Cubic2D b0, b1;
                splitCubic(B, b0, b1);
                bool d0 = false, d1 = false;
                if (!self(self, A, b0, depth + 1, d0)) return false;
                if (!d0) return true;
                if (!self(self, A, b1, depth + 1, d1)) return false;
                outDisj = d1;
                return true;
            }
        };

        std::vector<Cubic2D> curves(edges.size());
        for (size_t i = 0; i < edges.size(); ++i) {
            for (int k = 0; k < 4; ++k) {
                if (!toPt2(edges[i].cp[k], curves[i][k])) return fail("SOURCE_ACCURACY_NUMERIC");
            }
        }

        std::vector<std::vector<Cubic2D>> loops;
        size_t cursor = 0;
        for (const auto& refs : fill.loops) {
            if (refs.size() < 2u || cursor + refs.size() > curves.size()) return fail("SOURCE_PLANAR_TOPOLOGY");
            std::vector<Cubic2D> loop(curves.begin() + static_cast<ptrdiff_t>(cursor),
                                      curves.begin() + static_cast<ptrdiff_t>(cursor + refs.size()));
            cursor += refs.size();
            for (size_t i = 0; i < loop.size(); ++i) {
                for (size_t j = 0; j < i; ++j) {
                    if (loop[i][0] == loop[j][0]) return fail("SOURCE_PLANAR_TOPOLOGY");
                }
            }
            for (size_t i = 0; i < loop.size(); ++i) {
                const Cubic2D& A = loop[i];
                const Cubic2D& B = loop[(i + 1u) % loop.size()];
                const ExactVec2 chord = e2sub(A[3], A[0]);
                if (!(A[3] == B[0]) || (A[3] == A[0])) return fail("SOURCE_PLANAR_TOPOLOGY");
                for (int j = 0; j < 3; ++j) {
                    if (e2dot(e2sub(A[j + 1], A[j]), chord).isNeg()) return fail("SOURCE_PLANAR_TOPOLOGY");
                }
                if (loop.size() > 2u) {
                    ExactVec2 dir{(A[3].x - A[2].x) + (B[1].x - B[0].x),
                                  (A[3].y - A[2].y) + (B[1].y - B[0].y)};
                    if (dir.x.isZero() && dir.y.isZero()) dir = e2sub(B[3], A[0]);
                    if (dir.x.isZero() && dir.y.isZero()) return fail("SOURCE_PLANAR_TOPOLOGY");
                    bool anyALt = false, anyBGt = false;
                    for (int k = 0; k < 4; ++k) {
                        const ExactInt da = e2dot(e2sub(A[k], A[3]), dir);
                        if (da.isPos()) return fail("SOURCE_PLANAR_TOPOLOGY");
                        if (k < 3 && da.isNeg()) anyALt = true;
                        const ExactInt db = e2dot(e2sub(B[k], A[3]), dir);
                        if (db.isNeg()) return fail("SOURCE_PLANAR_TOPOLOGY");
                        if (k > 0 && db.isPos()) anyBGt = true;
                    }
                    if (!anyALt || !anyBGt) return fail("SOURCE_PLANAR_TOPOLOGY");
                }
            }
            if (loop.size() == 2u) {
                int orient[2] = {0, 0};
                for (int li = 0; li < 2; ++li) {
                    ExactInt t1, t2;
                    if (!turn2(loop[li][0], loop[li][3], loop[li][1], t1) ||
                        !turn2(loop[li][0], loop[li][3], loop[li][2], t2)) {
                        return fail("SOURCE_ACCURACY_WORK_LIMIT");
                    }
                    const bool ge = !t1.isNeg() && !t2.isNeg();
                    const bool gt = t1.isPos() || t2.isPos();
                    const bool le = !t1.isPos() && !t2.isPos();
                    const bool lt = t1.isNeg() || t2.isNeg();
                    if (ge && gt) orient[li] = 1;
                    else if (le && lt) orient[li] = -1;
                    else if (t1.isZero() && t2.isZero()) orient[li] = 0;
                    else orient[li] = 2;
                }
                if (orient[0] == 2 || orient[1] == 2 || (orient[0] == 0 && orient[1] == 0) ||
                    (orient[0] != 0 && orient[1] != 0 && orient[0] != orient[1])) {
                    return fail("SOURCE_PLANAR_TOPOLOGY");
                }
            }
            for (size_t i = 0; i < loop.size(); ++i) {
                for (size_t j = i + 2; j < loop.size(); ++j) {
                    if (i == 0 && j == loop.size() - 1u) continue;
                    bool disj = false;
                    if (!disjointRec(disjointRec, loop[i], loop[j], 0, disj)) return fail("SOURCE_ACCURACY_WORK_LIMIT");
                    if (!disj) return fail("SOURCE_PLANAR_TOPOLOGY");
                }
            }
            loops.push_back(std::move(loop));
        }
        for (size_t i = 0; i < loops.size(); ++i) {
            for (size_t j = i + 1; j < loops.size(); ++j) {
                for (const auto& A : loops[i]) {
                    for (const auto& B : loops[j]) {
                        bool disj = false;
                        if (!disjointRec(disjointRec, A, B, 0, disj)) return fail("SOURCE_ACCURACY_WORK_LIMIT");
                        if (!disj) return fail("SOURCE_PLANAR_TOPOLOGY");
                    }
                }
            }
        }

        std::vector<ExactVec2> positions(nVerts);
        for (size_t i = 0; i < nVerts; ++i) {
            if (!toPt2({cellPositions[3u * i], cellPositions[3u * i + 1u], cellPositions[3u * i + 2u]}, positions[i])) {
                return fail("SOURCE_ACCURACY_NUMERIC");
            }
        }

        std::unordered_map<std::string, u32> keyMap;
        keyMap.reserve(cellBoundary.size());
        for (const auto& [k, v] : cellBoundary) keyMap.emplace(k, v);

        std::vector<std::pair<u32, u32>> boundary;
        int outerSign = 0;
        for (size_t loopIndex = 0; loopIndex < fill.loops.size(); ++loopIndex) {
            const auto& refs = fill.loops[loopIndex];
            std::vector<u32> ids;
            for (const auto& ref : refs) {
                const auto& seg = cage.segments[ref.edge];
                const size_t n = (input.mode == AccuracyMode::Worker)
                                     ? input.edgeParams[ref.edge].size()
                                     : getEdgeParams(ref.edge, false).size();
                if (n < 2u) return fail("SOURCE_PLANAR_TRIANGULATION");
                std::vector<u32> list(n);
                for (size_t i = 0; i < n; ++i) {
                    std::string k;
                    if (i == 0) k = "v:" + cage.vertices[seg.a].id;
                    else if (i + 1 == n) k = "v:" + cage.vertices[seg.b].id;
                    else k = "s:" + seg.id + ":" + std::to_string(i);
                    auto it = keyMap.find(k);
                    if (it == keyMap.end()) return fail("SOURCE_PLANAR_TRIANGULATION");
                    list[i] = it->second;
                }
                if (ref.reversed) std::reverse(list.begin(), list.end());
                for (size_t i = 0; i + 1 < list.size(); ++i) ids.push_back(list[i]);
            }
            if (ids.size() < 3u) return fail("SOURCE_PLANAR_TRIANGULATION");
            {
                std::unordered_set<u32> uniq(ids.begin(), ids.end());
                if (uniq.size() != ids.size()) return fail("SOURCE_PLANAR_TRIANGULATION");
            }
            ExactInt area{};
            for (size_t i = 0; i < ids.size(); ++i) {
                const auto& a = positions[ids[i]];
                const auto& b = positions[ids[(i + 1u) % ids.size()]];
                area = area + (a.x * b.y - a.y * b.x);
            }
            const int sign = area.isPos() ? 1 : (area.isNeg() ? -1 : 0);
            if (sign == 0 || (loopIndex > 0u && sign == outerSign)) return fail("SOURCE_PLANAR_TRIANGULATION");
            if (loopIndex == 0u) outerSign = sign;
            for (size_t i = 0; i < ids.size(); ++i) {
                const auto& a = positions[ids[(i + ids.size() - 1u) % ids.size()]];
                const auto& b = positions[ids[i]];
                const auto& c = positions[ids[(i + 1u) % ids.size()]];
                if (b == c) return fail("SOURCE_PLANAR_TRIANGULATION");
                ExactInt t;
                if (!turn2(a, b, c, t)) return fail("SOURCE_ACCURACY_WORK_LIMIT");
                if (t.isZero() && e2dot(e2sub(a, b), e2sub(c, b)).isPos()) return fail("SOURCE_PLANAR_TRIANGULATION");
                boundary.emplace_back(ids[i], ids[(i + 1u) % ids.size()]);
            }
        }

        auto intersects = [&](const ExactVec2& A, const ExactVec2& B, const ExactVec2& C, const ExactVec2& D, bool& outHit) -> bool {
            outHit = false;
            if (!spend()) return false;
            const ExactVec2 ab[2] = {A, B};
            const ExactVec2 cd[2] = {C, D};
            const Box2D a = boxOf(ab);
            const Box2D b = boxOf(cd);
            if (a.maxX < b.minX || b.maxX < a.minX || a.maxY < b.minY || b.maxY < a.minY) return true;
            ExactInt x, y, u, v;
            if (!turn2(A, B, C, x) || !turn2(A, B, D, y) || !turn2(C, D, A, u) || !turn2(C, D, B, v)) return false;
            outHit = ((x.isZero() || y.isZero() || (x.isNeg() != y.isNeg())) &&
                      (u.isZero() || v.isZero() || (u.isNeg() != v.isNeg())));
            return true;
        };

        for (size_t i = 0; i < boundary.size(); ++i) {
            for (size_t j = i + 1; j < boundary.size(); ++j) {
                const auto [a, b] = boundary[i];
                const auto [c, d] = boundary[j];
                if (a == c || a == d || b == c || b == d) continue;
                bool hit = false;
                if (!intersects(positions[a], positions[b], positions[c], positions[d], hit)) {
                    return fail("SOURCE_ACCURACY_WORK_LIMIT");
                }
                if (hit) return fail("SOURCE_PLANAR_TRIANGULATION");
            }
        }

        auto eKey = [](u32 a, u32 b) -> u64 {
            return a < b ? (static_cast<u64>(a) << 32) | b : (static_cast<u64>(b) << 32) | a;
        };
        std::unordered_set<u64> expected;
        expected.reserve(boundary.size());
        for (const auto& [a, b] : boundary) expected.insert(eKey(a, b));
        if (expected.size() != boundary.size() || (cellIndices.size() % 3u) != 0u) {
            return fail("SOURCE_PLANAR_TRIANGULATION");
        }

        struct IncRec { u32 count = 0u; i32 dir = 0; };
        std::unordered_map<u64, IncRec> incidence;
        incidence.reserve(cellIndices.size());
        int triSign = 0;
        for (size_t i = 0; i < cellIndices.size(); i += 3u) {
            const u32 i0 = cellIndices[i], i1 = cellIndices[i + 1u], i2 = cellIndices[i + 2u];
            if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size()) {
                return fail("SOURCE_PLANAR_TRIANGULATION");
            }
            ExactInt area;
            if (!turn2(positions[i0], positions[i1], positions[i2], area)) return fail("SOURCE_ACCURACY_WORK_LIMIT");
            const int s = area.isPos() ? 1 : (area.isNeg() ? -1 : 0);
            if (s == 0 || (triSign != 0 && s != triSign)) return fail("SOURCE_PLANAR_TRIANGULATION");
            triSign = s;
            const u32 ids[3] = {i0, i1, i2};
            for (int j = 0; j < 3; ++j) {
                const u32 a = ids[j], b = ids[(j + 1) % 3];
                auto& rec = incidence[eKey(a, b)];
                rec.count++;
                rec.dir += (a < b) ? 1 : -1;
            }
        }

        const auto [firstA, firstB] = boundary[0];
        auto itFirst = incidence.find(eKey(firstA, firstB));
        const i32 orient = (itFirst != incidence.end() ? itFirst->second.dir : 0) * (firstA < firstB ? 1 : -1);
        if (triSign == 0 || orient == 0) return fail("SOURCE_PLANAR_TRIANGULATION");
        for (const auto& [a, b] : boundary) {
            auto it = incidence.find(eKey(a, b));
            if (it == incidence.end() || it->second.dir != orient * (a < b ? 1 : -1)) {
                return fail("SOURCE_PLANAR_TRIANGULATION");
            }
        }
        for (u64 k : expected) {
            auto it = incidence.find(k);
            if (it == incidence.end() || it->second.count != 1u) return fail("SOURCE_PLANAR_TRIANGULATION");
        }
        for (const auto& [k, rec] : incidence) {
            if (expected.contains(k)) {
                if (rec.count != 1u) return fail("SOURCE_PLANAR_TRIANGULATION");
            } else {
                if (rec.count != 2u || rec.dir != 0) return fail("SOURCE_PLANAR_TRIANGULATION");
            }
        }

        f64 chordError = 0.0;
        size_t eIdx = 0;
        for (const auto& lp : fill.loops) {
            for (const auto& ref : lp) {
                const auto params = getEdgeParams(ref.edge, input.mode == AccuracyMode::FastPatch ? ref.reversed : false);
                const f64 step = maxStep(params);
                const f64 deriv = edgeSecondDerivMax(edges[eIdx].cp);
                chordError = std::max(chordError, step * step * deriv / 8.0);
                ++eIdx;
            }
        }
        f64 scale = 1.0;
        for (const auto& p : controls) {
            scale = std::max({scale, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
        }
        const f64 numeric = 128.0 * kPow2Neg24 * kSqrt3 * scale + 4096.0 * kEps * scale + kPow2Neg110;
        return CellBound{false, {}, 2.0 * kSqrt3 * chordError, 3.0 * kSqrt3 * numeric, true};
    };

    auto quadBound = [&](const surface_builder::ClassifiedQuad& q,
                         const cage_resolver::ResolvedCell& fill,
                         bool planar) -> CellBound {
        if (fill.loops.empty() || fill.loops[0].size() < 4u) {
            return CellBound{true, "SOURCE_INVALID_TOPOLOGY", 0.0, 0.0, false};
        }
        const auto& E = q.edges;
        const std::array<f64, 4> w = q.hasW ? q.w : std::array<f64, 4>{0.0, 0.0, 1.0, 1.0};
        const auto& loop = fill.loops[0];

        if (planar && q.flat) {
            bool hardAll = true;
            for (int i = 0; i < 4; ++i) {
                if (!samePt(E[i][0], E[i][1]) || !samePt(E[i][2], E[i][3])) { hardAll = false; break; }
            }
            bool constAxis = false;
            if (hardAll) {
                for (int k = 0; k < 3; ++k) {
                    const f64 v0 = vcomp(E[0][0], k);
                    if (vcomp(E[1][0], k) == v0 && vcomp(E[2][0], k) == v0 && vcomp(E[3][0], k) == v0) {
                        constAxis = true;
                        break;
                    }
                }
            }
            bool allLen2 = hardAll && constAxis;
            if (allLen2) {
                for (const auto& ref : loop) {
                    if (getEdgeParams(ref.edge, false).size() != 2u) { allLen2 = false; break; }
                }
            }
            if (allLen2) {
                f64 seam = 0.0, scale = 1.0;
                for (int i = 0; i < 4; ++i) {
                    const Vec3d& a = E[0][i];
                    const Vec3d& b = E[2][3 - i];
                    seam = std::max(seam, std::hypot(a.x + (b.x - a.x) - b.x,
                                                     a.y + (b.y - a.y) - b.y,
                                                     a.z + (b.z - a.z) - b.z));
                    scale = std::max({scale, std::abs(a.x), std::abs(a.y), std::abs(a.z),
                                      std::abs(b.x), std::abs(b.y), std::abs(b.z)});
                }
                return CellBound{false, {}, seam, 128.0 * kPow2Neg24 * kSqrt3 * scale + kPow2Neg110 + 1024.0 * kEps * scale, true};
            }
        }

        Vec3d net[4][4]{};
        bool matched = true;
        f64 seam = 0.0;
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) {
                const int x = q.base ? j : i;
                const int y = q.base ? (3 - i) : j;
                const Vec3d& A = (q.mode == 0u) ? E[0][i] : E[q.base][x];
                const Vec3d& B = (q.mode == 0u) ? E[1][j] : E[q.base + 2u][3 - x];
                const Vec3d& origin = E[0][3];
                const f64 weight = w[y];
                const Vec3d pt = (q.mode == 0u)
                    ? Vec3d{A.x + B.x - origin.x, A.y + B.y - origin.y, A.z + B.z - origin.z}
                    : Vec3d{A.x + weight * (B.x - A.x), A.y + weight * (B.y - A.y), A.z + weight * (B.z - A.z)};
                net[i][j] = pt;
                const Vec3d* boundary = (j == 0) ? &E[0][i] : (i == 3 ? &E[1][j] : (j == 3 ? &E[2][3 - i] : (i == 0 ? &E[3][3 - j] : nullptr)));
                if (!boundary) continue;
                seam = std::max(seam, std::hypot(pt.x - boundary->x, pt.y - boundary->y, pt.z - boundary->z));
                for (int k = 0; k < 3 && matched; ++k) {
                    const f64 a = vcomp(A, k), b = vcomp(B, k), target = vcomp(*boundary, k);
                    if (q.mode == 0u) {
                        const f64 o = vcomp(origin, k);
                        if (a == o) matched = (b == target);
                        else if (b == o) matched = (a == target);
                        else {
                            ExactInt ia, ib, io, it;
                            if (!memo.get(a, ia) || !memo.get(b, ib) || !memo.get(o, io) || !memo.get(target, it)) {
                                numericErrHit = true;
                                return CellBound{true, "SOURCE_ACCURACY_NUMERIC", 0.0, 0.0, false};
                            }
                            matched = ((ia + ib - io) == it);
                        }
                    } else if (weight == 0.0 || a == b) {
                        matched = (a == target);
                    } else if (weight == 1.0) {
                        matched = (b == target);
                    } else {
                        ExactInt ia, ib, it, iw;
                        if (!memo.get(a, ia) || !memo.get(b, ib) || !memo.get(target, it) || !memo.get(weight, iw)) {
                            numericErrHit = true;
                            return CellBound{true, "SOURCE_ACCURACY_NUMERIC", 0.0, 0.0, false};
                        }
                        matched = ((it - ia).shl(1074u) == (iw * (ib - ia)));
                    }
                }
            }
        }

        f64 uu = 0.0, vv = 0.0, uv = 0.0;
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) {
                if (i < 2) {
                    uu = std::max(uu, std::hypot(
                        6.0 * (net[i + 2][j].x - 2.0 * net[i + 1][j].x + net[i][j].x),
                        6.0 * (net[i + 2][j].y - 2.0 * net[i + 1][j].y + net[i][j].y),
                        6.0 * (net[i + 2][j].z - 2.0 * net[i + 1][j].z + net[i][j].z)));
                }
                if (j < 2) {
                    vv = std::max(vv, std::hypot(
                        6.0 * (net[i][j + 2].x - 2.0 * net[i][j + 1].x + net[i][j].x),
                        6.0 * (net[i][j + 2].y - 2.0 * net[i][j + 1].y + net[i][j].y),
                        6.0 * (net[i][j + 2].z - 2.0 * net[i][j + 1].z + net[i][j].z)));
                }
                if (i < 3 && j < 3) {
                    uv = std::max(uv, std::hypot(
                        9.0 * (net[i + 1][j + 1].x - net[i + 1][j].x - net[i][j + 1].x + net[i][j].x),
                        9.0 * (net[i + 1][j + 1].y - net[i + 1][j].y - net[i][j + 1].y + net[i][j].y),
                        9.0 * (net[i + 1][j + 1].z - net[i + 1][j].z - net[i][j + 1].z + net[i][j].z)));
                }
            }
        }

        if (q.mode == 0u) {
            bool m0 = false, m1 = false;
            if (!straightMonotoneEdge(memo, E[0], m0, numericErrHit) ||
                !straightMonotoneEdge(memo, E[1], m1, numericErrHit)) {
                return CellBound{true, "SOURCE_ACCURACY_NUMERIC", 0.0, 0.0, false};
            }
            if (m0) uu = 0.0;
            if (m1) vv = 0.0;
            uv = 0.0;
        }

        const auto p0 = getEdgeParams(loop[0].edge, loop[0].reversed);
        const auto p1 = getEdgeParams(loop[1].edge, loop[1].reversed);
        f64 du = maxStep(p0);
        f64 dv = maxStep(p1);
        if (input.mode == AccuracyMode::FastPatch) {
            const auto p2 = getEdgeParams(loop[2].edge, loop[2].reversed);
            const auto p3 = getEdgeParams(loop[3].edge, loop[3].reversed);
            du = std::max(du, maxStep(p2));
            dv = std::max(dv, maxStep(p3));
        }

        f64 scale = 1.0;
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) {
                scale = std::max({scale, std::abs(E[i][j].x), std::abs(E[i][j].y), std::abs(E[i][j].z)});
            }
        }
        const f64 weights = (q.mode == 0u) ? 1.0 : (1.0 + std::abs(w[0]) + std::abs(w[1]) + std::abs(w[2]) + std::abs(w[3]));
        const f64 numExtra = (p0.size() > 2u && p1.size() > 2u) ? ((q.mode == 0u ? 128.0 : 512.0) * weights * weights) : 0.0;
        const f64 numeric = (128.0 + numExtra) * kPow2Neg24 * kSqrt3 * scale + kPow2Neg110;

        bool isStraightPlanar = false;
        if (planar) {
            std::vector<EdgeCp> qEdges(4);
            for (int i = 0; i < 4; ++i) qEdges[i].cp = E[i];
            if (!straightPlanarEdges(memo, qEdges, isStraightPlanar, numericErrHit)) {
                return CellBound{true, "SOURCE_ACCURACY_NUMERIC", 0.0, 0.0, false};
            }
        }
        const f64 shape = (planar && isStraightPlanar) ? 0.0 : (du * du * uu / 8.0 + dv * dv * vv / 8.0 + du * dv * uv / 4.0);
        return CellBound{false, {}, shape + seam, numeric + 1024.0 * kEps * scale, matched};
    };

    f64 shape = 0.0, numeric = 0.0;
    bool matched = true;
    std::string failure;
    bool domainBand = false;
    std::vector<std::string> coarseReasons;
    std::unordered_set<std::string> coarseSet;
    auto addCoarseReason = [&](const std::string& r) {
        if (coarseSet.insert(r).second) coarseReasons.push_back(r);
    };

    Vec3d encMin{std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
    Vec3d encMax{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    auto include = [&](const Vec3d& p) {
        encMin.x = std::min(encMin.x, p.x); encMin.y = std::min(encMin.y, p.y); encMin.z = std::min(encMin.z, p.z);
        encMax.x = std::max(encMax.x, p.x); encMax.y = std::max(encMax.y, p.y); encMax.z = std::max(encMax.z, p.z);
    };

    std::unordered_map<u32, std::vector<u32>> incidence;
    std::vector<u32> parents(fills.size());
    for (u32 i = 0; i < fills.size(); ++i) parents[i] = i;
    auto rootOf = [&](u32 i) -> u32 {
        while (parents[i] != i) i = parents[i];
        return i;
    };

    std::vector<CachedPlanarProof> computedProofs(fills.size());

    for (size_t i = 0; i < fills.size(); ++i) {
        const auto& fill = fills[i];
        std::vector<EdgeCp> edges;
        for (const auto& lp : fill.loops) {
            for (const auto& ref : lp) edges.push_back(segmentCp(ref.edge, ref.reversed));
        }

        bool hasQ = false;
        surface_builder::ClassifiedQuad q{};
        bool planarHint = fill.planar;
        CellBound bound{};

        if (input.mode == AccuracyMode::Worker) {
            hasQ = (i < input.fillHasQuad.size() && input.fillHasQuad[i] != 0u && i < input.fillQuads.size());
            if (hasQ) q = input.fillQuads[i];
            if (hasQ) {
                bound = quadBound(q, fill, fill.planar);
            } else {
                bool sp = false;
                if (fill.planar) {
                    if (!straightPlanarEdges(memo, edges, sp, numericErrHit)) {
                        return makeUnknown("SOURCE_ACCURACY_NUMERIC");
                    }
                }
                if (fill.planar && sp) {
                    f64 scale = 1.0;
                    for (const auto& e : edges) {
                        for (int k = 0; k < 4; ++k) {
                            scale = std::max({scale, std::abs(e.cp[k].x), std::abs(e.cp[k].y), std::abs(e.cp[k].z)});
                        }
                    }
                    bound = {false, {}, 0.0, 128.0 * kPow2Neg24 * kSqrt3 * scale + kPow2Neg110, true};
                } else if (fill.planar && i < input.workerCells.size() && input.workerCells[i].hasCell) {
                    const auto& wc = input.workerCells[i];
                    if (wc.cachedPlanar.valid) {
                        bound = {wc.cachedPlanar.isUnknown, wc.cachedPlanar.unknownReason,
                                 wc.cachedPlanar.shape, wc.cachedPlanar.numeric, wc.cachedPlanar.matched};
                    } else {
                        bound = planarBound(fill, edges, wc.planar, wc.positions, wc.indices, wc.boundary);
                        if (workLimitHit) return makeUnknown("SOURCE_ACCURACY_WORK_LIMIT");
                        if (numericErrHit) return makeUnknown("SOURCE_ACCURACY_NUMERIC");
                        computedProofs[i] = {true, bound.isUnknown, bound.unknownReason, bound.shape, bound.numeric, bound.matched};
                    }
                } else {
                    bound = {true, "SOURCE_CELL_FAMILY", 0.0, 0.0, false};
                }
            }
            if (workLimitHit) return makeUnknown("SOURCE_ACCURACY_WORK_LIMIT");
            if (numericErrHit) return makeUnknown("SOURCE_ACCURACY_NUMERIC");

            if (bound.isUnknown) {
                const auto& wc = (i < input.workerCells.size()) ? input.workerCells[i] : WorkerCellAccuracyInput{};
                if (!wc.hasCell || bound.unknownReason == "SOURCE_PLANAR_TRIANGULATION" ||
                    bound.unknownReason == "SOURCE_NONPLANAR_CONTROLS") {
                    // stays unknown
                } else {
                    bool hasBounds = wc.hasEnclosure;
                    Vec3d bMin = wc.enclosureMin;
                    Vec3d bMax = wc.enclosureMax;
                    bool allFinite = true;
                    for (const auto& e : edges) {
                        for (int k = 0; k < 4; ++k) {
                            if (!std::isfinite(e.cp[k].x) || !std::isfinite(e.cp[k].y) || !std::isfinite(e.cp[k].z)) {
                                allFinite = false;
                            }
                        }
                    }
                    if (fill.planar && allFinite) {
                        bool ep = false;
                        if (!exactPlanarEdges(memo, edges, ep, numericErrHit)) return makeUnknown("SOURCE_ACCURACY_NUMERIC");
                        if (!ep) {
                            bound = {true, "SOURCE_NONPLANAR_CONTROLS", 0.0, 0.0, false};
                            hasBounds = false;
                        } else {
                            bMin = {std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity(), std::numeric_limits<f64>::infinity()};
                            bMax = {-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
                            for (const auto& e : edges) {
                                for (int k = 0; k < 4; ++k) {
                                    bMin.x = std::min(bMin.x, e.cp[k].x); bMin.y = std::min(bMin.y, e.cp[k].y); bMin.z = std::min(bMin.z, e.cp[k].z);
                                    bMax.x = std::max(bMax.x, e.cp[k].x); bMax.y = std::max(bMax.y, e.cp[k].y); bMax.z = std::max(bMax.z, e.cp[k].z);
                                }
                            }
                            hasBounds = true;
                        }
                    }
                    if (hasBounds) {
                        include(bMin);
                        include(bMax);
                        domainBand = true;
                        addCoarseReason(bound.unknownReason);
                        bound = {false, {}, 0.0, 0.0, true};
                    }
                }
            }
        } else {
            // FastPatch mode
            bool isExactPlanar = false;
            if (!exactPlanarEdges(memo, edges, isExactPlanar, numericErrHit)) {
                return makeUnknown("SOURCE_ACCURACY_NUMERIC");
            }
            planarHint = fill.planar || isExactPlanar;
            cage_resolver::ResolvedCell fillWithPlanar = fill;
            fillWithPlanar.planar = isExactPlanar;
            hasQ = surface_builder::classifySurfaceCell(cage, fillWithPlanar, q);
            if (hasQ) {
                bound = quadBound(q, fill, isExactPlanar);
            } else {
                bool sp = false;
                if (isExactPlanar) {
                    if (!straightPlanarEdges(memo, edges, sp, numericErrHit)) {
                        return makeUnknown("SOURCE_ACCURACY_NUMERIC");
                    }
                }
                if (isExactPlanar && sp) {
                    f64 scale = 1.0;
                    for (const auto& e : edges) {
                        for (int k = 0; k < 4; ++k) {
                            scale = std::max({scale, std::abs(e.cp[k].x), std::abs(e.cp[k].y), std::abs(e.cp[k].z)});
                        }
                    }
                    bound = {false, {}, 0.0, 128.0 * kPow2Neg24 * kSqrt3 * scale + kPow2Neg110, true};
                } else if (planarHint) {
                    if (i < input.fpCachedPlanar.size() && input.fpCachedPlanar[i].valid) {
                        const auto& cp = input.fpCachedPlanar[i];
                        bound = {cp.isUnknown, cp.unknownReason, cp.shape, cp.numeric, cp.matched};
                    } else {
                        bool builtPlanar = false;
                        surface_builder::BuiltSplineCell builtCell;
                        if (isExactPlanar) {
                            // Ensure samples for all edges of this fill are populated
                            for (const auto& lp : fill.loops) {
                                for (const auto& ref : lp) (void)getFpEdgeSamples(ref.edge);
                            }
                            cage_resolver::ResolvedCell pFill = fill;
                            pFill.planar = true;
                            surface_builder::BuildSplineCellOptions bOpts{};
                            bOpts.angle = 10;
                            bOpts.edgeSamples = &fpSampleCache;
                            if (surface_builder::buildSplineCell(cage, pFill, bOpts, builtCell, nullptr) &&
                                builtCell.report.builder == "frame-planar") {
                                builtPlanar = true;
                            }
                        }
                        if (builtPlanar) {
                            bound = planarBound(fill, edges, true, builtCell.positions, builtCell.indices, builtCell.boundary);
                        } else {
                            bound = {true, isExactPlanar ? "SOURCE_CELL_FAMILY" : "SOURCE_NONPLANAR_CONTROLS", 0.0, 0.0, false};
                        }
                        if (workLimitHit) return makeUnknown("SOURCE_ACCURACY_WORK_LIMIT");
                        if (numericErrHit) return makeUnknown("SOURCE_ACCURACY_NUMERIC");
                        computedProofs[i] = {true, bound.isUnknown, bound.unknownReason, bound.shape, bound.numeric, bound.matched};
                    }
                } else {
                    bound = {true, "SOURCE_CELL_FAMILY", 0.0, 0.0, false};
                }
            }
            if (workLimitHit) return makeUnknown("SOURCE_ACCURACY_WORK_LIMIT");
            if (numericErrHit) return makeUnknown("SOURCE_ACCURACY_NUMERIC");

            if (bound.isUnknown) {
                if (bound.unknownReason == "SOURCE_PLANAR_TRIANGULATION" ||
                    bound.unknownReason == "SOURCE_NONPLANAR_CONTROLS") {
                    // stays unknown
                } else if (planarHint) {
                    if (!isExactPlanar) {
                        bound = {true, "SOURCE_NONPLANAR_CONTROLS", 0.0, 0.0, false};
                    } else {
                        for (const auto& e : edges) {
                            for (int k = 0; k < 4; ++k) include(e.cp[k]);
                        }
                        domainBand = true;
                        addCoarseReason(bound.unknownReason);
                        bound = {false, {}, 0.0, 0.0, true};
                    }
                } else {
                    for (const auto& e : edges) {
                        for (int k = 0; k < 4; ++k) include(e.cp[k]);
                    }
                    if (input.hasLocalBounds) {
                        include(input.localBoundsMin);
                        include(input.localBoundsMax);
                    }
                    domainBand = true;
                    addCoarseReason(bound.unknownReason);
                    bound = {false, {}, 0.0, 0.0, true};
                }
            }
        }

        if (bound.isUnknown) {
            if (failure.empty()) failure = bound.unknownReason;
            continue;
        }

        for (const auto& e : edges) {
            for (int k = 0; k < 4; ++k) include(e.cp[k]);
        }
        if (hasQ) {
            const Vec3d& p0 = q.edges[0][0];
            f64 maxD = 0.0;
            for (int a = 0; a < 4; ++a) {
                for (int b = 0; b < 4; ++b) {
                    maxD = std::max(maxD, std::hypot(q.edges[a][b].x - p0.x, q.edges[a][b].y - p0.y, q.edges[a][b].z - p0.z));
                }
            }
            const f64 radius = maxD * 4.0;
            include({p0.x - radius, p0.y - radius, p0.z - radius});
            include({p0.x + radius, p0.y + radius, p0.z + radius});
        } else if (input.mode == AccuracyMode::Worker && i < input.workerCells.size() && input.workerCells[i].hasNativeEnclosure) {
            include(input.workerCells[i].nativeEnclosureMin);
            include(input.workerCells[i].nativeEnclosureMax);
        }

        if (!std::isfinite(bound.shape + bound.numeric)) {
            if (failure.empty()) failure = "SOURCE_ACCURACY_NUMERIC";
            continue;
        }
        shape = std::max(shape, bound.shape);
        numeric = std::max(numeric, bound.numeric);
        matched = matched && bound.matched;
        for (const auto& lp : fill.loops) {
            for (const auto& ref : lp) incidence[ref.edge].push_back(static_cast<u32>(i));
        }
    }

    if (!failure.empty()) {
        auto r = makeUnknown(failure);
        r.computedPlanarProofs = std::move(computedProofs);
        return r;
    }

    bool closed = !incidence.empty();
    if (closed) {
        for (const auto& [_, list] : incidence) {
            if (list.size() != 2u) { closed = false; break; }
        }
    }
    for (const auto& [_, list] : incidence) {
        for (size_t j = 1; j < list.size(); ++j) {
            const u32 a = rootOf(list[0]);
            const u32 b = rootOf(list[j]);
            if (a != b) parents[std::max(a, b)] = std::min(a, b);
        }
    }
    std::unordered_set<u32> compSet;
    for (u32 i = 0; i < fills.size(); ++i) compSet.insert(rootOf(i));
    const u32 components = static_cast<u32>(compSet.size());

    const bool componentBand = (components > 1u && closed && !domainBand);
    if (componentBand) addCoarseReason("SOURCE_COMPONENT_RELATION");
    if (domainBand) {
        shape = std::hypot(encMax.x - encMin.x, encMax.y - encMin.y, encMax.z - encMin.z);
        const f64 maxAbs = std::max({1.0,
                                     std::abs(encMin.x), std::abs(encMin.y), std::abs(encMin.z),
                                     std::abs(encMax.x), std::abs(encMax.y), std::abs(encMax.z)});
        numeric = std::max(numeric, 256.0 * kPow2Neg24 * maxAbs);
    }

    const bool envelope = closed && matched;
    SourceAccuracyResult res;
    res.version = 1u;
    res.reference = "cubic-surface-complex";
    res.surfaceCertified = true;
    res.hasErrors = true;
    res.surfaceError = (shape + numeric) * (1.0 + 1024.0 * kEps);
    res.tessellationError = shape;
    res.numericError = numeric;
    res.solidEnvelopeCertified = envelope;
    res.closedParameterization = closed;
    res.parameterComponents = components;
    res.boundaryMatched = matched;
    res.solidBand = domainBand ? "enclosing-reference-domain"
                               : (componentBand ? "component-clearance" : "matched-parameterization");
    if (domainBand || componentBand) {
        res.hasEnclosingDomain = true;
        res.enclosingMin = encMin;
        res.enclosingMax = encMax;
    }
    if (componentBand) {
        res.hasEnclosingError = true;
        res.enclosingError = std::hypot(encMax.x - encMin.x, encMax.y - encMin.y, encMax.z - encMin.z) + numeric;
    }
    res.coarseReasons = std::move(coarseReasons);
    res.reason = envelope ? "" : (!matched ? "SOURCE_BOUNDARY_MISMATCH"
                                           : (!closed ? "SOURCE_OPEN_PARAMETERIZATION" : "SOURCE_COMPONENT_RELATION"));
    res.computedPlanarProofs = std::move(computedProofs);
    return res;
}

} // namespace frame::source_accuracy
