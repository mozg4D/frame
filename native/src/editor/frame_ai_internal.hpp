#pragma once

#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/plugin_host.hpp"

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
#include "io/file_instance.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/player_overlay.hpp"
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
#include <fstream>
#include <initializer_list>
#include <limits>
#include <memory>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor::ai_detail {

std::string jsonEscapeStr(std::string_view s);

struct MiniJson {
    enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
    bool bVal = false;
    f64  nVal = 0.0;
    std::string sVal;
    std::string raw;
    std::vector<MiniJson> arr;
    std::vector<std::pair<std::string, MiniJson>> obj;
    const MiniJson* get(std::string_view k) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [key, val] : obj) if (key == k) return &val;
        return nullptr;
    }
};
bool parseMiniJsonValue(std::string_view src, MiniJson& out);

enum class JsonNumbers { Double, Author };
hash::FrameValue jsonFrameValue(const MiniJson& value, JsonNumbers numbers = JsonNumbers::Double);

std::optional<std::string> frameValueJson(const hash::FrameValue& value);

std::optional<hash::FrameValue> pluginAuthoring(const SceneStore& scene, EntityId id);

std::optional<size_t> wellFormedUtf16Length(std::string_view text);

bool authorId(std::string_view id);

bool jsonKeys(const MiniJson& value, std::initializer_list<std::string_view> allowed);

bool validAuthorJson(const MiniJson& value, std::string& error);


std::string toLowerCopy(std::string_view s);

// Lightweight WASM-clean JSON DOM parser for strict validation & canonical signatures
struct SimpleJson {
    enum class K : u8 { Null, Bool, Num, Str, Arr, Obj };
    K k = K::Null;
    bool b = false;
    f64  n = 0.0;
    std::string s;
    std::vector<SimpleJson> a;
    std::vector<std::pair<std::string, SimpleJson>> o;

    const SimpleJson* find(std::string_view key) const {
        if (k != K::Obj) return nullptr;
        for (const auto& kv : o) if (kv.first == key) return &kv.second;
        return nullptr;
    }
    bool asExactInt(i64& out) const {
        if (k != K::Num || !std::isfinite(n)) return false;
        const f64 r = std::round(n);
        if (std::abs(n - r) > 1e-9 || r < -9e15 || r > 9e15) return false;
        out = static_cast<i64>(r);
        return true;
    }
};

bool parseSimpleJson(std::string_view src, SimpleJson& outRoot);

// Canonical key-sorted JSON serializer for semantic idempotency signatures (P03, WASM-clean)
std::string canonicalizeJsonText(std::string_view src);

std::string sha256Hex(const u8* data, size_t len);

bool decodeBase64Any(std::string_view input, std::vector<u8>& outBytes);

std::string canonicalShadingName(u8 mode);

bool parseCanonicalShadingMode(std::string_view raw, u8& outCode, std::string& outName);

u32 countCanonicalLogicalVertices(const CanonicalMesh& cm);
u32 extractCanonicalLogicalMesh(const CanonicalMesh& cm,
                                std::vector<f32>& outPosMm,
                                std::vector<u32>& outIndices,
                                bool& outAllFinite,
                                bool& outIndicesValid);

bool extractTopLevelJsonKeys(std::string_view json, std::vector<std::string>& outKeys);

bool validateCanonicalParamsKeys(std::string_view typeName, std::string_view pj, std::string& outErr);

std::vector<f64> parseFlatNumbers(std::string_view text);

std::vector<std::string> parseJsonStringList(std::string_view json);

bool extractJsonNumberField(std::string_view json, std::string_view key, f64& outVal);

bool extractJsonStringField(std::string_view json, std::string_view key, std::string& outVal);

bool extractJsonBoolField(std::string_view json, std::string_view key, bool& outVal);

bool resolveMaterialToken(const SceneStore& scene, const std::string& token, u32& outIdx);

// Exact point-to-triangle squared distance (Ericson, Real-Time Collision Detection)
f64 pointTriangleDistSq(Vec3d p, Vec3d a, Vec3d b, Vec3d c, Vec3d& outClosest);

struct ScreenPickResult {
    bool     hit        = false;
    bool     isSpline   = false;
    EntityId ownerId    = EntityId::invalid();
    EntityId sourceId   = EntityId::invalid();
    u32      meshIndex  = kInvalidU32;
    u32      triIndex   = kInvalidU32;
    u32      splineVert = kInvalidU32;
    u32      splineSeg  = kInvalidU32;
    Vec3d    worldPos{};
    Vec3d    localPos{};
};

struct FrameAiSessionState;

