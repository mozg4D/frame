#include "geometry/mesh_boolean.hpp"
#include "geometry/boolean_kernel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace frame::cad {

namespace {

bool finitePublicationPosition(Vec3d p) {
    constexpr f64 limit = static_cast<f64>(std::numeric_limits<f32>::max());
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
        std::abs(p.x) <= limit && std::abs(p.y) <= limit && std::abs(p.z) <= limit;
}

inline u64 edgeKeyU64(u32 a, u32 b) {
    const u32 lo = a < b ? a : b;
    const u32 hi = a < b ? b : a;
    return (static_cast<u64>(lo) << 32) | static_cast<u64>(hi);
}

struct PreparedNativeOperand {
    std::vector<f32> positions;
    std::vector<u32> indices;
    std::vector<u32> faceMaterials;
    std::vector<Vec2f> cornerUvs; // 3 * triCount if hasUvs
    bool hasUvs = false;
};

bool prepareNativeOperand(const CanonicalMesh& src,
                          const Mat4d& xform,
                          const Vec3d& origin,
                          u32 baseMatId,
                          std::vector<u32>& combinedPalette,
                          MaterialSlotMap& matToSlot,
                          std::vector<f32>& cagePoints,
                          std::vector<u32>& cageLines,
                          PreparedNativeOperand& out) {
    const size_t vc = src.positions.size();
    const size_t tc = src.indices.size() / 3;
    if (vc == 0 || tc == 0) return false;

    const bool flipWinding = (xform.determinant3x3() < 0.0);
    const bool hasUvs = (src.uvs.size() == vc);
    const bool hasEdgeFlags = (src.triEdgeFlags.size() == tc);

    out.positions.resize(vc * 3);
    for (size_t v = 0; v < vc; ++v) {
        const Vec3d tp = xform.transformPoint({src.positions[v].x, src.positions[v].y, src.positions[v].z}) - origin;
        if (!finitePublicationPosition(tp)) return false;
        out.positions[v * 3 + 0] = static_cast<f32>(tp.x);
        out.positions[v * 3 + 1] = static_cast<f32>(tp.y);
        out.positions[v * 3 + 2] = static_cast<f32>(tp.z);
    }

    // The shared kernel consumes (first point, point count) runs, including for two-point guides.
    auto guide = [&](u32 a, u32 b) {
        if (cagePoints.size() / 3 > UINT32_MAX - 2u) return false;
        cageLines.insert(cageLines.end(), {static_cast<u32>(cagePoints.size() / 3), 2u});
        for (size_t vi : {a, b}) {
            const f32* p = out.positions.data() + vi * 3;
            cagePoints.insert(cagePoints.end(), p, p + 3);
        }
        return true;
    };

    out.indices.reserve(tc * 3);
    out.faceMaterials.reserve(tc);
    out.hasUvs = hasUvs;
    if (hasUvs) out.cornerUvs.reserve(tc * 3);

    for (size_t t = 0; t < tc; ++t) {
        const u32 r0 = src.indices[t * 3 + 0];
        const u32 r1 = src.indices[t * 3 + 1];
        const u32 r2 = src.indices[t * 3 + 2];
        if (r0 >= vc || r1 >= vc || r2 >= vc) continue;

        const u32 i0 = r0;
        const u32 i1 = flipWinding ? r2 : r1;
        const u32 i2 = flipWinding ? r1 : r2;
        out.indices.push_back(i0);
        out.indices.push_back(i1);
        out.indices.push_back(i2);

        if (hasUvs) {
            out.cornerUvs.push_back(src.uvs[i0]);
            out.cornerUvs.push_back(src.uvs[i1]);
            out.cornerUvs.push_back(src.uvs[i2]);
        }

        u32 gMat = baseMatId;
        if (t < src.triMaterialIds.size() && src.triMaterialIds[t] > 0) {
            const size_t pIdx = static_cast<size_t>(src.triMaterialIds[t] - 1u);
            if (pIdx < src.materialPalette.size()) gMat = src.materialPalette[pIdx];
        }
        out.faceMaterials.push_back(registerMaterialSlot(combinedPalette, matToSlot, gMat));

        if (hasEdgeFlags) {
            const u8 ef = src.triEdgeFlags[t];
            if (((ef & 4u) && !guide(r0, r1)) || ((ef & 1u) && !guide(r1, r2)) ||
                ((ef & 2u) && !guide(r2, r0))) return false;
        }
    }
    return !out.indices.empty();
}

Vec2f sampleBarycentricUv(const PreparedNativeOperand& op, u32 faceIdx, Vec3d p) {
    if (!op.hasUvs || static_cast<size_t>(faceIdx) * 3 + 2 >= op.indices.size()) return {0.0f, 0.0f};
    const size_t fo = static_cast<size_t>(faceIdx) * 3;
    const size_t ia = static_cast<size_t>(op.indices[fo + 0]) * 3;
    const size_t ib = static_cast<size_t>(op.indices[fo + 1]) * 3;
    const size_t ic = static_cast<size_t>(op.indices[fo + 2]) * 3;
    const Vec3d a{op.positions[ia], op.positions[ia + 1], op.positions[ia + 2]};
    const Vec3d b{op.positions[ib], op.positions[ib + 1], op.positions[ib + 2]};
    const Vec3d c{op.positions[ic], op.positions[ic + 1], op.positions[ic + 2]};
    const Vec3d v0 = b - a, v1 = c - a, v2 = p - a;
    const f64 d00 = dot(v0, v0), d01 = dot(v0, v1), d11 = dot(v1, v1);
    const f64 d20 = dot(v2, v0), d21 = dot(v2, v1);
    const f64 den = d00 * d11 - d01 * d01;
    f64 w1 = 1.0 / 3.0, w2 = 1.0 / 3.0;
    if (std::abs(den) > 1e-30) {
        w1 = (d11 * d20 - d01 * d21) / den;
        w2 = (d00 * d21 - d01 * d20) / den;
    }
    const f64 w0 = 1.0 - w1 - w2;
    const Vec2f& uv0 = op.cornerUvs[fo + 0];
    const Vec2f& uv1 = op.cornerUvs[fo + 1];
    const Vec2f& uv2 = op.cornerUvs[fo + 2];
    return {
        static_cast<f32>(uv0.x * w0 + uv1.x * w1 + uv2.x * w2),
        static_cast<f32>(uv0.y * w0 + uv1.y * w1 + uv2.y * w2)
    };
}

Vec2f sampleBarycentricUvMulti(const std::vector<PreparedNativeOperand>& ops,
                               const std::vector<u32>& faceEndOffsets,
                               u32 faceIdx,
                               Vec3d p) {
    if (ops.empty() || faceEndOffsets.empty() || faceIdx >= faceEndOffsets.back()) return {0.0f, 0.0f};
    const auto it = std::upper_bound(faceEndOffsets.begin(), faceEndOffsets.end(), faceIdx);
    const size_t partIdx = static_cast<size_t>(it - faceEndOffsets.begin());
    if (partIdx >= ops.size()) return {0.0f, 0.0f};
    const u32 localFace = faceIdx - (partIdx > 0 ? faceEndOffsets[partIdx - 1] : 0u);
    return sampleBarycentricUv(ops[partIdx], localFace, p);
}

} // namespace

