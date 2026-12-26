#include "geometry/boolean_kernel.hpp"
#include "geometry/boolean_kernel_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::cad::boolean_kernel {

namespace {

using namespace detail;

inline f64 nowMs() {
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<f64, std::milli>(Clock::now().time_since_epoch()).count();
}

static constexpr std::array<u32, 16> kGridLevels = {
    12, 16, 20, 24, 28, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192
};

inline int clampCell(int x, int g) {
    return x < 0 ? 0 : (x >= g ? g - 1 : x);
}

struct Cell2Key {
    i64 x = 0;
    i64 y = 0;
    bool operator==(const Cell2Key&) const = default;
};

struct Cell2KeyHash {
    size_t operator()(const Cell2Key& k) const noexcept {
        u64 h = static_cast<u64>(k.x) * 0x9E3779B97F4A7C15ULL;
        h ^= static_cast<u64>(k.y) * 0xBF58476D1CE4E5B9ULL + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

struct Cell3Key {
    i64 x = 0;
    i64 y = 0;
    i64 z = 0;
    bool operator==(const Cell3Key&) const = default;
};

struct Cell3KeyHash {
    size_t operator()(const Cell3Key& k) const noexcept {
        u64 h = static_cast<u64>(k.x) * 0x9E3779B97F4A7C15ULL;
        h ^= static_cast<u64>(k.y) * 0xBF58476D1CE4E5B9ULL + (h << 6) + (h >> 2);
        h ^= static_cast<u64>(k.z) * 0x94D049BB133111EBULL + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

struct PairSet32 {
    std::vector<u32> a;
    std::vector<u32> b;
    std::vector<u8> u;
    u32 mask = 0;
    u32 n = 0;

    explicit PairSet32(size_t cap = 64) {
        const u32 c = nextPow2(std::max<size_t>(16, cap));
        a.resize(c);
        b.resize(c);
        u.assign(c, 0);
        mask = c - 1u;
    }

    static inline u32 hash(u32 x, u32 y) {
        return ((x ^ 2654435769u) * 2246822507u) ^ ((y ^ 3266489909u) * 668265263u);
    }

    bool has(u32 x, u32 y) const {
        u32 s = hash(x, y) & mask;
        while (u[s]) {
            if (a[s] == x && b[s] == y) return true;
            s = (s + 1u) & mask;
        }
        return false;
    }

    bool add(u32 x, u32 y) {
        if ((static_cast<size_t>(n) + 1) * 10 > u.size() * 7) grow();
        u32 s = hash(x, y) & mask;
        while (u[s]) {
            if (a[s] == x && b[s] == y) return false;
            s = (s + 1u) & mask;
        }
        u[s] = 1;
        a[s] = x;
        b[s] = y;
        ++n;
        return true;
    }

    void grow() {
        std::vector<u32> oa = std::move(a);
        std::vector<u32> ob = std::move(b);
        std::vector<u8> ou = std::move(u);
        const size_t cap = ou.size() << 1;
        a.assign(cap, 0);
        b.assign(cap, 0);
        u.assign(cap, 0);
        mask = static_cast<u32>(cap - 1);
        n = 0;
        for (size_t i = 0; i < ou.size(); ++i) {
            if (ou[i]) add(oa[i], ob[i]);
        }
    }
};

// ============================================================================
// Discovery: Pair Frame, Encoding, Grid Rasterization, Exact SAT & Segment Hits
// ============================================================================

PairFrame computePairFrame(const PreparedMesh& A, const PreparedMesh& B) {
    f64 lo0[3] = {1e300, 1e300, 1e300};
    f64 hi0[3] = {-1e300, -1e300, -1e300};
    const PreparedMesh* arr[2] = {&A, &B};
    for (const PreparedMesh* M : arr) {
        const auto& p = M->pos;
        for (size_t i = 0; i + 2 < p.size(); i += 3) {
            const f64 x = p[i], y = p[i + 1], z = p[i + 2];
            if (x < lo0[0]) lo0[0] = x;
            if (x > hi0[0]) hi0[0] = x;
            if (y < lo0[1]) lo0[1] = y;
            if (y > hi0[1]) hi0[1] = y;
            if (z < lo0[2]) lo0[2] = z;
            if (z > hi0[2]) hi0[2] = z;
        }
    }
    PairFrame pf{};
    for (int d = 0; d < 3; ++d) {
        pf.mid[d] = (lo0[d] + hi0[d]) * 0.5;
        pf.half[d] = std::max(1e-12, (hi0[d] - lo0[d]) * 0.5);
    }
    return pf;
}

struct UsedBoundsNorm {
    f64 lo[3]{};
    f64 hi[3]{};
};

UsedBoundsNorm booleanUsedBounds(const PreparedMesh& mesh, const PairFrame& pf) {
    f64 lo[3] = {kInf, kInf, kInf};
    f64 hi[3] = {-kInf, -kInf, -kInf};
    for (u32 vertex : mesh.triV) {
        const size_t base = static_cast<size_t>(vertex) * 3;
        for (int k = 0; k < 3; ++k) {
            const f64 x = mesh.pos[base + k];
            if (x < lo[k]) lo[k] = x;
            if (x > hi[k]) hi[k] = x;
        }
    }
    UsedBoundsNorm out{};
    for (int k = 0; k < 3; ++k) {
        out.lo[k] = (lo[k] - pf.mid[k]) / pf.half[k] - kBoxPadding;
        out.hi[k] = (hi[k] - pf.mid[k]) / pf.half[k] + kBoxPadding;
    }
    return out;
}

void buildBooleanGridBoxesFor(const PreparedMesh& mesh,
                              const PairFrame& pf,
                              const UsedBoundsNorm& other,
                              std::vector<u32>& outBoxes,
                              std::vector<u32>& outActive) {
    const u32 tc = mesh.triCount();
    outBoxes.resize(static_cast<size_t>(tc) * 2);
    outActive.clear();
    outActive.reserve(std::min<u32>(tc, 1024u));
    const auto& p = mesh.pos;
    const auto& ix = mesh.triV;
    for (u32 i = 0; i < tc; ++i) {
        const size_t a = static_cast<size_t>(ix[static_cast<size_t>(i) * 3]) * 3;
        const size_t b = static_cast<size_t>(ix[static_cast<size_t>(i) * 3 + 1]) * 3;
        const size_t c = static_cast<size_t>(ix[static_cast<size_t>(i) * 3 + 2]) * 3;
        u32 low = 0, high = 0;
        bool inside = true;
        for (int k = 0; k < 3; ++k) {
            const f64 mn = std::min({p[a + k], p[b + k], p[c + k]});
            const f64 mx = std::max({p[a + k], p[b + k], p[c + k]});
            const f32 lo = static_cast<f32>((mn - pf.mid[k]) / pf.half[k] - kBoxPadding);
            const f32 hi = static_cast<f32>((mx - pf.mid[k]) / pf.half[k] + kBoxPadding);
            if (static_cast<f64>(lo) > other.hi[k] || static_cast<f64>(hi) < other.lo[k]) inside = false;
            low |= static_cast<u32>(clampCell(static_cast<int>(std::floor((static_cast<f64>(lo) + 1.0) * 64.0)), 128)) << (7 * k);
            high |= static_cast<u32>(clampCell(static_cast<int>(std::floor((static_cast<f64>(hi) + 1.0) * 64.0)), 128)) << (7 * k);
        }
        outBoxes[static_cast<size_t>(i) * 2] = low;
        outBoxes[static_cast<size_t>(i) * 2 + 1] = high;
        if (inside) outActive.push_back(mesh.triFace[i]);
    }
}

struct EncodedMesh {
    u32 n = 0;
    std::vector<f64> p;       // 9 * n
    std::vector<f64> ed;      // 9 * n
    std::vector<f64> nr;      // 3 * n
    std::vector<f32> lo;      // 3 * n
    std::vector<f32> hi;      // 3 * n
    std::vector<u16> s24;     // n
    std::vector<f64> planeLo; // n
    std::vector<f64> planeHi; // n
    f64 thinMean = 0.0;
    f64 glo[3] = {1e300, 1e300, 1e300};
    f64 ghi[3] = {-1e300, -1e300, -1e300};
};

EncodedMesh encodeMesh(const PreparedMesh& m, const PairFrame& f, const std::vector<u32>* candidates) {
    EncodedMesh E{};
    const u32 n = candidates ? static_cast<u32>(candidates->size()) : m.triCount();
    E.n = n;
    E.p.resize(static_cast<size_t>(n) * 9);
    E.ed.resize(static_cast<size_t>(n) * 9);
    E.nr.resize(static_cast<size_t>(n) * 3);
    E.lo.resize(static_cast<size_t>(n) * 3);
    E.hi.resize(static_cast<size_t>(n) * 3);
    E.s24.resize(n);
    E.planeLo.resize(n);
    E.planeHi.resize(n);

    f64 thin = 0.0;
    const auto& src = m.pos;
    const auto& tv = m.triV;
    const f64* m0 = f.mid;
    const f64* h0 = f.half;

    for (u32 i = 0; i < n; ++i) {
        const size_t to = static_cast<size_t>(i) * 3;
        const size_t k = static_cast<size_t>(i) * 9;
        const size_t source = candidates ? static_cast<size_t>((*candidates)[i]) * 3 : to;
        const size_t ia = static_cast<size_t>(tv[source]) * 3;
        const size_t ib = static_cast<size_t>(tv[source + 1]) * 3;
        const size_t ic = static_cast<size_t>(tv[source + 2]) * 3;
        const f64 x0 = (src[ia] - m0[0]) / h0[0];
        const f64 y0 = (src[ia + 1] - m0[1]) / h0[1];
        const f64 z0 = (src[ia + 2] - m0[2]) / h0[2];
        const f64 x1 = (src[ib] - m0[0]) / h0[0];
        const f64 y1 = (src[ib + 1] - m0[1]) / h0[1];
        const f64 z1 = (src[ib + 2] - m0[2]) / h0[2];
        const f64 x2 = (src[ic] - m0[0]) / h0[0];
        const f64 y2 = (src[ic + 1] - m0[1]) / h0[1];
        const f64 z2 = (src[ic + 2] - m0[2]) / h0[2];

        E.p[k] = x0; E.p[k + 1] = y0; E.p[k + 2] = z0;
        E.p[k + 3] = x1; E.p[k + 4] = y1; E.p[k + 5] = z1;
        E.p[k + 6] = x2; E.p[k + 7] = y2; E.p[k + 8] = z2;

        f64 l = std::min({x0, x1, x2}) - kBoxPadding;
        f64 h = std::max({x0, x1, x2}) + kBoxPadding;
        E.lo[to] = static_cast<f32>(l);
        E.hi[to] = static_cast<f32>(h);
        if (l < E.glo[0]) E.glo[0] = l;
        if (h > E.ghi[0]) E.ghi[0] = h;

        l = std::min({y0, y1, y2}) - kBoxPadding;
        h = std::max({y0, y1, y2}) + kBoxPadding;
        E.lo[to + 1] = static_cast<f32>(l);
        E.hi[to + 1] = static_cast<f32>(h);
        if (l < E.glo[1]) E.glo[1] = l;
        if (h > E.ghi[1]) E.ghi[1] = h;

        l = std::min({z0, z1, z2}) - kBoxPadding;
        h = std::max({z0, z1, z2}) + kBoxPadding;
        E.lo[to + 2] = static_cast<f32>(l);
        E.hi[to + 2] = static_cast<f32>(h);
        if (l < E.glo[2]) E.glo[2] = l;
        if (h > E.ghi[2]) E.ghi[2] = h;

        const f64 ax = x1 - x0, ay = y1 - y0, az = z1 - z0;
        const f64 bx = x2 - x0, by = y2 - y0, bz = z2 - z0;
        const f64 nx = ay * bz - az * by;
        const f64 ny = az * bx - ax * bz;
        const f64 nz = ax * by - ay * bx;
        E.nr[to] = nx; E.nr[to + 1] = ny; E.nr[to + 2] = nz;

        const f64 dx = x2 - x1, dy = y2 - y1, dz = z2 - z1;
        const f64 ex = x0 - x2, ey = y0 - y2, ez = z0 - z2;
        E.ed[k] = ax; E.ed[k + 1] = ay; E.ed[k + 2] = az;
        E.ed[k + 3] = dx; E.ed[k + 4] = dy; E.ed[k + 5] = dz;
        E.ed[k + 6] = ex; E.ed[k + 7] = ey; E.ed[k + 8] = ez;

        const f64 e0 = ax * ax + ay * ay + az * az;
        const f64 e1 = dx * dx + dy * dy + dz * dz;
        const f64 e2 = ex * ex + ey * ey + ez * ez;
        const f64 l2 = nx * nx + ny * ny + nz * nz;
        thin += std::sqrt(l2) / std::max({1e-30, e0, e1, e2});

        const int gx0 = clampCell(static_cast<int>(std::floor((static_cast<f64>(E.lo[to]) + 1.0) * 12.0)), 24);
        const int gx1 = clampCell(static_cast<int>(std::floor((static_cast<f64>(E.hi[to]) + 1.0) * 12.0)), 24);
        const int gy0 = clampCell(static_cast<int>(std::floor((static_cast<f64>(E.lo[to + 1]) + 1.0) * 12.0)), 24);
        const int gy1 = clampCell(static_cast<int>(std::floor((static_cast<f64>(E.hi[to + 1]) + 1.0) * 12.0)), 24);
        const int gz0 = clampCell(static_cast<int>(std::floor((static_cast<f64>(E.lo[to + 2]) + 1.0) * 12.0)), 24);
        const int gz1 = clampCell(static_cast<int>(std::floor((static_cast<f64>(E.hi[to + 2]) + 1.0) * 12.0)), 24);
        E.s24[i] = static_cast<u16>((gx1 - gx0 + 1) * (gy1 - gy0 + 1) * (gz1 - gz0 + 1));

        const f64 ep = 1e-11 * std::sqrt(l2);
        const f64 q0 = x0 * nx + y0 * ny + z0 * nz;
        const f64 q1 = x1 * nx + y1 * ny + z1 * nz;
        const f64 q2 = x2 * nx + y2 * ny + z2 * nz;
        E.planeLo[i] = std::min({q0, q1, q2}) - ep;
        E.planeHi[i] = std::max({q0, q1, q2}) + ep;
    }
    E.thinMean = n ? thin / static_cast<f64>(n) : 0.0;
    return E;
}

bool objectOverlap(const EncodedMesh& A, const EncodedMesh& B) {
    return !(A.ghi[0] < B.glo[0] || B.ghi[0] < A.glo[0] ||
             A.ghi[1] < B.glo[1] || B.ghi[1] < A.glo[1] ||
             A.ghi[2] < B.glo[2] || B.ghi[2] < A.glo[2]);
}

u32 med24(const EncodedMesh& E) {
    std::vector<u32> h(13825, 0);
    for (u32 i = 0; i < E.n; ++i) ++h[E.s24[i]];
    const u32 target = (E.n + 1u) >> 1;
    u32 s = 0;
    for (u32 v = 1; v < 13825; ++v) {
        s += h[v];
        if (s >= target) return v;
    }
    return 1u;
}

struct PairMeta {
    i32 cls = 0; // 0 = N, 1 = M, 2 = S
    u32 medA = 1;
    u32 medB = 1;
    f64 outFrac = 0.0;
    f64 rho = 0.0;
    f64 nEff = 0.0;
};

PairMeta computeMeta(const EncodedMesh& A, const EncodedMesh& B) {
    PairMeta m{};
    m.medA = med24(A);
    m.medB = med24(B);
    u32 ba = 0, bb = 0;
    for (u32 i = 0; i < A.n; ++i) if (A.s24[i] > 8u * m.medA) ++ba;
    for (u32 i = 0; i < B.n; ++i) if (B.s24[i] > 8u * m.medB) ++bb;
    const f64 n = static_cast<f64>(A.n) + static_cast<f64>(B.n);
    m.outFrac = n > 0.0 ? static_cast<f64>(ba + bb) / n : 0.0;
    m.rho = n > 0.0 ? (A.thinMean * static_cast<f64>(A.n) + B.thinMean * static_cast<f64>(B.n)) / n : 0.0;
    m.cls = m.rho < 0.3 ? 2 : (m.outFrac > 6e-3 ? 1 : 0);
    m.nEff = std::sqrt(static_cast<f64>(A.n) * static_cast<f64>(B.n));
    return m;
}

u32 quantizeGrid(f64 x) {
    u32 best = kGridLevels[0];
    f64 d = 1e300;
    for (u32 g : kGridLevels) {
        const f64 z = std::abs(std::log(static_cast<f64>(g) / x));
        if (z < d) {
            d = z;
            best = g;
        }
    }
    return best;
}

u32 chooseG(const EncodedMesh& A, const EncodedMesh& B, const PairMeta& m) {
    const f64 ratio = static_cast<f64>(std::max(A.n, B.n)) / static_cast<f64>(std::max<u32>(1u, std::min(A.n, B.n)));
    const f64 asym = std::pow(ratio, -0.05);
    if (m.cls == 0) return quantizeGrid(23.43 * std::pow(m.nEff / 6400.0, 0.297) * asym);
    if (m.cls == 1) {
        return quantizeGrid(51.69 * std::pow(m.nEff / 6400.0, 0.83) *
                            std::pow(std::min(0.3, std::max(6e-3, m.outFrac)) / 0.04, -0.25) * asym);
    }
    return quantizeGrid(85.61 * std::pow(m.nEff / 6400.0, 0.491));
}

std::vector<u16> computeRanges(const EncodedMesh& E, u32 g) {
    std::vector<u16> r(static_cast<size_t>(E.n) * 6);
    const f64 s = static_cast<f64>(g) * 0.5;
    const int gi = static_cast<int>(g);
    for (u32 i = 0; i < E.n; ++i) {
        const size_t o = static_cast<size_t>(i) * 3;
        const size_t q = static_cast<size_t>(i) * 6;
        r[q] = static_cast<u16>(clampCell(static_cast<int>(std::floor((static_cast<f64>(E.lo[o]) + 1.0) * s)), gi));
        r[q + 3] = static_cast<u16>(clampCell(static_cast<int>(std::floor((static_cast<f64>(E.hi[o]) + 1.0) * s)), gi));
        r[q + 1] = static_cast<u16>(clampCell(static_cast<int>(std::floor((static_cast<f64>(E.lo[o + 1]) + 1.0) * s)), gi));
        r[q + 4] = static_cast<u16>(clampCell(static_cast<int>(std::floor((static_cast<f64>(E.hi[o + 1]) + 1.0) * s)), gi));
        r[q + 2] = static_cast<u16>(clampCell(static_cast<int>(std::floor((static_cast<f64>(E.lo[o + 2]) + 1.0) * s)), gi));
        r[q + 5] = static_cast<u16>(clampCell(static_cast<int>(std::floor((static_cast<f64>(E.hi[o + 2]) + 1.0) * s)), gi));
    }
    return r;
}

void emitAABB(const std::vector<u16>& R, u32 i, u32 g, std::vector<u32>& out) {
    const size_t o = static_cast<size_t>(i) * 6;
    const u32 x0 = R[o], x1 = R[o + 3];
    const u32 y0 = R[o + 1], y1 = R[o + 4];
    const u32 z0 = R[o + 2], z1 = R[o + 5];
    for (u32 z = z0; z <= z1; ++z) {
        for (u32 y = y0; y <= y1; ++y) {
            u32 c = z * g * g + y * g + x0;
            for (u32 x = x0; x <= x1; ++x) out.push_back(c++);
        }
    }
}

void emitSorted(const EncodedMesh& E, const std::vector<u16>& R, u32 i, u32 g, std::vector<u32>& out) {
    const size_t o3 = static_cast<size_t>(i) * 3;
    const size_t k = static_cast<size_t>(i) * 9;
    const f64 nx = E.nr[o3], ny = E.nr[o3 + 1], nz = E.nr[o3 + 2];
    const f64 anx = std::abs(nx), any = std::abs(ny), anz = std::abs(nz);
    int w, u, v;
    f64 nw, nu, nv;
    if (anx >= any && anx >= anz) {
        w = 0; u = 1; v = 2; nw = nx; nu = ny; nv = nz;
    } else if (any >= anz) {
        w = 1; u = 0; v = 2; nw = ny; nu = nx; nv = nz;
    } else {
        w = 2; u = 0; v = 1; nw = nz; nu = nx; nv = ny;
    }
    if (std::abs(nw) < 1e-15) {
        emitAABB(R, i, g, out);
        return;
    }
    f64 U0 = E.p[k + u], V0 = E.p[k + v];
    f64 U1 = E.p[k + 3 + u], V1 = E.p[k + 3 + v];
    f64 U2 = E.p[k + 6 + u], V2 = E.p[k + 6 + v];
    if (V0 > V1) { std::swap(V0, V1); std::swap(U0, U1); }
    if (V1 > V2) { std::swap(V1, V2); std::swap(U1, U2); }
    if (V0 > V1) { std::swap(V0, V1); std::swap(U0, U1); }

    const f64 d02 = V2 - V0;
    const f64 s02 = std::abs(d02) > 1e-30 ? (U2 - U0) / d02 : 0.0;
    const f64 s01 = std::abs(V1 - V0) > 1e-30 ? (U1 - U0) / (V1 - V0) : 0.0;
    const f64 s12 = std::abs(V2 - V1) > 1e-30 ? (U2 - U1) / (V2 - V1) : 0.0;
    const f64 iv = 1.0 / nw;
    const f64 au = -nu * iv, av = -nv * iv;
    const f64 cc = (nx * E.p[k] + ny * E.p[k + 1] + nz * E.p[k + 2]) * iv;
    const f64 h = 1.0 / static_cast<f64>(g);
    const f64 ww = 2.0 / static_cast<f64>(g);
    const f64 sc = static_cast<f64>(g) * 0.5;
    const f64 e = 1e-7;
    const f64 rad = h * (std::abs(au) + std::abs(av)) + e;
    const f64 lw = static_cast<f64>(E.lo[o3 + w]);
    const f64 hw = static_cast<f64>(E.hi[o3 + w]);
    const int gi = static_cast<int>(g);
    const int v0 = clampCell(static_cast<int>(std::floor((V0 - e + 1.0) * sc)), gi);
    const int v1 = clampCell(static_cast<int>(std::floor((V2 + e + 1.0) * sc)), gi);
    const int z0 = clampCell(static_cast<int>(std::floor((lw + 1.0) * sc)), gi);
    const int z1 = clampCell(static_cast<int>(std::floor((hw + 1.0) * sc)), gi);

    for (int vv = v0; vv <= v1; ++vv) {
        const f64 cv = -1.0 + (static_cast<f64>(vv) + 0.5) * ww;
        const f64 ya = std::max(V0, cv - h - e);
        const f64 yb = std::min(V2, cv + h + e);
        if (ya > yb) continue;
        const f64 la = U0 + (ya - V0) * s02;
        const f64 sa = ya <= V1 ? U0 + (ya - V0) * s01 : U1 + (ya - V1) * s12;
        const f64 lb = U0 + (yb - V0) * s02;
        const f64 sb = yb <= V1 ? U0 + (yb - V0) * s01 : U1 + (yb - V1) * s12;
        f64 mn = std::min({la, sa, lb, sb});
        f64 mx = std::max({la, sa, lb, sb});
        if (ya <= V1 && V1 <= yb) {
            if (U1 < mn) mn = U1;
            if (U1 > mx) mx = U1;
        }
        const int a = clampCell(static_cast<int>(std::floor((mn - e + 1.0) * sc)), gi);
        const int b = clampCell(static_cast<int>(std::floor((mx + e + 1.0) * sc)), gi);
        for (int uu = a; uu <= b; ++uu) {
            const f64 cu = -1.0 + (static_cast<f64>(uu) + 0.5) * ww;
            const f64 wc = cc + au * cu + av * cv;
            const int AA = static_cast<int>(std::floor((std::max(lw, wc - rad) + 1.0) * sc));
            const int BB = static_cast<int>(std::floor((std::min(hw, wc + rad) + 1.0) * sc));
            const int A0 = std::max(z0, std::min(z1, AA));
            const int B0 = std::max(z0, std::min(z1, BB));
            if (A0 > B0) continue;
            u32 step, base;
            if (w == 0) {
                step = 1u;
                base = static_cast<u32>(vv) * g * g + static_cast<u32>(uu) * g + static_cast<u32>(A0);
            } else if (w == 1) {
                step = g;
                base = static_cast<u32>(vv) * g * g + static_cast<u32>(A0) * g + static_cast<u32>(uu);
            } else {
                step = g * g;
                base = static_cast<u32>(A0) * g * g + static_cast<u32>(vv) * g + static_cast<u32>(uu);
            }
            for (int ww0 = A0, c = static_cast<int>(base); ww0 <= B0; ++ww0, c += static_cast<int>(step)) {
                out.push_back(static_cast<u32>(c));
            }
        }
    }
}

struct CellPostings {
    std::vector<u32> c;
    std::vector<u32> b;
};

CellPostings buildCells(const EncodedMesh& E, u32 g, i32 mode, u32 med) {
    CellPostings res{};
    res.b.resize(static_cast<size_t>(E.n) + 1, 0);
    const auto R = computeRanges(E, g);
    res.c.reserve(std::max<size_t>(1024, static_cast<size_t>(E.n) * 12));
    for (u32 i = 0; i < E.n; ++i) {
        if (mode == 2 || (mode == 1 && E.s24[i] > 8u * med)) {
            emitSorted(E, R, i, g, res.c);
        } else {
            emitAABB(R, i, g, res.c);
        }
        res.b[i + 1] = static_cast<u32>(res.c.size());
    }
    return res;
}

inline bool aabbOv(const EncodedMesh& A, u32 a, const EncodedMesh& B, u32 b) {
    const size_t x = static_cast<size_t>(a) * 3;
    const size_t y = static_cast<size_t>(b) * 3;
    return !(A.hi[x] < B.lo[y] || B.hi[y] < A.lo[x] ||
             A.hi[x + 1] < B.lo[y + 1] || B.hi[y + 1] < A.lo[x + 1] ||
             A.hi[x + 2] < B.lo[y + 2] || B.hi[y + 2] < A.lo[x + 2]);
}

inline bool sepCached(f64 ax, f64 ay, f64 az, f64 lo, f64 hi, const EncodedMesh& B, u32 b) {
    if (ax * ax + ay * ay + az * az < 1e-30) return false;
    const size_t o = static_cast<size_t>(b) * 9;
    f64 q = B.p[o] * ax + B.p[o + 1] * ay + B.p[o + 2] * az;
    f64 mn = q, mx = q;
    q = B.p[o + 3] * ax + B.p[o + 4] * ay + B.p[o + 5] * az;
    if (q < mn) mn = q;
    if (q > mx) mx = q;
    q = B.p[o + 6] * ax + B.p[o + 7] * ay + B.p[o + 8] * az;
    if (q < mn) mn = q;
    if (q > mx) mx = q;
    return mx < lo || mn > hi;
}

inline bool faceReject(const EncodedMesh& A, u32 a, const EncodedMesh& B, u32 b) {
    size_t n = static_cast<size_t>(a) * 3;
    if (sepCached(A.nr[n], A.nr[n + 1], A.nr[n + 2], A.planeLo[a], A.planeHi[a], B, b)) return true;
    n = static_cast<size_t>(b) * 3;
    return sepCached(B.nr[n], B.nr[n + 1], B.nr[n + 2], B.planeLo[b], B.planeHi[b], A, a);
}

inline bool sepExact(const EncodedMesh& A, u32 a, const EncodedMesh& B, u32 b, f64 ax, f64 ay, f64 az) {
    const f64 l2 = ax * ax + ay * ay + az * az;
    if (l2 < 1e-24) return false;
    const size_t oa = static_cast<size_t>(a) * 9;
    const size_t ob = static_cast<size_t>(b) * 9;
    f64 x = A.p[oa] * ax + A.p[oa + 1] * ay + A.p[oa + 2] * az;
    f64 amin = x, amax = x;
    x = A.p[oa + 3] * ax + A.p[oa + 4] * ay + A.p[oa + 5] * az;
    if (x < amin) amin = x;
    if (x > amax) amax = x;
    x = A.p[oa + 6] * ax + A.p[oa + 7] * ay + A.p[oa + 8] * az;
    if (x < amin) amin = x;
    if (x > amax) amax = x;
    x = B.p[ob] * ax + B.p[ob + 1] * ay + B.p[ob + 2] * az;
    f64 bmin = x, bmax = x;
    x = B.p[ob + 3] * ax + B.p[ob + 4] * ay + B.p[ob + 5] * az;
    if (x < bmin) bmin = x;
    if (x > bmax) bmax = x;
    x = B.p[ob + 6] * ax + B.p[ob + 7] * ay + B.p[ob + 8] * az;
    if (x < bmin) bmin = x;
    if (x > bmax) bmax = x;
    const f64 eps = 1e-11 * std::sqrt(l2);
    return amax < bmin - eps || bmax < amin - eps;
}

int exactE4D(const EncodedMesh& A, u32 a, const EncodedMesh& B, u32 b) {
    const size_t ba = static_cast<size_t>(a) * 9;
    const size_t bb = static_cast<size_t>(b) * 9;
    for (int i = 0; i < 3; ++i) {
        const size_t ea2 = ba + static_cast<size_t>(i) * 3;
        const f64 ax = A.ed[ea2], ay = A.ed[ea2 + 1], az = A.ed[ea2 + 2];
        const int ao = (i + 2) % 3;
        const size_t aa = ba + static_cast<size_t>(i) * 3;
        const size_t aoo = ba + static_cast<size_t>(ao) * 3;
        for (int j = 0; j < 3; ++j) {
            const size_t eb2 = bb + static_cast<size_t>(j) * 3;
            const f64 bx = B.ed[eb2], by = B.ed[eb2 + 1], bz = B.ed[eb2 + 2];
            const f64 cx2 = ay * bz - az * by;
            const f64 cy2 = az * bx - ax * bz;
            const f64 cz2 = ax * by - ay * bx;
            const f64 l2 = cx2 * cx2 + cy2 * cy2 + cz2 * cz2;
            if (l2 < 1e-24) continue;
            const int bo = (j + 2) % 3;
            const size_t b0 = bb + static_cast<size_t>(j) * 3;
            const size_t b1 = bb + static_cast<size_t>(bo) * 3;
            const f64 q0 = A.p[aa] * cx2 + A.p[aa + 1] * cy2 + A.p[aa + 2] * cz2;
            const f64 q1 = A.p[aoo] * cx2 + A.p[aoo + 1] * cy2 + A.p[aoo + 2] * cz2;
            const f64 r0 = B.p[b0] * cx2 + B.p[b0 + 1] * cy2 + B.p[b0 + 2] * cz2;
            const f64 r1 = B.p[b1] * cx2 + B.p[b1 + 1] * cy2 + B.p[b1 + 2] * cz2;
            const f64 eps = 1e-11 * std::sqrt(l2);
            if (std::max(q0, q1) < std::min(r0, r1) - eps || std::max(r0, r1) < std::min(q0, q1) - eps) return 0;
        }
    }
    const size_t na = static_cast<size_t>(a) * 3;
    const size_t nb = static_cast<size_t>(b) * 3;
    const f64 anx = A.nr[na], any = A.nr[na + 1], anz = A.nr[na + 2];
    const f64 bnx = B.nr[nb], bny = B.nr[nb + 1], bnz = B.nr[nb + 2];
    const f64 cx = any * bnz - anz * bny;
    const f64 cy = anz * bnx - anx * bnz;
    const f64 cz = anx * bny - any * bnx;
    const f64 n2a = anx * anx + any * any + anz * anz;
    const f64 n2b = bnx * bnx + bny * bny + bnz * bnz;
    if (cx * cx + cy * cy + cz * cz <= 1e-18 * n2a * n2b) {
        const f64 dx = B.p[bb] - A.p[ba];
        const f64 dy = B.p[bb + 1] - A.p[ba + 1];
        const f64 dz = B.p[bb + 2] - A.p[ba + 2];
        if (std::abs(anx * dx + any * dy + anz * dz) <= 1e-10 * std::sqrt(n2a)) {
            for (int i = 0; i < 3; ++i) {
                size_t q = ba + static_cast<size_t>(i) * 3;
                f64 ex = A.ed[q], ey = A.ed[q + 1], ez = A.ed[q + 2];
                f64 sx = any * ez - anz * ey, sy = anz * ex - anx * ez, sz = anx * ey - any * ex;
                if (sepExact(A, a, B, b, sx, sy, sz)) return 0;
                q = bb + static_cast<size_t>(i) * 3;
                ex = B.ed[q]; ey = B.ed[q + 1]; ez = B.ed[q + 2];
                sx = bny * ez - bnz * ey; sy = bnz * ex - bnx * ez; sz = bnx * ey - bny * ex;
                if (sepExact(A, a, B, b, sx, sy, sz)) return 0;
            }
            return 2;
        }
    }
    return 1;
}

bool inTriRaw(const PreparedMesh& M, u32 tri, f64 px, f64 py, f64 pz) {
    const size_t o = static_cast<size_t>(tri) * 3;
    const auto& tv = M.triV;
    const auto& pos = M.pos;
    const size_t ia = static_cast<size_t>(tv[o]) * 3;
    const size_t ib = static_cast<size_t>(tv[o + 1]) * 3;
    const size_t ic = static_cast<size_t>(tv[o + 2]) * 3;
    const f64 ax = pos[ia], ay = pos[ia + 1], az = pos[ia + 2];
    const f64 v0x = pos[ib] - ax, v0y = pos[ib + 1] - ay, v0z = pos[ib + 2] - az;
    const f64 v1x = pos[ic] - ax, v1y = pos[ic + 1] - ay, v1z = pos[ic + 2] - az;
    const f64 v2x = px - ax, v2y = py - ay, v2z = pz - az;
    const f64 nx = v0y * v1z - v0z * v1y;
    const f64 ny = v0z * v1x - v0x * v1z;
    const f64 nz = v0x * v1y - v0y * v1x;
    const f64 n2 = nx * nx + ny * ny + nz * nz;
    const f64 d00 = v0x * v0x + v0y * v0y + v0z * v0z;
    const f64 d11 = v1x * v1x + v1y * v1y + v1z * v1z;
    if (d00 <= 0.0 || d11 <= 0.0 || n2 <= d00 * d11 * 1e-28) return false;
    const f64 c0x = v0y * v2z - v0z * v2y, c0y = v0z * v2x - v0x * v2z, c0z = v0x * v2y - v0y * v2x;
    const f64 c1x = v2y * v1z - v2z * v1y, c1y = v2z * v1x - v2x * v1z, c1z = v2x * v1y - v2y * v1x;
    const f64 invN2 = 1.0 / n2;
    const f64 w = (c0x * nx + c0y * ny + c0z * nz) * invN2;
    const f64 v = (c1x * nx + c1y * ny + c1z * nz) * invN2;
    const f64 u = 1.0 - v - w;
    constexpr f64 eps = 1e-8;
    return u >= -eps && v >= -eps && w >= -eps && u <= 1.0 + eps && v <= 1.0 + eps && w <= 1.0 + eps;
}

u64 featurePacked(const PreparedMesh& M, u32 tri, f64 px, f64 py, f64 pz) {
    const size_t o = static_cast<size_t>(tri) * 3;
    const auto& tv = M.triV;
    const auto& pos = M.pos;
    const size_t ia = static_cast<size_t>(tv[o]) * 3;
    const size_t ib = static_cast<size_t>(tv[o + 1]) * 3;
    const size_t ic = static_cast<size_t>(tv[o + 2]) * 3;
    const f64 ax = pos[ia], ay = pos[ia + 1], az = pos[ia + 2];
    const f64 v0x = pos[ib] - ax, v0y = pos[ib + 1] - ay, v0z = pos[ib + 2] - az;
    const f64 v1x = pos[ic] - ax, v1y = pos[ic + 1] - ay, v1z = pos[ic + 2] - az;
    const f64 v2x = px - ax, v2y = py - ay, v2z = pz - az;
    const f64 nx = v0y * v1z - v0z * v1y;
    const f64 ny = v0z * v1x - v0x * v1z;
    const f64 nz = v0x * v1y - v0y * v1x;
    const f64 n2 = nx * nx + ny * ny + nz * nz;
    const f64 d00 = v0x * v0x + v0y * v0y + v0z * v0z;
    const f64 d11 = v1x * v1x + v1y * v1y + v1z * v1z;
    if (d00 <= 0.0 || d11 <= 0.0 || n2 <= d00 * d11 * 1e-28) return (static_cast<u64>(tri) << 2) | 2u;
    const f64 c0x = v0y * v2z - v0z * v2y, c0y = v0z * v2x - v0x * v2z, c0z = v0x * v2y - v0y * v2x;
    const f64 c1x = v2y * v1z - v2z * v1y, c1y = v2z * v1x - v2x * v1z, c1z = v2x * v1y - v2y * v1x;
    const f64 invN2 = 1.0 / n2;
    const f64 w = (c0x * nx + c0y * ny + c0z * nz) * invN2;
    const f64 v = (c1x * nx + c1y * ny + c1z * nz) * invN2;
    const f64 u = 1.0 - v - w;
    constexpr f64 eps = 3e-8;
    const bool z0 = std::abs(u) < eps;
    const bool z1 = std::abs(v) < eps;
    const bool z2 = std::abs(w) < eps;
    const int z = (z0 ? 1 : 0) + (z1 ? 1 : 0) + (z2 ? 1 : 0);
    if (z >= 2) {
        const size_t vi = (u >= v && u >= w) ? 0 : (v >= w ? 1 : 2);
        return static_cast<u64>(M.triV[o + vi]) << 2;
    }
    if (z == 1) {
        const u32 eid = z0 ? M.triE[o + 1] : (z1 ? M.triE[o + 2] : M.triE[o]);
        return (static_cast<u64>(eid) << 2) | 1u;
    }
    return (static_cast<u64>(tri) << 2) | 2u;
}

struct TriWorkspace {
    f64 x[16]{};
    f64 y[16]{};
    f64 z[16]{};
    u64 ka[16]{};
    u64 kb[16]{};
    int ii = 0;
    int jj = 1;
};

bool triSegmentFast(const PreparedMesh& A, u32 ia, const PreparedMesh& B, u32 ib, TriWorkspace& W) {
    const size_t oa = static_cast<size_t>(ia) * 3;
    const size_t ob = static_cast<size_t>(ib) * 3;
    const auto& av = A.triV;
    const auto& bv = B.triV;
    const auto& ap = A.pos;
    const auto& bp = B.pos;
    const size_t a0 = static_cast<size_t>(av[oa]) * 3, a1 = static_cast<size_t>(av[oa + 1]) * 3, a2 = static_cast<size_t>(av[oa + 2]) * 3;
    const size_t b0 = static_cast<size_t>(bv[ob]) * 3, b1 = static_cast<size_t>(bv[ob + 1]) * 3, b2 = static_cast<size_t>(bv[ob + 2]) * 3;
    const f64 a0x = ap[a0], a0y = ap[a0 + 1], a0z = ap[a0 + 2];
    const f64 a1x = ap[a1], a1y = ap[a1 + 1], a1z = ap[a1 + 2];
    const f64 a2x = ap[a2], a2y = ap[a2 + 1], a2z = ap[a2 + 2];
    const f64 b0x = bp[b0], b0y = bp[b0 + 1], b0z = bp[b0 + 2];
    const f64 b1x = bp[b1], b1y = bp[b1 + 1], b1z = bp[b1 + 2];
    const f64 b2x = bp[b2], b2y = bp[b2 + 1], b2z = bp[b2 + 2];

    const f64 ae1x = a1x - a0x, ae1y = a1y - a0y, ae1z = a1z - a0z;
    const f64 ae2x = a2x - a0x, ae2y = a2y - a0y, ae2z = a2z - a0z;
    const f64 naX = ae1y * ae2z - ae1z * ae2y;
    const f64 naY = ae1z * ae2x - ae1x * ae2z;
    const f64 naZ = ae1x * ae2y - ae1y * ae2x;

    const f64 be1x = b1x - b0x, be1y = b1y - b0y, be1z = b1z - b0z;
    const f64 be2x = b2x - b0x, be2y = b2y - b0y, be2z = b2z - b0z;
    const f64 nbX = be1y * be2z - be1z * be2y;
    const f64 nbY = be1z * be2x - be1x * be2z;
    const f64 nbZ = be1x * be2y - be1y * be2x;

    const f64 nla = std::sqrt(naX * naX + naY * naY + naZ * naZ);
    const f64 nlb = std::sqrt(nbX * nbX + nbY * nbY + nbZ * nbZ);
    if (nla < 1e-14 || nlb < 1e-14) return false;
    const f64 cx = naY * nbZ - naZ * nbY;
    const f64 cy = naZ * nbX - naX * nbZ;
    const f64 cz = naX * nbY - naY * nbX;
    if (std::sqrt(cx * cx + cy * cy + cz * cz) / (nla * nlb) < 1e-10) return false;

    int n = 0;
    auto addCand = [&](f64 px, f64 py, f64 pz, bool knownIsA, u64 knownFeat) {
        const u64 ka = knownIsA ? knownFeat : featurePacked(A, ia, px, py, pz);
        const u64 kb = knownIsA ? featurePacked(B, ib, px, py, pz) : knownFeat;
        for (int j = 0; j < n; ++j) {
            if (W.ka[j] == ka && W.kb[j] == kb) return;
        }
        if (n < 16) {
            W.x[n] = px; W.y[n] = py; W.z[n] = pz;
            W.ka[n] = ka; W.kb[n] = kb;
            ++n;
        }
    };
    auto edgePlane = [&](f64 px, f64 py, f64 pz, f64 qx, f64 qy, f64 qz,
                         f64 rx, f64 ry, f64 rz, f64 nx, f64 ny, f64 nz,
                         const PreparedMesh& other, u32 ot,
                         bool srcIsA, u32 srcV0, u32 srcV1, u32 srcEdgeId) {
        const f64 dx = px - rx, dy = py - ry, dz = pz - rz;
        const f64 ex = qx - rx, ey = qy - ry, ez = qz - rz;
        const f64 dp = nx * dx + ny * dy + nz * dz;
        const f64 dq = nx * ex + ny * ey + nz * ez;
        const f64 eps = 1e-10 * std::sqrt(nx * nx + ny * ny + nz * nz);
        if (std::abs(dp) < eps && inTriRaw(other, ot, px, py, pz)) {
            addCand(px, py, pz, srcIsA, static_cast<u64>(srcV0) << 2);
        }
        if (dp * dq < 0.0 || std::abs(dp) < eps || std::abs(dq) < eps) {
            const f64 den = dp - dq;
            if (std::abs(den) > eps * 1e-3) {
                const f64 t = dp / den;
                if (t >= -1e-10 && t <= 1.0 + 1e-10) {
                    const f64 xx = px + (qx - px) * t;
                    const f64 yy = py + (qy - py) * t;
                    const f64 zz = pz + (qz - pz) * t;
                    if (inTriRaw(other, ot, xx, yy, zz)) {
                        u64 feat = (static_cast<u64>(srcEdgeId) << 2) | 1u;
                        if (t <= 3e-8) feat = static_cast<u64>(srcV0) << 2;
                        else if (t >= 1.0 - 3e-8) feat = static_cast<u64>(srcV1) << 2;
                        addCand(xx, yy, zz, srcIsA, feat);
                    }
                }
            }
        }
    };

    edgePlane(a0x, a0y, a0z, a1x, a1y, a1z, b0x, b0y, b0z, nbX, nbY, nbZ, B, ib, true, av[oa], av[oa + 1], A.triE[oa]);
    edgePlane(a1x, a1y, a1z, a2x, a2y, a2z, b0x, b0y, b0z, nbX, nbY, nbZ, B, ib, true, av[oa + 1], av[oa + 2], A.triE[oa + 1]);
    edgePlane(a2x, a2y, a2z, a0x, a0y, a0z, b0x, b0y, b0z, nbX, nbY, nbZ, B, ib, true, av[oa + 2], av[oa], A.triE[oa + 2]);
    edgePlane(b0x, b0y, b0z, b1x, b1y, b1z, a0x, a0y, a0z, naX, naY, naZ, A, ia, false, bv[ob], bv[ob + 1], B.triE[ob]);
    edgePlane(b1x, b1y, b1z, b2x, b2y, b2z, a0x, a0y, a0z, naX, naY, naZ, A, ia, false, bv[ob + 1], bv[ob + 2], B.triE[ob + 1]);
    edgePlane(b2x, b2y, b2z, b0x, b0y, b0z, a0x, a0y, a0z, naX, naY, naZ, A, ia, false, bv[ob + 2], bv[ob], B.triE[ob + 2]);
    if (n < 2) return false;

    f64 best = -1.0;
    int ii = 0, jj = 1;
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            const f64 dx = W.x[i] - W.x[j];
            const f64 dy = W.y[i] - W.y[j];
            const f64 dz = W.z[i] - W.z[j];
            const f64 dd = dx * dx + dy * dy + dz * dz;
            if (dd > best) {
                best = dd;
                ii = i;
                jj = j;
            }
        }
    }
    W.ii = ii;
    W.jj = jj;
    return best >= 1e-18;
}

// ============================================================================
// Planar Patch Cache
// ============================================================================

struct PatchLoop {
    std::vector<u32> vertices;
    std::vector<u32> edges;
};

struct PlanarPatch {
    std::vector<u32> faces;
    PatchLoop outer;
    std::vector<PatchLoop> holes;
};

struct PlanarCache {
    std::vector<PlanarPatch> patches;
    std::vector<i32> facePatch;
    std::vector<std::array<f64, 3>> normal;
    std::vector<u32> planeKey;
    std::vector<f64> planeD;
    bool ambiguous = false;
    f64 eps = 0.0;
};

u32 computePlaneKey(f64 nx, f64 ny, f64 nz, f64 d, f64 eps) {
    f64 x = nx, y = ny, z = nz, dd = d;
    const int ax = (std::abs(x) >= std::abs(y) && std::abs(x) >= std::abs(z)) ? 0
                   : (std::abs(y) >= std::abs(z) ? 1 : 2);
    if ((ax == 0 ? x : (ax == 1 ? y : z)) < 0.0) {
        x = -x; y = -y; z = -z; dd = -dd;
    }
    const i64 vals[4] = {
        static_cast<i64>(std::llround(x / 1e-8)),
        static_cast<i64>(std::llround(y / 1e-8)),
        static_cast<i64>(std::llround(z / 1e-8)),
        static_cast<i64>(std::llround(dd / eps)),
    };
    u64 h = 1469598103934665603ULL;
    for (i64 q : vals) {
        h ^= static_cast<u64>(q);
        h *= 1099511628211ULL;
    }
    return static_cast<u32>((h ^ (h >> 32)) & 0xFFFFFFFFu);
}

PlanarCache buildPlanarCacheFast(const PreparedMesh& m, const PreparedMesh* other) {
    PlanarCache cache{};
    const u32 n = m.faceCount;
    const u32 ec = m.edgeCount;
    const auto& tv = m.triV;
    const auto& te = m.triE;
    const auto& p = m.pos;
    cache.facePatch.assign(n, -1);

    f64 scale = 1.0;
    for (f64 v : p) {
        const f64 ax = std::abs(v);
        if (ax > scale) scale = ax;
    }
    const bool hasOther = other != nullptr;
    const Bounds3 otherB = hasOther ? computeBoundsD(other->pos) : Bounds3{};
    const f64 eps = scale * 1e-9;
    cache.eps = eps;

    std::vector<f64> nx(n, 0.0), ny(n, 0.0), nz(n, 0.0), pd(n, 0.0);
    std::vector<u8> valid(n, 0);
    for (u32 f = 0; f < n; ++f) {
        const size_t o = static_cast<size_t>(f) * 3;
        const size_t ia = static_cast<size_t>(tv[o]) * 3;
        const size_t ib = static_cast<size_t>(tv[o + 1]) * 3;
        const size_t ic = static_cast<size_t>(tv[o + 2]) * 3;
        const f64 ax = p[ia], ay = p[ia + 1], az = p[ia + 2];
        const f64 ux = p[ib] - ax, uy = p[ib + 1] - ay, uz = p[ib + 2] - az;
        const f64 vx = p[ic] - ax, vy = p[ic + 1] - ay, vz = p[ic + 2] - az;
        f64 x = uy * vz - uz * vy;
        f64 y = uz * vx - ux * vz;
        f64 z = ux * vy - uy * vx;
        const f64 L = std::hypot(x, y, z);
        if (L > 1e-14) {
            const f64 invL = 1.0 / L;
            x *= invL; y *= invL; z *= invL;
            nx[f] = x; ny[f] = y; nz[f] = z;
            pd[f] = x * ax + y * ay + z * az;
            valid[f] = 1;
        }
    }

    auto sameRoot = [&](u32 r, u32 g) -> bool {
        return valid[g] &&
               nx[r] * nx[g] + ny[r] * ny[g] + nz[r] * nz[g] > 1.0 - 1e-10 &&
               std::abs(pd[r] - pd[g]) <= eps;
    };

    std::vector<u32> edgeDeg(ec, 0);
    for (u32 e : te) ++edgeDeg[e];
    std::vector<u32> eoff(static_cast<size_t>(ec) + 1, 0);
    for (u32 e = 0; e < ec; ++e) eoff[e + 1] = eoff[e] + edgeDeg[e];
    std::vector<u32> ecur(eoff.begin(), eoff.begin() + ec);
    std::vector<u32> eface(te.size(), 0);
    for (u32 f = 0; f < n; ++f) {
        const size_t o = static_cast<size_t>(f) * 3;
        eface[ecur[te[o]]++] = f;
        eface[ecur[te[o + 1]]++] = f;
        eface[ecur[te[o + 2]]++] = f;
    }

    std::vector<u32> queue(n);
    std::vector<u32> facesBuf(n);
    std::vector<u32> edgeStamp(ec, 0);
    std::vector<u32> edgeCnt(ec, 0);
    u32 gen = 0;

    std::vector<u32> bdA, bdB, bdE;
    std::vector<i32> bdNext;
    std::vector<u8> bdUsed;
    std::vector<u32> loopStarts, loopLens, loopStore;

    const u32 vcount = m.vertexCount();
    std::vector<i32> head(vcount, -1);
    std::vector<u32> headStamp(vcount, 0);
    u32 hgen = 0;

    for (u32 root = 0; root < n; ++root) {
        if (cache.facePatch[root] != -1 || !valid[root]) continue;
        if (hasOther) {
            const size_t a = static_cast<size_t>(tv[static_cast<size_t>(root) * 3]) * 3;
            const size_t b = static_cast<size_t>(tv[static_cast<size_t>(root) * 3 + 1]) * 3;
            const size_t c = static_cast<size_t>(tv[static_cast<size_t>(root) * 3 + 2]) * 3;
            if (std::max({p[a], p[b], p[c]}) < otherB.minx - eps ||
                std::min({p[a], p[b], p[c]}) > otherB.maxx + eps ||
                std::max({p[a + 1], p[b + 1], p[c + 1]}) < otherB.miny - eps ||
                std::min({p[a + 1], p[b + 1], p[c + 1]}) > otherB.maxy + eps ||
                std::max({p[a + 2], p[b + 2], p[c + 2]}) < otherB.minz - eps ||
                std::min({p[a + 2], p[b + 2], p[c + 2]}) > otherB.maxz + eps) {
                continue;
            }
        }

        const i32 pid = static_cast<i32>(cache.patches.size());
        u32 qh = 0, qt = 0, fc = 0;
        queue[qt++] = root;
        cache.facePatch[root] = pid;
        while (qh < qt) {
            const u32 f = queue[qh++];
            facesBuf[fc++] = f;
            const size_t o = static_cast<size_t>(f) * 3;
            for (int le = 0; le < 3; ++le) {
                const u32 e = te[o + le];
                for (u32 k = eoff[e]; k < eoff[e + 1]; ++k) {
                    const u32 g = eface[k];
                    if (cache.facePatch[g] == -1 && sameRoot(root, g)) {
                        cache.facePatch[g] = pid;
                        queue[qt++] = g;
                    }
                }
            }
        }

        if (++gen == kU32Max) {
            std::fill(edgeStamp.begin(), edgeStamp.end(), 0u);
            gen = 1;
        }
        for (u32 fi = 0; fi < fc; ++fi) {
            const u32 f = facesBuf[fi];
            const size_t o = static_cast<size_t>(f) * 3;
            for (int le = 0; le < 3; ++le) {
                const u32 e = te[o + le];
                if (edgeStamp[e] != gen) {
                    edgeStamp[e] = gen;
                    edgeCnt[e] = 1;
                } else {
                    ++edgeCnt[e];
                }
            }
        }

        bdA.clear(); bdB.clear(); bdE.clear();
        for (u32 fi = 0; fi < fc; ++fi) {
            const u32 f = facesBuf[fi];
            const size_t o = static_cast<size_t>(f) * 3;
            for (int le = 0; le < 3; ++le) {
                const u32 e = te[o + le];
                if (edgeCnt[e] == 1) {
                    bdA.push_back(tv[o + le]);
                    bdB.push_back(tv[o + (le + 1) % 3]);
                    bdE.push_back(e);
                }
            }
        }
        const u32 bdn = static_cast<u32>(bdA.size());
        if (bdn == 0) {
            cache.ambiguous = true;
            for (u32 fi = 0; fi < fc; ++fi) cache.facePatch[facesBuf[fi]] = -2;
            continue;
        }

        if (++hgen == kU32Max) {
            std::fill(headStamp.begin(), headStamp.end(), 0u);
            hgen = 1;
        }
        bdNext.resize(bdn);
        bdUsed.assign(bdn, 0);
        for (u32 i = 0; i < bdn; ++i) {
            const u32 a = bdA[i];
            if (headStamp[a] != hgen) {
                headStamp[a] = hgen;
                head[a] = -1;
            }
            bdNext[i] = head[a];
            head[a] = static_cast<i32>(i);
        }

        loopStarts.clear();
        loopLens.clear();
        loopStore.clear();
        bool bad = false;
        for (u32 si = 0; si < bdn; ++si) {
            if (bdUsed[si]) continue;
            const u32 ls = static_cast<u32>(loopStore.size());
            u32 cur = si;
            const u32 start = bdA[cur];
            bool closed = false;
            for (u32 guard = 0; guard <= bdn && !bdUsed[cur]; ++guard) {
                bdUsed[cur] = 1;
                loopStore.push_back(cur);
                const u32 v = bdB[cur];
                if (v == start) {
                    closed = true;
                    break;
                }
                i32 nxidx = -1;
                if (headStamp[v] == hgen) {
                    for (i32 z = head[v]; z >= 0; z = bdNext[z]) {
                        if (!bdUsed[z]) {
                            if (nxidx != -1) {
                                nxidx = -2;
                                break;
                            }
                            nxidx = z;
                        }
                    }
                }
                if (nxidx < 0) break;
                cur = static_cast<u32>(nxidx);
            }
            const u32 ll = static_cast<u32>(loopStore.size()) - ls;
            if (closed && ll >= 3) {
                loopStarts.push_back(ls);
                loopLens.push_back(ll);
            } else {
                bad = true;
            }
        }

        const u32 loopCount = static_cast<u32>(loopStarts.size());
        if (bad || loopCount == 0) {
            cache.ambiguous = true;
            for (u32 fi = 0; fi < fc; ++fi) cache.facePatch[facesBuf[fi]] = -2;
            continue;
        }

        const f64 anx = std::abs(nx[root]), any = std::abs(ny[root]), anz = std::abs(nz[root]);
        const int drop = (anx >= any && anx >= anz) ? 0 : (any >= anz ? 1 : 2);
        u32 outer = 0;
        f64 best = -1.0;
        for (u32 li = 0; li < loopCount; ++li) {
            const u32 ls = loopStarts[li], ll = loopLens[li];
            f64 ar = 0.0;
            for (u32 j = 0; j < ll; ++j) {
                const u32 be = loopStore[ls + j];
                const size_t ia = static_cast<size_t>(bdA[be]) * 3;
                const size_t ib = static_cast<size_t>(bdB[be]) * 3;
                const f64 x = p[ia], y = p[ia + 1], z = p[ia + 2];
                const f64 X = p[ib], Y = p[ib + 1], Z = p[ib + 2];
                const f64 pu = (drop == 0) ? y : x;
                const f64 pv = (drop == 2) ? y : z;
                const f64 ru = (drop == 0) ? Y : X;
                const f64 rv = (drop == 2) ? Y : Z;
                ar += pu * rv - pv * ru;
            }
            ar = std::abs(ar);
            if (ar > best) {
                best = ar;
                outer = li;
            }
        }

        auto mkLoop = [&](u32 li) {
            PatchLoop pl{};
            const u32 ls = loopStarts[li], ll = loopLens[li];
            pl.vertices.resize(ll);
            pl.edges.resize(ll);
            for (u32 j = 0; j < ll; ++j) {
                const u32 be = loopStore[ls + j];
                pl.vertices[j] = bdA[be];
                pl.edges[j] = bdE[be];
            }
            return pl;
        };

        PlanarPatch patch{};
        patch.faces.assign(facesBuf.begin(), facesBuf.begin() + fc);
        patch.outer = mkLoop(outer);
        for (u32 li = 0; li < loopCount; ++li) {
            if (li != outer) patch.holes.push_back(mkLoop(li));
        }
        cache.patches.push_back(std::move(patch));
        cache.normal.push_back({nx[root], ny[root], nz[root]});
        cache.planeKey.push_back(computePlaneKey(nx[root], ny[root], nz[root], pd[root], eps));
        cache.planeD.push_back(pd[root]);
    }
    return cache;
}

// ============================================================================
// Discovery Driver
// ============================================================================

struct CoplanarPair {
    u32 patchA = 0;
    u32 patchB = 0;
    u32 planeKey = 0;
    bool sameOrientation = true;
};

struct HitRecords {
    u32 count = 0;
    std::vector<u32> triA;
    std::vector<u32> triB;
    std::vector<f64> pos;   // 6 * count
    std::vector<u8> kindA;  // 2 * count
    std::vector<u8> kindB;  // 2 * count
    std::vector<u32> idA;   // 2 * count
    std::vector<u32> idB;   // 2 * count
};

struct DiscoverStats {
    i32 cls = 0;
    i32 mode = 0;
    u32 g = 0;
    bool p32 = false;
    u32 uniquePairs = 0;
    u32 aabbPairs = 0;
    u32 facePairs = 0;
    u32 exactPairs = 0;
    u32 segmentHits = 0;
    u32 coplanarExact = 0;
    u32 coplanarPairs = 0;
    u32 coplanarSuppressed = 0;
    bool usedGpuFilter = false;
    u32 gpuInputTriangles = 0;
    u32 gpuCandidateTriangles = 0;
    u32 gpuReadbackBytes = 0;
    f64 gpuFilterMs = 0.0;
};

struct DiscoverResult {
    HitRecords hits;
    std::vector<CoplanarPair> coplanarPairs;
    std::vector<u32> activeFacesA;
    std::vector<u32> activeFacesB;
    DiscoverStats stats{};
    bool hasPlanar = false;
    PlanarCache planarA;
    PlanarCache planarB;
    f64 planarMs = 0.0;
};

struct FilterUnpacked {
    PairFrame frame{};
    std::vector<u32> idsA;
    std::vector<u32> idsB;
    const std::vector<u32>* activeA = nullptr;
    const std::vector<u32>* activeB = nullptr;
    u32 inputTriangles = 0;
    u32 candidateTriangles = 0;
    u32 readbackBytes = 0;
    f64 filterMs = 0.0;
};

DiscoverResult discoverPairs(const PreparedMesh& A0,
                             const PreparedMesh& B0,
                             const FilterUnpacked* filter) {
    DiscoverResult out{};
    const PairFrame f = filter ? filter->frame : computePairFrame(A0, B0);
    const EncodedMesh A = encodeMesh(A0, f, filter ? &filter->idsA : nullptr);
    const EncodedMesh B = encodeMesh(B0, f, filter ? &filter->idsB : nullptr);

    if (filter) {
        out.stats.usedGpuFilter = true;
        out.stats.gpuInputTriangles = filter->inputTriangles;
        out.stats.gpuCandidateTriangles = filter->candidateTriangles;
        out.stats.gpuReadbackBytes = filter->readbackBytes;
        out.stats.gpuFilterMs = filter->filterMs;
    }

    if (A.n == 0 || B.n == 0 || !objectOverlap(A, B)) {
        if (filter && filter->activeA) out.activeFacesA = *filter->activeA;
        if (filter && filter->activeB) out.activeFacesB = *filter->activeB;
        return out;
    }

    const PairMeta m = computeMeta(A, B);
    out.stats.cls = m.cls;
    out.stats.mode = m.cls; // N->0(AABB), M->1(R8), S->2(ALL)
    out.stats.g = chooseG(A, B, m);

    const CellPostings ca = buildCells(A, out.stats.g, out.stats.mode, m.medA);
    const CellPostings cb = buildCells(B, out.stats.g, out.stats.mode, m.medB);

    const bool rev = cb.c.size() < ca.c.size();
    const EncodedMesh& I = rev ? B : A;
    const EncodedMesh& Q = rev ? A : B;
    const CellPostings& ci = rev ? cb : ca;
    const CellPostings& cq = rev ? ca : cb;

    const u64 N = static_cast<u64>(out.stats.g) * out.stats.g * out.stats.g;
    const u64 denseOffsetBytes = (N + 2u) * 4u;
    constexpr u64 maxDenseOffsetBytes = 64ULL * 1024ULL * 1024ULL;
    out.stats.p32 = denseOffsetBytes > maxDenseOffsetBytes;
    const bool ids16 = I.n <= 65535u;

    std::vector<u32> denseOff;
    std::vector<u32> pageMap, pageBase, pageOff;
    std::vector<u32> ids32;
    std::vector<u16> ids16v;

    if (out.stats.p32) {
        const size_t pages = static_cast<size_t>((N + 31u) >> 5);
        pageMap.assign(pages, 0);
        u32 activePages = 0;
        for (u32 cell : ci.c) {
            const u32 pg = cell >> 5;
            if (!pageMap[pg]) pageMap[pg] = ++activePages;
        }
        pageOff.assign(static_cast<size_t>(activePages) * 33, 0);
        for (u32 cell : ci.c) {
            const u32 pi = pageMap[cell >> 5] - 1u;
            ++pageOff[static_cast<size_t>(pi) * 33 + (cell & 31u) + 1u];
        }
        pageBase.assign(static_cast<size_t>(activePages) + 1, 0);
        for (u32 p = 0; p < activePages; ++p) {
            const size_t po = static_cast<size_t>(p) * 33;
            for (size_t j = 0; j < 32; ++j) pageOff[po + j + 1] += pageOff[po + j];
            pageBase[p + 1] = pageBase[p] + pageOff[po + 32];
        }
        std::vector<u32> wr(static_cast<size_t>(activePages) * 32, 0);
        for (u32 p = 0; p < activePages; ++p) {
            const size_t po = static_cast<size_t>(p) * 33;
            const size_t wo = static_cast<size_t>(p) * 32;
            for (size_t j = 0; j < 32; ++j) wr[wo + j] = pageOff[po + j];
        }
        if (ids16) ids16v.resize(ci.c.size());
        else ids32.resize(ci.c.size());
        for (u32 i = 0; i < I.n; ++i) {
            for (u32 k = ci.b[i]; k < ci.b[i + 1]; ++k) {
                const u32 c = ci.c[k];
                const u32 pi = pageMap[c >> 5] - 1u;
                const u32 wi = pi * 32u + (c & 31u);
                const u32 dst = pageBase[pi] + wr[wi]++;
                if (ids16) ids16v[dst] = static_cast<u16>(i);
                else ids32[dst] = i;
            }
        }
    } else {
        denseOff.assign(static_cast<size_t>(N) + 2, 0);
        for (u32 c : ci.c) ++denseOff[static_cast<size_t>(c) + 1];
        for (size_t c = 0; c < static_cast<size_t>(N); ++c) denseOff[c + 1] += denseOff[c];
        if (ids16) ids16v.resize(ci.c.size());
        else ids32.resize(ci.c.size());
        for (u32 i = 0; i < I.n; ++i) {
            for (u32 k = ci.b[i]; k < ci.b[i + 1]; ++k) {
                const u32 c = ci.c[k];
                const u32 dst = --denseOff[static_cast<size_t>(c) + 1];
                if (ids16) ids16v[dst] = static_cast<u16>(i);
                else ids32[dst] = i;
            }
        }
        denseOff[static_cast<size_t>(N) + 1] = static_cast<u32>(ci.c.size());
    }

    std::vector<u16> stamp16;
    std::vector<u32> stamp32;
    if (ids16) stamp16.assign(I.n, 0);
    else stamp32.assign(I.n, 0);
    u32 mark = 0;

    std::vector<u32> rawPairs;
    rawPairs.reserve(4096);
    std::vector<f64> hitPos;
    std::vector<u64> hitKa;
    std::vector<u64> hitKb;

    PairSet32 cpSeen(64);
    TriWorkspace W{};

    for (u32 q = 0; q < Q.n; ++q) {
        if (ids16) {
            if (mark >= 65534u) {
                std::fill(stamp16.begin(), stamp16.end(), u16{0});
                mark = 1;
            } else {
                ++mark;
            }
        } else {
            ++mark;
            if (mark == 0) {
                std::fill(stamp32.begin(), stamp32.end(), 0u);
                mark = 1;
            }
        }
        for (u32 k = cq.b[q]; k < cq.b[q + 1]; ++k) {
            const u32 c = cq.c[k];
            u32 lo = 0, hi = 0;
            if (!out.stats.p32) {
                lo = denseOff[static_cast<size_t>(c) + 1];
                hi = denseOff[static_cast<size_t>(c) + 2];
            } else {
                const u32 tag = pageMap[c >> 5];
                if (!tag) continue;
                const u32 pi = tag - 1u;
                const u32 lc = c & 31u;
                const size_t po = static_cast<size_t>(pi) * 33;
                lo = pageBase[pi] + pageOff[po + lc];
                hi = pageBase[pi] + pageOff[po + lc + 1];
            }
            // usePlanar is always true in evaluatePrepared; traverse in reverse order to match JS exactly
            for (i64 pp = static_cast<i64>(hi) - 1; pp >= static_cast<i64>(lo); --pp) {
                const u32 id = ids16 ? static_cast<u32>(ids16v[static_cast<size_t>(pp)])
                                     : ids32[static_cast<size_t>(pp)];
                if (ids16) {
                    if (stamp16[id] == static_cast<u16>(mark)) continue;
                    stamp16[id] = static_cast<u16>(mark);
                } else {
                    if (stamp32[id] == mark) continue;
                    stamp32[id] = mark;
                }
                ++out.stats.uniquePairs;
                const u32 a = rev ? q : id;
                const u32 b = rev ? id : q;
                if (!aabbOv(A, a, B, b)) continue;
                ++out.stats.aabbPairs;
                const u32 sourceA = filter ? filter->idsA[a] : a;
                const u32 sourceB = filter ? filter->idsB[b] : b;
                i32 pa = -1, pb = -1;
                if (out.hasPlanar) {
                    const u32 fa = A0.triFace[sourceA];
                    const u32 fb = B0.triFace[sourceB];
                    if (fa < out.planarA.facePatch.size() && fb < out.planarB.facePatch.size()) {
                        pa = out.planarA.facePatch[fa];
                        pb = out.planarB.facePatch[fb];
                        if (pa >= 0 && pb >= 0 && cpSeen.has(static_cast<u32>(pa), static_cast<u32>(pb))) {
                            ++out.stats.coplanarSuppressed;
                            continue;
                        }
                    }
                }
                if (faceReject(A, a, B, b)) continue;
                ++out.stats.facePairs;
                const int ex = exactE4D(A, a, B, b);
                if (ex) {
                    ++out.stats.exactPairs;
                    if (ex == 2) {
                        ++out.stats.coplanarExact;
                        if (!out.hasPlanar) {
                            const f64 tPlanar0 = nowMs();
                            out.planarA = buildPlanarCacheFast(A0, &B0);
                            out.planarB = buildPlanarCacheFast(B0, &A0);
                            out.planarMs = nowMs() - tPlanar0;
                            out.hasPlanar = true;
                            pa = out.planarA.facePatch[A0.triFace[sourceA]];
                            pb = out.planarB.facePatch[B0.triFace[sourceB]];
                        }
                        if (pa >= 0 && pb >= 0 && cpSeen.add(static_cast<u32>(pa), static_cast<u32>(pb))) {
                            const auto& na = out.planarA.normal[static_cast<size_t>(pa)];
                            const auto& nb = out.planarB.normal[static_cast<size_t>(pb)];
                            out.coplanarPairs.push_back({
                                static_cast<u32>(pa),
                                static_cast<u32>(pb),
                                out.planarA.planeKey[static_cast<size_t>(pa)],
                                na[0] * nb[0] + na[1] * nb[1] + na[2] * nb[2] > 0.0
                            });
                        }
                        continue;
                    }
                    if (triSegmentFast(A0, sourceA, B0, sourceB, W)) {
                        const int i0 = W.ii, i1 = W.jj;
                        rawPairs.push_back(sourceA);
                        rawPairs.push_back(sourceB);
                        hitPos.push_back(W.x[i0]); hitPos.push_back(W.y[i0]); hitPos.push_back(W.z[i0]);
                        hitPos.push_back(W.x[i1]); hitPos.push_back(W.y[i1]); hitPos.push_back(W.z[i1]);
                        hitKa.push_back(W.ka[i0]); hitKa.push_back(W.ka[i1]);
                        hitKb.push_back(W.kb[i0]); hitKb.push_back(W.kb[i1]);
                        ++out.stats.segmentHits;
                    }
                }
            }
        }
    }

    const u32 mHits = out.stats.segmentHits;
    std::vector<u32> order(mHits);
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](u32 i, u32 j) {
        const u32 a0 = rawPairs[static_cast<size_t>(i) * 2], a1 = rawPairs[static_cast<size_t>(j) * 2];
        if (a0 != a1) return a0 < a1;
        return rawPairs[static_cast<size_t>(i) * 2 + 1] < rawPairs[static_cast<size_t>(j) * 2 + 1];
    });

