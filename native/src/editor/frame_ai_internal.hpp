#pragma once

#include "editor/command_bus.hpp"
#include "editor/component_selection.hpp"
#include "editor/material_edit.hpp"
#include "editor/uv_edit.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/host_effects.hpp"
#include "editor/plugin_host.hpp"
#include "editor/collab_contract.hpp"
#include "editor/view_state.hpp"
#include "geometry/cage_resolver.hpp"

#include "core/base64.hpp"
#include "core/job_system.hpp"
#include "core/utf8_path.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/primitives.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/retopology.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/spline_generators.hpp"
#include "geometry/uv_tools.hpp"
#include "io/extra_io.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/step_io.hpp"
#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <memory>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <variant>

namespace frame::editor::ai_detail {

constexpr bool occurrenceOwner(EntityKind kind) {
    return kind == EntityKind::Instance || kind == EntityKind::Symmetry || kind == EntityKind::Cloner;
}

std::string objectType(const SceneStore& scene, EntityId id, const hash::FrameValue* plugin);

bool readNativeParameter(const SceneStore& scene, const std::vector<CanonicalMesh>* meshes,
                         EntityId id, std::string_view type, std::string_view key, FrameValue& out);
bool decodeArgumentText(std::string_view src, FrameValue& out);
void normalizeAuthorNumbers(FrameValue& value);
FrameValue authorValue(FrameValue value);
bool exactIndex(const FrameValue& value, i64& out);
bool integerList(const FrameValue& value, std::vector<i64>& out);


std::optional<hash::FrameValue> pluginAuthoring(const SceneStore& scene, EntityId id);

std::optional<size_t> wellFormedUtf16Length(std::string_view text);

bool authorId(std::string_view id);

bool commandKeys(const FrameValue& value, std::initializer_list<std::string_view> allowed);

bool validAuthorValue(const FrameValue& value, std::string& error);


std::string toLowerCopy(std::string_view s);

std::string sha256Hex(const u8* data, size_t len);

std::string canonicalShadingName(u8 mode);

bool parseCanonicalShadingMode(std::string_view raw, u8& outCode, std::string& outName);

const CanonicalMesh* inspectionMesh(SceneStore& scene, std::vector<CanonicalMesh>& meshes, EntityId owner);
u32 countCanonicalLogicalVertices(const CanonicalMesh& cm);
u32 extractCanonicalLogicalMesh(const CanonicalMesh& cm,
                                std::vector<f32>& outPosMm,
                                std::vector<u32>& outIndices,
                                bool& outAllFinite,
                                bool& outIndicesValid);

bool setPlantProperty(plants::PlantParams& p, std::string_view key, const FrameValue& value);

bool resolveMaterialToken(const SceneStore& scene, const std::string& token, u32& outIdx);

// Exact point-to-triangle squared distance (Ericson, Real-Time Collision Detection)
f64 pointTriangleDistSq(Vec3d p, Vec3d a, Vec3d b, Vec3d c, Vec3d& outClosest);

struct ScreenPickResult {
    bool hit = false;
    EntityId ownerId = EntityId::invalid();
    u32 triIndex = kInvalidU32;
    Vec3d worldPos{};
};

struct FrameAiSessionState;

ScreenPickResult pickSceneAtScreenPx(SceneStore& scene,
                                     const std::vector<CanonicalMesh>* meshes,
                                     const FrameAiSessionState& state,
                                     f64 xCss,
                                     f64 yCss,
                                     SplinePick purpose);

struct FrameAiSessionState {
    std::string                              hostAppName    = "Frame Native";
    std::string                              hostEngineName = "DX12 Agility 621 Slang C++23";
    HostEffectContext*                       effects        = nullptr;
    u64                                      componentSelectionRevision = 1u;
    u64                                      viewRevision               = 1u;
    u64                                      timelineRevision           = 1u;
    std::shared_ptr<PluginHost>              ownedPlugins;
    PluginHost*                              plugins = nullptr;
    std::shared_ptr<HostFileRuntime>         fileRuntime;
    // Public IDs are opaque strings. A numeric prefix does not own a file.
    std::unordered_map<std::string, std::vector<u8>> exportHandles;
    std::deque<std::string>                          exportHandleOrder;
    size_t                                           exportHandleBytes = 0;
    u32                                      nextExportHandle = 1;
    static constexpr size_t kMaxExportBytes   = 128u * 1024u * 1024u;
    void clearExportHandles() {
        exportHandles.clear();
        exportHandleOrder.clear();
        exportHandleBytes = 0;
    }
    bool releaseExportHandle(const std::string& id) {
        auto it = exportHandles.find(id);
        if (it == exportHandles.end()) return false;
        exportHandleBytes -= std::min(exportHandleBytes, it->second.capacity());
        exportHandles.erase(it);
        exportHandleOrder.erase(std::remove(exportHandleOrder.begin(), exportHandleOrder.end(), id), exportHandleOrder.end());
        return true;
    }
    bool retainExportHandle(const std::string& id, std::vector<u8>&& data) {
        const size_t sz = data.capacity();
        while (!exportHandleOrder.empty() && exportHandleBytes + sz > kMaxExportBytes) {
            const std::string victim = exportHandleOrder.front();
            exportHandleOrder.pop_front();
            if (auto vit = exportHandles.find(victim); vit != exportHandles.end()) {
                exportHandleBytes -= std::min(exportHandleBytes, vit->second.capacity());
                exportHandles.erase(vit);
            }
        }
        auto [it, inserted] = exportHandles.try_emplace(id, std::move(data));
        if (!inserted) return false;
        exportHandleBytes += sz;
        exportHandleOrder.push_back(id);
        return true;
    }
    bool                                     pendingFileReq   = false;
    std::string                              requestedFilePath;
    bool                                     hostConnected    = false;
    std::string                              hostEndpoint;
    std::string                              collabSessionId;
    u64                                      collabRevision   = 0;
    bool                                     softSelEnabled   = false;
    f64                                      softSelRadius    = 100.0;
    std::string                              softSelFalloff   = "smooth";
    std::string                              selectionMode    = "object";
    std::string                              selectionScope   = "objects";
    std::vector<std::string>                 selectedComponents;
    std::unordered_map<std::string, std::string> meshStorageHints;
    bool                                     curvesVisible    = false;
    std::string                              curvesMode       = "time";
    std::vector<u32>                         curvesAxes;
    bool                                     uvWindowOpen     = false;
    bool                                     renderRunning    = false;
    u32                                      renderSamples    = 64;
    view::ViewWindowRegistry                 windowRegistry{};
    std::array<ViewportCamera, 4>            viewCams{
        ViewportCamera{ViewKind::Perspective},
        ViewportCamera{ViewKind::Top},
        ViewportCamera{ViewKind::Right},
        ViewportCamera{ViewKind::Front}
    };
    ViewportCamera                           activeViewCam{ViewKind::Perspective};
    u32                                      activeViewIndex  = 0u;
    bool                                     activeViewSingle = true;
    std::array<std::string, 4>               viewShadings     = {"solid-isoparms", "isoparms", "isoparms", "isoparms"};
    u32                                      activeViewW      = 1440u;
    u32                                      activeViewH      = 860u;
    bool                                     pivotEdit        = false;
    std::string                              coordSpace       = "world";
    bool                                     snapEnabled      = false;
    bool                                     quantizeEnabled  = false;
    bool                                     uvProjection     = false;
    HostViewportAccessor                     viewport;
    const ViewportCamera* perspective() const {
        return viewport.mainPerspective ? viewport.mainPerspective : &viewCams[0];
    }

