#include "geometry/uv_tools.hpp"

#include "geometry/mesh_edit.hpp"
#include "geometry/clearance_kernel.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/position_index.hpp"
#include "io/gzip_codec.hpp"
#include <charconv>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame::uv_tools {

bool projectMeshUv(std::span<const Vec3f> positions, std::span<const u32> indices,
                   std::span<const Vec2f> uv, bool perCorner, Vec3d origin,
                   std::span<const SplineCageData> patches, std::vector<ProjectedPatch>& out) {
    out.clear();
    if (patches.empty() || uv.size() != (perCorner ? indices.size() : positions.size())) return false;
    clearance::SurfaceProjector projector;
    if (!projector.build(positions, indices)) return false;
    ExpansionBudget heap{ExpansionBudget::remainingBytes()};
    std::vector<std::string_view> keys;
    if (!heap.reserve(out, patches.size())) return false;
    for (const auto& cage : patches) {
        auto& table = out.emplace_back();
        if (cage.sourceCells.empty() || !heap.reserve(table, cage.sourceCells.size())) return false;
        for (const auto& cell : cage.sourceCells) {
            auto& row = table.emplace_back();
            if (cell.loops.empty() || cell.loops.front().empty()) continue;
            const auto& loop = cell.loops.front();
            if (!heap.reserve(row.uv, loop.size()) || !heap.grow(keys, loop.size())) return false;
            keys.clear();
            Vec3d center{};
            size_t keyBytes = loop.size() - 1;
            const auto point = [&](SplineCellEdgeRef ref) {
                const auto& e = cage.segments[ref.edge];
                return cage.vertices[ref.reversed ? e.b : e.a].pos - origin;
            };
            for (auto ref : loop) {
                if (ref.edge >= cage.segments.size()) return false;
                const auto& e = cage.segments[ref.edge];
                if (e.a >= cage.vertices.size() || e.b >= cage.vertices.size() ||
                    e.id.size() > row.key.max_size() - keyBytes) return false;
                center = center + point(ref);
                keys.emplace_back(e.id);
                keyBytes += e.id.size();
            }
            if (!heap.take(keyBytes)) return false;
            row.key.reserve(keyBytes);
            std::sort(keys.begin(), keys.end());
            for (auto id : keys) {
                if (!row.key.empty()) row.key += '|';
                row.key += id;
            }
            const auto size = static_cast<f64>(loop.size());
            center = {center.x / size, center.y / size, center.z / size};
            for (auto ref : loop) {
                // Move just inside the cell to select the correct side of a UV seam.
                Vec3d w;
                const auto f = projector.nearest(point(ref) * .995 + center * .005, w);
                if (f == kInvalidU32) return false;
                const auto corner = [&](size_t k) {
                    const size_t i = size_t(f) * 3 + k;
                    return uv[perCorner ? i : indices[i]];
                };
                const auto a = corner(0), b = corner(1), c = corner(2);
                row.uv.push_back({w.x * a.x + w.y * b.x + w.z * c.x,
                                  w.x * a.y + w.y * b.y + w.z * c.y});
            }
        }
    }
    return true;
}


namespace {

bool validUvInputMesh(const CanonicalMesh& mesh, bool checkUvs = false) {
    const size_t nv = mesh.positions.size();
    const size_t tc = mesh.indices.size() / 3u;
    if (nv == 0u || tc == 0u) return false;
    if (checkUvs && mesh.uvs.size() != nv) return false;
    for (size_t c = 0; c < tc * 3u; ++c) {
        const u32 vi = mesh.indices[c];
        if (vi >= nv) return false;
        const Vec3f& p = mesh.positions[vi];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        if (checkUvs) {
            const Vec2f& uv = mesh.uvs[vi];
            if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
        }
    }
    return true;
}

bool allCornerUvsFinite(const std::vector<Vec2f>& uvs) {
    for (const Vec2f& uv : uvs) {
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
    }
    return true;
}

void finalizeCornerUvs(CanonicalMesh& mesh, const std::vector<Vec2f>& cornerUvs) {
    mesh.hasAuthoredUv = true;
    mesh.computeCreaseNormals(cornerUvs);
    mesh.recomputeBounds();
}

void fixWrapSeam(Vec2f& uv0, Vec2f& uv1, Vec2f& uv2) {
    const f32 minU = std::min({uv0.x, uv1.x, uv2.x});
    const f32 maxU = std::max({uv0.x, uv1.x, uv2.x});
    if (maxU - minU > 0.5f) {
        if (uv0.x < 0.5f) uv0.x += 1.0f;
        if (uv1.x < 0.5f) uv1.x += 1.0f;
        if (uv2.x < 0.5f) uv2.x += 1.0f;
    }
}

void buildOrthoBasisFromNormal(Vec3f n, Vec3f& outU, Vec3f& outV) {
    n = normalize(n);
    const Vec3f ref = (std::abs(n.y) < 0.9f) ? Vec3f{0.0f, 1.0f, 0.0f} : Vec3f{1.0f, 0.0f, 0.0f};
    outU = normalize(cross(ref, n));
    outV = normalize(cross(n, outU));
}

struct Island2D {
    std::vector<u32>   tris;
    std::vector<Vec2f> cornerUvs; // 3 * tris.size() in local [0..w, 0..h] space
    f32                width  = 0.0f;
    f32                height = 0.0f;
    f32                packX  = 0.0f;
    f32                packY  = 0.0f;
};

// Shelf packer test: returns true if all islands fit inside [0..1]^2 at given `scale` & `margin`
bool tryPackIslands(std::vector<Island2D>& islands, const std::vector<size_t>& sortedOrder, f32 scale, f32 margin) {
    f32 curX = margin;
    f32 curY = margin;
    f32 shelfH = 0.0f;
    const f32 limit = 1.0f - margin;

    for (size_t idx : sortedOrder) {
        auto& isl = islands[idx];
        const f32 w = isl.width * scale;
        const f32 h = isl.height * scale;
        if (w > limit - margin || h > limit - margin) return false;

        if (curX + w > limit + 1e-6f) {
            curX   = margin;
            curY  += shelfH + margin;
            shelfH = 0.0f;
        }
        if (curY + h > limit + 1e-6f) return false;
        isl.packX = curX;
        isl.packY = curY;
        curX   += w + margin;
        shelfH  = std::max(shelfH, h);
    }
    return true;
}

bool packIslandLayout(std::vector<Island2D>& islands,
                      const std::vector<size_t>& order,
                      f32 requestedMargin,
                      f32& outScale) {
    if (islands.empty() || !std::isfinite(requestedMargin)) return false;
    f32 totalBoxArea = 0.0f;
    f32 maxDim = 1e-5f;
    for (const auto& isl : islands) {
        if (!std::isfinite(isl.width) || !std::isfinite(isl.height)) return false;
        totalBoxArea += isl.width * isl.height;
        maxDim = std::max({maxDim, isl.width, isl.height});
    }
    f32 effMargin = std::clamp(requestedMargin, 0.001f, 0.05f);
    if (islands.size() > 1u) {
        const f32 gridN = std::ceil(std::sqrt(static_cast<f32>(islands.size())));
        effMargin = std::min(effMargin, 0.25f / (gridN + 1.0f));
    }
    f32 hi = std::min(1.0f / std::max(std::sqrt(std::max(totalBoxArea, 1e-8f)), 1e-4f),
                      (1.0f - 2.0f * effMargin) / maxDim);
    if (!std::isfinite(hi) || !(hi > 0.0f)) return false;
    f32 lo = hi * 0.01f;
    while (!tryPackIslands(islands, order, lo, effMargin) && lo > 1e-8f) lo *= 0.5f;
    while (!tryPackIslands(islands, order, lo, effMargin) && effMargin > 1e-6f) {
        effMargin *= 0.5f;
        hi = std::min(1.0f / std::max(std::sqrt(std::max(totalBoxArea, 1e-8f)), 1e-4f),
                      (1.0f - 2.0f * effMargin) / maxDim);
        lo = hi * 0.01f;
        while (!tryPackIslands(islands, order, lo, effMargin) && lo > 1e-8f) lo *= 0.5f;
    }
    if (!tryPackIslands(islands, order, lo, effMargin)) {
        effMargin = 0.0f;
        while (!tryPackIslands(islands, order, lo, effMargin) && lo > 1e-9f) lo *= 0.5f;
        if (!tryPackIslands(islands, order, lo, effMargin)) return false;
    }
    for (int iter = 0; iter < 18; ++iter) {
        const f32 mid = 0.5f * (lo + hi);
        if (tryPackIslands(islands, order, mid, effMargin)) lo = mid;
        else                                                hi = mid;
    }
    if (!tryPackIslands(islands, order, lo, effMargin)) return false;
    outScale = lo;
    return true;
}

} // namespace