    out.hits.count = mHits;
    out.hits.triA.resize(mHits);
    out.hits.triB.resize(mHits);
    out.hits.pos.resize(static_cast<size_t>(mHits) * 6);
    out.hits.kindA.resize(static_cast<size_t>(mHits) * 2);
    out.hits.kindB.resize(static_cast<size_t>(mHits) * 2);
    out.hits.idA.resize(static_cast<size_t>(mHits) * 2);
    out.hits.idB.resize(static_cast<size_t>(mHits) * 2);

    for (u32 k = 0; k < mHits; ++k) {
        const size_t idx = order[k];
        const size_t i = idx * 2;
        const size_t po = idx * 6;
        const size_t qo = static_cast<size_t>(k) * 6;
        out.hits.triA[k] = rawPairs[i];
        out.hits.triB[k] = rawPairs[i + 1];
        for (size_t c = 0; c < 6; ++c) out.hits.pos[qo + c] = hitPos[po + c];
        const u64 ka0 = hitKa[i], ka1 = hitKa[i + 1];
        const u64 kb0 = hitKb[i], kb1 = hitKb[i + 1];
        out.hits.kindA[static_cast<size_t>(k) * 2] = static_cast<u8>(ka0 & 3u);
        out.hits.idA[static_cast<size_t>(k) * 2] = static_cast<u32>(ka0 >> 2);
        out.hits.kindA[static_cast<size_t>(k) * 2 + 1] = static_cast<u8>(ka1 & 3u);
        out.hits.idA[static_cast<size_t>(k) * 2 + 1] = static_cast<u32>(ka1 >> 2);
        out.hits.kindB[static_cast<size_t>(k) * 2] = static_cast<u8>(kb0 & 3u);
        out.hits.idB[static_cast<size_t>(k) * 2] = static_cast<u32>(kb0 >> 2);
        out.hits.kindB[static_cast<size_t>(k) * 2 + 1] = static_cast<u8>(kb1 & 3u);
        out.hits.idB[static_cast<size_t>(k) * 2 + 1] = static_cast<u32>(kb1 >> 2);
    }

