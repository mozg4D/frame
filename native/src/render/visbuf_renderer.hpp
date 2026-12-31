#pragma once

#include "editor/view_state.hpp"

#include "core/math.hpp"
#include "core/types.hpp"
#include "geometry/canonical_mesh.hpp"
#include "gpu/dx12_context.hpp"
#include "render/material_system.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <vector>

namespace frame { struct RmfRibbonDrag; }

namespace frame::render {

class Dx12SplinePatchGenerator;

enum class ShadingMode : u32 {
    Solid          = 0,
    SolidWire      = 1,
    Render         = 5,
    RenderWire     = 6,
    Wireframe      = 7,
    SolidIsoparms  = 8,  // Surface=Solid, Lines=Isoparms (clean CAD cage/seam lines!)
    IsoparmsOnly   = 9,  // Surface=Off,   Lines=Isoparms
    RenderIsoparms = 10, // Surface=Render, Lines=Isoparms
    Off            = 11, // Surface=Off,   Lines=Off (grid/axes/helpers only)
};

// DX12 values are part of the shader interface. Use HASH codes for all view decisions.
inline constexpr std::array<ShadingMode, editor::view::kShadingCount> kShadingByHash{
    ShadingMode::Solid, ShadingMode::Wireframe, ShadingMode::SolidWire, ShadingMode::IsoparmsOnly,
    ShadingMode::SolidIsoparms, ShadingMode::Off, ShadingMode::Render, ShadingMode::RenderWire,
    ShadingMode::RenderIsoparms
};
constexpr auto hashShading(ShadingMode mode) {
    const auto it = std::find(kShadingByHash.begin(), kShadingByHash.end(), mode);
    return static_cast<editor::view::ShadingHashCode>(it - kShadingByHash.begin());
}
constexpr ShadingMode rendererShading(editor::view::ShadingHashCode code) {
    return kShadingByHash[static_cast<u8>(code)];
}
constexpr u8 shadingModeToSavedCode(ShadingMode mode) {
    return editor::view::shadingHashToSaved(static_cast<u8>(hashShading(mode)));
}
constexpr ShadingMode savedCodeToShadingMode(u8 code) {
    return kShadingByHash[editor::view::shadingSavedToHash(code)];
}
constexpr bool isRenderShadingMode(ShadingMode m) {
    return editor::view::isRenderShading(hashShading(m));
}

struct PickResultCpu {
    u32   entityRaw     = 0;
    u32   instanceIdx   = kInvalidU32;
    u32   meshletAndTri = 0;
    f32   depth         = 0.0f;
    Vec3f hitPosCamRel{};
    u32   hitValid      = 0;
};
static_assert(sizeof(PickResultCpu) == 32);

struct CullStats {
    u32 totalInstances      = 0;
    u32 pass1Instances      = 0;
    u32 pass2Instances      = 0;
    u32 occludedRetested    = 0;
    u32 totalVisMeshlets    = 0; // Surviving meshlets actually emitted to Direct MS+PS!
    u32 totalCandMeshlets   = 0; // Pre-normal-cone candidate meshlets of visible instances
    u32 pass1DrawMeshlets   = 0;
    u32 pass2DrawMeshlets   = 0;
    u32 drawMeshletOverflow = 0; // Non-zero only if a draw worklist overflowed (must remain 0 with paging)
    u32 largeItemOverflow   = 0; // Non-zero only if large-item queue overflowed (must remain 0 with paging)
    u32 occludedOverflow    = 0; // Non-zero only if occluded retest queue overflowed (must remain 0 with paging)
    u32 worklistPages       = 1; // Number of guaranteed-fit worklist pages dispatched in the frame
};

struct WorldLineVertex {
    Vec3f posGpuOrigin{};
    u32   colorRgba8 = 0xFFFFFFFFu;
};
static_assert(sizeof(WorldLineVertex) == 16);

enum class TransformCacheMode : u8 {
    None              = 0,
    CaptureStationary = 1,
    ReuseStationary   = 2,
};

struct RenderViewportOptions {
    bool                             hideGrid           = false;
    TransformCacheMode               transformCacheMode = TransformCacheMode::None;
    std::span<const WorldLineVertex> worldLines         = {};
    u32                              pickPaneTag        = 0u;
    f32                              dpiScale           = 1.0f;
    // Schedule a non-blocking copy for the hovered viewport. The main
    // editor already records the same pixel with its statistics.
    const SceneStore*               pickScene          = nullptr;
    u32                             pickWindowId       = 0u;
};

// Per-viewport GPU render targets (owned per main/detached window so every window has its own VisBuf/Depth/HiZ)
struct ViewportTargets {
    u32 width  = 0;
    u32 height = 0;
    u32 hizW   = 0;
    u32 hizH   = 0;
    u32 hizMips = 0;