bool projectUvBox(CanonicalMesh& mesh, f32 cubeSize) {
    if (!std::isfinite(cubeSize) || !validUvInputMesh(mesh)) return false;
    const size_t tc = mesh.indices.size() / 3;
    const f32 invSize = 1.0f / std::max(cubeSize, 1e-5f);

    std::vector<Vec2f> cornerUvs(tc * 3);
    for (size_t t = 0; t < tc; ++t) {
        const Vec3f& a = mesh.positions[mesh.indices[t * 3 + 0]];
        const Vec3f& b = mesh.positions[mesh.indices[t * 3 + 1]];
        const Vec3f& c = mesh.positions[mesh.indices[t * 3 + 2]];
        const Vec3f n = cross(b - a, c - a);
        const f32 ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);

        auto projPt = [&](Vec3f p) -> Vec2f {
            if (ax >= ay && ax >= az) {
                return {(n.x >= 0.0f ? -p.z : p.z) * invSize, p.y * invSize};
            } else if (ay >= ax && ay >= az) {
                return {p.x * invSize, (n.y >= 0.0f ? -p.z : p.z) * invSize};
            } else {
                return {(n.z >= 0.0f ? p.x : -p.x) * invSize, p.y * invSize};
            }
        };
        cornerUvs[t * 3 + 0] = projPt(a);
        cornerUvs[t * 3 + 1] = projPt(b);
        cornerUvs[t * 3 + 2] = projPt(c);
    }
    if (!allCornerUvsFinite(cornerUvs)) return false;
    finalizeCornerUvs(mesh, cornerUvs);
    return true;
}

bool projectUvPlanar(CanonicalMesh& mesh, u8 axisOrBestFit) {
    if (!validUvInputMesh(mesh)) return false;
    const size_t tc = mesh.indices.size() / 3;

    Vec3d n{0.0, 0.0, 1.0};
    if (axisOrBestFit == 0) n = {1.0, 0.0, 0.0};
    else if (axisOrBestFit == 1) n = {0.0, 1.0, 0.0};
    else if (axisOrBestFit == 2) n = {0.0, 0.0, 1.0};
    else {
        Vec3d nSum{0.0, 0.0, 0.0};
        for (size_t t = 0; t < tc; ++t) {
            const Vec3f& af = mesh.positions[mesh.indices[t * 3 + 0]];
            const Vec3f& bf = mesh.positions[mesh.indices[t * 3 + 1]];
            const Vec3f& cf = mesh.positions[mesh.indices[t * 3 + 2]];
            const Vec3d a{af.x, af.y, af.z};
            const Vec3d b{bf.x, bf.y, bf.z};
            const Vec3d c{cf.x, cf.y, cf.z};
            nSum = nSum + cross(b - a, c - a);
        }
        const f64 nLen2 = dot(nSum, nSum);
        n = (std::isfinite(nLen2) && nLen2 > 1e-12) ? (nSum * (1.0 / std::sqrt(nLen2))) : Vec3d{0.0, 1.0, 0.0};
    }

    const Vec3d ref = (std::abs(n.y) < 0.9) ? Vec3d{0.0, 1.0, 0.0} : Vec3d{1.0, 0.0, 0.0};
    Vec3d uAx = cross(ref, n);
    uAx = uAx * (1.0 / std::max(length(uAx), 1e-30));
    Vec3d vAx = cross(n, uAx);
    vAx = vAx * (1.0 / std::max(length(vAx), 1e-30));

    std::vector<f64> rawU(tc * 3), rawV(tc * 3);
    f64 mnX = +std::numeric_limits<f64>::infinity();
    f64 mnY = +std::numeric_limits<f64>::infinity();
    f64 mxX = -std::numeric_limits<f64>::infinity();
    f64 mxY = -std::numeric_limits<f64>::infinity();
    for (size_t c = 0; c < tc * 3; ++c) {
        const Vec3f& pf = mesh.positions[mesh.indices[c]];
        const Vec3d p{pf.x, pf.y, pf.z};
        const f64 u = dot(p, uAx);
        const f64 v = dot(p, vAx);
        if (!std::isfinite(u) || !std::isfinite(v)) return false;
        rawU[c] = u;
        rawV[c] = v;
        mnX = std::min(mnX, u); mnY = std::min(mnY, v);
        mxX = std::max(mxX, u); mxY = std::max(mxY, v);
    }
    const f64 span = std::max({mxX - mnX, mxY - mnY, 1e-5});
    if (!std::isfinite(span) || !(span > 0.0)) return false;
    const f64 invS = 0.96 / span;
    std::vector<Vec2f> cornerUvs(tc * 3);
    for (size_t c = 0; c < tc * 3; ++c) {
        cornerUvs[c] = {
            static_cast<f32>(0.02 + (rawU[c] - mnX) * invS),
            static_cast<f32>(0.02 + (rawV[c] - mnY) * invS)
        };
    }
    if (!allCornerUvsFinite(cornerUvs)) return false;
    finalizeCornerUvs(mesh, cornerUvs);
    return true;
}