    // Canonical Frame Collaboration state (backed by portable collab::CollabStore)
    std::string                                     collabDocId;
    std::string                                     collabDocEpoch;
    u64                                             collabObservedDocGen = 0u;
    struct Actor { const std::string& sessionId; const std::string& requestId; };
    const Actor*                                    collabActor = nullptr;
    collab::CollabStore                             collabStore;
    std::unordered_map<std::string, std::shared_ptr<reply::Data>> collabPayloads;
    std::optional<collab::DocumentStamp>            hostDocStampOverride;
    std::optional<i64>                              hostNowMsOverride;
    std::optional<hash::FrameValue>                 hostImportReport;
    bool                                            hasHostImportReport = false;
    std::unordered_set<Guid128, Guid128Hash>        hostAmbiguousGuids;
    std::unordered_map<Guid128, std::vector<std::string>, Guid128Hash> hostExtraAuthorAllocated;
    u64                                             fieldCasGeneration = 0;
    u64                                             fieldObservedReplayRev = 0;
    std::array<u64, 14>                             fieldObservedRevisions{};
    // The legacy numeric-only CAS form has no epoch. Its global runtime token
    // therefore survives document replacement and never rewinds or wraps.
    u64                                             typedFieldCasGeneration = 0;
    bool                                            typedFieldCasExhausted = false;
};


inline std::optional<u32> splineCellIndex(std::string_view token) {
    if (!token.starts_with("cell:")) return {};
    u32 cell = 0;
    const auto* end = token.data() + token.size();
    const auto [ptr, ec] = std::from_chars(token.data() + 5, end, cell);
    if (ec != std::errc{} || ptr != end) return {};
    return cell;
}

inline void refreshTransforms(SceneStore& scene, const FrameAiSessionState& state) {
    if (!scene.hasDirtyTransforms()) return;
    if (state.viewport.evaluateHierarchy) {
        state.viewport.evaluateHierarchy();
    } else {
        JobSystem jobs(1);
        scene.evaluateHierarchy(jobs);
    }
}

struct ActivePane {
    ViewportCamera camera;
    u32 width, height;
};

inline ActivePane activePane(const FrameAiSessionState& state) {
    ActivePane v{state.activeViewCam, state.activeViewW, state.activeViewH};
    if (state.viewport.getActive) state.viewport.getActive(v.camera, v.width, v.height);
    else if (!state.activeViewSingle) {
        v.width /= 2u;
        v.height /= 2u;
    }
    v.width = std::max(v.width, 1u);
    v.height = std::max(v.height, 1u);
    return v;
}

struct CompSelSnap {
    std::vector<Guid128>     owners;
    std::string              mode;
    std::vector<std::string> components;
};

inline std::string getLiveSelectionMode(const std::shared_ptr<FrameAiSessionState>& state) {
    if (state && state->viewport.getEditMode) return state->viewport.getEditMode();
    return state ? state->selectionMode : std::string("object");
}

inline void setLiveSelectionMode(const std::shared_ptr<FrameAiSessionState>& state, const std::string& mode) {
    if (!state) return;
    if (state->selectionMode != mode) {
        state->selectionMode = mode;
        ++state->componentSelectionRevision;
    }
    if (state->viewport.setEditMode) state->viewport.setEditMode(mode);
}

inline void syncLiveComponentSelection(const SceneStore& scene, const std::shared_ptr<FrameAiSessionState>& state) {
    if (!state) return;
    ++state->componentSelectionRevision;
    const std::string liveMode = getLiveSelectionMode(state);
    if (state->viewport.syncComponentSelection) {
        state->viewport.syncComponentSelection(scene.selectedEntity(), liveMode, state->selectedComponents);
    }
    if (state->effects) {
        const EntityId primary = scene.selectedEntity();
        const std::string primaryHex = (primary.isValid() && scene.isAlive(primary))
            ? scene.guids()[scene.toDense(primary)].toHex() : std::string{};
        state->effects->emitPostEffect(HostEffectKind::ViewportSyncSelection, reply::record({
            {"primary", primaryHex},
            {"mode", liveMode},
            {"scope", state->selectionScope},
            {"components", reply::list(state->selectedComponents)},
            {"softEnabled", state->softSelEnabled},
            {"softRadiusMm", state->softSelRadius}
        }));
    }
}

inline void pullLiveComponentSelection(const SceneStore& scene, const std::shared_ptr<FrameAiSessionState>& state) {
    if (!state || !state->viewport.readComponentSelection) return;
    const std::string liveMode = getLiveSelectionMode(state);
    const EntityId sel = scene.selectedEntity();
    if (liveMode == "object" || !sel.isValid() || !scene.isAlive(sel)) {
        state->selectedComponents.clear();
        state->selectionScope = "objects";
        return;
    }
    std::vector<std::string> live;
    if (state->viewport.readComponentSelection(sel, liveMode, live)) {
        state->selectedComponents = std::move(live);
        if (!state->selectedComponents.empty()) state->selectionScope = "components";
    }
}

inline void syncLiveSoftSelection(const std::shared_ptr<FrameAiSessionState>& state) {
    if (!state) return;
    ++state->componentSelectionRevision;
    if (state->viewport.setSoftSelection) {
        state->viewport.setSoftSelection(state->softSelEnabled, state->softSelRadius);
    }
    if (state->effects) {
        state->effects->emitPostEffect(HostEffectKind::ViewportSyncSelection, reply::record({
            {"softEnabled", state->softSelEnabled},
            {"softRadiusMm", state->softSelRadius}
        }));
    }
}

struct BuiltSplineTopo {
    std::vector<std::string>      ownedVIds;
    std::vector<std::string>      ownedSIds;
    std::vector<std::string_view> vIds;
    std::vector<std::string_view> sIds;
    std::vector<u32>              segA;
    std::vector<u32>              segB;
    std::vector<u32>              freeHandleVerts;
    std::vector<u32>              cellEdgeOffsets;
    std::vector<u32>              cellEdges;
    u32                           cellCount = 0;

