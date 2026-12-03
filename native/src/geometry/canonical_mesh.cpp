#include "geometry/canonical_mesh.hpp"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace frame {

namespace {

// Fast quantized position-edge check to detect watertight closed solids (enables hardware backface culling
// in Mesh Shader SV_CullPrimitive while keeping open CAD sheets 100% two-sided in the exact same draw call!).
bool detectClosedSolid(const CanonicalMesh& mesh) {
    const size_t triCount = mesh.indices.size() / 3;
    if (triCount < 4 || mesh.positions.empty()) return false;

    const f32 scale = std::max(mesh.sphere.r, 1e-3f);
    const f32 invGrid = 10000.0f / scale;

    auto posKey = [&](u32 idx) -> u64 {
        const Vec3f& p = mesh.positions[idx];
        const i64 qx = static_cast<i64>(std::llround(p.x * invGrid));
        const i64 qy = static_cast<i64>(std::llround(p.y * invGrid));
        const i64 qz = static_cast<i64>(std::llround(p.z * invGrid));
        const u64 ux = static_cast<u64>(qx) & 0x1FFFFFull;
        const u64 uy = static_cast<u64>(qy) & 0x1FFFFFull;
        const u64 uz = static_cast<u64>(qz) & 0x1FFFFFull;
        return ux | (uy << 21) | (uz << 42);
    };

    // Map undirected edge -> signed incidence balance (+1 for a<b, -1 for a>b) and total uses
    struct EdgeCount { i32 balance = 0; u32 uses = 0; };
    std::unordered_map<u64, EdgeCount> edges;
    edges.reserve(triCount * 2);

    auto addEdge = [&](u64 ka, u64 kb) {
        if (ka == kb) return;
        const bool fwd = ka < kb;
        const u64 lo = fwd ? ka : kb;
        const u64 hi = fwd ? kb : ka;
        // Mix two 63-bit keys into 64-bit hash key
        const u64 key = lo ^ (hi * 0x9e3779b97f4a7c15ull + (lo << 6) + (lo >> 2));
        EdgeCount& ec = edges[key];
        ec.balance += fwd ? 1 : -1;
        ec.uses    += 1;
    };

    for (size_t t = 0; t < triCount; ++t) {
        const u64 k0 = posKey(mesh.indices[t * 3 + 0]);
        const u64 k1 = posKey(mesh.indices[t * 3 + 1]);
        const u64 k2 = posKey(mesh.indices[t * 3 + 2]);
        addEdge(k0, k1);
        addEdge(k1, k2);
        addEdge(k2, k0);
    }

    u32 openEdges = 0;
    for (const auto& [k, ec] : edges) {
        if (ec.uses < 2 || ec.balance != 0) ++openEdges;
    }
    return openEdges == 0;
}

u32 appendMeshletsForIndices(MeshletizedMesh& out,
                             const CanonicalMesh& mesh,
                             const std::vector<u32>& indices) {
    const size_t vCount = mesh.positions.size();
    const size_t iCount = indices.size();
    if (vCount == 0 || iCount < 3) return 0;

    std::vector<u32> optIndices(iCount);
    meshopt_optimizeVertexCache(optIndices.data(), indices.data(), iCount, vCount);

    const size_t maxMeshlets = meshopt_buildMeshletsBound(iCount, kMaxMeshletVertices, kMaxMeshletTriangles);
    std::vector<meshopt_Meshlet> rawMeshlets(maxMeshlets);
    std::vector<u32> rawVerts(maxMeshlets * kMaxMeshletVertices);
    std::vector<u8>  rawTris(maxMeshlets * kMaxMeshletTriangles * 3);

    const size_t meshletCount = meshopt_buildMeshlets(
        rawMeshlets.data(),
        rawVerts.data(),
        rawTris.data(),
        optIndices.data(),
        iCount,
        &mesh.positions[0].x,
        vCount,
        sizeof(Vec3f),
        kMaxMeshletVertices,
        kMaxMeshletTriangles,
        0.25f
    );
    if (meshletCount == 0) return 0;

    const u32 vertBaseOffset = static_cast<u32>(out.meshletVertices.size());
    const meshopt_Meshlet& last = rawMeshlets[meshletCount - 1];
    const size_t usedVerts = static_cast<size_t>(last.vertex_offset) + last.vertex_count;
    out.meshletVertices.insert(out.meshletVertices.end(), rawVerts.begin(), rawVerts.begin() + usedVerts);

    out.meshlets.reserve(out.meshlets.size() + meshletCount);
    out.meshletTriangles.reserve(out.meshletTriangles.size() + iCount / 3);

    for (size_t m = 0; m < meshletCount; ++m) {
        const meshopt_Meshlet& rm = rawMeshlets[m];
        const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
            &rawVerts[rm.vertex_offset],
            &rawTris[rm.triangle_offset],
            rm.triangle_count,
            &mesh.positions[0].x,
            vCount,
            sizeof(Vec3f)
        );

        GpuMeshlet gm{};
        gm.vertexOffset   = vertBaseOffset + rm.vertex_offset;
        gm.triangleOffset = static_cast<u32>(out.meshletTriangles.size());
        gm.vertexCount    = rm.vertex_count;
        gm.triangleCount  = rm.triangle_count;
        gm.boundCenter    = {bounds.center[0], bounds.center[1], bounds.center[2]};
        gm.boundRadius    = bounds.radius;
        gm.coneAxis       = {bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]};
        gm.coneCutoff     = bounds.cone_cutoff;
        out.meshlets.push_back(gm);