bool projectUvCylindrical(CanonicalMesh& mesh, u8 axis) {
    if (!validUvInputMesh(mesh)) return false;
    const size_t tc = mesh.indices.size() / 3;
    Vec3d bMin{+std::numeric_limits<f64>::infinity(), +std::numeric_limits<f64>::infinity(), +std::numeric_limits<f64>::infinity()};
    Vec3d bMax{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    for (size_t c = 0; c < tc * 3; ++c) {
        const Vec3f& p = mesh.positions[mesh.indices[c]];
        bMin.x = std::min(bMin.x, static_cast<f64>(p.x));
        bMin.y = std::min(bMin.y, static_cast<f64>(p.y));
        bMin.z = std::min(bMin.z, static_cast<f64>(p.z));
        bMax.x = std::max(bMax.x, static_cast<f64>(p.x));
        bMax.y = std::max(bMax.y, static_cast<f64>(p.y));
        bMax.z = std::max(bMax.z, static_cast<f64>(p.z));
    }
    const Vec3d c = (bMin + bMax) * 0.5;
    const Vec3d ext = bMax - bMin;

    auto mapPt = [&](Vec3f pf) -> Vec2f {
        const Vec3d r = Vec3d{pf.x, pf.y, pf.z} - c;
        f64 px = r.x, py = r.y, pz = r.z, hSpan = std::max(ext.y, 1e-4);
        if (axis == 0) { px = r.y; py = r.x; pz = r.z; hSpan = std::max(ext.x, 1e-4); }
        else if (axis == 2) { px = r.x; py = r.z; pz = r.y; hSpan = std::max(ext.z, 1e-4); }
        const f64 u = std::atan2(pz, px) / (2.0 * kPiD) + 0.5;
        const f64 v = py / hSpan + 0.5;
        return {static_cast<f32>(u), static_cast<f32>(v)};
    };

    std::vector<Vec2f> cornerUvs(tc * 3);
    for (size_t t = 0; t < tc; ++t) {
        Vec2f uv0 = mapPt(mesh.positions[mesh.indices[t * 3 + 0]]);
        Vec2f uv1 = mapPt(mesh.positions[mesh.indices[t * 3 + 1]]);
        Vec2f uv2 = mapPt(mesh.positions[mesh.indices[t * 3 + 2]]);
        fixWrapSeam(uv0, uv1, uv2);
        cornerUvs[t * 3 + 0] = uv0;
        cornerUvs[t * 3 + 1] = uv1;
        cornerUvs[t * 3 + 2] = uv2;
    }
    if (!allCornerUvsFinite(cornerUvs)) return false;
    finalizeCornerUvs(mesh, cornerUvs);
    return true;
}

bool projectUvSpherical(CanonicalMesh& mesh, u8 axis) {
    if (!validUvInputMesh(mesh)) return false;
    const size_t tc = mesh.indices.size() / 3;
    Vec3d bMin{+std::numeric_limits<f64>::infinity(), +std::numeric_limits<f64>::infinity(), +std::numeric_limits<f64>::infinity()};
    Vec3d bMax{-std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity(), -std::numeric_limits<f64>::infinity()};
    for (size_t c = 0; c < tc * 3; ++c) {
        const Vec3f& p = mesh.positions[mesh.indices[c]];
        bMin.x = std::min(bMin.x, static_cast<f64>(p.x));
        bMin.y = std::min(bMin.y, static_cast<f64>(p.y));
        bMin.z = std::min(bMin.z, static_cast<f64>(p.z));
        bMax.x = std::max(bMax.x, static_cast<f64>(p.x));
        bMax.y = std::max(bMax.y, static_cast<f64>(p.y));
        bMax.z = std::max(bMax.z, static_cast<f64>(p.z));
    }
    const Vec3d c = (bMin + bMax) * 0.5;

    auto mapPt = [&](Vec3f pf) -> Vec2f {
        const Vec3d d = Vec3d{pf.x, pf.y, pf.z} - c;
        const f64 len = length(d);
        const Vec3d r = (std::isfinite(len) && len > 0.0) ? (d * (1.0 / len)) : Vec3d{0.0, 1.0, 0.0};
        f64 px = r.x, py = r.y, pz = r.z;
        if (axis == 0) { px = r.y; py = r.x; pz = r.z; }
        else if (axis == 2) { px = r.x; py = r.z; pz = r.y; }
        const f64 u = std::atan2(pz, px) / (2.0 * kPiD) + 0.5;
        const f64 v = std::asin(std::clamp(py, -1.0, 1.0)) / kPiD + 0.5;
        return {static_cast<f32>(u), static_cast<f32>(v)};
    };

    std::vector<Vec2f> cornerUvs(tc * 3);
    for (size_t t = 0; t < tc; ++t) {
        Vec2f uv0 = mapPt(mesh.positions[mesh.indices[t * 3 + 0]]);
        Vec2f uv1 = mapPt(mesh.positions[mesh.indices[t * 3 + 1]]);
        Vec2f uv2 = mapPt(mesh.positions[mesh.indices[t * 3 + 2]]);
        fixWrapSeam(uv0, uv1, uv2);
        cornerUvs[t * 3 + 0] = uv0;
        cornerUvs[t * 3 + 1] = uv1;
        cornerUvs[t * 3 + 2] = uv2;
    }
    if (!allCornerUvsFinite(cornerUvs)) return false;
    finalizeCornerUvs(mesh, cornerUvs);
    return true;
}

bool unwrapUvSmart(CanonicalMesh& mesh, const UvUnwrapParams& params) {
    if (!std::isfinite(params.angleLimitDeg) || !std::isfinite(params.islandMargin) || !validUvInputMesh(mesh)) return false;
    const size_t tc = mesh.indices.size() / 3;

    const auto topo = mesh_edit::LogicalMeshTopology::build(mesh);

    // 1. Precompute face normals, areas & face-to-face adjacency
    std::vector<Vec3f> faceN(tc);
    std::vector<f32>   faceArea(tc, 0.0f);
    std::vector<std::vector<u32>> faceAdj(tc);

    for (size_t t = 0; t < tc; ++t) {
        const Vec3f& a = mesh.positions[mesh.indices[t * 3 + 0]];
        const Vec3f& b = mesh.positions[mesh.indices[t * 3 + 1]];
        const Vec3f& c = mesh.positions[mesh.indices[t * 3 + 2]];
        const Vec3f cr = cross(b - a, c - a);
        const f32 l = length(cr);
        faceArea[t] = 0.5f * l;
        faceN[t]    = (l > 1e-12f) ? (cr / l) : Vec3f{0.0f, 1.0f, 0.0f};
    }

    for (const auto& inc : topo.edgeIncidentTris) {
        if (inc.size() == 2) {
            faceAdj[inc[0]].push_back(inc[1]);
            faceAdj[inc[1]].push_back(inc[0]);
        }
    }

    // Seed charts largest-triangle first for clean CAD planar face grouping
    std::vector<u32> seedOrder(tc);
    for (u32 t = 0; t < tc; ++t) seedOrder[t] = t;
    std::sort(seedOrder.begin(), seedOrder.end(), [&](u32 a, u32 b) { return faceArea[a] > faceArea[b]; });

    const f32 cosLimit = std::cos(std::clamp(params.angleLimitDeg, 10.0f, 88.0f) * (kPiF / 180.0f));
    std::vector<u8> visited(tc, 0u);
    std::vector<Island2D> islands;

    std::queue<u32> q;
    for (u32 seed : seedOrder) {
        if (visited[seed]) continue;
        visited[seed] = 1u;

        Island2D isl{};
        Vec3f chartNormSum = faceN[seed] * std::max(faceArea[seed], 1e-6f);
        q.push(seed);

        while (!q.empty()) {
            const u32 cur = q.front();
            q.pop();
            isl.tris.push_back(cur);

            const Vec3f avgN = normalize(chartNormSum);
            for (u32 nb : faceAdj[cur]) {
                if (visited[nb]) continue;
                // Both local crease check AND deviation from chart average normal (guarantees zero foldovers!)
                if (dot(faceN[cur], faceN[nb]) >= cosLimit && dot(avgN, faceN[nb]) >= cosLimit * 0.92f) {
                    visited[nb] = 1u;
                    chartNormSum = chartNormSum + faceN[nb] * std::max(faceArea[nb], 1e-6f);
                    q.push(nb);
                }
            }
        }

        // Project chart onto its area-weighted average plane
        const Vec3f chartN = normalize(chartNormSum);
        Vec3f uAx{}, vAx{};
        buildOrthoBasisFromNormal(chartN, uAx, vAx);

        isl.cornerUvs.resize(isl.tris.size() * 3);
        for (size_t i = 0; i < isl.tris.size(); ++i) {
            const u32 ti = isl.tris[i];
            for (int k = 0; k < 3; ++k) {
                const Vec3f& p = mesh.positions[mesh.indices[ti * 3 + k]];
                isl.cornerUvs[i * 3 + k] = {dot(p, uAx), dot(p, vAx)};
            }
        }

        // Rotate island by minimum-area bounding box angle (0..75° in 15° steps) for tight packing!
        f32 bestArea = std::numeric_limits<f32>::max();
        f32 bestAngle = 0.0f;
        for (int step = 0; step < 6; ++step) {
            const f32 ang = static_cast<f32>(step) * (kPiF / 12.0f);
            const f32 cs = std::cos(ang), sn = std::sin(ang);
            Vec2f mn{+std::numeric_limits<f32>::infinity(), +std::numeric_limits<f32>::infinity()};
            Vec2f mx{-std::numeric_limits<f32>::infinity(), -std::numeric_limits<f32>::infinity()};
            for (const Vec2f& p : isl.cornerUvs) {
                const f32 rx = p.x * cs - p.y * sn;
                const f32 ry = p.x * sn + p.y * cs;
                mn.x = std::min(mn.x, rx); mn.y = std::min(mn.y, ry);
                mx.x = std::max(mx.x, rx); mx.y = std::max(mx.y, ry);
            }
            const f32 area = (mx.x - mn.x) * (mx.y - mn.y);
            if (area < bestArea) { bestArea = area; bestAngle = ang; }
        }

        const f32 cs = std::cos(bestAngle), sn = std::sin(bestAngle);
        Vec2f mn{+std::numeric_limits<f32>::infinity(), +std::numeric_limits<f32>::infinity()};
        Vec2f mx{-std::numeric_limits<f32>::infinity(), -std::numeric_limits<f32>::infinity()};
        for (Vec2f& p : isl.cornerUvs) {
            const f32 rx = p.x * cs - p.y * sn;
            const f32 ry = p.x * sn + p.y * cs;
            p = {rx, ry};
            mn.x = std::min(mn.x, rx); mn.y = std::min(mn.y, ry);
            mx.x = std::max(mx.x, rx); mx.y = std::max(mx.y, ry);
        }
        for (Vec2f& p : isl.cornerUvs) p = p - mn;
        isl.width  = std::max(mx.x - mn.x, 1e-5f);
        isl.height = std::max(mx.y - mn.y, 1e-5f);
        // Prefer landscape orientation (width >= height) for tighter shelf packing
        if (isl.height > isl.width) {
            for (Vec2f& p : isl.cornerUvs) p = {p.y, isl.width - p.x};
            std::swap(isl.width, isl.height);
        }
        islands.push_back(std::move(isl));
    }

    // 2. Sort islands by descending height and binary-search optimal uniform texel-density pack scale!
    std::vector<size_t> order(islands.size());
    for (size_t i = 0; i < islands.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return islands[a].height > islands[b].height;
    });

    f32 lo = 0.0f;
    if (!packIslandLayout(islands, order, params.islandMargin, lo)) return false;

    // 3. Emit final packed per-corner UVs strictly inside [0, 1]^2
    std::vector<Vec2f> cornerUvs(tc * 3, {0.0f, 0.0f});
    for (const auto& isl : islands) {
        for (size_t i = 0; i < isl.tris.size(); ++i) {
            const u32 ti = isl.tris[i];
            for (int k = 0; k < 3; ++k) {
                const Vec2f p = isl.cornerUvs[i * 3 + k];
                cornerUvs[ti * 3 + k] = {isl.packX + p.x * lo, isl.packY + p.y * lo};
            }
        }
    }

    if (!allCornerUvsFinite(cornerUvs)) return false;
    finalizeCornerUvs(mesh, cornerUvs);
    return true;
}

bool applyUvProjection(CanonicalMesh& mesh, UvProjectionKind kind, const UvUnwrapParams& unwrapParams) {
    switch (kind) {
    case UvProjectionKind::SmartUnwrap:   return unwrapUvSmart(mesh, unwrapParams);
    case UvProjectionKind::Box:           return projectUvBox(mesh, 1.0f);
    case UvProjectionKind::PlanarX:       return projectUvPlanar(mesh, 0);
    case UvProjectionKind::PlanarY:       return projectUvPlanar(mesh, 1);
    case UvProjectionKind::PlanarZ:       return projectUvPlanar(mesh, 2);
    case UvProjectionKind::PlanarBestFit: return projectUvPlanar(mesh, 3);
    case UvProjectionKind::Cylindrical:   return projectUvCylindrical(mesh, 1);
    case UvProjectionKind::Spherical:     return projectUvSpherical(mesh, 1);
    }
    return false;
}

