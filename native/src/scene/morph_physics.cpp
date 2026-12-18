#include "scene/morph_physics.hpp"

#include "geometry/retopology.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace frame {

namespace {

void setIdentity3x3(f64 R[9]) {
    R[0] = 1; R[1] = 0; R[2] = 0;
    R[3] = 0; R[4] = 1; R[5] = 0;
    R[6] = 0; R[7] = 0; R[8] = 1;
}

void rotationBetweenUnitVecs(Vec3d a, Vec3d b, f64 R[9]) {
    const f64 c = std::clamp(dot(a, b), -1.0, 1.0);
    if (c > 1.0 - 1e-12) {
        setIdentity3x3(R);
        return;
    }
    const Vec3d v = cross(a, b);
    const f64 s2 = dot(v, v);
    if (s2 < 1e-20) {
        // 180-degree rotation around any axis orthogonal to a
        Vec3d axis = std::abs(a.x) < 0.9 ? cross(a, {1, 0, 0}) : cross(a, {0, 1, 0});
        const f64 al = length(axis);
        if (al < 1e-12) { setIdentity3x3(R); return; }
        axis = axis * (1.0 / al);
        R[0] = 2.0 * axis.x * axis.x - 1.0; R[1] = 2.0 * axis.x * axis.y;       R[2] = 2.0 * axis.x * axis.z;
        R[3] = 2.0 * axis.y * axis.x;       R[4] = 2.0 * axis.y * axis.y - 1.0; R[5] = 2.0 * axis.y * axis.z;
        R[6] = 2.0 * axis.z * axis.x;       R[7] = 2.0 * axis.z * axis.y;       R[8] = 2.0 * axis.z * axis.z - 1.0;
        return;
    }
    const f64 k = (1.0 - c) / s2;
    const f64 vx = v.x, vy = v.y, vz = v.z;
    R[0] = 1.0 + k * (-vy * vy - vz * vz); R[1] = -vz + k * (vx * vy);            R[2] =  vy + k * (vx * vz);
    R[3] =  vz + k * (vy * vx);            R[4] = 1.0 + k * (-vx * vx - vz * vz); R[5] = -vx + k * (vy * vz);
    R[6] = -vy + k * (vz * vx);            R[7] =  vx + k * (vz * vy);            R[8] = 1.0 + k * (-vx * vx - vy * vy);
}

// 3x3 Polar Decomposition rotation extraction for local-star Bezier handle rotation (exact Frame Morph/Physics contract!)
void extractPolarRotation3x3(const f64 A[9], f64 R[9]) {
    for (int i = 0; i < 9; ++i) R[i] = A[i];
    auto det3 = [](const f64 M[9]) {
        return M[0] * (M[4] * M[8] - M[5] * M[7]) -
               M[1] * (M[3] * M[8] - M[5] * M[6]) +
               M[2] * (M[3] * M[7] - M[4] * M[6]);
    };
    if (std::abs(det3(R)) < 1e-18) {
        setIdentity3x3(R);
        return;
    }
    for (int it = 0; it < 24; ++it) {
        const f64 d = det3(R);
        if (std::abs(d) < 1e-24) { setIdentity3x3(R); return; }
        const f64 invD = 1.0 / d;
        f64 invT[9] = {
            (R[4] * R[8] - R[5] * R[7]) * invD, -(R[3] * R[8] - R[5] * R[6]) * invD,  (R[3] * R[7] - R[4] * R[6]) * invD,
           -(R[1] * R[8] - R[2] * R[7]) * invD,  (R[0] * R[8] - R[2] * R[6]) * invD, -(R[0] * R[7] - R[1] * R[6]) * invD,
            (R[1] * R[5] - R[2] * R[4]) * invD, -(R[0] * R[5] - R[2] * R[3]) * invD,  (R[0] * R[4] - R[1] * R[3]) * invD,
        };
        f64 normR = 0.0, normI = 0.0;
        for (int i = 0; i < 9; ++i) { normR += R[i] * R[i]; normI += invT[i] * invT[i]; }
        const f64 gamma = (normR > 1e-24 && normI > 1e-24) ? std::pow(normI / normR, 0.25) : 1.0;
        f64 diff = 0.0;
        for (int i = 0; i < 9; ++i) {
            const f64 next = 0.5 * (gamma * R[i] + invT[i] / gamma);
            diff += (next - R[i]) * (next - R[i]);
            R[i] = next;
        }
        if (diff < 1e-22) break;
    }
}

Vec3d mul3x3(const f64 R[9], Vec3d v) {
    return {
        R[0] * v.x + R[1] * v.y + R[2] * v.z,
        R[3] * v.x + R[4] * v.y + R[5] * v.z,
        R[6] * v.x + R[7] * v.y + R[8] * v.z
    };
}

// Rotates a spline cage's Bezier handles using each vertex's 3x3 polar local-star frame + edge-length ratio
void updateSplineHandlesPolar(const SplineCageData& restCage,
                              const std::vector<Vec3d>& restPositions,
                              const std::vector<std::pair<Vec3d, Vec3d>>& restHandles,
                              SplineCageData& cage) {
    const size_t nv = std::min(cage.vertices.size(), restPositions.size());
    const size_t ns = std::min(cage.segments.size(), restHandles.size());
    if (nv == 0 || ns == 0) return;

    std::vector<std::vector<u32>> adj(nv);
    for (size_t s = 0; s < ns; ++s) {
        const u32 a = cage.segments[s].a, b = cage.segments[s].b;
        if (a < nv && b < nv) {
            adj[a].push_back(b);
            adj[b].push_back(a);
        }
    }

    std::vector<std::array<f64, 9>> vRot(nv);
    for (size_t i = 0; i < nv; ++i) {
        std::vector<std::pair<Vec3d, Vec3d>> dirs;
        dirs.reserve(adj[i].size());
        for (u32 nb : adj[i]) {
            const Vec3d r = restPositions[nb] - restPositions[i];
            const Vec3d c = cage.vertices[nb].pos - cage.vertices[i].pos;
            const f64 rl = length(r), cl = length(c);
            if (rl > 1e-12 && cl > 1e-12) dirs.emplace_back(r * (1.0 / rl), c * (1.0 / cl));
        }
        if (dirs.empty()) {
            setIdentity3x3(vRot[i].data());
            continue;
        }
        if (dirs.size() == 1) {
            rotationBetweenUnitVecs(dirs[0].first, dirs[0].second, vRot[i].data());
            continue;
        }
        f64 A[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
        for (const auto& [r, c] : dirs) {
            A[0] += c.x * r.x; A[1] += c.x * r.y; A[2] += c.x * r.z;
            A[3] += c.y * r.x; A[4] += c.y * r.y; A[5] += c.y * r.z;
            A[6] += c.z * r.x; A[7] += c.z * r.y; A[8] += c.z * r.z;
        }
        // Complete rank-2 planar stars with their oriented normal pair before polar decomposition
        for (size_t a = 0; a < dirs.size(); ++a) {
            for (size_t b = a + 1; b < dirs.size(); ++b) {
                const Vec3d nr = cross(dirs[a].first, dirs[b].first);
                const Vec3d nc = cross(dirs[a].second, dirs[b].second);
                const f64 nrl = length(nr), ncl = length(nc);
                if (nrl > 1e-6 && ncl > 1e-6) {
                    const Vec3d r = nr * (1.0 / nrl);
                    const Vec3d c = nc * (1.0 / ncl);
                    A[0] += c.x * r.x; A[1] += c.x * r.y; A[2] += c.x * r.z;
                    A[3] += c.y * r.x; A[4] += c.y * r.y; A[5] += c.y * r.z;
                    A[6] += c.z * r.x; A[7] += c.z * r.y; A[8] += c.z * r.z;
                }
            }
        }
        const f64 detA = A[0] * (A[4] * A[8] - A[5] * A[7]) -
                         A[1] * (A[3] * A[8] - A[5] * A[6]) +
                         A[2] * (A[3] * A[7] - A[4] * A[6]);
        if (std::abs(detA) < 1e-12) {
            rotationBetweenUnitVecs(dirs[0].first, dirs[0].second, vRot[i].data());
        } else {
            extractPolarRotation3x3(A, vRot[i].data());
        }
    }

    for (size_t s = 0; s < ns; ++s) {
        auto& seg = cage.segments[s];
        if (seg.a >= nv || seg.b >= nv) continue;
        const f64 restLen = std::max(length(restPositions[seg.b] - restPositions[seg.a]), 1e-9);
        const f64 curLen  = length(cage.vertices[seg.b].pos - cage.vertices[seg.a].pos);
        const f64 scale   = std::clamp(curLen / restLen, 0.05, 10.0);
        seg.ha = mul3x3(vRot[seg.a].data(), restHandles[s].first) * scale;
        seg.hb = mul3x3(vRot[seg.b].data(), restHandles[s].second) * scale;
    }
    (void)restCage;
}

f64 evalMorphSplineWeight(f64 w) {
    if (w < 0.0 || w > 1.0) return w;
    // Canonical half-slope cubic Hermite: h01(w) + 0.5*(h10(w) + h11(w)) = 0.5*w + 1.5*w^2 - w^3
    const f64 t2 = w * w;
    const f64 t3 = t2 * w;
    return 0.5 * w + 1.5 * t2 - t3;
}

// =============================================================================
// FrameMorphMath Region-Key Evaluator (100% parity with index.html FrameMorphMath)
// =============================================================================

struct EvalMorphRegionItem {
    const MorphRegionOp* src = nullptr;
    std::array<f64, 4>   r{0.0, 0.0, 0.0, 1.0};
    Vec3d                t{0.0, 0.0, 0.0};
    Vec3d                s{1.0, 1.0, 1.0};
    bool                 hasLinear = false;
    std::array<f64, 4>   linAr{0.0, 0.0, 0.0, 1.0}, linBr{0.0, 0.0, 0.0, 1.0};
    Vec3d                linAt{0.0, 0.0, 0.0}, linBt{0.0, 0.0, 0.0};
    Vec3d                linAs{1.0, 1.0, 1.0}, linBs{1.0, 1.0, 1.0};
    f64                  linU = 0.0;
};

std::array<f64, 4> slerpMorphQuat(std::array<f64, 4> a, std::array<f64, 4> b, f64 t) {
    f64 d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (d < 0.0) {
        b = {-b[0], -b[1], -b[2], -b[3]};
        d = -d;
    }
    if (d > 0.9995) {
        std::array<f64, 4> m{
            a[0] + (b[0] - a[0]) * t,
            a[1] + (b[1] - a[1]) * t,
            a[2] + (b[2] - a[2]) * t,
            a[3] + (b[3] - a[3]) * t,
        };
        const f64 n = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2] + m[3] * m[3]);
        const f64 inv = n > 0.0 ? (1.0 / n) : 1.0;
        return {m[0] * inv, m[1] * inv, m[2] * inv, m[3] * inv};
    }
    const f64 h = std::acos(std::min(1.0, d));
    const f64 s = std::sin(h);
    const f64 wa = std::sin((1.0 - t) * h) / s;
    const f64 wb = std::sin(t * h) / s;
    return {
        a[0] * wa + b[0] * wb,
        a[1] * wa + b[1] * wb,
        a[2] * wa + b[2] * wb,
        a[3] * wa + b[3] * wb,
    };
}

Vec3d rotateByMorphQuat(Vec3d p, const std::array<f64, 4>& q) {
    const Vec3d u{q[0], q[1], q[2]};
    const Vec3d v = cross(u, p) * 2.0;
    return p + v * q[3] + cross(u, v);
}

void interpolateMorphPoseKeys(const MorphPose& pose, f64 q, std::vector<EvalMorphRegionItem>& outItems) {
    outItems.clear();
    if (pose.keys.empty()) return;
    for (const auto& k : pose.keys) {
        if (std::abs(k.q - q) < 1e-12) {
            outItems.reserve(k.regions.size());
            for (const auto& r : k.regions) {
                EvalMorphRegionItem item{};
                item.src = &r;
                item.r   = r.r;
                item.t   = r.t;
                item.s   = r.s;
                outItems.push_back(item);
            }
            return;
        }
    }

    std::vector<size_t> order(pose.keys.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t lhs, size_t rhs) {
        return pose.keys[lhs].q < pose.keys[rhs].q;
    });

    size_t aIdx = order.front(), bIdx = order.back();
    for (size_t i = 0; i + 1 < order.size(); ++i) {
        if (q >= pose.keys[order[i]].q && q <= pose.keys[order[i + 1]].q) {
            aIdx = order[i];
            bIdx = order[i + 1];
            break;
        }
    }
    if (q <= pose.keys[order.front()].q) aIdx = bIdx = order.front();
    if (q >= pose.keys[order.back()].q)  aIdx = bIdx = order.back();

    const MorphKeyFrame& ka = pose.keys[aIdx];
    const MorphKeyFrame& kb = pose.keys[bIdx];
    f64 t = (aIdx == bIdx || std::abs(kb.q - ka.q) <= 1e-18) ? 0.0 : (q - ka.q) / (kb.q - ka.q);
    if (pose.interp == MorphInterp::Spline) {
        const f64 u = t;
        const f64 u2 = u * u, u3 = u2 * u;
        t = -2.0 * u3 + 3.0 * u2 + (u3 - 2.0 * u2 + u) * ka.slopeOut + (u3 - u2) * kb.slopeIn;
    }

    struct RegionPair {
        const MorphRegionOp* a = nullptr;
        const MorphRegionOp* b = nullptr;
    };
    std::vector<RegionPair> pairs;
    std::unordered_map<std::string, size_t> pairLookup;
    auto collectSide = [&](const std::vector<MorphRegionOp>& regs, bool isSideA) {
        std::unordered_map<std::string, u32> counts;
        for (const auto& r : regs) {
            std::string sup = r.supportKey;
            if (sup.empty()) {
                for (size_t i = 0; i < r.ids.size(); ++i) {
                    if (i > 0) sup.push_back('|');
                    sup += r.ids[i];
                }
            }
            const u32 occ = counts[sup]++;
            std::string pairKey = sup;
            pairKey.push_back('\x1f');
            pairKey += std::to_string(occ);
            auto [it, inserted] = pairLookup.emplace(std::move(pairKey), pairs.size());
            if (inserted) pairs.push_back({});
            if (isSideA) pairs[it->second].a = &r;
            else         pairs[it->second].b = &r;
        }
    };
    collectSide(ka.regions, true);
    collectSide(kb.regions, false);

    outItems.reserve(pairs.size());
    for (const auto& pr : pairs) {
        const MorphRegionOp* src = pr.a ? pr.a : pr.b;
        if (!src) continue;
        const std::array<f64, 4> ar = pr.a ? pr.a->r : std::array<f64, 4>{0.0, 0.0, 0.0, 1.0};
        const std::array<f64, 4> br = pr.b ? pr.b->r : std::array<f64, 4>{0.0, 0.0, 0.0, 1.0};
        const Vec3d at = pr.a ? pr.a->t : Vec3d{0.0, 0.0, 0.0};
        const Vec3d bt = pr.b ? pr.b->t : Vec3d{0.0, 0.0, 0.0};
        const Vec3d as = pr.a ? pr.a->s : Vec3d{1.0, 1.0, 1.0};
        const Vec3d bs = pr.b ? pr.b->s : Vec3d{1.0, 1.0, 1.0};

        EvalMorphRegionItem item{};
        item.src = src;
        item.r   = slerpMorphQuat(ar, br, t);
        item.t   = at + (bt - at) * t;
        item.s   = as + (bs - as) * t;
        if (pose.interp == MorphInterp::Linear) {
            item.hasLinear = true;
            item.linAr = ar; item.linBr = br;
            item.linAt = at; item.linBt = bt;
            item.linAs = as; item.linBs = bs;
            item.linU  = t;
        }
        outItems.push_back(item);
    }
}