    gpu::GpuTexture visBuf;      // R32G32_UINT (InstanceID | Meshlet+TriID)
    gpu::GpuTexture depthBuf;    // D32_FLOAT (Reverse-Z)
    u32             depthRoDsv = kInvalidU32; // Read-only DSV for simultaneous depth-test + SRV read
    gpu::GpuTexture wireDepthBuf; // Dedicated D32_FLOAT (Reverse-Z) for Pure Wire / Isoparms deterministic occlusion
    gpu::GpuTexture hizTex;      // R32_FLOAT mip chain (Min-depth pyramid)
    gpu::GpuTexture colorTex;    // R8G8B8A8_UNORM shaded viewport output
    gpu::GpuTexture motionTex;   // R16G16_FLOAT motion vectors (DLSS-RR ready)

    // Lazily allocated multi-layer WBOIT targets (allocated ONLY on scenes with active transparency!)
    gpu::GpuTexture wboitAccum;  // R16G16B16A16_FLOAT
    gpu::GpuTexture wboitReveal; // R16_FLOAT

    // Lazily allocated Stationary Background Cache during transform drags
    gpu::GpuTexture bgCacheColor;
    gpu::GpuTexture bgCacheDepth;
    gpu::GpuTexture bgCacheVis;
    bool            bgCacheValid = false;

    bool hizValid       = false;
    bool hizInitialized = false;
    bool visBufValid    = false;
    bool colorInitialized = false;

    // Exact camera pose snapshot corresponding to the last rendered visBuf/depthBuf
    // so synchronous GPU pixel picking never unprojects stale depth with a newer camera pose.
    Vec3d visBufCamPosWorld{};
    Mat4f visBufViewCameraRel{};
    Mat4f visBufViewProjCameraRel{};
    Mat4f visBufInvViewProjCameraRel{};
    bool  visBufCamPoseValid = false;

    // A placed RTV needs an explicit initialization even if the first
    // shading dispatch will overwrite every pixel through its UAV.
    void initializeColor(ID3D12GraphicsCommandList7* cmd) {
        if (!colorInitialized) {
            cmd->DiscardResource(colorTex.resource.Get(), nullptr);
            colorInitialized = true;
        }
    }

    void resize(gpu::Dx12Context& ctx, u32 w, u32 h);
    void ensureWboitTargets(gpu::Dx12Context& ctx);
    void ensureBgCacheTargets(gpu::Dx12Context& ctx);
    void ensureWireDepthTarget(gpu::Dx12Context& ctx);
    void invalidateBgCache() { bgCacheValid = false; }
    void destroy(gpu::Dx12Context& ctx);
};

class VisBufRenderer {
public:
    static constexpr u32 kDeferredPsoCount = 7u;

    bool init(gpu::Dx12Context& ctx, const std::filesystem::path& shaderDir, bool deferSecondaryPsos = false);
    void shutdown();

    // Thread-safe deferred PSO compilation (0..kDeferredPsoCount-1) for idle precompiling.
    void compileDeferredPso(u32 index);
    void ensureDeferredPsos();