bool transformUv(CanonicalMesh& mesh, const UvTransformParams& params) {
    if (mesh.uvs.size() != mesh.positions.size()) return false;
    if (!std::isfinite(params.offset.x) || !std::isfinite(params.offset.y) ||
        !std::isfinite(params.scale.x)  || !std::isfinite(params.scale.y)  ||
        !std::isfinite(params.rotationDeg)) {
        return false;
    }
    const f64 rad = static_cast<f64>(params.rotationDeg) * (kPiD / 180.0);
    const f64 cs = std::cos(rad), sn = std::sin(rad);
    if (!std::isfinite(cs) || !std::isfinite(sn)) return false;
    std::vector<Vec2f> next(mesh.uvs.size());
    for (size_t i = 0; i < mesh.uvs.size(); ++i) {
        const Vec2f& uv = mesh.uvs[i];
        f64 px = static_cast<f64>(uv.x) - 0.5;
        f64 py = static_cast<f64>(uv.y) - 0.5;
        if (params.flipU) px = -px;
        if (params.flipV) py = -py;
        const f64 rx = px * cs - py * sn;
        const f64 ry = px * sn + py * cs;
        const f32 nx = static_cast<f32>(rx * static_cast<f64>(params.scale.x) + 0.5 + static_cast<f64>(params.offset.x));
        const f32 ny = static_cast<f32>(ry * static_cast<f64>(params.scale.y) + 0.5 + static_cast<f64>(params.offset.y));
        if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
        next[i] = {nx, ny};
    }
    mesh.uvs = std::move(next);
    mesh.hasAuthoredUv = true;
    return true;
}

UvDiagnostics computeUvDiagnostics(const CanonicalMesh& mesh) {
    UvDiagnostics d{};
    if (!validUvInputMesh(mesh, false)) return d;
    const size_t tc = mesh.indices.size() / 3;
    d.triCount      = static_cast<u32>(tc);
    d.hasAuthoredUv = mesh.hasAuthoredUv && (mesh.uvs.size() == mesh.positions.size());
    if (mesh.uvs.size() != mesh.positions.size()) return d;

    d.uvMin = {+std::numeric_limits<f32>::infinity(), +std::numeric_limits<f32>::infinity()};
    d.uvMax = {-std::numeric_limits<f32>::infinity(), -std::numeric_limits<f32>::infinity()};
    f64 totalUvArea = 0.0;
    f64 totalWorldArea = 0.0;

    for (size_t t = 0; t < tc; ++t) {
        const u32 i0 = mesh.indices[t * 3 + 0];
        const u32 i1 = mesh.indices[t * 3 + 1];
        const u32 i2 = mesh.indices[t * 3 + 2];

        const Vec2f& u0 = mesh.uvs[i0];
        const Vec2f& u1 = mesh.uvs[i1];
        const Vec2f& u2 = mesh.uvs[i2];
        for (const Vec2f& u : {u0, u1, u2}) {
            d.uvMin.x = std::min(d.uvMin.x, u.x); d.uvMin.y = std::min(d.uvMin.y, u.y);
            d.uvMax.x = std::max(d.uvMax.x, u.x); d.uvMax.y = std::max(d.uvMax.y, u.y);
        }

        const f64 uvArea2 = static_cast<f64>((u1.x - u0.x) * (u2.y - u0.y) - (u1.y - u0.y) * (u2.x - u0.x));
        if (std::abs(uvArea2) < 1e-10) {
            ++d.degenerateTris;
        } else {
            if (uvArea2 < 0.0) ++d.flippedTris;
            totalUvArea += 0.5 * std::abs(uvArea2);
        }

        const Vec3f& p0 = mesh.positions[i0];
        const Vec3f& p1 = mesh.positions[i1];
        const Vec3f& p2 = mesh.positions[i2];
        totalWorldArea += 0.5 * static_cast<f64>(length(cross(p1 - p0, p2 - p0)));
    }

    d.islandCount     = static_cast<u32>(computeUvIslands(mesh).size());
    d.uvCoverage      = static_cast<f32>(totalUvArea);
    d.avgTexelDensity = (totalWorldArea > 1e-8) ? static_cast<f32>(std::sqrt(totalUvArea / totalWorldArea)) : 0.0f;
    return d;
}

std::vector<UvIslandInfo> computeUvIslands(const CanonicalMesh& mesh) {
    std::vector<UvIslandInfo> out;
    const size_t nv = mesh.positions.size();
    const size_t tc = mesh.indices.size() / 3;
    if (nv == 0 || tc == 0 || mesh.uvs.size() != nv) return out;

    // Identify unique (exact position, exact UV) corner vertices so shading-alias creases stay in ONE continuous UV chart!
    struct PosUvKey {
        u32 px, py, pz, u, v;
        bool operator==(const PosUvKey&) const = default;
    };
    struct PosUvHash {
        size_t operator()(const PosUvKey& k) const noexcept {
            u64 h = static_cast<u64>(k.px) * 0x9e3779b97f4a7c15ull;
            h ^= static_cast<u64>(k.py) * 0xbf58476d1ce4e5b9ull + (h << 6) + (h >> 2);
            h ^= static_cast<u64>(k.pz) * 0x94d049bb133111ebull + (h << 6) + (h >> 2);
            h ^= static_cast<u64>(k.u)  * 0x517cc1b727220a95ull + (h << 6) + (h >> 2);
            h ^= static_cast<u64>(k.v)  * 0x2545f4914f6cdd1dull + (h << 6) + (h >> 2);
            return static_cast<size_t>(h);
        }
    };
    auto fbits = [](f32 x) -> u32 {
        if (x == 0.0f) return 0u;
        u32 b = 0;
        std::memcpy(&b, &x, sizeof(b));
        return b;
    };

    std::unordered_map<PosUvKey, u32, PosUvHash> posUvToId;
    posUvToId.reserve(nv);
    std::vector<u32> vertToPosUv(nv, 0u);
    for (size_t i = 0; i < nv; ++i) {
        const PosUvKey k{fbits(mesh.positions[i].x), fbits(mesh.positions[i].y), fbits(mesh.positions[i].z),
                         fbits(mesh.uvs[i].x), fbits(mesh.uvs[i].y)};
        auto [it, ins] = posUvToId.emplace(k, static_cast<u32>(posUvToId.size()));
        vertToPosUv[i] = it->second;
    }

    // DSU over triangles: unite two triangles iff they share a complete undirected (pos, UV) edge!
    std::vector<u32> triParent(tc);
    for (u32 t = 0; t < tc; ++t) triParent[t] = t;
    auto findRoot = [&](u32 x) {
        while (triParent[x] != x) { triParent[x] = triParent[triParent[x]]; x = triParent[x]; }
        return x;
    };
    auto unite = [&](u32 a, u32 b) {
        a = findRoot(a); b = findRoot(b);
        if (a != b) triParent[a] = b;
    };

    std::unordered_map<u64, u32> edgeOwner;
    edgeOwner.reserve(tc * 3);
    for (u32 t = 0; t < tc; ++t) {
        const u32 i0 = mesh.indices[t * 3 + 0];
        const u32 i1 = mesh.indices[t * 3 + 1];
        const u32 i2 = mesh.indices[t * 3 + 2];
        if (i0 >= nv || i1 >= nv || i2 >= nv) continue;
        const u32 ks[3] = {vertToPosUv[i0], vertToPosUv[i1], vertToPosUv[i2]};
        for (int e = 0; e < 3; ++e) {
            const u32 a = ks[e], b = ks[(e + 1) % 3];
            if (a == b) continue;
            const u64 ek = (static_cast<u64>(std::min(a, b)) << 32) | static_cast<u64>(std::max(a, b));
            auto [it, ins] = edgeOwner.emplace(ek, t);
            if (!ins) unite(t, it->second);
        }
    }

    std::unordered_map<u32, u32> rootToIsland;
    for (u32 t = 0; t < tc; ++t) {
        const u32 r = findRoot(t);
        auto it = rootToIsland.find(r);
        u32 islIdx = 0;
        if (it == rootToIsland.end()) {
            islIdx = static_cast<u32>(out.size());
            rootToIsland.emplace(r, islIdx);
            UvIslandInfo info{};
            info.uvMin = {+std::numeric_limits<f32>::infinity(), +std::numeric_limits<f32>::infinity()};
            info.uvMax = {-std::numeric_limits<f32>::infinity(), -std::numeric_limits<f32>::infinity()};
            out.push_back(std::move(info));
        } else {
            islIdx = it->second;
        }
        out[islIdx].tris.push_back(t);
    }

    for (auto& isl : out) {
        std::unordered_set<u32> seenV;
        Vec2d sum{0.0, 0.0};
        for (u32 t : isl.tris) {
            for (int k = 0; k < 3; ++k) {
                const u32 vi = mesh.indices[t * 3 + k];
                if (vi < nv && seenV.insert(vi).second) {
                    isl.vertices.push_back(vi);
                    const Vec2f uv = mesh.uvs[vi];
                    isl.uvMin.x = std::min(isl.uvMin.x, uv.x); isl.uvMin.y = std::min(isl.uvMin.y, uv.y);
                    isl.uvMax.x = std::max(isl.uvMax.x, uv.x); isl.uvMax.y = std::max(isl.uvMax.y, uv.y);
                    sum.x += uv.x; sum.y += uv.y;
                }
            }
        }
        if (!isl.vertices.empty()) {
            isl.centroid = {static_cast<f32>(sum.x / isl.vertices.size()),
                            static_cast<f32>(sum.y / isl.vertices.size())};
        } else {
            isl.uvMin = {0.0f, 0.0f};
            isl.uvMax = {0.0f, 0.0f};
        }
    }
    return out;
}

