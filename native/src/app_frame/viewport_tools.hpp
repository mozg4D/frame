#pragma once

#include "core/job_system.hpp"
#include "core/math.hpp"
#include "core/types.hpp"
#include "core/utf8_path.hpp"
#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/plugin_host.hpp"
#include "editor/selection_tools.hpp"
#include "editor/transform_gizmo.hpp"
#include "geometry/canonical_mesh.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_boolean.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/mesh_unite.hpp"
#include "geometry/primitives.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/retopology.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_patch.hpp"
#include "geometry/uv_tools.hpp"
#include "gpu/dx12_context.hpp"
#include "gpu/embedded_bundle.hpp"
#include "gpu/streamline_bridge.hpp"
#include "gpu/win32_window.hpp"
#include "io/extra_io.hpp"
#include "io/file_instance.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/player_overlay.hpp"
#include "io/step_io.hpp"
#include "render/dxr_pathtracer.hpp"
#include "render/gpu_quad_patch.hpp"
#include "render/gpu_spline_patch.hpp"
#include "render/gpu_unite.hpp"
#include "render/material_system.hpp"
#include "render/mp4_video_writer.hpp"
#include "render/visbuf_renderer.hpp"
#include "scene/scene_store.hpp"
#include "scene/viewport_camera.hpp"
#include "ui/editor_ui.hpp"
#include "ui/scene_control_host.hpp"
#include "ui/ui_renderer.hpp"
#include "ui/ui_context.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace frame::app {

struct SceneAssets {
    JobSystem* workers = nullptr;
    bool silhouetteLod = false;
    std::vector<CanonicalMesh>    canonical;
    std::vector<MeshletizedMesh>  meshlets;
    std::vector<BoundingSphere4f> spheres;
    std::vector<u8>               slotAlive;
    std::vector<u32>              freeSlots; // Sorted descending so back() pops lowest free index

    mutable std::unordered_map<u32, spline_edit::SplineSampleCache> splineRows;
    mutable u64 splineStructure = 0;
    spline_edit::SplineDisplay splineDisplay(const SceneStore& scene, EntityId id, const SplineNodeData& source) const;

    void clear() {
        splineRows.clear();
        canonical.clear();
        meshlets.clear();
        spheres.clear();
        slotAlive.clear();
        freeSlots.clear();
    }

    bool syncAppendedFromCanonical() {
        const bool changed = canonical.size() != meshlets.size();
        if (canonical.size() < meshlets.size()) {
            meshlets.resize(canonical.size());
            spheres.resize(canonical.size());
            slotAlive.resize(canonical.size());
            std::erase_if(freeSlots, [&](u32 idx) { return idx >= canonical.size(); });
        }
        const auto first = static_cast<u32>(meshlets.size());
        if (first < canonical.size()) {
            slotAlive.resize(canonical.size());
            spheres.resize(canonical.size());
            meshlets.resize(canonical.size());
            const u32 count = static_cast<u32>(canonical.size()) - first;
            auto pack = [&](u32 begin, u32 end) {
                for (u32 i = begin; i < end; ++i) packSlot(first + i);
            };
            if (workers) workers->parallelFor(count, 1u, pack);
            else pack(0, count);
        }
        return changed;
    }

    u32 addMesh(CanonicalMesh cm) {
        syncAppendedFromCanonical();
        while (!freeSlots.empty()) {
            const u32 idx = freeSlots.back();
            freeSlots.pop_back();
            if (idx < canonical.size() && idx < slotAlive.size() && slotAlive[idx] == 0u) {
                canonical[idx] = std::move(cm);
                packSlot(idx);
                return idx;
            }
        }
        const u32 idx = static_cast<u32>(canonical.size());
        canonical.push_back(std::move(cm));
        syncAppendedFromCanonical();
        return idx;
    }

    // The caller synchronizes sizes once before workers touch disjoint slots.
    void packSlot(u32 idx) {
        slotAlive[idx] = 1u;
        spheres[idx]   = canonical[idx].sphere;
        meshlets[idx]  = buildMeshlets(canonical[idx], silhouetteLod);
    }