void applyMorphRegionItem(std::vector<Vec3d>& outPts,
                          const std::vector<Vec3d>& refPts,
                          const std::unordered_map<std::string, u32>& idToSlot,
                          const EvalMorphRegionItem& item) {
    if (!item.src) return;
    const MorphRegionOp& r = *item.src;
    const auto& basisSrc = r.referenceFrame ? refPts : outPts;

    auto it0 = idToSlot.find(r.frame.axes[0]);
    auto it1 = idToSlot.find(r.frame.axes[1]);
    auto it2 = idToSlot.find(r.frame.axes[2]);
    if (it0 == idToSlot.end() || it1 == idToSlot.end() || it2 == idToSlot.end()) return;

    const Vec3d pa = basisSrc[it0->second];
    const Vec3d pb = basisSrc[it1->second];
    const Vec3d pc = basisSrc[it2->second];
    const f64 rawLen = length(pb - pa);
    Vec3d bx = rawLen > 0.0 ? (pb - pa) * (1.0 / rawLen) : Vec3d{0.0, 0.0, 0.0};
    if (length(bx) < 0.5) bx = {1.0, 0.0, 0.0};
    const Vec3d cr = cross(bx, pc - pa);
    const f64 crLen = length(cr);
    Vec3d bz = crLen > 0.0 ? cr * (1.0 / crLen) : Vec3d{0.0, 0.0, 0.0};
    if (length(bz) < 0.5) {
        const Vec3d up = std::abs(bx.y) < 0.9 ? Vec3d{0.0, 1.0, 0.0} : Vec3d{0.0, 0.0, 1.0};
        const Vec3d cr2 = cross(bx, up);
        const f64 cr2Len = length(cr2);
        bz = cr2Len > 0.0 ? cr2 * (1.0 / cr2Len) : Vec3d{0.0, 0.0, 1.0};
    }
    const Vec3d by = cross(bz, bx);
    const f64 bLen = std::max(1e-9, rawLen);

    Vec3d bo{0.0, 0.0, 0.0};
    const size_t anchorN = std::min(r.frame.anchorIds.size(), r.frame.anchorWeights.size());
    for (size_t i = 0; i < anchorN; ++i) {
        auto ait = idToSlot.find(r.frame.anchorIds[i]);
        if (ait != idToSlot.end()) {
            bo = bo + basisSrc[ait->second] * r.frame.anchorWeights[i];
        }
    }
    if (r.frame.hasAnchorOffset) {
        f64 offScale = 1.0;
        if (r.frame.anchorIds.size() > 1u) {
            auto a0 = idToSlot.find(r.frame.anchorIds[0]);
            auto a1 = idToSlot.find(r.frame.anchorIds[1]);
            if (a0 != idToSlot.end() && a1 != idToSlot.end()) {
                offScale = length(basisSrc[a1->second] - basisSrc[a0->second]);
            }
        }
        bo = bo + r.frame.anchorOffset * offScale;
    }

    auto toWorld = [&](Vec3d v) -> Vec3d {
        return bx * v.x + by * v.y + bz * v.z;
    };
    struct WorldOp { f64 m[9]; Vec3d t; };
    auto buildWorldOp = [&](const std::array<f64, 4>& qRot, Vec3d tVec, Vec3d sVec) -> WorldOp {
        const Vec3d c0 = toWorld(rotateByMorphQuat({sVec.x, 0.0, 0.0}, qRot));
        const Vec3d c1 = toWorld(rotateByMorphQuat({0.0, sVec.y, 0.0}, qRot));
        const Vec3d c2 = toWorld(rotateByMorphQuat({0.0, 0.0, sVec.z}, qRot));
        const Vec3d tr = toWorld(tVec * bLen);
        WorldOp op{};
        op.m[0] = c0.x * bx.x + c1.x * by.x + c2.x * bz.x;
        op.m[1] = c0.x * bx.y + c1.x * by.y + c2.x * bz.y;
        op.m[2] = c0.x * bx.z + c1.x * by.z + c2.x * bz.z;
        op.m[3] = c0.y * bx.x + c1.y * by.x + c2.y * bz.x;
        op.m[4] = c0.y * bx.y + c1.y * by.y + c2.y * bz.y;
        op.m[5] = c0.y * bx.z + c1.y * by.z + c2.y * bz.z;
        op.m[6] = c0.z * bx.x + c1.z * by.x + c2.z * bz.x;
        op.m[7] = c0.z * bx.y + c1.z * by.y + c2.z * bz.y;
        op.m[8] = c0.z * bx.z + c1.z * by.z + c2.z * bz.z;
        op.t = bo + tr;
        return op;
    };

    WorldOp wop{};
    if (item.hasLinear) {
        const WorldOp wa = buildWorldOp(item.linAr, item.linAt, item.linAs);
        const WorldOp wc = buildWorldOp(item.linBr, item.linBt, item.linBs);
        const f64 u = item.linU, v = 1.0 - u;
        for (int k = 0; k < 9; ++k) wop.m[k] = wa.m[k] * v + wc.m[k] * u;
        wop.t = wa.t * v + wc.t * u;
    } else {
        wop = buildWorldOp(item.r, item.t, item.s);
    }

    for (const std::string& id : r.ids) {
        auto sit = idToSlot.find(id);
        if (sit == idToSlot.end()) continue;
        Vec3d& qPt = outPts[sit->second];
        const f64 dx = qPt.x - bo.x, dy = qPt.y - bo.y, dz = qPt.z - bo.z;
        qPt = {
            wop.t.x + wop.m[0] * dx + wop.m[1] * dy + wop.m[2] * dz,
            wop.t.y + wop.m[3] * dx + wop.m[4] * dy + wop.m[5] * dz,
            wop.t.z + wop.m[6] * dx + wop.m[7] * dy + wop.m[8] * dz,
        };
    }
}

f64 poseNormalizedQ(const MorphPose& pose, f64 weightFraction) {
    const f64 mn = std::isfinite(pose.minWeight) ? pose.minWeight : 0.0;
    const f64 mx = std::isfinite(pose.maxWeight) ? pose.maxWeight : 1.0;
    return (mx > mn) ? (mn + weightFraction * (mx - mn)) : weightFraction;
}

std::string nextUniquePoseId(const std::vector<MorphPose>& poses) {
    u64 maxNum = poses.size();
    for (const auto& p : poses) {
        if (p.id.rfind("pose_", 0) == 0) {
            char* end = nullptr;
            const unsigned long long v = std::strtoull(p.id.c_str() + 5, &end, 10);
            if (end && *end == '\0' && v > maxNum) maxNum = static_cast<u64>(v);
        }
    }
    std::string id = "pose_" + std::to_string(maxNum + 1u);
    while (std::any_of(poses.begin(), poses.end(), [&](const MorphPose& p) { return p.id == id; })) {
        ++maxNum;
        id = "pose_" + std::to_string(maxNum + 1u);
    }
    return id;
}

} // namespace

// =============================================================================
// MorphTag
// =============================================================================

void MorphTag::capturePolygonRest(const CanonicalMesh& mesh) {
    isSplineDomain = false;
    restPositions  = mesh.positions;
    ++evalRevision;
}

void MorphTag::captureSplineRest(const SplineCageData& cage) {
    isSplineDomain = true;
    restCage       = cage;
    ++evalRevision;
}

void MorphTag::adaptPolygonReference(const CanonicalMesh& newRest, std::span<const i32> oldToNewVertexMap) {
    isSplineDomain = false;
    if (oldToNewVertexMap.empty() && newRest.positions.size() == restPositions.size()) {
        // Same topology: pose deltas remain relative to the updated reference positions.
        restPositions = newRest.positions;
        ++evalRevision;
        return;
    }
    polygonLogicalAliases.clear();
    polygonVertexIds.clear();
    const size_t newCount = newRest.positions.size();
    if (!oldToNewVertexMap.empty()) {
        for (auto& pose : poses) {
            std::vector<std::pair<u32, Vec3f>> remapped;
            remapped.reserve(pose.deltas.size());
            for (const auto& [oldVi, d] : pose.deltas) {
                if (oldVi < oldToNewVertexMap.size()) {
                    const i32 nv = oldToNewVertexMap[oldVi];
                    if (nv >= 0 && static_cast<size_t>(nv) < newCount) {
                        remapped.push_back({static_cast<u32>(nv), d});
                    }
                }
            }
            pose.deltas = std::move(remapped);
        }
    } else {
        // Fallback when caller does not supply an explicit vertex remap: match surviving vertices by nearest old position
        // via an O(N) 3D spatial hash grid (cell width 1.01e-3 > search radius 1e-3 => 27-neighbor probe is exact!).
        const std::vector<Vec3f>& oldRest = restPositions;
        bool anyDeltas = false;
        for (const auto& pose : poses) {
            if (!pose.deltas.empty()) { anyDeltas = true; break; }
        }
        if (anyDeltas && newCount > 0u && !oldRest.empty()) {
            constexpr f64 kInvCell = 1.0 / 1.01e-3;
            auto packCell = [](i64 qx, i64 qy, i64 qz) -> u64 {
                const u64 ux = static_cast<u64>(qx) & 0x1FFFFFull;
                const u64 uy = static_cast<u64>(qy) & 0x1FFFFFull;
                const u64 uz = static_cast<u64>(qz) & 0x1FFFFFull;
                return ux | (uy << 21) | (uz << 42);
            };
            std::unordered_map<u64, u32> cellHead;
            cellHead.reserve(newCount);
            std::vector<u32> nextInCell(newCount, kInvalidU32);
            // Insert in reverse order so linked-list traversal visits indices in ascending order (deterministic tie-break!).
            for (size_t ni = newCount; ni-- > 0u;) {
                const Vec3f& p = newRest.positions[ni];
                const u64 key = packCell(static_cast<i64>(std::floor(static_cast<f64>(p.x) * kInvCell)),
                                         static_cast<i64>(std::floor(static_cast<f64>(p.y) * kInvCell)),
                                         static_cast<i64>(std::floor(static_cast<f64>(p.z) * kInvCell)));
                auto [it, inserted] = cellHead.emplace(key, static_cast<u32>(ni));
                if (!inserted) {
                    nextInCell[ni] = it->second;
                    it->second     = static_cast<u32>(ni);
                }
            }

            std::vector<u8> claimed(newCount, 0u);
            for (auto& pose : poses) {
                std::fill(claimed.begin(), claimed.end(), u8{0});
                std::vector<std::pair<u32, Vec3f>> remapped;
                remapped.reserve(pose.deltas.size() + 8u);

                // Pass 1: claim stationary same-index vertices in O(1)
                std::vector<u8> oldHandled(pose.deltas.size(), 0u);
                for (size_t di = 0; di < pose.deltas.size(); ++di) {
                    const auto& [oldVi, d] = pose.deltas[di];
                    if (oldVi < newCount && oldVi < oldRest.size() && claimed[oldVi] == 0u) {
                        const Vec3f diff = newRest.positions[oldVi] - oldRest[oldVi];
                        if (dot(diff, diff) < 1e-10f) {
                            claimed[oldVi] = 1u;
                            oldHandled[di] = 1u;
                            remapped.push_back({oldVi, d});
                        }
                    }
                }

                // Pass 2: match shifted aliases 1-to-1 against unclaimed vertices via 27-neighbor spatial grid
                for (size_t di = 0; di < pose.deltas.size(); ++di) {
                    if (oldHandled[di] != 0u) continue;
                    const auto& [oldVi, d] = pose.deltas[di];
                    if (oldVi >= oldRest.size()) continue;
                    const Vec3f& target = oldRest[oldVi];
                    const i64 qx = static_cast<i64>(std::floor(static_cast<f64>(target.x) * kInvCell));
                    const i64 qy = static_cast<i64>(std::floor(static_cast<f64>(target.y) * kInvCell));
                    const i64 qz = static_cast<i64>(std::floor(static_cast<f64>(target.z) * kInvCell));
                    u32 best   = kInvalidU32;
                    f32 bestD2 = 1e-6f;
                    for (i64 dz = -1; dz <= 1; ++dz) {
                        for (i64 dy = -1; dy <= 1; ++dy) {
                            for (i64 dx = -1; dx <= 1; ++dx) {
                                auto it = cellHead.find(packCell(qx + dx, qy + dy, qz + dz));
                                if (it == cellHead.end()) continue;
                                for (u32 ni = it->second; ni != kInvalidU32; ni = nextInCell[ni]) {
                                    if (claimed[ni] != 0u) continue;
                                    const Vec3f diff = newRest.positions[ni] - target;
                                    const f32 d2 = dot(diff, diff);
                                    if (d2 < bestD2 || (d2 == bestD2 && best != kInvalidU32 && ni < best)) {
                                        bestD2 = d2;
                                        best   = ni;
                                    }
                                }
                            }
                        }
                    }
                    if (best != kInvalidU32) {
                        claimed[best] = 1u;
                        remapped.push_back({best, d});
                    }
                }

                // Pass 3: propagate corner delta to any newly split shading aliases sharing an identical logical vertex position
                const size_t baseRemapped = remapped.size();
                for (size_t ri = 0; ri < baseRemapped; ++ri) {
                    const u32 matchedNi = remapped[ri].first;
                    const Vec3f d       = remapped[ri].second;
                    const Vec3f& target = newRest.positions[matchedNi];
                    const i64 qx = static_cast<i64>(std::floor(static_cast<f64>(target.x) * kInvCell));
                    const i64 qy = static_cast<i64>(std::floor(static_cast<f64>(target.y) * kInvCell));
                    const i64 qz = static_cast<i64>(std::floor(static_cast<f64>(target.z) * kInvCell));
                    for (i64 dz = -1; dz <= 1; ++dz) {
                        for (i64 dy = -1; dy <= 1; ++dy) {
                            for (i64 dx = -1; dx <= 1; ++dx) {
                                auto it = cellHead.find(packCell(qx + dx, qy + dy, qz + dz));
                                if (it == cellHead.end()) continue;
                                for (u32 ni = it->second; ni != kInvalidU32; ni = nextInCell[ni]) {
                                    if (claimed[ni] != 0u) continue;
                                    const Vec3f diff = newRest.positions[ni] - target;
                                    if (dot(diff, diff) < 1e-10f) {
                                        claimed[ni] = 1u;
                                        remapped.push_back({ni, d});
                                    }
                                }
                            }
                        }
                    }
                }

                pose.deltas = std::move(remapped);
            }
        } else {
            for (auto& pose : poses) pose.deltas.clear();
        }
    }
    restPositions = newRest.positions;
    ++evalRevision;
}

