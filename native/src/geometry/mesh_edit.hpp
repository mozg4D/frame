#pragma once

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"

#include <span>
#include <string>
#include <vector>

namespace frame::mesh_edit {

enum class EditMode : u8 {
    Object  = 0,
    Vertex  = 1,
    Edge    = 2,
    Polygon = 3,
};

inline const char* editModeLabel(EditMode m) {
    switch (m) {
    case EditMode::Object:  return "Obj";
    case EditMode::Vertex:  return "Vert";
    case EditMode::Edge:    return "Edge";
    case EditMode::Polygon: return "Face";
    }
    return "Obj";
}

struct EdgeKey {
    u32 a = 0; // Always a < b (logical vertex indices)
    u32 b = 0;

    static EdgeKey make(u32 u, u32 v) { return u < v ? EdgeKey{u, v} : EdgeKey{v, u}; }
    bool operator==(const EdgeKey&) const = default;
    bool operator<(const EdgeKey& rhs) const { return (a != rhs.a) ? (a < rhs.a) : (b < rhs.b); }
};

struct EdgeKeyHash {
    size_t operator()(const EdgeKey& e) const noexcept {
        return static_cast<size_t>((static_cast<u64>(e.a) << 32) | static_cast<u64>(e.b));
    }
};

// Logical topology view over a CanonicalMesh:
// Frame contract: "One logical vertex owns one position. Creases split shading aliases, not geometry."
struct LogicalMeshTopology {
    std::vector<Vec3f>              logicalPositions; // Unique logical vertex positions
    std::vector<u32>                vertToLogical;    // CanonicalMesh alias vertex -> logical vertex ID
    std::vector<std::vector<u32>>   logicalToAliases; // Logical vertex ID -> shading alias indices
    std::vector<EdgeKey>            uniqueEdges;      // Sorted unique logical undirected edges
    std::vector<std::vector<u32>>   edgeIncidentTris; // Parallel to uniqueEdges

    static LogicalMeshTopology build(const CanonicalMesh& mesh);

    u32 logicalVertexCount() const { return static_cast<u32>(logicalPositions.size()); }
    u32 edgeCount() const { return static_cast<u32>(uniqueEdges.size()); }
};

struct ComponentSelection {
    u32                  meshIndex = kInvalidU32;
    std::vector<u32>     vertices; // Sorted unique logical vertex IDs
    std::vector<EdgeKey> edges;    // Sorted unique logical edges
    std::vector<u32>     faces;    // Sorted unique canonical triangle indices

    void clear() {
        vertices.clear();
        edges.clear();
        faces.clear();
    }

    bool empty(EditMode mode) const {
        switch (mode) {
        case EditMode::Vertex:  return vertices.empty();
        case EditMode::Edge:    return edges.empty();
        case EditMode::Polygon: return faces.empty();
        default:                return vertices.empty() && edges.empty() && faces.empty();
        }
    }

    bool hasAny() const { return !vertices.empty() || !edges.empty() || !faces.empty(); }

    void selectVertex(u32 logV, bool add, bool toggle);
    void selectEdge(EdgeKey e, bool add, bool toggle);
    void selectFace(u32 triIdx, bool add, bool toggle);