    void rebuildMesh(u32 idx) {
        const auto existing = meshlets.size();
        syncAppendedFromCanonical();
        if (idx < existing && idx < canonical.size()) packSlot(idx);
    }

    u32 collectGarbage(const SceneStore& scene,
                       std::vector<u8>& outRefMask,
                       std::vector<u8>& outLiveMask) {
        syncAppendedFromCanonical();
        const u32 n = static_cast<u32>(canonical.size());
        scene.collectReferencedMeshSlots(n, outRefMask);
        scene.collectLiveMeshSlots(n, outLiveMask);
        u32 reclaimed = 0u;
        for (u32 i = 0; i < n; ++i) {
            if (outRefMask[i] == 0u) {
                if (slotAlive[i] != 0u || !canonical[i].positions.empty() || !meshlets[i].vertices.empty()) {
                    canonical[i] = CanonicalMesh{};
                    meshlets[i]  = MeshletizedMesh{};
                    spheres[i]   = {};
                    slotAlive[i] = 0u;
                    ++reclaimed;
                }
            } else {
                slotAlive[i] = 1u;
                if (outLiveMask[i] != 0u && meshlets[i].vertices.empty() && !canonical[i].positions.empty()) {
                    packSlot(i);
                }
            }
        }
        u32 newSize = n;
        while (newSize > 0u && slotAlive[newSize - 1u] == 0u) {
            --newSize;
        }
        if (newSize < n) {
            canonical.resize(newSize);
            meshlets.resize(newSize);
            spheres.resize(newSize);
            slotAlive.resize(newSize);
            outRefMask.resize(newSize);
            outLiveMask.resize(newSize);
        }
        freeSlots.clear();
        for (u32 idx = newSize; idx > 0u; --idx) {
            if (slotAlive[idx - 1u] == 0u) freeSlots.push_back(idx - 1u);
        }
        return reclaimed;
    }
};

// The authoring cage belongs to the gesture. Only the resident vertex ranges
// are temporary. Never skip another author's edit along with a preview step.
struct SplineDragPreview {
    RmfRibbonDrag drag;
    EntityId source{}, owner{};
    u32 mesh = kInvalidU32;
    u64 revision = 0, structure = 0, transform = 0;
    bool active = false, blocked = false, first = false, submit = false;

    bool hold(SceneStore& scene, const SceneAssets& assets, render::VisBufRenderer& renderer,
              EntityId current, const SplineCageData& before, std::span<const u32> affected,
              std::optional<u64> step, bool allowed, bool& meshesDirty) {
        const auto finish = [&]() {
            if (active) {
                if (!renderer.endSplinePreview(drag, assets.meshlets)) meshesDirty = true;
                scene.markCadDirty();
            }
            *this = {};
            blocked = current.isValid();
            return false;
        };
        if (!current.isValid()) {
            if (active || blocked) return finish();
            return false;
        }
        const u64 next = scene.cadGeneratorRevision();
        if (step && next == *step) step.reset();
        if (blocked || (!active && !step)) return false;
        if (!allowed || meshesDirty || !scene.isAlive(current) || (step && *step + 1 != next)) return finish();
        if (active) {
            if (source != current || !scene.isAlive(owner) || renderer.previewMesh() != mesh ||
                scene.meshIndices()[scene.toDense(owner)] != mesh || structure != scene.structureRevision() ||
                transform != scene.transformRevision() || revision != step.value_or(next)) return finish();
            if (!step) return true;
        } else {
            owner = scene.splinePreviewOwner(current, *step);
            if (!owner.isValid()) return finish();
            source = current;
            structure = scene.structureRevision();
            transform = scene.transformRevision();
            mesh = scene.meshIndices()[scene.toDense(owner)];
            const auto relative = scene.objectRelativeFrame(source, owner);
            if (!relative) return finish();
            const auto layout = scene.resolvedSplineSummary(owner)->layout.lock();
            if (mesh >= assets.canonical.size() || mesh >= assets.meshlets.size() ||
                !drag.begin(before, affected, relative->metres(), scene.splinePatchOptions(owner), assets.canonical[mesh], layout.get()))
                return finish();
        }
        const auto* sd = scene.splineData(source);
        if (!sd || !drag.update(sd->cage)) return finish();
        if (!active) {
            if (!renderer.beginSplinePreview(mesh, drag, assets.meshlets[mesh])) return finish();
            first = active = true;
        }
        revision = next;
        submit = true;
        return true;
    }