    if (filter) {
        if (filter->activeA) out.activeFacesA = *filter->activeA;
        if (filter->activeB) out.activeFacesB = *filter->activeB;
    } else {
        auto collectActive = [](const PreparedMesh& M, const EncodedMesh& E, const EncodedMesh& O, std::vector<u32>& dst) {
            std::vector<u8> seen(M.faceCount, 0);
            dst.reserve(std::min<u32>(M.faceCount, 1024u));
            for (u32 ti = 0; ti < E.n; ++ti) {
                const size_t o = static_cast<size_t>(ti) * 3;
                if (!(static_cast<f64>(E.hi[o]) < O.glo[0] || static_cast<f64>(E.lo[o]) > O.ghi[0] ||
                      static_cast<f64>(E.hi[o + 1]) < O.glo[1] || static_cast<f64>(E.lo[o + 1]) > O.ghi[1] ||
                      static_cast<f64>(E.hi[o + 2]) < O.glo[2] || static_cast<f64>(E.lo[o + 2]) > O.ghi[2])) {
                    const u32 f2 = M.triFace[ti];
                    if (!seen[f2]) {
                        seen[f2] = 1;
                        dst.push_back(f2);
                    }
                }
            }
        };
        collectActive(A0, A, B, out.activeFacesA);
        collectActive(B0, B, A, out.activeFacesB);
    }

    if (!out.coplanarPairs.empty()) {
        std::stable_sort(out.coplanarPairs.begin(), out.coplanarPairs.end(), [](const CoplanarPair& x, const CoplanarPair& y) {
            if (x.patchA != y.patchA) return x.patchA < y.patchA;
            return x.patchB < y.patchB;
        });
    }
    out.stats.coplanarPairs = static_cast<u32>(out.coplanarPairs.size());
    return out;
}

// ============================================================================
// Coplanar Patch Arrangement & Resolution
// ============================================================================

struct PlaneFrame {
    f64 ox = 0, oy = 0, oz = 0;
    f64 ux = 0, uy = 0, uz = 0;
    f64 vx = 0, vy = 0, vz = 0;
    f64 nx = 0, ny = 0, nz = 0;
};

bool buildPatchFrame(const PreparedMesh& M, const PlanarPatch& patch, const std::array<f64, 3>& normal, PlaneFrame& F) {
    if (patch.outer.vertices.size() < 2) return false;
    const auto& p = M.pos;
    const size_t o0 = static_cast<size_t>(patch.outer.vertices[0]) * 3;
    F.ox = p[o0]; F.oy = p[o0 + 1]; F.oz = p[o0 + 2];
    const f64 Ln = std::hypot(normal[0], normal[1], normal[2]);
    if (Ln < 1e-20) return false;
    F.nx = normal[0] / Ln; F.ny = normal[1] / Ln; F.nz = normal[2] / Ln;
    f64 ux = 0, uy = 0, uz = 0, ul = 0;
    for (size_t i = 1; i < patch.outer.vertices.size(); ++i) {
        const size_t q = static_cast<size_t>(patch.outer.vertices[i]) * 3;
        const f64 dx = p[q] - F.ox, dy = p[q + 1] - F.oy, dz = p[q + 2] - F.oz;
        const f64 dot = dx * F.nx + dy * F.ny + dz * F.nz;
        ux = dx - dot * F.nx;
        uy = dy - dot * F.ny;
        uz = dz - dot * F.nz;
        ul = std::hypot(ux, uy, uz);
        if (ul > 1e-20) break;
    }
    if (ul < 1e-20) return false;
    ux /= ul; uy /= ul; uz /= ul;
    f64 vx = F.ny * uz - F.nz * uy;
    f64 vy = F.nz * ux - F.nx * uz;
    f64 vz = F.nx * uy - F.ny * ux;
    const f64 vl = std::hypot(vx, vy, vz);
    if (vl < 0.5) return false;
    vx /= vl; vy /= vl; vz /= vl;
    F.vx = vx; F.vy = vy; F.vz = vz;
    F.ux = vy * F.nz - vz * F.ny;
    F.uy = vz * F.nx - vx * F.nz;
    F.uz = vx * F.ny - vy * F.nx;
    return true;
}

inline Pt2 projPlane(const PlaneFrame& F, const std::vector<f64>& p, u32 i) {
    const size_t o = static_cast<size_t>(i) * 3;
    const f64 dx = p[o] - F.ox, dy = p[o + 1] - F.oy, dz = p[o + 2] - F.oz;
    return {dx * F.ux + dy * F.uy + dz * F.uz, dx * F.vx + dy * F.vy + dz * F.vz};
}

inline std::array<f64, 3> unprojPlane(const PlaneFrame& F, Pt2 q) {
    return {
        F.ox + F.ux * q.x + F.vx * q.y,
        F.oy + F.uy * q.x + F.vy * q.y,
        F.oz + F.uz * q.x + F.vz * q.y
    };
}

struct SegDist {
    f64 d = 0.0;
    f64 t = 0.0;
};

inline SegDist segD2(Pt2 p, Pt2 a, Pt2 b) {
    const f64 x = b.x - a.x, y = b.y - a.y;
    const f64 L = x * x + y * y;
    if (L < 1e-30) {
        const f64 dx = p.x - a.x, dy = p.y - a.y;
        return {dx * dx + dy * dy, 0.0};
    }
    const f64 t = ((p.x - a.x) * x + (p.y - a.y) * y) / L;
    const f64 tc = std::max(0.0, std::min(1.0, t));
    const f64 qx = a.x + x * tc, qy = a.y + y * tc;
    const f64 dx = p.x - qx, dy = p.y - qy;
    return {dx * dx + dy * dy, t};
}

int loopClass(Pt2 q, const std::vector<Pt2>& loop, f64 eps2) {
    bool inside = false;
    const size_t n = loop.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const Pt2 a = loop[j], b = loop[i];
        if (segD2(q, a, b).d <= eps2) return 0;
        if ((a.y > q.y) != (b.y > q.y) && q.x < (b.x - a.x) * (q.y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return inside ? 1 : -1;
}

struct Patch2D {
    std::vector<Pt2> outer;
    std::vector<std::vector<Pt2>> holes;
};

Patch2D projectPatch2(const PreparedMesh& M, const PlanarPatch& p, const PlaneFrame& F) {
    Patch2D res{};
    auto projLoop = [&](const PatchLoop& L) {
        std::vector<Pt2> out;
        out.reserve(L.vertices.size());
        for (u32 v : L.vertices) out.push_back(projPlane(F, M.pos, v));
        return out;
    };
    res.outer = projLoop(p.outer);
    res.holes.reserve(p.holes.size());
    for (const auto& h : p.holes) res.holes.push_back(projLoop(h));
    return res;
}

bool inPatch(Pt2 q, const Patch2D& p, f64 eps2) {
    const int o = loopClass(q, p.outer, eps2);
    if (o < 0) return false;
    if (o == 0) return true;
    for (const auto& h : p.holes) {
        if (loopClass(q, h, eps2) >= 0) return false;
    }
    return true;
}

bool inUnion(Pt2 q, const std::vector<Patch2D>& ps, f64 eps2) {
    for (const auto& p : ps) {
        if (inPatch(q, p, eps2)) return true;
    }
    return false;
}

bool pointInLoop24(Pt2 q, const std::vector<Pt2>& loop) {
    return loopClass(q, loop, 1e-24) >= 0;
}

bool inPatch2(Pt2 q, const Patch2D& p) {
    if (!pointInLoop24(q, p.outer)) return false;
    for (const auto& h : p.holes) {
        if (pointInLoop24(q, h)) return false;
    }
    return true;
}

struct FeatureRef {
    u8 kind = 0; // 0 Vertex, 1 Edge, 2 Face
    u32 id = 0;
};

struct FeaturePairInfo {
    std::array<f64, 3> approxPosition{};
    FeatureRef featureA{};
    FeatureRef featureB{};
    bool valid = false;
};

struct CoplanarEdge2D {
    int owner = 0;    // 0=A, 1=B, 2=transversal hit
    int hitOwner = 0; // for owner==2
    u32 patchId = 0;
    u32 id = 0;       // source edge id (or faceId for owner==2)
    u32 a = 0;
    u32 b = 0;
    Pt2 p{};
    Pt2 q{};
    f64 loX = 0, hiX = 0, loY = 0, hiY = 0;
    FeaturePairInfo fp0{};
    FeaturePairInfo fp1{};
};

void addPatchEdges(const PreparedMesh& M, const PlanarPatch& patch, const PlaneFrame& F,
                   int owner, u32 patchId, std::vector<CoplanarEdge2D>& out) {
    auto add = [&](const PatchLoop& L) {
        const size_t n = L.vertices.size();
        for (size_t i = 0; i < n; ++i) {
            const u32 a = L.vertices[i];
            const u32 b = L.vertices[(i + 1) % n];
            const Pt2 pp = projPlane(F, M.pos, a);
            const Pt2 qq = projPlane(F, M.pos, b);
            CoplanarEdge2D e{};
            e.owner = owner;
            e.patchId = patchId;
            e.id = L.edges[i];
            e.a = a;
            e.b = b;
            e.p = pp;
            e.q = qq;
            e.loX = pp.x < qq.x ? pp.x : qq.x;
            e.hiX = pp.x < qq.x ? qq.x : pp.x;
            e.loY = pp.y < qq.y ? pp.y : qq.y;
            e.hiY = pp.y < qq.y ? qq.y : pp.y;
            out.push_back(e);
        }
    };
    add(patch.outer);
    for (const auto& h : patch.holes) add(h);
}

struct ArrNode {
    f64 x = 0.0;
    f64 y = 0.0;
    std::vector<u32> inc;
};

struct ArrNodeFactory {
    f64 eps = 0.0;
    f64 eps2 = 0.0;
    f64 inv = 1.0;
    std::vector<ArrNode> nodes;
    std::unordered_map<Cell2Key, std::vector<u32>, Cell2KeyHash> buckets;

    ArrNodeFactory(f64 e, f64 e2) : eps(e), eps2(e2), inv(1.0 / e) {}

    u32 add(Pt2 p) {
        const i64 ix = static_cast<i64>(std::llround(p.x * inv));
        const i64 iy = static_cast<i64>(std::llround(p.y * inv));
        for (i64 dy = -1; dy <= 1; ++dy) {
            for (i64 dx = -1; dx <= 1; ++dx) {
                auto it = buckets.find({ix + dx, iy + dy});
                if (it != buckets.end()) {
                    for (u32 id2 : it->second) {
                        const auto& q = nodes[id2];
                        const f64 xx = q.x - p.x, yy = q.y - p.y;
                        if (xx * xx + yy * yy <= eps2) return id2;
                    }
                }
            }
        }
        const u32 id = static_cast<u32>(nodes.size());
        nodes.push_back({p.x, p.y, {}});
        buckets[{ix, iy}].push_back(id);
        return id;
    }
};

template <typename AddCutFn>
void nodeEdgeIntersections(const std::vector<CoplanarEdge2D>& edges, f64 eps, f64 eps2, AddCutFn&& addCut) {
    const size_t n = edges.size();
    std::vector<u32> order(n);
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](u32 i, u32 j) {
        return edges[i].loX < edges[j].loX;
    });

    for (size_t oi = 0; oi < n; ++oi) {
        const u32 i = order[oi];
        const auto& E = edges[i];
        const f64 hiX = E.hiX + eps;
        for (size_t oj = oi + 1; oj < n; ++oj) {
            const u32 j = order[oj];
            const auto& Q = edges[j];
            if (Q.loX > hiX) break;
            if ((E.owner == Q.owner && E.owner != 2) || Q.loY > E.hiY + eps || Q.hiY < E.loY - eps) continue;
            const f64 ax = E.q.x - E.p.x, ay = E.q.y - E.p.y;
            const f64 bx = Q.q.x - Q.p.x, by = Q.q.y - Q.p.y;
            const f64 rx = Q.p.x - E.p.x, ry = Q.p.y - E.p.y;
            const f64 den = ax * by - ay * bx;
            if (std::abs(den) > eps) {
                const f64 t = (rx * by - ry * bx) / den;
                const f64 u = (rx * ay - ry * ax) / den;
                if (t >= -eps && t <= 1.0 + eps && u >= -eps && u <= 1.0 + eps) {
                    const Pt2 p{E.p.x + ax * t, E.p.y + ay * t};
                    addCut(i, t, p);
                    addCut(j, u, p);
                }
            } else if (std::abs(rx * ay - ry * ax) <= eps * std::max(1.0, std::hypot(ax, ay))) {
                const std::pair<Pt2, std::pair<u32, u32>> pts[4] = {
                    {E.p, {i, j}}, {E.q, {i, j}}, {Q.p, {j, i}}, {Q.q, {j, i}}
                };
                for (const auto& item : pts) {
                    const Pt2 pt = item.first;
                    const u32 e0 = item.second.first;
                    const u32 e1 = item.second.second;
                    const SegDist q = segD2(pt, edges[e1].p, edges[e1].q);
                    if (q.d <= eps2 && q.t >= -eps && q.t <= 1.0 + eps) {
                        addCut(e0, segD2(pt, edges[e0].p, edges[e0].q).t, pt);
                        addCut(e1, q.t, pt);
                    }
                }
            }
        }
    }
}

struct ArrSegment {
    u32 a = 0;
    u32 b = 0;
    u32 mask = 0;
    int leftA = -1;
    int leftB = -1;
    bool confA = false;
    bool confB = false;
    std::vector<int> bDirs;
};

struct NodeEdgesResult {
    std::vector<ArrNode> nodes;
    std::vector<ArrSegment> segments;
    f64 eps2 = 0.0;
    f64 eps = 0.0;
};

NodeEdgesResult nodeEdges(const std::vector<CoplanarEdge2D>& edges, f64 scale) {
    const f64 eps = std::max(1e-14, scale * 1e-12);
    const f64 eps2 = std::max(1e-30, scale * scale * 1e-24);
    ArrNodeFactory N(eps, eps2);
    std::vector<std::vector<std::pair<f64, u32>>> cuts(edges.size());
    for (size_t e = 0; e < edges.size(); ++e) {
        const u32 a = N.add(edges[e].p);
        const u32 b = N.add(edges[e].q);
        cuts[e].push_back({0.0, a});
        cuts[e].push_back({1.0, b});
    }
    auto addCut = [&](u32 e, f64 t, Pt2 p) {
        if (t < -eps || t > 1.0 + eps) return;
        cuts[e].push_back({std::max(0.0, std::min(1.0, t)), N.add(p)});
    };
    nodeEdgeIntersections(edges, eps, eps2, addCut);

    std::unordered_map<u64, size_t> segMap;
    std::vector<ArrSegment> segments;
    for (size_t e = 0; e < edges.size(); ++e) {
        auto& ce = cuts[e];
        std::stable_sort(ce.begin(), ce.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        std::vector<std::pair<f64, u32>> q;
        for (const auto& x : ce) {
            if (q.empty() || x.second != q.back().second) q.push_back(x);
        }
        for (const auto& x : q) {
            auto& inc = N.nodes[x.second].inc;
            if (std::find(inc.begin(), inc.end(), static_cast<u32>(e)) == inc.end()) {
                inc.push_back(static_cast<u32>(e));
            }
        }
        for (size_t k = 1; k < q.size(); ++k) {
            const u32 u = q[k - 1].second, v = q[k].second;
            if (u == v) continue;
            const u64 k2 = packUndirected(u, v);
            auto it = segMap.find(k2);
            size_t si = 0;
            if (it == segMap.end()) {
                si = segments.size();
                segMap.emplace(k2, si);
                ArrSegment s{};
                s.a = u; s.b = v;
                segments.push_back(std::move(s));
            } else {
                si = it->second;
            }
            auto& s = segments[si];
            const auto& src = edges[e];
            const bool same = (s.a == u && s.b == v);
            s.mask |= (1u << src.owner);
            const int dir = same ? 1 : 0;
            if (src.owner == 0) {
                if (s.leftA < 0) s.leftA = dir;
                else if (s.leftA != dir) s.confA = true;
            } else {
                s.bDirs.push_back(dir);
            }
        }
    }
    return {std::move(N.nodes), std::move(segments), eps2, eps};
}

struct NodeArrangementResult {
    std::vector<ArrNode> nodes;
    std::vector<std::pair<u32, u32>> seg;
    f64 eps2 = 0.0;
};

NodeArrangementResult nodeArrangement(const std::vector<CoplanarEdge2D>& edges, f64 scale) {
    const f64 eps = std::max(1e-14, scale * 1e-12);
    const f64 eps2 = std::max(1e-30, scale * scale * 1e-24);
    ArrNodeFactory N(eps, eps2);
    std::vector<std::vector<std::pair<f64, u32>>> cuts(edges.size());
    for (size_t e = 0; e < edges.size(); ++e) {
        cuts[e].push_back({0.0, N.add(edges[e].p)});
        cuts[e].push_back({1.0, N.add(edges[e].q)});
    }
    auto addCut = [&](u32 e, f64 t, Pt2 p) {
        if (t < -eps || t > 1.0 + eps) return;
        cuts[e].push_back({std::max(0.0, std::min(1.0, t)), N.add(p)});
    };
    nodeEdgeIntersections(edges, eps, eps2, addCut);

    std::vector<std::pair<u32, u32>> seg;
    std::unordered_set<u64> seen;
    for (size_t e = 0; e < edges.size(); ++e) {
        auto& ce = cuts[e];
        std::stable_sort(ce.begin(), ce.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        std::vector<std::pair<f64, u32>> q;
        for (const auto& x : ce) {
            if (q.empty() || x.second != q.back().second) q.push_back(x);
        }
        for (size_t k = 1; k < q.size(); ++k) {
            const u32 a = q[k - 1].second, b = q[k].second;
            if (a == b) continue;
            const u64 k2 = packUndirected(a, b);
            if (seen.insert(k2).second) seg.push_back({a, b});
        }
    }
    return {std::move(N.nodes), std::move(seg), eps2};
}

struct CoplanarGroup {
    bool valid = true;
    bool orient = true;
    u32 plane = 0;
    std::vector<u32> aids;
    std::vector<u32> bids;
};

std::vector<CoplanarGroup> groupPairs(const std::vector<CoplanarPair>& pairs,
                                      const PlanarCache& ca,
                                      const PlanarCache& cb) {
    const size_t nA = ca.patches.size(), nB = cb.patches.size();
    std::vector<std::vector<u32>> byA(nA), byB(nB);
    for (u32 i = 0; i < pairs.size(); ++i) {
        byA[pairs[i].patchA].push_back(i);
        byB[pairs[i].patchB].push_back(i);
    }
    std::vector<u8> seen(pairs.size(), 0);
    std::vector<CoplanarGroup> groups;
    const f64 planeEps = std::max({ca.eps, cb.eps, 1e-12}) * 4.0;

    for (u32 root = 0; root < pairs.size(); ++root) {
        if (seen[root]) continue;
        const bool orient0 = pairs[root].sameOrientation;
        const u32 rootA = pairs[root].patchA;
        const u32 plane = pairs[root].planeKey;
        const auto na0 = ca.normal[rootA];
        const f64 d0 = ca.planeD[rootA];
        std::vector<u32> q = {root};
        CoplanarGroup grp{};
        grp.orient = orient0;
        grp.plane = plane;
        std::vector<u8> sa(nA, 0), sb(nB, 0);
        seen[root] = 1;
        for (size_t qi = 0; qi < q.size(); ++qi) {
            const auto& pr = pairs[q[qi]];
            const auto na1 = ca.normal[pr.patchA];
            const f64 d1 = ca.planeD[pr.patchA];
            const f64 nd = na0[0] * na1[0] + na0[1] * na1[1] + na0[2] * na1[2];
            if (pr.sameOrientation != orient0 || nd < 1.0 - 1e-8 || std::abs(d1 - d0) > planeEps) {
                grp.valid = false;
                break;
            }
            if (!sa[pr.patchA]) {
                sa[pr.patchA] = 1;
                grp.aids.push_back(pr.patchA);
                for (u32 e : byA[pr.patchA]) {
                    if (!seen[e]) { seen[e] = 1; q.push_back(e); }
                }
            }
            if (!sb[pr.patchB]) {
                sb[pr.patchB] = 1;
                grp.bids.push_back(pr.patchB);
                for (u32 e : byB[pr.patchB]) {
                    if (!seen[e]) { seen[e] = 1; q.push_back(e); }
                }
            }
        }
        groups.push_back(std::move(grp));
    }
    return groups;
}

struct DisplaySeg2D {
    u32 a = 0;
    u32 b = 0;
    int owner = 0;
};

std::vector<DisplaySeg2D> displayCandidateSegments(const NodeEdgesResult& ar,
                                                   const std::vector<Patch2D>& pa,
                                                   const std::vector<Patch2D>& pb,
                                                   Op op) {
    std::vector<DisplaySeg2D> out;
    for (const auto& s : ar.segments) {
        if (s.mask != 1u && s.mask != 2u) continue;
        const auto& A = ar.nodes[s.a];
        const auto& B = ar.nodes[s.b];
        const Pt2 mid{(A.x + B.x) * 0.5, (A.y + B.y) * 0.5};
        if (s.mask == 1u) {
            if (op == Op::Difference || !inUnion(mid, pb, ar.eps2)) continue;
            out.push_back({s.a, s.b, 0});
        } else {
            if (!inUnion(mid, pa, ar.eps2)) continue;
            out.push_back({s.a, s.b, 1});
        }
    }
    return out;
}

std::vector<DisplaySeg2D> mergeCollinearDisplay(const std::vector<ArrNode>& nodes,
                                                const std::vector<DisplaySeg2D>& segs) {
    if (segs.size() < 2) return segs;
    std::vector<DisplaySeg2D> result;
    for (int owner : {0, 1}) {
        std::vector<DisplaySeg2D> src;
        for (const auto& s : segs) if (s.owner == owner) src.push_back(s);
        if (src.empty()) continue;
        std::vector<std::vector<u32>> inc(nodes.size());
        for (u32 i = 0; i < src.size(); ++i) {
            inc[src[i].a].push_back(i);
            inc[src[i].b].push_back(i);
        }
        std::vector<u8> used(src.size(), 0);
        auto col = [&](u32 i, u32 j, u32 v) -> bool {
            const u32 a = (src[i].a == v) ? src[i].b : src[i].a;
            const u32 b = (src[j].a == v) ? src[j].b : src[j].a;
            const auto& A = nodes[a];
            const auto& V = nodes[v];
            const auto& B = nodes[b];
            const f64 x1 = A.x - V.x, y1 = A.y - V.y;
            const f64 x2 = B.x - V.x, y2 = B.y - V.y;
            const f64 l1 = x1 * x1 + y1 * y1, l2 = x2 * x2 + y2 * y2;
            if (l1 <= 1e-30 || l2 <= 1e-30) return false;
            const f64 cr = x1 * y2 - y1 * x2;
            return cr * cr <= std::max(1e-30, l1 * l2 * 1e-24);
        };
        auto walk = [&](u32 startEdge, u32 startNode) -> DisplaySeg2D {
            u32 e = startEdge, v = startNode, first = startNode, last = startNode;
            while (!used[e]) {
                used[e] = 1;
                const auto& z = src[e];
                const u32 w = (z.a == v) ? z.b : z.a;
                last = w;
                const auto& q = inc[w];
                if (q.size() != 2) break;
                const u32 ne = (q[0] == e) ? q[1] : q[0];
                if (used[ne] || !col(e, ne, w)) break;
                v = w; e = ne;
            }
            return {first, last, owner};
        };
        for (u32 i = 0; i < src.size(); ++i) {
            if (used[i]) continue;
            const auto& z = src[i];
            const auto& da = inc[z.a];
            const auto& db = inc[z.b];
            i32 start = -1;
            if (da.size() != 2 || !col(da[0], da[1], z.a)) start = static_cast<i32>(z.a);
            else if (db.size() != 2 || !col(db[0], db[1], z.b)) start = static_cast<i32>(z.b);
            if (start >= 0) {
                const auto q = walk(i, static_cast<u32>(start));
                if (q.a != q.b) result.push_back(q);
            }
        }
        for (u32 i = 0; i < src.size(); ++i) {
            if (!used[i]) {
                used[i] = 1;
                result.push_back(src[i]);
            }
        }
    }
    return result;
}

f64 areaLoop(const std::vector<ArrNode>& nodes, const std::vector<u32>& L) {
    f64 a = 0.0;
    const size_t n = L.size();
    for (size_t i = 0; i < n; ++i) {
        const auto& p = nodes[L[i]];
        const auto& q = nodes[L[(i + 1) % n]];
        a += p.x * q.y - p.y * q.x;
    }
    return a * 0.5;
}

Pt2 centroidLoop(const std::vector<ArrNode>& nodes, const std::vector<u32>& L) {
    f64 x = 0.0, y = 0.0;
    for (u32 i : L) {
        x += nodes[i].x;
        y += nodes[i].y;
    }
    return {x / static_cast<f64>(L.size()), y / static_cast<f64>(L.size())};
}

struct DirEdge {
    u32 a = 0;
    u32 b = 0;
    u32 mask = 0;
    bool seamB = false;
};

bool extractLoops(const std::vector<ArrNode>& nodes, const std::vector<DirEdge>& dir,
                  std::vector<std::vector<u32>>& loops) {
    loops.clear();
    std::vector<std::vector<u32>> out(nodes.size());
    std::vector<u16> indeg(nodes.size(), 0);
    for (u32 i = 0; i < dir.size(); ++i) {
        out[dir[i].a].push_back(i);
        ++indeg[dir[i].b];
    }
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (out[i].size() != indeg[i] || out[i].size() > 1) return false;
    }
    std::vector<u8> used(dir.size(), 0);
    for (u32 r = 0; r < dir.size(); ++r) {
        if (used[r]) continue;
        std::vector<u32> L;
        const u32 start = dir[r].a;
        u32 e = r;
        for (size_t guard = 0; guard <= dir.size(); ++guard) {
            if (used[e]) return false;
            used[e] = 1;
            const auto& z = dir[e];
            L.push_back(z.a);
            if (z.b == start) break;
            const auto& nx = out[z.b];
            if (nx.size() != 1 || guard == dir.size()) return false;
            e = nx[0];
        }
        if (L.size() < 3) return false;
        loops.push_back(std::move(L));
    }
    return true;
}

inline bool boolPred(int kind, bool a, bool b) {
    switch (kind) {
    case 0: return a || b;
    case 1: return a && !b;
    case 2: return a && b;
    case 3: return a && !b;
    case 4: return b && !a;
    case 5: return a;
    default: return false;
    }
}

bool triangulateSimpleLoop(const std::vector<ArrNode>& nodes,
                           const std::vector<u32>& L,
                           std::vector<std::array<u32, 3>>& out) {
    out.clear();
    const size_t n = L.size();
    if (n < 3) return false;
    f64 scale = 1.0;
    for (u32 id : L) {
        const auto& q = nodes[id];
        scale = std::max({scale, std::abs(q.x), std::abs(q.y)});
    }
    const f64 eps = scale * scale * 1e-14;
    std::vector<u32> poly = L;
    if (areaLoop(nodes, poly) < 0.0) std::reverse(poly.begin(), poly.end());

    auto ori = [&](u32 a, u32 b, u32 c) -> f64 {
        const auto& A = nodes[a];
        const auto& B = nodes[b];
        const auto& C = nodes[c];
        return (B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x);
    };
    auto inTri2 = [&](u32 q, u32 a, u32 b, u32 c) -> bool {
        const auto& Q = nodes[q];
        const auto& A = nodes[a];
        const auto& B = nodes[b];
        const auto& C = nodes[c];
        const f64 o0 = (B.x - A.x) * (Q.y - A.y) - (B.y - A.y) * (Q.x - A.x);
        const f64 o1 = (C.x - B.x) * (Q.y - B.y) - (C.y - B.y) * (Q.x - B.x);
        const f64 o2 = (A.x - C.x) * (Q.y - C.y) - (A.y - C.y) * (Q.x - C.x);
        return o0 >= -eps && o1 >= -eps && o2 >= -eps;
    };

    std::vector<std::array<u32, 3>> removedList;
    const size_t maxGuard = n * n * 4 + 32;
    size_t guard = 0;
    while (poly.size() > 3 && guard++ < maxGuard) {
        bool cut = false;
        const size_t m = poly.size();
        for (size_t i = 0; i < m; ++i) {
            const u32 a = poly[(i + m - 1) % m], b = poly[i], c = poly[(i + 1) % m];
            if (ori(a, b, c) <= eps) continue;
            bool blocked = false;
            for (size_t j = 0; j < m; ++j) {
                const u32 q = poly[j];
                if (q != a && q != b && q != c && inTri2(q, a, b, c)) {
                    blocked = true;
                    break;
                }
            }
            if (!blocked) {
                out.push_back({a, b, c});
                poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(i));
                cut = true;
                break;
            }
        }
        if (!cut) {
            i32 ci = -1;
            for (size_t i = 0; i < m; ++i) {
                const u32 a2 = poly[(i + m - 1) % m], b = poly[i], c2 = poly[(i + 1) % m];
                if (std::abs(ori(a2, b, c2)) <= eps) {
                    ci = static_cast<i32>(i);
                    break;
                }
            }
            if (ci < 0) return false;
            const size_t cui = static_cast<size_t>(ci);
            const u32 removed = poly[cui];
            const u32 a = poly[(cui + m - 1) % m];
            const u32 c = poly[(cui + 1) % m];
            poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(cui));
            removedList.push_back({removed, a, c});
        }
    }
    if (poly.size() != 3 || ori(poly[0], poly[1], poly[2]) <= eps) return false;
    out.push_back({poly[0], poly[1], poly[2]});