    comp_sel::SplineCageTopologyView view() const noexcept {
        comp_sel::SplineCageTopologyView v{};
        v.vertexIds       = vIds;
        v.segmentIds      = sIds;
        v.segA            = segA;
        v.segB            = segB;
        v.freeHandleVerts = freeHandleVerts;
        v.cellCount       = cellCount;
        v.cellEdgeOffsets = cellEdgeOffsets;
        v.cellEdges       = cellEdges;
        return v;
    }

    static bool build(const SplineCageData& cage, bool withCells, BuiltSplineTopo& out) {
        out = {};
        const u32 vc = static_cast<u32>(cage.vertices.size());
        const u32 sc = static_cast<u32>(cage.segments.size());
        out.ownedVIds.reserve(vc);
        out.vIds.reserve(vc);
        for (u32 i = 0; i < vc; ++i) {
            out.ownedVIds.push_back(cage.vertices[i].id.empty() ? ("v" + std::to_string(i)) : cage.vertices[i].id);
        }
        for (const auto& s : out.ownedVIds) out.vIds.emplace_back(s);

        out.ownedSIds.reserve(sc);
        out.sIds.reserve(sc);
        out.segA.reserve(sc);
        out.segB.reserve(sc);
        for (u32 i = 0; i < sc; ++i) {
            out.ownedSIds.push_back(cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : cage.segments[i].id);
            out.segA.push_back(cage.segments[i].a);
            out.segB.push_back(cage.segments[i].b);
        }
        for (const auto& s : out.ownedSIds) out.sIds.emplace_back(s);

        out.freeHandleVerts.reserve(cage.freeHandles.size());
        for (const auto& fh : cage.freeHandles) {
            if (fh.vertex < vc) out.freeHandleVerts.push_back(fh.vertex);
        }

        if (withCells) {
            cage_resolver::ResolveOptions options{};
            options.tolerance *= 0.001;
            cage_resolver::ResolveResult resolved;
            if (!cage_resolver::resolveCage(cage, options, resolved, nullptr)) return false;
            out.cellCount = static_cast<u32>(resolved.fills.size());
            out.cellEdgeOffsets.reserve(static_cast<size_t>(out.cellCount) + 1u);
            out.cellEdgeOffsets.push_back(0u);
            for (const auto& fill : resolved.fills) {
                for (const auto& loop : fill.loops) {
                    for (const auto& ref : loop) {
                        if (ref.edge < sc) out.cellEdges.push_back(ref.edge);
                    }
                }
                out.cellEdgeOffsets.push_back(static_cast<u32>(out.cellEdges.size()));
            }
        }
        return true;
    }
};

inline void applyLiveModeSwitch(SceneStore& scene,
                                const std::vector<CanonicalMesh>* meshes,
                                const std::shared_ptr<FrameAiSessionState>& state,
                                comp_sel::Mode nextMode) {
    if (!state) return;
    comp_sel::Mode prevMode = comp_sel::Mode::Object;
    comp_sel::parseMode(getLiveSelectionMode(state), prevMode);

    const auto selIds = scene.selectedEntities();
    const EntityId sole = (selIds.size() == 1u && scene.isAlive(selIds[0])) ? selIds[0] : EntityId::invalid();
    comp_sel::TargetKind kind = comp_sel::TargetKind::None;
    const SplineNodeData* sd = nullptr;
    if (sole.isValid()) {
        const EntityKind ek = scene.kinds()[scene.toDense(sole)];
        if (ek == EntityKind::Spline || ek == EntityKind::SplinePatch) {
            const SplineNodeData* own = scene.splineData(sole);
            if (own && !own->cage.vertices.empty()) { sd = own; }
            else if (ek == EntityKind::SplinePatch) {
                u32 cnt = 0;
                for (EntityId ch : scene.childrenOf(sole)) {
                    if (!scene.isAlive(ch)) continue;
                    const EntityKind ck = scene.kinds()[scene.toDense(ch)];
                    if (ck == EntityKind::Spline || ck == EntityKind::ParamSpline || ck == EntityKind::Instance) {
                        ++cnt;
                        if (const SplineNodeData* csd = scene.splineData(ch); csd && !csd->cage.vertices.empty()) {
                            sd = csd;
                        }
                    }
                }
                if (cnt != 1u) { sd = nullptr; }
            }
            if (sd) kind = (ek == EntityKind::SplinePatch) ? comp_sel::TargetKind::SplinePatch : comp_sel::TargetKind::Spline;
        } else if (ek == EntityKind::Mesh) {
            kind = comp_sel::TargetKind::Mesh;
        }
    }

    comp_sel::ModeSwitchInput in{};
    in.prevMode     = prevMode;
    in.nextMode     = nextMode;
    in.prevScope    = (state->selectionScope == "components") ? comp_sel::Scope::Components : comp_sel::Scope::Objects;
    in.targetKind   = kind;
    in.hasOwner     = sole.isValid();
    in.hasMeshBits  = (kind == comp_sel::TargetKind::Mesh && !state->selectedComponents.empty());
    in.hasSplineSel = ((kind == comp_sel::TargetKind::Spline || kind == comp_sel::TargetKind::SplinePatch) && !state->selectedComponents.empty());

    const comp_sel::ModeSwitchPlan plan = comp_sel::planModeSwitch(in);
    if (plan.convertSplineEdgeToVerts && sd) {
        BuiltSplineTopo bt;
        BuiltSplineTopo::build(sd->cage, false, bt);
        std::unordered_map<std::string_view, u32> sMap;
        for (u32 i = 0; i < static_cast<u32>(bt.sIds.size()); ++i) sMap.emplace(bt.sIds[i], i);
        std::vector<u32> selSegs;
        for (const auto& tok : state->selectedComponents) {
            if (auto it = sMap.find(tok); it != sMap.end()) selSegs.push_back(it->second);
        }
        std::vector<u32> verts;
        comp_sel::convertSplineSegmentsToVertices(selSegs, bt.segA, bt.segB, static_cast<u32>(bt.vIds.size()), verts);
        state->selectedComponents.clear();
        state->selectedComponents.reserve(verts.size());
        for (u32 vi : verts) state->selectedComponents.push_back(bt.ownedVIds[vi]);
    } else if (plan.convertMeshEdgeToVerts && sole.isValid()) {
        const u32 mi = scene.meshIndices()[scene.toDense(sole)];
        u32 nVerts = 0u;
        bool hasMesh = false;
        if (meshes && mi < meshes->size()) {
            nVerts = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]).logicalVertexCount();
            hasMesh = true;
        } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(mi, meta)) {
            nVerts = meta.vertexCount;
            hasMesh = true;
        }
        if (hasMesh) {
            std::vector<comp_sel::EdgePair> pairs;
            for (const auto& tok : state->selectedComponents) {
                comp_sel::EdgePair ep{};
                if (comp_sel::parseMeshEdgeKey(tok, nVerts, ep)) pairs.push_back(ep);
            }
            std::vector<u32> verts;
            comp_sel::convertEdgePairsToVertices(pairs, verts);
            state->selectedComponents.clear();
            state->selectedComponents.reserve(verts.size());
            for (u32 vi : verts) state->selectedComponents.push_back(std::to_string(vi));
        } else {
            state->selectedComponents.clear();
        }
    } else if (plan.clearMeshSelection && plan.clearSplineSelection) {
        state->selectedComponents.clear();
    } else if ((kind == comp_sel::TargetKind::Mesh && plan.clearMeshSelection) ||
               ((kind == comp_sel::TargetKind::Spline || kind == comp_sel::TargetKind::SplinePatch) && plan.clearSplineSelection)) {
        state->selectedComponents.clear();
    }

    state->selectionScope = (plan.nextScope == comp_sel::Scope::Components) ? "components" : "objects";
    setLiveSelectionMode(state, std::string(comp_sel::modeName(plan.nextMode)));
    syncLiveComponentSelection(scene, state);
}