    // Uploads all meshletized assets into the unified bindless mega-heap.
    // When `activeMeshMask` is non-empty, slots with `activeMeshMask[mIdx] == 0` emit zero-triangle descriptors
    // without consuming VRAM in `MegaVertices`, `MegaMeshlets`, `MegaMeshletVerts`, `MegaMeshletTris`, or `MegaMeshMatTable`.
    void uploadMeshes(std::span<const MeshletizedMesh> meshes, std::span<const u8> activeMeshMask = {});
    bool isMeshResident(u32 meshIdx) const {
        return meshIdx < meshResidentMask_.size() && meshResidentMask_[meshIdx] != 0u;
    }
    u32  residentMeshCount() const {
        u32 n = 0u;
        for (u8 r : meshResidentMask_) if (r != 0u) ++n;
        return n;
    }

    bool beginSplinePreview(u32 mi, const RmfRibbonDrag& drag, const MeshletizedMesh& mesh);
    void drawSplinePreview(ID3D12GraphicsCommandList7* cmd, u32 frame,
                           Dx12SplinePatchGenerator& generator, const RmfRibbonDrag& drag, bool first);
    bool endSplinePreview(const RmfRibbonDrag& drag, std::span<const MeshletizedMesh> meshes);
    u32 previewMesh() const { return previewMesh_; }

    // P1-14 / P1-22: Updates a single mesh's resident vertices (and optional soft-weight flag / meshlet bounds)
    // in-place without destroying mega-buffers or resetting DXR accumulation. Returns false if full upload is required.
    bool replaceMesh(u32 slot, const MeshletizedMesh& mesh);
    bool updateMeshVerticesInPlace(u32 meshIdx, const MeshletizedMesh& mesh, bool updateSoftFlag = false, bool updateMeshletBounds = false);

    // Zero-readback GPU-to-GPU sub-range vertex update from a ComputeQueue output buffer (e.g. Dx12SplinePatchGenerator).
    bool updateMeshVerticesFromGpuBuffer(u32 meshIdx,
                                         const gpu::GpuBuffer& srcGpuVertices,
                                         u32 vertexCount,
                                         std::span<const GpuMeshlet> updatedMeshlets = {},
                                         u64 waitComputeFenceVal = 0);

    // A palette remap needs no triangle upload. A painted mask also changes packed slots.
    bool updateMeshMaterialTableInPlace(u32 meshIdx, const MeshletizedMesh& mesh, bool slotsChanged);

    // Updates a single mesh's Cubic UV Projection matrix in-place without rebuilding mega-buffers or BLAS.
    bool updateMeshUvProjectionInPlace(u32 meshIdx, bool hasCustom, const Mat4d& localProj);

    // P1-15: Draws depth-tested 3D world lines (standalone splines & dangling patch spans) after DXR resolve.
    // Expects `targets.colorTex` in RENDER_TARGET and `targets.depthBuf` in DEPTH_STENCIL_WRITE.
    void renderWorldLinesOverlay(ID3D12GraphicsCommandList7* cmd,
                                 u32 frameIdx,
                                 ViewportTargets& targets,
                                 std::span<const WorldLineVertex> worldLines);

    // Draws the exact HTML perspective XZ [-1,1]m guide grid + positive 1m RGB axes (depth-tested against targets.depthBuf).
    void renderPerspectiveGuidesOverlay(ID3D12GraphicsCommandList7* cmd,
                                        u32 frameIdx,
                                        ViewportTargets& targets,
                                        Vec3d gpuOrigin,
                                        bool useDepth = true);

    // Syncs SceneStore GPU instances into VRAM (0 bytes copied on camera orbit!).
    void syncInstances(ID3D12GraphicsCommandList7* cmd,
                       u32 frameIdx,
                       const std::vector<GpuInstanceData>& cpuInstances,
                       bool fullUpload,
                       const std::vector<u32>& dirtySlots,
                       const MaterialSystem* materials = nullptr);

    // Active lights first, followed by any missing studio lights for default Solid.
    void syncLights(ID3D12GraphicsCommandList7* cmd, u32 frameIdx,
                    std::span<const GpuSceneLight> lights, u32 occupied = 0);