void MorphTag::adaptSplineReference(const SplineCageData& newRest) {
    isSplineDomain = true;
    // Remap pose deltas by stable SplineVertex::id so topology edits (splits/deletes) preserve unaffected pose deltas
    if (!restCage.vertices.empty()) {
        std::unordered_map<std::string, u32> idToNewIdx;
        idToNewIdx.reserve(newRest.vertices.size());
        for (size_t i = 0; i < newRest.vertices.size(); ++i) {
            idToNewIdx[newRest.vertices[i].id] = static_cast<u32>(i);
        }
        for (auto& pose : poses) {
            std::vector<std::pair<u32, Vec3f>> remapped;
            remapped.reserve(pose.deltas.size());
            for (const auto& [oldVi, d] : pose.deltas) {
                if (oldVi < restCage.vertices.size()) {
                    auto it = idToNewIdx.find(restCage.vertices[oldVi].id);
                    if (it != idToNewIdx.end()) remapped.push_back({it->second, d});
                }
            }
            pose.deltas = std::move(remapped);
        }
    }
    restCage = newRest;
    ++evalRevision;
}

u32 MorphTag::addPoseFromPolygon(const CanonicalMesh& posedMesh, const std::string& name, MorphInterp interp) {
    if (restPositions.empty()) capturePolygonRest(posedMesh);
    MorphPose pose{};
    pose.id     = nextUniquePoseId(poses);
    pose.name   = name.empty() ? ("Pose " + std::to_string(poses.size() + 1)) : name;
    pose.interp = interp;
    const size_t n = std::min(restPositions.size(), posedMesh.positions.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3f d = posedMesh.positions[i] - restPositions[i];
        if (dot(d, d) > 1e-12f) pose.deltas.push_back({static_cast<u32>(i), d});
    }
    poses.push_back(std::move(pose));
    ++evalRevision;
    return static_cast<u32>(poses.size() - 1);
}

u32 MorphTag::addPoseFromSpline(const SplineCageData& posedCage, const std::string& name, MorphInterp interp) {
    if (restCage.vertices.empty()) captureSplineRest(posedCage);
    MorphPose pose{};
    pose.id     = nextUniquePoseId(poses);
    pose.name   = name.empty() ? ("Pose " + std::to_string(poses.size() + 1)) : name;
    pose.interp = interp;
    const size_t n = std::min(restCage.vertices.size(), posedCage.vertices.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3d d = posedCage.vertices[i].pos - restCage.vertices[i].pos;
        if (dot(d, d) > 1e-12) {
            pose.deltas.push_back({static_cast<u32>(i), {static_cast<f32>(d.x), static_cast<f32>(d.y), static_cast<f32>(d.z)}});
        }
    }
    const size_t ns = std::min(restCage.segments.size(), posedCage.segments.size());
    for (size_t s = 0; s < ns; ++s) {
        const Vec3d dha = posedCage.segments[s].ha - restCage.segments[s].ha;
        const Vec3d dhb = posedCage.segments[s].hb - restCage.segments[s].hb;
        const std::string sid = !restCage.segments[s].id.empty() ? restCage.segments[s].id : ("e" + std::to_string(s));
        if (dot(dha, dha) > 1e-12) {
            pose.handleDeltas.push_back({"ha:" + sid, {static_cast<f32>(dha.x), static_cast<f32>(dha.y), static_cast<f32>(dha.z)}});
        }
        if (dot(dhb, dhb) > 1e-12) {
            pose.handleDeltas.push_back({"hb:" + sid, {static_cast<f32>(dhb.x), static_cast<f32>(dhb.y), static_cast<f32>(dhb.z)}});
        }
    }
    poses.push_back(std::move(pose));
    ++evalRevision;
    return static_cast<u32>(poses.size() - 1);
}

bool MorphTag::removePose(u32 poseIdx) {
    if (poseIdx >= poses.size()) return false;
    poses.erase(poses.begin() + static_cast<ptrdiff_t>(poseIdx));
    if (poses.empty()) {
        activePoseIndex = 0;
        activePoseId.clear();
    } else {
        if (poseIdx < activePoseIndex) {
            --activePoseIndex;
        } else if (activePoseIndex >= poses.size()) {
            activePoseIndex = static_cast<u32>(poses.size() - 1);
        }
        activePoseId = poses[activePoseIndex].id;
    }
    ++evalRevision;
    return true;
}

bool MorphTag::renamePose(u32 poseIdx, std::string newName) {
    if (poseIdx >= poses.size() || newName.empty()) return false;
    poses[poseIdx].name = std::move(newName);
    ++evalRevision;
    return true;
}

bool MorphTag::reorderPose(u32 fromIdx, u32 toIdx) {
    if (fromIdx >= poses.size() || toIdx >= poses.size() || fromIdx == toIdx) return false;
    MorphPose item = std::move(poses[fromIdx]);
    poses.erase(poses.begin() + static_cast<ptrdiff_t>(fromIdx));
    poses.insert(poses.begin() + static_cast<ptrdiff_t>(toIdx), std::move(item));
    if (activePoseIndex == fromIdx) activePoseIndex = toIdx;
    else if (fromIdx < activePoseIndex && toIdx >= activePoseIndex) --activePoseIndex;
    else if (fromIdx > activePoseIndex && toIdx <= activePoseIndex) ++activePoseIndex;
    ++evalRevision;
    return true;
}

bool MorphTag::setPoseWeight(u32 poseIdx, f64 weightPct) {
    if (poseIdx >= poses.size() || !std::isfinite(weightPct)) return false;
    if (mode == MorphMode::Modelling) mode = MorphMode::Solve;
    poses[poseIdx].weight = std::clamp(weightPct, -200.0, 200.0);
    ++evalRevision;
    return true;
}

bool MorphTag::setPoseWeightByName(const std::string& name, f64 weightPct) {
    for (u32 i = 0; i < poses.size(); ++i) {
        if (poses[i].name == name) return setPoseWeight(i, weightPct);
    }
    return false;
}

bool MorphTag::setPoseInterp(u32 poseIdx, MorphInterp interp) {
    if (poseIdx >= poses.size()) return false;
    poses[poseIdx].interp = interp;
    ++evalRevision;
    return true;
}

bool MorphTag::commitEditedPoseFromPolygon(const CanonicalMesh& sculptedMesh) {
    if (isSplineDomain || restPositions.empty() || activePoseIndex >= poses.size()) return false;
    auto& pose = poses[activePoseIndex];
    pose.deltas.clear();
    const size_t n = std::min(restPositions.size(), sculptedMesh.positions.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3f d = sculptedMesh.positions[i] - restPositions[i];
        if (dot(d, d) > 1e-12f) pose.deltas.push_back({static_cast<u32>(i), d});
    }
    ++evalRevision;
    return true;
}

bool MorphTag::commitEditedPoseFromSpline(const SplineCageData& sculptedCage) {
    if (!isSplineDomain || restCage.vertices.empty() || activePoseIndex >= poses.size()) return false;
    auto& pose = poses[activePoseIndex];
    pose.deltas.clear();
    pose.handleDeltas.clear();
    const size_t n = std::min(restCage.vertices.size(), sculptedCage.vertices.size());
    for (size_t i = 0; i < n; ++i) {
        const Vec3d d = sculptedCage.vertices[i].pos - restCage.vertices[i].pos;
        if (dot(d, d) > 1e-12) {
            pose.deltas.push_back({static_cast<u32>(i), {static_cast<f32>(d.x), static_cast<f32>(d.y), static_cast<f32>(d.z)}});
        }
    }
    const size_t ns = std::min(restCage.segments.size(), sculptedCage.segments.size());
    for (size_t s = 0; s < ns; ++s) {
        const Vec3d dha = sculptedCage.segments[s].ha - restCage.segments[s].ha;
        const Vec3d dhb = sculptedCage.segments[s].hb - restCage.segments[s].hb;
        const std::string sid = !restCage.segments[s].id.empty() ? restCage.segments[s].id : ("e" + std::to_string(s));
        if (dot(dha, dha) > 1e-12) {
            pose.handleDeltas.push_back({"ha:" + sid, {static_cast<f32>(dha.x), static_cast<f32>(dha.y), static_cast<f32>(dha.z)}});
        }
        if (dot(dhb, dhb) > 1e-12) {
            pose.handleDeltas.push_back({"hb:" + sid, {static_cast<f32>(dhb.x), static_cast<f32>(dhb.y), static_cast<f32>(dhb.z)}});
        }
    }
    editSession.suspendAutoEval = false;
    ++evalRevision;
    return true;
}