u32 pickUvIsland(const CanonicalMesh& mesh,
                 std::span<const UvIslandInfo> islands,
                 Vec2f uv,
                 f32 tolUv) {
    if (!validUvInputMesh(mesh, true) || !std::isfinite(uv.x) || !std::isfinite(uv.y) || !std::isfinite(tolUv)) {
        return kInvalidU32;
    }
    const size_t tc = mesh.indices.size() / 3u;
    const size_t nv = mesh.uvs.size();
    auto pointInTri = [](Vec2f p, Vec2f a, Vec2f b, Vec2f c) -> bool {
        auto cross2 = [](Vec2f u, Vec2f v) { return u.x * v.y - u.y * v.x; };
        const f32 c0 = cross2(b - a, p - a);
        const f32 c1 = cross2(c - b, p - b);
        const f32 c2 = cross2(a - c, p - c);
        const bool hasNeg = (c0 < -1e-6f) || (c1 < -1e-6f) || (c2 < -1e-6f);
        const bool hasPos = (c0 >  1e-6f) || (c1 >  1e-6f) || (c2 >  1e-6f);
        return !(hasNeg && hasPos);
    };

    // Pass 1: exact triangle interior hit
    for (u32 ii = 0; ii < islands.size(); ++ii) {
        const auto& isl = islands[ii];
        if (uv.x < isl.uvMin.x - tolUv || uv.x > isl.uvMax.x + tolUv ||
            uv.y < isl.uvMin.y - tolUv || uv.y > isl.uvMax.y + tolUv) {
            continue;
        }
        for (u32 t : isl.tris) {
            if (static_cast<size_t>(t) >= tc) return kInvalidU32;
            const u32 i0 = mesh.indices[static_cast<size_t>(t) * 3u + 0u];
            const u32 i1 = mesh.indices[static_cast<size_t>(t) * 3u + 1u];
            const u32 i2 = mesh.indices[static_cast<size_t>(t) * 3u + 2u];
            if (i0 >= nv || i1 >= nv || i2 >= nv) return kInvalidU32;
            const Vec2f u0 = mesh.uvs[i0];
            const Vec2f u1 = mesh.uvs[i1];
            const Vec2f u2 = mesh.uvs[i2];
            if (pointInTri(uv, u0, u1, u2)) return ii;
        }
    }

    // Pass 2: nearest island bounding box / vertex within tolUv
    f32 bestD2 = tolUv * tolUv;
    u32 bestIdx = kInvalidU32;
    for (u32 ii = 0; ii < islands.size(); ++ii) {
        for (u32 vi : islands[ii].vertices) {
            if (static_cast<size_t>(vi) >= nv) return kInvalidU32;
            const Vec2f d = mesh.uvs[vi] - uv;
            const f32 d2 = d.x * d.x + d.y * d.y;
            if (d2 < bestD2) {
                bestD2 = d2;
                bestIdx = ii;
            }
        }
    }
    return bestIdx;
}

bool transformUvSelection(CanonicalMesh& mesh,
                          std::span<const u32> vertIndices,
                          const UvTransformParams& params) {
    if (mesh.uvs.size() != mesh.positions.size()) return false;
    if (!std::isfinite(params.offset.x) || !std::isfinite(params.offset.y) ||
        !std::isfinite(params.scale.x)  || !std::isfinite(params.scale.y)  ||
        !std::isfinite(params.rotationDeg)) {
        return false;
    }
    if (vertIndices.empty()) return transformUv(mesh, params);

    Vec2f mn{+std::numeric_limits<f32>::infinity(), +std::numeric_limits<f32>::infinity()};
    Vec2f mx{-std::numeric_limits<f32>::infinity(), -std::numeric_limits<f32>::infinity()};
    u32 validCount = 0;
    for (u32 vi : vertIndices) {
        if (vi >= mesh.uvs.size()) continue;
        const Vec2f uv = mesh.uvs[vi];
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
        mn.x = std::min(mn.x, uv.x); mn.y = std::min(mn.y, uv.y);
        mx.x = std::max(mx.x, uv.x); mx.y = std::max(mx.y, uv.y);
        ++validCount;
    }
    if (validCount == 0) return false;
    const f64 pivotX = 0.5 * (static_cast<f64>(mn.x) + static_cast<f64>(mx.x));
    const f64 pivotY = 0.5 * (static_cast<f64>(mn.y) + static_cast<f64>(mx.y));

    const f64 rad = static_cast<f64>(params.rotationDeg) * (kPiD / 180.0);
    const f64 cs = std::cos(rad), sn = std::sin(rad);
    if (!std::isfinite(cs) || !std::isfinite(sn)) return false;

    std::vector<std::pair<u32, Vec2f>> staged;
    staged.reserve(validCount);
    for (u32 vi : vertIndices) {
        if (vi >= mesh.uvs.size()) continue;
        f64 px = static_cast<f64>(mesh.uvs[vi].x) - pivotX;
        f64 py = static_cast<f64>(mesh.uvs[vi].y) - pivotY;
        if (params.flipU) px = -px;
        if (params.flipV) py = -py;
        const f64 rx = px * cs - py * sn;
        const f64 ry = px * sn + py * cs;
        const f32 nx = static_cast<f32>(rx * static_cast<f64>(params.scale.x) + pivotX + static_cast<f64>(params.offset.x));
        const f32 ny = static_cast<f32>(ry * static_cast<f64>(params.scale.y) + pivotY + static_cast<f64>(params.offset.y));
        if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
        staged.push_back({vi, {nx, ny}});
    }
    for (const auto& [vi, uv] : staged) mesh.uvs[vi] = uv;
    mesh.hasAuthoredUv = true;
    return true;
}

bool packUvIslands(CanonicalMesh& mesh, f32 margin) {
    if (!std::isfinite(margin)) return false;
    for (const Vec2f& uv : mesh.uvs) {
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
    }
    auto infoList = computeUvIslands(mesh);
    if (infoList.empty()) return false;

    std::vector<Island2D> islands;
    islands.reserve(infoList.size());
    for (const auto& inf : infoList) {
        Island2D isl{};
        isl.tris = inf.tris;
        isl.width  = std::max(inf.uvMax.x - inf.uvMin.x, 1e-5f);
        isl.height = std::max(inf.uvMax.y - inf.uvMin.y, 1e-5f);
        islands.push_back(std::move(isl));
    }

    std::vector<size_t> order(islands.size());
    for (size_t i = 0; i < islands.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return islands[a].height > islands[b].height;
    });

    f32 lo = 0.0f;
    if (!packIslandLayout(islands, order, margin, lo)) return false;

    // If two separate edge-disconnected islands share a vertex index at a kissing corner, split it before packing
    std::vector<u8> claimed(mesh.positions.size(), 0u);
    const bool hasNrm = (mesh.normals.size() == mesh.positions.size());
    const bool hasEf  = (mesh.vertexEdgeFlags.size() == mesh.positions.size());
    for (size_t ii = 0; ii < infoList.size(); ++ii) {
        const auto& inf = infoList[ii];
        const auto& pk  = islands[ii];
        std::unordered_map<u32, u32> splitMap;
        for (u32 vi : inf.vertices) {
            u32 dstV = vi;
            if (claimed[vi]) {
                dstV = static_cast<u32>(mesh.positions.size());
                mesh.positions.push_back(mesh.positions[vi]);
                if (hasNrm) mesh.normals.push_back(mesh.normals[vi]);
                mesh.uvs.push_back(mesh.uvs[vi]);
                if (hasEf) mesh.vertexEdgeFlags.push_back(mesh.vertexEdgeFlags[vi]);
                claimed.push_back(1u);
                splitMap[vi] = dstV;
            } else {
                claimed[vi] = 1u;
            }
            const Vec2f rel = mesh.uvs[dstV] - inf.uvMin;
            mesh.uvs[dstV] = {pk.packX + rel.x * lo, pk.packY + rel.y * lo};
        }
        if (!splitMap.empty()) {
            for (u32 t : inf.tris) {
                for (int k = 0; k < 3; ++k) {
                    auto it = splitMap.find(mesh.indices[t * 3 + k]);
                    if (it != splitMap.end()) mesh.indices[t * 3 + k] = it->second;
                }
            }
        }
    }
    mesh.hasAuthoredUv = true;
    return true;
}