    // Records complete GPU-driven frame into `targets` and blits `colorTex` to `dstBackBuffer`.
    // Leaves `dstBackBuffer` in D3D12_BARRIER_LAYOUT_RENDER_TARGET for UI composition.
    void renderViewport(ID3D12GraphicsCommandList7* cmd,
                        u32 frameIdx,
                        ViewportTargets& targets,
                        ID3D12Resource* dstBackBuffer,
                        const ViewportCamera& camera,
                        Vec3d gpuOrigin,
                        u32 instanceCount,
                        ShadingMode mode,
                        bool enableHiZ,
                        u32 cursorX,
                        u32 cursorY,
                        f32 timeSec,
                        bool enableAutoLod = false,
                        const MaterialSystem* materials = nullptr,
                        bool skipShadingAndBlit = false,
                        bool writePickAndStats = true,
                        const RenderViewportOptions& opts = {});

    // Copies a pane's `colorTex` into a quadrant `(dstX, dstY)` of `destination` (both in RENDER_TARGET layout).
    static void copyColorRegion(ID3D12GraphicsCommandList7* cmd,
                                ViewportTargets& destination,
                                u32 dstX,
                                u32 dstY,
                                ViewportTargets& srcPane);

    // Reads completed pick result and GPU cull stats from the previous frame slot (zero stall!).
    void readCompletedReadbacks(u32 frameIdx);
    // The fence belongs to the command list that copied this frame slot.
    void notePickSubmission(u32 frameIdx, u64 fence);
    // Optional CPU lookup for a settled main viewport in component mode.
    void stageComponentPicks(ID3D12GraphicsCommandList7* cmd, const std::array<ViewportTargets*, 4>& panes);
    bool componentPick(const ViewportTargets& targets, u32 pane, u32 x, u32 y, PickResultCpu& out) const;
    bool navigationPick(const SceneStore& scene, const ViewportCamera& camera,
                        u32 window, u32 pane, u32 width, u32 height, ShadingMode mode,
                        u32 x, u32 y, PickResultCpu& out) const;

    const PickResultCpu& lastPick() const { return lastPick_; }
    const Vec3d&         lastPickCamPosWorld() const { return lastPickMeta_.camPosWorld; }
    u32                  lastPickCursorX() const { return lastPickMeta_.cursorX; }
    u32                  lastPickCursorY() const { return lastPickMeta_.cursorY; }
    u32                  lastPickPaneTag() const { return lastPickMeta_.paneTag; }
    bool                 lastPickHasMeta() const { return lastPickMeta_.valid; }
    const CullStats&     lastCullStats() const { return lastCullStats_; }
    u32                  uploadedInstanceCount() const { return uploadedInstanceCount_; }

    // Overrides per-page worklist capacities (0 restores full hardware caps) for deterministic multi-page parity testing.
    void setWorklistLimitsForTest(u32 maxDrawMeshlets, u32 maxLargeItems, u32 maxOccluded) {
        testMaxDrawMeshlets_ = maxDrawMeshlets;
        testMaxLargeItems_   = maxLargeItems;
        testMaxOccluded_     = maxOccluded;
        worklistPagesDirty_  = true;
    }

    // Instant synchronous 1-thread GPU pick on an already-rendered viewport's VisBuf+Depth
    // (invoked ONLY on discrete mouse-press when async hover pick is stale or in detached/inactive panes!)
    bool pickPixelSync(ViewportTargets& targets,
                       const ViewportCamera& camera,
                       u32 instanceCount,
                       u32 cursorX,
                       u32 cursorY,
                       PickResultCpu& outPick);

    // Saves RGBA8 buffer to a lossless PNG file via Windows WIC (zero external libraries!)
    static bool encodePng(u32 width, u32 height, std::span<const u8> rgba,
                          const std::filesystem::path& file, std::vector<u8>* bytes = nullptr);
    static bool saveRgbaToPngFile(const std::filesystem::path& path, u32 w, u32 h, std::span<const u8> rgba) {
        return encodePng(w, h, rgba, path);
    }

