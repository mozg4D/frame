#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/material_slots.hpp"

#include <atomic>
#include <optional>
#include <span>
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

// 48-byte GPU meshlet header (3 x float4, directly readable in MS / Compute / VisBuf Shade)
struct GpuMeshlet {
    u32   vertexOffset   = 0; // Offset into global meshletVertices[]
    u32   triangleOffset = 0; // Offset into global meshletTriangles[] (1 u32 = i0|(i1<<8)|(i2<<16)|(matSlot<<24))
    u32   vertexCount    = 0;
    u32   triangleCount  = 0;

    Vec3f boundCenter{};      // Local-space bounding sphere center
    f32   boundRadius    = 0.0f;

    Vec3f coneAxis{};         // Local-space backface culling cone axis
    f32   coneCutoff     = 1.0f; // >= 1.0 disables cone cull (degenerate/full-sphere meshlet)
};
static_assert(sizeof(GpuMeshlet) == 48);

constexpr u32 kMeshHasSoftWeightsFlag   = 1u << 28;
constexpr u32 kMeshHasCurvatureMaskFlag = 1u << 29;
constexpr u32 kMeshHasAuthoredUvFlag    = 1u << 30;
constexpr u32 kMeshClosedSolidFlag      = 1u << 31;

// Packed meshletTriangles[] bit layout (since kMaxMeshletVertices == 64, each local vertex index uses 6 bits [0..63]):
//   bits [0..5]   : i0 (0..63)
//   bit  6        : triEdgeFlag bit 0 (edge opposite i0: i1-i2 / bc)
//   bit  7        : triEdgeFlag bit 1 (edge opposite i1: i2-i0 / ca)
//   bits [8..13]  : i1 (0..63)
//   bit  14       : triEdgeFlag bit 2 (edge opposite i2: i0-i1 / ab)
//   bit  15       : hasPerTriEdgeMask (1 = bits 6/7/14 are authoritative, 0 = plain/fallback)
//   bits [16..21] : i2 (0..63)
//   bit  22       : triCurvatureMasked (1 = included in CurvatureTag::maskedFaces)
//   bit  23       : reserved
//   bits [24..31] : low byte of 1-based triMatSlot (0 = entity material)
constexpr u32 kTriIdxMask           = 0x3Fu;
constexpr u32 kTriEdgeBcBit         = 1u << 6;
constexpr u32 kTriEdgeCaBit         = 1u << 7;
constexpr u32 kTriEdgeAbBit         = 1u << 14;
constexpr u32 kTriHasEdgeMaskBit    = 1u << 15;
constexpr u32 kTriCurvatureMaskBit  = 1u << 22;

constexpr u32 kMeshHasCustomUvProjFlag = 1u << 27;

// 144-byte (9 x float4) per-mesh descriptor inside GPU bindless mega-heap
struct GpuMeshDesc {
    u32 vertexBase          = 0;
    u32 meshletBase         = 0;
    u32 meshletCount        = 0; // Exact LOD0 meshlet count
    u32 meshletVertexBase   = 0;
    u32 meshletTriangleBase = 0;
    u32 totalTriangles      = 0;
    u32 lod1MeshletOffset   = 0; // Local offset inside this mesh's meshlets for compact silhouette LOD1
    u32 lod1CountAndFlags   = 0; // Low 16 bits = lod1MeshletCount; bit 27 = CustomUvProj; bit 28 = SoftW; bit 29 = CurvMask; bit 30 = AuthoredUv; bit 31 = ClosedSolid
    u32 matTableBase        = 0; // Offset into global meshMaterialTable[] (maps 1-based triMatSlot -> global materialId)
    u32 matTableCount       = 0; // Number of entries in meshMaterialTable[] for this mesh
    f32 curvBendInvMax      = 0.0f; // 1 / 95th-percentile local Bend curvature (matches Web 256-bin log2 histogram)
    f32 curvGaussInvMax     = 0.0f; // 1 / 95th-percentile local Gaussian sqrt(|K|) curvature
    Vec4f uvProjInvR0{1.0f, 0.0f, 0.0f, 0.0f};  // Row 0 of inv(uvProjectionMatrix)
    Vec4f uvProjInvR1{0.0f, 1.0f, 0.0f, 0.0f};  // Row 1 of inv(uvProjectionMatrix)
    Vec4f uvProjInvR2{0.0f, 0.0f, 1.0f, 0.0f};  // Row 2 of inv(uvProjectionMatrix)
    Vec4f uvProjNormR0{1.0f, 0.0f, 0.0f, 0.0f}; // Row 0 of covector normal pullback (M^T / maxColLen)
    Vec4f uvProjNormR1{0.0f, 1.0f, 0.0f, 0.0f}; // Row 1
    Vec4f uvProjNormR2{0.0f, 0.0f, 1.0f, 0.0f}; // Row 2
};
static_assert(sizeof(GpuMeshDesc) == 144);