    for (i64 ri = static_cast<i64>(removedList.size()) - 1; ri >= 0; --ri) {
        const auto [q, a, c] = removedList[static_cast<size_t>(ri)];
        i64 ti = -1;
        for (size_t i = 0; i < out.size(); ++i) {
            const auto& t2 = out[i];
            for (int e = 0; e < 3; ++e) {
                const u32 u = t2[e], v = t2[(e + 1) % 3];
                if ((u == a && v == c) || (u == c && v == a)) {
                    ti = static_cast<i64>(i);
                    break;
                }
            }
            if (ti >= 0) break;
        }
        if (ti < 0) return false;
        const auto t = out[static_cast<size_t>(ti)];
        u32 x = kU32Max;
        for (u32 v : t) if (v != a && v != c) { x = v; break; }
        if (x == kU32Max) return false;
        out[static_cast<size_t>(ti)] = {a, q, x};
        out.push_back({q, c, x});
        auto& t0 = out[static_cast<size_t>(ti)];
        if (ori(t0[0], t0[1], t0[2]) <= eps) std::swap(t0[1], t0[2]);
        auto& nt = out.back();
        if (ori(nt[0], nt[1], nt[2]) <= eps) std::swap(nt[1], nt[2]);
    }
    return true;
}

std::vector<DirEdge> selectBoundary(NodeEdgesResult& ar,
                                    const std::vector<Patch2D>& pa,
                                    const std::vector<Patch2D>& pb,
                                    int kind,
                                    bool orient3,
                                    f64 scale) {
    std::vector<DirEdge> dir;
    const f64 eps2 = std::max(ar.eps2, scale * scale * 1e-22);
    for (auto& s : ar.segments) {
        if (s.mask & 2u) {
            int val = -1;
            bool conf = false;
            for (int d : s.bDirs) {
                const int z = orient3 ? d : 1 - d;
                if (val < 0) val = z;
                else if (val != z) conf = true;
            }
            s.leftB = val;
            s.confB = conf;
        }
        const auto& A = ar.nodes[s.a];
        const auto& B = ar.nodes[s.b];
        const Pt2 mid{(A.x + B.x) * 0.5, (A.y + B.y) * 0.5};
        bool la = false, ra = false, lb = false, rb = false;
        if ((s.mask & 1u) && !s.confA) {
            la = s.leftA != 0;
            ra = !la;
        } else {
            const f64 dx = B.x - A.x, dy = B.y - A.y;
            const f64 L = std::hypot(dx, dy);
            const f64 h = std::min(L * 0.1, std::max(scale * 1e-10, L * 1e-6));
            const f64 nx = L > 0.0 ? -dy / L : 0.0;
            const f64 ny = L > 0.0 ? dx / L : 0.0;
            la = inUnion({mid.x + nx * h, mid.y + ny * h}, pa, eps2);
            ra = inUnion({mid.x - nx * h, mid.y - ny * h}, pa, eps2);
        }
        if ((s.mask & 2u) && !s.confB) {
            lb = s.leftB != 0;
            rb = !lb;
        } else {
            const f64 dx = B.x - A.x, dy = B.y - A.y;
            const f64 L = std::hypot(dx, dy);
            const f64 h = std::min(L * 0.1, std::max(scale * 1e-10, L * 1e-6));
            const f64 nx = L > 0.0 ? -dy / L : 0.0;
            const f64 ny = L > 0.0 ? dx / L : 0.0;
            lb = inUnion({mid.x + nx * h, mid.y + ny * h}, pb, eps2);
            rb = inUnion({mid.x - nx * h, mid.y - ny * h}, pb, eps2);
        }
        const bool l = boolPred(kind, la, lb);
        const bool r = boolPred(kind, ra, rb);
        if (l == r) continue;
        const bool seamB = (s.mask & 2u) != 0;
        if (l) dir.push_back({s.a, s.b, s.mask, seamB});
        else dir.push_back({s.b, s.a, s.mask, seamB});
    }
    return dir;
}

struct CoplanarVertex {
    int kind = 0; // 0=SourceVertexA, 1=SourceVertexB, 2=FeaturePair, 3=ApproxPos
    u32 sourceVertex = 0;
    FeaturePairInfo featurePair{};
    std::array<f64, 3> approxPosition{};
};

struct CoplanarEdgeSplit {
    int operand = 0;
    u32 sourceEdge = 0;
    u32 vertex = 0;
};

struct CoplanarCandidateGroup {
    std::vector<u32> facesA;
    std::vector<u32> facesB;
};

struct CoplanarOutput {
    std::vector<CoplanarVertex> vertices;
    std::vector<u32> indices;
    std::vector<u32> consumedFacesA;
    std::vector<u32> consumedFacesB;
    std::vector<CoplanarEdgeSplit> edgeSplits;
    std::vector<std::pair<u32, u32>> seamAtoms;
    std::vector<f64> displaySeamPositions;
    std::vector<u32> displaySeamIndices;
    std::vector<CoplanarCandidateGroup> candidateGroups;
    std::vector<u32> triCandidateGroup; // one per triangle in indices
    bool ambiguous = false;
};

template <typename EmitFn>
bool triangulateLoops(const std::vector<ArrNode>& nodes,
                      const std::vector<std::vector<u32>>& loops,
                      bool flip,
                      EmitFn&& emit,
                      CoplanarOutput& out) {
    std::vector<std::vector<u32>> outer, holes;
    for (const auto& L : loops) {
        const f64 a = areaLoop(nodes, L);
        if (std::abs(a) < 1e-20) return false;
        if (a > 0.0) outer.push_back(L);
        else holes.push_back(L);
    }
    if (outer.empty() && !loops.empty()) return false;
    std::vector<std::vector<const std::vector<u32>*>> assigns(outer.size());
    for (const auto& H : holes) {
        const Pt2 q = centroidLoop(nodes, H);
        i32 best = -1;
        f64 bestArea = kInf;
        for (size_t i = 0; i < outer.size(); ++i) {
            std::vector<Pt2> poly;
            poly.reserve(outer[i].size());
            for (u32 id : outer[i]) poly.push_back({nodes[id].x, nodes[id].y});
            if (loopClass(q, poly, 1e-28) >= 0) {
                const f64 a = std::abs(areaLoop(nodes, outer[i]));
                if (a < bestArea) {
                    bestArea = a;
                    best = static_cast<i32>(i);
                }
            }
        }
        if (best < 0) return false;
        assigns[static_cast<size_t>(best)].push_back(&H);
    }

    for (size_t oi = 0; oi < outer.size(); ++oi) {
        const auto& O = outer[oi];
        const auto& Hs = assigns[oi];
        std::vector<std::array<u32, 3>> kept;
        std::vector<u32> ids;
        std::vector<Pt2> pts;

        if (Hs.empty()) {
            std::vector<std::array<u32, 3>> direct;
            if (!triangulateSimpleLoop(nodes, O, direct)) return false;
            ids = O;
            std::unordered_map<u32, u32> loc;
            loc.reserve(ids.size() * 2);
            pts.reserve(ids.size());
            for (u32 i = 0; i < ids.size(); ++i) {
                loc[ids[i]] = i;
                pts.push_back({nodes[ids[i]].x, nodes[ids[i]].y});
            }
            for (const auto& t : direct) {
                auto ia = loc.find(t[0]), ib = loc.find(t[1]), ic = loc.find(t[2]);
                if (ia == loc.end() || ib == loc.end() || ic == loc.end()) return false;
                kept.push_back({ia->second, ib->second, ic->second});
            }
        } else {
            std::unordered_map<u32, u32> local;
            auto add = [&](u32 n) -> u32 {
                auto it = local.find(n);
                if (it != local.end()) return it->second;
                const u32 i = static_cast<u32>(ids.size());
                ids.push_back(n);
                local.emplace(n, i);
                return i;
            };
            std::vector<u32> o;
            o.reserve(O.size());
            for (u32 v : O) o.push_back(add(v));
            std::vector<u32> seg;
            for (const auto* H : Hs) {
                for (size_t i = 0; i < H->size(); ++i) {
                    seg.push_back(add((*H)[i]));
                    seg.push_back(add((*H)[(i + 1) % H->size()]));
                }
            }
            std::vector<f64> xy(ids.size() * 2);
            pts.reserve(ids.size());
            for (size_t i = 0; i < ids.size(); ++i) {
                pts.push_back({nodes[ids[i]].x, nodes[ids[i]].y});
                xy[i * 2] = nodes[ids[i]].x;
                xy[i * 2 + 1] = nodes[ids[i]].y;
            }
            const PslgResult tr = triangulatePSLGCore(xy, o, seg);
            if (!tr.ok) return false;
            std::vector<Pt2> op;
            op.reserve(O.size());
            for (u32 id : O) op.push_back({nodes[id].x, nodes[id].y});
            std::vector<std::vector<Pt2>> hp;
            hp.reserve(Hs.size());
            for (const auto* H : Hs) {
                std::vector<Pt2> hpoly;
                hpoly.reserve(H->size());
                for (u32 id : *H) hpoly.push_back({nodes[id].x, nodes[id].y});
                hp.push_back(std::move(hpoly));
            }
            for (const auto& t : tr.tris) {
                const Pt2 c{
                    (pts[t[0]].x + pts[t[1]].x + pts[t[2]].x) / 3.0,
                    (pts[t[0]].y + pts[t[1]].y + pts[t[2]].y) / 3.0
                };
                if (loopClass(c, op, 1e-28) < 0) continue;
                bool inHole = false;
                for (const auto& H : hp) {
                    if (loopClass(c, H, 1e-28) >= 0) {
                        inHole = true;
                        break;
                    }
                }
                if (!inHole) kept.push_back(t);
            }
        }

        f64 gotArea = 0.0;
        for (const auto& t : kept) {
            const Pt2 a = pts[t[0]], b = pts[t[1]], z = pts[t[2]];
            gotArea += std::abs((b.x - a.x) * (z.y - a.y) - (b.y - a.y) * (z.x - a.x)) * 0.5;
        }
        f64 wantArea = std::abs(areaLoop(nodes, O));
        for (const auto* H : Hs) wantArea -= std::abs(areaLoop(nodes, *H));
        const f64 tol = std::max(1e-12, wantArea * 1e-10);
        if (std::abs(gotArea - wantArea) > tol) return false;

        for (const auto& t : kept) {
            const i32 a = emit(ids[t[0]]);
            const i32 b = emit(ids[t[1]]);
            const i32 c0 = emit(ids[t[2]]);
            if (a < 0 || b < 0 || c0 < 0) return false;
            if (flip) {
                out.indices.push_back(static_cast<u32>(a));
                out.indices.push_back(static_cast<u32>(c0));
                out.indices.push_back(static_cast<u32>(b));
            } else {
                out.indices.push_back(static_cast<u32>(a));
                out.indices.push_back(static_cast<u32>(b));
                out.indices.push_back(static_cast<u32>(c0));
            }
        }
    }
    return true;
}

bool buildCoplanarDisplaySeam(const PreparedMesh& A, const PreparedMesh& B,
                              const PlanarCache& ca, const PlanarCache& cb,
                              Op op, const std::vector<CoplanarPair>& pairs,
                              std::vector<f64>& outPos, std::vector<u32>& outIdx) {
    outPos.clear();
    outIdx.clear();
    if (pairs.empty()) return true;
    for (const auto& G : groupPairs(pairs, ca, cb)) {
        if (!G.valid || G.aids.empty() || G.bids.empty()) return false;
        PlaneFrame F{};
        if (!buildPatchFrame(A, ca.patches[G.aids[0]], ca.normal[G.aids[0]], F)) return false;
        std::vector<Patch2D> pa, pb;
        for (u32 id : G.aids) pa.push_back(projectPatch2(A, ca.patches[id], F));
        for (u32 id : G.bids) pb.push_back(projectPatch2(B, cb.patches[id], F));
        std::vector<CoplanarEdge2D> edges;
        for (u32 id : G.aids) addPatchEdges(A, ca.patches[id], F, 0, id, edges);
        for (u32 id : G.bids) addPatchEdges(B, cb.patches[id], F, 1, id, edges);
        f64 scale = 1.0;
        for (const auto& e : edges) {
            scale = std::max({scale, std::abs(e.p.x), std::abs(e.p.y), std::abs(e.q.x), std::abs(e.q.y)});
        }
        auto ar = nodeEdges(edges, scale);
        auto display = mergeCollinearDisplay(ar.nodes, displayCandidateSegments(ar, pa, pb, op));
        for (const auto& e : display) {
            const u32 base = static_cast<u32>(outPos.size() / 3);
            const auto a3 = unprojPlane(F, {ar.nodes[e.a].x, ar.nodes[e.a].y});
            const auto b3 = unprojPlane(F, {ar.nodes[e.b].x, ar.nodes[e.b].y});
            outPos.push_back(a3[0]); outPos.push_back(a3[1]); outPos.push_back(a3[2]);
            outPos.push_back(b3[0]); outPos.push_back(b3[1]); outPos.push_back(b3[2]);
            outIdx.push_back(base);
            outIdx.push_back(base + 1);
        }
    }
    return true;
}

void sortUniqueU32(std::vector<u32>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}

struct SplitKey {
    int owner = 0;
    u32 edge = 0;
    u32 vertex = 0;
    bool operator==(const SplitKey&) const = default;
};

struct SplitKeyHash {
    size_t operator()(const SplitKey& k) const noexcept {
        return static_cast<size_t>(hash3u(static_cast<u32>(k.owner), k.edge, k.vertex));
    }
};

bool resolveCoplanarFast(const PreparedMesh& A, const PreparedMesh& B,
                         const PlanarCache& ca, const PlanarCache& cb,
                         Op op, const std::vector<CoplanarPair>& pairs,
                         CoplanarOutput& out) {
    out = CoplanarOutput{};
    if (pairs.empty()) return true;
    for (const auto& G : groupPairs(pairs, ca, cb)) {
        if (!G.valid || G.aids.empty() || G.bids.empty()) return false;
        PlaneFrame F{};
        if (!buildPatchFrame(A, ca.patches[G.aids[0]], ca.normal[G.aids[0]], F)) return false;
        std::vector<Patch2D> pa, pb;
        std::vector<CoplanarEdge2D> edges;
        CoplanarCandidateGroup candGrp{};
        for (u32 id : G.aids) {
            pa.push_back(projectPatch2(A, ca.patches[id], F));
            for (u32 f : ca.patches[id].faces) {
                out.consumedFacesA.push_back(f);
                candGrp.facesA.push_back(f);
            }
            addPatchEdges(A, ca.patches[id], F, 0, id, edges);
        }
        for (u32 id : G.bids) {
            pb.push_back(projectPatch2(B, cb.patches[id], F));
            for (u32 f : cb.patches[id].faces) {
                out.consumedFacesB.push_back(f);
                candGrp.facesB.push_back(f);
            }
            addPatchEdges(B, cb.patches[id], F, 1, id, edges);
        }
        const u32 candGrpId = static_cast<u32>(out.candidateGroups.size());
        out.candidateGroups.push_back(std::move(candGrp));

        f64 scale = 1.0;
        for (const auto& e : edges) {
            scale = std::max({scale, std::abs(e.p.x), std::abs(e.p.y), std::abs(e.q.x), std::abs(e.q.y)});
        }
        auto ar = nodeEdges(edges, scale);
        std::vector<i32> emitCache(ar.nodes.size(), -1);
        std::unordered_set<SplitKey, SplitKeyHash> splitSeen;

        auto display = mergeCollinearDisplay(ar.nodes, displayCandidateSegments(ar, pa, pb, op));
        for (const auto& e : display) {
            const u32 base = static_cast<u32>(out.displaySeamPositions.size() / 3);
            const auto a3 = unprojPlane(F, {ar.nodes[e.a].x, ar.nodes[e.a].y});
            const auto b3 = unprojPlane(F, {ar.nodes[e.b].x, ar.nodes[e.b].y});
            out.displaySeamPositions.push_back(a3[0]); out.displaySeamPositions.push_back(a3[1]); out.displaySeamPositions.push_back(a3[2]);
            out.displaySeamPositions.push_back(b3[0]); out.displaySeamPositions.push_back(b3[1]); out.displaySeamPositions.push_back(b3[2]);
            out.displaySeamIndices.push_back(base);
            out.displaySeamIndices.push_back(base + 1);
        }

        auto emitNode = [&](u32 ni) -> i32 {
            if (emitCache[ni] >= 0) return emitCache[ni];
            const auto& p = ar.nodes[ni];
            const Pt2 pt{p.x, p.y};
            i32 va = -1, vb = -1;
            const CoplanarEdge2D* Ea = nullptr;
            const CoplanarEdge2D* Eb = nullptr;
            for (u32 i : p.inc) {
                const auto& e = edges[i];
                const f64 t = segD2(pt, e.p, e.q).t;
                if (e.owner == 0) {
                    Ea = &e;
                    if (std::abs(t) < 1e-9) va = static_cast<i32>(e.a);
                    else if (std::abs(t - 1.0) < 1e-9) va = static_cast<i32>(e.b);
                } else {
                    Eb = &e;
                    if (std::abs(t) < 1e-9) vb = static_cast<i32>(e.a);
                    else if (std::abs(t - 1.0) < 1e-9) vb = static_cast<i32>(e.b);
                }
            }
            const auto xyz = unprojPlane(F, pt);
            CoplanarVertex r{};
            if (va >= 0 && vb >= 0) {
                r.kind = 2;
                r.featurePair = {xyz, {0, static_cast<u32>(va)}, {0, static_cast<u32>(vb)}, true};
            } else if (va >= 0 && Eb) {
                r.kind = 2;
                r.featurePair = {xyz, {0, static_cast<u32>(va)}, {1, Eb->id}, true};
            } else if (vb >= 0 && Ea) {
                r.kind = 2;
                r.featurePair = {xyz, {1, Ea->id}, {0, static_cast<u32>(vb)}, true};
            } else if (Ea && Eb) {
                r.kind = 2;
                r.featurePair = {xyz, {1, Ea->id}, {1, Eb->id}, true};
            } else if (va >= 0) {
                r.kind = 0;
                r.sourceVertex = static_cast<u32>(va);
            } else if (vb >= 0) {
                r.kind = 1;
                r.sourceVertex = static_cast<u32>(vb);
            } else {
                return -1;
            }
            const u32 id = static_cast<u32>(out.vertices.size());
            out.vertices.push_back(r);
            emitCache[ni] = static_cast<i32>(id);
            for (u32 i : p.inc) {
                const auto& e = edges[i];
                const f64 t = segD2(pt, e.p, e.q).t;
                if (t > 1e-9 && t < 1.0 - 1e-9) {
                    const SplitKey sk{e.owner, e.id, id};
                    if (splitSeen.insert(sk).second) {
                        out.edgeSplits.push_back({e.owner, e.id, id});
                    }
                }
            }
            return static_cast<i32>(id);
        };

        auto pass = [&](int kind, bool flip) -> bool {
            const auto dir = selectBoundary(ar, pa, pb, kind, G.orient, scale);
            std::vector<std::vector<u32>> loops;
            if (!extractLoops(ar.nodes, dir, loops)) return false;
            const size_t start = out.indices.size() / 3;
            if (!triangulateLoops(ar.nodes, loops, flip, emitNode, out)) return false;
            const size_t end = out.indices.size() / 3;
            for (size_t i = start; i < end; ++i) out.triCandidateGroup.push_back(candGrpId);
            for (const auto& e : dir) {
                if (e.seamB) {
                    const i32 a = emitNode(e.a), b = emitNode(e.b);
                    if (a >= 0 && b >= 0 && a != b) {
                        out.seamAtoms.push_back({static_cast<u32>(a), static_cast<u32>(b)});
                    }
                }
            }
            return true;
        };

        if (G.orient) {
            const int kind = (op == Op::Union) ? 0 : (op == Op::Difference ? 1 : 2);
            if (!pass(kind, false)) return false;
        } else if (op == Op::Union) {
            if (!pass(3, false)) return false;
            if (!pass(4, true)) return false;
        } else if (op == Op::Difference) {
            if (!pass(5, false)) return false;
        }
    }
    sortUniqueU32(out.consumedFacesA);
    sortUniqueU32(out.consumedFacesB);
    return true;
}

inline bool boolOcc(Op op, bool a, bool b) {
    if (op == Op::Union) return a || b;
    if (op == Op::Difference) return a && !b;
    return a && b;
}