bool MorphTag::solveWeightsFromTargets(std::span<const std::pair<u32, Vec3f>> targetVertPositions, f64 damping) {
    const size_t P = poses.size();
    if (P == 0 || targetVertPositions.empty()) return false;

    const f64 lam = std::max(damping, 1e-8);
    const size_t restCount = isSplineDomain ? restCage.vertices.size() : restPositions.size();
    auto getRestPos = [&](u32 vi) -> Vec3d {
        if (isSplineDomain) return restCage.vertices[vi].pos;
        const Vec3f& rp = restPositions[vi];
        return {static_cast<f64>(rp.x), static_cast<f64>(rp.y), static_cast<f64>(rp.z)};
    };

    // Collect valid targets
    struct TargetItem { u32 vi; Vec3d rest; Vec3d target; };
    std::vector<TargetItem> items;
    items.reserve(targetVertPositions.size());
    for (const auto& [vi, tp] : targetVertPositions) {
        if (vi >= restCount) continue;
        items.push_back({vi, getRestPos(vi), {static_cast<f64>(tp.x), static_cast<f64>(tp.y), static_cast<f64>(tp.z)}});
    }
    if (items.empty()) return false;

    // Precompute per-pose Arc centroids, spline-neighbor links, and deltas for target vertices
    bool anyNonlinear = false;
    bool anyRegionKeys = false;
    std::vector<Vec3d> arcCentroids(P, {0, 0, 0});
    std::vector<size_t> splinePoseIdx;
    for (size_t p = 0; p < P; ++p) {
        if (!poses[p].keys.empty()) {
            anyRegionKeys = true;
            anyNonlinear  = true;
        }
        if (poses[p].interp != MorphInterp::Linear) anyNonlinear = true;
        if (poses[p].interp == MorphInterp::Spline) splinePoseIdx.push_back(p);
        if (poses[p].interp == MorphInterp::Arc && !poses[p].deltas.empty()) {
            Vec3d c{0, 0, 0};
            for (const auto& [dvIdx, _] : poses[p].deltas) {
                if (dvIdx < restCount) c = c + getRestPos(dvIdx);
            }
            arcCentroids[p] = c * (1.0 / static_cast<f64>(poses[p].deltas.size()));
        }
    }

    // Build FrameMorphMath control space if any pose uses region keys
    std::vector<Vec3d> keyRefPts;
    std::unordered_map<std::string, u32> keyIdToSlot;
    std::vector<u32> itemControlSlot(items.size(), kInvalidU32);
    if (anyRegionKeys) {
        if (isSplineDomain) {
            const size_t nv = restCage.vertices.size();
            const size_t ns = restCage.segments.size();
            keyRefPts.resize(nv + ns * 2u);
            keyIdToSlot.reserve(keyRefPts.size() * 2u);
            for (size_t vi = 0; vi < nv; ++vi) {
                keyRefPts[vi] = restCage.vertices[vi].pos;
                const std::string& id = restCage.vertices[vi].id;
                if (!id.empty()) keyIdToSlot.emplace(id, static_cast<u32>(vi));
                keyIdToSlot.emplace(std::to_string(vi), static_cast<u32>(vi));
            }
            for (size_t si = 0; si < ns; ++si) {
                const auto& seg = restCage.segments[si];
                const std::string sid = !seg.id.empty() ? seg.id : ("e" + std::to_string(si));
                const u32 sHa = static_cast<u32>(nv + si * 2u);
                const u32 sHb = sHa + 1u;
                keyRefPts[sHa] = (seg.a < nv ? restCage.vertices[seg.a].pos : Vec3d{}) + seg.ha;
                keyRefPts[sHb] = (seg.b < nv ? restCage.vertices[seg.b].pos : Vec3d{}) + seg.hb;
                keyIdToSlot.emplace("h:" + sid + ":ha", sHa);
                keyIdToSlot.emplace("h:" + sid + ":hb", sHb);
            }
            for (size_t ti = 0; ti < items.size(); ++ti) itemControlSlot[ti] = items[ti].vi;
        } else if (!polygonLogicalAliases.empty()) {
            const size_t nl = polygonLogicalAliases.size();
            keyRefPts.resize(nl, {0.0, 0.0, 0.0});
            keyIdToSlot.reserve(nl * 2u);
            std::vector<u32> meshToLogical(restPositions.size(), kInvalidU32);
            for (size_t li = 0; li < nl; ++li) {
                for (u32 alias : polygonLogicalAliases[li]) {
                    if (alias < restPositions.size()) {
                        const Vec3f& rp = restPositions[alias];
                        keyRefPts[li] = {static_cast<f64>(rp.x), static_cast<f64>(rp.y), static_cast<f64>(rp.z)};
                        meshToLogical[alias] = static_cast<u32>(li);
                    }
                }
                if (li < polygonVertexIds.size() && !polygonVertexIds[li].empty()) {
                    keyIdToSlot.emplace(polygonVertexIds[li], static_cast<u32>(li));
                }
                keyIdToSlot.emplace(std::to_string(li), static_cast<u32>(li));
            }
            for (size_t ti = 0; ti < items.size(); ++ti) {
                if (items[ti].vi < meshToLogical.size()) itemControlSlot[ti] = meshToLogical[items[ti].vi];
            }
        } else {
            const size_t nv = restPositions.size();
            keyRefPts.resize(nv);
            keyIdToSlot.reserve(nv * 2u);
            for (size_t vi = 0; vi < nv; ++vi) {
                const Vec3f& rp = restPositions[vi];
                keyRefPts[vi] = {static_cast<f64>(rp.x), static_cast<f64>(rp.y), static_cast<f64>(rp.z)};
                if (vi < polygonVertexIds.size() && !polygonVertexIds[vi].empty()) {
                    keyIdToSlot.emplace(polygonVertexIds[vi], static_cast<u32>(vi));
                }
                keyIdToSlot.emplace(std::to_string(vi), static_cast<u32>(vi));
            }
            for (size_t ti = 0; ti < items.size(); ++ti) itemControlSlot[ti] = items[ti].vi;
        }
    }
    std::vector<int> nextSplinePose(P, -1);
    for (size_t k = 0; k + 1 < splinePoseIdx.size(); ++k) {
        nextSplinePose[splinePoseIdx[k]] = static_cast<int>(splinePoseIdx[k + 1]);
    }
    // poseDeltas[p][ti] = delta of pose p at target item ti
    std::vector<std::vector<Vec3d>> poseDeltas(P, std::vector<Vec3d>(items.size(), {0, 0, 0}));
    std::vector<std::vector<bool>>  poseHasDelta(P, std::vector<bool>(items.size(), false));
    for (size_t p = 0; p < P; ++p) {
        for (size_t ti = 0; ti < items.size(); ++ti) {
            for (const auto& [dvIdx, dv] : poses[p].deltas) {
                if (dvIdx == items[ti].vi) {
                    poseDeltas[p][ti] = {static_cast<f64>(dv.x), static_cast<f64>(dv.y), static_cast<f64>(dv.z)};
                    poseHasDelta[p][ti] = true;
                    break;
                }
            }
        }
    }

    auto evalPoseContribution = [&](size_t p, size_t ti, f64 w) -> Vec3d {
        if (!poseHasDelta[p][ti]) return {0, 0, 0};
        const Vec3d& d = poseDeltas[p][ti];
        const auto interp = poses[p].interp;
        if (interp == MorphInterp::Linear) return d * w;
        if (interp == MorphInterp::Spline) {
            const f64 sw = evalMorphSplineWeight(w);
            Vec3d boost{0, 0, 0};
            const int np = nextSplinePose[p];
            if (np >= 0 && w > 0.0 && w < 1.0 && poseHasDelta[static_cast<size_t>(np)][ti]) {
                const f64 h11 = w * w * w - w * w;
                boost = (poseDeltas[static_cast<size_t>(np)][ti] - d) * (0.25 * h11);
            }
            return d * sw + boost;
        }
        // MorphInterp::Arc
        const Vec3d& restP = items[ti].rest;
        const Vec3d& cen = arcCentroids[p];
        const Vec3d r0 = restP - cen;
        const Vec3d r1 = (restP + d) - cen;
        const f64 l0 = length(r0), l1 = length(r1);
        if (l0 > 1e-6 && l1 > 1e-6) {
            const Vec3d u0 = r0 * (1.0 / l0), u1 = r1 * (1.0 / l1);
            const f64 ang = std::acos(std::clamp(dot(u0, u1), -1.0, 1.0));
            if (ang > 1e-3 && ang < kPiD - 1e-3) {
                const Vec3d sl = (u0 * std::sin((1.0 - w) * ang) + u1 * std::sin(w * ang)) * (1.0 / std::sin(ang));
                const f64 iL = l0 + (l1 - l0) * w;
                return (cen + sl * iL) - restP;
            }
        }
        return d * w;
    };

    auto evalFullPredictions = [&](const std::vector<f64>& wv, std::vector<Vec3d>& preds) {
        preds.resize(items.size());
        if (!anyRegionKeys) {
            for (size_t ti = 0; ti < items.size(); ++ti) {
                Vec3d pred = items[ti].rest;
                for (size_t p = 0; p < P; ++p) pred = pred + evalPoseContribution(p, ti, wv[p]);
                preds[ti] = pred;
            }
            return;
        }
        std::vector<Vec3d> outPts = keyRefPts;
        std::vector<EvalMorphRegionItem> regItems;
        for (size_t p = 0; p < P; ++p) {
            if (!poses[p].keys.empty()) {
                const f64 q = poseNormalizedQ(poses[p], (poses[p].maxWeight > poses[p].minWeight)
                                                            ? ((wv[p] - poses[p].minWeight) / (poses[p].maxWeight - poses[p].minWeight))
                                                            : wv[p]);
                interpolateMorphPoseKeys(poses[p], q, regItems);
                for (const auto& ri : regItems) applyMorphRegionItem(outPts, keyRefPts, keyIdToSlot, ri);
            }
        }
        for (size_t ti = 0; ti < items.size(); ++ti) {
            const u32 cs = itemControlSlot[ti];
            Vec3d pred = (cs < outPts.size()) ? outPts[cs] : items[ti].rest;
            for (size_t p = 0; p < P; ++p) {
                if (poses[p].keys.empty()) pred = pred + evalPoseContribution(p, ti, wv[p]);
            }
            preds[ti] = pred;
        }
    };

    auto solveLinearSystem = [&](std::vector<f64> A, std::vector<f64> b) -> std::vector<f64> {
        std::vector<f64> x(P, 0.0);
        for (size_t col = 0; col < P; ++col) {
            size_t piv = col;
            f64 best = std::abs(A[col * P + col]);
            for (size_t r = col + 1; r < P; ++r) {
                if (std::abs(A[r * P + col]) > best) { best = std::abs(A[r * P + col]); piv = r; }
            }
            if (best < 1e-18) continue;
            if (piv != col) {
                for (size_t c = col; c < P; ++c) std::swap(A[col * P + c], A[piv * P + c]);
                std::swap(b[col], b[piv]);
            }
            const f64 diag = A[col * P + col];
            for (size_t r = col + 1; r < P; ++r) {
                const f64 f = A[r * P + col] / diag;
                b[r] -= f * b[col];
                for (size_t c = col; c < P; ++c) A[r * P + c] -= f * A[col * P + c];
            }
        }
        for (size_t r = P; r-- > 0;) {
            f64 sum = b[r];
            for (size_t c = r + 1; c < P; ++c) sum -= A[r * P + c] * x[c];
            const f64 diag = A[r * P + r];
            x[r] = (std::abs(diag) > 1e-18) ? (sum / diag) : 0.0;
        }
        return x;
    };

    // Warm-start + multi-start bounded solve: respects pose [minWeight, maxWeight] and stabilizes drags near current weights
    if (mode == MorphMode::Modelling) mode = MorphMode::Solve;
    std::vector<f64> lo(P, 0.0), hi(P, 1.0), wInit(P, 0.0);
    for (size_t p = 0; p < P; ++p) {
        const f64 mn = std::isfinite(poses[p].minWeight) ? poses[p].minWeight : 0.0;
        const f64 mx = std::isfinite(poses[p].maxWeight) ? poses[p].maxWeight : 1.0;
        lo[p] = (mx > mn) ? mn : -2.0;
        hi[p] = (mx > mn) ? mx : 2.0;
        wInit[p] = std::clamp(poses[p].weight * 0.01, lo[p], hi[p]);
    }

    // FrameMorphMath.inverse leaves an already satisfied target alone. Without
    // this stop, each repeated Solve moves the regularization centre again.
    {
        constexpr f64 tolerance = 0.05 * 0.001; // mm to scene metres
        std::vector<Vec3d> current;
        evalFullPredictions(wInit, current);
        f64 residualSq = 0;
        for (size_t i = 0; i < items.size(); ++i) {
            const Vec3d r = items[i].target - current[i];
            residualSq += dot(r, r);
        }
        if (residualSq <= tolerance * tolerance) return true;
    }

    auto evalCost = [&](const std::vector<f64>& wv, std::vector<Vec3d>& resOut, const std::vector<f64>& regCenter) -> f64 {
        resOut.resize(items.size());
        std::vector<Vec3d> preds;
        evalFullPredictions(wv, preds);
        f64 cost = 0.0;
        for (size_t ti = 0; ti < items.size(); ++ti) {
            const Vec3d r = items[ti].target - preds[ti];
            resOut[ti] = r;
            cost += dot(r, r);
        }
        for (size_t p = 0; p < P; ++p) {
            const f64 dw = wv[p] - regCenter[p];
            cost += lam * dw * dw;
        }
        return cost;
    };

    auto runLm = [&](std::vector<f64> wStart, const std::vector<f64>& regCenter) -> std::pair<f64, std::vector<f64>> {
        std::vector<f64> w = std::move(wStart);
        std::vector<Vec3d> res;
        f64 curCost = evalCost(w, res, regCenter);
        f64 mu = 1e-6;
        constexpr f64 kEps = 1e-7;
        for (int iter = 0; iter < 32; ++iter) {
            std::vector<f64> A(P * P, 0.0);
            std::vector<f64> b(P, 0.0);
            for (size_t p = 0; p < P; ++p) {
                A[p * P + p] = lam + mu;
                b[p] = -lam * (w[p] - regCenter[p]);
            }
            if (anyRegionKeys) {
                std::vector<std::vector<Vec3d>> colJac(P, std::vector<Vec3d>(items.size(), {0, 0, 0}));
                std::vector<Vec3d> predP, predM;
                for (size_t p = 0; p < P; ++p) {
                    std::vector<f64> wp = w, wm = w;
                    wp[p] += kEps;
                    wm[p] -= kEps;
                    evalFullPredictions(wp, predP);
                    evalFullPredictions(wm, predM);
                    for (size_t ti = 0; ti < items.size(); ++ti) {
                        colJac[p][ti] = (predP[ti] - predM[ti]) * (0.5 / kEps);
                    }
                }
                for (size_t ti = 0; ti < items.size(); ++ti) {
                    for (size_t r = 0; r < P; ++r) {
                        if (dot(colJac[r][ti], colJac[r][ti]) <= 1e-24) continue;
                        b[r] += dot(colJac[r][ti], res[ti]);
                        for (size_t c = r; c < P; ++c) {
                            const f64 v = dot(colJac[r][ti], colJac[c][ti]);
                            A[r * P + c] += v;
                            if (r != c) A[c * P + r] += v;
                        }
                    }
                }
            } else {
                for (size_t ti = 0; ti < items.size(); ++ti) {
                    std::vector<Vec3d> jac(P, {0, 0, 0});
                    for (size_t p = 0; p < P; ++p) {
                        if (!poseHasDelta[p][ti]) continue;
                        const Vec3d fp = evalPoseContribution(p, ti, w[p] + kEps);
                        const Vec3d fm = evalPoseContribution(p, ti, w[p] - kEps);
                        jac[p] = (fp - fm) * (0.5 / kEps);
                    }
                    for (size_t r = 0; r < P; ++r) {
                        if (dot(jac[r], jac[r]) <= 1e-24) continue;
                        b[r] += dot(jac[r], res[ti]);
                        for (size_t c = r; c < P; ++c) {
                            const f64 v = dot(jac[r], jac[c]);
                            A[r * P + c] += v;
                            if (r != c) A[c * P + r] += v;
                        }
                    }
                }
            }
            const std::vector<f64> dw = solveLinearSystem(std::move(A), std::move(b));
            f64 stepSq = 0.0;
            std::vector<f64> cand(P);
            for (size_t p = 0; p < P; ++p) {
                cand[p] = std::clamp(w[p] + dw[p], lo[p], hi[p]);
                stepSq += (cand[p] - w[p]) * (cand[p] - w[p]);
            }
            std::vector<Vec3d> candRes;
            const f64 candCost = evalCost(cand, candRes, regCenter);
            if (candCost < curCost) {
                w = std::move(cand);
                res = std::move(candRes);
                curCost = candCost;
                mu = std::max(mu * 0.25, 1e-12);
                if (stepSq < 1e-24) break;
            } else {
                mu *= 8.0;
                if (mu > 1e8) break;
            }
        }
        return {curCost, std::move(w)};
    };

    std::vector<f64> w(P, 0.0);
    if (!anyNonlinear) {
        std::vector<f64> A(P * P, 0.0);
        std::vector<f64> b(P, 0.0);
        for (size_t p = 0; p < P; ++p) {
            A[p * P + p] = lam;
            b[p] = lam * wInit[p];
        }
        for (size_t ti = 0; ti < items.size(); ++ti) {
            const Vec3d dy = items[ti].target - items[ti].rest;
            for (size_t r = 0; r < P; ++r) {
                if (!poseHasDelta[r][ti]) continue;
                b[r] += dot(poseDeltas[r][ti], dy);
                for (size_t c = r; c < P; ++c) {
                    if (!poseHasDelta[c][ti]) continue;
                    const f64 v = dot(poseDeltas[r][ti], poseDeltas[c][ti]);
                    A[r * P + c] += v;
                    if (r != c) A[c * P + r] += v;
                }
            }
        }
        w = solveLinearSystem(std::move(A), std::move(b));
        bool clamped = false;
        for (size_t p = 0; p < P; ++p) {
            const f64 c = std::clamp(w[p], lo[p], hi[p]);
            if (c != w[p]) { w[p] = c; clamped = true; }
        }
        if (clamped) {
            // Projected LM refinement when active bounds are hit
            w = runLm(w, wInit).second;
        }
    } else {
        auto [costWarm, wWarm] = runLm(wInit, wInit);
        std::vector<f64> zeros(P, 0.0);
        for (size_t p = 0; p < P; ++p) zeros[p] = std::clamp(0.0, lo[p], hi[p]);
        auto [costZero, wZero] = runLm(zeros, wInit);
        w = (costZero + 1e-12 < costWarm) ? std::move(wZero) : std::move(wWarm);
    }

    for (size_t p = 0; p < P; ++p) {
        if (std::isfinite(w[p])) {
            poses[p].weight = std::clamp(w[p], lo[p], hi[p]) * 100.0;
        }
    }
    ++evalRevision;
    return true;
}