inline const std::string* lookupMeshStorageHint(const FrameAiSessionState* state, const std::string& guidHex) {
    if (!state) return nullptr;
    auto it = state->meshStorageHints.find(guidHex);
    return it != state->meshStorageHints.end() ? &it->second : nullptr;
}

inline auto makeResolveEditableSpline(SceneStore& scene) {
    return [&scene](EntityId id) -> std::pair<EntityId, const SplineNodeData*> {
        if (!id.isValid() || !scene.isAlive(id)) return {EntityId::invalid(), nullptr};
        const SplineNodeData* own = scene.splineData(id);
        if (own && !own->cage.vertices.empty()) return {id, own};
        const u32 sl = scene.toDense(id);
        if (scene.kinds()[sl] == EntityKind::SplinePatch) {
            EntityId singleChild = EntityId::invalid();
            const SplineNodeData* singleSd = nullptr;
            u32 splineSrcCount = 0u;
            for (EntityId ch : scene.childrenOf(id)) {
                if (!scene.isAlive(ch)) continue;
                const EntityKind ck = scene.kinds()[scene.toDense(ch)];
                if (ck == EntityKind::Spline || ck == EntityKind::ParamSpline || ck == EntityKind::Instance) {
                    ++splineSrcCount;
                    if (const SplineNodeData* csd = scene.splineData(ch); csd && !csd->cage.vertices.empty()) {
                        singleChild = ch;
                        singleSd = csd;
                    }
                }
            }
            if (splineSrcCount == 1u && singleSd != nullptr) {
                return {singleChild, singleSd};
            }
            return {EntityId::invalid(), nullptr};
        }
        return own ? std::pair<EntityId, const SplineNodeData*>{id, own}
                   : std::pair<EntityId, const SplineNodeData*>{EntityId::invalid(), nullptr};
    };
}

