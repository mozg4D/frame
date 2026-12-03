#include "geometry/canonical_mesh.hpp"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace frame {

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

    // 1. Optimize vertex cache locality before meshlet clustering
    std::vector<u32> optIndices(iCount);
    meshopt_optimizeVertexCache(optIndices.data(), mesh.indices.data(), iCount, vCount);

    // 2. Pack GPU vertices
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

    // 3. Build 64-vertex / 64-triangle meshlets using meshoptimizer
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
        0.25f // Cone weight for optimal backface normal-cone culling
    );

    rawMeshlets.resize(meshletCount);
    if (meshletCount == 0) return out;

    const meshopt_Meshlet& last = rawMeshlets.back();
    const size_t usedVerts = static_cast<size_t>(last.vertex_offset) + last.vertex_count;
    out.meshletVertices.assign(rawVerts.begin(), rawVerts.begin() + usedVerts);

    out.meshlets.resize(meshletCount);
    out.meshletTriangles.reserve(iCount / 3);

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

        GpuMeshlet& gm = out.meshlets[m];
        gm.vertexOffset   = rm.vertex_offset;
        gm.triangleOffset = static_cast<u32>(out.meshletTriangles.size());
        gm.vertexCount    = rm.vertex_count;
        gm.triangleCount  = rm.triangle_count;
        gm.boundCenter    = {bounds.center[0], bounds.center[1], bounds.center[2]};
        gm.boundRadius    = bounds.radius;
        gm.coneAxis       = {bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2]};
        gm.coneCutoff     = bounds.cone_cutoff;

        // Pack 3 local u8 triangle indices into 1 aligned u32 for single-load access in MS & VisBuf Shade
        for (u32 t = 0; t < rm.triangle_count; ++t) {
            const u32 i0 = rawTris[rm.triangle_offset + t * 3 + 0];
            const u32 i1 = rawTris[rm.triangle_offset + t * 3 + 1];
            const u32 i2 = rawTris[rm.triangle_offset + t * 3 + 2];
            out.meshletTriangles.push_back(i0 | (i1 << 8) | (i2 << 16));
        }
    }

    return out;
}

} // namespace frame