bool applyCubicBoxProjection(CanonicalMesh& mesh, const Mat4d& localBoxMatrix) {
    if (mesh.positions.empty() || mesh.indices.size() < 3) return false;
    for (f64 v : localBoxMatrix.m) {
        if (!std::isfinite(v)) return false;
    }
    const Mat4d invProj = Mat4d::inverseAffine(localBoxMatrix);
    for (f64 v : invProj.m) {
        if (!std::isfinite(v)) return false;
    }

    const size_t nv = mesh.positions.size();
    const size_t triCount = mesh.indices.size() / 3;
    std::vector<Vec2f> cornerUvs(triCount * 3u, Vec2f{0.0f, 0.0f});
    for (size_t t = 0; t < triCount; ++t) {
        const u32 i0 = mesh.indices[t * 3 + 0];
        const u32 i1 = mesh.indices[t * 3 + 1];
        const u32 i2 = mesh.indices[t * 3 + 2];
        if (i0 >= nv || i1 >= nv || i2 >= nv) return false;
        const Vec3d p0 = invProj.transformPoint({mesh.positions[i0].x, mesh.positions[i0].y, mesh.positions[i0].z});
        const Vec3d p1 = invProj.transformPoint({mesh.positions[i1].x, mesh.positions[i1].y, mesh.positions[i1].z});
        const Vec3d p2 = invProj.transformPoint({mesh.positions[i2].x, mesh.positions[i2].y, mesh.positions[i2].z});
        const Vec3d fn = cross(p1 - p0, p2 - p0);
        const f64 ax = std::abs(fn.x), ay = std::abs(fn.y), az = std::abs(fn.z);
        const Vec3d pts[3] = {p0, p1, p2};
        for (int c = 0; c < 3; ++c) {
            Vec2f uv{};
            if (ax >= ay && ax >= az)      uv = {static_cast<f32>(pts[c].z + 0.5), static_cast<f32>(pts[c].y + 0.5)};
            else if (ay >= ax && ay >= az) uv = {static_cast<f32>(pts[c].x + 0.5), static_cast<f32>(pts[c].z + 0.5)};
            else                           uv = {static_cast<f32>(pts[c].x + 0.5), static_cast<f32>(pts[c].y + 0.5)};
            if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return false;
            cornerUvs[t * 3u + static_cast<size_t>(c)] = uv;
        }
    }
    mesh.uvProjectionMatrix    = localBoxMatrix;
    mesh.hasCustomUvProjection = true;
    finalizeCornerUvs(mesh, cornerUvs);
    return true;
}

bool projectUvFaces(const UvFaces& f, std::span<Vec2f> triangles, std::span<Vec2d> cells) {
    using enum UnwrapMethod;
    if (f.method > Grid || f.axis > 2 || !std::isfinite(f.padding) || !std::isfinite(f.scale) || f.scale <= 0) return false;
    const bool patch = !f.counts.empty();
    const size_t count = patch ? f.counts.size() : f.subset.data() ? f.subset.size() : f.indices.size() / 3;
    if (patch ? cells.size() != f.corners.size() :
        f.indices.size() % 3 || triangles.size() % 3 || count != triangles.size() / 3) return false;
    if (!count) return f.corners.empty();

    const auto axis = [](Vec3d p, u32 i) { return i == 0 ? p.x : i == 1 ? p.y : p.z; };
    auto meshCorner = [&](size_t i) {
        const auto p = f.positions[f.indices[i]];
        return Vec3d{p.x, p.y, p.z};
    };
    auto source = [&](size_t i, size_t off) { return patch ? off : 3 * (f.subset.data() ? f.subset[i] : i); };
    const bool global = f.method != Grid && f.method != Atlas;
    f64 lo[3]{INFINITY, INFINITY, INFINITY}, hi[3]{-INFINITY, -INFINITY, -INFINITY};
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t len = patch ? f.counts[i] : 3;
        if (len < 2 || (patch && len > cells.size() - total) ||
            (!patch && f.subset.data() && f.subset[i] >= f.indices.size() / 3)) return false;
        const size_t start = source(i, total);
        for (size_t k = start; k < start + len; ++k) {
            if (!patch && f.indices[k] >= f.positions.size()) return false;
            const Vec3d p = patch ? f.corners[k] : meshCorner(k);
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
            if (global) for (u32 a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], axis(p, a));
                hi[a] = std::max(hi[a], axis(p, a));
            }
        }
        total += len;
    }
    if (patch && total != cells.size()) return false;
    f64 mid[3]{}, span[3]{};
    if (global) for (u32 a = 0; a < 3; ++a) {
        mid[a] = (hi[a] + lo[a]) * .5;
        span[a] = std::max(1e-5, hi[a] - lo[a]);
    }
    const u32 ai = f.axis, bi = (ai + 1) % 3, ci = (ai + 2) % 3;
    const u32 ui = ai == 0 ? 2 : 0, vi = ai == 1 ? 2 : 1;
    const f64 pad = std::clamp(f.padding, 0., f.method == Box || f.method == Atlas ? .2 : .4);
    const f64 denom = (f.method == Box ? std::max({span[0], span[1], span[2]}) : std::max(span[ui], span[vi])) / f.scale;
    if ((f.method == Planar || f.method == Box) && (!(denom > 0) || !std::isfinite(denom))) return false;
    const size_t cols = static_cast<size_t>(std::ceil(std::sqrt(f64(count)))), rows = 1 + (count - 1) / cols;
    struct Rect { size_t offset, length; f64 x, y, w, h; };
    std::vector<Rect> rects;
    std::vector<Vec2d> atlas;
    f64 area = 0;
    if (f.method == Atlas) {
        rects.reserve(count);
        if (!patch) atlas.resize(total);
    }
    auto put = [&](size_t k, Vec2d p) {
        if (patch) cells[k] = p;
        else triangles[k] = {static_cast<f32>(p.x), static_cast<f32>(p.y)};
    };
    const auto perpendicular = [](Vec3d p) {
        const Vec3d q = cross(p, std::abs(p.x) < .9 ? Vec3d{1, 0, 0} : Vec3d{0, 1, 0});
        const f64 norm = length(q);
        return norm > 0 ? q * (1 / norm) : q;
    };
    size_t off = 0;
    for (size_t i = 0; i < count; ++i) {
        const size_t n = patch ? f.counts[i] : 3, base = source(i, off);
        auto point = [&](size_t k) { return patch ? f.corners[base + k] : meshCorner(base + k); };
        Vec3d normal{}, center{};
        if (f.method == Atlas || f.method == Box) {
            Vec3d a = point(0);
            for (size_t k = 1; k <= n; ++k) {
                const auto b = point(k == n ? 0 : k);
                normal.x += (a.y - b.y) * (a.z + b.z);
                normal.y += (a.z - b.z) * (a.x + b.x);
                normal.z += (a.x - b.x) * (a.y + b.y);
                center = center + a;
                a = b;
            }
        }
        if (f.method == Grid) {
            const f64 col = f64(i % cols), row = f64(i / cols);
            const f64 u0 = (col + pad) / cols, u1 = (col + 1 - pad) / cols;
            const f64 v0 = (row + pad) / rows, v1 = (row + 1 - pad) / rows;
            if (n <= 4) {
                put(off, {u0, n == 2 ? (v0 + v1) * .5 : v0});
                put(off + 1, {u1, n == 2 ? (v0 + v1) * .5 : v0});
                if (n > 2) put(off + 2, {n == 3 ? (u0 + u1) * .5 : u1, v1});
                if (n > 3) put(off + 3, {u0, v1});
            } else for (size_t k = 0; k < n; ++k) {
                const f64 t = -kPiD / 2 + k * 2 * kPiD / n;
                put(off + k, {(u0 + u1) * .5 + std::cos(t) * (u1 - u0) * .48,
                              (v0 + v1) * .5 + std::sin(t) * (v1 - v0) * .48});
            }
        } else if (f.method == Atlas) {
            center = {center.x / n, center.y / n, center.z / n};
            Vec3d u = point(1) - point(0), v{};
            const f64 len = length(normal);
            if (len < 1e-12) {
                if (length(u) > 0) u = u * (1 / length(u));
                v = perpendicular(u);
            } else {
                normal = {normal.x / len, normal.y / len, normal.z / len};
                u = u - normal * dot(u, normal);
                const f64 d = length(u);
                u = d < 1e-10 ? perpendicular(normal) : Vec3d{u.x / d, u.y / d, u.z / d};
                v = cross(normal, u);
            }
            f64 x = INFINITY, y = INFINITY, right = -INFINITY, bottom = -INFINITY;
            for (size_t k = 0; k < n; ++k) {
                const auto p = point(k) - center;
                const Vec2d q{dot(p, u), dot(p, v)};
                if (patch) cells[off + k] = q;
                else atlas[off + k] = q;
                x = std::min(x, q.x); y = std::min(y, q.y);
                right = std::max(right, q.x); bottom = std::max(bottom, q.y);
            }
            const f64 w = std::max(1e-5, right - x), h = std::max(1e-5, bottom - y);
            area += w * h;
            rects.push_back({off, n, x, y, w, h});
        } else if (f.method == Box) {
            const f64 x = std::abs(normal.x), y = std::abs(normal.y), z = std::abs(normal.z);
            const int tile = x >= y && x >= z ? (normal.x >= 0 ? 0 : 1) :
                             y >= z ? (normal.y >= 0 ? 2 : 3) : (normal.z >= 0 ? 4 : 5);
            const f64 tw = (1 - 4 * pad) / 3, th = (1 - 3 * pad) / 2;
            const f64 ox = pad + (tile % 3) * (tw + pad), oy = pad + (tile / 3) * (th + pad);
            for (size_t k = 0; k < n; ++k) {
                const auto p = point(k);
                const f64 u = tile == 0 ? hi[2] - p.z : tile == 1 ? p.z - lo[2] : tile == 5 ? hi[0] - p.x : p.x - lo[0];
                const f64 v = tile == 2 ? p.z - lo[2] : tile == 3 ? hi[2] - p.z : hi[1] - p.y;
                put(off + k, {ox + u / denom * tw, oy + v / denom * th});
            }
        } else if (f.method == Planar) {
            for (size_t k = 0; k < n; ++k) {
                const auto p = point(k);
                put(off + k, {pad + ((axis(p, ui) - lo[ui]) / denom) * (1 - 2 * pad),
                              pad + (1 - (axis(p, vi) - lo[vi]) / denom) * (1 - 2 * pad)});
            }
        } else {
            Vec2d tri[3];
            Vec2d* loop = patch ? cells.data() + off : tri;
            f64 minU = INFINITY, maxU = -INFINITY;
            for (size_t k = 0; k < n; ++k) {
                const auto p = point(k);
                const f64 dx = axis(p, bi) - mid[bi], dy = axis(p, ai) - mid[ai], dz = axis(p, ci) - mid[ci];
                const f64 u = std::fmod(std::atan2(dz, dx) / (2 * kPiD) + 1, 1.) * f.scale;
                const f64 v = f.method == Cylindrical ? 1 - (axis(p, ai) - lo[ai]) / span[ai] :
                    .5 - std::asin(std::clamp(dy / std::max(1e-6, length(Vec3d{dx, dy, dz})), -1., 1.)) / kPiD;
                loop[k] = {u, v * f.scale};
                minU = std::min(minU, u); maxU = std::max(maxU, u);
            }
            for (size_t k = 0; k < n; ++k) {
                if (maxU - minU > .5 * f.scale && loop[k].x < .5 * f.scale) loop[k].x += f.scale;
                if (!patch) put(off + k, loop[k]);
            }
        }
        off += n;
    }
    if (f.method == Atlas) {
        // Stable ties preserve authored face order, including identical charts.
        std::sort(rects.begin(), rects.end(), [](const Rect& a, const Rect& b) {
            if (a.h != b.h) return a.h > b.h;
            if (a.w != b.w) return a.w > b.w;
            return a.offset < b.offset;
        });
        const f64 target = std::max(1e-4, std::sqrt(area) * 1.18), gap = target * pad;
        f64 x = gap, y = gap, row = 0, side = 1e-5;
        for (auto& r : rects) {
            if (x > gap && x + r.w + gap > target) { x = gap; y += row + gap; row = 0; }
            r.x = x - r.x; r.y = y - r.y;
            x += r.w + gap;
            row = std::max(row, r.h);
            side = std::max({side, x, y + row + gap});
        }
        for (const auto& r : rects) for (size_t k = r.offset; k < r.offset + r.length; ++k) {
            const auto p = patch ? cells[k] : atlas[k];
            put(k, {(p.x + r.x) / side, (p.y + r.y) / side});
        }
    }
    for (auto p : triangles) if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    for (auto p : cells) if (!std::isfinite(static_cast<f32>(p.x)) || !std::isfinite(static_cast<f32>(p.y))) return false;
    return true;
}