inline void packMeshUvProjection(bool hasCustom, const Mat4d& localProj, GpuMeshDesc& d) {
    if (!hasCustom) {
        d.lod1CountAndFlags &= ~kMeshHasCustomUvProjFlag;
        d.uvProjInvR0  = {1.0f, 0.0f, 0.0f, 0.0f};
        d.uvProjInvR1  = {0.0f, 1.0f, 0.0f, 0.0f};
        d.uvProjInvR2  = {0.0f, 0.0f, 1.0f, 0.0f};
        d.uvProjNormR0 = {1.0f, 0.0f, 0.0f, 0.0f};
        d.uvProjNormR1 = {0.0f, 1.0f, 0.0f, 0.0f};
        d.uvProjNormR2 = {0.0f, 0.0f, 1.0f, 0.0f};
        return;
    }
    d.lod1CountAndFlags |= kMeshHasCustomUvProjFlag;
    const Mat4d invP = Mat4d::inverseAffine(localProj);
    d.uvProjInvR0 = {static_cast<f32>(invP.m[0]), static_cast<f32>(invP.m[4]), static_cast<f32>(invP.m[8]),  static_cast<f32>(invP.m[12])};
    d.uvProjInvR1 = {static_cast<f32>(invP.m[1]), static_cast<f32>(invP.m[5]), static_cast<f32>(invP.m[9]),  static_cast<f32>(invP.m[13])};
    d.uvProjInvR2 = {static_cast<f32>(invP.m[2]), static_cast<f32>(invP.m[6]), static_cast<f32>(invP.m[10]), static_cast<f32>(invP.m[14])};
    // Exact index.html projectionNormalMatrix: covector pullback = M^T / maxColScale
    const f64 c0 = std::sqrt(localProj.m[0]*localProj.m[0] + localProj.m[1]*localProj.m[1] + localProj.m[2]*localProj.m[2]);
    const f64 c1 = std::sqrt(localProj.m[4]*localProj.m[4] + localProj.m[5]*localProj.m[5] + localProj.m[6]*localProj.m[6]);
    const f64 c2 = std::sqrt(localProj.m[8]*localProj.m[8] + localProj.m[9]*localProj.m[9] + localProj.m[10]*localProj.m[10]);
    const f64 invScale = 1.0 / std::max({c0, c1, c2, 1e-12});
    d.uvProjNormR0 = {static_cast<f32>(localProj.m[0] * invScale), static_cast<f32>(localProj.m[1] * invScale), static_cast<f32>(localProj.m[2] * invScale), 0.0f};
    d.uvProjNormR1 = {static_cast<f32>(localProj.m[4] * invScale), static_cast<f32>(localProj.m[5] * invScale), static_cast<f32>(localProj.m[6] * invScale), 0.0f};
    d.uvProjNormR2 = {static_cast<f32>(localProj.m[8] * invScale), static_cast<f32>(localProj.m[9] * invScale), static_cast<f32>(localProj.m[10] * invScale), 0.0f};
}

// Web polygon pivots use Float32 millimetre bounds before any unit conversion
// or crease aliasing. Accumulate the midpoint in double to preserve it in HASH.
template<class Coordinates>
Mat4d polygonBoundsPivot(const Coordinates& xyz, f64 mmToScene) {
    if (xyz.size() < 3) return Mat4d::identity();
    Aabb3f bounds;
    for (size_t i = 0; i + 2 < xyz.size(); i += 3)
        bounds.expand({static_cast<f32>(xyz[i]), static_cast<f32>(xyz[i+1]), static_cast<f32>(xyz[i+2])});
    const auto mid = [mmToScene](f32 a, f32 b) { return (f64(a) + b) * (0.5 * mmToScene); };
    return Mat4d::translation({mid(bounds.min.x, bounds.max.x), mid(bounds.min.y, bounds.max.y),
                                mid(bounds.min.z, bounds.max.z)});
}

inline u64 nextCanonicalMeshProvenanceId() noexcept {
    static std::atomic<u64> sNext{1u};
    return sNext.fetch_add(1u, std::memory_order_relaxed);
}

inline constexpr f64 kDefaultPolygonCreaseAngle = 44.0;
// FP32 threshold for polygon edge classification on both CPU and GPU.
f32 polygonCreaseCos(f64 degrees) noexcept;