inline auto makeReadDouble() {
    return [](const CommandArgs& args, const std::string& key, f64 def) -> f64 {
        auto it = args.find(key);
        if (it == args.end()) return def;
        if (const auto* d = std::get_if<f64>(&it->second)) return *d;
        if (const auto* i = std::get_if<i64>(&it->second)) return static_cast<f64>(*i);
        if (const auto* u = std::get_if<u32>(&it->second)) return static_cast<f64>(*u);
        return def;
    };
}

inline auto makeResolveEntity(SceneStore& scene) {
    return [&scene](const CommandArgs& args, const std::string& key = "id") -> EntityId {
        if (const auto* e = CommandBus::getArg<EntityId>(args, key)) return *e;
        return scene.selectedEntity();
    };
}

inline auto makeCaptureCompSel(SceneStore& scene, const std::shared_ptr<FrameAiSessionState>& state) {
    return [&scene, state]() -> CompSelSnap {
        CompSelSnap s{};
        for (EntityId eid : scene.selectedEntities()) {
            if (eid.isValid() && scene.isAlive(eid)) s.owners.push_back(scene.guids()[scene.toDense(eid)]);
        }
        s.mode = getLiveSelectionMode(state);
        s.components = state->selectedComponents;
        return s;
    };
}

inline auto makeRestoreCompSel(SceneStore& scene, const std::shared_ptr<FrameAiSessionState>& state) {
    const SceneStore* origScene = &scene;
    return [origScene, state](SceneStore& self, const CompSelSnap& s) {
        std::vector<EntityId> ids;
        ids.reserve(s.owners.size());
        for (const Guid128& og : s.owners) {
            const EntityId eid = self.findByGuid(og);
            if (eid.isValid() && self.isAlive(eid)) ids.push_back(eid);
        }
        self.setSelection(ids);
        if (&self == origScene && state) {
            setLiveSelectionMode(state, s.mode);
            state->selectedComponents = s.components;
            state->selectionScope = (s.mode != "object" && !s.components.empty()) ? "components" : "objects";
            syncLiveComponentSelection(self, state);
        }
    };
}

