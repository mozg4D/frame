#include "geometry/rmf_ribbon_plan.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace frame {

namespace {

u32 f2u(f32 v) {
    u32 u = 0;
    std::memcpy(&u, &v, sizeof(u32));
    return u;
}

f32 u2f(u32 u) {
    f32 v = 0.0f;
    std::memcpy(&v, &u, sizeof(f32));
    return v;
}

// Regular pentagon unit circle vertices (exact match to index.html FAST_PENT_VX / VY)
constexpr f32 kPentVx[5] = {0.0f, 0.951056516f, 0.587785252f, -0.587785252f, -0.951056516f};
constexpr f32 kPentVy[5] = {-1.0f, -0.309016994f, 0.809016994f, 0.809016994f, -0.309016994f};

bool isStraightSegment(const SplineCageData& cage, const SplineSegment& seg) {
    if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) return true;
    const Vec3d d = cage.vertices[seg.b].pos - cage.vertices[seg.a].pos;
    const f64 ch = length(d);
    if (ch <= 1e-12) return true;
    const f64 tol = 1e-5 * ch;
    if (length(seg.ha) <= tol && length(seg.hb) <= tol) return true;
    // Also detect collinear straight handles along chord
    const Vec3d dir = d * (1.0 / ch);
    const f64 pa = dot(seg.ha, dir);
    const f64 pb = dot(seg.hb, -dir);
    const Vec3d perpA = seg.ha - dir * pa;
    const Vec3d perpB = seg.hb + dir * pb;
    return length(perpA) <= 1e-4 * ch && length(perpB) <= 1e-4 * ch && pa >= 0.0 && pb >= 0.0;
}

// Ear-clipping triangulation in 2D for flat N-gon caps (N >= 6)
bool earClip2D(const std::vector<Vec2f>& poly, std::vector<u32>& outTris) {
    outTris.clear();
    const size_t n = poly.size();
    if (n < 3) return false;

    f64 area2 = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const Vec2f& a = poly[i];
        const Vec2f& b = poly[(i + 1) % n];
        area2 += static_cast<f64>(a.x) * b.y - static_cast<f64>(b.x) * a.y;
    }
    const f64 sign = (area2 >= 0.0) ? 1.0 : -1.0;

    std::vector<u32> idx(n);
    for (size_t i = 0; i < n; ++i) idx[i] = static_cast<u32>(i);

    auto cross2 = [](Vec2f a, Vec2f b, Vec2f c) -> f64 {
        return static_cast<f64>(b.x - a.x) * (c.y - a.y) - static_cast<f64>(b.y - a.y) * (c.x - a.x);
    };
    auto ptInTri = [&](Vec2f p, Vec2f a, Vec2f b, Vec2f c) -> bool {
        const f64 d1 = cross2(a, b, p) * sign;
        const f64 d2 = cross2(b, c, p) * sign;
        const f64 d3 = cross2(c, a, p) * sign;
        return d1 >= -1e-7 && d2 >= -1e-7 && d3 >= -1e-7;
    };

    size_t guard = n * n + 16;
    while (idx.size() > 3 && guard-- > 0) {
        bool clipped = false;
        const size_t m = idx.size();
        for (size_t i = 0; i < m; ++i) {
            const u32 ia = idx[(i + m - 1) % m];
            const u32 ib = idx[i];
            const u32 ic = idx[(i + 1) % m];
            const Vec2f a = poly[ia], b = poly[ib], c = poly[ic];
            if (cross2(a, b, c) * sign <= 1e-8) continue;

            bool empty = true;
            for (size_t j = 0; j < m; ++j) {
                const u32 ip = idx[j];
                if (ip == ia || ip == ib || ip == ic) continue;
                if (ptInTri(poly[ip], a, b, c)) { empty = false; break; }
            }
            if (!empty) continue;

            if (sign > 0.0) { outTris.push_back(ia); outTris.push_back(ib); outTris.push_back(ic); }
            else            { outTris.push_back(ia); outTris.push_back(ic); outTris.push_back(ib); }
            idx.erase(idx.begin() + static_cast<ptrdiff_t>(i));
            clipped = true;
            break;
        }
        if (!clipped) break;
    }
    if (idx.size() == 3) {
        if (sign > 0.0) { outTris.push_back(idx[0]); outTris.push_back(idx[1]); outTris.push_back(idx[2]); }
        else            { outTris.push_back(idx[0]); outTris.push_back(idx[2]); outTris.push_back(idx[1]); }
    }
    return !outTris.empty();
}

} // namespace