bool resolveCoplanarGeneric(const PreparedMesh& A, const PreparedMesh& B,
                            const PlanarCache& ca, const PlanarCache& cb,
                            Op op, const std::vector<CoplanarPair>& pairs,
                            const HitRecords* hits,
                            CoplanarOutput& out) {
    out = CoplanarOutput{};
    if (pairs.empty()) return true;
    std::unordered_set<u32> allConsA, allConsB;
    if (hits && hits->count) {
        for (const auto& pr : pairs) {
            for (u32 f : ca.patches[pr.patchA].faces) allConsA.insert(f);
            for (u32 f : cb.patches[pr.patchB].faces) allConsB.insert(f);
        }
    }

    for (const auto& G : groupPairs(pairs, ca, cb)) {
        if (!G.valid || G.aids.empty() || G.bids.empty()) return false;
        PlaneFrame F{};
        if (!buildPatchFrame(A, ca.patches[G.aids[0]], ca.normal[G.aids[0]], F)) return false;
        std::vector<Patch2D> pa, pb;
        std::vector<CoplanarEdge2D> edges;
        std::unordered_set<u32> gSetA, gSetB;
        CoplanarCandidateGroup candGrp{};
        for (u32 id : G.aids) {
            pa.push_back(projectPatch2(A, ca.patches[id], F));
            for (u32 f : ca.patches[id].faces) {
                gSetA.insert(f);
                out.consumedFacesA.push_back(f);
                candGrp.facesA.push_back(f);
            }
            addPatchEdges(A, ca.patches[id], F, 0, id, edges);
        }
        for (u32 id : G.bids) {
            pb.push_back(projectPatch2(B, cb.patches[id], F));
            for (u32 f : cb.patches[id].faces) {
                gSetB.insert(f);
                out.consumedFacesB.push_back(f);
                candGrp.facesB.push_back(f);
            }
            addPatchEdges(B, cb.patches[id], F, 1, id, edges);
        }
        const u32 candGrpId = static_cast<u32>(out.candidateGroups.size());
        out.candidateGroups.push_back(std::move(candGrp));

        bool hasTransA = false, hasTransB = false;
        if (hits && hits->count) {
            for (u32 hi = 0; hi < hits->count; ++hi) {
                const u32 fa = A.triFace[hits->triA[hi]];
                const u32 fb = B.triFace[hits->triB[hi]];
                const bool inGA = gSetA.contains(fa) && !allConsB.contains(fb);
                const bool inGB = gSetB.contains(fb) && !allConsA.contains(fa);
                if (!inGA && !inGB) continue;
                const u32 h0 = hi * 2, h1 = hi * 2 + 1;
                const Pt2 p0 = projPlane(F, hits->pos, h0);
                const Pt2 p1 = projPlane(F, hits->pos, h1);
                if (std::hypot(p1.x - p0.x, p1.y - p0.y) <= 1e-12) continue;
                if (inGA) hasTransB = true;
                if (inGB) hasTransA = true;
                CoplanarEdge2D te{};
                te.owner = 2;
                te.hitOwner = inGA ? 1 : 0;
                te.id = inGA ? fb : fa; // faceId
                te.p = p0;
                te.q = p1;
                te.loX = std::min(p0.x, p1.x);
                te.hiX = std::max(p0.x, p1.x);
                te.loY = std::min(p0.y, p1.y);
                te.hiY = std::max(p0.y, p1.y);
                te.fp0 = {
                    {hits->pos[static_cast<size_t>(h0) * 3], hits->pos[static_cast<size_t>(h0) * 3 + 1], hits->pos[static_cast<size_t>(h0) * 3 + 2]},
                    {hits->kindA[h0], hits->idA[h0]},
                    {hits->kindB[h0], hits->idB[h0]},
                    true
                };
                te.fp1 = {
                    {hits->pos[static_cast<size_t>(h1) * 3], hits->pos[static_cast<size_t>(h1) * 3 + 1], hits->pos[static_cast<size_t>(h1) * 3 + 2]},
                    {hits->kindA[h1], hits->idA[h1]},
                    {hits->kindB[h1], hits->idB[h1]},
                    true
                };
                edges.push_back(te);
            }
        }

        f64 scale = 1.0;
        for (const auto& e : edges) {
            scale = std::max({scale, std::abs(e.p.x), std::abs(e.p.y), std::abs(e.q.x), std::abs(e.q.y)});
        }
        auto ar = nodeArrangement(edges, scale);
        auto& nodes = ar.nodes;
        f64 minx = kInf, miny = kInf, maxx = -kInf, maxy = -kInf;
        for (const auto& p : nodes) {
            if (p.x < minx) minx = p.x;
            if (p.y < miny) miny = p.y;
            if (p.x > maxx) maxx = p.x;
            if (p.y > maxy) maxy = p.y;
        }
        const f64 d = std::max({1.0, maxx - minx, maxy - miny});
        const u32 base = static_cast<u32>(nodes.size());
        nodes.push_back({minx - 2.0 * d, miny - 2.0 * d, {}});
        nodes.push_back({maxx + 2.0 * d, miny - 2.0 * d, {}});
        nodes.push_back({maxx + 2.0 * d, maxy + 2.0 * d, {}});
        nodes.push_back({minx - 2.0 * d, maxy + 2.0 * d, {}});

        std::vector<f64> xy(nodes.size() * 2);
        for (size_t i = 0; i < nodes.size(); ++i) {
            xy[i * 2] = nodes[i].x;
            xy[i * 2 + 1] = nodes[i].y;
        }
        const std::array<u32, 4> outer = {base, base + 1, base + 2, base + 3};
        std::vector<u32> segFlat;
        segFlat.reserve(ar.seg.size() * 2);
        for (const auto& s : ar.seg) {
            segFlat.push_back(s.first);
            segFlat.push_back(s.second);
        }
        const PslgResult tr = triangulatePSLGCore(xy, outer, segFlat);
        if (!tr.ok) return false;

        auto insideA = [&](Pt2 p) {
            for (const auto& x : pa) if (inPatch2(p, x)) return true;
            return false;
        };
        auto insideB = [&](Pt2 p) {
            for (const auto& x : pb) if (inPatch2(p, x)) return true;
            return false;
        };

        std::vector<i32> emitCache(base, -1);
        std::unordered_set<SplitKey, SplitKeyHash> splitSeen;

        auto emitVertex = [&](u32 ni) -> i32 {
            if (ni >= base) return -1;
            if (emitCache[ni] >= 0) return emitCache[ni];
            const Pt2 p{nodes[ni].x, nodes[ni].y};
            const f64 onTol2 = std::max(ar.eps2, scale * scale * 1e-18);
            std::vector<std::pair<const CoplanarEdge2D*, f64>> on2;
            for (const auto& e : edges) {
                const SegDist q = segD2(p, e.p, e.q);
                if (q.d <= onTol2) on2.push_back({&e, q.t});
            }
            const CoplanarEdge2D* ea = nullptr;
            const CoplanarEdge2D* eb = nullptr;
            const CoplanarEdge2D* et = nullptr;
            const FeaturePairInfo* etFp = nullptr;
            i32 va = -1, vb = -1;
            for (const auto& [e, t] : on2) {
                if (e->owner == 0) {
                    ea = e;
                    if (std::abs(t) < 1e-9) va = static_cast<i32>(e->a);
                    else if (std::abs(t - 1.0) < 1e-9) va = static_cast<i32>(e->b);
                } else if (e->owner == 1) {
                    eb = e;
                    if (std::abs(t) < 1e-9) vb = static_cast<i32>(e->a);
                    else if (std::abs(t - 1.0) < 1e-9) vb = static_cast<i32>(e->b);
                } else if (e->owner == 2) {
                    et = e;
                    if (!etFp) {
                        if (std::abs(t) < 1e-9) etFp = &e->fp0;
                        else if (std::abs(t - 1.0) < 1e-9) etFp = &e->fp1;
                    }
                }
            }
            const auto xyz = unprojPlane(F, p);
            CoplanarVertex r{};
            if (va >= 0 && vb >= 0) {
                r.kind = 2;
                r.featurePair = {xyz, {0, static_cast<u32>(va)}, {0, static_cast<u32>(vb)}, true};
            } else if (va >= 0 && eb) {
                r.kind = 2;
                r.featurePair = {xyz, {0, static_cast<u32>(va)}, {1, eb->id}, true};
            } else if (vb >= 0 && ea) {
                r.kind = 2;
                r.featurePair = {xyz, {1, ea->id}, {0, static_cast<u32>(vb)}, true};
            } else if (ea && eb) {
                r.kind = 2;
                r.featurePair = {xyz, {1, ea->id}, {1, eb->id}, true};
            } else if (etFp && etFp->valid) {
                r.kind = 2;
                r.featurePair = *etFp;
            } else if (et && et->hitOwner == 1 && ea) {
                r.kind = 2;
                r.featurePair = {xyz, {1, ea->id}, {2, et->id}, true};
            } else if (et && et->hitOwner == 0 && eb) {
                r.kind = 2;
                r.featurePair = {xyz, {2, et->id}, {1, eb->id}, true};
            } else if (va >= 0) {
                r.kind = 0;
                r.sourceVertex = static_cast<u32>(va);
            } else if (vb >= 0) {
                r.kind = 1;
                r.sourceVertex = static_cast<u32>(vb);
            } else if (et) {
                r.kind = 3;
                r.approxPosition = xyz;
            } else {
                return -1;
            }
            const u32 id = static_cast<u32>(out.vertices.size());
            out.vertices.push_back(r);
            emitCache[ni] = static_cast<i32>(id);
            for (const auto& [e, t] : on2) {
                if ((e->owner == 0 || e->owner == 1) && t > 1e-9 && t < 1.0 - 1e-9) {
                    const SplitKey sk{e->owner, e->id, id};
                    if (splitSeen.insert(sk).second) {
                        out.edgeSplits.push_back({e->owner, e->id, id});
                    }
                }
            }
            return static_cast<i32>(id);
        };

        std::vector<std::array<u32, 3>> selected;
        for (const auto& t : tr.tris) {
            const Pt2 c{
                (nodes[t[0]].x + nodes[t[1]].x + nodes[t[2]].x) / 3.0,
                (nodes[t[0]].y + nodes[t[1]].y + nodes[t[2]].y) / 3.0
            };
            const bool a = insideA(c), b = insideB(c);
            bool keep = false, flip = false;
            if (a && !b && hasTransB) {
                const auto p3 = unprojPlane(F, c);
                const bool inB3D = classifyPoint(B, p3[0], p3[1], p3[2]).label == 1;
                keep = (op == Op::Intersection) ? inB3D : !inB3D;
            } else if (!a && b && hasTransA) {
                const auto p3 = unprojPlane(F, c);
                const bool inA3D = classifyPoint(A, p3[0], p3[1], p3[2]).label == 1;
                if (op == Op::Union) { keep = !inA3D; flip = !G.orient; }
                else if (op == Op::Difference) { keep = inA3D; flip = G.orient; }
                else { keep = inA3D; flip = !G.orient; }
            } else {
                if (G.orient) keep = boolOcc(op, a, b);
                else if (op == Op::Union) { keep = (a != b); flip = (b && !a); }
                else if (op == Op::Difference) keep = a;
                else keep = false;
            }
            if (!keep) continue;
            const i32 ia = emitVertex(t[0]), ib = emitVertex(t[1]), ic = emitVertex(t[2]);
            if (ia < 0 || ib < 0 || ic < 0) return false;
            selected.push_back(t);
            out.triCandidateGroup.push_back(candGrpId);
            if (flip) {
                out.indices.push_back(static_cast<u32>(ia));
                out.indices.push_back(static_cast<u32>(ic));
                out.indices.push_back(static_cast<u32>(ib));
            } else {
                out.indices.push_back(static_cast<u32>(ia));
                out.indices.push_back(static_cast<u32>(ib));
                out.indices.push_back(static_cast<u32>(ic));
            }
        }

        struct IncEntry { u32 n = 0; u32 a = 0; u32 b = 0; };
        std::unordered_map<u64, IncEntry> inc;
        for (const auto& t : selected) {
            const std::pair<u32, u32> es[3] = {{t[0], t[1]}, {t[1], t[2]}, {t[2], t[0]}};
            for (const auto& e : es) {
                auto& q = inc[packUndirected(e.first, e.second)];
                if (q.n == 0) { q.a = e.first; q.b = e.second; }
                ++q.n;
            }
        }
        const f64 tol2 = scale * scale * 1e-18;
        for (const auto& [k, q] : inc) {
            if (q.n != 1) continue;
            const Pt2 a{nodes[q.a].x, nodes[q.a].y};
            const Pt2 b{nodes[q.b].x, nodes[q.b].y};
            bool onB = false;
            for (const auto& e : edges) {
                if (e.owner == 0) continue;
                const SegDist da = segD2(a, e.p, e.q);
                const SegDist db = segD2(b, e.p, e.q);
                if (da.d <= tol2 && db.d <= tol2) {
                    onB = true;
                    break;
                }
            }
            if (onB) {
                const i32 ia = emitVertex(q.a), ib = emitVertex(q.b);
                if (ia >= 0 && ib >= 0 && ia != ib) {
                    out.seamAtoms.push_back({static_cast<u32>(ia), static_cast<u32>(ib)});
                }
            }
        }
    }
    sortUniqueU32(out.consumedFacesA);
    sortUniqueU32(out.consumedFacesB);
    return true;
}

bool resolveCoplanar2(const PreparedMesh& A, const PreparedMesh& B,
                      const PlanarCache& ca, const PlanarCache& cb,
                      Op op, const std::vector<CoplanarPair>& pairs,
                      const HitRecords* hits,
                      CoplanarOutput& out) {
    bool hasPiercing = false;
    if (hits && hits->count && !pairs.empty()) {
        std::unordered_set<u32> consA, consB;
        for (const auto& pair : pairs) {
            for (u32 f : ca.patches[pair.patchA].faces) consA.insert(f);
            for (u32 f : cb.patches[pair.patchB].faces) consB.insert(f);
        }
        for (u32 i = 0; i < hits->count; ++i) {
            const u32 fa = A.triFace[hits->triA[i]];
            const u32 fb = B.triFace[hits->triB[i]];
            if ((consA.contains(fa) && !consB.contains(fb)) || (consB.contains(fb) && !consA.contains(fa))) {
                hasPiercing = true;
                break;
            }
        }
    }

    bool hasFirstMaterial = false;
    u32 firstMaterial = 0;
    bool splitMaterials = false;
    if (!hasPiercing && (!A.faceMaterial.empty() || !B.faceMaterial.empty())) {
        std::unordered_set<u32> seenA, seenB;
        for (const auto& pair : pairs) {
            if (seenA.insert(pair.patchA).second) {
                for (u32 f : ca.patches[pair.patchA].faces) {
                    const u32 m = f < A.faceMaterial.size() ? A.faceMaterial[f] : 0u;
                    if (!hasFirstMaterial) { hasFirstMaterial = true; firstMaterial = m; }
                    else if (m != firstMaterial) { splitMaterials = true; break; }
                }
                if (splitMaterials) break;
            }
            if (seenB.insert(pair.patchB).second) {
                for (u32 f : cb.patches[pair.patchB].faces) {
                    const u32 m = f < B.faceMaterial.size() ? B.faceMaterial[f] : 0u;
                    if (!hasFirstMaterial) { hasFirstMaterial = true; firstMaterial = m; }
                    else if (m != firstMaterial) { splitMaterials = true; break; }
                }
                if (splitMaterials) break;
            }
        }
    }

    if (hasPiercing || splitMaterials) {
        if (resolveCoplanarGeneric(A, B, ca, cb, op, pairs, hits, out)) {
            std::vector<f64> dp;
            std::vector<u32> di;
            if (buildCoplanarDisplaySeam(A, B, ca, cb, op, pairs, dp, di)) {
                out.displaySeamPositions = std::move(dp);
                out.displaySeamIndices = std::move(di);
            }
            return true;
        }
    }
    if (resolveCoplanarFast(A, B, ca, cb, op, pairs, out)) return true;
    if (resolveCoplanarGeneric(A, B, ca, cb, op, pairs, hits, out)) {
        std::vector<f64> dp;
        std::vector<u32> di;
        if (buildCoplanarDisplaySeam(A, B, ca, cb, op, pairs, dp, di)) {
            out.displaySeamPositions = std::move(dp);
            out.displaySeamIndices = std::move(di);
        }
        return true;
    }
    return false;
}

// ============================================================================
// Canonicalize & Split
// ============================================================================

inline u32 mix322(u32 x) {
    x ^= x >> 16;
    x *= 2146121005u;
    x ^= x >> 15;
    x *= 2221713035u;
    x ^= x >> 16;
    return x;
}

inline u32 hashFeature(u8 ka, u32 ia, u8 kb, u32 ib) {
    return mix322((ia * 2654435761u) ^ (ib * 2246822507u) ^
                  (static_cast<u32>(ka + 1u) * 3266489909u) ^
                  (static_cast<u32>(kb + 1u) * 668265263u));
}

std::vector<u32> buildEdgeVertices(const PreparedMesh& M) {
    std::vector<u32> ev(static_cast<size_t>(M.edgeCount) * 2, kU32Max);
    for (u32 t = 0; t < M.triCount(); ++t) {
        const size_t o = static_cast<size_t>(t) * 3;
        for (int e = 0; e < 3; ++e) {
            const u32 id = M.triE[o + e];
            if (ev[static_cast<size_t>(id) * 2] == kU32Max) {
                ev[static_cast<size_t>(id) * 2] = M.triV[o + e];
                ev[static_cast<size_t>(id) * 2 + 1] = M.triV[o + (e + 1) % 3];
            }
        }
    }
    return ev;
}

struct DSU {
    std::vector<u32> p;

    explicit DSU(size_t n) : p(n) {
        std::iota(p.begin(), p.end(), 0u);
    }

    u32 add() {
        const u32 id = static_cast<u32>(p.size());
        p.push_back(id);
        return id;
    }

    u32 find(u32 x) {
        while (p[x] != x) {
            p[x] = p[p[x]];
            x = p[x];
        }
        return x;
    }

    void unite(u32 a, u32 b) {
        a = find(a);
        b = find(b);
        if (a != b) {
            if (a > b) std::swap(a, b);
            p[b] = a;
        }
    }
};

struct FeatureMap {
    u32 mask = 0;
    std::vector<u8> used;
    std::vector<u8> ka;
    std::vector<u8> kb;
    std::vector<u32> ia;
    std::vector<u32> ib;
    std::vector<u32> val;

    explicit FeatureMap(size_t n) {
        const u32 c = nextPow2(std::max<size_t>(16, n * 2));
        mask = c - 1u;
        used.assign(c, 0);
        ka.resize(c);
        kb.resize(c);
        ia.resize(c);
        ib.resize(c);
        val.resize(c);
    }

    u32 get(u8 aK, u32 aI, u8 bK, u32 bI) const {
        u32 s = hashFeature(aK, aI, bK, bI) & mask;
        while (used[s]) {
            if (ka[s] == aK && kb[s] == bK && ia[s] == aI && ib[s] == bI) return val[s];
            s = (s + 1u) & mask;
        }
        return kU32Max;
    }

    void put(u8 aK, u32 aI, u8 bK, u32 bI, u32 v) {
        u32 s = hashFeature(aK, aI, bK, bI) & mask;
        while (used[s] && !(ka[s] == aK && kb[s] == bK && ia[s] == aI && ib[s] == bI)) {
            s = (s + 1u) & mask;
        }
        used[s] = 1;
        ka[s] = aK;
        kb[s] = bK;
        ia[s] = aI;
        ib[s] = bI;
        val[s] = v;
    }
};

struct EdgeFaces {
    std::vector<u32> off;
    std::vector<u32> faces;
};

EdgeFaces buildEdgeFaces(const PreparedMesh& M) {
    EdgeFaces out{};
    out.off.assign(static_cast<size_t>(M.edgeCount) + 1u, 0u);
    for (u32 t = 0; t < M.triCount(); ++t) {
        const size_t o = static_cast<size_t>(t) * 3u;
        for (int e = 0; e < 3; ++e) {
            const u32 eid = M.triE[o + e];
            if (eid < M.edgeCount) ++out.off[static_cast<size_t>(eid) + 1u];
        }
    }
    for (u32 eid = 0; eid < M.edgeCount; ++eid) {
        out.off[static_cast<size_t>(eid) + 1u] += out.off[eid];
    }
    std::vector<u32> cur(out.off.begin(), out.off.begin() + M.edgeCount);
    out.faces.resize(out.off[M.edgeCount]);
    for (u32 t = 0; t < M.triCount(); ++t) {
        const size_t o = static_cast<size_t>(t) * 3u;
        const u32 f = M.triFace[t];
        for (int e = 0; e < 3; ++e) {
            const u32 eid = M.triE[o + e];
            if (eid < M.edgeCount) out.faces[cur[eid]++] = f;
        }
    }
    return out;
}

bool refineEdgeFace(const PreparedMesh& edgeM, const std::vector<u32>& ev, u32 eid,
                    const PreparedMesh& faceM, u32 tid, std::array<f64, 3>& out) {
    const size_t k = static_cast<size_t>(eid) * 2;
    if (k + 1 >= ev.size()) return false;
    const u32 va = ev[k], vb = ev[k + 1];
    if (va == kU32Max || vb == kU32Max) return false;
    const size_t a = static_cast<size_t>(va) * 3, b = static_cast<size_t>(vb) * 3;
    const size_t to = static_cast<size_t>(tid) * 3;
    const auto& tv = faceM.triV;
    if (to + 2 >= tv.size()) return false;
    const size_t ia = static_cast<size_t>(tv[to]) * 3;
    const size_t ib = static_cast<size_t>(tv[to + 1]) * 3;
    const size_t ic = static_cast<size_t>(tv[to + 2]) * 3;
    const auto& p = faceM.pos;
    const f64 ex = p[ib] - p[ia], ey = p[ib + 1] - p[ia + 1], ez = p[ib + 2] - p[ia + 2];
    const f64 fx = p[ic] - p[ia], fy = p[ic + 1] - p[ia + 1], fz = p[ic + 2] - p[ia + 2];
    const f64 nx = ey * fz - ez * fy, ny = ez * fx - ex * fz, nz = ex * fy - ey * fx;
    const f64 dx = edgeM.pos[b] - edgeM.pos[a];
    const f64 dy = edgeM.pos[b + 1] - edgeM.pos[a + 1];
    const f64 dz = edgeM.pos[b + 2] - edgeM.pos[a + 2];
    const f64 den = nx * dx + ny * dy + nz * dz;
    const f64 n2 = nx * nx + ny * ny + nz * nz;
    if (n2 <= 1e-28 || std::abs(den) < 1e-20 * std::sqrt(n2 * std::max(1e-30, dx * dx + dy * dy + dz * dz))) {
        return false;
    }
    const f64 t = (nx * (p[ia] - edgeM.pos[a]) + ny * (p[ia + 1] - edgeM.pos[a + 1]) + nz * (p[ia + 2] - edgeM.pos[a + 2])) / den;
    if (t < -1e-8 || t > 1.0 + 1e-8) return false;
    out = {edgeM.pos[a] + dx * t, edgeM.pos[a + 1] + dy * t, edgeM.pos[a + 2] + dz * t};
    return true;
}

bool refineEdgeEdge(const PreparedMesh& A, const std::vector<u32>& evA, u32 ea,
                    const PreparedMesh& B, const std::vector<u32>& evB, u32 eb,
                    std::array<f64, 3>& out) {
    const size_t ka = static_cast<size_t>(ea) * 2, kb = static_cast<size_t>(eb) * 2;
    if (ka + 1 >= evA.size() || kb + 1 >= evB.size()) return false;
    const u32 ai0 = evA[ka], ai1 = evA[ka + 1], bi0 = evB[kb], bi1 = evB[kb + 1];
    if (ai0 == kU32Max || ai1 == kU32Max || bi0 == kU32Max || bi1 == kU32Max) return false;
    const size_t a0 = static_cast<size_t>(ai0) * 3, a1 = static_cast<size_t>(ai1) * 3;
    const size_t b0 = static_cast<size_t>(bi0) * 3, b1 = static_cast<size_t>(bi1) * 3;
    const f64 ux = A.pos[a1] - A.pos[a0], uy = A.pos[a1 + 1] - A.pos[a0 + 1], uz = A.pos[a1 + 2] - A.pos[a0 + 2];
    const f64 vx = B.pos[b1] - B.pos[b0], vy = B.pos[b1 + 1] - B.pos[b0 + 1], vz = B.pos[b1 + 2] - B.pos[b0 + 2];
    const f64 wx = A.pos[a0] - B.pos[b0], wy = A.pos[a0 + 1] - B.pos[b0 + 1], wz = A.pos[a0 + 2] - B.pos[b0 + 2];
    const f64 aa = ux * ux + uy * uy + uz * uz;
    const f64 bb = ux * vx + uy * vy + uz * vz;
    const f64 cc = vx * vx + vy * vy + vz * vz;
    const f64 dd = ux * wx + uy * wy + uz * wz;
    const f64 ee = vx * wx + vy * wy + vz * wz;
    const f64 den = aa * cc - bb * bb;
    if (aa < 1e-28 || cc < 1e-28 || std::abs(den) < 1e-24 * std::max(1.0, aa * cc)) return false;
    const f64 s = (bb * ee - cc * dd) / den;
    const f64 t = (aa * ee - bb * dd) / den;
    if (s < -1e-6 || s > 1.0 + 1e-6 || t < -1e-6 || t > 1.0 + 1e-6) return false;
    const f64 pax = A.pos[a0] + ux * s, pay = A.pos[a0 + 1] + uy * s, paz = A.pos[a0 + 2] + uz * s;
    const f64 pbx = B.pos[b0] + vx * t, pby = B.pos[b0 + 1] + vy * t, pbz = B.pos[b0 + 2] + vz * t;
    const f64 scale = 1.0 + std::sqrt(aa) + std::sqrt(cc);
    if (std::hypot(pax - pbx, pay - pby, paz - pbz) > 5e-8 * scale) return false;
    out = {(pax + pbx) * 0.5, (pay + pby) * 0.5, (paz + pbz) * 0.5};
    return true;
}

struct FaceFrame3D {
    f64 ox = 0, oy = 0, oz = 0;
    f64 ux = 0, uy = 0, uz = 0;
    f64 vx = 0, vy = 0, vz = 0;
};

FaceFrame3D makeFaceFrame(const PreparedMesh& M, u32 fi) {
    const size_t o = static_cast<size_t>(fi) * 3;
    const auto& tv = M.triV;
    const auto& p = M.pos;
    const size_t a = static_cast<size_t>(tv[o]) * 3;
    const size_t b = static_cast<size_t>(tv[o + 1]) * 3;
    const size_t c = static_cast<size_t>(tv[o + 2]) * 3;
    const f64 ox = p[a], oy = p[a + 1], oz = p[a + 2];
    const f64 ux0 = p[b] - ox, uy0 = p[b + 1] - oy, uz0 = p[b + 2] - oz;
    const f64 ul = std::hypot(ux0, uy0, uz0);
    const f64 ux = ul > 0.0 ? ux0 / ul : 1.0;
    const f64 uy = ul > 0.0 ? uy0 / ul : 0.0;
    const f64 uz = ul > 0.0 ? uz0 / ul : 0.0;
    const f64 bx = p[c] - ox, by = p[c + 1] - oy, bz = p[c + 2] - oz;
    const f64 nx0 = uy0 * bz - uz0 * by, ny0 = uz0 * bx - ux0 * bz, nz0 = ux0 * by - uy0 * bx;
    const f64 nl = std::hypot(nx0, ny0, nz0);
    const f64 nx = nl > 0.0 ? nx0 / nl : 1.0;
    const f64 ny = nl > 0.0 ? ny0 / nl : 0.0;
    const f64 nz = nl > 0.0 ? nz0 / nl : 0.0;
    return {ox, oy, oz, ux, uy, uz, ny * uz - nz * uy, nz * ux - nx * uz, nx * uy - ny * ux};
}

inline Pt2 projectPool(const std::vector<f64>& pool, u32 h, const FaceFrame3D& F) {
    const size_t o = static_cast<size_t>(h) * 3;
    const f64 dx = pool[o] - F.ox, dy = pool[o + 1] - F.oy, dz = pool[o + 2] - F.oz;
    return {dx * F.ux + dy * F.uy + dz * F.uz, dx * F.vx + dy * F.vy + dz * F.vz};
}

struct SplitPiece {
    u32 v[3]{};
    u32 face = 0;
    u8 operand = 0;
};

struct SplitStats {
    u32 hitRecords = 0;
    u32 canonicalVertices = 0;
    u32 atomicSegments = 0;
    u32 cutFaces = 0;
    u32 genericFaces = 0;
    u32 bandPieces = 0;
    u32 crossingSeamVertices = 0;
    bool ambiguous = false;
    f64 canonicalizeMs = 0.0;
    f64 splitMs = 0.0;
};