    void draw(ID3D12GraphicsCommandList7* cmd, u32 frame, render::VisBufRenderer& renderer,
              render::Dx12SplinePatchGenerator& generator) {
        if (!submit) return;
        renderer.drawSplinePreview(cmd, frame, generator, drag, first);
        submit = first = false;
    }
};

// Detached targets split at an integer pixel. The right and lower tiles
// receive the remainder, including for pointer routing before a wheel tick.
struct ViewportTile {
    u32 x, y, width, height;

    static ViewportTile of(u32 w, u32 h, bool quad, u32 pane) {
        if (!quad) return {0, 0, w, h};
        const u32 hw = std::max(w / 2u, 1u), hh = std::max(h / 2u, 1u);
        const u32 x = pane & 1u ? hw : 0u, y = pane & 2u ? hh : 0u;
        return {x, y, x ? w - x : hw, y ? h - y : hh};
    }
    bool contains(f32 px, f32 py) const {
        return px >= x && py >= y && px < x + width && py < y + height;
    }
    Vec4f rect() const { return {f32(x), f32(y), f32(x + width), f32(y + height)}; }
};

struct ViewportPane {
    ViewportCamera          cam{ViewKind::Perspective};
    render::ViewportTargets targets;
    Vec4f                   rectPx{};
    render::ShadingMode     shadingMode = render::ShadingMode::SolidIsoparms;
};

struct MeshComponentHover {
    bool               valid       = false;
    EntityId           owner       = EntityId::invalid();
    u32                logicalVert = kInvalidU32;
    mesh_edit::EdgeKey edge{};
    u32                triIndex    = kInvalidU32;
    void clear() { *this = {}; }
};

struct SplineControlHover {
    bool                        valid         = false;
    EntityId                    owner         = EntityId::invalid();
    spline_edit::SplinePickKind kind          = spline_edit::SplinePickKind::None;
    u32                         index         = kInvalidU32;
    bool                        handleIsStart = false;
    u32                         patchCellId   = kInvalidU32;
    void clear() { *this = {}; }
};

std::string lowerExtension(const std::filesystem::path& p);
void buildDefaultPrimitiveAssets(SceneAssets& assets);
void populateStressScene(SceneStore& scene,
                         SceneAssets& assets,
                         render::VisBufRenderer& renderer,
                         u32 targetCount,
                         JobSystem& jobs);
void writeBmpRgba(const std::filesystem::path& path, u32 w, u32 h, const std::vector<u8>& rgba);
void offsetDrawList(editor::GizmoDrawList& dl, f32 ox, f32 oy);
u64 computeComponentPivotSelectionSig(mesh_edit::EditMode editMode,
                                      u64 selRev,
                                      EntityId splineOwner,
                                      const spline_edit::SplineSelection& splineSel,
                                      EntityId compOwner,
                                      const mesh_edit::ComponentSelection& compSel);
bool computeEntityTightWorldAabb(const SceneStore& scene,
                                 const SceneAssets& assets,
                                 EntityId rootId,
                                 const ViewportCamera& cam,
                                 u32 paneH,
                                 Vec3d& outLo,
                                 Vec3d& outHi);
void appendProjectedBoundsFlashBox(Vec3d lo,
                                   Vec3d hi,
                                   const ViewportCamera& cam,
                                   Vec4f paneRectPx,
                                   f32 uiScale,
                                   u8 alphaByte,
                                   editor::GizmoDrawList& out);
void appendSelectionBoundsFlashForPane(const SceneStore& scene,
                                       const SceneAssets& assets,
                                       const ViewportCamera& cam,
                                       Vec4f paneRectPx,
                                       f32 uiScale,
                                       u8 alphaByte,
                                       editor::GizmoDrawList& out);