bool measureUv(LoopStats& result, std::span<const Vec2f> triangles,
               std::span<const std::span<const Vec2d>> cells, u64 availableBytes) {
    // Borrow the caller's triangle stream or varying-length loops. Slot rows
    // refer back to the original coordinates, so hash collisions are harmless.
    const bool mesh = !triangles.empty();
    if (mesh && (!cells.empty() || triangles.size() % 3)) return false;
    const size_t count = mesh ? triangles.size() / 3 : cells.size();
    u64 corners = triangles.size();
    if (count > kInvalidU32 || corners > kInvalidU32) return false;
    for (const auto loop : cells) {
        if (loop.size() == 1 || loop.size() > kInvalidU32 - corners) return false;
        corners += loop.size();
    }
    if (!corners) { result = {{}, {1, 1}}; return true; }
    const u64 slots = corners + corners / 2 + 1;
    if (slots > std::vector<u32>{}.max_size() || count > std::vector<u32>{}.max_size() ||
        slots + count + (mesh ? 0 : count + corners) > availableBytes / sizeof(u32)) return false;
    std::vector<u32> parent(count), table(static_cast<size_t>(slots), kInvalidU32);
    std::vector<u32> first(mesh ? 0 : count), owner(mesh ? 0 : static_cast<size_t>(corners));
    auto root = [&](u32 i) {
        while (parent[i] != i) { parent[i] = parent[parent[i]]; i = parent[i]; }
        return i;
    };
    auto point = [&](u32 row) {
        if (mesh) return Vec2d{triangles[row].x, triangles[row].y};
        const u32 i = owner[row];
        return cells[i][row - first[i]];
    };
    // Keep both quantized coordinates as doubles. int32 aliases unrelated
    // islands beyond 21,475 UV units. At huge exponents compare exact inputs.
    auto quantize = [](f64 v) { return std::floor(v * 1e5 + .5); };
    auto same = [&](f64 key, f64 p, f64 q) { return std::isfinite(key) ? key == quantize(q) : p == q; };
    LoopStats s{{INFINITY, INFINITY}, {-INFINITY, -INFINITY}};
    u32 row = 0;
    for (u32 i = 0; i < count; ++i) {
        const auto n = mesh ? 3u : static_cast<u32>(cells[i].size());
        if (!n) continue;
        if (!mesh) first[i] = row;
        parent[i] = i;
        ++s.islands;
        f64 area = 0;
        Vec2d origin{}, last{};
        for (u32 k = 0; k < n; ++k, ++row) {
            if (!mesh) owner[row] = i;
            const auto p = point(row);
            if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
            s.min = {std::min(s.min.x, p.x), std::min(s.min.y, p.y)};
            s.max = {std::max(s.max.x, p.x), std::max(s.max.y, p.y)};
            if (p.x < -1e-5 || p.x > 1.00001 || p.y < -1e-5 || p.y > 1.00001) ++s.outside;
            if (!k) origin = p;
            if (k > 1) area += (last.x - origin.x) * (p.y - origin.y) - (p.x - origin.x) * (last.y - origin.y);
            last = p;
            const f64 u = quantize(p.x), v = quantize(p.y);
            const u64 key = std::bit_cast<u64>(u) ^ std::rotl(std::bit_cast<u64>(v), 31);
            const auto prior = geometry::detail::findRow(table, key, row, [&](u32 j) {
                const auto q = point(j);
                return same(u, p.x, q.x) && same(v, p.y, q.y);
            });
            if (prior != row) {
                const u32 a = root(mesh ? prior / 3 : owner[prior]), b = root(i);
                if (a != b) { parent[a] = b; --s.islands; }
            }
        }
        if (area < -2e-10) ++s.flipped;
        s.area += std::abs(area) * .5;
    }
    if (!std::isfinite(s.area)) return false;
    result = s;
    return true;
}

bool transformUvPoints(std::span<Vec2d> points, Vec2d scale, Vec2d translate, f64 degrees,
                       std::optional<Vec2d> pivot, bool normalize, f64 padding) {
    if (points.empty()) return true;
    const auto bounds = [&] {
        Vec2d lo = points.front(), hi = lo;
        for (auto p : points) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        return std::pair{lo, hi};
    };
    if (!pivot) {
        const auto [lo, hi] = bounds();
        pivot = (lo + hi) * .5;
    }
    const f64 angle = degrees * kPiD / 180, c = std::cos(angle), s = std::sin(angle);
    for (auto& p : points) {
        const f64 x = (p.x - pivot->x) * scale.x, y = (p.y - pivot->y) * scale.y;
        p = {pivot->x + x * c - y * s + translate.x, pivot->y + x * s + y * c + translate.y};
    }
    if (normalize) {
        const auto [lo, hi] = bounds();
        const f64 d = std::max({1e-6, hi.x - lo.x, hi.y - lo.y}), span = 1 - 2 * padding;
        for (auto& p : points)
            p = {padding + (p.x - lo.x) / d * span, padding + (p.y - lo.y) / d * span};
    }
    for (auto p : points) if (!std::isfinite(static_cast<f32>(p.x)) || !std::isfinite(static_cast<f32>(p.y))) return false;
    return true;
}

