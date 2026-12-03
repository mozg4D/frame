#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/slot_map.hpp"
#include "core/types.hpp"
#include "scene/material.hpp"

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace frame {

enum EntityFlags : u8 {
    kEntityVisible       = 1u << 0,
    kEntitySelected      = 1u << 1,
    kEntityHovered       = 1u << 2,
    kEntityDynamic       = 1u << 3,
    kEntityUseMaterialId = 1u << 4, // Bits [8..31] of GpuInstanceData::flagsAndMaterial store 24-bit materialId!
};

// 80-byte GPU instance record (500,000 instances = 40 MB VRAM).
// Transform is Float32 relative to SceneStore::gpuOrigin() (Floating Origin sector).
struct GpuInstanceData {
    Float3x4         localToGpuOrigin;      // 48 bytes
    BoundingSphere4f sphereGpuOrigin;       // 16 bytes (xyz relative to gpuOrigin, w = world radius)
    u32              meshIndex;             //  4 bytes
    u32              colorRgba8;            //  4 bytes
    u32              flagsAndMaterial;      //  4 bytes: bits [0..7]=EntityFlags; if kEntityUseMaterialId: [8..31]=matId; else [8..15]=rough8,[16..23]=metal8,[24..31]=matType
    u32              entityRaw;             //  4 bytes: EntityId::raw for zero-cost GPU picking
};
static_assert(sizeof(GpuInstanceData) == 80);

struct EntityCreateDesc {
    std::string name;
    Guid128     guid{}; // Optional explicit 128-bit HASH GUID (auto-generated if invalid/zero)
    EntityId    parent      = EntityId::invalid();
    Mat4d       local       = Mat4d::identity();
    Mat4d       pivot       = Mat4d::identity();
    u32         meshIndex   = kInvalidU32;
    u32         materialId  = kInvalidU32; // Optional index into SceneStore::materials()
    BoundingSphere4f localSphere{0.0f, 0.0f, 0.0f, 1.0f};
    u32         colorRgba8  = packRgba8(185, 195, 210, 255);
    u8          roughness8  = 115;
    u8          metallic8   = 20;
    u8          matType     = 0; // 0=PBR, 1=SmartGlass, 2=SmartSSS
    u8          flags       = kEntityVisible;
};

// Compact column-delta Undo/Redo record (stores only mutated transforms/pivots).
struct TransformDeltaEntry {
    struct Item {
        EntityId id;
        Mat4d    beforeLocal = Mat4d::identity();
        Mat4d    afterLocal  = Mat4d::identity();
        Mat4d    beforePivot = Mat4d::identity();
        Mat4d    afterPivot  = Mat4d::identity();
        bool     affectsPivot = false;
    };
    std::vector<Item> items;
    u64 approxBytes() const { return sizeof(TransformDeltaEntry) + items.size() * sizeof(Item); }
};

class SceneStore {
public:
    SceneStore() = default;

    void reserve(u32 capacity);
    void clear();

    EntityId createEntity(const EntityCreateDesc& desc);
    void destroyEntity(EntityId id);
    bool isAlive(EntityId id) const { return handles_.isAlive(id); }

    u32 count() const { return static_cast<u32>(entityIds_.size()); }
    u32 toDense(EntityId id) const { return handles_.toDense(id); }

    // Mutators (mark dirty bitsets & bump revisions)
    void setLocalTransform(EntityId id, const Mat4d& local);
    void setLocalPivot(EntityId id, const Mat4d& pivot);
    void setName(EntityId id, std::string name);
    void setColor(EntityId id, u32 rgba8);
    void setEntityMaterial(EntityId id, u32 materialId);
    void setMeshIndex(EntityId id, u32 meshIndex, BoundingSphere4f localSphere);
    void setVisible(EntityId id, bool visible);
    void setSelected(EntityId id, bool selected);
    void toggleSelected(EntityId id);
    void setSelection(std::span<const EntityId> ids);
    void setHovered(EntityId id);
    void clearSelection();
    void selectSingle(EntityId id);

    // Material & Texture Asset Library (WASM-clean authoring store)
    u32 addTextureAsset(TextureAssetRecord asset);
    u32 findTextureAssetByGuid(Guid128 guid) const;
    u32 addMaterial(MaterialRecord mat);
    void updateMaterial(u32 materialId, const MaterialRecord& mat);
    u32 findMaterialByGuid(Guid128 guid) const;
    void clearMaterials();

    const std::vector<MaterialRecord>&     materials() const { return materials_; }
    std::vector<MaterialRecord>&           materialsMut() { ++materialRevision_; return materials_; }
    const std::vector<TextureAssetRecord>& textureAssets() const { return textureAssets_; }
    u64                                    materialRevision() const { return materialRevision_; }
    void                                   bumpMaterialRevision() { ++materialRevision_; }

    // Column-delta Undo/Redo for transform/pivot transactions
    void commitTransformDelta(TransformDeltaEntry&& entry);
    bool undo();
    bool redo();
    u32  undoDepth() const { return static_cast<u32>(undoStack_.size()); }
    u32  redoDepth() const { return static_cast<u32>(redoStack_.size()); }

    // Accessors by dense index (SoA hot arrays)
    const std::vector<EntityId>&         entityIds() const { return entityIds_; }
    const std::vector<Guid128>&          guids() const { return guids_; }
    const std::vector<Mat4d>&            localTransforms() const { return localTransforms_; }
    const std::vector<Mat4d>&            worldTransforms() const { return worldTransforms_; }
    const std::vector<BoundingSphere4f>& localSpheres() const { return localSpheres_; }
    const std::vector<u32>&              meshIndices() const { return meshIndices_; }
    const std::vector<u32>&              materialIds() const { return materialIds_; }
    const std::vector<u32>&              colors() const { return colorRgba8_; }
    const std::vector<u8>&               roughness() const { return roughness8_; }
    const std::vector<u8>&               metallic() const { return metallic8_; }
    const std::vector<u8>&               matTypes() const { return matTypes_; }
    const std::vector<u32>&              parentSlots() const { return parentSlots_; }
    const std::vector<u16>&              depths() const { return depths_; }
    const std::vector<Mat4d>&            localPivots() const { return localPivots_; }
    const std::vector<u8>&               flags() const { return flags_; }
    const std::vector<std::string>&      names() const { return names_; }

    EntityId              selectedEntity() const { return primarySelected_; }
    EntityId              hoveredEntity() const { return hovered_; }
    std::vector<EntityId> selectedEntities() const;
    std::vector<EntityId> selectedRoots() const; // Excludes entities whose ancestor is also selected
    u32                   selectedCount() const { return selectedCount_; }

    // Evaluates dirty Float64 world matrices level-by-level in parallel.
    // Returns number of updated instances.
    u32 evaluateHierarchy(JobSystem& jobs);

    // Floating Origin rebasing & GPU instance packing.
    // Returns true if full GPU buffer upload is required; otherwise dirtySlots lists partial updates.
    bool syncGpuInstances(Vec3d cameraWorldPos,
                          JobSystem& jobs,
                          std::vector<GpuInstanceData>& outGpuInstances,
                          std::vector<u32>& outDirtySlots);

    Vec3d gpuOrigin() const { return gpuOrigin_; }
    u64   structureRevision() const { return structureRevision_; }
    u64   transformRevision() const { return transformRevision_; }
    u64   visibilityRevision() const { return visibilityRevision_; }

    // Fast lookup by stable HASH GUID
    EntityId findByGuid(Guid128 guid) const;

private:
    void rebuildDepthOrder();
    void markDirtySlot(u32 denseSlot);
    void packGpuSlot(u32 denseSlot, GpuInstanceData& dst) const;

    HandlePool<EntityTag> handles_;

    // Dense SoA columns (indexed by dense slot 0..count-1)
    std::vector<EntityId>         entityIds_;
    std::vector<Guid128>          guids_;
    std::vector<u32>              parentSlots_;
    std::vector<u16>              depths_;
    std::vector<Mat4d>            localTransforms_;
    std::vector<Mat4d>            localPivots_;
    std::vector<Mat4d>            worldTransforms_;
    std::vector<BoundingSphere4f> localSpheres_;
    std::vector<u32>              meshIndices_;
    std::vector<u32>              materialIds_;
    std::vector<u32>              colorRgba8_;
    std::vector<u8>               roughness8_;
    std::vector<u8>               metallic8_;
    std::vector<u8>               matTypes_;
    std::vector<u8>               flags_;
    std::vector<u8>               dirtyTransform_;
    std::vector<u8>               dirtyGpu_;
    std::vector<std::string>      names_;

    // Scene material & texture asset library
    std::vector<MaterialRecord>     materials_;
    std::vector<TextureAssetRecord> textureAssets_;
    std::unordered_map<Guid128, u32, Guid128Hash> materialGuidMap_;
    std::unordered_map<Guid128, u32, Guid128Hash> assetGuidMap_;
    u64                             materialRevision_ = 1;

    // Topological depth-sorted execution order (parent depth < child depth)
    std::vector<u32> depthOrder_;
    std::vector<u32> levelOffsets_;
    bool             depthOrderDirty_ = true;
    bool             allTransformsDirty_ = true;
    bool             fullGpuUploadPending_ = true;

    std::vector<u32> dirtyTransformList_;
    std::vector<u32> dirtyGpuList_;

    std::unordered_map<Guid128, EntityId, Guid128Hash> guidMap_;
    u64 nextGuidSeed_ = 1;

    Vec3d gpuOrigin_{0.0, 0.0, 0.0};
    static constexpr f64 kRebaseRadius = 128.0; // 128 m -> <= 0.015 mm Float32 precision!

    EntityId primarySelected_ = EntityId::invalid();
    EntityId hovered_         = EntityId::invalid();
    u32      selectedCount_   = 0;

    u64 structureRevision_  = 1;
    u64 transformRevision_  = 1;
    u64 visibilityRevision_ = 1;

    std::vector<TransformDeltaEntry> undoStack_;
    std::vector<TransformDeltaEntry> redoStack_;
    u64 historyBytes_ = 0;
    static constexpr u64 kMaxHistoryBytes = 256ull * 1024ull * 1024ull;
};

} // namespace frame
