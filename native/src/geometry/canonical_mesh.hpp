#pragma once

#include "core/math.hpp"
#include "core/types.hpp"

#include <string>
#include <vector>

namespace frame {

constexpr u32 kMaxMeshletVertices  = 64;
constexpr u32 kMaxMeshletTriangles = 64;

// 32-byte GPU vertex (half cache line, aligned for SM 6.6 StructuredBuffer)
struct GpuVertex {
    Vec3f pos;
    u32   octNormal = 0;
    Vec2f uv;
    u32   edgeFlags = 0; // bit 0..2: crease/cage edge mask hints
    u32   pad       = 0;
};
static_assert(sizeof(GpuVertex) == 32);

// 48-byte GPU meshlet header (3 x float4, directly readable in AS / MS / VisBuf Shade)
struct GpuMeshlet {
    u32   vertexOffset   = 0; // Offset into global meshletVertices[]
    u32   triangleOffset = 0; // Offset into global meshletTriangles[] (1 u32 = 3 packed u8 indices)
    u32   vertexCount    = 0;
    u32   triangleCount  = 0;

    Vec3f boundCenter{};      // Local-space bounding sphere center
    f32   boundRadius    = 0.0f;

    Vec3f coneAxis{};         // Local-space backface culling cone axis
    f32   coneCutoff     = 1.0f; // >= 1.0 disables cone cull (degenerate/full-sphere meshlet)
};
static_assert(sizeof(GpuMeshlet) == 48);

constexpr u32 kMeshClosedSolidFlag = 1u << 31;

// 32-byte per-mesh descriptor inside GPU bindless mega-heap
struct GpuMeshDesc {
    u32 vertexBase          = 0;
    u32 meshletBase         = 0;
    u32 meshletCount        = 0; // Exact LOD0 meshlet count
    u32 meshletVertexBase   = 0;
    u32 meshletTriangleBase = 0;
    u32 totalTriangles      = 0;
    u32 lod1MeshletOffset   = 0; // Local offset inside this mesh's meshlets for compact silhouette LOD1
    u32 lod1CountAndFlags   = 0; // Low 16 bits = lod1MeshletCount; bit 31 = kMeshClosedSolidFlag
};
static_assert(sizeof(GpuMeshDesc) == 32);

struct CanonicalMesh {
    std::string        name;
    std::vector<Vec3f> positions;
    std::vector<Vec3f> normals;
    std::vector<Vec2f> uvs;
    std::vector<u32>   indices; // Triangle list (3 * triCount)
    std::vector<u32>   vertexEdgeFlags; // Optional per-vertex cage/crease hints -> GpuVertex::edgeFlags
    std::vector<u8>    triEdgeFlags;    // Optional per-triangle 3-bit cage seam mask (bit0=bc, bit1=ca, bit2=ab)
    f32                creaseAngleDeg = 44.0f; // Matches Frame default polygon crease angle

    Aabb3f           bounds{};
    BoundingSphere4f sphere{};

    void recomputeBounds();
    void computeSmoothNormals();
};

struct MeshletizedMesh {
    std::vector<GpuVertex>  vertices;
    std::vector<GpuMeshlet> meshlets;         // [0..lod0MeshletCount-1] = exact LOD0; [lod1MeshletOffset..] = optional compact LOD1
    std::vector<u32>        meshletVertices;  // Mesh-local vertex index per meshlet vertex
    std::vector<u32>        meshletTriangles; // Packed u8(i0) | (u8(i1)<<8) | (u8(i2)<<16)
    BoundingSphere4f        localSphere{};
    u32                     totalTriangles    = 0;
    u32                     lod0MeshletCount  = 0;
    u32                     lod1MeshletOffset = 0;
    u32                     lod1MeshletCount  = 0;
    bool                    isClosedSolid     = false;
};

// Converts CanonicalMesh into cache-optimized 64-vert / 64-tri Meshlets with bounding spheres & normal cones.
MeshletizedMesh buildMeshlets(const CanonicalMesh& mesh);

// Isolated pure-data Generator contract (ready for live SplinePatch rewrite, Extrude, Unite, Boolean, Retopo).
struct GeneratorInputBlob {
    u32              generatorTypeId = 0;
    u64              paramsHash      = 0;
    std::vector<u8>  payload;
};

class IGeometryGenerator {
public:
    virtual ~IGeometryGenerator() = default;
    virtual const char* name() const = 0;
    virtual bool generate(const GeneratorInputBlob& input, CanonicalMesh& outMesh) const = 0;
};

} // namespace frame