bool buildRmfRibbonPlan(const SplineCageData& cage,
                        const SplinePatchOptions& options,
                        RmfRibbonPlan& outPlan,
                        std::string* outError) {
    outPlan = RmfRibbonPlan{};
    if (cage.vertices.empty() || cage.segments.empty()) {
        if (outError) *outError = "SplineCageData has no vertices or segments";
        return false;
    }

    std::vector<SplineCell> fallbackCells;
    const std::vector<SplineCell>& cells = !cage.sourceCells.empty()
                                               ? cage.sourceCells
                                               : (fallbackCells = resolveSplineCells(cage));
    if (cells.empty()) {
        if (outError) *outError = "SplineCageData resolved zero cells";
        return false;
    }

    const u32 fsubdiv = std::clamp<u32>(options.subdiv, 1u, 32u);

    // 1. Pack cage vertices & edges
    outPlan.cageVerts.reserve(cage.vertices.size());
    for (const auto& v : cage.vertices) {
        outPlan.cageVerts.push_back({static_cast<f32>(v.pos.x), static_cast<f32>(v.pos.y), static_cast<f32>(v.pos.z), 0.0f});
    }

    const u32 edgeCount = static_cast<u32>(cage.segments.size());
    outPlan.edgeCount = edgeCount;
    outPlan.cageEdges.reserve(static_cast<size_t>(edgeCount) * 2u);
    std::vector<u32> edgeSubdivs(edgeCount, fsubdiv);

    for (u32 ei = 0; ei < edgeCount; ++ei) {
        const auto& seg = cage.segments[ei];
        const u32 aIdx = std::min<u32>(seg.a, static_cast<u32>(cage.vertices.size() - 1));
        const u32 bIdx = std::min<u32>(seg.b, static_cast<u32>(cage.vertices.size() - 1));
        outPlan.cageEdges.push_back({static_cast<f32>(seg.ha.x), static_cast<f32>(seg.ha.y), static_cast<f32>(seg.ha.z), u2f(aIdx)});
        outPlan.cageEdges.push_back({static_cast<f32>(seg.hb.x), static_cast<f32>(seg.hb.y), static_cast<f32>(seg.hb.z), u2f(bIdx)});

        // Per-edge adaptive subdivision (SYNC-006): straight edges use 1 segment, curved edges use fsubdiv
        edgeSubdivs[ei] = isStraightSegment(cage, seg) ? 1u : fsubdiv;
    }

    // 2. Closed-shell outward orientation check (consistent winding + positive signed volume)
    const size_t numCells = cells.size();
    std::vector<u32> cellFlips(numCells, 0u);
    {
        // Build edge -> incident cell list for manifold BFS orientation consistency
        struct Inc { u32 cell; bool rev; };
        std::vector<std::vector<Inc>> edgeInc(edgeCount);
        for (size_t ci = 0; ci < numCells; ++ci) {
            if (cells[ci].loops.empty()) continue;
            for (const auto& ref : cells[ci].loops[0]) {
                if (ref.edge < edgeCount) edgeInc[ref.edge].push_back({static_cast<u32>(ci), ref.reversed});
            }
        }
        std::vector<u8> visited(numCells, 0);
        std::vector<u32> queue;
        queue.reserve(numCells);
        for (size_t seed = 0; seed < numCells; ++seed) {
            if (visited[seed] || cells[seed].loops.empty()) continue;
            visited[seed] = 1;
            cellFlips[seed] = 0;
            queue.clear();
            queue.push_back(static_cast<u32>(seed));
            size_t head = 0;
            while (head < queue.size()) {
                const u32 cur = queue[head++];
                for (const auto& ref : cells[cur].loops[0]) {
                    if (ref.edge >= edgeCount) continue;
                    const bool curEffRev = ref.reversed ^ (cellFlips[cur] != 0);
                    for (const auto& nb : edgeInc[ref.edge]) {
                        if (visited[nb.cell]) continue;
                        visited[nb.cell] = 1;
                        // Adjacent cells on a manifold share edge in OPPOSITE directions
                        const bool wantRev = !curEffRev;
                        cellFlips[nb.cell] = (nb.rev != wantRev) ? 1u : 0u;
                        queue.push_back(nb.cell);
                    }
                }
            }
            // Check signed volume of connected component using corner fan
            bool isClosedComp = true;
            for (u32 c : queue) {
                for (const auto& ref : cells[c].loops[0]) {
                    if (ref.edge < edgeCount && edgeInc[ref.edge].size() != 2) { isClosedComp = false; break; }
                }
                if (!isClosedComp) break;
            }
            if (isClosedComp) {
                f64 vol6 = 0.0;
                for (u32 c : queue) {
                    const auto& loop = cells[c].loops[0];
                    if (loop.size() < 2) continue;
                    std::vector<Vec3d> pts;
                    pts.reserve(loop.size());
                    for (const auto& r : loop) {
                        const auto& s = cage.segments[r.edge];
                        pts.push_back(cage.vertices[r.reversed ? s.b : s.a].pos);
                    }
                    Vec3d center{0, 0, 0};
                    for (const auto& p : pts) center = center + p;
                    center = center * (1.0 / static_cast<f64>(pts.size()));
                    const bool fl = cellFlips[c] != 0;
                    for (size_t k = 0; k < pts.size(); ++k) {
                        const Vec3d& a = pts[k];
                        const Vec3d& b = pts[(k + 1) % pts.size()];
                        const Vec3d p1 = fl ? b : a;
                        const Vec3d p2 = fl ? a : b;
                        vol6 += dot(center, cross(p1, p2));
                    }
                }
                if (vol6 < 0.0) {
                    for (u32 c : queue) cellFlips[c] ^= 1u;
                }
            }
        }
    }

    auto addAlias = [&](u32 gpuCellIdx, f32 u, f32 v, Vec2f uv, u32 edgeFlag, bool isFlatCap = false, u32 packedEdgeForCap = 0u) -> u32 {
        const u32 aid = static_cast<u32>(outPlan.aliasUvs.size());
        outPlan.aliasTasks.push_back(gpuCellIdx | 0x80000000u); // Always writePos directly to alias slot!
        outPlan.aliasTasks.push_back(aid);
        outPlan.aliasTasks.push_back(f2u(u));
        outPlan.aliasTasks.push_back(isFlatCap ? packedEdgeForCap : f2u(v));
        outPlan.aliasUvs.push_back(uv);
        outPlan.aliasEdgeFlags.push_back(edgeFlag);
        return aid;
    };

    auto emitTri = [&](u32 a0, u32 a1, u32 a2, bool flip) {
        if (flip) {
            outPlan.indices.push_back(a0);
            outPlan.indices.push_back(a2);
            outPlan.indices.push_back(a1);
        } else {
            outPlan.indices.push_back(a0);
            outPlan.indices.push_back(a1);
            outPlan.indices.push_back(a2);
        }
    };

    // Universal watertight CCW strip stitcher between outer (t in [0..1]) and inner (t in [0..1]) chains
    auto stitchStrip = [&](const std::vector<u32>& oA, const std::vector<f32>& oT,
                           const std::vector<u32>& iA, const std::vector<f32>& iT,
                           bool flip) {
        size_t i = 0, j = 0;
        const size_t oMax = oA.size() - 1;
        const size_t iMax = iA.size() - 1;
        while (i < oMax || j < iMax) {
            if (j == iMax || (i < oMax && oT[i + 1] <= iT[j + 1] + 1e-6f)) {
                emitTri(oA[i], oA[i + 1], iA[j], flip);
                ++i;
            } else {
                emitTri(oA[i], iA[j + 1], iA[j], flip);
                ++j;
            }
        }
    };

    // 3. Emit GPU cellDefs & aliasTasks for every cell
    for (size_t fi = 0; fi < numCells; ++fi) {
        const auto& cell = cells[fi];
        if (cell.loops.empty() || cell.loops[0].size() < 2) continue;
        const auto& loop = cell.loops[0];
        const u32 sides = static_cast<u32>(loop.size());
        const u32 flip  = cellFlips[fi];

        if (sides >= 2 && sides <= 5) {
            const u32 ci = outPlan.cellCount++;
            u32 packed[5]{0, 0, 0, 0, 0};
            u32 ns[5]{1, 1, 1, 1, 1};
            for (u32 k = 0; k < sides; ++k) {
                const u32 eid = std::min<u32>(loop[k].edge, edgeCount - 1u);
                packed[k] = (eid << 1u) | (loop[k].reversed ? 1u : 0u);
                ns[k] = std::max<u32>(1u, edgeSubdivs[eid]);
            }
            outPlan.cellDefs.push_back(sides);
            outPlan.cellDefs.push_back(flip);
            outPlan.cellDefs.push_back(packed[0]);
            outPlan.cellDefs.push_back(packed[1]);
            outPlan.cellDefs.push_back(packed[2]);
            outPlan.cellDefs.push_back(packed[3]);
            outPlan.cellDefs.push_back(packed[4]);
            outPlan.cellDefs.push_back(0u);

            if (sides == 4) {
                const u32 n0 = ns[0], n1 = ns[1], n2 = ns[2], n3 = ns[3];
                const u32 nu = std::max(n0, n2);
                const u32 nv = std::max(n1, n3);

                if (nu == 1 && nv == 1) {
                    const u32 a0 = addAlias(ci, 0.0f, 0.0f, {0.0f, 0.0f}, 1u);
                    const u32 a1 = addAlias(ci, 1.0f, 0.0f, {1.0f, 0.0f}, 1u);
                    const u32 a2 = addAlias(ci, 1.0f, 1.0f, {1.0f, 1.0f}, 1u);
                    const u32 a3 = addAlias(ci, 0.0f, 1.0f, {0.0f, 1.0f}, 1u);
                    emitTri(a0, a1, a2, flip != 0);
                    emitTri(a0, a2, a3, flip != 0);
                } else if (nv == 1) {
                    std::vector<u32> bA, tA;
                    std::vector<f32> bT, tT;
                    for (u32 i = 0; i <= n0; ++i) {
                        const f32 u = static_cast<f32>(i) / static_cast<f32>(n0);
                        bA.push_back(addAlias(ci, u, 0.0f, {u, 0.0f}, 1u));
                        bT.push_back(u);
                    }
                    for (u32 i = 0; i <= n2; ++i) {
                        const f32 u = static_cast<f32>(i) / static_cast<f32>(n2);
                        tA.push_back(addAlias(ci, u, 1.0f, {u, 1.0f}, 1u));
                        tT.push_back(u);
                    }
                    stitchStrip(bA, bT, tA, tT, flip != 0);
                } else if (nu == 1) {
                    std::vector<u32> rA, lA;
                    std::vector<f32> rT, lT;
                    for (u32 j = 0; j <= n1; ++j) {
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(n1);
                        rA.push_back(addAlias(ci, 1.0f, v, {1.0f, v}, 1u));
                        rT.push_back(v);
                    }
                    for (u32 j = 0; j <= n3; ++j) {
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(n3);
                        lA.push_back(addAlias(ci, 0.0f, v, {0.0f, v}, 1u));
                        lT.push_back(v);
                    }
                    stitchStrip(rA, rT, lA, lT, flip != 0);
                } else if (n0 == nu && n2 == nu && n1 == nv && n3 == nv) {
                    const u32 nx1 = nu + 1u;
                    std::vector<u32> grid(static_cast<size_t>(nx1) * (nv + 1u));
                    for (u32 j = 0; j <= nv; ++j) {
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(nv);
                        for (u32 i = 0; i <= nu; ++i) {
                            const f32 u = static_cast<f32>(i) / static_cast<f32>(nu);
                            const u32 ef = (i == 0 || i == nu || j == 0 || j == nv) ? 1u : 0u;
                            grid[static_cast<size_t>(j) * nx1 + i] = addAlias(ci, u, v, {u, v}, ef);
                        }
                    }
                    for (u32 j = 0; j < nv; ++j) {
                        for (u32 i = 0; i < nu; ++i) {
                            const u32 a = grid[static_cast<size_t>(j) * nx1 + i];
                            const u32 b = grid[static_cast<size_t>(j) * nx1 + i + 1];
                            const u32 c = grid[static_cast<size_t>(j + 1) * nx1 + i + 1];
                            const u32 d = grid[static_cast<size_t>(j + 1) * nx1 + i];
                            emitTri(a, b, c, flip != 0);
                            emitTri(a, c, d, flip != 0);
                        }
                    }
                } else {
                    // General mixed per-edge quad: interior (nu-1)x(nv-1) grid + 4 CCW stitchStrips
                    const u32 iw = nu - 1u, ih = nv - 1u;
                    std::vector<u32> inA(static_cast<size_t>(iw) * ih);
                    for (u32 j = 0; j < ih; ++j) {
                        const f32 v = static_cast<f32>(j + 1u) / static_cast<f32>(nv);
                        for (u32 i = 0; i < iw; ++i) {
                            const f32 u = static_cast<f32>(i + 1u) / static_cast<f32>(nu);
                            inA[static_cast<size_t>(j) * iw + i] = addAlias(ci, u, v, {u, v}, 0u);
                        }
                    }
                    for (u32 j = 0; j + 1 < ih; ++j) {
                        for (u32 i = 0; i + 1 < iw; ++i) {
                            const u32 a = inA[static_cast<size_t>(j) * iw + i];
                            const u32 b = inA[static_cast<size_t>(j) * iw + i + 1];
                            const u32 c = inA[static_cast<size_t>(j + 1) * iw + i + 1];
                            const u32 d = inA[static_cast<size_t>(j + 1) * iw + i];
                            emitTri(a, b, c, flip != 0);
                            emitTri(a, c, d, flip != 0);
                        }
                    }
                    const u32 ca[4] = {
                        addAlias(ci, 0.0f, 0.0f, {0.0f, 0.0f}, 1u),
                        addAlias(ci, 1.0f, 0.0f, {1.0f, 0.0f}, 1u),
                        addAlias(ci, 1.0f, 1.0f, {1.0f, 1.0f}, 1u),
                        addAlias(ci, 0.0f, 1.0f, {0.0f, 1.0f}, 1u),
                    };
                    auto buildOuter = [&](u32 sideN, u32 c0, u32 c1, auto uvFn) {
                        std::vector<u32> a{ca[c0]};
                        std::vector<f32> t{0.0f};
                        for (u32 k = 1; k < sideN; ++k) {
                            const f32 s = static_cast<f32>(k) / static_cast<f32>(sideN);
                            const Vec2f p = uvFn(s);
                            a.push_back(addAlias(ci, p.x, p.y, p, 1u));
                            t.push_back(s);
                        }
                        a.push_back(ca[c1]);
                        t.push_back(1.0f);
                        return std::pair{std::move(a), std::move(t)};
                    };
                    auto [s0A, s0T] = buildOuter(n0, 0, 1, [](f32 s) { return Vec2f{s, 0.0f}; });
                    auto [s1A, s1T] = buildOuter(n1, 1, 2, [](f32 s) { return Vec2f{1.0f, s}; });
                    auto [s2A, s2T] = buildOuter(n2, 2, 3, [](f32 s) { return Vec2f{1.0f - s, 1.0f}; });
                    auto [s3A, s3T] = buildOuter(n3, 3, 0, [](f32 s) { return Vec2f{0.0f, 1.0f - s}; });

                    std::vector<u32> i0A, i1A, i2A, i3A;
                    std::vector<f32> i0T, i1T, i2T, i3T;
                    for (u32 i = 0; i < iw; ++i) { i0A.push_back(inA[i]); i0T.push_back(static_cast<f32>(i + 1u) / static_cast<f32>(nu)); }
                    for (u32 j = 0; j < ih; ++j) { i1A.push_back(inA[j * iw + (iw - 1)]); i1T.push_back(static_cast<f32>(j + 1u) / static_cast<f32>(nv)); }
                    for (u32 i = 0; i < iw; ++i) { i2A.push_back(inA[(ih - 1) * iw + (iw - 1 - i)]); i2T.push_back(static_cast<f32>(i + 1u) / static_cast<f32>(nu)); }
                    for (u32 j = 0; j < ih; ++j) { i3A.push_back(inA[(ih - 1 - j) * iw]); i3T.push_back(static_cast<f32>(j + 1u) / static_cast<f32>(nv)); }

                    stitchStrip(s0A, s0T, i0A, i0T, flip != 0);
                    stitchStrip(s1A, s1T, i1A, i1T, flip != 0);
                    stitchStrip(s2A, s2T, i2A, i2T, flip != 0);
                    stitchStrip(s3A, s3T, i3A, i3T, flip != 0);
                }
            } else if (sides == 3) {
                const u32 n = std::max({ns[0], ns[1], ns[2]});
                // Triangular barycentric lattice: (i, j) with i >= 0, j >= 0, i + j <= n; w1 = i/n, w2 = j/n
                std::vector<std::vector<u32>> rows(n + 1u);
                for (u32 j = 0; j <= n; ++j) {
                    rows[j].resize(n - j + 1u);
                    for (u32 i = 0; i <= n - j; ++i) {
                        const f32 w1 = static_cast<f32>(i) / static_cast<f32>(n);
                        const f32 w2 = static_cast<f32>(j) / static_cast<f32>(n);
                        const u32 ef = (i == 0 || j == 0 || i + j == n) ? 1u : 0u;
                        rows[j][i] = addAlias(ci, w1, w2, {w1, w2}, ef);
                    }
                }
                for (u32 j = 0; j < n; ++j) {
                    for (u32 i = 0; i < n - j; ++i) {
                        emitTri(rows[j][i], rows[j][i + 1], rows[j + 1][i], flip != 0);
                        if (i + 1 < n - j) {
                            emitTri(rows[j][i + 1], rows[j + 1][i + 1], rows[j + 1][i], flip != 0);
                        }
                    }
                }
            } else if (sides == 2) {
                const u32 nu = std::max({ns[0], ns[1], 2u});
                const u32 nv = std::max<u32>(fsubdiv, 2u);
                const u32 aStart = addAlias(ci, 0.0f, 0.5f, {0.0f, 0.5f}, 1u);
                const u32 aEnd   = addAlias(ci, 1.0f, 0.5f, {1.0f, 0.5f}, 1u);
                std::vector<std::vector<u32>> cols(nu - 1u);
                for (u32 i = 1; i < nu; ++i) {
                    const f32 u = static_cast<f32>(i) / static_cast<f32>(nu);
                    cols[i - 1].resize(nv + 1u);
                    for (u32 j = 0; j <= nv; ++j) {
                        const f32 v = static_cast<f32>(j) / static_cast<f32>(nv);
                        const u32 ef = (j == 0 || j == nv) ? 1u : 0u;
                        cols[i - 1][j] = addAlias(ci, u, v, {u, v}, ef);
                    }
                }
                // Left fan
                for (u32 j = 0; j < nv; ++j) emitTri(aStart, cols[0][j], cols[0][j + 1], flip != 0);
                // Middle quads
                for (u32 i = 0; i + 2 < nu; ++i) {
                    for (u32 j = 0; j < nv; ++j) {
                        emitTri(cols[i][j], cols[i + 1][j], cols[i + 1][j + 1], flip != 0);
                        emitTri(cols[i][j], cols[i + 1][j + 1], cols[i][j + 1], flip != 0);
                    }
                }
                // Right fan
                for (u32 j = 0; j < nv; ++j) emitTri(cols.back()[j], aEnd, cols.back()[j + 1], flip != 0);
            } else if (sides == 5) {
                // Concentric 5-sector pentagon domain (matches kPentVx / kPentVy in evalPentPos!)
                const u32 n = std::max({ns[0], ns[1], ns[2], ns[3], ns[4], 2u});
                const u32 centerAlias = addAlias(ci, 0.0f, 0.0f, {0.5f, 0.5f}, 0u);

                // Rings r = 1..n: each ring has 5*r vertices around the pentagon
                std::vector<std::vector<u32>> rings(n + 1u);
                rings[0] = {centerAlias};
                for (u32 r = 1; r <= n; ++r) {
                    const f32 rf = static_cast<f32>(r) / static_cast<f32>(n);
                    rings[r].reserve(5u * r);
                    for (u32 side = 0; side < 5u; ++side) {
                        const u32 next = (side + 1u) % 5u;
                        for (u32 k = 0; k < r; ++k) {
                            const f32 t = static_cast<f32>(k) / static_cast<f32>(r);
                            const f32 px = rf * (kPentVx[side] * (1.0f - t) + kPentVx[next] * t);
                            const f32 py = rf * (kPentVy[side] * (1.0f - t) + kPentVy[next] * t);
                            const Vec2f uv{0.5f + 0.45f * px, 0.5f + 0.45f * py};
                            rings[r].push_back(addAlias(ci, px, py, uv, r == n ? 1u : 0u));
                        }
                    }
                }
                // Inner star around center
                for (u32 s = 0; s < 5u; ++s) {
                    emitTri(centerAlias, rings[1][s], rings[1][(s + 1u) % 5u], flip != 0);
                }
                // Outer rings r = 2..n
                for (u32 r = 2; r <= n; ++r) {
                    const u32 prevTotal = 5u * (r - 1u);
                    const u32 curTotal  = 5u * r;
                    for (u32 side = 0; side < 5u; ++side) {
                        for (u32 k = 0; k < r; ++k) {
                            const u32 o0 = rings[r][(side * r + k) % curTotal];
                            const u32 o1 = rings[r][(side * r + k + 1u) % curTotal];
                            const u32 i0 = rings[r - 1][(side * (r - 1u) + std::min(k, r - 1u)) % prevTotal];
                            emitTri(i0, o0, o1, flip != 0);
                            if (k + 1u < r) {
                                const u32 i1 = rings[r - 1][(side * (r - 1u) + k + 1u) % prevTotal];
                                emitTri(i0, o1, i1, flip != 0);
                            }
                        }
                    }
                }
            }
        } else {
            // 6+-sided flat cap (sides == 6 sentinel in RMF-Ribbon GPU shader!)
            std::vector<u32> capAliases;
            std::vector<Vec3d> capPts3D;
            std::vector<u32> capPackedEdges;
            std::vector<f32> capParams;

            const u32 ci = outPlan.cellCount++;
            u32 refEdges[3]{0, 0, 0};
            u32 refT16[3]{0, 0, 0};
            u32 refCount = 0;

            for (const auto& r : loop) {
                const u32 eid = std::min<u32>(r.edge, edgeCount - 1u);
                const u32 pk  = (eid << 1u) | (r.reversed ? 1u : 0u);
                const u32 sub = std::max<u32>(1u, edgeSubdivs[eid]);
                const auto& seg = cage.segments[eid];
                const Vec3d p0 = cage.vertices[r.reversed ? seg.b : seg.a].pos;
                const Vec3d p3 = cage.vertices[r.reversed ? seg.a : seg.b].pos;
                const Vec3d p1 = p0 + (r.reversed ? seg.hb : seg.ha);
                const Vec3d p2 = p3 + (r.reversed ? seg.ha : seg.hb);
                for (u32 k = 0; k < sub; ++k) {
                    const f32 t = static_cast<f32>(k) / static_cast<f32>(sub);
                    const f64 s = 1.0 - t;
                    const Vec3d pt = p0 * (s * s * s) + p1 * (3.0 * s * s * t) + p2 * (3.0 * s * t * t) + p3 * (t * t * t);
                    capPts3D.push_back(pt);
                    capPackedEdges.push_back(pk);
                    capParams.push_back(t);
                    if (refCount < 3) {
                        refEdges[refCount] = pk;
                        refT16[refCount]   = static_cast<u32>(std::clamp(std::lround(t * 65535.0), 0l, 65535l));
                        ++refCount;
                    }
                }
            }
            if (capPts3D.size() < 3) { --outPlan.cellCount; continue; }

            // Use 3 well-spaced points along boundary for flat cap plane normal
            const size_t m = capPts3D.size();
            const size_t i1 = m / 3;
            const size_t i2 = (2 * m) / 3;
            refEdges[0] = capPackedEdges[0];  refT16[0] = static_cast<u32>(std::lround(capParams[0] * 65535.0));
            refEdges[1] = capPackedEdges[i1]; refT16[1] = static_cast<u32>(std::lround(capParams[i1] * 65535.0));
            refEdges[2] = capPackedEdges[i2]; refT16[2] = static_cast<u32>(std::lround(capParams[i2] * 65535.0));

            outPlan.cellDefs.push_back(6u);
            outPlan.cellDefs.push_back(flip);
            outPlan.cellDefs.push_back(refEdges[0]);
            outPlan.cellDefs.push_back(refEdges[1]);
            outPlan.cellDefs.push_back(refEdges[2]);
            outPlan.cellDefs.push_back(refT16[0]);
            outPlan.cellDefs.push_back(refT16[1]);
            outPlan.cellDefs.push_back(refT16[2]);

            // Project cap polygon onto its best-fit plane for 2D ear-clipping
            Vec3d nAcc{0, 0, 0};
            for (size_t k = 0; k < m; ++k) {
                nAcc = nAcc + cross(capPts3D[k] - capPts3D[0], capPts3D[(k + 1) % m] - capPts3D[0]);
            }
            const Vec3d capN = normalize(nAcc);
            const Vec3d axU  = normalize(std::abs(capN.x) < 0.8 ? cross(capN, {1, 0, 0}) : cross(capN, {0, 1, 0}));
            const Vec3d axV  = cross(capN, axU);

            std::vector<Vec2f> poly2D(m);
            f32 minX = 1e30f, maxX = -1e30f, minY = 1e30f, maxY = -1e30f;
            for (size_t k = 0; k < m; ++k) {
                const Vec3d d = capPts3D[k] - capPts3D[0];
                poly2D[k] = {static_cast<f32>(dot(d, axU)), static_cast<f32>(dot(d, axV))};
                minX = std::min(minX, poly2D[k].x); maxX = std::max(maxX, poly2D[k].x);
                minY = std::min(minY, poly2D[k].y); maxY = std::max(maxY, poly2D[k].y);
            }
            const f32 span = std::max({maxX - minX, maxY - minY, 1e-4f});
            capAliases.reserve(m);
            for (size_t k = 0; k < m; ++k) {
                const Vec2f uv{(poly2D[k].x - minX) / span, (poly2D[k].y - minY) / span};
                capAliases.push_back(addAlias(ci, capParams[k], 0.0f, uv, 1u, true, capPackedEdges[k]));
            }
            std::vector<u32> earTris;
            if (earClip2D(poly2D, earTris)) {
                for (size_t t = 0; t + 2 < earTris.size(); t += 3) {
                    emitTri(capAliases[earTris[t]], capAliases[earTris[t + 1]], capAliases[earTris[t + 2]], flip != 0);
                }
            }
        }
    }

    outPlan.aliasCount = static_cast<u32>(outPlan.aliasUvs.size());
    outPlan.triCount   = static_cast<u32>(outPlan.indices.size() / 3u);
    if (outPlan.aliasCount == 0 || outPlan.triCount == 0) {
        if (outError) *outError = "RmfRibbonPlan generated empty geometry";
        return false;
    }
    return true;
}

} // namespace frame