struct CanonicalMesh {
    std::string        name;
    std::vector<Vec3f> positions;
    std::vector<Vec3f> normals;
    std::vector<Vec2f> uvs;
    std::vector<u32>   indices; // Triangle list (3 * triCount)
    std::optional<std::vector<u32>> patchHardEdges; // Cross-tangent crease endpoints in current shading rows.
    std::vector<u32>   vertexEdgeFlags; // Optional per-vertex cage/crease hints -> GpuVertex::edgeFlags
    std::vector<f32>   vertexSoftWeights; // Optional per-vertex [0..1] Soft Selection heatmap weights -> GpuVertex::pad[0..15]
    std::vector<u8>    triEdgeFlags;    // Optional per-triangle 3-bit cage seam mask (bit0=bc, bit1=ca, bit2=ab)
    std::vector<u8>    triCurvatureMask;// Optional per-triangle CurvatureTag face mask (1=show curvature, 0=normal shade)
    std::vector<u32>   triCellIds;      // Optional per-triangle SplinePatch source cell index (preserves cell masks across rebuilds)
    FaceMaterialSlots  triMaterialIds;  // Optional per-triangle 1-based local slot (0 = inherit instance mat; 1..N = materialPalette[slot-1])
    std::vector<u32>   materialPalette; // Maps 1-based local slot -> global SceneStore material index
    bool               hasAuthoredUv = false; // True when UVs are authored/imported; false uses Frame Cubic Triplanar UV
    bool               hasCustomUvProjection = false; // True when local K::projection 1000mm Cubic UV frame is customized
    Mat4d              uvProjectionMatrix    = Mat4d::identity();
    f64                creaseAngleDeg = kDefaultPolygonCreaseAngle;

    Aabb3f           bounds{};
    BoundingSphere4f sphere{};
    Vec3d            localOrigin{0.0, 0.0, 0.0}; // Optional Float64 local-space offset (scene metres)
    u64              provenanceId = nextCanonicalMeshProvenanceId();
    // Authored polygon IDs survive shading splits, mesh copies and history.
    // The first count rows are implicit. This map never enters HASH.
    struct SourceRows {
        size_t count = 0;
        u64 topology = 0;
        std::vector<u32> extra;
        u32 source(u32 v) const { return v < count ? v : extra[v - count]; }
    } sourceRows;

    bool hasLocalOrigin() const noexcept {
        return localOrigin.x != 0.0 || localOrigin.y != 0.0 || localOrigin.z != 0.0;
    }
    Mat4d placedFrame(const Mat4d& ownerFrame) const noexcept {
        if (!hasLocalOrigin()) return ownerFrame;
        Mat4d out = ownerFrame;
        const Vec3d shift = ownerFrame.transformVector(localOrigin);
        out.m[12] += shift.x;
        out.m[13] += shift.y;
        out.m[14] += shift.z;
        return out;
    }
    Mat4d placedFrameMm(const Mat4d& ownerFrameMm) const noexcept {
        if (!hasLocalOrigin()) return ownerFrameMm;
        Mat4d out = ownerFrameMm;
        const Vec3d shift = ownerFrameMm.transformVector(localOrigin * 1000.0);
        out.m[12] += shift.x;
        out.m[13] += shift.y;
        out.m[14] += shift.z;
        return out;
    }

    std::vector<std::vector<u32>> facesByMaterial() const;
    u32 materialSlot(u32 material, MaterialSlotMap& slots) {
        return registerMaterialSlot(materialPalette, slots, material);
    }
    void assignScaledPositions(std::span<const f32> xyz, f64 scale) {
        positions.resize(xyz.size() / 3);
        for (size_t i = 0; i < positions.size(); ++i) {
            positions[i] = {static_cast<f32>(xyz[i * 3] * scale),
                            static_cast<f32>(xyz[i * 3 + 1] * scale),
                            static_cast<f32>(xyz[i * 3 + 2] * scale)};
        }
    }
    void recomputeBounds();
    void captureSourceRows();
    bool hasSourceRows() const;
    void computeSmoothNormals();
    // Computes shading normals respecting `creaseAngleDeg` (edges strictly above angle are hard)
    // and optionally splits face-varying corner UVs (`3 * triCount`) into per-vertex `uvs`.
    void computeCreaseNormals(std::span<const Vec2f> cornerUvs = {});
    // HASH supplies packed (u,v) per corner. Morph can request the immediate
    // parent of each new row to extend the rest shape and pose deltas.
    void computeCreaseNormalsPreservingRows(std::span<const f32> cornerUvPairs = {},
                                           std::vector<u32>* splitSources = nullptr);
    void setPolygonCreaseAngle(f64 degrees);
    // A ribbon plan already split its shading rows by cell. Keep those indices and UVs.
    void computePatchAliasNormals(std::span<const u32> hardEdgePairs);
    // Computes shading normals splitting strictly along the given logical hard edge pairs (flat [a0,b0,...])
    // instead of a dihedral angle threshold (exact parity with Web PATCH_HARD_WGSL).
    void computePatchHardNormals(std::span<const u32> hardEdgePairs, std::span<const Vec2f> cornerUvs = {});
};