f64 computeSignedMeshVolume(const CanonicalMesh& mesh) {
    f64 vol6 = 0.0;
    const size_t tc = mesh.indices.size() / 3;
    for (size_t t = 0; t < tc; ++t) {
        const Vec3f& a = mesh.positions[mesh.indices[t * 3 + 0]];
        const Vec3f& b = mesh.positions[mesh.indices[t * 3 + 1]];
        const Vec3f& c = mesh.positions[mesh.indices[t * 3 + 2]];
        const Vec3d da{a.x, a.y, a.z}, db{b.x, b.y, b.z}, dc{c.x, c.y, c.z};
        vol6 += dot(da, cross(db, dc));
    }
    return vol6 / 6.0;
}

bool computeMeshBooleanParts(std::span<const BooleanPart> partsA,
                             std::span<const BooleanPart> partsB,
                             BooleanOp op,
                             CanonicalMesh& outMesh,
                             JobSystem* jobs,
                             BooleanEvalMeta* outMeta) {
    if (outMeta) *outMeta = {};
    outMesh = CanonicalMesh{};
    outMesh.name = std::string("Boolean_") + booleanOpLabel(op);
    auto fail = [&](std::string message) {
        if (outMeta) { *outMeta = {}; outMeta->error = std::move(message); }
        outMesh = {};
        return false;
    };
    if (partsA.empty() || partsB.empty()) return fail("Boolean requires two non-empty operands");

    f64 creaseDeg = 44.0;
    for (const auto& p : partsA) {
        if (p.mesh) {
            creaseDeg = std::clamp(p.mesh->creaseAngleDeg, 0.0, 180.0);
            break;
        }
    }
    outMesh.creaseAngleDeg = creaseDeg;

    Vec3d bMin{1e308, 1e308, 1e308};
    Vec3d bMax{-1e308, -1e308, -1e308};
    bool anyPt = false;
    auto scanSide = [&](std::span<const BooleanPart> srcParts) {
        for (const auto& bp : srcParts) {
            if (!bp.mesh || bp.mesh->positions.empty() || bp.mesh->indices.empty()) continue;
            for (const Vec3f& p : bp.mesh->positions) {
                const Vec3d tp = bp.xform.transformPoint({p.x, p.y, p.z});
                if (!std::isfinite(tp.x) || !std::isfinite(tp.y) || !std::isfinite(tp.z)) continue;
                bMin.x = std::min(bMin.x, tp.x); bMax.x = std::max(bMax.x, tp.x);
                bMin.y = std::min(bMin.y, tp.y); bMax.y = std::max(bMax.y, tp.y);
                bMin.z = std::min(bMin.z, tp.z); bMax.z = std::max(bMax.z, tp.z);
                anyPt = true;
            }
        }
    };
    scanSide(partsA);
    scanSide(partsB);
    Vec3d localOrigin{0.0, 0.0, 0.0};
    bool needRebase = false;
    if (anyPt) {
        const f64 ext = std::max({bMax.x - bMin.x, bMax.y - bMin.y, bMax.z - bMin.z});
        const f64 maxAbs = std::max({std::abs(bMin.x), std::abs(bMax.x),
                                     std::abs(bMin.y), std::abs(bMax.y),
                                     std::abs(bMin.z), std::abs(bMax.z)});
        if (ext > 0.0 && maxAbs * 1.1920928955078125e-7 > ext * 1e-4) {
            localOrigin = (bMin + bMax) * 0.5;
            needRebase = true;
        }
    }

    std::vector<u32> combinedPalette;
    MaterialSlotMap matToSlot;
    std::vector<f32> cagePoints;
    std::vector<u32> cageLines;

    std::vector<PreparedNativeOperand> opsA;
    std::vector<PreparedNativeOperand> opsB;
    std::vector<u32> faceEndsA;
    std::vector<u32> faceEndsB;
    opsA.reserve(partsA.size());
    opsB.reserve(partsB.size());
    bool preservedUv = false;

    auto prepareSide = [&](std::span<const BooleanPart> srcParts,
                           std::vector<PreparedNativeOperand>& dstOps,
                           std::vector<u32>& faceEnds) -> bool {
        u32 totalFaces = 0;
        for (const auto& bp : srcParts) {
            if (!bp.mesh || bp.mesh->positions.empty() || bp.mesh->indices.empty()) continue;
            PreparedNativeOperand opData{};
            if (!prepareNativeOperand(*bp.mesh, bp.xform, localOrigin, bp.baseMat, combinedPalette, matToSlot, cagePoints, cageLines, opData)) {
                return false;
            }
            if (bp.mesh->hasAuthoredUv) preservedUv = true;
            totalFaces += static_cast<u32>(opData.indices.size() / 3);
            faceEnds.push_back(totalFaces);
            dstOps.push_back(std::move(opData));
        }
        return !dstOps.empty();
    };

    if (!prepareSide(partsA, opsA, faceEndsA)) return fail("Invalid first Boolean operand");
    if (!prepareSide(partsB, opsB, faceEndsB)) return fail("Invalid second Boolean operand");

    std::vector<boolean_kernel::RawPart> rawA;
    std::vector<boolean_kernel::RawPart> rawB;
    rawA.reserve(opsA.size());
    rawB.reserve(opsB.size());
    for (const auto& o : opsA) {
        boolean_kernel::RawPart rp{};
        rp.positions = o.positions.data();
        rp.vertexCount = static_cast<u32>(o.positions.size() / 3);
        rp.indices = o.indices.data();
        rp.indexCount = static_cast<u32>(o.indices.size());
        rp.faceMaterials = o.faceMaterials.data();
        rawA.push_back(rp);
    }
    for (const auto& o : opsB) {
        boolean_kernel::RawPart rp{};
        rp.positions = o.positions.data();
        rp.vertexCount = static_cast<u32>(o.positions.size() / 3);
        rp.indices = o.indices.data();
        rp.indexCount = static_cast<u32>(o.indices.size());
        rp.faceMaterials = o.faceMaterials.data();
        rawB.push_back(rp);
    }

    const boolean_kernel::Op bkOp = (op == BooleanOp::Union)
        ? boolean_kernel::Op::Union
        : (op == BooleanOp::Intersect ? boolean_kernel::Op::Intersection : boolean_kernel::Op::Difference);

    JobSystem* effectiveJobs = jobs ? jobs : &JobSystem::shared();
    const boolean_kernel::BooleanResult res = boolean_kernel::evaluateBoolean3D(
        bkOp,
        rawA,
        rawB,
        cagePoints,
        cageLines,
        effectiveJobs);

    if (!res.ok || !res.report.trusted) {
        if (!res.error.empty()) return fail(res.error);
        if (res.report.ambiguous) return fail("Boolean has ambiguous intersections");
        if (!res.report.topologyValid) return fail("Boolean failed to resolve the intersection topology");
        return fail("Boolean produced invalid Float32 topology (" +
                    std::to_string(res.report.postTransfer.boundaryEdges) + " boundary, " +
                    std::to_string(res.report.postTransfer.nonManifoldEdges) + " non-manifold edges)");
    }
    if (outMeta) {
        outMeta->trusted        = res.report.trusted;
        outMeta->empty          = res.report.empty || res.indices.empty();
        outMeta->disjointBounds = res.report.disjointBounds;
    }
    if (res.indices.empty()) {
        outMesh.recomputeBounds();
        return true;
    }

    const size_t vc = res.positions.size() / 3;
    const size_t tc = res.indices.size() / 3;
    outMesh.positions.resize(vc);
    for (size_t v = 0; v < vc; ++v) {
        outMesh.positions[v] = {res.positions[v * 3 + 0], res.positions[v * 3 + 1], res.positions[v * 3 + 2]};
    }
    outMesh.indices = res.indices;

    if (!combinedPalette.empty()) {
        outMesh.materialPalette = std::move(combinedPalette);
        outMesh.triMaterialIds.resize(tc, 0u);
        for (size_t t = 0; t < tc; ++t) {
            outMesh.triMaterialIds.set(t, (t < res.faceMaterials.size()) ? res.faceMaterials[t] : 0u);
        }
    }

    std::vector<Vec2f> cornerUvs;
    if (preservedUv) {
        cornerUvs.resize(tc * 3, {0.0f, 0.0f});
        for (size_t t = 0; t < tc; ++t) {
            const i32 src = (t < res.triangleSources.size()) ? res.triangleSources[t] : 0;
            if (src == 0) continue;
            const auto& opSide = (src > 0) ? opsA : opsB;
            const auto& endsSide = (src > 0) ? faceEndsA : faceEndsB;
            const u32 faceIdx = static_cast<u32>(std::abs(src) - 1);
            for (size_t k = 0; k < 3; ++k) {
                const Vec3f& pf = outMesh.positions[outMesh.indices[t * 3 + k]];
                cornerUvs[t * 3 + k] = sampleBarycentricUvMulti(opSide, endsSide, faceIdx, {pf.x, pf.y, pf.z});
            }
        }
    }

    // Build triEdgeFlags from exact Boolean displayEdges + operand seams + hard creases
    outMesh.triEdgeFlags.assign(tc, 0u);
    std::unordered_set<u64> displayEdgeSet;
    displayEdgeSet.reserve(res.displayEdges.size());
    for (size_t i = 0; i + 1 < res.displayEdges.size(); i += 2) {
        displayEdgeSet.insert(edgeKeyU64(res.displayEdges[i], res.displayEdges[i + 1]));
    }

    std::vector<Vec3f> triNormals(tc);
    struct EdgeRef { u32 tri = 0; u8 bit = 0; };
    std::unordered_map<u64, std::vector<EdgeRef>> edgeMap;
    edgeMap.reserve(tc * 2);
    for (size_t t = 0; t < tc; ++t) {
        const u32 a = outMesh.indices[t * 3 + 0];
        const u32 b = outMesh.indices[t * 3 + 1];
        const u32 c = outMesh.indices[t * 3 + 2];
        const Vec3f pa = outMesh.positions[a], pb = outMesh.positions[b], pc = outMesh.positions[c];
        triNormals[t] = normalize(cross(pb - pa, pc - pa));
        const u64 ebc = edgeKeyU64(b, c);
        const u64 eca = edgeKeyU64(c, a);
        const u64 eab = edgeKeyU64(a, b);
        u8 flags = 0u;
        if (displayEdgeSet.contains(ebc)) flags |= 1u;
        if (displayEdgeSet.contains(eca)) flags |= 2u;
        if (displayEdgeSet.contains(eab)) flags |= 4u;
        outMesh.triEdgeFlags[t] = flags;
        edgeMap[ebc].push_back({static_cast<u32>(t), 1u});
        edgeMap[eca].push_back({static_cast<u32>(t), 2u});
        edgeMap[eab].push_back({static_cast<u32>(t), 4u});
    }

    const f32 cosHard = std::cos(static_cast<f32>(creaseDeg) * (kPiF / 180.0f));
    for (const auto& [ek, refs] : edgeMap) {
        bool mark = (refs.size() != 2);
        if (!mark && refs.size() == 2) {
            const u32 t0 = refs[0].tri, t1 = refs[1].tri;
            const i32 s0 = (t0 < res.triangleSources.size()) ? res.triangleSources[t0] : 0;
            const i32 s1 = (t1 < res.triangleSources.size()) ? res.triangleSources[t1] : 0;
            if ((s0 > 0) != (s1 > 0) || dot(triNormals[t0], triNormals[t1]) < cosHard) {
                mark = true;
            }
        }
        if (mark) {
            for (const EdgeRef& r : refs) outMesh.triEdgeFlags[r.tri] |= r.bit;
        }
    }

    outMesh.creaseAngleDeg = creaseDeg;
    outMesh.computeCreaseNormals(preservedUv ? std::span<const Vec2f>(cornerUvs) : std::span<const Vec2f>{});
    outMesh.hasAuthoredUv = preservedUv;
    if (needRebase) {
        outMesh.localOrigin = localOrigin;
    } else if (res.hasLocalOrigin) {
        outMesh.localOrigin = {res.localOrigin[0], res.localOrigin[1], res.localOrigin[2]};
    }
    outMesh.recomputeBounds();

    auto finite3 = [](Vec3f p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
    bool finiteOutput = finite3(outMesh.bounds.min) && finite3(outMesh.bounds.max) &&
        std::isfinite(outMesh.sphere.x) && std::isfinite(outMesh.sphere.y) &&
        std::isfinite(outMesh.sphere.z) && std::isfinite(outMesh.sphere.r);
    for (Vec3f p : outMesh.positions) finiteOutput = finiteOutput && finite3(p);
    for (Vec3f n : outMesh.normals) finiteOutput = finiteOutput && finite3(n);
    for (Vec2f uv : outMesh.uvs) finiteOutput = finiteOutput && std::isfinite(uv.x) && std::isfinite(uv.y);
    if (!finiteOutput) return fail("Boolean produced non-finite mesh data");
    return true;
}

bool computeMeshBoolean(const BooleanInput& input, CanonicalMesh& outMesh, JobSystem* jobs) {
    if (!input.meshA || !input.meshB) {
        outMesh = CanonicalMesh{};
        outMesh.name = std::string("Boolean_") + booleanOpLabel(input.op);
        return false;
    }
    const BooleanPart pA{input.meshA, input.xformA, input.baseMatA};
    const BooleanPart pB{input.meshB, input.xformB, input.baseMatB};
    return computeMeshBooleanParts(std::span<const BooleanPart>(&pA, 1),
                                   std::span<const BooleanPart>(&pB, 1),
                                   input.op,
                                   outMesh,
                                   jobs);
}

} // namespace frame::cad