bool computeSelectionOrSceneBoundsD(const SceneStore& scene, Vec3d& outMin, Vec3d& outMax);
bool computeSelectionOrSceneBounds(const SceneStore& scene, Aabb3f& outBox);
void frameSelectionOrScene(const SceneStore& scene, ViewportCamera& cam);
void frameAllPanes(const SceneStore& scene, std::array<ViewportPane, 4>& panes);
bool rayTriangleHitLocalDist(Vec3d ro, Vec3d rd, Vec3d a, Vec3d b, Vec3d c, f64& outT);
bool isLocalPointOccludedByOwnMesh(const CanonicalMesh& cm,
                                   const Mat4d& world,
                                   const Mat4d& invWorld,
                                   const ViewportCamera& cam,
                                   Vec3d localTarget,
                                   u32 skipLogicalVertA,
                                   u32 skipLogicalVertB,
                                   const mesh_edit::LogicalMeshTopology* topo);
MeshComponentHover pickMeshComponentScreen(const SceneStore& scene,
                                           const SceneAssets& assets,
                                           EntityId compOwner,
                                           const mesh_edit::LogicalMeshTopology& topo,
                                           mesh_edit::EditMode editMode,
                                           const ViewportCamera& cam,
                                           u32 paneW,
                                           u32 paneH,
                                           f32 uiScale,
                                           f32 lx,
                                           f32 ly,
                                           bool hasSurfacePick,
                                           const render::PickResultCpu& pk,
                                           bool checkOcclusion);
EntityId pickEdgeOnOrWireMeshEntity(const SceneStore& scene,
                                    const SceneAssets& assets,
                                    const ViewportCamera& cam,
                                    u32 paneW,
                                    u32 paneH,
                                    f32 uiScale,
                                    f32 lx,
                                    f32 ly,
                                    bool edgeOnOnly = false,
                                    ActiveSymmetryOccurrence* outSymOcc = nullptr);
void buildComponentOverlay(const SceneStore& scene,
                           const SceneAssets& assets,
                           EntityId ownerId,
                           const mesh_edit::LogicalMeshTopology& topo,
                           const mesh_edit::ComponentSelection& sel,
                           mesh_edit::EditMode mode,
                           const ViewportCamera& cam,
                           u32 paneW,
                           u32 paneH,
                           f32 uiScale,
                           std::span<const f32> softWeights,
                           editor::GizmoDrawList& out,
                           const MeshComponentHover* hover = nullptr,
                           std::span<const mesh_edit::EdgeKey> toolHighlightEdges = {});
void collectMarqueeVisibleSplines(const SceneStore& scene,
                                  const SceneAssets& assets,
                                  const ViewportCamera& cam,
                                  u32 viewW,
                                  u32 viewH,
                                  f32 rx0,
                                  f32 ry0,
                                  f32 rx1,
                                  f32 ry1,
                                  std::vector<EntityId>& ioHits);
void collectWorldSplineLines(const SceneStore& scene,
                             const SceneAssets& assets,
                             Vec3d gpuOrigin,
                             render::ShadingMode mode,
                             EntityId splineSelOwner,
                             const spline_edit::SplineSelection& splineSel,
                             std::vector<render::WorldLineVertex>& outLines);
void appendSplineAndMotionOverlays(const SceneStore& scene,
                                   const SceneAssets& assets,
                                   EntityId splineSelOwner,
                                   const spline_edit::SplineSelection& splineSel,
                                   mesh_edit::EditMode editMode,
                                   const ViewportCamera& cam,
                                   u32 paneW,
                                   u32 paneH,
                                   f32 uiScale,
                                   editor::GizmoDrawList& out,
                                   const SplineControlHover* spHover = nullptr,
                                   EntityId drawEntity = EntityId::invalid(),
                                   u32 drawLastVert = kInvalidU32,
                                   const Vec3d* drawPendingOutHandle = nullptr);

} // namespace frame::app