inline auto makeCanonicalMeshBytes() {
    return [](const CanonicalMesh& m) -> u64 {
        return sizeof(CanonicalMesh) + canonicalMeshHeapBytes(m);
    };
}

inline auto makeCommitMeshUndo(SceneStore& scene, std::vector<CanonicalMesh>* meshes, const std::shared_ptr<FrameAiSessionState>& state) {
    auto restoreCompSel = makeRestoreCompSel(scene, state);
    auto canonicalMeshBytes = makeCanonicalMeshBytes();
    return [&scene, meshes, restoreCompSel, canonicalMeshBytes](EntityId id,
                                                                               u32 mi,
                                                                               CanonicalMesh before,
                                                                               const std::string& label,
                                                                               std::optional<CompSelSnap> beforeSel = std::nullopt,
                                                                               std::optional<CompSelSnap> afterSel = std::nullopt,
                                                                               std::optional<std::vector<MaterialFaceTag>> beforeMatTags = std::nullopt,
                                                                               bool beforeHadMesh = true,
                                                                               u32 beforeMeshIdx = kInvalidU32,
                                                                               std::optional<MorphTag> beforeMorph = std::nullopt,
                                                                               std::shared_ptr<CanonicalMesh> beforeQuad = {}) {
        if (!meshes || mi >= meshes->size()) return;
        const u32 undoMeshIdx = (beforeMeshIdx != kInvalidU32) ? beforeMeshIdx : mi;
        // Quad Patch history holds the authored meshes, never a second
        // copy of their tessellations, cages or acceleration structures.
        auto afterQuad = beforeQuad ? scene.quadPatchTag(id)->sourceBackup : nullptr;
        CanonicalMesh after = afterQuad ? CanonicalMesh{} : (*meshes)[mi];
        auto matTagsBytes = [](const std::vector<MaterialFaceTag>& tags) -> u64 {
            u64 b = static_cast<u64>(tags.capacity()) * sizeof(MaterialFaceTag);
            for (const auto& t : tags) {
                b += static_cast<u64>(t.faceIndices.capacity()) * sizeof(u32) +
                     static_cast<u64>(t.cellIndices.capacity()) * sizeof(u32);
            }
            return b;
        };
        const bool hasMatTags = beforeMatTags.has_value();
        std::vector<MaterialFaceTag> bTags, aTags;
        if (hasMatTags) {
            bTags = std::move(*beforeMatTags);
            if (const auto* cur = scene.materialTags(id)) aTags = *cur;
        }
        const bool hasMorph = beforeMorph.has_value();
        MorphTag bMorph{};
        std::optional<MorphTag> aMorph;
        if (hasMorph) {
            bMorph = std::move(*beforeMorph);
            if (const auto* curM = scene.morphTag(id)) aMorph = *curM;
        }
        HistoryEntry he{};
        he.label = label;
        HistoryCustomOp op{};
        op.approxBytes = canonicalMeshBytes(beforeQuad ? *beforeQuad : before) +
                         canonicalMeshBytes(afterQuad ? *afterQuad : after) +
                         (hasMatTags ? (matTagsBytes(bTags) + matTagsBytes(aTags)) : 0ull) +
                         (hasMorph ? (sizeof(MorphTag) * (aMorph ? 2u : 1u) + morphTagHeapBytes(bMorph) +
                                      (aMorph ? morphTagHeapBytes(*aMorph) : 0ull)) : 0ull) + 256u;
        op.meshLeases.push_back(mi);
        if (beforeHadMesh && undoMeshIdx != mi && undoMeshIdx < meshes->size()) op.meshLeases.push_back(undoMeshIdx);
        const Guid128 g = scene.isAlive(id) ? scene.guids()[scene.toDense(id)] : Guid128{};
        op.sceneUndoFn = [meshes, restoreCompSel, mi, undoMeshIdx, beforeHadMesh, g, b = std::move(before),
                          bSel = std::move(beforeSel), hasMatTags, bt = std::move(bTags),
                          hasMorph, bm = std::move(bMorph), quad = std::move(beforeQuad)](SceneStore& self) {
            const EntityId eid = self.findByGuid(g);
            if (beforeHadMesh) {
                if (!quad && undoMeshIdx == mi && mi < meshes->size()) {
                    (*meshes)[mi] = b;
                }
                if (eid.isValid() && self.isAlive(eid) && undoMeshIdx < meshes->size()) {
                    self.setMeshIndex(eid, undoMeshIdx, (*meshes)[undoMeshIdx].sphere);
                    if (quad) self.ensureQuadPatchTag(eid).resetSource(quad);
                    if (hasMatTags) self.setMaterialTags(eid, bt);
                    if (hasMorph) { self.ensureMorphTag(eid) = bm; self.markCadDirty(); }
                }
            } else if (eid.isValid() && self.isAlive(eid)) {
                self.setMeshIndex(eid, kInvalidU32, BoundingSphere4f{});
                if (hasMatTags) self.setMaterialTags(eid, bt);
                if (hasMorph) { self.ensureMorphTag(eid) = bm; self.markCadDirty(); }
            }
            if (bSel) restoreCompSel(self, *bSel);
        };
        op.sceneRedoFn = [meshes, restoreCompSel, mi, g, a = std::move(after),
                          aSel = std::move(afterSel), hasMatTags, at = std::move(aTags),
                          hasMorph, am = std::move(aMorph), quad = std::move(afterQuad)](SceneStore& self) {
            if (mi < meshes->size()) {
                if (!quad) (*meshes)[mi] = a;
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid() && self.isAlive(eid)) {
                    self.setMeshIndex(eid, mi, (*meshes)[mi].sphere);
                    if (quad) self.ensureQuadPatchTag(eid).resetSource(quad);
                    if (hasMatTags) self.setMaterialTags(eid, at);
                    if (hasMorph) {
                        if (am) self.ensureMorphTag(eid) = *am;
                        else self.removeMorphTag(eid);
                        self.markCadDirty();
                    }
                }
            }
            if (aSel) restoreCompSel(self, *aSel);
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
    };
}