    // Read-only GPU mega-buffer accessors shared with DXR Path Tracer (zero vertex duplication!)
    const gpu::GpuBuffer&    verticesBuf() const { return verticesBuf_; }
    const gpu::GpuBuffer&    instancesBuf() const { return instancesBuf_; }
    const std::vector<u32>&  meshVertexBases() const { return meshVertexBases_; }
    u64                      meshUploadRevision() const { return meshUploadRevision_; }
    bool                     hasActiveTransparent() const { return sceneHasActiveTransparent_; }
    bool                     hasActiveCutout() const { return sceneHasActiveCutout_; }
    D3D12_GPU_VIRTUAL_ADDRESS lastFrameConstantsGpu() const { return lastFrameConstantsGpu_; }

    // Synchronously reads back `targets.colorTex` into RGBA8 CPU memory (for automated tests/screenshots).
    // Borrowed until the next color read. Both display and progressive
    // camera probes use the same aligned staging buffer.
    struct ColorRows { const u8* data{}; u32 pitch{}; };
    ColorRows readbackRowsSync(const gpu::GpuTexture& texture, const D3D12_BOX& box);
    std::vector<u8> readbackColorRgbaSync(ViewportTargets& targets);

    // GPU Marquee Selection directly over the 64-bit Visibility Buffer inside [minX..maxX, minY..maxY].
    std::vector<EntityId> marqueeSelectSync(ViewportTargets& targets,
                                            u32 minX,
                                            u32 minY,
                                            u32 maxX,
                                            u32 maxY,
                                            u32 instanceCount);

private:
    void createPipelines(const std::filesystem::path& shaderDir, bool deferSecondaryPsos);
    void ensureDeferredPso(u32 index);
    void createWorkingBuffers();
    void ensureInstancesBuffer(u32 minCapacity);
    void ensureLightsBuffer(u32 minCapacity);
    void buildHiZ(ID3D12GraphicsCommandList7* cmd, ViewportTargets& targets);

    gpu::Dx12Context*     ctx_ = nullptr;
    std::filesystem::path shaderDir_;
    std::mutex            psoMutex_;
    std::array<std::atomic<bool>, kDeferredPsoCount> deferredReady_{};

    // Pipelines (Direct DX12 PSOs — Zero Amplification Shader!)
    gpu::ComPtr<ID3D12PipelineState> psoCullInstances_;
    gpu::ComPtr<ID3D12PipelineState> psoCullLargeMeshlets_;
    gpu::ComPtr<ID3D12PipelineState> psoFinalizeIndirect_;
    gpu::ComPtr<ID3D12PipelineState> psoVisBufMesh_;
    gpu::ComPtr<ID3D12PipelineState> psoVisBufMeshFiltered_;
    gpu::ComPtr<ID3D12PipelineState> psoVisBufMeshCutout_;
    gpu::ComPtr<ID3D12PipelineState> psoVisBufWboit_;
    gpu::ComPtr<ID3D12PipelineState> psoWboitComposite_;
    gpu::ComPtr<ID3D12PipelineState> psoLineMeshSeeThrough_;
    gpu::ComPtr<ID3D12PipelineState> psoLineMeshSolidIso_;
    gpu::ComPtr<ID3D12PipelineState> psoWorldLinesDepth_;
    gpu::ComPtr<ID3D12PipelineState> psoWorldLinesNoDepth_;
    gpu::ComPtr<ID3D12PipelineState> psoHizMip0_;
    gpu::ComPtr<ID3D12PipelineState> psoHizDownsample_;
    gpu::ComPtr<ID3D12PipelineState> psoVisBufShade_;
    gpu::ComPtr<ID3D12PipelineState> psoPick_;
    gpu::ComPtr<ID3D12PipelineState> psoMarqueeClear_;
    gpu::ComPtr<ID3D12PipelineState> psoMarqueeSelect_;

    gpu::ComPtr<ID3D12CommandSignature> cmdSigDispatchMesh_;
    gpu::ComPtr<ID3D12CommandSignature> cmdSigDispatchCompute_;