namespace {
struct TemplatePainter {
    const UvTemplate& l;
    std::vector<u8>& pixels;
    std::vector<Vec2d> points;
    std::vector<f64> hits;

    void blend(u32 x, u32 y, u32 color, f64 coverage = 1) {
        if (coverage <= 0 || !(color >> 24)) return;
        u8* p = pixels.data() + (size_t(y) * l.width + x) * 4;
        if (coverage >= 1 && (color >> 24) == 255) {
            std::memcpy(p, &color, 4);
            return;
        }
        const f64 a = std::min(1., coverage) * (color >> 24), b = p[3] * (1 - a / 255);
        for (unsigned k = 0; k < 3; ++k)
            p[k] = static_cast<u8>(((color >> (8 * k) & 255) * a + p[k] * b) / (a + b) + .5);
        p[3] = static_cast<u8>(a + b + .5);
    }

    // Clip the major axis before iterating. A seam outside the unit square
    // costs at most its on-screen stroke, even for very large UV coordinates.
    static u32 clip(f64 v, u32 limit) { return static_cast<u32>(std::clamp(v, 0., f64(limit))); }
    void stroke(Vec2d a, Vec2d b) {
        const bool vertical = std::abs(b.y - a.y) > std::abs(b.x - a.x);
        if (vertical) { std::swap(a.x, a.y); std::swap(b.x, b.y); }
        if (b.x < a.x) std::swap(a, b);
        const f64 dx = b.x - a.x, dy = b.y - a.y;
        if (!dx) return;
        const u32 w = vertical ? l.height : l.width, h = vertical ? l.width : l.height;
        const f64 r = .5 + .5 * (l.lineWidth > 0 ? l.lineWidth : std::max(1., l.width / 1024.));
        if (std::min(a.y, b.y) - r >= h || std::max(a.y, b.y) + r <= 0) return;
        const f64 slope = dy / dx, norm = std::sqrt(1 + slope * slope);
        const f64 offset = (a.y * b.x - b.y * a.x) / dx;
        for (u32 i = clip(a.x - r, w), end = clip(b.x + r + 1, w); i < end; ++i) {
            const f64 x = i + .5, y = x * slope + offset;
            for (u32 j = clip(y - r * norm, h), stop = clip(y + r * norm + 1, h); j < stop; ++j) {
                const f64 v = j + .5, t = (x - a.x) + (v - a.y) * slope;
                const f64 d = t < 0 ? std::hypot(x - a.x, v - a.y)
                            : t > dx + dy * slope ? std::hypot(x - b.x, v - b.y) : std::abs(y - v) / norm;
                blend(vertical ? j : i, vertical ? i : j, l.ink, r - d);
            }
        }
    }
    void fill(u32 id) {
        u32 color = 0x1fd6e25c;
        if (l.patch) {
            const f64 h = std::fmod(id * 137.508, 360.) / 60;
            auto channel = [h](int n) {
                const f64 k = std::fmod(n + h, 6.);
                return static_cast<u32>(255 * (.55 - .2475 * std::clamp(std::min(k - 1, 3 - k), -1., 1.)) + .5);
            };
            color = 0x3d000000 | channel(0) | (channel(4) << 8) | (channel(2) << 16);
        }
        f64 lo = l.height, hi = 0;
        for (auto p : points) { lo = std::min(lo, p.y); hi = std::max(hi, p.y); }
        for (u32 y = clip(lo, l.height), end = clip(hi + 1, l.height); y < end; ++y) {
            hits.clear();
            const f64 t = y + .5;
            auto a = points.back();
            for (auto b : points) {
                if ((a.y <= t) != (b.y <= t))
                    hits.push_back(a.x + (t - a.y) * (b.x - a.x) / (b.y - a.y));
                a = b;
            }
            std::sort(hits.begin(), hits.end());
            for (size_t i = 1; i < hits.size(); i += 2)
                for (u32 x = clip(hits[i-1] + .5, l.width), stop = clip(hits[i] + .5, l.width); x < stop; ++x)
                    blend(x, y, color);
        }
    }
    void label(u32 id) {
        // 3 x 5 numerals make cell IDs independent of local fonts.
        static constexpr u16 digits[] = {075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717};
        char text[10];
        const auto end = std::to_chars(text, text + sizeof(text), id).ptr;
        f64 x = 0, y = 0;
        for (auto p : points) { x += p.x; y += p.y; }
        const u32 scale = std::max(2u, (l.width + 240) / 480);
        x = std::floor(x / points.size() - (end - text) * 2. * scale);
        y = std::floor(y / points.size() - 2.5 * scale);
        if (x >= l.width || y >= l.height || x + (end - text) * 4. * scale <= 0 || y + 5. * scale <= 0) return;
        for (auto p = text; p < end; ++p, x += 4 * scale)
            for (u32 k = 0; k < 15; ++k) if (digits[*p - '0'] & (1u << (14 - k))) {
                const f64 a = x + (k % 3) * scale, b = y + (k / 3) * scale;
                for (u32 j = clip(b, l.height); j < clip(b + scale, l.height); ++j)
                    for (u32 i = clip(a, l.width); i < clip(a + scale, l.width); ++i)
                        blend(i, j, 0xffffffff);
            }
    }

    bool draw(u32& elements) {
        const u64 bytes = u64(l.width) * l.height * 4;
        if (!l.width || !l.height || l.width > INT32_MAX || l.height > INT32_MAX ||
            bytes > pixels.max_size() || !std::isfinite(l.lineWidth) || l.lineWidth < 0) return false;
        if (!l.texture.empty() && (!l.textureWidth || !l.textureHeight ||
            u64(l.textureWidth) * l.textureHeight != l.texture.size() / 4 || l.texture.size() % 4)) return false;
        const size_t n = l.indices.empty() ? l.points.size() : l.indices.size();
        if (!l.patch && (!n || n % 3)) return false;
        pixels.resize(static_cast<size_t>(bytes));
        for (size_t i = 0; i < bytes; i += 4) std::memcpy(pixels.data() + i, &l.background, 4);
        if (!l.texture.empty()) {
            for (u32 y = 0; y < l.height; ++y) {
                const size_t v = ((u64(y) * 2 + 1) * l.textureHeight) / (u64(l.height) * 2);
                for (u32 x = 0; x < l.width; ++x) {
                    const size_t u = ((u64(x) * 2 + 1) * l.textureWidth) / (u64(l.width) * 2);
                    u32 color;
                    std::memcpy(&color, l.texture.data() + (v * l.textureWidth + u) * 4, 4);
                    blend(x, y, color);
                }
            }
        }
        elements = 0;
        size_t offset = 0;
        const size_t count = l.patch ? l.counts.size() : n / 3;
        for (size_t i = 0; i < count; ++i) {
            const size_t len = l.patch ? l.counts[i] : 3;
            if (!len) continue;
            if (len < 2 || len > n - offset) return false;
            points.clear();
            for (size_t k = 0; k < len; ++k, ++offset) {
                const size_t j = l.indices.empty() ? offset : l.indices[offset];
                if (j >= l.points.size()) return false;
                const Vec2f p = l.points[j];
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
                points.push_back({f64(p.x) * l.width, f64(p.y) * l.height});
            }
            if (l.fill) fill(static_cast<u32>(i));
            auto a = points.back();
            for (auto b : points) { stroke(a, b); a = b; }
            if (l.patch && l.labels) label(static_cast<u32>(i));
            ++elements;
        }
        return offset == n;
    }
};
} // namespace

bool renderUvTemplate(const UvTemplate& layout, std::vector<u8>& png, u32& elements, u64 availableBytes) {
    // Leave space for both the RGBA raster and the encoded scanlines.
    if (layout.width > INT32_MAX || layout.height > INT32_MAX ||
        (u64(layout.width) * 4 + 1) * layout.height > availableBytes / 2) return false;
    std::vector<u8> rgba;
    if (!TemplatePainter{layout, rgba, {}, {}}.draw(elements)) return false;
    png = io::encodeRgbaPng(layout.width, layout.height, rgba, true);
    return !png.empty();
}

bool renderUvTemplateRgba(const CanonicalMesh& mesh, u32 width, u32 height,
                          std::vector<u8>& outRgba, bool transparentBg) {
    UvTemplate layout;
    layout.width = width;
    layout.height = height;
    layout.points = mesh.uvs;
    layout.indices = mesh.indices;
    if (transparentBg) layout.background = 0;
    u32 elements;
    return TemplatePainter{layout, outRgba, {}, {}}.draw(elements);
}

} // namespace frame::uv_tools