bool MorphTag::evaluatePolygon(CanonicalMesh& mesh) const {
    if (!enabled || isSplineDomain || restPositions.empty()) return false;
    if (mode == MorphMode::Modelling) return false;
    if (mode == MorphMode::Edit && editSession.suspendAutoEval) return false;
    if (mesh.positions.size() != restPositions.size()) return false;

    mesh.positions = restPositions;

    bool hasActiveRegionKeys = false;
    if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
        hasActiveRegionKeys = !poses[activePoseIndex].keys.empty();
    } else {
        for (const auto& pose : poses) {
            if (!pose.keys.empty()) {
                const f64 w = pose.weight * 0.01;
                if (std::abs(w) >= 1e-6 || std::abs(poseNormalizedQ(pose, w)) >= 1e-12) {
                    hasActiveRegionKeys = true;
                    break;
                }
            }
        }
    }

    if (hasActiveRegionKeys) {
        std::vector<Vec3d> refPts;
        std::unordered_map<std::string, u32> idToSlot;
        const bool useLogicalAliases = !polygonLogicalAliases.empty();
        if (useLogicalAliases) {
            const size_t nl = polygonLogicalAliases.size();
            refPts.resize(nl, {0.0, 0.0, 0.0});
            idToSlot.reserve(nl * 2u);
            for (size_t li = 0; li < nl; ++li) {
                for (u32 alias : polygonLogicalAliases[li]) {
                    if (alias < restPositions.size()) {
                        const Vec3f& rp = restPositions[alias];
                        refPts[li] = {static_cast<f64>(rp.x), static_cast<f64>(rp.y), static_cast<f64>(rp.z)};
                        break;
                    }
                }
                if (li < polygonVertexIds.size() && !polygonVertexIds[li].empty()) {
                    idToSlot.emplace(polygonVertexIds[li], static_cast<u32>(li));
                }
                idToSlot.emplace(std::to_string(li), static_cast<u32>(li));
            }
        } else {
            const size_t nv = restPositions.size();
            refPts.resize(nv);
            idToSlot.reserve(nv * 2u);
            for (size_t vi = 0; vi < nv; ++vi) {
                const Vec3f& rp = restPositions[vi];
                refPts[vi] = {static_cast<f64>(rp.x), static_cast<f64>(rp.y), static_cast<f64>(rp.z)};
                if (vi < polygonVertexIds.size() && !polygonVertexIds[vi].empty()) {
                    idToSlot.emplace(polygonVertexIds[vi], static_cast<u32>(vi));
                }
                idToSlot.emplace(std::to_string(vi), static_cast<u32>(vi));
            }
        }
        std::vector<Vec3d> outPts = refPts;
        std::vector<EvalMorphRegionItem> regItems;
        if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
            const auto& pose = poses[activePoseIndex];
            if (!pose.keys.empty()) {
                interpolateMorphPoseKeys(pose, poseNormalizedQ(pose, 1.0), regItems);
                for (const auto& ri : regItems) applyMorphRegionItem(outPts, refPts, idToSlot, ri);
            }
        } else {
            for (const auto& pose : poses) {
                if (pose.keys.empty()) continue;
                const f64 q = poseNormalizedQ(pose, pose.weight * 0.01);
                interpolateMorphPoseKeys(pose, q, regItems);
                for (const auto& ri : regItems) applyMorphRegionItem(outPts, refPts, idToSlot, ri);
            }
        }
        if (useLogicalAliases) {
            for (size_t li = 0; li < polygonLogicalAliases.size(); ++li) {
                const Vec3f pt{static_cast<f32>(outPts[li].x), static_cast<f32>(outPts[li].y), static_cast<f32>(outPts[li].z)};
                for (u32 alias : polygonLogicalAliases[li]) {
                    if (alias < mesh.positions.size()) mesh.positions[alias] = pt;
                }
            }
        } else {
            for (size_t vi = 0; vi < outPts.size() && vi < mesh.positions.size(); ++vi) {
                mesh.positions[vi] = {static_cast<f32>(outPts[vi].x), static_cast<f32>(outPts[vi].y), static_cast<f32>(outPts[vi].z)};
            }
        }
    }

    // MorphMode::Edit isolates activePoseIndex at 100% weight for direct pose sculpting!
    if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
        if (poses[activePoseIndex].keys.empty()) {
            for (const auto& [vi, d] : poses[activePoseIndex].deltas) {
                if (vi < mesh.positions.size()) mesh.positions[vi] = mesh.positions[vi] + d;
            }
        }
    } else {
        // Collect consecutive MorphInterp::Spline poses for smooth Catmull-Rom cubic trajectory
        std::vector<size_t> splinePoseIdx;
        for (size_t pi = 0; pi < poses.size(); ++pi) {
            if (poses[pi].keys.empty() && poses[pi].interp == MorphInterp::Spline) splinePoseIdx.push_back(pi);
        }
        for (size_t pi = 0; pi < poses.size(); ++pi) {
            const auto& pose = poses[pi];
            if (!pose.keys.empty()) continue;
            const f32 w = static_cast<f32>(pose.weight * 0.01);
            if (std::abs(w) < 1e-6f || pose.deltas.empty()) continue;

            if (pose.interp == MorphInterp::Spline) {
                const f32 sWeight = static_cast<f32>(evalMorphSplineWeight(static_cast<f64>(w)));
                const f32 t = std::clamp(w, 0.0f, 1.0f);
                const f32 h11 = t * t * t - t * t;
                // Find neighbor spline pose for smooth tangent blending if present
                const MorphPose* nextP = nullptr;
                for (size_t k = 0; k + 1 < splinePoseIdx.size(); ++k) {
                    if (splinePoseIdx[k] == pi) { nextP = &poses[splinePoseIdx[k + 1]]; break; }
                }
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi >= mesh.positions.size()) continue;
                    Vec3f tangentBoost{0, 0, 0};
                    if (nextP && w > 0.0f && w < 1.0f) {
                        for (const auto& [nvi, nd] : nextP->deltas) {
                            if (nvi == vi) { tangentBoost = (nd - d) * (0.25f * h11); break; }
                        }
                    }
                    mesh.positions[vi] = mesh.positions[vi] + d * sWeight + tangentBoost;
                }
            } else if (pose.interp == MorphInterp::Arc) {
                // Rotational Arc trajectory around pose's stationary anchor centroid
                Vec3f restCen{0, 0, 0};
                for (const auto& [vi, _] : pose.deltas) {
                    if (vi < restPositions.size()) restCen = restCen + restPositions[vi];
                }
                restCen = restCen * (1.0f / static_cast<f32>(pose.deltas.size()));
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi >= mesh.positions.size()) continue;
                    const Vec3f r0 = restPositions[vi] - restCen;
                    const Vec3f r1 = (restPositions[vi] + d) - restCen;
                    const f32 l0 = length(r0), l1 = length(r1);
                    if (l0 > 1e-5f && l1 > 1e-5f) {
                        const Vec3f u0 = r0 * (1.0f / l0), u1 = r1 * (1.0f / l1);
                        const f32 cosA = std::clamp(dot(u0, u1), -1.0f, 1.0f);
                        const f32 ang  = std::acos(cosA);
                        if (ang > 1e-3f && ang < kPiF - 1e-3f) {
                            const f32 sinA = std::sin(ang);
                            const Vec3f slerpDir = (u0 * std::sin((1.0f - w) * ang) + u1 * std::sin(w * ang)) * (1.0f / sinA);
                            const f32 interpL = l0 + (l1 - l0) * w;
                            mesh.positions[vi] = mesh.positions[vi] + ((restCen + slerpDir * interpL) - restPositions[vi]);
                            continue;
                        }
                    }
                    mesh.positions[vi] = mesh.positions[vi] + d * w;
                }
            } else {
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi < mesh.positions.size()) {
                        mesh.positions[vi] = mesh.positions[vi] + d * w;
                    }
                }
            }
        }
    }

    // Recompute smooth/crease normals in-place preserving authored UVs & topology!
    std::vector<Vec2f> cornerUvs;
    if (mesh.hasAuthoredUv && mesh.uvs.size() == mesh.positions.size()) {
        cornerUvs.resize(mesh.indices.size());
        for (size_t i = 0; i < mesh.indices.size(); ++i) {
            cornerUvs[i] = mesh.uvs[mesh.indices[i]];
        }
    }
    mesh.computeCreaseNormals(cornerUvs);
    mesh.recomputeBounds();
    return true;
}

bool MorphTag::evaluateSpline(SplineCageData& cage) const {
    if (!enabled || !isSplineDomain || restCage.vertices.empty()) return false;
    if (mode == MorphMode::Modelling) return false;
    if (mode == MorphMode::Edit && editSession.suspendAutoEval) return false;
    cage = restCage;
    std::vector<Vec3d> restPos(restCage.vertices.size());
    std::vector<std::pair<Vec3d, Vec3d>> restH(restCage.segments.size());
    for (size_t i = 0; i < restCage.vertices.size(); ++i) restPos[i] = restCage.vertices[i].pos;
    for (size_t i = 0; i < restCage.segments.size(); ++i) restH[i] = {restCage.segments[i].ha, restCage.segments[i].hb};

    bool anyMoved = false;
    bool anyExplicitHandleDelta = false;

    bool hasActiveRegionKeys = false;
    if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
        hasActiveRegionKeys = !poses[activePoseIndex].keys.empty();
    } else {
        for (const auto& pose : poses) {
            if (!pose.keys.empty()) {
                const f64 w = pose.weight * 0.01;
                if (std::abs(w) >= 1e-6 || std::abs(poseNormalizedQ(pose, w)) >= 1e-12) {
                    hasActiveRegionKeys = true;
                    break;
                }
            }
        }
    }

    if (hasActiveRegionKeys) {
        const size_t nv = restCage.vertices.size();
        const size_t ns = restCage.segments.size();
        std::vector<Vec3d> refPts(nv + ns * 2u);
        std::unordered_map<std::string, u32> idToSlot;
        idToSlot.reserve(refPts.size() * 2u);
        for (size_t vi = 0; vi < nv; ++vi) {
            refPts[vi] = restCage.vertices[vi].pos;
            const std::string& id = restCage.vertices[vi].id;
            if (!id.empty()) idToSlot.emplace(id, static_cast<u32>(vi));
            idToSlot.emplace(std::to_string(vi), static_cast<u32>(vi));
        }
        for (size_t si = 0; si < ns; ++si) {
            const auto& seg = restCage.segments[si];
            const std::string sid = !seg.id.empty() ? seg.id : ("e" + std::to_string(si));
            const u32 sHa = static_cast<u32>(nv + si * 2u);
            const u32 sHb = sHa + 1u;
            refPts[sHa] = (seg.a < nv ? restCage.vertices[seg.a].pos : Vec3d{}) + seg.ha;
            refPts[sHb] = (seg.b < nv ? restCage.vertices[seg.b].pos : Vec3d{}) + seg.hb;
            idToSlot.emplace("h:" + sid + ":ha", sHa);
            idToSlot.emplace("h:" + sid + ":hb", sHb);
        }
        std::vector<Vec3d> outPts = refPts;
        std::vector<EvalMorphRegionItem> regItems;
        bool regionTouchedHandles = false;
        auto markHandlesInItems = [&](const std::vector<EvalMorphRegionItem>& items) {
            for (const auto& it : items) {
                if (!it.src) continue;
                for (const auto& id : it.src->ids) {
                    if (id.rfind("h:", 0) == 0) { regionTouchedHandles = true; break; }
                }
            }
        };
        if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
            const auto& pose = poses[activePoseIndex];
            if (!pose.keys.empty()) {
                interpolateMorphPoseKeys(pose, poseNormalizedQ(pose, 1.0), regItems);
                markHandlesInItems(regItems);
                for (const auto& ri : regItems) applyMorphRegionItem(outPts, refPts, idToSlot, ri);
            }
        } else {
            for (const auto& pose : poses) {
                if (pose.keys.empty()) continue;
                const f64 q = poseNormalizedQ(pose, pose.weight * 0.01);
                interpolateMorphPoseKeys(pose, q, regItems);
                markHandlesInItems(regItems);
                for (const auto& ri : regItems) applyMorphRegionItem(outPts, refPts, idToSlot, ri);
            }
        }
        for (size_t vi = 0; vi < nv; ++vi) {
            if (dot(outPts[vi] - refPts[vi], outPts[vi] - refPts[vi]) > 1e-24) anyMoved = true;
            cage.vertices[vi].pos = outPts[vi];
        }
        if (regionTouchedHandles) {
            anyExplicitHandleDelta = true;
            auto snapHandle = [](Vec3d control, Vec3d vertex) -> Vec3d {
                const Vec3d delta = control - vertex;
                const f64 m = std::max({1.0, std::abs(control.x), std::abs(control.y), std::abs(control.z),
                                        std::abs(vertex.x), std::abs(vertex.y), std::abs(vertex.z)});
                return (length(delta) <= 32.0 * 2.2204460492503131e-16 * m) ? Vec3d{0.0, 0.0, 0.0} : delta;
            };
            for (size_t si = 0; si < ns; ++si) {
                auto& seg = cage.segments[si];
                const u32 sHa = static_cast<u32>(nv + si * 2u);
                const u32 sHb = sHa + 1u;
                if (seg.a < nv) seg.ha = snapHandle(outPts[sHa], cage.vertices[seg.a].pos);
                if (seg.b < nv) seg.hb = snapHandle(outPts[sHb], cage.vertices[seg.b].pos);
            }
        }
    }

    auto applyHandleDeltas = [&](const MorphPose& pose, f64 weightScale) {
        if (pose.handleDeltas.empty() || std::abs(weightScale) < 1e-6) return;
        anyExplicitHandleDelta = true;
        for (const auto& [hk, hd] : pose.handleDeltas) {
            if (hk.size() < 4u) continue;
            const bool isHa = (hk.rfind("ha:", 0) == 0);
            const bool isHb = (hk.rfind("hb:", 0) == 0);
            if (!isHa && !isHb) continue;
            std::string idStr = hk.substr(3);
            std::string stripped = idStr;
            if (!stripped.empty() && (stripped[0] == 's' || stripped[0] == 'S' || stripped[0] == 'e' || stripped[0] == 'E')) stripped.erase(stripped.begin());
            bool matchedSeg = false;
            for (size_t si = 0; si < cage.segments.size(); ++si) {
                auto& seg = cage.segments[si];
                const std::string fallbackId = "e" + std::to_string(si);
                if ((!seg.id.empty() && (seg.id == idStr || seg.id == stripped || seg.id == ("s" + stripped) || seg.id == ("e" + stripped))) ||
                    (seg.id.empty() && (idStr == fallbackId || idStr == ("s" + std::to_string(si)) || stripped == std::to_string(si)))) {
                    const Vec3d delta{hd.x * weightScale, hd.y * weightScale, hd.z * weightScale};
                    if (isHa) seg.ha = seg.ha + delta;
                    else      seg.hb = seg.hb + delta;
                    matchedSeg = true;
                    break;
                }
            }
            (void)matchedSeg;
        }
    };

    if (mode == MorphMode::Edit && activePoseIndex < poses.size()) {
        if (poses[activePoseIndex].keys.empty()) {
            for (const auto& [vi, d] : poses[activePoseIndex].deltas) {
                if (vi < cage.vertices.size()) {
                    cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x, d.y, d.z};
                    anyMoved = true;
                }
            }
            applyHandleDeltas(poses[activePoseIndex], 1.0);
        }
    } else {
        std::vector<size_t> splinePoseIdx;
        for (size_t pi = 0; pi < poses.size(); ++pi) {
            if (poses[pi].keys.empty() && poses[pi].interp == MorphInterp::Spline) splinePoseIdx.push_back(pi);
        }
        for (size_t pi = 0; pi < poses.size(); ++pi) {
            const auto& pose = poses[pi];
            if (!pose.keys.empty()) continue;
            const f64 w = pose.weight * 0.01;
            if (std::abs(w) < 1e-6 || (pose.deltas.empty() && pose.handleDeltas.empty())) continue;
            anyMoved = true;
            if (pose.interp == MorphInterp::Arc) {
                Vec3d restCen{0, 0, 0};
                if (!pose.deltas.empty()) {
                    for (const auto& [vi, _] : pose.deltas) {
                        if (vi < restPos.size()) restCen = restCen + restPos[vi];
                    }
                    restCen = restCen * (1.0 / static_cast<f64>(pose.deltas.size()));
                }
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi >= cage.vertices.size()) continue;
                    const Vec3d r0 = restPos[vi] - restCen;
                    const Vec3d r1 = (restPos[vi] + Vec3d{d.x, d.y, d.z}) - restCen;
                    const f64 l0 = length(r0), l1 = length(r1);
                    if (l0 > 1e-6 && l1 > 1e-6) {
                        const Vec3d u0 = r0 * (1.0 / l0), u1 = r1 * (1.0 / l1);
                        const f64 ang = std::acos(std::clamp(dot(u0, u1), -1.0, 1.0));
                        if (ang > 1e-3 && ang < kPiD - 1e-3) {
                            const Vec3d sl = (u0 * std::sin((1.0 - w) * ang) + u1 * std::sin(w * ang)) * (1.0 / std::sin(ang));
                            const f64 iL = l0 + (l1 - l0) * w;
                            cage.vertices[vi].pos = cage.vertices[vi].pos + ((restCen + sl * iL) - restPos[vi]);
                            continue;
                        }
                    }
                    cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * w, d.y * w, d.z * w};
                }
            } else if (pose.interp == MorphInterp::Spline) {
                const f64 sW = evalMorphSplineWeight(w);
                const f64 t = std::clamp(w, 0.0, 1.0);
                const f64 h11 = t * t * t - t * t;
                const MorphPose* nextP = nullptr;
                for (size_t k = 0; k + 1 < splinePoseIdx.size(); ++k) {
                    if (splinePoseIdx[k] == pi) { nextP = &poses[splinePoseIdx[k + 1]]; break; }
                }
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi >= cage.vertices.size()) continue;
                    Vec3d boost{0, 0, 0};
                    if (nextP && w > 0.0 && w < 1.0) {
                        for (const auto& [nvi, nd] : nextP->deltas) {
                            if (nvi == vi) {
                                boost = Vec3d{nd.x - d.x, nd.y - d.y, nd.z - d.z} * (0.25 * h11);
                                break;
                            }
                        }
                    }
                    cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * sW, d.y * sW, d.z * sW} + boost;
                }
            } else {
                for (const auto& [vi, d] : pose.deltas) {
                    if (vi < cage.vertices.size()) {
                        cage.vertices[vi].pos = cage.vertices[vi].pos + Vec3d{d.x * w, d.y * w, d.z * w};
                    }
                }
            }
            applyHandleDeltas(pose, pose.interp == MorphInterp::Spline ? evalMorphSplineWeight(w) : w);
        }
    }
    if (anyMoved && !anyExplicitHandleDelta) {
        updateSplineHandlesPolar(restCage, restPos, restH, cage);
    }
    return true;
}