ScreenPickResult pickSceneAtScreenPx(SceneStore& scene,
                                     const std::vector<CanonicalMesh>* meshes,
                                     const FrameAiSessionState& state,
                                     f64 xCss,
                                     f64 yCss,
                                     bool includeSplines = true);

struct CollabRequestRecord {
    std::string signature;
    std::string name;
    std::string documentId;
    std::string finalDocumentId; // Empty when unchanged.
    i64         startedAtMs  = 0;
    i64         finishedAtMs = 0;
    std::string errorJson;
    std::string resultJson;
    bool        resultAvailable = true;
    size_t      payloadBytes = 0;
};

struct CollabSession {
    std::string id;
    std::string name;
    std::string task;
    u32         ttlSeconds  = 1800u;
    i64         lastSeenMs  = 0;
    i64         expiresAtMs = 0;
    u32         pending     = 0u;
    std::unordered_map<std::string, CollabRequestRecord> requests;
};

struct CollabClaim {
    std::string              id;
    std::string              sessionId;
    std::vector<std::string> roots;
    bool                     descendants = true;
    std::string              task;
    i64                      createdAtMs = 0;
};

struct CollabEvent {
    u64         cursor = 0u;
    i64         timeMs = 0;
    std::string type;
    std::string documentId;
    std::string sessionId;
    std::string toSessionId;
    std::string extraJson; // key-value pairs appended inside event object
};

struct FrameAiSessionState {
    std::shared_ptr<PluginHost>              ownedPlugins;
    PluginHost*                              plugins = nullptr;
    io::FileInstanceManager                  fileMgr;
    // Public IDs are opaque strings. A numeric prefix does not own a file.
    std::unordered_map<std::string, std::vector<u8>> exportHandles;
    std::deque<std::string>                          exportHandleOrder;
    size_t                                           exportHandleBytes = 0;
    u32                                      nextExportHandle = 1;
    static constexpr size_t kMaxExportHandles = 16u;
    static constexpr size_t kMaxExportBytes   = 128u * 1024u * 1024u;
    void clearExportHandles() {
        exportHandles.clear();
        exportHandleOrder.clear();
        exportHandleBytes = 0;
    }
    bool releaseExportHandle(const std::string& id) {
        auto it = exportHandles.find(id);
        if (it == exportHandles.end()) return false;
        exportHandleBytes -= std::min(exportHandleBytes, it->second.size());
        exportHandles.erase(it);
        exportHandleOrder.erase(std::remove(exportHandleOrder.begin(), exportHandleOrder.end(), id), exportHandleOrder.end());
        return true;
    }
    bool retainExportHandle(const std::string& id, std::vector<u8>&& data) {
        const size_t sz = data.size();
        while (!exportHandleOrder.empty() &&
               (exportHandles.size() >= kMaxExportHandles ||
                (exportHandleBytes + sz > kMaxExportBytes && !exportHandles.empty()))) {
            const std::string victim = exportHandleOrder.front();
            exportHandleOrder.pop_front();
            if (auto vit = exportHandles.find(victim); vit != exportHandles.end()) {
                exportHandleBytes -= std::min(exportHandleBytes, vit->second.size());
                exportHandles.erase(vit);
            }
        }
        auto [it, inserted] = exportHandles.try_emplace(id, std::move(data));
        if (!inserted) return false;
        exportHandleBytes += sz;
        exportHandleOrder.push_back(id);
        return true;
    }
    std::string                              currentFilePath;
    bool                                     externalModified = false;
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
    std::vector<std::string>                 extraWindows;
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
    HostViewportAccessor                     viewport;
    const ViewportCamera* perspective() const {
        return viewport.mainPerspective ? viewport.mainPerspective : &viewCams[0];
    }