bool splitFace(const PreparedMesh& M, u8 operand, u32 fi,
               const std::vector<std::pair<u32, u32>>& cuts,
               const std::unordered_map<u32, std::vector<u32>>& edgeSplits,
               const std::vector<f64>& pool, DSU& dsu, u32 sourceOffset,
               SplitStats& stats, std::vector<SplitPiece>& pieces) {
    const size_t o = static_cast<size_t>(fi) * 3;
    const u32 f[3] = {M.triV[o], M.triV[o + 1], M.triV[o + 2]};
    const u32 cornerRoot[3] = {
        dsu.find(sourceOffset + f[0]),
        dsu.find(sourceOffset + f[1]),
        dsu.find(sourceOffset + f[2]),
    };

    std::vector<u32> handles;
    std::vector<u8> inCut;
    std::vector<int> onEdge;
    std::vector<f64> edgeT;
    handles.reserve(3 + cuts.size() * 2 + 4);
    inCut.reserve(3 + cuts.size() * 2 + 4);
    onEdge.reserve(3 + cuts.size() * 2 + 4);
    edgeT.reserve(3 + cuts.size() * 2 + 4);

    for (int i = 0; i < 3; ++i) {
        handles.push_back(sourceOffset + f[i]);
        inCut.push_back(0u);
        onEdge.push_back(-1);
        edgeT.push_back(0.0);
    }

    auto addh = [&](u32 h) -> u32 {
        const u32 hr = dsu.find(h);
        for (u32 k = 0; k < 3u; ++k) {
            if (hr == cornerRoot[k]) return k;
        }
        for (size_t i = 3; i < handles.size(); ++i) {
            if (handles[i] == hr) return static_cast<u32>(i);
        }
        const u32 idx = static_cast<u32>(handles.size());
        handles.push_back(hr);
        inCut.push_back(0u);
        onEdge.push_back(-1);
        edgeT.push_back(0.0);
        return idx;
    };

    for (const auto& s : cuts) {
        const u32 a = addh(s.first);
        const u32 b = addh(s.second);
        if (a != b) {
            inCut[a] = 1u;
            inCut[b] = 1u;
        }
    }

    for (int e = 0; e < 3; ++e) {
        const u32 eid = M.triE[o + e];
        auto it = edgeSplits.find(eid);
        if (it == edgeSplits.end() || it->second.empty()) continue;
        const size_t ao = static_cast<size_t>(cornerRoot[e]) * 3u;
        const size_t bo = static_cast<size_t>(cornerRoot[(e + 1) % 3]) * 3u;
        const f64 dx = pool[bo] - pool[ao];
        const f64 dy = pool[bo + 1u] - pool[ao + 1u];
        const f64 dz = pool[bo + 2u] - pool[ao + 2u];
        const f64 lenSq = dx * dx + dy * dy + dz * dz;
        if (lenSq <= 1e-30) continue;
        for (u32 hRaw : it->second) {
            const u32 li = addh(hRaw);
            if (li < 3u) continue;
            const size_t ho = static_cast<size_t>(handles[li]) * 3u;
            f64 t = ((pool[ho] - pool[ao]) * dx +
                     (pool[ho + 1u] - pool[ao + 1u]) * dy +
                     (pool[ho + 2u] - pool[ao + 2u]) * dz) / lenSq;
            t = std::clamp(t, 1e-10, 1.0 - 1e-10);
            if (onEdge[li] < 0) {
                onEdge[li] = e;
                edgeT[li] = t;
            }
        }
    }

    if (handles.size() == 3u && cuts.empty()) {
        pieces.push_back({{sourceOffset + f[0], sourceOffset + f[1], sourceOffset + f[2]}, fi, operand});
        return true;
    }

    const FaceFrame3D F = makeFaceFrame(M, fi);
    std::vector<Pt2> lp(handles.size());
    for (size_t i = 0; i < handles.size(); ++i) lp[i] = projectPool(pool, handles[i], F);
    const f64 localScale = std::max({
        std::hypot(lp[0].x, lp[0].y),
        std::hypot(lp[1].x, lp[1].y),
        std::hypot(lp[2].x, lp[2].y),
        1e-30
    });
    for (auto& pt : lp) {
        pt.x /= localScale;
        pt.y /= localScale;
    }

    // Place explicit edge-split handles exactly on their parent edge; never snap interior handles onto edges.
    for (size_t i = 3; i < lp.size(); ++i) {
        if (onEdge[i] >= 0) {
            const int e = onEdge[i];
            const Pt2 a = lp[e], b = lp[(e + 1) % 3];
            lp[i] = {a.x + edgeT[i] * (b.x - a.x), a.y + edgeT[i] * (b.y - a.y)};
        } else {
            for (int e = 0; e < 3; ++e) {
                const Pt2 a = lp[e], b = lp[(e + 1) % 3];
                const f64 dx = b.x - a.x, dy = b.y - a.y;
                const f64 elen = std::hypot(dx, dy);
                if (elen <= 1e-30) continue;
                const f64 signedDist = (dx * (lp[i].y - a.y) - dy * (lp[i].x - a.x)) / elen;
                if (signedDist < 1e-12 && signedDist > -1e-6) {
                    const f64 shift = 1e-11 - signedDist;
                    lp[i].x += (-dy / elen) * shift;
                    lp[i].y += (dx / elen) * shift;
                }
            }
        }
    }

    bool allHandlesInCut = true;
    for (size_t i = 3; i < handles.size(); ++i) {
        if (!inCut[i]) { allHandlesInCut = false; break; }
    }
    if (!cuts.empty() && cuts.size() <= 4 && handles.size() <= 11 && allHandlesInCut) {
        SplitPrepInput input{};
        input.n = static_cast<int>(handles.size());
        input.K = static_cast<int>(cuts.size());
        for (size_t i = 0; i < handles.size(); ++i) {
            const bool isCorner = i < 3u;
            const bool isBoundary = isCorner || (onEdge[i] >= 0);
            const f64 s = isCorner ? static_cast<f64>(i) : (onEdge[i] >= 0 ? (static_cast<f64>(onEdge[i]) + edgeT[i]) : 0.0);
            input.node[i] = {lp[i].x, lp[i].y, isBoundary, s};
        }
        bool prep = true;
        for (size_t k = 0; k < cuts.size(); ++k) {
            const u32 a = addh(cuts[k].first);
            const u32 b = addh(cuts[k].second);
            if (a == b) { prep = false; break; }
            input.seg[k] = {static_cast<int>(a), static_cast<int>(b)};
        }
        if (prep) {
            std::vector<std::array<int, 3>> fastTris;
            const bool ok = (input.K == 2) ? splitPreparedK2(input, fastTris) : splitPrepared(input, fastTris);
            if (ok) {
                for (const auto& t : fastTris) {
                    pieces.push_back({{handles[t[0]], handles[t[1]], handles[t[2]]}, fi, operand});
                }
                return true;
            }
        }
    }

    ++stats.genericFaces;
    std::vector<u32> outer;
    outer.reserve(handles.size());
    for (int e = 0; e < 3; ++e) {
        std::vector<std::pair<f64, u32>> mid;
        for (u32 li = 3u; li < static_cast<u32>(handles.size()); ++li) {
            if (onEdge[li] == e) mid.push_back({edgeT[li], li});
        }
        std::stable_sort(mid.begin(), mid.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        outer.push_back(static_cast<u32>(e));
        for (const auto& q : mid) outer.push_back(q.second);
    }

    std::vector<u32> seg;
    std::unordered_set<u64> seen;
    for (const auto& s : cuts) {
        const u32 a = addh(s.first), b = addh(s.second);
        if (a != b && seen.insert(packUndirected(a, b)).second) {
            seg.push_back(a);
            seg.push_back(b);
        }
    }
    std::vector<f64> xy(lp.size() * 2);
    for (size_t i = 0; i < lp.size(); ++i) {
        xy[i * 2] = lp[i].x;
        xy[i * 2 + 1] = lp[i].y;
    }
    const PslgResult r = triangulatePSLGCore(xy, outer, seg);
    if (!r.ok) return false;
    for (const auto& t : r.tris) {
        pieces.push_back({{handles[t[0]], handles[t[1]], handles[t[2]]}, fi, operand});
    }
    return true;
}

struct CpOutTri {
    u32 v[3]{};
    u32 candGroup = kU32Max;
};

struct TopoResult {
    bool ok = false;
    SplitStats stats{};
    std::vector<f64> pool;
    std::vector<SplitPiece> piecesA;
    std::vector<SplitPiece> piecesB;
    std::vector<CpOutTri> cpOut;
    std::vector<u64> seamKeys;
    std::vector<u32> seamAtoms;
    std::vector<u32> nonCoplanarSeamAtoms;
    std::vector<u8> hitA;
    std::vector<u8> hitB;
    DSU dsu{0};
};

TopoResult canonicalizeAndSplit(const PreparedMesh& A, const PreparedMesh& B,
                                const HitRecords& hits,
                                const CoplanarOutput* cp) {
    const f64 t0 = nowMs();
    TopoResult res{};
    const u32 nA = A.vertexCount(), nB = B.vertexCount(), offB = nA;
    const u32 cpN = cp ? static_cast<u32>(cp->vertices.size()) : 0u;
    const size_t cap = static_cast<size_t>(nA) + nB + static_cast<size_t>(hits.count) * 8 + cpN + 32;

    res.pool.reserve(cap * 3);
    res.pool.insert(res.pool.end(), A.pos.begin(), A.pos.end());
    res.pool.insert(res.pool.end(), B.pos.begin(), B.pos.end());
    res.dsu = DSU(static_cast<size_t>(nA) + nB);
    res.dsu.p.reserve(cap);

    const auto evA = buildEdgeVertices(A);
    const auto evB = buildEdgeVertices(B);
    res.stats.hitRecords = hits.count;

    const u32 epCount = hits.count * 2;
    for (u32 e = 0; e < epCount; ++e) {
        if (hits.kindA[e] == 0 && hits.kindB[e] == 0 && hits.idA[e] < nA && hits.idB[e] < nB) {
            res.dsu.unite(hits.idA[e], offB + hits.idB[e]);
        }
    }
    if (cp) {
        for (const auto& v : cp->vertices) {
            if (v.kind == 2 && v.featurePair.valid &&
                v.featurePair.featureA.kind == 0 && v.featurePair.featureB.kind == 0 &&
                v.featurePair.featureA.id < nA && v.featurePair.featureB.id < nB) {
                res.dsu.unite(v.featurePair.featureA.id, offB + v.featurePair.featureB.id);
            }
        }
    }

    FeatureMap canon(static_cast<size_t>(epCount) + cpN + 16);
    std::vector<std::vector<std::pair<u32, u32>>> cutsA(A.faceCount), cutsB(B.faceCount);
    std::unordered_map<u32, std::vector<u32>> edgeSplitsA, edgeSplitsB;
    res.hitA.assign(A.faceCount, 0);
    res.hitB.assign(B.faceCount, 0);
    std::vector<u8> consA(A.faceCount, 0), consB(B.faceCount, 0);

    const Bounds3 ab = computeBoundsD(A.pos);
    const Bounds3 bb = computeBoundsD(B.pos);
    const f64 seamTolerance = std::max({
        ab.maxx - ab.minx, ab.maxy - ab.miny, ab.maxz - ab.minz,
        bb.maxx - bb.minx, bb.maxy - bb.miny, bb.maxz - bb.minz,
        1e-12
    }) * 2e-8;
    std::unordered_map<Cell3Key, std::vector<u32>, Cell3KeyHash> seamBuckets;

    auto weldSeam = [&](u32 h) -> u32 {
        const f64 px = res.pool[static_cast<size_t>(h) * 3];
        const f64 py = res.pool[static_cast<size_t>(h) * 3 + 1];
        const f64 pz = res.pool[static_cast<size_t>(h) * 3 + 2];
        const i64 cx = static_cast<i64>(std::floor(px / seamTolerance));
        const i64 cy = static_cast<i64>(std::floor(py / seamTolerance));
        const i64 cz = static_cast<i64>(std::floor(pz / seamTolerance));
        for (i64 z = -1; z <= 1; ++z) {
            for (i64 y = -1; y <= 1; ++y) {
                for (i64 x = -1; x <= 1; ++x) {
                    auto it = seamBuckets.find({cx + x, cy + y, cz + z});
                    if (it == seamBuckets.end()) continue;
                    for (u32 q : it->second) {
                        const u32 root = res.dsu.find(q);
                        const size_t ro = static_cast<size_t>(root) * 3;
                        if (std::hypot(px - res.pool[ro], py - res.pool[ro + 1], pz - res.pool[ro + 2]) <= seamTolerance) {
                            res.dsu.unite(h, root);
                            return res.dsu.find(h);
                        }
                    }
                }
            }
        }
        seamBuckets[{cx, cy, cz}].push_back(h);
        return h;
    };

    auto getBy = [&](u8 ka, u32 ia, u8 kb, u32 ib, const std::array<f64, 3>& q) -> u32 {
        const u32 old = canon.get(ka, ia, kb, ib);
        if (old != kU32Max) return res.dsu.find(old);
        u32 h = kU32Max;
        if (ka == 0 && ia < nA) h = res.dsu.find(ia);
        else if (kb == 0 && ib < nB) h = res.dsu.find(offB + ib);
        if (h == kU32Max) {
            std::array<f64, 3> z{};
            bool okRef = false;
            if (ka == 1 && kb == 2) okRef = refineEdgeFace(A, evA, ia, B, ib, z);
            else if (ka == 2 && kb == 1) okRef = refineEdgeFace(B, evB, ib, A, ia, z);
            else if (ka == 1 && kb == 1) okRef = refineEdgeEdge(A, evA, ia, B, evB, ib, z);
            if (!okRef) {
                res.stats.ambiguous = true;
                z = q;
            }
            h = res.dsu.add();
            res.pool.push_back(z[0]);
            res.pool.push_back(z[1]);
            res.pool.push_back(z[2]);
            ++res.stats.canonicalVertices;
        }
        h = weldSeam(h);
        canon.put(ka, ia, kb, ib, h);
        return res.dsu.find(h);
    };

    auto getHit = [&](u32 e) -> u32 {
        const size_t po = static_cast<size_t>(e) * 3;
        return getBy(hits.kindA[e], hits.idA[e], hits.kindB[e], hits.idB[e],
                     {hits.pos[po], hits.pos[po + 1], hits.pos[po + 2]});
    };

    std::vector<u32> cpH(cpN, 0);
    std::vector<std::pair<u32, u32>> cpSeamPairs;
    if (cp) {
        for (u32 i = 0; i < cpN; ++i) {
            const auto& v = cp->vertices[i];
            if (v.kind == 0) {
                if (v.sourceVertex >= nA) { res.stats.ambiguous = true; continue; }
                cpH[i] = res.dsu.find(v.sourceVertex);
            } else if (v.kind == 1) {
                if (v.sourceVertex >= nB) { res.stats.ambiguous = true; continue; }
                cpH[i] = res.dsu.find(offB + v.sourceVertex);
            } else if (v.kind == 2) {
                if (!v.featurePair.valid) { res.stats.ambiguous = true; continue; }
                cpH[i] = getBy(v.featurePair.featureA.kind, v.featurePair.featureA.id,
                               v.featurePair.featureB.kind, v.featurePair.featureB.id,
                               v.featurePair.approxPosition);
                if (v.featurePair.featureA.kind == 1 && v.featurePair.featureA.id < A.edgeCount) {
                    edgeSplitsA[v.featurePair.featureA.id].push_back(cpH[i]);
                }
                if (v.featurePair.featureB.kind == 1 && v.featurePair.featureB.id < B.edgeCount) {
                    edgeSplitsB[v.featurePair.featureB.id].push_back(cpH[i]);
                }
            } else if (v.kind == 3) {
                const u32 h = res.dsu.add();
                res.pool.push_back(v.approxPosition[0]);
                res.pool.push_back(v.approxPosition[1]);
                res.pool.push_back(v.approxPosition[2]);
                cpH[i] = weldSeam(h);
            } else {
                res.stats.ambiguous = true;
            }
        }
        for (u32 f : cp->consumedFacesA) {
            if (f < A.faceCount) { consA[f] = 1; res.hitA[f] = 1; }
            else res.stats.ambiguous = true;
        }
        for (u32 f : cp->consumedFacesB) {
            if (f < B.faceCount) { consB[f] = 1; res.hitB[f] = 1; }
            else res.stats.ambiguous = true;
        }
        for (size_t i = 0; i + 2 < cp->indices.size(); i += 3) {
            const u32 a = cp->indices[i], b = cp->indices[i + 1], c = cp->indices[i + 2];
            if (a >= cpN || b >= cpN || c >= cpN) { res.stats.ambiguous = true; continue; }
            const u32 triIdx = static_cast<u32>(i / 3);
            const u32 cg = triIdx < cp->triCandidateGroup.size() ? cp->triCandidateGroup[triIdx] : kU32Max;
            res.cpOut.push_back({{res.dsu.find(cpH[a]), res.dsu.find(cpH[b]), res.dsu.find(cpH[c])}, cg});
        }
        for (const auto& z : cp->seamAtoms) {
            if (z.first >= cpN || z.second >= cpN) { res.stats.ambiguous = true; continue; }
            const u32 a = res.dsu.find(cpH[z.first]), b = res.dsu.find(cpH[z.second]);
            if (a != b) cpSeamPairs.push_back({a, b});
        }
    }

    for (u32 i = 0; i < hits.count; ++i) {
        const u32 fa = A.triFace[hits.triA[i]];
        const u32 fb = B.triFace[hits.triB[i]];
        if (consA[fa] && consB[fb]) continue;
        const u32 e0 = i * 2u, e1 = i * 2u + 1u;
        const u32 a = getHit(e0), b = getHit(e1);
        if (a != b) {
            if (!consA[fa]) {
                res.hitA[fa] = 1;
                cutsA[fa].push_back({a, b});
                if (hits.kindA[e0] == 1 && hits.idA[e0] < A.edgeCount) edgeSplitsA[hits.idA[e0]].push_back(a);
                if (hits.kindA[e1] == 1 && hits.idA[e1] < A.edgeCount) edgeSplitsA[hits.idA[e1]].push_back(b);
            }
            if (!consB[fb]) {
                res.hitB[fb] = 1;
                cutsB[fb].push_back({a, b});
                if (hits.kindB[e0] == 1 && hits.idB[e0] < B.edgeCount) edgeSplitsB[hits.idB[e0]].push_back(a);
                if (hits.kindB[e1] == 1 && hits.idB[e1] < B.edgeCount) edgeSplitsB[hits.idB[e1]].push_back(b);
            }
        }
    }

    auto dedupCuts = [&](std::vector<std::vector<std::pair<u32, u32>>>& all) {
        for (auto& fc : all) {
            if (fc.empty()) continue;
            std::unordered_map<u64, std::pair<u32, u32>> unique;
            std::vector<u64> orderKeys;
            for (const auto& pr : fc) {
                const u32 a = res.dsu.find(pr.first), b = res.dsu.find(pr.second);
                if (a == b) continue;
                const u64 k = packUndirected(a, b);
                auto it = unique.find(k);
                if (it == unique.end()) {
                    unique.emplace(k, std::pair<u32, u32>{a, b});
                    orderKeys.push_back(k);
                } else {
                    it->second = {a, b};
                }
            }
            fc.clear();
            fc.reserve(orderKeys.size());
            for (u64 k : orderKeys) fc.push_back(unique[k]);
        }
    };
    dedupCuts(cutsA);
    dedupCuts(cutsB);

    // Node crossing seam constraints once and propagate each split to both source faces.
    std::unordered_map<u64, std::vector<std::pair<f64, u32>>> sharedCuts;
    const f64 atomTol = std::max(1e-12, seamTolerance);
    u32 crossingCount = 0;

    auto findOrAddSeamPoint = [&](f64 px, f64 py, f64 pz) -> u32 {
        const i64 cx = static_cast<i64>(std::floor(px / seamTolerance));
        const i64 cy = static_cast<i64>(std::floor(py / seamTolerance));
        const i64 cz = static_cast<i64>(std::floor(pz / seamTolerance));
        for (i64 dz = -1; dz <= 1; ++dz) {
            for (i64 dy = -1; dy <= 1; ++dy) {
                for (i64 dx = -1; dx <= 1; ++dx) {
                    auto it = seamBuckets.find({cx + dx, cy + dy, cz + dz});
                    if (it == seamBuckets.end()) continue;
                    for (u32 q : it->second) {
                        const u32 root = res.dsu.find(q);
                        const size_t ro = static_cast<size_t>(root) * 3;
                        if (std::hypot(px - res.pool[ro], py - res.pool[ro + 1], pz - res.pool[ro + 2]) <= seamTolerance) {
                            return root;
                        }
                    }
                }
            }
        }
        const u32 h = res.dsu.add();
        res.pool.push_back(px);
        res.pool.push_back(py);
        res.pool.push_back(pz);
        seamBuckets[{cx, cy, cz}].push_back(h);
        ++crossingCount;
        return h;
    };

    auto scanCrossings = [&](const PreparedMesh& M, const std::vector<std::vector<std::pair<u32, u32>>>& all) {
        for (u32 fi = 0; fi < all.size(); ++fi) {
            const auto& cuts = all[fi];
            if (cuts.size() < 2) continue;
            const FaceFrame3D F = makeFaceFrame(M, fi);
            for (size_t i = 0; i < cuts.size(); ++i) {
                for (size_t j = i + 1; j < cuts.size(); ++j) {
                    const u32 a = cuts[i].first, b = cuts[i].second;
                    const u32 c = cuts[j].first, d = cuts[j].second;
                    if (a == c || a == d || b == c || b == d) continue;
                    const Pt2 P = projectPool(res.pool, a, F);
                    const Pt2 Q = projectPool(res.pool, b, F);
                    const Pt2 R = projectPool(res.pool, c, F);
                    const Pt2 S = projectPool(res.pool, d, F);
                    const f64 ux = Q.x - P.x, uy = Q.y - P.y;
                    const f64 vx = S.x - R.x, vy = S.y - R.y;
                    const f64 den = ux * vy - uy * vx;
                    if (std::abs(den) < std::numeric_limits<f64>::epsilon() * std::hypot(ux, uy) * std::hypot(vx, vy) * 16.0) continue;
                    const f64 t = ((R.x - P.x) * vy - (R.y - P.y) * vx) / den;
                    const f64 u = ((R.x - P.x) * uy - (R.y - P.y) * ux) / den;
                    if (t <= 1e-9 || t >= 1.0 - 1e-9 || u <= 1e-9 || u >= 1.0 - 1e-9) continue;
                    const u32 h = findOrAddSeamPoint(
                        res.pool[static_cast<size_t>(a) * 3] + t * (res.pool[static_cast<size_t>(b) * 3] - res.pool[static_cast<size_t>(a) * 3]),
                        res.pool[static_cast<size_t>(a) * 3 + 1] + t * (res.pool[static_cast<size_t>(b) * 3 + 1] - res.pool[static_cast<size_t>(a) * 3 + 1]),
                        res.pool[static_cast<size_t>(a) * 3 + 2] + t * (res.pool[static_cast<size_t>(b) * 3 + 2] - res.pool[static_cast<size_t>(a) * 3 + 2]));
                    if (h == kU32Max) continue;
                    const std::tuple<u32, u32, f64> pairs2[2] = {{a, b, t}, {c, d, u}};
                    for (const auto& [x, y, w] : pairs2) {
                        auto& list = sharedCuts[packUndirected(x, y)];
                        bool exists = false;
                        for (const auto& item : list) if (item.second == h) { exists = true; break; }
                        if (!exists) list.push_back({x < y ? w : 1.0 - w, h});
                    }
                }
            }
        }
    };
    scanCrossings(A, cutsA);
    scanCrossings(B, cutsB);

    if (!sharedCuts.empty()) {
        auto applyShared = [&](std::vector<std::vector<std::pair<u32, u32>>>& all) {
            for (auto& fc : all) {
                if (fc.empty()) continue;
                std::vector<std::pair<u32, u32>> nextFc;
                nextFc.reserve(fc.size());
                for (const auto& [a, b] : fc) {
                    auto it = sharedCuts.find(packUndirected(a, b));
                    if (it == sharedCuts.end()) {
                        nextFc.push_back({a, b});
                    } else {
                        std::vector<std::pair<f64, u32>> pts;
                        pts.reserve(it->second.size() + 2);
                        pts.push_back({0.0, std::min(a, b)});
                        pts.insert(pts.end(), it->second.begin(), it->second.end());
                        pts.push_back({1.0, std::max(a, b)});
                        std::stable_sort(pts.begin(), pts.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
                        for (size_t i = 1; i < pts.size(); ++i) {
                            nextFc.push_back({pts[i - 1].second, pts[i].second});
                        }
                    }
                }
                fc = std::move(nextFc);
            }
        };
        applyShared(cutsA);
        applyShared(cutsB);
    }
    res.stats.crossingSeamVertices = crossingCount;

    auto atom = [&](std::vector<std::vector<std::pair<u32, u32>>>& all) {
        for (auto& fc : all) {
            if (fc.empty()) continue;
            std::vector<u32> ids;
            ids.reserve(fc.size() * 2);
            for (const auto& s : fc) {
                ids.push_back(res.dsu.find(s.first));
                ids.push_back(res.dsu.find(s.second));
            }
            sortUniqueU32(ids);
            std::vector<std::pair<u32, u32>> outCuts;
            std::unordered_set<u64> seen;
            for (const auto& s0 : fc) {
                const u32 sa = res.dsu.find(s0.first), sb = res.dsu.find(s0.second);
                const size_t ao = static_cast<size_t>(sa) * 3, bo = static_cast<size_t>(sb) * 3;
                const f64 dx = res.pool[bo] - res.pool[ao];
                const f64 dy = res.pool[bo + 1] - res.pool[ao + 1];
                const f64 dz = res.pool[bo + 2] - res.pool[ao + 2];
                const f64 L = dx * dx + dy * dy + dz * dz;
                if (L < 1e-28) {
                    res.stats.ambiguous = true;
                    continue;
                }
                std::vector<std::pair<f64, u32>> cut;
                cut.push_back({0.0, sa});
                cut.push_back({1.0, sb});
                for (u32 id : ids) {
                    if (id == sa || id == sb) continue;
                    const size_t io = static_cast<size_t>(id) * 3;
                    const f64 t = ((res.pool[io] - res.pool[ao]) * dx +
                                   (res.pool[io + 1] - res.pool[ao + 1]) * dy +
                                   (res.pool[io + 2] - res.pool[ao + 2]) * dz) / L;
                    if (t > 1e-10 && t < 1.0 - 1e-10) {
                        const f64 qx = res.pool[ao] + dx * t;
                        const f64 qy = res.pool[ao + 1] + dy * t;
                        const f64 qz = res.pool[ao + 2] + dz * t;
                        if (std::hypot(res.pool[io] - qx, res.pool[io + 1] - qy, res.pool[io + 2] - qz) < atomTol) {
                            cut.push_back({t, id});
                        }
                    }
                }
                std::stable_sort(cut.begin(), cut.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                for (size_t i = 1; i < cut.size(); ++i) {
                    const u32 x = cut[i - 1].second, y = cut[i].second;
                    if (x == y) continue;
                    const u64 k = packUndirected(x, y);
                    if (seen.insert(k).second) {
                        outCuts.push_back({x, y});
                        ++res.stats.atomicSegments;
                    }
                }
            }
            fc = std::move(outCuts);
        }
    };
    atom(cutsA);
    atom(cutsB);

    if (cp && !cp->edgeSplits.empty()) {
        for (const auto& s : cp->edgeSplits) {
            if (s.vertex >= cpN) { res.stats.ambiguous = true; continue; }
            const PreparedMesh& M = s.operand ? B : A;
            auto& edgeSplits = s.operand ? edgeSplitsB : edgeSplitsA;
            if (s.sourceEdge >= M.edgeCount) { res.stats.ambiguous = true; continue; }
            edgeSplits[s.sourceEdge].push_back(res.dsu.find(cpH[s.vertex]));
        }
    }

    auto collectProximityEdgeSplits = [&](const PreparedMesh& M, u32 off,
                                          const std::vector<u8>& cons,
                                          const std::vector<std::vector<std::pair<u32, u32>>>& cuts,
                                          std::unordered_map<u32, std::vector<u32>>& edgeSplits) {
        for (u32 f = 0; f < M.faceCount; ++f) {
            if (cons[f] || cuts[f].empty()) continue;
            const size_t o = static_cast<size_t>(f) * 3u;
            const u32 corners[3] = {
                res.dsu.find(off + M.triV[o]),
                res.dsu.find(off + M.triV[o + 1u]),
                res.dsu.find(off + M.triV[o + 2u]),
            };
            for (int le = 0; le < 3; ++le) {
                const u32 eid = M.triE[o + le];
                if (eid >= M.edgeCount) continue;
                const u32 va = corners[le];
                const u32 vb = corners[(le + 1) % 3];
                const size_t ao = static_cast<size_t>(va) * 3u;
                const size_t bo = static_cast<size_t>(vb) * 3u;
                const f64 dx = res.pool[bo] - res.pool[ao];
                const f64 dy = res.pool[bo + 1u] - res.pool[ao + 1u];
                const f64 dz = res.pool[bo + 2u] - res.pool[ao + 2u];
                const f64 L = dx * dx + dy * dy + dz * dz;
                if (L < 1e-30) continue;
                const f64 tol = std::min(seamTolerance, std::sqrt(L) * 1e-7);
                for (const auto& s : cuts[f]) {
                    const u32 hs[2] = {res.dsu.find(s.first), res.dsu.find(s.second)};
                    for (u32 h : hs) {
                        if (h == va || h == vb) continue;
                        const size_t ho = static_cast<size_t>(h) * 3u;
                        const f64 t = ((res.pool[ho] - res.pool[ao]) * dx +
                                       (res.pool[ho + 1u] - res.pool[ao + 1u]) * dy +
                                       (res.pool[ho + 2u] - res.pool[ao + 2u]) * dz) / L;
                        if (t > 1e-9 && t < 1.0 - 1e-9) {
                            const f64 qx = res.pool[ao] + dx * t;
                            const f64 qy = res.pool[ao + 1u] + dy * t;
                            const f64 qz = res.pool[ao + 2u] + dz * t;
                            if (std::hypot(res.pool[ho] - qx, res.pool[ho + 1u] - qy, res.pool[ho + 2u] - qz) <= tol) {
                                edgeSplits[eid].push_back(h);
                            }
                        }
                    }
                }
            }
        }
    };
    collectProximityEdgeSplits(A, 0u, consA, cutsA, edgeSplitsA);
    collectProximityEdgeSplits(B, offB, consB, cutsB, edgeSplitsB);

    auto finalizeEdgeSplits = [&](const PreparedMesh& M, u32 off,
                                  const std::vector<u32>& ev,
                                  const std::vector<u8>& cons,
                                  std::vector<u8>& hit,
                                  std::unordered_map<u32, std::vector<u32>>& edgeSplits) {
        if (edgeSplits.empty()) return;
        const EdgeFaces ef = buildEdgeFaces(M);
        for (auto it = edgeSplits.begin(); it != edgeSplits.end(); ) {
            const u32 eid = it->first;
            const size_t ek = static_cast<size_t>(eid) * 2u;
            if (eid >= M.edgeCount || ek + 1u >= ev.size() || ev[ek] == kU32Max || ev[ek + 1u] == kU32Max) {
                it = edgeSplits.erase(it);
                continue;
            }
            const u32 va = res.dsu.find(off + ev[ek]);
            const u32 vb = res.dsu.find(off + ev[ek + 1u]);
            const size_t ao = static_cast<size_t>(va) * 3u;
            const size_t bo = static_cast<size_t>(vb) * 3u;
            const f64 dx = res.pool[bo] - res.pool[ao];
            const f64 dy = res.pool[bo + 1u] - res.pool[ao + 1u];
            const f64 dz = res.pool[bo + 2u] - res.pool[ao + 2u];
            const f64 L = dx * dx + dy * dy + dz * dz;
            if (L < 1e-30) { it = edgeSplits.erase(it); continue; }
            auto& list = it->second;
            for (u32& h : list) h = res.dsu.find(h);
            sortUniqueU32(list);
            std::vector<u32> kept;
            kept.reserve(list.size());
            for (u32 h : list) {
                if (h == va || h == vb) continue;
                const size_t ho = static_cast<size_t>(h) * 3u;
                const f64 t = ((res.pool[ho] - res.pool[ao]) * dx +
                               (res.pool[ho + 1u] - res.pool[ao + 1u]) * dy +
                               (res.pool[ho + 2u] - res.pool[ao + 2u]) * dz) / L;
                if (t > 1e-10 && t < 1.0 - 1e-10) kept.push_back(h);
            }
            if (kept.empty()) {
                it = edgeSplits.erase(it);
                continue;
            }
            list = std::move(kept);
            for (u32 k = ef.off[eid]; k < ef.off[eid + 1u]; ++k) {
                const u32 f = ef.faces[k];
                if (f < M.faceCount && !cons[f]) hit[f] = 1;
            }
            ++it;
        }
    };
    finalizeEdgeSplits(A, 0u, evA, consA, res.hitA, edgeSplitsA);
    finalizeEdgeSplits(B, offB, evB, consB, res.hitB, edgeSplitsB);

    std::unordered_set<u64> finalSeamSet, nonCoplanarSeamSet;
    auto addSeam = [&](std::unordered_set<u64>& set, u32 a, u32 b) {
        a = res.dsu.find(a);
        b = res.dsu.find(b);
        if (a != b) set.insert(packUndirected(a, b));
    };
    for (const auto& [a, b] : cpSeamPairs) addSeam(finalSeamSet, a, b);
    for (const auto& all : {&cutsA, &cutsB}) {
        for (const auto& fc : *all) {
            for (const auto& s : fc) {
                if (s.first != s.second) {
                    addSeam(finalSeamSet, s.first, s.second);
                    addSeam(nonCoplanarSeamSet, s.first, s.second);
                }
            }
        }
    }

    auto packSeam = [](const std::unordered_set<u64>& set, std::vector<u64>* outKeys) {
        std::vector<u64> keys(set.begin(), set.end());
        std::sort(keys.begin(), keys.end());
        std::vector<u32> atoms;
        atoms.reserve(keys.size() * 2);
        for (u64 k : keys) {
            atoms.push_back(static_cast<u32>(k >> 32));
            atoms.push_back(static_cast<u32>(k & 0xFFFFFFFFu));
        }
        if (outKeys) *outKeys = std::move(keys);
        return atoms;
    };
    res.seamAtoms = packSeam(finalSeamSet, &res.seamKeys);
    res.nonCoplanarSeamAtoms = packSeam(nonCoplanarSeamSet, nullptr);

    const f64 t1 = nowMs();
    res.stats.canonicalizeMs = t1 - t0;

    for (u32 f = 0; f < A.faceCount; ++f) {
        if (res.hitA[f] && !consA[f]) {
            ++res.stats.cutFaces;
            if (!splitFace(A, 0, f, cutsA[f], edgeSplitsA, res.pool, res.dsu, 0, res.stats, res.piecesA)) {
                res.stats.ambiguous = true;
                res.stats.splitMs = nowMs() - t1;
                res.ok = false;
                return res;
            }
        }
    }
    for (u32 f = 0; f < B.faceCount; ++f) {
        if (res.hitB[f] && !consB[f]) {
            ++res.stats.cutFaces;
            if (!splitFace(B, 1, f, cutsB[f], edgeSplitsB, res.pool, res.dsu, offB, res.stats, res.piecesB)) {
                res.stats.ambiguous = true;
                res.stats.splitMs = nowMs() - t1;
                res.ok = false;
                return res;
            }
        }
    }
    res.stats.bandPieces = static_cast<u32>(res.piecesA.size() + res.piecesB.size());
    res.stats.splitMs = nowMs() - t1;
    res.ok = !res.stats.ambiguous;
    return res;
}

// ============================================================================
// Classification, Band Labeling, Two-Sided Fallback & Compaction
// ============================================================================

inline u32 hash2e(u32 a, u32 b) {
    u32 x = ((a ^ 2654435769u) * 2246822507u) ^ ((b ^ 3266489909u) * 668265263u);
    x ^= x >> 16;
    x *= 2146121005u;
    x ^= x >> 15;
    return x;
}

struct EdgeSet {
    u32 mask = 0;
    std::vector<u8> used;
    std::vector<u32> a;
    std::vector<u32> b;

    explicit EdgeSet(size_t n = 16) {
        const u32 c = nextPow2(std::max<size_t>(16, n * 3));
        mask = c - 1u;
        used.assign(c, 0);
        a.resize(c);
        b.resize(c);
    }

    bool add(u32 u, u32 v) {
        if (u > v) std::swap(u, v);
        u32 s = hash2e(u, v) & mask;
        while (used[s] && !(a[s] == u && b[s] == v)) s = (s + 1u) & mask;
        if (used[s]) return false;
        used[s] = 1;
        a[s] = u;
        b[s] = v;
        return true;
    }

    bool has(u32 u, u32 v) const {
        if (u > v) std::swap(u, v);
        u32 s = hash2e(u, v) & mask;
        while (used[s]) {
            if (a[s] == u && b[s] == v) return true;
            s = (s + 1u) & mask;
        }
        return false;
    }
};

inline std::array<f64, 3> faceCent(const PreparedMesh& M, u32 f) {
    const size_t o = static_cast<size_t>(f) * 3;
    const size_t a = static_cast<size_t>(M.triV[o]) * 3;
    const size_t b = static_cast<size_t>(M.triV[o + 1]) * 3;
    const size_t c = static_cast<size_t>(M.triV[o + 2]) * 3;
    return {
        (M.pos[a] + M.pos[b] + M.pos[c]) / 3.0,
        (M.pos[a + 1] + M.pos[b + 1] + M.pos[c + 1]) / 3.0,
        (M.pos[a + 2] + M.pos[b + 2] + M.pos[c + 2]) / 3.0
    };
}

inline std::array<f64, 3> pieceCent(const SplitPiece& piece, const std::vector<f64>& pool) {
    const size_t a = static_cast<size_t>(piece.v[0]) * 3;
    const size_t b = static_cast<size_t>(piece.v[1]) * 3;
    const size_t c = static_cast<size_t>(piece.v[2]) * 3;
    return {
        (pool[a] + pool[b] + pool[c]) / 3.0,
        (pool[a + 1] + pool[b + 1] + pool[c + 1]) / 3.0,
        (pool[a + 2] + pool[b + 2] + pool[c + 2]) / 3.0
    };
}

struct ActiveClass {
    std::vector<i32> id;
    std::vector<u8> inside;
    u32 seeds = 0;
    bool ambiguous = false;
};

ActiveClass classifyActive(const PreparedMesh& M, const std::vector<u8>& hit,
                           const FaceTopo& T, const std::vector<u32>& activeFaces,
                           const PreparedMesh& other, f64 minConf,
                           const EdgeSet& seam, DSU& ds) {
    ActiveClass out{};
    out.id.assign(M.faceCount, -2);
    std::vector<u8> active(M.faceCount, 0);
    for (u32 f : activeFaces) if (f < M.faceCount) active[f] = 1;
    for (u32 f = 0; f < M.faceCount; ++f) if (hit[f]) active[f] = 1;
    for (u32 f = 0; f < M.faceCount; ++f) if (active[f] && !hit[f]) out.id[f] = -1;

    auto edgeBlocked = [&](u32 u, int k) -> bool {
        const u32 va = ds.find(T.off + (*T.triV)[static_cast<size_t>(u) * 3 + k]);
        const u32 vb = ds.find(T.off + (*T.triV)[static_cast<size_t>(u) * 3 + (k + 1) % 3]);
        return seam.has(va, vb);
    };

    std::vector<u32> q(M.faceCount);
    for (u32 root = 0; root < M.faceCount; ++root) {
        if (out.id[root] != -1) continue;
        bool touchesOutside = false;
        u32 h = 0, n = 0;
        const i32 ci = static_cast<i32>(out.inside.size());
        q[n++] = root;
        out.id[root] = ci;
        while (h < n) {
            const u32 u = q[h++];
            for (int k = 0; k < 3; ++k) {
                const i32 v = T.adj[static_cast<size_t>(u) * 3 + k];
                if (v >= 0 && !hit[static_cast<size_t>(v)] && !edgeBlocked(u, k)) {
                    if (!active[static_cast<size_t>(v)]) {
                        touchesOutside = true;
                        continue;
                    }
                    if (out.id[static_cast<size_t>(v)] == -1) {
                        out.id[static_cast<size_t>(v)] = ci;
                        q[n++] = static_cast<u32>(v);
                    }
                }
            }
        }
        bool lab = false;
        if (!touchesOutside) {
            const auto pt = faceCent(M, root);
            const PointClass r = classifyPoint(other, pt[0], pt[1], pt[2]);
            if (r.label == -1 || r.confidence < minConf) out.ambiguous = true;
            lab = (r.label == 1);
            ++out.seeds;
        }
        out.inside.push_back(lab ? 1u : 0u);
    }
    return out;
}

struct BandLabels {
    std::vector<u8> labels;
    u32 conflicts = 0;
    u32 seeds = 0;
    bool ambiguous = false;
};

BandLabels labelBand(const std::vector<SplitPiece>& pieces, const EdgeSet& seam,
                     const FaceTopo& T, const std::vector<u8>& hit,
                     const ActiveClass& C, const std::vector<f64>& pool,
                     const PreparedMesh& other, f64 minConf, DSU& dsu) {
    BandLabels res{};
    const u32 n = static_cast<u32>(pieces.size());
    if (n == 0) return res;

    const size_t need = static_cast<size_t>(n) * 3;
    const u32 cap = nextPow2(std::max<size_t>(16, need * 2));
    const u32 mask = cap - 1u;
    std::vector<u8> used(cap, 0), oe(cap, 0), cnt(cap, 0);
    std::vector<u32> ea(cap, 0), eb(cap, 0);
    std::vector<i32> owner(cap, -1);
    std::vector<i32> nb(static_cast<size_t>(n) * 3, -1);
    std::vector<u8> fl(static_cast<size_t>(n) * 3, 0);

    for (u32 i = 0; i < n; ++i) {
        const auto& p = pieces[i];
        for (int e = 0; e < 3; ++e) {
            u32 a = dsu.find(p.v[e]), b = dsu.find(p.v[(e + 1) % 3]);
            if (a > b) std::swap(a, b);
            u32 s = hash2e(a, b) & mask;
            while (used[s] && !(ea[s] == a && eb[s] == b)) s = (s + 1u) & mask;
            if (!used[s]) {
                used[s] = 1; ea[s] = a; eb[s] = b; owner[s] = static_cast<i32>(i);
                oe[s] = static_cast<u8>(e); cnt[s] = 1;
            } else if (cnt[s] == 1) {
                const i32 j = owner[s];
                const u8 je = oe[s];
                const u8 f = seam.has(a, b) ? 1u : 0u;
                nb[static_cast<size_t>(i) * 3 + e] = j;
                fl[static_cast<size_t>(i) * 3 + e] = f;
                nb[static_cast<size_t>(j) * 3 + je] = static_cast<i32>(i);
                fl[static_cast<size_t>(j) * 3 + je] = f;
                cnt[s] = 2;
            } else {
                ++cnt[s];
                ++res.conflicts;
            }
        }
    }

    std::vector<i8> lab(n, -1);
    std::vector<u32> q(n);
    for (u32 i = 0; i < n; ++i) {
        const auto& p = pieces[i];
        for (int e = 0; e < 3; ++e) {
            if (nb[static_cast<size_t>(i) * 3 + e] >= 0) continue;
            const i32 nf = edgeNeighbor(T, p.v[e], p.v[(e + 1) % 3], p.face);
            if (nf >= 0 && !hit[static_cast<size_t>(nf)]) {
                i8 x = 0;
                if (C.id[static_cast<size_t>(nf)] >= 0) {
                    x = static_cast<i8>(C.inside[static_cast<size_t>(C.id[static_cast<size_t>(nf)])]);
                } else if (C.id[static_cast<size_t>(nf)] == -2) {
                    x = 0;
                } else {
                    continue;
                }
                if (lab[i] < 0) lab[i] = x;
                else if (lab[i] != x) ++res.conflicts;
            }
        }
    }

    auto flood = [&](u32 root) {
        u32 h = 0, z = 0;
        q[z++] = root;
        while (h < z) {
            const u32 u = q[h++];
            for (int e = 0; e < 3; ++e) {
                const i32 v = nb[static_cast<size_t>(u) * 3 + e];
                if (v < 0) continue;
                const i8 x = static_cast<i8>(lab[u] ^ fl[static_cast<size_t>(u) * 3 + e]);
                if (lab[static_cast<size_t>(v)] < 0) {
                    lab[static_cast<size_t>(v)] = x;
                    q[z++] = static_cast<u32>(v);
                } else if (lab[static_cast<size_t>(v)] != x) {
                    ++res.conflicts;
                }
            }
        }
    };

    for (u32 root = 0; root < n; ++root) {
        if (lab[root] >= 0) flood(root);
    }
    for (u32 root = 0; root < n; ++root) {
        if (lab[root] < 0) {
            const auto pt = pieceCent(pieces[root], pool);
            const PointClass r = classifyPoint(other, pt[0], pt[1], pt[2]);
            if (r.label == -1 || r.confidence < minConf) res.ambiguous = true;
            ++res.seeds;
            lab[root] = r.label == 1 ? 1 : 0;
            flood(root);
        }
    }

    res.labels.resize(n);
    for (u32 i = 0; i < n; ++i) res.labels[i] = lab[i] > 0 ? 1u : 0u;
    return res;
}

bool resolveTwoSided(const std::vector<SplitPiece>& pieces, const std::vector<f64>& pool,
                     Op op, const PreparedMesh& A, const PreparedMesh& B,
                     f64 minConf, f64 epsRel,
                     std::vector<u8>& decision, u32& queries) {
    decision.assign(pieces.size(), 0);
    queries = 0;
    for (size_t i = 0; i < pieces.size(); ++i) {
        const auto& p = pieces[i];
        const size_t ao = static_cast<size_t>(p.v[0]) * 3;
        const size_t bo = static_cast<size_t>(p.v[1]) * 3;
        const size_t co = static_cast<size_t>(p.v[2]) * 3;
        const f64 abx = pool[bo] - pool[ao], aby = pool[bo + 1] - pool[ao + 1], abz = pool[bo + 2] - pool[ao + 2];
        const f64 acx = pool[co] - pool[ao], acy = pool[co + 1] - pool[ao + 1], acz = pool[co + 2] - pool[ao + 2];
        const f64 bcx = pool[co] - pool[bo], bcy = pool[co + 1] - pool[bo + 1], bcz = pool[co + 2] - pool[bo + 2];
        const f64 nx0 = aby * acz - abz * acy;
        const f64 ny0 = abz * acx - abx * acz;
        const f64 nz0 = abx * acy - aby * acx;
        const f64 nl = std::hypot(nx0, ny0, nz0);
        if (nl <= 1e-24) return false;
        const f64 nx = nx0 / nl, ny = ny0 / nl, nz = nz0 / nl;
        const f64 scale = std::max({std::hypot(abx, aby, abz), std::hypot(acx, acy, acz), std::hypot(bcx, bcy, bcz)});
        if (scale <= 1e-15) return false;
        const f64 eps = std::max(1e-15, scale * epsRel);
        const auto q = pieceCent(p, pool);
        const PointClass am = classifyPoint(A, q[0] - nx * eps, q[1] - ny * eps, q[2] - nz * eps);
        const PointClass bm = classifyPoint(B, q[0] - nx * eps, q[1] - ny * eps, q[2] - nz * eps);
        const PointClass ap = classifyPoint(A, q[0] + nx * eps, q[1] + ny * eps, q[2] + nz * eps);
        const PointClass bp = classifyPoint(B, q[0] + nx * eps, q[1] + ny * eps, q[2] + nz * eps);
        queries += 4;
        for (const auto& r : {am, bm, ap, bp}) {
            if (r.label == -1 || r.confidence < minConf) return false;
        }
        const bool fm = boolOcc(op, am.label == 1, bm.label == 1);
        const bool fp = boolOcc(op, ap.label == 1, bp.label == 1);
        decision[i] = (fm == fp) ? 0u : (fm && !fp ? 1u : 2u);
    }
    return true;
}

void compactResult(const std::vector<f64>& pool, DSU& dsu, const std::vector<u32>& indices,
                   std::vector<f64>& outPos, std::vector<u32>& outIdx) {
    std::vector<u32> map(pool.size() / 3, kU32Max);
    outPos.clear();
    outIdx.resize(indices.size());
    for (size_t i = 0; i < indices.size(); ++i) {
        const u32 h = dsu.find(indices[i]);
        u32 q = map[h];
        if (q == kU32Max) {
            q = static_cast<u32>(outPos.size() / 3);
            map[h] = q;
            const size_t o = static_cast<size_t>(h) * 3;
            outPos.push_back(pool[o]);
            outPos.push_back(pool[o + 1]);
            outPos.push_back(pool[o + 2]);
        }
        outIdx[i] = q;
    }
}

void compactSeam(const std::vector<f64>& pool, DSU& dsu, const std::vector<u32>& seamAtoms,
                 std::vector<f64>& outPos, std::vector<u32>& outIdx) {
    outPos.clear();
    outIdx.clear();
    if (seamAtoms.empty()) return;
    std::vector<u32> map(pool.size() / 3, kU32Max);
    outIdx.resize(seamAtoms.size());
    for (size_t i = 0; i < seamAtoms.size(); ++i) {
        const u32 h = dsu.find(seamAtoms[i]);
        u32 q = map[h];
        if (q == kU32Max) {
            q = static_cast<u32>(outPos.size() / 3);
            map[h] = q;
            const size_t o = static_cast<size_t>(h) * 3;
            outPos.push_back(pool[o]);
            outPos.push_back(pool[o + 1]);
            outPos.push_back(pool[o + 2]);
        }
        outIdx[i] = q;
    }
}

void combineDisplaySeam(const std::vector<f64>& posA, const std::vector<u32>& idxA,
                        const std::vector<f64>& posB, const std::vector<u32>& idxB,
                        std::vector<f64>& outPos, std::vector<u32>& outIdx) {
    f64 scale = 1.0;
    for (f64 v : posA) scale = std::max(scale, std::abs(v));
    for (f64 v : posB) scale = std::max(scale, std::abs(v));
    const f64 eps = std::max(1e-12, scale * 1e-10);
    const f64 eps2 = eps * eps;
    const f64 inv = 1.0 / eps;

    std::vector<std::array<f64, 3>> pts;
    std::unordered_map<Cell3Key, std::vector<u32>, Cell3KeyHash> buckets;
    auto addPoint = [&](f64 x, f64 y, f64 z) -> u32 {
        const i64 ix = static_cast<i64>(std::llround(x * inv));
        const i64 iy = static_cast<i64>(std::llround(y * inv));
        const i64 iz = static_cast<i64>(std::llround(z * inv));
        for (i64 dz = -1; dz <= 1; ++dz) {
            for (i64 dy = -1; dy <= 1; ++dy) {
                for (i64 dx = -1; dx <= 1; ++dx) {
                    auto it = buckets.find({ix + dx, iy + dy, iz + dz});
                    if (it == buckets.end()) continue;
                    for (u32 id2 : it->second) {
                        const auto& p = pts[id2];
                        const f64 ax = p[0] - x, ay = p[1] - y, az = p[2] - z;
                        if (ax * ax + ay * ay + az * az <= eps2) return id2;
                    }
                }
            }
        }
        const u32 id = static_cast<u32>(pts.size());
        pts.push_back({x, y, z});
        buckets[{ix, iy, iz}].push_back(id);
        return id;
    };

    std::vector<std::pair<u32, u32>> seg;
    std::unordered_set<u64> seen;
    auto ingest = [&](const std::vector<f64>& p, const std::vector<u32>& ix) {
        for (size_t i = 0; i + 1 < ix.size(); i += 2) {
            const size_t ao = static_cast<size_t>(ix[i]) * 3;
            const size_t bo = static_cast<size_t>(ix[i + 1]) * 3;
            if (ao + 2 >= p.size() || bo + 2 >= p.size()) continue;
            const u32 x = addPoint(p[ao], p[ao + 1], p[ao + 2]);
            const u32 y = addPoint(p[bo], p[bo + 1], p[bo + 2]);
            if (x == y) continue;
            if (seen.insert(packUndirected(x, y)).second) seg.push_back({x, y});
        }
    };
    ingest(posA, idxA);
    ingest(posB, idxB);

    outPos.clear();
    outIdx.clear();
    if (seg.empty()) return;

    std::vector<std::vector<u32>> inc(pts.size());
    for (u32 i = 0; i < seg.size(); ++i) {
        inc[seg[i].first].push_back(i);
        inc[seg[i].second].push_back(i);
    }
    std::vector<u8> used(seg.size(), 0);
    std::vector<std::pair<u32, u32>> merged;
    auto col = [&](u32 i, u32 j, u32 v) -> bool {
        const u32 a2 = (seg[i].first == v) ? seg[i].second : seg[i].first;
        const u32 b2 = (seg[j].first == v) ? seg[j].second : seg[j].first;
        const auto& A = pts[a2];
        const auto& V = pts[v];
        const auto& B = pts[b2];
        const f64 x1 = A[0] - V[0], y1 = A[1] - V[1], z1 = A[2] - V[2];
        const f64 x2 = B[0] - V[0], y2 = B[1] - V[1], z2 = B[2] - V[2];
        const f64 l1 = x1 * x1 + y1 * y1 + z1 * z1;
        const f64 l2 = x2 * x2 + y2 * y2 + z2 * z2;
        if (l1 <= eps2 || l2 <= eps2) return false;
        const f64 cx = y1 * z2 - z1 * y2, cy = z1 * x2 - x1 * z2, cz = x1 * y2 - y1 * x2;
        return cx * cx + cy * cy + cz * cz <= l1 * l2 * 1e-20;
    };
    auto walk = [&](u32 ei, u32 v) {
        const u32 first = v;
        u32 e = ei, last = v;
        while (!used[e]) {
            used[e] = 1;
            const auto z = seg[e];
            const u32 w = (z.first == v) ? z.second : z.first;
            last = w;
            const auto& q = inc[w];
            if (q.size() != 2) break;
            const u32 ne = (q[0] == e) ? q[1] : q[0];
            if (used[ne] || !col(e, ne, w)) break;
            v = w; e = ne;
        }
        if (first != last) merged.push_back({first, last});
    };
    for (u32 i = 0; i < seg.size(); ++i) {
        if (used[i]) continue;
        const auto z = seg[i];
        const auto& qa = inc[z.first];
        const auto& qb = inc[z.second];
        const bool sa = qa.size() != 2 || !col(qa[0], qa[1], z.first);
        const bool sb = qb.size() != 2 || !col(qb[0], qb[1], z.second);
        if (sa || sb) walk(i, sa ? z.first : z.second);
    }
    for (u32 i = 0; i < seg.size(); ++i) {
        if (!used[i]) {
            used[i] = 1;
            merged.push_back(seg[i]);
        }
    }

    std::vector<i32> remap(pts.size(), -1);
    outIdx.resize(merged.size() * 2);
    for (size_t i = 0; i < merged.size(); ++i) {
        const u32 hs[2] = {merged[i].first, merged[i].second};
        for (int e = 0; e < 2; ++e) {
            const u32 h = hs[e];
            i32 q = remap[h];
            if (q < 0) {
                q = static_cast<i32>(outPos.size() / 3);
                remap[h] = q;
                outPos.push_back(pts[h][0]);
                outPos.push_back(pts[h][1]);
                outPos.push_back(pts[h][2]);
            }
            outIdx[i * 2 + e] = static_cast<u32>(q);
        }
    }
}

// ============================================================================
// Multi-Part Operand Resolution & Sparse Operand Refinement
// ============================================================================

struct PartBox {
    f64 v[6]{};
};

PartBox operandPartBox(const RawPart& p) {
    f64 minx = kInf, miny = kInf, minz = kInf;
    f64 maxx = -kInf, maxy = -kInf, maxz = -kInf;
    const auto& m = p.matrix;
    for (u32 i = 0; i < p.vertexCount; ++i) {
        const f64 x = p.positions[static_cast<size_t>(i) * 3];
        const f64 y = p.positions[static_cast<size_t>(i) * 3 + 1];
        const f64 z = p.positions[static_cast<size_t>(i) * 3 + 2];
        const f64 tx = p.hasMatrix ? (m[0] * x + m[4] * y + m[8] * z + m[12]) : x;
        const f64 ty = p.hasMatrix ? (m[1] * x + m[5] * y + m[9] * z + m[13]) : y;
        const f64 tz = p.hasMatrix ? (m[2] * x + m[6] * y + m[10] * z + m[14]) : z;
        if (tx < minx) minx = tx;
        if (ty < miny) miny = ty;
        if (tz < minz) minz = tz;
        if (tx > maxx) maxx = tx;
        if (ty > maxy) maxy = ty;
        if (tz > maxz) maxz = tz;
    }
    return {{minx, miny, minz, maxx, maxy, maxz}};
}

bool boxesOverlap(const PartBox& a, const PartBox& b) {
    const f64 sx = std::max({std::abs(a.v[0]), std::abs(a.v[3]), std::abs(b.v[0]), std::abs(b.v[3]), 1.0});
    const f64 sy = std::max({std::abs(a.v[1]), std::abs(a.v[4]), std::abs(b.v[1]), std::abs(b.v[4]), 1.0});
    const f64 sz = std::max({std::abs(a.v[2]), std::abs(a.v[5]), std::abs(b.v[2]), std::abs(b.v[5]), 1.0});
    const f64 ex = sx * 1e-6, ey = sy * 1e-6, ez = sz * 1e-6;
    return !(a.v[3] < b.v[0] - ex || b.v[3] < a.v[0] - ex ||
             a.v[4] < b.v[1] - ey || b.v[4] < a.v[1] - ey ||
             a.v[5] < b.v[2] - ez || b.v[5] < a.v[2] - ez);
}

struct RefinedOperand {
    bool active = false;
    std::vector<f64> positions;
    std::vector<u32> indices;
    std::vector<u32> materials;
    std::vector<u32> sources;
    u32 originalFaces = 0;
};

RefinedOperand refineBooleanOperand(const FlatRawMesh& raw, u32 otherFaces) {
    RefinedOperand out{};
    const u32 faces = static_cast<u32>(raw.indices.size() / 3);
    if (faces == 0 || faces > 256 || otherFaces < 100000 || otherFaces / faces < 128) return out;
    out.active = true;
    out.originalFaces = faces;
    out.positions.resize(raw.positions.size());
    for (size_t i = 0; i < raw.positions.size(); ++i) out.positions[i] = static_cast<f64>(raw.positions[i]);
    out.indices = raw.indices;
    out.sources.resize(faces);
    std::iota(out.sources.begin(), out.sources.end(), 0u);
    out.materials = raw.faceMaterials.size() == faces ? raw.faceMaterials : std::vector<u32>(faces, 0u);

    for (int level = 0; level < 4 && out.indices.size() / 3 < 3072; ++level) {
        std::unordered_map<u64, u32> edges;
        edges.reserve(out.indices.size());
        std::vector<u32> nextIdx;
        std::vector<u32> nextSource;
        std::vector<u32> nextMat;
        nextIdx.reserve(out.indices.size() * 4);
        nextSource.reserve(out.sources.size() * 4);
        nextMat.reserve(out.materials.size() * 4);

        auto mid = [&](u32 a, u32 b) -> u32 {
            const u64 k = packUndirected(a, b);
            auto it = edges.find(k);
            if (it != edges.end()) return it->second;
            const u32 v = static_cast<u32>(out.positions.size() / 3);
            for (int c = 0; c < 3; ++c) {
                out.positions.push_back((out.positions[static_cast<size_t>(a) * 3 + c] +
                                         out.positions[static_cast<size_t>(b) * 3 + c]) * 0.5);
            }
            edges.emplace(k, v);
            return v;
        };

        const size_t curFaces = out.indices.size() / 3;
        for (size_t f = 0; f < curFaces; ++f) {
            const u32 a = out.indices[f * 3], b = out.indices[f * 3 + 1], c = out.indices[f * 3 + 2];
            const u32 ab = mid(a, b), bc = mid(b, c), ca = mid(c, a);
            const u32 tris[12] = {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca};
            nextIdx.insert(nextIdx.end(), tris, tris + 12);
            for (int k = 0; k < 4; ++k) {
                nextSource.push_back(out.sources[f]);
                nextMat.push_back(out.materials[f]);
            }
        }
        out.indices = std::move(nextIdx);
        out.sources = std::move(nextSource);
        out.materials = std::move(nextMat);
    }
    return out;
}

bool validateRawMesh(const FlatRawMesh& m, const char* label, std::string& err) {
    if (m.positions.size() % 3 != 0) {
        err = std::string(label) + " positions are invalid";
        return false;
    }
    if (m.indices.size() % 3 != 0) {
        err = std::string(label) + " indices are invalid";
        return false;
    }
    const u32 verts = static_cast<u32>(m.positions.size() / 3);
    for (f32 v : m.positions) {
        if (!std::isfinite(v)) {
            err = std::string(label) + " contains NaN/Inf";
            return false;
        }
    }
    for (u32 idx : m.indices) {
        if (idx >= verts) {
            err = std::string(label) + " index is out of range";
            return false;
        }
    }
    return true;
}

void unpackBitmask(const u32* mask, u32 words, u32 count, std::vector<u32>& out) {
    out.clear();
    out.reserve(std::min<u32>(count, 1024u));
    for (u32 i = 0; i < count; ++i) {
        const u32 w = i >> 5;
        if (w < words && ((mask[w] >> (i & 31u)) & 1u)) out.push_back(i);
    }
}

struct EvalRawOutput {
    std::vector<f64> positions;
    std::vector<u32> indices;
    std::vector<u32> triangleMaterials;
    std::vector<i32> triangleSources;
    std::vector<f64> seamPositions;
    std::vector<u32> seamIndices;
    bool ambiguous = false;
    bool topologyValid = false;
    bool disjointBounds = false;
    bool hasInputDefects = false;
    DefectMap inputDefects;
    DiscoverStats discovery{};
    u32 crossingSeamVertices = 0;
    u32 cutFaces = 0;
    u32 bandPieces = 0;
    u32 classifierQueries = 0;
    u32 twoSidedPieces = 0;
    f64 patchCacheMs = 0.0;
    f64 discoveryMs = 0.0;
    f64 canonicalizeMs = 0.0;
    f64 splitMs = 0.0;
    f64 faceTopoMs = 0.0;
    f64 classifyMs = 0.0;
    f64 bandMs = 0.0;
    f64 assemblyMs = 0.0;
    f64 totalEvalMs = 0.0;
};

EvalRawOutput evaluatePreparedInternal(const PreparedMesh& A, const PreparedMesh& B,
                                       Op op, const FilterUnpacked* filter) {
    EvalRawOutput out{};
    const f64 t0 = nowMs();

    const DiscoverResult disc = discoverPairs(A, B, filter);
    const f64 t2 = nowMs();
    out.discovery = disc.stats;
    out.patchCacheMs = disc.planarMs;
    out.discoveryMs = std::max(0.0, (t2 - t0) - disc.planarMs);

    CoplanarOutput cpOutData{};
    const CoplanarOutput* cpPtr = nullptr;
    if (!disc.coplanarPairs.empty()) {
        if (!resolveCoplanar2(A, B, disc.planarA, disc.planarB, op, disc.coplanarPairs, &disc.hits, cpOutData)) {
            out.ambiguous = true;
            out.topologyValid = false;
            out.totalEvalMs = nowMs() - t0;
            return out;
        }
        cpPtr = &cpOutData;
    }

    TopoResult topo = canonicalizeAndSplit(A, B, disc.hits, cpPtr);
    const f64 t4 = nowMs();
    out.crossingSeamVertices = topo.stats.crossingSeamVertices;
    out.cutFaces = topo.stats.cutFaces;
    out.bandPieces = topo.stats.bandPieces;
    out.canonicalizeMs = topo.stats.canonicalizeMs;
    out.splitMs = topo.stats.splitMs;
    if (!topo.ok) {
        out.ambiguous = true;
        out.topologyValid = false;
        out.totalEvalMs = nowMs() - t0;
        return out;
    }

    const FaceTopo TA = buildFaceTopo(A, 0);
    const FaceTopo TB = buildFaceTopo(B, A.vertexCount());
    EdgeSet seam(topo.seamKeys.size() + 16);
    for (u64 k : topo.seamKeys) {
        seam.add(static_cast<u32>(k >> 32), static_cast<u32>(k & 0xFFFFFFFFu));
    }
    const f64 t5 = nowMs();
    out.faceTopoMs = t5 - t4;

    constexpr f64 kMinConf = 0.6;
    constexpr f64 kTwoSidedEpsRel = 1e-6;

    const ActiveClass CA = classifyActive(A, topo.hitA, TA, disc.activeFacesA, B, kMinConf, seam, topo.dsu);
    const ActiveClass CB = classifyActive(B, topo.hitB, TB, disc.activeFacesB, A, kMinConf, seam, topo.dsu);
    const f64 t6 = nowMs();
    out.classifyMs = t6 - t5;

    const BandLabels SA = labelBand(topo.piecesA, seam, TA, topo.hitA, CA, topo.pool, B, kMinConf, topo.dsu);
    const BandLabels SB = labelBand(topo.piecesB, seam, TB, topo.hitB, CB, topo.pool, A, kMinConf, topo.dsu);
    const f64 t7 = nowMs();
    out.bandMs = t7 - t6;

    bool bandAmbiguous = SA.ambiguous || SB.ambiguous || SA.conflicts > 0 || SB.conflicts > 0;
    bool useTwoSided = false;
    std::vector<u8> sideA, sideB;
    u32 queries = CA.seeds + CB.seeds + SA.seeds + SB.seeds;
    u32 twoSidedFallbackPieces = 0;

    if (bandAmbiguous) {
        u32 qa = 0, qb = 0;
        const bool oka = resolveTwoSided(topo.piecesA, topo.pool, op, A, B, kMinConf, kTwoSidedEpsRel, sideA, qa);
        const bool okb = resolveTwoSided(topo.piecesB, topo.pool, op, A, B, kMinConf, kTwoSidedEpsRel, sideB, qb);
        twoSidedFallbackPieces = static_cast<u32>(topo.piecesA.size() + topo.piecesB.size());
        queries += qa + qb;
        if (oka && okb) {
            useTwoSided = true;
            bandAmbiguous = false;
        }
    }

    bool ambiguous = topo.stats.ambiguous || CA.ambiguous || CB.ambiguous || bandAmbiguous;
    if (A.stats.windingConflicts || B.stats.windingConflicts ||
        A.stats.shellNestingAmbiguous || B.stats.shellNestingAmbiguous) {
        ambiguous = true;
    }

    std::vector<u32> rawIdx;
    rawIdx.reserve((A.triCount() + B.triCount()) * 3);
    out.triangleMaterials.reserve(A.triCount() + B.triCount());
    out.triangleSources.reserve(A.triCount() + B.triCount());

    auto pushTri = [&](u32 a, u32 b, u32 c, u32 mat, int srcSign, u32 srcFace) {
        rawIdx.push_back(a);
        rawIdx.push_back(b);
        rawIdx.push_back(c);
        out.triangleMaterials.push_back(mat);
        out.triangleSources.push_back(srcSign ? srcSign * static_cast<i32>(srcFace + 1u) : 0);
    };
    auto keepA = [&](bool in0) { return op == Op::Intersection ? in0 : !in0; };
    auto keepB = [&](bool in0) { return op == Op::Union ? !in0 : in0; };

    const u32 offB = A.vertexCount();
    for (u32 t = 0; t < A.triCount(); ++t) {
        const u32 f = A.triFace[t];
        if (topo.hitA[f]) continue;
        const bool inside = (CA.id[f] >= 0) ? (CA.inside[static_cast<size_t>(CA.id[f])] != 0) : false;
        if (keepA(inside)) {
            const size_t o = static_cast<size_t>(t) * 3;
            const u32 mat = f < A.faceMaterial.size() ? A.faceMaterial[f] : 0u;
            pushTri(topo.dsu.find(A.triV[o]), topo.dsu.find(A.triV[o + 1]), topo.dsu.find(A.triV[o + 2]),
                    mat, +1, A.sourceFaces[f]);
        }
    }
    for (u32 t = 0; t < B.triCount(); ++t) {
        const u32 f = B.triFace[t];
        if (topo.hitB[f]) continue;
        const bool inside = (CB.id[f] >= 0) ? (CB.inside[static_cast<size_t>(CB.id[f])] != 0) : false;
        if (keepB(inside)) {
            const size_t o = static_cast<size_t>(t) * 3;
            const u32 a = topo.dsu.find(offB + B.triV[o]);
            const u32 b = topo.dsu.find(offB + B.triV[o + 1]);
            const u32 c = topo.dsu.find(offB + B.triV[o + 2]);
            const u32 mat = f < B.faceMaterial.size() ? B.faceMaterial[f] : 0u;
            if (op == Op::Difference) pushTri(a, c, b, mat, -1, B.sourceFaces[f]);
            else pushTri(a, b, c, mat, -1, B.sourceFaces[f]);
        }
    }

    if (useTwoSided) {
        for (size_t i = 0; i < topo.piecesA.size(); ++i) {
            const u8 d = sideA[i];
            if (!d) continue;
            const auto& p = topo.piecesA[i];
            u32 a = topo.dsu.find(p.v[0]), b = topo.dsu.find(p.v[1]), c = topo.dsu.find(p.v[2]);
            if (d == 2) std::swap(b, c);
            const u32 mat = p.face < A.faceMaterial.size() ? A.faceMaterial[p.face] : 0u;
            pushTri(a, b, c, mat, +1, A.sourceFaces[p.face]);
        }
        for (size_t i = 0; i < topo.piecesB.size(); ++i) {
            const u8 d = sideB[i];
            if (!d) continue;
            const auto& p = topo.piecesB[i];
            u32 a = topo.dsu.find(p.v[0]), b = topo.dsu.find(p.v[1]), c = topo.dsu.find(p.v[2]);
            if (d == 2) std::swap(b, c);
            const u32 mat = p.face < B.faceMaterial.size() ? B.faceMaterial[p.face] : 0u;
            pushTri(a, b, c, mat, -1, B.sourceFaces[p.face]);
        }
    } else {
        for (size_t i = 0; i < topo.piecesA.size(); ++i) {
            if (!keepA(SA.labels[i] != 0)) continue;
            const auto& p = topo.piecesA[i];
            const u32 mat = p.face < A.faceMaterial.size() ? A.faceMaterial[p.face] : 0u;
            pushTri(topo.dsu.find(p.v[0]), topo.dsu.find(p.v[1]), topo.dsu.find(p.v[2]),
                    mat, +1, A.sourceFaces[p.face]);
        }
        for (size_t i = 0; i < topo.piecesB.size(); ++i) {
            if (!keepB(SB.labels[i] != 0)) continue;
            const auto& p = topo.piecesB[i];
            const u32 a = topo.dsu.find(p.v[0]), b = topo.dsu.find(p.v[1]), c = topo.dsu.find(p.v[2]);
            const u32 mat = p.face < B.faceMaterial.size() ? B.faceMaterial[p.face] : 0u;
            if (op == Op::Difference) pushTri(a, c, b, mat, -1, B.sourceFaces[p.face]);
            else pushTri(a, b, c, mat, -1, B.sourceFaces[p.face]);
        }
    }

    for (const auto& t : topo.cpOut) {
        const size_t i0 = static_cast<size_t>(t.v[0]) * 3;
        const size_t i1 = static_cast<size_t>(t.v[1]) * 3;
        const size_t i2 = static_cast<size_t>(t.v[2]) * 3;
        const f64 x = (topo.pool[i0] + topo.pool[i1] + topo.pool[i2]) / 3.0;
        const f64 y = (topo.pool[i0 + 1] + topo.pool[i1 + 1] + topo.pool[i2 + 1]) / 3.0;
        const f64 z = (topo.pool[i0 + 2] + topo.pool[i1 + 2] + topo.pool[i2 + 2]) / 3.0;
        const std::vector<u32>* candA = nullptr;
        const std::vector<u32>* candB = nullptr;
        if (cpPtr && t.candGroup < cpPtr->candidateGroups.size()) {
            candA = &cpPtr->candidateGroups[t.candGroup].facesA;
            candB = &cpPtr->candidateGroups[t.candGroup].facesB;
        } else if (cpPtr) {
            candA = &cpPtr->consumedFacesA;
            candB = &cpPtr->consumedFacesB;
        }
        const PreparedMesh* sourceM = nullptr;
        int srcSign = 0;
        u32 face = 0;
        f64 best = kInf;
        for (int operand = 0; operand < 2; ++operand) {
            const PreparedMesh& M = operand ? B : A;
            const auto* cands = operand ? candB : candA;
            if (!cands) continue;
            for (u32 f : *cands) {
                const size_t a = static_cast<size_t>(M.triV[static_cast<size_t>(f) * 3]) * 3;
                const size_t b = static_cast<size_t>(M.triV[static_cast<size_t>(f) * 3 + 1]) * 3;
                const size_t c = static_cast<size_t>(M.triV[static_cast<size_t>(f) * 3 + 2]) * 3;
                const f64 d = pointTriangleDistanceSq(x, y, z,
                                                      M.pos[a], M.pos[a + 1], M.pos[a + 2],
                                                      M.pos[b], M.pos[b + 1], M.pos[b + 2],
                                                      M.pos[c], M.pos[c + 1], M.pos[c + 2]);
                if (d < best) {
                    best = d;
                    sourceM = &M;
                    srcSign = operand ? -1 : +1;
                    face = f;
                }
            }
            if (best == 0.0) break;
        }
        const u32 mat = (sourceM && face < sourceM->faceMaterial.size()) ? sourceM->faceMaterial[face] : 0u;
        const u32 sf = sourceM ? sourceM->sourceFaces[face] : 0u;
        pushTri(t.v[0], t.v[1], t.v[2], mat, srcSign, sf);
    }

    compactResult(topo.pool, topo.dsu, rawIdx, out.positions, out.indices);
    std::vector<f64> rawSeamPos;
    std::vector<u32> rawSeamIdx;
    compactSeam(topo.pool, topo.dsu, topo.nonCoplanarSeamAtoms, rawSeamPos, rawSeamIdx);
    static const std::vector<f64> kEmptyF64;
    static const std::vector<u32> kEmptyU32;
    combineDisplaySeam(rawSeamPos, rawSeamIdx,
                       cpPtr ? cpPtr->displaySeamPositions : kEmptyF64,
                       cpPtr ? cpPtr->displaySeamIndices : kEmptyU32,
                       out.seamPositions, out.seamIndices);

    const f64 t8 = nowMs();
    out.assemblyMs = t8 - t7;
    out.totalEvalMs = t8 - t0;
    out.classifierQueries = queries;
    out.twoSidedPieces = twoSidedFallbackPieces;
    out.ambiguous = ambiguous;
    out.topologyValid = !ambiguous;
    return out;
}

} // namespace

// ============================================================================
// Public Entrypoints
// ============================================================================

bool partsBoundsOverlap(std::span<const RawPart> parts) {
    if (parts.size() < 2) return false;
    std::vector<PartBox> boxes;
    boxes.reserve(parts.size());
    for (const auto& p : parts) boxes.push_back(operandPartBox(p));
    for (size_t i = 0; i < boxes.size(); ++i) {
        for (size_t j = i + 1; j < boxes.size(); ++j) {
            if (boxesOverlap(boxes[i], boxes[j])) return true;
        }
    }
    return false;
}

FlatRawMesh nativeOperandPartsOrigin(std::span<const RawPart> parts, const std::array<f64, 3>* origin) {
    FlatRawMesh out{};
    size_t totalVerts = 0, totalIdx = 0;
    for (const auto& p : parts) {
        totalVerts += p.vertexCount;
        totalIdx += p.indexCount;
    }
    out.positions.resize(totalVerts * 3);
    out.indices.resize(totalIdx);
    out.faceMaterials.assign(totalIdx / 3, 0u);

    const f64 ox = origin ? (*origin)[0] : 0.0;
    const f64 oy = origin ? (*origin)[1] : 0.0;
    const f64 oz = origin ? (*origin)[2] : 0.0;
    u32 vertex = 0;
    size_t corner = 0;
    for (const auto& p : parts) {
        const auto& m = p.matrix;
        const size_t nFloats = static_cast<size_t>(p.vertexCount) * 3;
        if (p.hasMatrix) {
            for (size_t i = 0; i < nFloats; i += 3) {
                const f64 x = p.positions[i], y = p.positions[i + 1], z = p.positions[i + 2];
                out.positions[static_cast<size_t>(vertex) * 3 + i]     = static_cast<f32>((m[0] * x + m[4] * y + m[8] * z + m[12]) - ox);
                out.positions[static_cast<size_t>(vertex) * 3 + i + 1] = static_cast<f32>((m[1] * x + m[5] * y + m[9] * z + m[13]) - oy);
                out.positions[static_cast<size_t>(vertex) * 3 + i + 2] = static_cast<f32>((m[2] * x + m[6] * y + m[10] * z + m[14]) - oz);
            }
        } else if (origin && nFloats > 0) {
            for (size_t i = 0; i < nFloats; i += 3) {
                out.positions[static_cast<size_t>(vertex) * 3 + i]     = static_cast<f32>(static_cast<f64>(p.positions[i]) - ox);
                out.positions[static_cast<size_t>(vertex) * 3 + i + 1] = static_cast<f32>(static_cast<f64>(p.positions[i + 1]) - oy);
                out.positions[static_cast<size_t>(vertex) * 3 + i + 2] = static_cast<f32>(static_cast<f64>(p.positions[i + 2]) - oz);
            }
        } else if (nFloats > 0) {
            std::memcpy(out.positions.data() + static_cast<size_t>(vertex) * 3, p.positions, nFloats * sizeof(f32));
        }
        const f64 det = p.hasMatrix
            ? (m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]))
            : 1.0;
        for (u32 i = 0; i + 2 < p.indexCount; i += 3) {
            out.indices[corner + i] = p.indices[i] + vertex;
            out.indices[corner + i + 1] = p.indices[i + (det < 0.0 ? 2 : 1)] + vertex;
            out.indices[corner + i + 2] = p.indices[i + (det < 0.0 ? 1 : 2)] + vertex;
        }
        if (p.faceMaterials && p.indexCount >= 3) {
            std::memcpy(out.faceMaterials.data() + corner / 3, p.faceMaterials, (p.indexCount / 3) * sizeof(u32));
        }
        vertex += p.vertexCount;
        corner += p.indexCount;
    }
    return out;
}