void SplinePhysicsTag::pinVertices(std::span<const u32> verts, bool pinned, size_t totalVerts, const SplineCageData* cage) {
    if (vertexMasses.size() < totalVerts) vertexMasses.resize(totalVerts, vertexMass);
    std::unordered_map<std::string, size_t> byId;
    if (cage) {
        byId.reserve(namedMasses.size() + verts.size());
        for (size_t i = 0; i < namedMasses.size(); ++i) byId.emplace(namedMasses[i].first, i);
    }
    for (u32 vi : verts) {
        if (vi >= totalVerts) continue;
        const f64 newM = pinned ? 0.0 : 1.0;
        vertexMasses[vi] = newM;
        if (!cage || vi >= cage->vertices.size()) continue;
        const auto& rawId = cage->vertices[vi].id;
        const std::string key = rawId.empty() ? "v" + std::to_string(vi) : rawId;
        const auto [it, inserted] = byId.try_emplace(key, namedMasses.size());
        if (inserted) namedMasses.emplace_back(key, newM);
        else namedMasses[it->second].second = newM;
    }
}

void SplinePhysicsTag::syncNamedMasses(const SplineCageData& cage) {
    const size_t nv = cage.vertices.size();
    if (namedMasses.empty()) return;
    // One lookup per vertex, including sparse pin maps on long animated cages.
    std::unordered_map<std::string_view, f64> overrides;
    overrides.reserve(namedMasses.size());
    for (const auto& [key, mass] : namedMasses) overrides.try_emplace(key, std::max(mass, 0.0));
    vertexMasses.resize(nv);
    for (size_t i = 0; i < nv; ++i) {
        const auto& id = cage.vertices[i].id;
        // A named vertex such as v2 need not occupy slot 2 after HASH load.
        // Only synthesize an index key for a vertex that has no authored ID.
        const auto it = id.empty() ? overrides.find("v" + std::to_string(i)) : overrides.find(id);
        vertexMasses[i] = it == overrides.end() ? vertexMass : it->second;
    }
}

// =============================================================================
// Unified PWA + Native XPBD Substep Solver & Best-Area Star Polar SO(3) Handles
// =============================================================================

namespace {

inline void polarSO3ColMajor(f64 s00, f64 s10, f64 s20,
                             f64 s01, f64 s11, f64 s21,
                             f64 s02, f64 s12, f64 s22,
                             f64 out[9]) {
    f64 r00 = s00, r10 = s10, r20 = s20;
    f64 r01 = s01, r11 = s11, r21 = s21;
    f64 r02 = s02, r12 = s12, r22 = s22;
    const f64 det = r00 * (r11 * r22 - r12 * r21) -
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
        const f64 c00 = r11 * r22 - r12 * r21;
        const f64 c01 = r12 * r20 - r10 * r22;
        const f64 c02 = r10 * r21 - r11 * r20;
        const f64 c10 = r02 * r21 - r01 * r22;
        const f64 c11 = r00 * r22 - r02 * r20;
        const f64 c12 = r01 * r20 - r00 * r21;
        const f64 c20 = r01 * r12 - r02 * r11;
        const f64 c21 = r02 * r10 - r00 * r12;
        const f64 c22 = r00 * r11 - r01 * r10;
        const f64 d = r00 * c00 + r01 * c01 + r02 * c02;
        if (!std::isfinite(d) || std::abs(d) < 1e-12) break;
        const f64 inv = 0.5 / d;
        r00 = 0.5 * r00 + c00 * inv; r01 = 0.5 * r01 + c01 * inv; r02 = 0.5 * r02 + c02 * inv;
        r10 = 0.5 * r10 + c10 * inv; r11 = 0.5 * r11 + c11 * inv; r12 = 0.5 * r12 + c12 * inv;
        r20 = 0.5 * r20 + c20 * inv; r21 = 0.5 * r21 + c21 * inv; r22 = 0.5 * r22 + c22 * inv;
    }
    out[0] = r00; out[1] = r10; out[2] = r20;
    out[3] = r01; out[4] = r11; out[5] = r21;
    out[6] = r02; out[7] = r12; out[8] = r22;
}

inline void vecToVecRotColMajor(f64 ax, f64 ay, f64 az,
                                f64 bx, f64 by, f64 bz,
                                f64 out[9]) {
    const f64 al = std::sqrt(ax * ax + ay * ay + az * az);
    const f64 bl = std::sqrt(bx * bx + by * by + bz * bz);
    if (al < 1e-10 || bl < 1e-10) {
        out[0] = 1; out[1] = 0; out[2] = 0;
        out[3] = 0; out[4] = 1; out[5] = 0;
        out[6] = 0; out[7] = 0; out[8] = 1;
        return;
    }
    ax /= al; ay /= al; az /= al;
    bx /= bl; by /= bl; bz /= bl;
    const f64 vx = ay * bz - az * by;
    const f64 vy = az * bx - ax * bz;
    const f64 vz = ax * by - ay * bx;
    const f64 c = ax * bx + ay * by + az * bz;
    if (c < -0.999999) {
        const f64 px = std::abs(ax) < 0.9 ? 1.0 : 0.0;
        const f64 py = std::abs(ax) < 0.9 ? 0.0 : 1.0;
        const f64 pz = 0.0;
        f64 kx = ay * pz - az * py;
        f64 ky = az * px - ax * pz;
        f64 kz = ax * py - ay * px;
        const f64 kl = std::sqrt(kx * kx + ky * ky + kz * kz);
        const f64 inv = kl > 0.0 ? 1.0 / kl : 1.0;
        kx *= inv; ky *= inv; kz *= inv;
        out[0] = 2 * kx * kx - 1; out[1] = 2 * kx * ky;     out[2] = 2 * kx * kz;
        out[3] = 2 * kx * ky;     out[4] = 2 * ky * ky - 1; out[5] = 2 * ky * kz;
        out[6] = 2 * kx * kz;     out[7] = 2 * ky * kz;     out[8] = 2 * kz * kz - 1;
        return;
    }
    const f64 k = 1.0 / (1.0 + c);
    out[0] = 1.0 - (vy * vy + vz * vz) * k; out[1] = vz + vx * vy * k;             out[2] = -vy + vx * vz * k;
    out[3] = -vz + vx * vy * k;             out[4] = 1.0 - (vx * vx + vz * vz) * k; out[5] = vx + vy * vz * k;
    out[6] = vy + vx * vz * k;              out[7] = -vx + vy * vz * k;             out[8] = 1.0 - (vx * vx + vy * vy) * k;
}

inline void solveXpbdDistConstraint(f64* pos, const f64* invMass,
                                    i32 a, i32 b, f64 restLen, f64 compliance) {
    const f64 wa = invMass[a];
    const f64 wb = invMass[b];
    const f64 wSum = wa + wb;
    if (wSum <= 0.0) return;
    const size_t oa = static_cast<size_t>(a) * 3u;
    const size_t ob = static_cast<size_t>(b) * 3u;
    const f64 dx = pos[ob] - pos[oa];
    const f64 dy = pos[ob + 1] - pos[oa + 1];
    const f64 dz = pos[ob + 2] - pos[oa + 2];
    const f64 dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1e-12) return;
    const f64 diff = (dist - restLen) / (dist * (wSum + compliance));
    if (wa > 0.0) {
        const f64 s = wa * diff;
        pos[oa] += dx * s; pos[oa + 1] += dy * s; pos[oa + 2] += dz * s;
    }
    if (wb > 0.0) {
        const f64 s = wb * diff;
        pos[ob] -= dx * s; pos[ob + 1] -= dy * s; pos[ob + 2] -= dz * s;
    }
}

Vec3d closestPointOnTriangleXpbd(Vec3d p, Vec3d a, Vec3d b, Vec3d c) {
    const Vec3d ab = b - a, ac = c - a, ap = p - a;
    const f64 d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return a;
    const Vec3d bp = p - b;
    const f64 d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return b;
    const f64 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return a + ab * (d1 / (d1 - d3));
    const Vec3d cp = p - c;
    const f64 d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return c;
    const f64 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return a + ac * (d2 / (d2 - d6));
    const f64 va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const f64 denom = 1.0 / std::max(va + vb + vc, 1e-12);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

} // namespace