    // Unified bindless geometry mega-buffers
    u32 previewMesh_ = kInvalidU32;
    std::vector<u32> previewMeshlets_;
    gpu::GpuBuffer meshesBuf_;
    gpu::GpuBuffer verticesBuf_;
    gpu::GpuBuffer meshletsBuf_;
    gpu::GpuBuffer meshletVertsBuf_;
    gpu::GpuBuffer meshletTrisBuf_;
    gpu::GpuBuffer meshMatTableBuf_;

    // Instance buffer (up to 1,048,576 instances = 80 MB capacity)
    gpu::GpuBuffer instancesBuf_;
    u32            instanceCapacity_      = 0;
    u32            uploadedInstanceCount_ = 0;

    // Dynamic scene lights buffer (grows on demand to match Web's unbounded light list)
    static constexpr u32 kInitialSceneLights = 64u;
    gpu::GpuBuffer lightsBuf_;
    u32            lightsCapacity_   = 0;
    u32            activeLightCount_ = 0;
    u32            studioLightCount_ = 0;

    // GPU-driven culling working buffers (Packed Compute Meshlet Cull -> Direct MS+PS)
    static constexpr u32 kMaxDrawMeshlets = 4194304u; // 32 MB -> up to 4.19M surviving meshlets/pass!
    static constexpr u32 kMaxLargeItems   = 262144u;  //  4 MB -> 16.7M hero meshlets
    static constexpr u32 kMaxOccludedList = 1048576u; //  4 MB

    gpu::GpuBuffer drawMeshletsBuf_;
    gpu::GpuBuffer largeItemsBuf_;
    gpu::GpuBuffer occludedListBuf_;
    gpu::GpuBuffer countersBuf_;      // 96 bytes (48B active page + 48B frame totals)
    gpu::GpuBuffer indirectArgsBuf_;  // 80 bytes
    gpu::GpuBuffer zero48Buf_;        // 96 bytes static zeros for fast Clear
    gpu::GpuBuffer pickResultBuf_;     // 32 bytes GPU UAV
    gpu::GpuBuffer syncPickReadback_;  // 32 bytes readback for on-press exact pick
    gpu::GpuBuffer colorReadbackBuf_;  // Pooled readback buffer for readbackColorRgbaSync

    // Guaranteed-fit worklist pages (1 page = zero-overhead fast path; >1 pages eliminates silent worklist drops)
    struct WorklistPage {
        u32 instStart    = 0;
        u32 instEnd      = 0;
        u32 mlSliceStart = 0;
        u32 mlSliceLimit = 0xFFFFFFFFu;
    };
    std::vector<WorklistPage> worklistPages_;
    bool                      worklistPagesDirty_       = true;
    u32                       cachedPagesInstanceCount_ = 0;
    u32                       testMaxDrawMeshlets_      = 0;
    u32                       testMaxLargeItems_        = 0;
    u32                       testMaxOccluded_          = 0;
    void                      ensureWorklistPages(u32 instanceCount);
    u32                       effectiveMaxDrawMeshlets() const {
        return testMaxDrawMeshlets_ ? std::clamp(testMaxDrawMeshlets_, 64u, kMaxDrawMeshlets) : kMaxDrawMeshlets;
    }
    u32                       effectiveMaxLargeItems() const {
        return testMaxLargeItems_ ? std::clamp(testMaxLargeItems_, 1u, kMaxLargeItems) : kMaxLargeItems;
    }
    u32                       effectiveMaxOccluded() const {
        return testMaxOccluded_ ? std::clamp(testMaxOccluded_, 1u, kMaxOccludedList) : kMaxOccludedList;
    }

    // Lazily sized from the current instance count and marquee pixel area.
    gpu::GpuBuffer marqueeBitsBuf_;
    gpu::GpuBuffer marqueeOutBuf_;
    gpu::GpuBuffer marqueeReadbackBuf_;

    struct ComponentPixels {
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT ids{}, depth{};
    };
    std::array<ComponentPixels, 4> componentPixels_{};
    gpu::GpuBuffer componentReadback_;
    u64 componentFence_ = 0;