FlatRawMesh nativeOperandParts(std::span<const RawPart> parts) {
    return nativeOperandPartsOrigin(parts, nullptr);
}

FlatRawMesh resolveOperandPartsOrigin(std::span<const RawPart> parts, const std::array<f64, 3>* origin) {
    if (parts.size() < 2 || !partsBoundsOverlap(parts)) return nativeOperandPartsOrigin(parts, origin);
    const size_t n = parts.size();
    std::vector<FlatRawMesh> items(n);
    std::vector<PartBox> boxes(n);
    for (size_t i = 0; i < n; ++i) {
        items[i] = nativeOperandPartsOrigin(parts.subspan(i, 1), origin);
        boxes[i] = operandPartBox(parts[i]);
    }
    std::vector<u8> seen(n, 0);
    std::vector<FlatRawMesh> merged;
    for (size_t i = 0; i < n; ++i) {
        if (seen[i]) continue;
        std::vector<size_t> comp = {i};
        seen[i] = 1;
        for (size_t q = 0; q < comp.size(); ++q) {
            const size_t u = comp[q];
            for (size_t v = 0; v < n; ++v) {
                if (!seen[v] && boxesOverlap(boxes[u], boxes[v])) {
                    seen[v] = 1;
                    comp.push_back(v);
                }
            }
        }
        FlatRawMesh acc = std::move(items[comp[0]]);
        for (size_t k = 1; k < comp.size(); ++k) {
            const FlatRawMesh& next = items[comp[k]];
            RawPart pA{};
            pA.positions = acc.positions.data();
            pA.vertexCount = static_cast<u32>(acc.positions.size() / 3);
            pA.indices = acc.indices.data();
            pA.indexCount = static_cast<u32>(acc.indices.size());
            pA.faceMaterials = acc.faceMaterials.data();

            RawPart pB{};
            pB.positions = next.positions.data();
            pB.vertexCount = static_cast<u32>(next.positions.size() / 3);
            pB.indices = next.indices.data();
            pB.indexCount = static_cast<u32>(next.indices.size());
            pB.faceMaterials = next.faceMaterials.data();

            const BooleanResult res = evaluateBoolean3D(Op::Union, std::span<const RawPart>(&pA, 1), std::span<const RawPart>(&pB, 1));
            if (!res.ok || !res.report.topologyValid || res.report.ambiguous) {
                return nativeOperandPartsOrigin(parts, origin);
            }
            const bool expectsClosed = !res.report.preflightA.boundaryEdges && !res.report.preflightB.boundaryEdges;
            if (res.report.postTransfer.nonManifoldEdges || (expectsClosed && !res.report.postTransfer.topologyValid)) {
                return nativeOperandPartsOrigin(parts, origin);
            }
            acc.positions = res.positions;
            acc.indices = res.indices;
            acc.faceMaterials = res.faceMaterials;
        }
        merged.push_back(std::move(acc));
    }

    FlatRawMesh out{};
    size_t totalVerts = 0, totalIdx = 0;
    for (const auto& p : merged) {
        totalVerts += p.positions.size() / 3;
        totalIdx += p.indices.size();
    }
    out.positions.resize(totalVerts * 3);
    out.indices.resize(totalIdx);
    out.faceMaterials.assign(totalIdx / 3, 0u);
    u32 vertex = 0;
    size_t corner = 0;
    for (const auto& p : merged) {
        if (!p.positions.empty()) {
            std::memcpy(out.positions.data() + static_cast<size_t>(vertex) * 3, p.positions.data(), p.positions.size() * sizeof(f32));
        }
        for (size_t i = 0; i < p.indices.size(); ++i) out.indices[corner + i] = p.indices[i] + vertex;
        if (!p.faceMaterials.empty()) {
            std::memcpy(out.faceMaterials.data() + corner / 3, p.faceMaterials.data(), p.faceMaterials.size() * sizeof(u32));
        }
        vertex += static_cast<u32>(p.positions.size() / 3);
        corner += p.indices.size();
    }
    return out;
}