    // Canonical Frame Collaboration state (matches index.html:46718-46784, BUG-C001)
    std::string                                     collabStreamId;
    std::string                                     collabDocId;
    std::string                                     collabDocEpoch;
    u64                                             collabObservedDocGen = 0u;
    u64                                             collabObservedRev = 0u;
    std::string                                     collabObservedEpoch;
    u64                                             collabEventCursor = 0u;
    struct Actor { const std::string& sessionId; const std::string& requestId; };
    const Actor*                                    collabActor = nullptr;
    // The maps own stable nodes until the participant leaves. The queue
    // borrows at most 128 nodes and drops them before erasing their session.
    std::deque<std::pair<const CollabSession*, CollabRequestRecord*>> collabResults;
    size_t                                          collabResultBytes = 0;
    std::unordered_map<std::string, CollabSession>  collabSessions;
    std::vector<std::string>                        collabSessionOrder;
    std::unordered_map<std::string, CollabClaim>    collabClaims;
    std::vector<std::string>                        collabClaimOrder;
    std::deque<CollabEvent>                         collabEvents;
    u64                                             fieldCasGeneration = 0;
    u64                                             fieldObservedReplayRev = 0;
    std::array<u64, 13>                             fieldObservedRevisions{};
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
    state->selectionMode = mode;
    if (state->viewport.setEditMode) state->viewport.setEditMode(mode);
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

inline auto makeParseStrictJsonIntArray() {
    return [](std::string_view inner, std::vector<i64>& out) -> bool {
        out.clear();
        size_t i = 0;
        auto skipWs = [&]() {
            while (i < inner.size() && std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
        };
        skipWs();
        if (i >= inner.size()) return true;
        while (i < inner.size()) {
            skipWs();
            if (i >= inner.size()) return false;
            const size_t start = i;
            if (inner[i] == '-') ++i;
            const size_t digStart = i;
            while (i < inner.size() && std::isdigit(static_cast<unsigned char>(inner[i]))) ++i;
            if (i == digStart) return false;
            const size_t endTok = i;
            skipWs();
            if (i < inner.size() && inner[i] != ',') return false;
            const std::string tok(inner.substr(start, endTok - start));
            char* ep = nullptr;
            const long long v = std::strtoll(tok.c_str(), &ep, 10);
            if (!ep || *ep != '\0') return false;
            out.push_back(static_cast<i64>(v));
            if (i < inner.size()) {
                ++i;
                skipWs();
                if (i >= inner.size()) return false;
            }
        }
        return true;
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
                                                                               std::optional<MorphTag> beforeMorph = std::nullopt) {
        if (!meshes || mi >= meshes->size()) return;
        const u32 undoMeshIdx = (beforeMeshIdx != kInvalidU32) ? beforeMeshIdx : mi;
        CanonicalMesh after = (*meshes)[mi];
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
        op.approxBytes = canonicalMeshBytes(before) + canonicalMeshBytes(after) +
                         (hasMatTags ? (matTagsBytes(bTags) + matTagsBytes(aTags)) : 0ull) +
                         (hasMorph ? (sizeof(MorphTag) * (aMorph ? 2u : 1u) + morphTagHeapBytes(bMorph) +
                                      (aMorph ? morphTagHeapBytes(*aMorph) : 0ull)) : 0ull) + 256u;
        op.meshLeases.push_back(mi);
        if (beforeHadMesh && undoMeshIdx != mi && undoMeshIdx < meshes->size()) op.meshLeases.push_back(undoMeshIdx);
        const Guid128 g = scene.isAlive(id) ? scene.guids()[scene.toDense(id)] : Guid128{};
        op.sceneUndoFn = [meshes, restoreCompSel, mi, undoMeshIdx, beforeHadMesh, g, b = std::move(before),
                          bSel = std::move(beforeSel), hasMatTags, bt = std::move(bTags),
                          hasMorph, bm = std::move(bMorph)](SceneStore& self) {
            const EntityId eid = self.findByGuid(g);
            if (beforeHadMesh) {
                if (undoMeshIdx == mi && mi < meshes->size()) {
                    (*meshes)[mi] = b;
                }
                if (eid.isValid() && self.isAlive(eid) && undoMeshIdx < meshes->size()) {
                    self.setMeshIndex(eid, undoMeshIdx, (*meshes)[undoMeshIdx].sphere);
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
                          hasMorph, am = std::move(aMorph)](SceneStore& self) {
            if (mi < meshes->size()) {
                (*meshes)[mi] = a;
                const EntityId eid = self.findByGuid(g);
                if (eid.isValid() && self.isAlive(eid)) {
                    self.setMeshIndex(eid, mi, (*meshes)[mi].sphere);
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

inline auto makeEnsureMeshVec(std::vector<CanonicalMesh>* meshes) {
    return [meshes]() -> std::vector<CanonicalMesh>& {
        static std::vector<CanonicalMesh> fallbackMeshes;
        return meshes ? *meshes : fallbackMeshes;
    };

    // Command handlers outlive this registration frame. Keep the helper by
    // value: capturing its local lambda by reference leaves dangling state.
}

inline bool isMeshSlotShared(const SceneStore& scene, EntityId id, u32 mi) {
    return scene.isMeshSlotShared(id, mi, false);
}

inline auto makeEnsureMeshSlot(SceneStore& scene, std::vector<CanonicalMesh>* meshes) {
    auto ensureMeshVec = makeEnsureMeshVec(meshes);
    return [&scene, ensureMeshVec](EntityId id, CanonicalMesh cm) -> u32 {
        auto& mv = ensureMeshVec();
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
    };
}

void registerEditing(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

void registerMaterialsAndPhysics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

void registerAnimationAndUv(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

void registerViewAndDiagnostics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

void registerCollaborationAndData(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state);

} // namespace frame::editor::ai_detail