void stepSplineXpbdAndHandles(const XpbdStepInputs& in) {
    const u32 vCount = in.vCount;
    const u32 eCount = in.eCount;
    const u32 bendCount = in.bendCount;
    if (vCount == 0u || !std::isfinite(in.dt) || in.dt <= 0.0) return;

    const u32 substeps = std::clamp(in.substeps, 1u, 32u);
    const f64 h = in.dt / static_cast<f64>(substeps);
    const f64 gx = in.gravity[0], gy = in.gravity[1], gz = in.gravity[2];
    const f64 dampFactor = std::pow(std::clamp(1.0 - in.damping, 0.0, 1.0), 1.0 / static_cast<f64>(substeps));
    const f64 stiff = std::clamp(in.stiffness, 0.0, 1.0);
    const f64 stretchComp = stiff >= 0.999 ? 0.0 : (1.0 - stiff) * 1e-3 / (h * h);
    const f64 bendStiff = std::clamp(in.bendStiffness, 0.0, 1.0);
    const f64 bendComp = bendStiff >= 0.999 ? 0.0 : (1.0 - bendStiff) * 5e-3 / (h * h);
    const f64 follow = std::clamp(in.followStiffness, 0.0, 1.0);
    const f64 followStep = follow > 0.0 ? 1.0 - std::pow(1.0 - follow, 1.0 / static_cast<f64>(substeps)) : 0.0;

    f64* pos = in.pos;
    f64* prevPos = in.prevPos;
    f64* vel = in.vel;
    const f64* restP = in.restPos;
    const f64* targP = in.targetPos;
    const f64* invM = in.invMass;

    for (u32 s = 0; s < substeps; ++s) {
        for (u32 i = 0; i < vCount; ++i) {
            const size_t o = static_cast<size_t>(i) * 3u;
            if (invM[i] <= 0.0) {
                pos[o]     = prevPos[o]     = targP[o];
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
            for (u32 e = 0; e < eCount; ++e) {
                solveXpbdDistConstraint(pos, invM, in.edges[e * 2u], in.edges[e * 2u + 1u], in.restEdgeLen[e], stretchComp);
            }
        }
        if (bendStiff > 0.0) {
            for (u32 b = 0; b < bendCount; ++b) {
                solveXpbdDistConstraint(pos, invM, in.bendPairs[b * 2u], in.bendPairs[b * 2u + 1u], in.bendRestLen[b], bendComp);
            }
        }
        if (followStep > 0.0) {
            for (u32 i = 0; i < vCount; ++i) {
                if (invM[i] <= 0.0) continue;
                const size_t o = static_cast<size_t>(i) * 3u;
                pos[o]     += (targP[o]     - pos[o])     * followStep;
                pos[o + 1] += (targP[o + 1] - pos[o + 1]) * followStep;
                pos[o + 2] += (targP[o + 2] - pos[o + 2]) * followStep;
            }
        }
        if (in.hasGroundY || in.colliderCount > 0u || in.meshColliderCount > 0u) {
            for (u32 i = 0; i < vCount; ++i) {
                if (invM[i] <= 0.0) continue;
                const size_t o = static_cast<size_t>(i) * 3u;
                f64 px = pos[o], py = pos[o + 1], pz = pos[o + 2];
                if (in.hasGroundY && py < in.groundY) py = in.groundY;
                for (u32 ci = 0; ci < in.colliderCount; ++ci) {
                    const f64* c = in.packedColliders + static_cast<size_t>(ci) * 8u;
                    const f64 rad = c[7];
                    if (c[0] < 0.5) {
                        const f64 dx = px - c[1], dy = py - c[2], dz = pz - c[3];
                        const f64 d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < rad) {
                            const f64 sc = d > 1e-9 ? rad / d : 1.0;
                            px = c[1] + (d > 1e-9 ? dx * sc : 0.0);
                            py = c[2] + (d > 1e-9 ? dy * sc : rad);
                            pz = c[3] + (d > 1e-9 ? dz * sc : 0.0);
                        }
                    } else {
                        const f64 abx = c[4] - c[1], aby = c[5] - c[2], abz = c[6] - c[3];
                        const f64 ab2 = abx * abx + aby * aby + abz * abz;
                        const f64 t = ab2 > 1e-12
                            ? std::clamp(((px - c[1]) * abx + (py - c[2]) * aby + (pz - c[3]) * abz) / ab2, 0.0, 1.0)
                            : 0.0;
                        const f64 qx = c[1] + abx * t, qy = c[2] + aby * t, qz = c[3] + abz * t;
                        const f64 dx = px - qx, dy = py - qy, dz = pz - qz;
                        const f64 d = std::sqrt(dx * dx + dy * dy + dz * dz);
                        if (d < rad) {
                            const f64 sc = d > 1e-9 ? rad / d : 1.0;
                            px = qx + (d > 1e-9 ? dx * sc : 0.0);
                            py = qy + (d > 1e-9 ? dy * sc : rad);
                            pz = qz + (d > 1e-9 ? dz * sc : 0.0);
                        }
                    }
                }
                for (u32 mi = 0; mi < in.meshColliderCount; ++mi) {
                    const auto& mc = in.meshColliders[mi];
                    const f64 m = std::max(mc.margin, 1e-4);
                    if (px < mc.boxMin.x - m || px > mc.boxMax.x + m ||
                        py < mc.boxMin.y - m || py > mc.boxMax.y + m ||
                        pz < mc.boxMin.z - m || pz > mc.boxMax.z + m) continue;
                    const Vec3d curPt{px, py, pz};
                    f64 bestD2 = 1e30;
                    Vec3d bestCp{}, bestN{0.0, 1.0, 0.0};
                    for (const auto& tr : mc.tris) {
                        const Vec3d cp = closestPointOnTriangleXpbd(curPt, tr.a, tr.b, tr.c);
                        const Vec3d diff = curPt - cp;
                        const f64 d2 = dot(diff, diff);
                        if (d2 < bestD2) {
                            bestD2 = d2;
                            bestCp = cp;
                            bestN  = tr.n;
                        }
                    }
                    if (bestD2 < 1e29) {
                        const f64 signedD = dot(curPt - bestCp, bestN);
                        if (signedD < m && bestD2 < (m * 4.0) * (m * 4.0)) {
                            const Vec3d pushed = bestCp + bestN * m;
                            px = pushed.x; py = pushed.y; pz = pushed.z;
                        }
                    }
                }
                pos[o] = px; pos[o + 1] = py; pos[o + 2] = pz;
            }
        }
        const f64 invH = 1.0 / h;
        for (u32 i = 0; i < vCount; ++i) {
            if (invM[i] <= 0.0) continue;
            const size_t o = static_cast<size_t>(i) * 3u;
            vel[o]     = (pos[o]     - prevPos[o])     * invH;
            vel[o + 1] = (pos[o + 1] - prevPos[o + 1]) * invH;
            vel[o + 2] = (pos[o + 2] - prevPos[o + 2]) * invH;
        }
    }

    f64 ke = 0.0, maxDisp = 0.0;
    for (u32 i = 0; i < vCount; ++i) {
        const size_t o = static_cast<size_t>(i) * 3u;
        if (invM[i] > 0.0) {
            const f64 m = 1.0 / invM[i];
            ke += 0.5 * m * (vel[o] * vel[o] + vel[o + 1] * vel[o + 1] + vel[o + 2] * vel[o + 2]);
        }
        const f64 dx = pos[o] - restP[o], dy = pos[o + 1] - restP[o + 1], dz = pos[o + 2] - restP[o + 2];
        const f64 d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > maxDisp) maxDisp = d;
    }
    if (in.outKineticEnergy) *in.outKineticEnergy = ke;
    if (in.outMaxDisplacement) *in.outMaxDisplacement = maxDisp;

    // Local-star Kabsch/Higham polar rotations + rotated scaled handles
    const i32 vCountI = static_cast<i32>(vCount);
    std::vector<f64> rotMats(static_cast<size_t>(vCount) * 9u);
    for (u32 i = 0; i < vCount; ++i) {
        const size_t o3 = static_cast<size_t>(i) * 3u;
        if (in.outPosF32) {
            in.outPosF32[o3]     = static_cast<f32>(pos[o3]);
            in.outPosF32[o3 + 1] = static_cast<f32>(pos[o3 + 1]);
            in.outPosF32[o3 + 2] = static_cast<f32>(pos[o3 + 2]);
        }
        const u32 aBeg = in.adjOffsets[i], aEnd = in.adjOffsets[i + 1u];
        const u32 deg = aEnd - aBeg;
        f64* R = rotMats.data() + static_cast<size_t>(i) * 9u;
        if (deg == 0u) {
            R[0] = 1; R[1] = 0; R[2] = 0; R[3] = 0; R[4] = 1; R[5] = 0; R[6] = 0; R[7] = 0; R[8] = 1;
            continue;
        }
        const f64 rx = restP[o3], ry = restP[o3 + 1], rz = restP[o3 + 2];
        const f64 px = pos[o3],   py = pos[o3 + 1],   pz = pos[o3 + 2];
        if (deg == 1u) {
            const size_t jo = static_cast<size_t>(in.adjData[aBeg]) * 3u;
            vecToVecRotColMajor(restP[jo] - rx, restP[jo + 1] - ry, restP[jo + 2] - rz,
                                pos[jo] - px,   pos[jo + 1] - py,   pos[jo + 2] - pz, R);
            continue;
        }
        f64 s00 = 0, s10 = 0, s20 = 0, s01 = 0, s11 = 0, s21 = 0, s02 = 0, s12 = 0, s22 = 0, lSum = 0;
        for (u32 k = aBeg; k < aEnd; ++k) {
            const size_t jo = static_cast<size_t>(in.adjData[k]) * 3u;
            const f64 d0x = restP[jo] - rx, d0y = restP[jo + 1] - ry, d0z = restP[jo + 2] - rz;
            const f64 d1x = pos[jo]   - px, d1y = pos[jo + 1]   - py, d1z = pos[jo + 2]   - pz;
            lSum += d0x * d0x + d0y * d0y + d0z * d0z;
            s00 += d1x * d0x; s10 += d1y * d0x; s20 += d1z * d0x;
            s01 += d1x * d0y; s11 += d1y * d0y; s21 += d1z * d0y;
            s02 += d1x * d0z; s12 += d1y * d0z; s22 += d1z * d0z;
        }
        const i32 su = in.starPairs[i * 2u], sv = in.starPairs[i * 2u + 1u];
        if (su >= 0 && sv >= 0 && su < vCountI && sv < vCountI) {
            const size_t uo = static_cast<size_t>(su) * 3u, vo = static_cast<size_t>(sv) * 3u;
            const f64 a0x = restP[uo] - rx, a0y = restP[uo + 1] - ry, a0z = restP[uo + 2] - rz;
            const f64 b0x = restP[vo] - rx, b0y = restP[vo + 1] - ry, b0z = restP[vo + 2] - rz;
            const f64 n0x = a0y * b0z - a0z * b0y, n0y = a0z * b0x - a0x * b0z, n0z = a0x * b0y - a0y * b0x;
            const f64 n0l = std::sqrt(n0x * n0x + n0y * n0y + n0z * n0z);
            const f64 a1x = pos[uo] - px, a1y = pos[uo + 1] - py, a1z = pos[uo + 2] - pz;
            const f64 b1x = pos[vo] - px, b1y = pos[vo + 1] - py, b1z = pos[vo + 2] - pz;
            const f64 n1x = a1y * b1z - a1z * b1y, n1y = a1z * b1x - a1x * b1z, n1z = a1x * b1y - a1y * b1x;
            const f64 n1l = std::sqrt(n1x * n1x + n1y * n1y + n1z * n1z);
            if (n0l > 1e-10 && n1l > 1e-10) {
                const f64 scale = (lSum / static_cast<f64>(deg)) / (n0l * n1l);
                s00 += n1x * n0x * scale; s10 += n1y * n0x * scale; s20 += n1z * n0x * scale;
                s01 += n1x * n0y * scale; s11 += n1y * n0y * scale; s21 += n1z * n0y * scale;
                s02 += n1x * n0z * scale; s12 += n1y * n0z * scale; s22 += n1z * n0z * scale;
            }
        }
        polarSO3ColMajor(s00, s10, s20, s01, s11, s21, s02, s12, s22, R);
    }

    if (in.outHandlesF64 || in.outHandlesF32) {
        for (u32 e = 0; e < eCount; ++e) {
            const u32 a = static_cast<u32>(in.edges[e * 2u]);
            const u32 b = static_cast<u32>(in.edges[e * 2u + 1u]);
            const f64 l0 = in.restEdgeLen[e];
            const size_t oa = static_cast<size_t>(a) * 3u, ob = static_cast<size_t>(b) * 3u;
            const f64 dx = pos[ob] - pos[oa], dy = pos[ob + 1] - pos[oa + 1], dz = pos[ob + 2] - pos[oa + 2];
            const f64 l1 = std::sqrt(dx * dx + dy * dy + dz * dz);
            const f64 sc = l0 > 1e-8 ? l1 / l0 : 1.0;
            const size_t ho = static_cast<size_t>(e) * 6u;

            f64 rhx0 = 0.0, rhy0 = 0.0, rhz0 = 0.0;
            const f64 hax = in.restHandles[ho], hay = in.restHandles[ho + 1], haz = in.restHandles[ho + 2];
            if (hax * hax + hay * hay + haz * haz > 1e-18) {
                const f64* ra = rotMats.data() + static_cast<size_t>(a) * 9u;
                rhx0 = (ra[0] * hax + ra[3] * hay + ra[6] * haz) * sc;
                rhy0 = (ra[1] * hax + ra[4] * hay + ra[7] * haz) * sc;
                rhz0 = (ra[2] * hax + ra[5] * hay + ra[8] * haz) * sc;
            }
            f64 rhx1 = 0.0, rhy1 = 0.0, rhz1 = 0.0;
            const f64 hbx = in.restHandles[ho + 3], hby = in.restHandles[ho + 4], hbz = in.restHandles[ho + 5];
            if (hbx * hbx + hby * hby + hbz * hbz > 1e-18) {
                const f64* rb = rotMats.data() + static_cast<size_t>(b) * 9u;
                rhx1 = (rb[0] * hbx + rb[3] * hby + rb[6] * hbz) * sc;
                rhy1 = (rb[1] * hbx + rb[4] * hby + rb[7] * hbz) * sc;
                rhz1 = (rb[2] * hbx + rb[5] * hby + rb[8] * hbz) * sc;
            }
            if (in.outHandlesF64) {
                in.outHandlesF64[ho]     = rhx0;
                in.outHandlesF64[ho + 1] = rhy0;
                in.outHandlesF64[ho + 2] = rhz0;
                in.outHandlesF64[ho + 3] = rhx1;
                in.outHandlesF64[ho + 4] = rhy1;
                in.outHandlesF64[ho + 5] = rhz1;
            }
            if (in.outHandlesF32) {
                in.outHandlesF32[ho]     = static_cast<f32>(rhx0);
                in.outHandlesF32[ho + 1] = static_cast<f32>(rhy0);
                in.outHandlesF32[ho + 2] = static_cast<f32>(rhz0);
                in.outHandlesF32[ho + 3] = static_cast<f32>(rhx1);
                in.outHandlesF32[ho + 4] = static_cast<f32>(rhy1);
                in.outHandlesF32[ho + 5] = static_cast<f32>(rhz1);
            }
        }
    }
}