        for (u32 t = 0; t < rm.triangle_count; ++t) {
            const u32 i0 = rawTris[rm.triangle_offset + t * 3 + 0];
            const u32 i1 = rawTris[rm.triangle_offset + t * 3 + 1];
            const u32 i2 = rawTris[rm.triangle_offset + t * 3 + 2];
            out.meshletTriangles.push_back(i0 | (i1 << 8) | (i2 << 16));
        }
    }

    return static_cast<u32>(meshletCount);
}

} // namespace

void CanonicalMesh::recomputeBounds() {
    bounds = Aabb3f{};
    if (positions.empty()) {
        sphere = {0.0f, 0.0f, 0.0f, 0.0f};
        return;
    }
    for (const Vec3f& p : positions) bounds.expand(p);
    const Vec3f c = bounds.center();
    f32 maxR2 = 0.0f;
    for (const Vec3f& p : positions) {
        const Vec3f d = p - c;
        maxR2 = std::max(maxR2, dot(d, d));
    }
    sphere = {c.x, c.y, c.z, std::sqrt(maxR2)};
}

void CanonicalMesh::computeSmoothNormals() {
    normals.assign(positions.size(), Vec3f{0.0f, 0.0f, 0.0f});
    const size_t triCount = indices.size() / 3;
    for (size_t t = 0; t < triCount; ++t) {
        const u32 i0 = indices[t * 3 + 0];
        const u32 i1 = indices[t * 3 + 1];
        const u32 i2 = indices[t * 3 + 2];
        const Vec3f e1 = positions[i1] - positions[i0];
        const Vec3f e2 = positions[i2] - positions[i0];
        const Vec3f fn = cross(e1, e2); // Area-weighted
        normals[i0] = normals[i0] + fn;
        normals[i1] = normals[i1] + fn;
        normals[i2] = normals[i2] + fn;
    }
    for (Vec3f& n : normals) n = normalize(n);
}

MeshletizedMesh buildMeshlets(const CanonicalMesh& mesh) {
    MeshletizedMesh out{};
    const size_t vCount = mesh.positions.size();
    const size_t iCount = mesh.indices.size();
    if (vCount == 0 || iCount < 3) return out;

    out.localSphere    = mesh.sphere;
    out.totalTriangles = static_cast<u32>(iCount / 3);
    out.isClosedSolid  = detectClosedSolid(mesh);

    // 1. Pack canonical GPU vertices once (shared across LOD0 and compact LOD1!)
    out.vertices.resize(vCount);
    const bool hasNormals   = mesh.normals.size() == vCount;
    const bool hasUvs       = mesh.uvs.size() == vCount;
    const bool hasEdgeFlags = mesh.vertexEdgeFlags.size() == vCount;
    for (size_t i = 0; i < vCount; ++i) {
        GpuVertex& gv = out.vertices[i];
        gv.pos        = mesh.positions[i];
        gv.octNormal  = packOctNormal(hasNormals ? mesh.normals[i] : Vec3f{0.0f, 1.0f, 0.0f});
        gv.uv         = hasUvs ? mesh.uvs[i] : Vec2f{0.0f, 0.0f};
        gv.edgeFlags  = hasEdgeFlags ? mesh.vertexEdgeFlags[i] : 0u;
        gv.pad        = 0;
    }

    // 2. Exact canonical LOD0 meshlets
    out.lod0MeshletCount = appendMeshletsForIndices(out, mesh, mesh.indices);

    // 3. Optional source-owned silhouette proxy LOD1 (1 compact meshlet for sub-10px Solid viewport draws!)
    // Uses exact original vertices; Picking, Wireframe, Curvature, Path Tracer & Export always use LOD0.
    if (out.lod0MeshletCount > 1 && out.totalTriangles > 64) {
        const size_t targetTris = std::clamp<size_t>(out.totalTriangles / 8, 24, 56);
        std::vector<u32> lod1Indices(iCount);
        f32 resultError = 0.0f;
        const size_t lod1IndexCount = meshopt_simplify(
            lod1Indices.data(),
            mesh.indices.data(),
            iCount,
            &mesh.positions[0].x,
            vCount,
            sizeof(Vec3f),
            targetTris * 3,
            0.12f,
            meshopt_SimplifyPermissive,
            &resultError);
        if (lod1IndexCount >= 12 && lod1IndexCount < iCount / 2) {
            lod1Indices.resize(lod1IndexCount);
            out.lod1MeshletOffset = static_cast<u32>(out.meshlets.size());
            out.lod1MeshletCount  = appendMeshletsForIndices(out, mesh, lod1Indices);
        }
    }

    return out;
}

} // namespace frame