inline bool isMeshSlotShared(const SceneStore& scene, EntityId id, u32 mi) {
    return scene.isMeshSlotShared(id, mi, false);
}

inline u32 assignDesktopMeshSlot(SceneStore& scene, std::vector<CanonicalMesh>& mv, EntityId id, CanonicalMesh cm) {
    const u32 slot = scene.toDense(id);
    u32 mi = scene.meshIndices()[slot];
    const bool shared = (mi < mv.size()) && scene.isMeshSlotShared(id, mi, false);
    if (mi < mv.size() && !shared) {
        mv[mi] = std::move(cm);
        scene.setMeshIndex(id, mi, mv[mi].sphere);
        return mi;
    }
    mi = static_cast<u32>(mv.size());
    const BoundingSphere4f sph = cm.sphere;
    mv.push_back(std::move(cm));
    scene.setMeshIndex(id, mi, sph);
    return mi;
}

inline hash::FrameValue commandArgsToFrameValue(const SceneStore& scene, const CommandArgs& args) {
    hash::FrameValue out = hash::FrameValue::makeObject();
    out.objectVal.reserve(args.size());
    for (const auto& [k, v] : args) {
        if (std::holds_alternative<std::monostate>(v)) {
            out.set(k, hash::FrameValue::makeNull());
        } else if (const auto* b = std::get_if<bool>(&v)) {
            out.set(k, hash::FrameValue::makeBool(*b));
        } else if (const auto* i = std::get_if<i64>(&v)) {
            out.set(k, hash::FrameValue::makeNumber(static_cast<f64>(*i)));
        } else if (const auto* u = std::get_if<u32>(&v)) {
            out.set(k, hash::FrameValue::makeNumber(static_cast<f64>(*u)));
        } else if (const auto* d = std::get_if<f64>(&v)) {
            out.set(k, hash::FrameValue::makeNumber(*d));
        } else if (const auto* s = std::get_if<std::string>(&v)) {
            out.set(k, hash::FrameValue::makeString(*s));
        } else if (const auto* vec = std::get_if<Vec3d>(&v)) {
            out.set(k, reply::numbers(vec->x, vec->y, vec->z));
        } else if (const auto* eid = std::get_if<EntityId>(&v)) {
            if (eid->isValid() && scene.isAlive(*eid)) {
                out.set(k, hash::FrameValue::makeString(scene.guids()[scene.toDense(*eid)].toHex()));
            } else {
                out.set(k, hash::FrameValue::makeString(""));
            }
        } else if (const auto* el = std::get_if<std::vector<EntityId>>(&v)) {
            auto arr = reply::array(el->size());
            for (EntityId id : *el) {
                if (id.isValid() && scene.isAlive(id)) reply::item(arr, scene.guids()[scene.toDense(id)].toHex());
            }
            out.set(k, std::move(arr));
        } else if (const auto* dv = std::get_if<std::vector<f64>>(&v)) {
            auto arr = reply::array(dv->size());
            for (f64 x : *dv) reply::item(arr, hash::FrameValue::makeNumber(x));
            out.set(k, std::move(arr));
        } else if (const auto* mat = std::get_if<Mat4d>(&v)) {
            auto arr = reply::array(16u);
            for (size_t j = 0u; j < 16u; ++j) reply::item(arr, hash::FrameValue::makeNumber(mat->m[j]));
            out.set(k, std::move(arr));
        } else if (const auto* cv = std::get_if<CommandValue>(&v)) {
            out.set(k, cv->get());
        } else if (const auto* da = std::get_if<DeclaredArguments>(&v)) {
            if (da->raw) out.set(k, *da->raw);
            else out.set(k, hash::FrameValue::makeObject());
        }
    }
    return out;
}