void SplinePhysicsTag::resetFromCage(const SplineCageData& cage) {
    const size_t nv = cage.vertices.size();
    restPos.resize(nv);
    prevPos.resize(nv);
    vel.assign(nv, {0.0, 0.0, 0.0});
    for (size_t i = 0; i < nv; ++i) {
        restPos[i] = cage.vertices[i].pos;
        prevPos[i] = cage.vertices[i].pos;
    }
    if (!namedMasses.empty()) syncNamedMasses(cage);
    else if (!vertexMasses.empty()) vertexMasses.resize(nv, vertexMass);
    restHandles.resize(cage.segments.size());
    for (size_t i = 0; i < cage.segments.size(); ++i) {
        restHandles[i] = {cage.segments[i].ha, cage.segments[i].hb};
    }

    stretchConstraints.clear();
    bendConstraints.clear();
    std::vector<std::vector<u32>> adj(nv);
    for (const auto& seg : cage.segments) {
        if (seg.a >= nv || seg.b >= nv) continue;
        const f64 l = length(restPos[seg.b] - restPos[seg.a]);
        if (seg.a != seg.b) {
            adj[seg.a].push_back(seg.b);
            adj[seg.b].push_back(seg.a);
        }
        if (seg.a != seg.b && l > 1e-9) {
            stretchConstraints.push_back({seg.a, seg.b, l, stretchStiff});
        }
    }
    // 2-ring bend constraints between opposite neighbors of every vertex (dot < -0.25 matches FrameSplinePhysics)
    std::unordered_set<u64> seenBend;
    for (size_t v = 0; v < nv; ++v) {
        const auto& nbs = adj[v];
        for (size_t i = 0; i < nbs.size(); ++i) {
            const Vec3d da = restPos[nbs[i]] - restPos[v];
            const f64 la = length(da);
            if (la <= 1e-8) continue;
            for (size_t j = i + 1; j < nbs.size(); ++j) {
                const Vec3d db = restPos[nbs[j]] - restPos[v];
                const f64 lb = length(db);
                if (lb <= 1e-8) continue;
                if (dot(da, db) / (la * lb) >= -0.25) continue;
                const u32 a = std::min(nbs[i], nbs[j]);
                const u32 b = std::max(nbs[i], nbs[j]);
                const u64 key = (static_cast<u64>(a) << 32) | b;
                if (seenBend.insert(key).second) {
                    const f64 l = length(restPos[b] - restPos[a]);
                    if (l > 1e-9) bendConstraints.push_back({a, b, l, bendStiff});
                }
            }
        }
    }

    // Precompute CSR adjacency & best non-collinear star pair per vertex (exact PWA parity)
    adjOffsets.resize(nv + 1u, 0u);
    u32 totalAdj = 0u;
    for (size_t v = 0; v < nv; ++v) {
        adjOffsets[v] = totalAdj;
        totalAdj += static_cast<u32>(adj[v].size());
    }
    adjOffsets[nv] = totalAdj;
    adjData.resize(totalAdj);
    for (size_t v = 0, at = 0; v < nv; ++v) {
        for (u32 nb : adj[v]) adjData[at++] = nb;
    }

    starPairs.assign(nv, {-1, -1});
    for (size_t v = 0; v < nv; ++v) {
        const auto& nb = adj[v];
        if (nb.size() < 2u) continue;
        u32 bestA = 0u, bestB = 1u;
        f64 bestArea = 0.0;
        for (size_t a = 0; a < nb.size(); ++a) {
            for (size_t b = a + 1; b < nb.size(); ++b) {
                const Vec3d cr = cross(restPos[nb[a]] - restPos[v], restPos[nb[b]] - restPos[v]);
                const f64 area = dot(cr, cr);
                if (area > bestArea) {
                    bestArea = area;
                    bestA    = nb[a];
                    bestB    = nb[b];
                }
            }
        }
        if (bestArea > 1e-12) {
            starPairs[v] = {static_cast<i32>(bestA), static_cast<i32>(bestB)};
        }
    }

    simStep = 0;
    lastKinetic = 0.0;
    lastMaxDisp = 0.0;
    initialized = true;
}

bool SplinePhysicsTag::restoreToRest(SplineCageData& cage) {
    if (!initialized || restPos.size() != cage.vertices.size()) {
        resetFromCage(cage);
        return true;
    }
    const size_t nv = cage.vertices.size();
    prevPos.resize(nv);
    vel.assign(nv, {0.0, 0.0, 0.0});
    for (size_t i = 0; i < nv; ++i) {
        cage.vertices[i].pos = restPos[i];
        prevPos[i] = restPos[i];
    }
    const size_t ns = std::min(cage.segments.size(), restHandles.size());
    for (size_t s = 0; s < ns; ++s) {
        cage.segments[s].ha = restHandles[s].first;
        cage.segments[s].hb = restHandles[s].second;
    }
    simStep = 0;
    lastKinetic = 0.0;
    lastMaxDisp = 0.0;
    return true;
}

bool SplinePhysicsTag::step(SplineCageData& cage, f64 dtSec, const std::vector<Vec3d>* kinematicTargets) {
    if (!enabled || cage.vertices.empty() || !std::isfinite(dtSec) || dtSec <= 0.0) return false;
    const f64 dt = std::clamp(dtSec, 1.0 / 240.0, 1.0 / 20.0);
    if (!initialized || restPos.size() != cage.vertices.size() ||
        vel.size() != cage.vertices.size() || adjOffsets.size() != cage.vertices.size() + 1u ||
        starPairs.size() != cage.vertices.size() || restHandles.size() != cage.segments.size()) {
        resetFromCage(cage);
    }

    const size_t nv = cage.vertices.size();
    const size_t ns = cage.segments.size();
    std::vector<f64> posFlat(nv * 3u), prevFlat(nv * 3u), velFlat(nv * 3u), restFlat(nv * 3u), targFlat(nv * 3u);
    std::vector<f64> invM(nv, 0.0);
    u32 dynCount = 0u, pinCount = 0u;
    for (size_t i = 0; i < nv; ++i) {
        const f64 m = i < vertexMasses.size() ? vertexMasses[i] : vertexMass;
        const Vec3d tgt = (kinematicTargets && i < kinematicTargets->size())
                              ? (*kinematicTargets)[i]
                              : ((m <= 1e-9) ? cage.vertices[i].pos : restPos[i]);
        if (m <= 1e-9) {
            invM[i] = 0.0;
            ++pinCount;
        } else {
            invM[i] = 1.0 / m;
            ++dynCount;
        }
        const size_t o = i * 3u;
        posFlat[o]  = cage.vertices[i].pos.x; posFlat[o + 1]  = cage.vertices[i].pos.y; posFlat[o + 2]  = cage.vertices[i].pos.z;
        prevFlat[o] = prevPos[i].x;           prevFlat[o + 1] = prevPos[i].y;           prevFlat[o + 2] = prevPos[i].z;
        velFlat[o]  = vel[i].x;               velFlat[o + 1]  = vel[i].y;               velFlat[o + 2]  = vel[i].z;
        restFlat[o] = restPos[i].x;           restFlat[o + 1] = restPos[i].y;           restFlat[o + 2] = restPos[i].z;
        targFlat[o] = tgt.x;                  targFlat[o + 1] = tgt.y;                  targFlat[o + 2] = tgt.z;
    }

    std::vector<i32> segEdges(ns * 2u, 0);
    std::vector<f64> segRestLen(ns, 0.0);
    std::vector<f64> segRestHandles(ns * 6u, 0.0);
    std::vector<f64> outHandles(ns * 6u, 0.0);
    for (size_t s = 0; s < ns; ++s) {
        const u32 a = (cage.segments[s].a < nv) ? cage.segments[s].a : 0u;
        const u32 b = (cage.segments[s].b < nv) ? cage.segments[s].b : 0u;
        segEdges[s * 2u]      = static_cast<i32>(a);
        segEdges[s * 2u + 1u] = static_cast<i32>(b);
        segRestLen[s]         = length(restPos[b] - restPos[a]);
        const size_t ho = s * 6u;
        segRestHandles[ho]     = restHandles[s].first.x;
        segRestHandles[ho + 1] = restHandles[s].first.y;
        segRestHandles[ho + 2] = restHandles[s].first.z;
        segRestHandles[ho + 3] = restHandles[s].second.x;
        segRestHandles[ho + 4] = restHandles[s].second.y;
        segRestHandles[ho + 5] = restHandles[s].second.z;
    }

    const size_t bc = bendConstraints.size();
    std::vector<i32> bendPairs(bc * 2u);
    std::vector<f64> bendRestLen(bc);
    for (size_t b = 0; b < bc; ++b) {
        bendPairs[b * 2u]      = static_cast<i32>(bendConstraints[b].a);
        bendPairs[b * 2u + 1u] = static_cast<i32>(bendConstraints[b].b);
        bendRestLen[b]         = bendConstraints[b].restLen;
    }

    std::vector<i32> starFlat(nv * 2u);
    for (size_t i = 0; i < nv; ++i) {
        starFlat[i * 2u]      = starPairs[i][0];
        starFlat[i * 2u + 1u] = starPairs[i][1];
    }

    std::vector<f64> packedCols(colliders.size() * 8u);
    for (size_t c = 0; c < colliders.size(); ++c) {
        f64* dst = packedCols.data() + c * 8u;
        dst[0] = (colliders[c].kind == PhysicsCollider::Kind::Capsule) ? 1.0 : 0.0;
        dst[1] = colliders[c].a.x; dst[2] = colliders[c].a.y; dst[3] = colliders[c].a.z;
        dst[4] = colliders[c].b.x; dst[5] = colliders[c].b.y; dst[6] = colliders[c].b.z;
        dst[7] = colliders[c].radius;
    }

    f64 ke = 0.0, maxDisp = 0.0;
    XpbdStepInputs xpbd{};
    xpbd.vCount             = static_cast<u32>(nv);
    xpbd.eCount             = static_cast<u32>(ns);
    xpbd.bendCount          = static_cast<u32>(bc);
    xpbd.substeps           = std::clamp(iterations, 1u, 32u);
    xpbd.dt                 = dt;
    xpbd.gravity[0]         = gravity.x;
    xpbd.gravity[1]         = gravity.y;
    xpbd.gravity[2]         = gravity.z;
    xpbd.damping            = damping;
    xpbd.stiffness          = stretchStiff;
    xpbd.bendStiffness      = bendStiff;
    xpbd.followStiffness    = followStiff;
    xpbd.hasGroundY         = hasGroundY;
    xpbd.groundY            = groundY;
    xpbd.pos                = posFlat.data();
    xpbd.prevPos            = prevFlat.data();
    xpbd.vel                = velFlat.data();
    xpbd.restPos            = restFlat.data();
    xpbd.targetPos          = targFlat.data();
    xpbd.invMass            = invM.data();
    xpbd.edges              = segEdges.data();
    xpbd.restEdgeLen        = segRestLen.data();
    xpbd.restHandles        = segRestHandles.data();
    xpbd.bendPairs          = bendPairs.data();
    xpbd.bendRestLen        = bendRestLen.data();
    xpbd.adjOffsets         = adjOffsets.data();
    xpbd.adjData            = adjData.data();
    xpbd.starPairs          = starFlat.data();
    xpbd.packedColliders    = packedCols.empty() ? nullptr : packedCols.data();
    xpbd.colliderCount      = static_cast<u32>(colliders.size());
    xpbd.meshColliders      = meshColliders.empty() ? nullptr : meshColliders.data();
    xpbd.meshColliderCount  = static_cast<u32>(meshColliders.size());
    xpbd.outHandlesF64      = outHandles.data();
    xpbd.outKineticEnergy   = &ke;
    xpbd.outMaxDisplacement = &maxDisp;
    stepSplineXpbdAndHandles(xpbd);

    for (size_t i = 0; i < nv; ++i) {
        const size_t o = i * 3u;
        cage.vertices[i].pos = {posFlat[o], posFlat[o + 1], posFlat[o + 2]};
        prevPos[i]           = {prevFlat[o], prevFlat[o + 1], prevFlat[o + 2]};
        vel[i]               = {velFlat[o], velFlat[o + 1], velFlat[o + 2]};
    }
    for (size_t s = 0; s < ns; ++s) {
        const size_t ho = s * 6u;
        cage.segments[s].ha = {outHandles[ho], outHandles[ho + 1], outHandles[ho + 2]};
        cage.segments[s].hb = {outHandles[ho + 3], outHandles[ho + 4], outHandles[ho + 5]};
    }
    ++simStep;
    lastKinetic      = ke;
    lastMaxDisp      = maxDisp;
    lastDynamicVerts = dynCount;
    lastPinnedVerts  = pinCount;
    return true;
}

// =============================================================================
// CurvatureTag (Live Non-Destructive Retopology)
// =============================================================================

bool CurvatureTag::applyLiveRetopology(CanonicalMesh& targetMesh) {
    if (!retopology) {
        restoreSource(targetMesh);
        return true;
    }
    if (!hasSourceBackup) {
        sourceBackup    = targetMesh;
        hasSourceBackup = true;
    }
    const f32 angRatio = static_cast<f32>(std::clamp(1.0 - (angleDeg - 1.0) / 70.0, 0.12, 0.95));
    cad::RetopoParams rp{};
    rp.targetRatio       = angRatio;
    rp.curvatureWeight   = 2.5f;
    rp.maxDeviation      = std::max(deviation, 0.0);
    rp.smoothRadius      = std::max(smooth, 0.0);
    rp.preserveHardEdges = true;
    rp.preserveBoundary  = true;
    rp.smoothIterations  = smooth > 1e-5 ? std::clamp<u32>(static_cast<u32>(std::ceil(smooth * 12.0)), 1u, 6u) : 0u;
    CanonicalMesh out{};
    const bool ok = !maskedFaces.empty()
                        ? cad::retopologizeSelectedFaces(sourceBackup, maskedFaces, rp, out)
                        : cad::retopologizeQem(sourceBackup, rp, out);
    if (ok && !out.indices.empty()) {
        targetMesh = std::move(out);
        return true;
    }
    return false;
}

void CurvatureTag::restoreSource(CanonicalMesh& targetMesh) {
    if (hasSourceBackup) {
        targetMesh = sourceBackup;
    }
}

} // namespace frame