    // Expands selected vertices/edges/faces for `mode` into sorted unique logical vertex IDs
    std::vector<u32> affectedLogicalVertices(const CanonicalMesh& mesh,
                                             const LogicalMeshTopology& topo,
                                             EditMode mode) const;
};

struct ComponentPickHit {
    bool    valid      = false;
    u32     triIndex   = kInvalidU32;
    u32     logicalVert = kInvalidU32;
    EdgeKey edge{};
    Vec3f   hitLocal{};
};

// Resolves the exact Face, nearest Edge, or nearest Logical Vertex from a known canonical triangle hit
ComponentPickHit pickComponentOnTriangle(const CanonicalMesh& mesh,
                                         const LogicalMeshTopology& topo,
                                         u32 triIdx,
                                         Vec3f hitLocal);

// Computes selected component bounds & world pivot for Component Transform Gizmo
bool computeComponentFrame(const CanonicalMesh& mesh,
                           const LogicalMeshTopology& topo,
                           const ComponentSelection& sel,
                           EditMode mode,
                           const Mat4d& ownerWorld,
                           Vec3d& outPivotWorld,
                           Aabb3f* outLocalBounds = nullptr);

// Applies local-space affine delta (`inv(world) * worldDelta * world`) to all aliases of `affectedLogicalVerts`
// starting from `beforePositions`, then updates smooth/crease normals & bounds.
void applyLogicalVertexDelta(CanonicalMesh& mesh,
                             const LogicalMeshTopology& topo,
                             std::span<const u32> affectedLogicalVerts,
                             std::span<const Vec3f> beforePositions,
                             const Mat4d& localDelta);

// Recomputes 44° crease normals preserving per-corner UVs & K.faces material masks after any topology/position edit
void recomputeCreaseNormalsPreservingUvs(CanonicalMesh& mesh);

// Completed single-vertex Move Auto-Weld within its editable owner:
// Uses stationary target vertex position, removes zero-area incident triangles & orphans,
// remaps surviving UV corners & K.faces masks, returns destination logical vertex ID (or kInvalidU32 if no weld).
// When `outOldToNewTriMap` is provided and triangles are dropped, maps old triangle index -> new index (or kInvalidU32).
u32 autoWeldSingleVertex(CanonicalMesh& mesh,
                         u32 movedLogicalVert,
                         f32 weldToleranceLocal = -1.0f,
                         std::span<const u32> movedAliasIndices = {},
                         std::vector<u32>* outOldToNewTriMap = nullptr);

template <typename MaterialFaceTagContainer>
    requires (!std::is_pointer_v<std::remove_cvref_t<MaterialFaceTagContainer>>)
u32 autoWeldSingleVertex(CanonicalMesh& mesh,
                         u32 movedLogicalVert,
                         f32 weldToleranceLocal,
                         std::span<const u32> movedAliasIndices,
                         MaterialFaceTagContainer& inOutMaterialTags) {
    std::vector<u32> oldToNewTri;
    const u32 res = autoWeldSingleVertex(mesh, movedLogicalVert, weldToleranceLocal, movedAliasIndices, &oldToNewTri);
    if (!oldToNewTri.empty()) {
        const u32 newTriCount = static_cast<u32>(mesh.indices.size() / 3u);
        const u32 maskBytes   = std::max<u32>(1u, (newTriCount + 7u) / 8u);
        for (auto& tag : inOutMaterialTags) {
            if (tag.faceIndices.empty()) {
                if (tag.authoredFaceMaskBytes > 0u) tag.authoredFaceMaskBytes = maskBytes;
                continue;
            }
            std::vector<u32> remapped;
            remapped.reserve(tag.faceIndices.size());
            for (u32 oldFi : tag.faceIndices) {
                if (oldFi < oldToNewTri.size() && oldToNewTri[oldFi] < newTriCount) {
                    remapped.push_back(oldToNewTri[oldFi]);
                }
            }
            std::sort(remapped.begin(), remapped.end());
            remapped.erase(std::unique(remapped.begin(), remapped.end()), remapped.end());
            tag.faceIndices = std::move(remapped);
            if (tag.faceIndices.empty() && tag.cellIndices.empty()) {
                tag.authoredFaceMaskBytes = maskBytes;
            } else if (tag.authoredFaceMaskBytes > 0u) {
                tag.authoredFaceMaskBytes = maskBytes;
            }
        }
    }
    return res;
}

// Deletes selected faces (or faces incident to selected edges/vertices), compacts orphaned vertices,
// preserves UVs & per-triangle material masks. Returns number of deleted triangles.
// When `outSourceFaces` is provided, receives the old-triangle index for each surviving triangle.
u32 deleteSelectedComponents(CanonicalMesh& mesh,
                             ComponentSelection& sel,
                             EditMode mode,
                             std::vector<i32>* outSourceFaces = nullptr);

// Extrudes selected faces along average outward normal (or custom `offsetLocal`),
// building ONLY perimeter side walls (zero interior walls!), inheriting per-face K.faces material masks,
// and updating `sel.faces` to the new cap faces. Returns number of newly created triangles.
u32 extrudeSelectedFaces(CanonicalMesh& mesh,
                         ComponentSelection& sel,
                         f32 distance = 0.25f,
                         const Vec3f* customOffsetLocal = nullptr,
                         bool deferWeldNormals = false,
                         std::vector<u32>* outDirectVerts = nullptr);

// Extrudes selected logical edges by `offsetLocal`, creating 1 quad (2 tris) per edge
// and updating `sel.edges` to the new frontier edges. Returns number of newly created triangles.
u32 extrudeSelectedEdges(CanonicalMesh& mesh,
                         ComponentSelection& sel,
                         Vec3f offsetLocal,
                         bool deferWeldNormals = false,
                         std::vector<u32>* outDirectVerts = nullptr,
                         std::vector<std::pair<u32, u32>>* outFrontierAliasPairs = nullptr);

struct ConnectSource {
    const CanonicalMesh* mesh = nullptr;
    Mat4d                relativeTransform = Mat4d::identity();
    u32                  baseMaterialId    = kInvalidU32;
};

// Connects/combines multiple meshes into one unified CanonicalMesh preserving reflected winding,
// authored UVs, and remapped per-triangle K.faces material palettes.
bool connectMeshes(std::span<const ConnectSource> sources, CanonicalMesh& outMesh);

struct CloseHoleRequest {
    bool                     hasEdge = false;
    EdgeKey                  edge{};
    bool                     hasVertex = false;
    u32                      vertex = kInvalidU32;
    bool                     interactive = false;
    std::span<const EdgeKey> selectedEdges{};
    std::span<const u32>     selectedVertices{};
    std::span<const u32>     selectedFaces{};
};

struct LineCutCameraDesc {
    Mat4d worldMatrix = Mat4d::identity();
    Vec3d camPosWorld{};
    Vec3d rightWorld{1.0, 0.0, 0.0};
    Vec3d upWorld{0.0, 1.0, 0.0};
    Vec3d forwardWorld{0.0, 0.0, -1.0};
    f64   fovYRad = 0.7853981633974483;
    f64   orthoHalfHeight = 1.0;
    u32   viewW = 1u;
    u32   viewH = 1u;
    bool  ortho = false;
};

// Queries Close Hole / Bridge availability through the shared web_poly kernel.
bool meshAvailability(const CanonicalMesh& mesh, bool& outCloseHole, bool& outBridge);

// Returns true if the canonical mesh has at least one simple closed boundary loop (matching HTML availability).
bool hasBoundaryHole(const CanonicalMesh& mesh);

// Finds the simple closed boundary loop containing `boundaryEdge` (rejects branched components; when `validateCap` is true also rejects already-covered caps).
bool findSimpleBoundaryLoop(const CanonicalMesh& mesh,
                            const LogicalMeshTopology& topo,
                            EdgeKey boundaryEdge,
                            std::vector<u32>& outLoop,
                            bool validateCap = true);

// =============================================================================
// Advanced Frame Core Polygon Tools (routed through unified web_poly kernel)
// =============================================================================

// Closes one or more boundary holes matching FramePolygonKernel semantics. Returns added triangles.
u32 closeHole(CanonicalMesh& mesh,
              const CloseHoleRequest& req,
              std::vector<i32>* outSourceFaces = nullptr,
              std::string* outError = nullptr);

// Walks closed boundary loop containing `boundaryEdge`, caps via web_poly::closeHole. Returns added triangles.
u32 closeBoundaryHole(CanonicalMesh& mesh,
                      EdgeKey boundaryEdge,
                      std::vector<i32>* outSourceFaces = nullptr);

// Bridges two boundary edges or two equal-length boundary edge chains via web_poly::bridge. Returns added triangles.
u32 bridge(CanonicalMesh& mesh,
           std::span<const EdgeKey> edges,
           bool hasExplicitEdges = true,
           std::vector<i32>* outSourceFaces = nullptr,
           std::string* outError = nullptr);

// Connects two boundary edges with a clean non-overlapping quad (2 tris) or adjoining tri, preserving UVs & K.faces. Returns added triangles.
u32 bridgeEdges(CanonicalMesh& mesh,
                EdgeKey edgeA,
                EdgeKey edgeB,
                std::vector<i32>* outSourceFaces = nullptr);

// Bridges two equal-length boundary edge chains (2 or more selected boundary edges). Returns added triangles.
u32 bridgeEdgeChains(CanonicalMesh& mesh,
                     std::span<const EdgeKey> selectedEdges,
                     std::vector<i32>* outSourceFaces = nullptr);

// Walks continuous edge loop starting from `seedEdge` matching canonical HTML angle/length rules (sorted).
std::vector<EdgeKey> selectEdgeLoop(const CanonicalMesh& mesh, const LogicalMeshTopology& topo, EdgeKey seedEdge);

// Returns all triangle indices in the vertex-connected component containing `seedTri`.
std::vector<u32> selectConnectedIsland(const CanonicalMesh& mesh, const LogicalMeshTopology& topo, u32 seedTri);

// Geodesic Dijkstra soft selection weights [0..1] per logical vertex within `radius` of `seedLogicalVerts`.
// When `ownerWorld` is provided, geodesic distances are measured in world units (matching canonical HTML).
std::vector<f32> computeSoftSelectionWeights(const LogicalMeshTopology& topo,
                                             std::span<const u32> seedLogicalVerts,
                                             f64 radius,
                                             const Mat4d* ownerWorld = nullptr);

// Applies weighted affine delta per logical vertex (Soft Selection sculpting!).
void applySoftLogicalVertexDelta(CanonicalMesh& mesh,
                                 const LogicalMeshTopology& topo,
                                 std::span<const f32> weights,
                                 std::span<const Vec3f> beforePositions,
                                 const Mat4d& localDelta);

// Inserts a vertex on logical edge (min(lvLo,lvHi), max(lvLo,lvHi)) at `tFromMin` in (0, 1) via web_poly::addPoint.
bool addPointOnEdge(CanonicalMesh& mesh,
                    u32 lvLo,
                    u32 lvHi,
                    f64 tFromMin,
                    u32& outNewLogicalVert,
                    std::vector<i32>* outSourceFaces = nullptr,
                    std::string* outError = nullptr);

// Inserts a vertex strictly inside triangle `triIdx` at `barycentric` weights via web_poly::addPoint.
bool addPointOnFace(CanonicalMesh& mesh,
                    u32 triIdx,
                    Vec3d barycentric,
                    u32& outNewLogicalVert,
                    std::vector<i32>* outSourceFaces = nullptr,
                    std::string* outError = nullptr);

// Ctrl+Click vertex insertion: splits closest edge (1->2 on all incident tris) or interior of `triIdx` (1->3).
bool insertVertexOnTriangleOrEdge(CanonicalMesh& mesh,
                                  u32 triIdx,
                                  Vec3f hitLocal,
                                  bool snapToEdge,
                                  u32& outNewLogicalVert,
                                  std::vector<i32>* outSourceFaces = nullptr);

// Splits exact logical edge (lvA, lvB) at parameter t in (0, 1) from lvA toward lvB across all incident triangles (BUG-P037).
bool insertVertexOnEdge(CanonicalMesh& mesh,
                        u32 lvA,
                        u32 lvB,
                        f32 t,
                        u32& outNewLogicalVert,
                        std::vector<i32>* outSourceFaces = nullptr);

// View-projected Line Cut routed through web_poly::lineCut (with local-space BVH occlusion when `visibleOnly` is true).
// Returns added triangle count (`afterTris - beforeTris`).
u32 lineCutWithCamera(CanonicalMesh& mesh,
                      const LineCutCameraDesc& cam,
                      std::span<const Vec2d> screenLine,
                      bool visibleOnly,
                      std::span<const u32> cutFaces = {},
                      std::span<const EdgeKey> cutEdges = {},
                      std::vector<i32>* outSourceFaces = nullptr,
                      std::string* outError = nullptr,
                      bool* outChanged = nullptr);

// Multi-segment polyline Mesh Line Cut: ortho adapter over lineCutWithCamera.
// Returns number of newly created triangles.
u32 meshLineCut(CanonicalMesh& mesh,
                std::span<const Vec3f> localPolyline,
                Vec3f viewDirLocal,
                bool visibleOnly = false);

// Assigns `globalMaterialId` strictly to `faceIndices` via per-triangle K.faces palette (Polygon Face Material Painting!).
bool assignMaterialToFaces(CanonicalMesh& mesh,
                           std::span<const u32> faceIndices,
                           u32 globalMaterialId);

// Frame Ctrl+Drag polygon copy: duplicates complete selected triangles only (preserving UVs & K.faces)
// and updates `sel.faces` to the newly created detached faces. Returns number of copied triangles.
u32 duplicateSelectedFaces(CanonicalMesh& mesh, ComponentSelection& sel);

// =============================================================================
// Unified PWA / WASM Polygon Kernel (1:1 Float64 topology & UV parity with FramePolygonKernel)
// =============================================================================
namespace web_poly {

struct PolyEditOutput {
    std::vector<f32> vertices;
    std::vector<u32> indices;
    std::vector<f32> uv;
    std::vector<i32> sourceFaces;
    u32              vertexCount      = 0;
    u32              triCount         = 0;
    bool             unchanged        = false;
    bool             interactiveNoOp  = false;
    bool             hasCreatedVertex = false;
    i32              createdVertex    = -1;
};

struct LoopOrBoundaryOutput {
    std::vector<u32> vertices;
    bool             found  = false;
    bool             closed = false;
};

struct VisibleLineRun {
    u32 segment = 0; // 1-based polyline segment index
    u32 face    = 0; // 0-based source face index
    f64 start   = 0.0;
    f64 end     = 0.0;
    f64 step    = 0.0;
};

struct LineVisibility {
    f64 left = 0, top = 0, width = 0, height = 0;
    u32 pixelWidth = 0, pixelHeight = 0, faceBase = 0, faceCount = 0, batch = 0;
    u32 segment = 0;
    u64 next = 0, first = 0;
    u32 face = 0, reserved = 0;
};

bool lineVisibilityBatch(LineVisibility& view, std::span<const f64> line,
                         std::span<const u32> ids, std::vector<u8>& out);

struct ProjectionParams {
    f64  matrix[12]{};
    f64  rect[4]{};
    f64  offset[3]{};
    bool orthographic = false;
    f64  zoom         = 1.0;
    f64  focal        = 1.0;
};

bool softSelectionWeights(const f32* posPtr, u32 vertCount,
                          const u32* idxPtr, u32 idxCount,
                          const u32* seedsPtr, u32 seedCount,
                          f64 radius, const f64* mat16Ptr,
                          std::vector<f32>& outWeights,
                          std::string& outError);

bool deleteComponents(const f32* posPtr, u32 vertCount,
                      const u32* idxPtr, u32 idxCount,
                      const f32* uvPtr, u32 uvFloatCount,
                      u32 mode, const u32* removeIdsPtr, u32 removeCount,
                      PolyEditOutput& out,
                      std::string& outError);

bool availability(const f32* posPtr, u32 vertCount,
                  const u32* idxPtr, u32 idxCount,
                  bool& outCloseHole, bool& outBridge,
                  std::string& outError);

bool loopOrBoundary(const f32* posPtr, u32 vertCount,
                    const u32* idxPtr, u32 idxCount,
                    bool isLoop, u32 targetKind, u32 targetA, u32 targetB,
                    LoopOrBoundaryOutput& out,
                    std::string& outError);

bool addPoint(const f32* posPtr, u32 vertCount,
              const u32* idxPtr, u32 idxCount,
              const f32* uvPtr, u32 uvFloatCount,
              bool isEdge, u32 targetA, u32 targetB,
              f64 param0, f64 param1, f64 param2,
              PolyEditOutput& out,
              std::string& outError);

bool closeHole(const f32* posPtr, u32 vertCount,
               const u32* idxPtr, u32 idxCount,
               const f32* uvPtr, u32 uvFloatCount,
               u32 flags, u32 targetA, u32 targetB,
               const u32* selEdgesPtr, u32 selEdgePairCount,
               const u32* selVertsPtr, u32 selVertCount,
               const u32* selFacesPtr, u32 selFaceCount,
               PolyEditOutput& out,
               std::string& outError);

bool bridge(const f32* posPtr, u32 vertCount,
            const u32* idxPtr, u32 idxCount,
            const f32* uvPtr, u32 uvFloatCount,
            const u32* edgesPtr, u32 edgePairCount, bool hasExplicitEdges,
            PolyEditOutput& out,
            std::string& outError);

bool lineCut(const f32* posPtr, u32 vertCount,
             const u32* idxPtr, u32 idxCount,
             const f32* uvPtr, u32 uvFloatCount,
             const ProjectionParams* proj,
             const f64* screenPtr, u32 screenFloatCount,
             const f64* linePtr, u32 linePointCount,
             bool hasVisibleLines, const VisibleLineRun* visRunsPtr, u32 visRunCount,
             const u32* cutFacesPtr, u32 cutFaceCount,
             const u32* cutEdgesPtr, u32 cutEdgePairCount,
             PolyEditOutput& out,
             std::string& outError);

bool findSimpleBoundaryLoopUnvalidated(const f32* posPtr, u32 vertCount,
                                       const u32* idxPtr, u32 idxCount,
                                       EdgeKey boundaryEdge,
                                       std::vector<u32>& outLoop);

bool extrudeFaces(const f32* posPtr, u32 vertCount,
                  const u32* idxPtr, u32 idxCount,
                  const f32* uvPtr, u32 uvFloatCount,
                  const u32* facesPtr, u32 faceCount,
                  f64 distance, const f64* customOffset3Ptr,
                  PolyEditOutput& out,
                  std::string& outError);

bool extrudeEdges(const f32* posPtr, u32 vertCount,
                  const u32* idxPtr, u32 idxCount,
                  const f32* uvPtr, u32 uvFloatCount,
                  const u32* edgesPtr, u32 edgePairCount,
                  const f64* offset3Ptr,
                  PolyEditOutput& out,
                  std::vector<u32>* outFrontierEdges,
                  std::string& outError);

bool duplicateFaces(const f32* posPtr, u32 vertCount,
                    const u32* idxPtr, u32 idxCount,
                    const f32* uvPtr, u32 uvFloatCount,
                    const u32* facesPtr, u32 faceCount,
                    PolyEditOutput& out,
                    std::vector<u32>* outNewFaces,
                    std::string& outError);

bool autoWeldSingleVertex(const f32* posPtr, u32 vertCount,
                          const u32* idxPtr, u32 idxCount,
                          const f32* uvPtr, u32 uvFloatCount,
                          u32 movedVertex,
                          f64 weldToleranceLocal,
                          PolyEditOutput& out,
                          std::string& outError);

struct ConnectPartInput {
    const f32* posPtr         = nullptr;
    u32        vertCount      = 0;
    const u32* idxPtr         = nullptr;
    u32        idxCount       = 0;
    const f32* uvPtr          = nullptr; // Optional triCount * 6 corner UVs
    u32        uvFloatCount   = 0;
    const u32* matIdsPtr      = nullptr; // Optional triCount global material IDs (kInvalidU32 = baseMaterialId)
    u32        matIdCount     = 0;
    u32        baseMaterialId = kInvalidU32;
    const u8*  edgeFlagsPtr   = nullptr; // Optional triCount
    u32        edgeFlagCount  = 0;
    const u32* cellIdsPtr     = nullptr; // Optional triCount
    u32        cellIdCount    = 0;
    const f64* relMatrix16    = nullptr; // Optional col-major 4x4 affine matrix
};

struct ConnectOutput {
    PolyEditOutput   mesh{};
    std::vector<u32> materialPalette;
    FaceMaterialSlots triMaterialIds;
    std::vector<u8>  triEdgeFlags;
    std::vector<u32> triCellIds;
    bool             hasAnyUv        = false;
    bool             hasMultiMat     = false;
    bool             hasAnyEdgeFlags = false;
    bool             hasAnyCellIds   = false;
};

bool connectMeshes(std::span<const ConnectPartInput> parts,
                   ConnectOutput& out,
                   std::string& outError);

} // namespace web_poly

// Detailed edge loop walk returning ordered vertices, edges and closed flag from web_poly::loopOrBoundary.
bool selectEdgeLoopDetailed(const CanonicalMesh& mesh,
                            const LogicalMeshTopology& topo,
                            EdgeKey seedEdge,
                            web_poly::LoopOrBoundaryOutput& out,
                            std::string* outError = nullptr);

} // namespace frame::mesh_edit