inline CommandResult suspendForHostEffect(FrameAiSessionState& state,
                                          HostEffectKind kind,
                                          hash::FrameValue params,
                                          std::vector<u8> blob = {}) {
    auto* fx = state.effects;
    if (!fx) return {false, "Host runtime unavailable", EntityId::invalid(), "UNAVAILABLE"};
    const u32 slot = fx->nextRequestSlot();
    if (const auto* rep = fx->replyFor(slot)) {
        if (!rep->ok) {
            return {false, rep->errorMessage.empty() ? "Host runtime request failed" : rep->errorMessage,
                    EntityId::invalid(), staticErrorCode(rep->errorCode)};
        }
        return CommandResult::data(rep->data);
    }
    fx->queueRequest(slot, kind, std::move(params), std::move(blob));
    return CommandResult::suspendForHostEffects();
}

inline CommandResult suspendHostCommand(FrameAiSessionState& state,
                                        const SceneStore& scene,
                                        HostEffectKind kind,
                                        std::string_view op,
                                        const CommandArgs& args) {
    return suspendForHostEffect(state, kind,
        reply::record({{"op", op}, {"args", commandArgsToFrameValue(scene, args)}}));
}

void bindSplineReply(CommandResult& result, std::string_view name,
                     std::shared_ptr<const SplineCageData> cage, bool editable);

inline std::string collabPayloadKey(std::string_view sid, std::string_view reqId) {
    std::string k;
    k.reserve(sid.size() + 1u + reqId.size());
    k.append(sid);
    k.push_back('\0');
    k.append(reqId);
    return k;
}

inline FrameValue collabFailureValue(const collab::FailureInfo& e) {
    auto out = reply::record({{"code", e.code}, {"message", e.message}});
    if (e.completed) reply::field(out, "completed", true);
    return out;
}

inline CommandResult formatCollabReceipt(const collab::RequestRecord& r,
                                         const std::string& sid,
                                         const std::string& reqId,
                                         const std::shared_ptr<reply::Data>& payload,
                                         bool include,
                                         bool forceResultAvailable = false) {
    const char* stateStr = r.state == collab::RequestState::Pending ? "pending"
                         : r.state == collab::RequestState::Failed  ? "failed"
                         : "complete";
    const bool avail = forceResultAvailable || r.resultAvailable;
    auto out = CommandResult::fields({{"session", sid}, {"requestId", reqId}, {"name", r.name},
        {"document", r.documentId}, {"finalDocument", r.finalDocumentId.empty() ? r.documentId : r.finalDocumentId},
        {"state", stateStr},
        {"startedAt", r.startedAtMs}, {"finishedAt", r.finishedAtMs},
        {"resultAvailable", avail}});
    if (r.error) {
        auto errObj = collabFailureValue(*r.error);
        if (r.error->completed && include && avail && payload) {
            reply::field(errObj, "receipt", payload->root);
        }
        reply::field(out.value->root, "error", std::move(errObj));
    } else if (include && avail && payload) {
        out.value->attach("result", payload);
    }
    return out;
}

void registerCoreAppAndCatalogue(CommandBus& bus, SceneStore& scene,
                                 const std::shared_ptr<FrameAiSessionState>& state = nullptr);
void registerCoreDocumentation(CommandBus& bus, SceneStore& scene,
                               const std::shared_ptr<FrameAiSessionState>& state = nullptr);
void registerCorePluginsReadOnly(CommandBus& bus, const std::shared_ptr<FrameAiSessionState>& state);

void registerEditing(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

CommandResult includeMaterialWarnings(CommandResult result, std::vector<MaterialDiagnosticWarning> warnings,
                                      const CommandArgs& args, bool always = false);

void registerMaterialsAndPhysics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

void registerAnimationAndUv(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

void registerViewAndDiagnostics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

void registerCollaborationAndData(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

} // namespace frame::editor::ai_detail