    struct NavigationView {
        u32 window, pane, width, height;
        ShadingMode mode;
        std::array<u64, 7> revisions;
        std::array<f64, 15> camera;
        bool operator==(const NavigationView&) const = default;
    };
    struct NavigationSample {
        NavigationView view{};
        u32 x{}, y{};
        bool recorded{};
    };
    struct NavigationFrame {
        NavigationSample main{}, detached{};
        u64 fence{};
    };
    NavigationView navigationView(const SceneStore&, const ViewportCamera&, u32 window, u32 pane,
                                  u32 width, u32 height, ShadingMode mode) const;
    u64 pickGeometryRevision_{};
    std::array<NavigationFrame, gpu::kFramesInFlight> navigation_{};
    static constexpr u32 kMainPickOffset = 48;
    static constexpr u32 kDetachedPickOffset = kMainPickOffset + sizeof(PickResultCpu);

    // Each frame slot holds counters and two independent pick results.
    struct PickReadbackMeta {
        Vec3d camPosWorld{};
        u32   cursorX = 0;
        u32   cursorY = 0;
        u32   paneTag = 0;
        bool  valid   = false;
    };
    std::array<gpu::GpuBuffer, gpu::kFramesInFlight> readbackBufs_{};
    std::array<bool, gpu::kFramesInFlight>           readbackWritten_{false, false};
    std::array<u32, gpu::kFramesInFlight>            readbackPageCount_{1u, 1u};
    std::array<PickReadbackMeta, gpu::kFramesInFlight> readbackMeta_{};
    PickReadbackMeta                                   lastPickMeta_{};

    // Dynamic 3D world-space line buffer (for dangling SplinePatch spans & cages)
    gpu::GpuBuffer worldLinesBuf_;
    u32            worldLinesCap_ = 0;
    // Dedicated 18-vertex GPU buffer for exact HTML perspective XZ grid + RGB axes
    gpu::GpuBuffer perspGuidesBuf_;

    // Scene-active shader feature flags (cached on upload/sync/material rev -> ZERO cost on 500k opaque orbit!)
    std::vector<std::vector<u32>> meshMaterialPalettes_;
    std::vector<u32>              meshVertexCounts_;
    std::vector<GpuMeshDesc>      uploadedMeshDescs_;
    struct MeshExtent {
        u32 vertices, meshlets, links, triangles, materials;
    };
    std::vector<MeshExtent> meshCapacity_;
    MeshExtent meshEnd_{};
    std::vector<u8>               meshStaticFlags_; // bit0=hasSoftWeights, bit1=hasClassifiedEdges
    std::vector<u8>               meshResidentMask_; // 1 = mesh vertices/meshlets uploaded to VRAM mega-buffers
    std::vector<u8>               cachedMeshMatKind_; // bit0=trans, bit1=cutout per mesh
    std::vector<GpuInstanceData>  cachedCpuInstances_;
    const MaterialSystem*         lastFlagsMaterials_       = nullptr;
    u64                           sceneFlagsMatRev_         = 0;
    u32                           activeTransCount_         = 0;
    u32                           activeCutoutCount_        = 0;
    u32                           activeCurvCount_          = 0;
    bool                          sceneFlagsDirty_          = true;
    bool                          sceneHasActiveTransparent_ = false;
    bool                          sceneHasActiveCutout_      = false;
    bool                          sceneHasActiveCurvature_   = false;
    bool                          sceneHasSoftSelection_     = false;
    bool                          sceneHasClassifiedEdges_   = false;

    u8   classifyInstanceActiveMask(const GpuInstanceData& inst, const MaterialSystem* materials) const;
    void refreshSceneActiveFlags(const MaterialSystem* materials);

    PickResultCpu lastPick_{};
    CullStats     lastCullStats_{};
    std::vector<u32> meshVertexBases_;
    u64              meshUploadRevision_    = 0;
    D3D12_GPU_VIRTUAL_ADDRESS lastFrameConstantsGpu_ = 0;
};

} // namespace frame::render