struct MeshletizedMesh {
    std::vector<GpuVertex>  vertices;
    std::vector<GpuMeshlet> meshlets;         // [0..lod0MeshletCount-1] = exact LOD0; [lod1MeshletOffset..] = optional compact LOD1
    std::vector<u32>        meshletVertices;  // Mesh-local vertex index per meshlet vertex
    std::vector<u32>        meshletTriangles; // Packed 6-bit (i0,i1,i2) + triEdgeFlags(6,7,14,15) + curvMask(22) + triMatSlot(24..31)
    std::vector<u32>        meshletTriToCanonTri; // Parallel to meshletTriangles (LOD0): maps (meshlet,localTri) -> canonical triangle index!
    // Returns whether the triangle slot stream also changed (including high bits).
    bool syncMaterialTable(const CanonicalMesh& mesh);
    std::vector<u32>        materialHigh;    // High slot bytes above 255 entries, full words above 65535
    std::vector<u32>        materialTable;    // Local 1-based slot -> global SceneStore material index
    BoundingSphere4f        localSphere{};
    u32                     totalTriangles    = 0;
    u32                     lod0MeshletCount  = 0;
    u32                     lod1MeshletOffset = 0;
    u32                     lod1MeshletCount  = 0;
    bool                    isClosedSolid          = false;
    bool                    hasAuthoredUv          = false;
    bool                    hasCustomUvProjection  = false;
    Mat4d                   uvProjectionMatrix     = Mat4d::identity();
    bool                    hasCurvatureMask       = false;
    bool                    hasSoftWeights    = false;
    f32                     curvBendInvMax    = 0.0f;
    f32                     curvGaussInvMax   = 0.0f;
    u64                     indicesHash       = 0;
    u64                     triMetaHash       = 0;

    u32 resolveCanonicalTriangle(u32 localMeshlet, u32 localTri) const {
        if (localMeshlet >= lod0MeshletCount || localMeshlet >= meshlets.size()) return kInvalidU32;
        const GpuMeshlet& ml = meshlets[localMeshlet];
        if (localTri >= ml.triangleCount) return kInvalidU32;
        const size_t idx = static_cast<size_t>(ml.triangleOffset) + localTri;
        return idx < meshletTriToCanonTri.size() ? meshletTriToCanonTri[idx] : kInvalidU32;
    }
};

// Converts CanonicalMesh into cache-optimized 64-vert / 64-tri Meshlets with bounding spheres & normal cones.
MeshletizedMesh buildMeshlets(const CanonicalMesh& mesh);

// Computes 64-bit topology & triangle-metadata hashes for verifying in-place vertex deformation compatibility.
void computeCanonicalMeshTopoHashes(const CanonicalMesh& mesh, u64& outIndicesHash, u64& outTriMetaHash);

// Computes 95th-percentile Bend and Gaussian curvature normalization scales (matching Web curvBuildMeshState).
void computeMeshCurvatureInvMax(const CanonicalMesh& mesh, f32& outBendInvMax, f32& outGaussInvMax);

// Updates `ml.vertices` and `ml.meshlets` bounds in-place when vertex/triangle topology & triangle masks match `mesh`.
// Returns false if full `buildMeshlets` + mega-buffer re-upload is required.
bool updateMeshletVerticesAndBoundsInPlace(const CanonicalMesh& mesh,
                                           MeshletizedMesh& ml,
                                           bool recomputeCurvatureScale = false);

// Isolated pure-data Generator contract (CPU fallback / WASM path).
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

// Shared PWA + Native Cloner Surface Area-CDF & 32-bit LCG Surface Sampler
bool computeSurfaceSampleAreas(const f32* posPtr, u32 vertCount,
                               const u32* idxPtr, u32 triCount,
                               const f64 cols9[9],
                               f64& outTotalArea,
                               f64* outCumAreas,
                               const char** outError = nullptr);

bool sampleSurfacePointsLcgContinue(const f32* posPtr, u32 vertCount,
                                    const u32* idxPtr, const f64* cumAreas, u32 triCount,
                                    f64 totalArea, u64 stride, u32 count, u32& inOutSeed,
                                    f64* outSamples6,
                                    const char** outError = nullptr);

bool sampleSurfacePointsLcgRange(const f32* posPtr, u32 vertCount,
                                 const u32* idxPtr, const f64* cumAreas, u32 triCount,
                                 f64 totalArea, u64 first, u64 stride, u32 count, u32 seed,
                                 f64* outSamples6,
                                 u32* outNextSeed = nullptr,
                                 const char** outError = nullptr);

bool sampleSurfacePointsLcg(const f32* posPtr, u32 vertCount,
                            const u32* idxPtr, const f64* cumAreas, u32 triCount,
                            f64 totalArea, u32 count, u32 seed,
                            f64* outSamples6,
                            const char** outError = nullptr);

} // namespace frame