FlatRawMesh resolveOperandParts(std::span<const RawPart> parts) {
    return resolveOperandPartsOrigin(parts, nullptr);
}

GridBoxesResult computeBooleanGridBoxes(const PreparedMesh& A, const PreparedMesh& B) {
    GridBoxesResult res{};
    res.frame = computePairFrame(A, B);
    const UsedBoundsNorm bB = booleanUsedBounds(B, res.frame);
    const UsedBoundsNorm bA = booleanUsedBounds(A, res.frame);
    buildBooleanGridBoxesFor(A, res.frame, bB, res.boxesA, res.activeA);
    buildBooleanGridBoxesFor(B, res.frame, bA, res.boxesB, res.activeB);
    return res;
}

bool beginBooleanSession(Op op,
                         std::span<const RawPart> partsA,
                         std::span<const RawPart> partsB,
                         std::span<const u8> prepreparedA,
                         std::span<const u8> prepreparedB,
                         bool remotePreparedUsed,
                         bool wantGpuFilter,
                         EvaluateSession& session,
                         std::string& outError,
                         JobSystem* jobs) {
    session = EvaluateSession{};
    session.op = op;
    outError.clear();

    // Floating Origin rebase: prevent Float32 vertex collapse when small operands sit far from origin.
    f64 bMin[3] = {1e308, 1e308, 1e308};
    f64 bMax[3] = {-1e308, -1e308, -1e308};
    bool anyPt = false;
    auto scanParts = [&](std::span<const RawPart> parts) {
        for (const auto& p : parts) {
            const auto& m = p.matrix;
            const size_t nFloats = static_cast<size_t>(p.vertexCount) * 3;
            for (size_t i = 0; i + 2 < nFloats; i += 3) {
                const f64 x = p.positions[i], y = p.positions[i + 1], z = p.positions[i + 2];
                const f64 wx = p.hasMatrix ? (m[0] * x + m[4] * y + m[8] * z + m[12]) : x;
                const f64 wy = p.hasMatrix ? (m[1] * x + m[5] * y + m[9] * z + m[13]) : y;
                const f64 wz = p.hasMatrix ? (m[2] * x + m[6] * y + m[10] * z + m[14]) : z;
                if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;
                bMin[0] = std::min(bMin[0], wx); bMax[0] = std::max(bMax[0], wx);
                bMin[1] = std::min(bMin[1], wy); bMax[1] = std::max(bMax[1], wy);
                bMin[2] = std::min(bMin[2], wz); bMax[2] = std::max(bMax[2], wz);
                anyPt = true;
            }
        }
    };
    scanParts(partsA);
    scanParts(partsB);
    if (anyPt) {
        const f64 ext = std::max({bMax[0] - bMin[0], bMax[1] - bMin[1], bMax[2] - bMin[2]});
        const f64 maxAbs = std::max({std::abs(bMin[0]), std::abs(bMax[0]),
                                     std::abs(bMin[1]), std::abs(bMax[1]),
                                     std::abs(bMin[2]), std::abs(bMax[2])});
        if (ext > 0.0 && maxAbs * 1.1920928955078125e-7 > ext * 1e-4) {
            session.hasLocalOrigin = true;
            session.localOrigin = {0.5 * (bMin[0] + bMax[0]), 0.5 * (bMin[1] + bMax[1]), 0.5 * (bMin[2] + bMax[2])};
        }
    }
    const std::array<f64, 3>* originPtr = session.hasLocalOrigin ? &session.localOrigin : nullptr;

    const bool usePreA = (!session.hasLocalOrigin && !prepreparedA.empty() && !partsBoundsOverlap(partsA));
    const bool usePreB = (!session.hasLocalOrigin && !prepreparedB.empty() && !partsBoundsOverlap(partsB));

    auto countFaces = [](std::span<const RawPart> parts) -> u32 {
        u32 total = 0;
        for (const auto& p : parts) total += p.indexCount / 3u;
        return total;
    };

    FlatRawMesh rawA, rawB;
    if (!usePreA) {
        rawA = resolveOperandPartsOrigin(partsA, originPtr);
        if (!validateRawMesh(rawA, "Operand A", outError)) return false;
    }
    if (!usePreB) {
        rawB = resolveOperandPartsOrigin(partsB, originPtr);
        if (!validateRawMesh(rawB, "Operand B", outError)) return false;
    }

    const u32 facesA = usePreA ? countFaces(partsA) : static_cast<u32>(rawA.indices.size() / 3);
    const u32 facesB = usePreB ? countFaces(partsB) : static_cast<u32>(rawB.indices.size() / 3);

    RefinedOperand refA, refB;
    if (!usePreA) refA = refineBooleanOperand(rawA, facesB);
    if (!usePreB) refB = refineBooleanOperand(rawB, facesA);

    const f64 startPrep = nowMs();
    bool deserializedA = false, deserializedB = false;

    auto prepA = [&]() -> bool {
        if (usePreA && !refA.active) {
            if (deserializePreparedMesh(prepreparedA, session.A)) {
                deserializedA = true;
                return true;
            }
            rawA = resolveOperandPartsOrigin(partsA, originPtr);
            if (!validateRawMesh(rawA, "Operand A", outError)) return false;
            refA = refineBooleanOperand(rawA, facesB);
        }
        if (refA.active) {
            return prepareMeshFlatD(refA.positions.data(), static_cast<u32>(refA.positions.size() / 3),
                                    refA.indices.data(), static_cast<u32>(refA.indices.size()),
                                    refA.materials.data(), session.A, true);
        }
        return prepareMeshFlat(rawA.positions.data(), static_cast<u32>(rawA.positions.size() / 3),
                               rawA.indices.data(), static_cast<u32>(rawA.indices.size()),
                               rawA.faceMaterials.empty() ? nullptr : rawA.faceMaterials.data(),
                               session.A, true);
    };

    auto prepB = [&]() -> bool {
        if (usePreB && !refB.active) {
            if (deserializePreparedMesh(prepreparedB, session.B)) {
                deserializedB = true;
                return true;
            }
            rawB = resolveOperandPartsOrigin(partsB, originPtr);
            if (!validateRawMesh(rawB, "Operand B", outError)) return false;
            refB = refineBooleanOperand(rawB, facesA);
        }
        if (refB.active) {
            return prepareMeshFlatD(refB.positions.data(), static_cast<u32>(refB.positions.size() / 3),
                                    refB.indices.data(), static_cast<u32>(refB.indices.size()),
                                    refB.materials.data(), session.B, true);
        }
        return prepareMeshFlat(rawB.positions.data(), static_cast<u32>(rawB.positions.size() / 3),
                               rawB.indices.data(), static_cast<u32>(rawB.indices.size()),
                               rawB.faceMaterials.empty() ? nullptr : rawB.faceMaterials.data(),
                               session.B, true);
    };

    bool okA = false, okB = false;
    if (jobs && jobs->threadCount() > 1u && !usePreA && !usePreB && (facesA + facesB >= 1024u)) {
        jobs->parallelFor(2u, 1u, [&](u32 b, u32 e) {
            for (u32 side = b; side < e; ++side) {
                if (side == 0) okA = prepA();
                else okB = prepB();
            }
        });
        session.preparationWorkers = 2u;
    } else {
        okA = prepA();
        okB = prepB();
        session.preparationWorkers = (remotePreparedUsed && (deserializedA || deserializedB)) ? 2u : 1u;
    }
    session.preflightWallMs = nowMs() - startPrep;

    if (!okA || !okB) {
        if (outError.empty()) outError = "Boolean mesh preparation failed";
        return false;
    }

    if (refA.active) {
        for (u32& sf : session.A.sourceFaces) sf = refA.sources[sf];
        session.A.stats.refinedFrom = refA.originalFaces;
        session.refinedA = true;
    }
    if (refB.active) {
        for (u32& sf : session.B.sourceFaces) sf = refB.sources[sf];
        session.B.stats.refinedFrom = refB.originalFaces;
        session.refinedB = true;
    }

    if ((facesA > 0 && session.A.faceCount == 0) || (facesB > 0 && session.B.faceCount == 0)) {
        outError = "Boolean operand collapsed during mesh preparation";
        return false;
    }

    if (session.A.faceCount == 0 || session.B.faceCount == 0) {
        session.emptyEarlyReturn = true;
        return true;
    }

    const Bounds3 ba = computeBoundsD(session.A.pos);
    const Bounds3 bb = computeBoundsD(session.B.pos);
    const bool separate = ba.maxx < bb.minx || bb.maxx < ba.minx ||
                          ba.maxy < bb.miny || bb.maxy < ba.miny ||
                          ba.maxz < bb.minz || bb.maxz < ba.minz;
    const bool cleanA = !session.A.stats.boundaryEdges && !session.A.stats.nonManifoldEdges &&
                        !session.A.stats.windingConflicts && !session.A.stats.shellNestingAmbiguous;
    const bool cleanB = !session.B.stats.boundaryEdges && !session.B.stats.nonManifoldEdges &&
                        !session.B.stats.windingConflicts && !session.B.stats.shellNestingAmbiguous;
    if (separate && cleanA && cleanB) {
        session.disjointEarlyReturn = true;
        return true;
    }

    const u64 totalTris = static_cast<u64>(session.A.triCount()) + static_cast<u64>(session.B.triCount());
    if (wantGpuFilter && totalTris >= 32768u && totalTris <= 4ULL * 1024ULL * 1024ULL) {
        session.gridBoxes = computeBooleanGridBoxes(session.A, session.B);
        session.hasGridBoxes = true;
    }
    return true;
}

BooleanResult finishBooleanSession(EvaluateSession& session,
                                   const GpuFilterInput* gpuFilter,
                                   std::span<const f32> cagePoints,
                                   std::span<const u32> cageLines,
                                   std::span<const f64> cagePointsF64) {
    BooleanResult result{};
    const f64 started = nowMs();

    const PreparedMesh& A = session.A;
    const PreparedMesh& B = session.B;
    const Op op = session.op;

    EvalRawOutput raw{};
    if (session.emptyEarlyReturn) {
        const PreparedMesh* take = nullptr;
        if (op == Op::Union) take = A.faceCount ? &A : &B;
        else if (op == Op::Difference && !B.faceCount) take = &A;
        const bool bad = take && (take->stats.nonManifoldEdges || take->stats.windingConflicts || take->stats.shellNestingAmbiguous);
        if (take) {
            raw.positions = take->pos;
            raw.indices = take->triV;
            raw.triangleMaterials = take->faceMaterial;
            raw.triangleSources.resize(take->sourceFaces.size());
            const i32 sgn = (take == &A) ? +1 : -1;
            for (size_t i = 0; i < take->sourceFaces.size(); ++i) {
                raw.triangleSources[i] = sgn * static_cast<i32>(take->sourceFaces[i] + 1u);
            }
        }
        raw.ambiguous = bad;
        raw.topologyValid = !bad;
    } else if (session.disjointEarlyReturn) {
        std::vector<const PreparedMesh*> parts;
        if (op == Op::Union) { parts.push_back(&A); parts.push_back(&B); }
        else if (op == Op::Difference) { parts.push_back(&A); }
        size_t totalVerts = 0, totalIdx = 0;
        for (const auto* q : parts) {
            totalVerts += q->pos.size();
            totalIdx += q->triV.size();
        }
        raw.positions.resize(totalVerts);
        raw.indices.resize(totalIdx);
        raw.triangleMaterials.resize(totalIdx / 3);
        raw.triangleSources.resize(totalIdx / 3);
        size_t v = 0, f = 0;
        for (const auto* q : parts) {
            std::copy(q->pos.begin(), q->pos.end(), raw.positions.begin() + static_cast<std::ptrdiff_t>(v));
            const u32 vOff = static_cast<u32>(v / 3);
            for (size_t i = 0; i < q->triV.size(); ++i) raw.indices[f + i] = q->triV[i] + vOff;
            std::copy(q->faceMaterial.begin(), q->faceMaterial.end(),
                      raw.triangleMaterials.begin() + static_cast<std::ptrdiff_t>(f / 3));
            const i32 sgn = (q == &A) ? +1 : -1;
            for (u32 i = 0; i < q->faceCount; ++i) {
                raw.triangleSources[f / 3 + i] = sgn * static_cast<i32>(q->sourceFaces[i] + 1u);
            }
            v += q->pos.size();
            f += q->triV.size();
        }
        raw.ambiguous = false;
        raw.topologyValid = true;
        raw.disjointBounds = true;
    } else {
        FilterUnpacked unpacked{};
        const FilterUnpacked* filterPtr = nullptr;
        if (gpuFilter && gpuFilter->maskA && gpuFilter->maskB) {
            unpacked.frame = gpuFilter->frame;
            unpackBitmask(gpuFilter->maskA, gpuFilter->maskAWords, A.triCount(), unpacked.idsA);
            unpackBitmask(gpuFilter->maskB, gpuFilter->maskBWords, B.triCount(), unpacked.idsB);
            unpacked.activeA = gpuFilter->activeA ? gpuFilter->activeA : (session.hasGridBoxes ? &session.gridBoxes.activeA : nullptr);
            unpacked.activeB = gpuFilter->activeB ? gpuFilter->activeB : (session.hasGridBoxes ? &session.gridBoxes.activeB : nullptr);
            unpacked.inputTriangles = A.triCount() + B.triCount();
            unpacked.candidateTriangles = static_cast<u32>(unpacked.idsA.size() + unpacked.idsB.size());
            unpacked.readbackBytes = gpuFilter->readbackBytes;
            unpacked.filterMs = gpuFilter->filterMs;
            filterPtr = &unpacked;
        }
        raw = evaluatePreparedInternal(A, B, op, filterPtr);
        if (A.stats.boundaryEdges || A.stats.nonManifoldEdges ||
            B.stats.boundaryEdges || B.stats.nonManifoldEdges) {
            raw.hasInputDefects = true;
            raw.inputDefects = collectBooleanDefectsD(A.pos, A.triV);
            auto defB = collectBooleanDefectsD(B.pos, B.triV);
            for (auto& kv : defB) raw.inputDefects[kv.first] = kv.second;
        }
    }

    result.rc = raw.ambiguous ? 2 : (raw.indices.empty() ? 1 : 0);

    // Populate report diagnostics
    auto& rep = result.report;
    rep.usedGpuFilter = raw.discovery.usedGpuFilter;
    rep.gpuInputTriangles = raw.discovery.gpuInputTriangles;
    rep.gpuCandidateTriangles = raw.discovery.gpuCandidateTriangles;
    rep.gpuReadbackBytes = raw.discovery.gpuReadbackBytes;
    rep.gpuFilterMs = raw.discovery.gpuFilterMs;
    rep.crossingSeamVertices = raw.crossingSeamVertices;
    rep.topologyValid = raw.topologyValid;
    rep.ambiguous = raw.ambiguous;
    rep.disjointBounds = raw.disjointBounds;
    rep.grid = raw.discovery.g;
    rep.pairClass = raw.discovery.g ? raw.discovery.cls : -1;
    rep.rasterMode = raw.discovery.g ? raw.discovery.mode : -1;
    rep.p32 = raw.discovery.p32;
    rep.uniquePairs = raw.discovery.uniquePairs;
    rep.aabbPairs = raw.discovery.aabbPairs;
    rep.facePairs = raw.discovery.facePairs;
    rep.exactPairs = raw.discovery.exactPairs;
    rep.segmentHits = raw.discovery.segmentHits;
    rep.coplanarPairs = raw.discovery.coplanarPairs;
    rep.coplanarSuppressed = raw.discovery.coplanarSuppressed;
    rep.cutFaces = raw.cutFaces;
    rep.bandPieces = raw.bandPieces;
    rep.classifierQueries = raw.classifierQueries;
    rep.twoSidedPieces = raw.twoSidedPieces;
    rep.preflightA = A.stats;
    rep.preflightB = B.stats;
    rep.preparationWorkers = session.preparationWorkers;
    rep.preflightMs = session.preflightWallMs;
    rep.patchCacheMs = raw.patchCacheMs;
    rep.discoveryMs = raw.discoveryMs;
    rep.canonicalizeMs = raw.canonicalizeMs;
    rep.splitMs = raw.splitMs;
    rep.classifyMs = raw.classifyMs;
    rep.bandGraphMs = raw.bandMs;
    rep.assemblyMs = raw.assemblyMs;
    rep.backendMs = raw.canonicalizeMs + raw.splitMs + raw.faceTopoMs + raw.classifyMs + raw.bandMs + raw.assemblyMs;
    rep.totalMs = raw.totalEvalMs + session.preflightWallMs;

    // Convert to Float32 & run topology post-check / cleanup
    const f64 tPost0 = nowMs();
    const bool expectsClosed = !A.stats.boundaryEdges && !B.stats.boundaryEdges;
    rep.expectsClosed = expectsClosed;

    std::vector<f32> posF(raw.positions.size());
    for (size_t i = 0; i < raw.positions.size(); ++i) posF[i] = static_cast<f32>(raw.positions[i]);
    result.seamPositions.resize(raw.seamPositions.size());
    for (size_t i = 0; i < raw.seamPositions.size(); ++i) result.seamPositions[i] = static_cast<f32>(raw.seamPositions[i]);
    result.seamIndices = std::move(raw.seamIndices);

    CleanFloatResult cleaned{};
    bool cleanOk = false;
    if (raw.hasInputDefects) {
        cleanOk = inheritedBooleanMesh(posF, raw.indices, raw.triangleMaterials, raw.triangleSources, raw.inputDefects, cleaned);
    } else {
        cleanOk = cleanBooleanFloatMesh(posF, raw.indices, expectsClosed, raw.triangleMaterials, raw.triangleSources, cleaned, result.error);
    }
    if (!cleanOk) {
        result.ok = false;
        if (result.error.empty()) result.error = "Boolean Float32 cleanup failed";
        return result;
    }

    const bool transferTrusted = cleaned.check.hasInheritedDefects
        ? (cleaned.check.newDefectCount == 0)
        : (cleaned.check.nonManifoldEdges == 0 && (!expectsClosed || cleaned.check.topologyValid));

    rep.postprocessMs = nowMs() - tPost0;
    rep.orientationWarnings = cleaned.check.orientationWarnings;
    rep.newDefectCount = cleaned.check.newDefectCount;
    rep.inheritedDefects = cleaned.check.inheritedDefects;
    rep.transferTrusted = transferTrusted;
    rep.trusted = rep.topologyValid && !rep.ambiguous && transferTrusted;
    rep.watertight = !cleaned.check.boundaryEdges && !cleaned.check.nonManifoldEdges && !cleaned.check.orientationWarnings;
    rep.empty = cleaned.indices.empty();
    rep.postTransfer = cleaned.check;

    result.positions = std::move(cleaned.positions);
    result.indices = std::move(cleaned.indices);
    result.faceMaterials = std::move(cleaned.triangleMaterials);
    result.triangleSources = std::move(cleaned.triangleSources);
    result.hasLocalOrigin = session.hasLocalOrigin;
    result.localOrigin = session.localOrigin;
    rep.hasLocalOrigin = session.hasLocalOrigin;
    rep.localOrigin = session.localOrigin;

    if (rep.trusted && !result.indices.empty()) {
        const f64 tDisp0 = nowMs();
        std::vector<f32> shiftedCage;
        std::span<const f32> dispCagePts = cagePoints;
        if (!cagePointsF64.empty()) {
            shiftedCage.resize(cagePointsF64.size());
            const f64 ox = session.hasLocalOrigin ? session.localOrigin[0] : 0.0;
            const f64 oy = session.hasLocalOrigin ? session.localOrigin[1] : 0.0;
            const f64 oz = session.hasLocalOrigin ? session.localOrigin[2] : 0.0;
            for (size_t ci = 0; ci + 2 < cagePointsF64.size(); ci += 3) {
                shiftedCage[ci + 0] = static_cast<f32>(cagePointsF64[ci + 0] - ox);
                shiftedCage[ci + 1] = static_cast<f32>(cagePointsF64[ci + 1] - oy);
                shiftedCage[ci + 2] = static_cast<f32>(cagePointsF64[ci + 2] - oz);
            }
            dispCagePts = shiftedCage;
        } else if (session.hasLocalOrigin && !cagePoints.empty()) {
            shiftedCage.resize(cagePoints.size());
            for (size_t ci = 0; ci + 2 < cagePoints.size(); ci += 3) {
                shiftedCage[ci + 0] = static_cast<f32>(static_cast<f64>(cagePoints[ci + 0]) - session.localOrigin[0]);
                shiftedCage[ci + 1] = static_cast<f32>(static_cast<f64>(cagePoints[ci + 1]) - session.localOrigin[1]);
                shiftedCage[ci + 2] = static_cast<f32>(static_cast<f64>(cagePoints[ci + 2]) - session.localOrigin[2]);
            }
            dispCagePts = shiftedCage;
        }
        const std::vector<u32>* rcPtr = cleaned.check.repeatCorners.empty() ? nullptr : &cleaned.check.repeatCorners;
        result.displayEdges = booleanDisplayEdges(result.positions, result.indices,
                                                  dispCagePts, cageLines,
                                                  result.seamPositions, result.seamIndices, rcPtr);
        rep.displayEdgeMs = nowMs() - tDisp0;
    }

    result.ok = true;
    (void)started;
    return result;
}

BooleanResult evaluateBoolean3D(Op op,
                                std::span<const RawPart> partsA,
                                std::span<const RawPart> partsB,
                                std::span<const f32> cagePoints,
                                std::span<const u32> cageLines,
                                JobSystem* jobs) {
    EvaluateSession session{};
    std::string err;
    if (!beginBooleanSession(op, partsA, partsB, {}, {}, false, false, session, err, jobs)) {
        BooleanResult res{};
        res.ok = false;
        res.error = std::move(err);
        return res;
    }
    return finishBooleanSession(session, nullptr, cagePoints, cageLines);
}

} // namespace frame::cad::boolean_kernel
