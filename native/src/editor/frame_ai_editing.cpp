#include "frame_ai_internal.hpp"
#include "editor/selection_tools.hpp"

namespace frame::editor::ai_detail {
namespace {

bool mat4dAllFinite(const Mat4d& m) {
    for (f64 v : m.m) {
        if (!std::isfinite(v)) return false;
    }
    return true;
}

bool sceneFrameMatFinite(const Mat4d& m) {
    return mat4dAllFinite(m) && SceneFrame(m).finite();
}

bool canonicalMeshMetricsFinite(const CanonicalMesh& cm) {
    if (!std::isfinite(cm.sphere.x) || !std::isfinite(cm.sphere.y) ||
        !std::isfinite(cm.sphere.z) || !std::isfinite(cm.sphere.r)) return false;
    if (!std::isfinite(cm.bounds.min.x) || !std::isfinite(cm.bounds.min.y) || !std::isfinite(cm.bounds.min.z) ||
        !std::isfinite(cm.bounds.max.x) || !std::isfinite(cm.bounds.max.y) || !std::isfinite(cm.bounds.max.z)) return false;
    for (const auto& p : cm.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
    }
    for (const auto& n : cm.normals) {
        if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z)) return false;
    }
    return true;
}

bool descendantsWorldFinite(const SceneStore& scene, EntityId root, const Mat4d& rootWorld) {
    std::unordered_map<u32, Mat4d> descWorld;
    descWorld.emplace(root.raw, rootWorld);
    std::vector<EntityId> stack;
    for (EntityId childId : scene.childrenOf(root)) stack.push_back(childId);
    while (!stack.empty()) {
        const EntityId cur = stack.back();
        stack.pop_back();
        if (!scene.isAlive(cur)) continue;
        const u32 cSl = scene.toDense(cur);
        const u32 pSl = scene.parentSlots()[cSl];
        if (pSl == kInvalidU32 || scene.kinds()[pSl] == EntityKind::Cloner) continue;
        const auto pwIt = descWorld.find(scene.entityIds()[pSl].raw);
        if (pwIt == descWorld.end()) continue;
        const Mat4d cw = Mat4d::mulAffine(pwIt->second, scene.localTransforms()[cSl]);
        if (!sceneFrameMatFinite(cw)) return false;
        descWorld.emplace(cur.raw, cw);
        if (scene.kinds()[cSl] != EntityKind::Cloner) {
            for (EntityId childId : scene.childrenOf(cur)) stack.push_back(childId);
        }
    }
    return true;
}

} // namespace

void registerEditing(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto resolveEditableSpline = makeResolveEditableSpline(scene);
    auto parseStrictJsonIntArray = makeParseStrictJsonIntArray();
    auto readDouble = makeReadDouble();
    auto captureCompSel = makeCaptureCompSel(scene, state);
    auto commitMeshUndo = makeCommitMeshUndo(scene, meshes, state);
    auto ensureMeshSlot = makeEnsureMeshSlot(scene, meshes);

    // =========================================================================
    // 3. Edit, Selection & Transform (canonical Web schemas!)
    // =========================================================================
    bus.registerCommand(
        {"edit.history", std::string(commandSpec("edit.history")->description),
         {{"action", ArgType::String, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto& act = *CommandBus::getArg<std::string>(args, "action");
            if (act == "undo" || act == "redo") {
                const bool back = act == "undo";
                const bool pending = (back ? scene.undoDepth() : scene.redoDepth()) != 0;
                const bool changed = back ? scene.undo() : scene.redo();
                if (pending && !changed)
                    return {false, "Cannot replay this history entry", {}, "HISTORY_CONFLICT"};
                if (changed) {
                    // SceneStore already evaluated animation at the current playhead.
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    if (meshes && scene.hasCadGenerators()) {
                        std::vector<u32> reb;
                        scene.evaluateCadGenerators(*meshes, reb);
                    }
                }
                // A shortcut must not serialize a large object selection.
                const auto mode = getLiveSelectionMode(state);
                if (mode == "object") return {true, {}};
                return {true, formatLiveSelectionJson(scene, mode, state->selectionScope, state->selectedComponents, changed)};
            }
            if (act == "inspect" || act == "status" || act == "clear") {
                if (act == "clear") scene.clearHistory();
                std::ostringstream oss;
                oss << "{\"undoDepth\":" << scene.undoDepth() << ",\"redoDepth\":" << scene.redoDepth()
                    << ",\"historyBytes\":" << scene.historyBytes()
                    << ",\"lastUndo\":" << jsonEscapeStr(scene.lastUndoLabel())
                    << ",\"lastRedo\":" << jsonEscapeStr(scene.lastRedoLabel()) << "}";
                return {true, oss.str()};
            }
            return {false, "Invalid edit.history action: " + act};
        });

    bus.registerCommand(
        {"selection.invert", "Invert component selection in Vertex/Edge/Polygon mode, or visible entity selection in Object mode", {}},
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            const std::string liveMode = getLiveSelectionMode(state);
            if (liveMode != "object" && meshes) {
                const EntityId selId = scene.selectedEntity();
                if (selId.isValid() && scene.isAlive(selId)) {
                    const u32 mi = scene.meshIndices()[scene.toDense(selId)];
                    if (mi < meshes->size()) {
                        const auto& cm = (*meshes)[mi];
                        const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                        std::unordered_set<std::string> cur(state->selectedComponents.begin(), state->selectedComponents.end());
                        std::vector<std::string> inv;
                        if (liveMode == "vertex") {
                            for (u32 v = 0; v < topo.logicalVertexCount(); ++v) {
                                std::string tok = std::to_string(v);
                                if (!cur.contains(tok)) inv.push_back(std::move(tok));
                            }
                        } else if (liveMode == "edge") {
                            for (const auto& ek : topo.uniqueEdges) {
                                std::string tok = std::to_string(ek.a) + ":" + std::to_string(ek.b);
                                if (!cur.contains(tok)) inv.push_back(std::move(tok));
                            }
                        } else if (liveMode == "polygon") {
                            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
                            for (u32 f = 0; f < tc; ++f) {
                                std::string tok = std::to_string(f);
                                if (!cur.contains(tok)) inv.push_back(std::move(tok));
                            }
                        }
                        state->selectedComponents = std::move(inv);
                        return {true, "Inverted " + liveMode + " selection (" + std::to_string(state->selectedComponents.size()) + " selected)"};
                    }
                }
            }
            std::vector<EntityId> inv;
            for (u32 i = 0; i < scene.count(); ++i) {
                if ((scene.flags()[i] & kEntitySelected) == 0 && scene.isSlotVisibleEffective(i)) {
                    inv.push_back(scene.entityIds()[i]);
                }
            }
            scene.setSelection(inv);
            return {true, "Inverted selection (" + std::to_string(inv.size()) + " selected)"};
        });

    bus.registerCommand(
        {"selection.loop", "Select continuous edge loop from seed edge ('a:b') on entity mesh",
         {{"id", ArgType::EntityId, true}, {"edge", ArgType::String, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Select a mesh entity"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const auto topo = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]);
            if (topo.uniqueEdges.empty()) return {false, "Mesh has no edges"};
            const std::string& edgeStr = *CommandBus::getArg<std::string>(args, "edge");
            const size_t colon = edgeStr.find(':');
            if (colon == std::string::npos || colon == 0 || colon + 1 >= edgeStr.size()) {
                return {false, "edge must specify 'vA:vB'"};
            }
            const std::string edgeA = edgeStr.substr(0, colon);
            const std::string edgeB = edgeStr.substr(colon + 1);
            char* e1 = nullptr; char* e2 = nullptr;
            const long vA = std::strtol(edgeA.c_str(), &e1, 10);
            const long vB = std::strtol(edgeB.c_str(), &e2, 10);
            const u32 nVerts = topo.logicalVertexCount();
            if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || vA < 0 || vB < 0 || vA == vB ||
                static_cast<u32>(vA) >= nVerts || static_cast<u32>(vB) >= nVerts) {
                return {false, "Edge endpoint out of range"};
            }
            const mesh_edit::EdgeKey seed = mesh_edit::EdgeKey::make(static_cast<u32>(vA), static_cast<u32>(vB));
            if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), seed) == topo.uniqueEdges.end()) {
                return {false, "Edge not found in mesh"};
            }
            mesh_edit::web_poly::LoopOrBoundaryOutput loopOut{};
            std::string loopErr;
            if (!mesh_edit::selectEdgeLoopDetailed((*meshes)[mi], topo, seed, loopOut, &loopErr)) {
                return {false, loopErr.empty() ? "Edge loop selection empty" : loopErr};
            }
            if (!loopOut.found || loopOut.vertices.size() < 2u) return {false, "Edge loop selection empty"};
            std::vector<std::string> edgeTokens;
            edgeTokens.reserve(loopOut.vertices.size());
            for (size_t i = 1; i < loopOut.vertices.size(); ++i) {
                const u32 a = loopOut.vertices[i - 1u], b = loopOut.vertices[i];
                edgeTokens.push_back(std::to_string(std::min(a, b)) + ":" + std::to_string(std::max(a, b)));
            }
            if (loopOut.closed && loopOut.vertices.size() >= 3u) {
                const u32 a = loopOut.vertices.back(), b = loopOut.vertices.front();
                edgeTokens.push_back(std::to_string(std::min(a, b)) + ":" + std::to_string(std::max(a, b)));
            }
            scene.selectSingle(id);
            if (getLiveSelectionMode(state) == "vertex") {
                state->selectedComponents.clear();
                state->selectedComponents.reserve(loopOut.vertices.size());
                for (u32 v : loopOut.vertices) state->selectedComponents.push_back(std::to_string(v));
                state->selectionScope = "components";
            } else {
                setLiveSelectionMode(state, "edge");
                state->selectedComponents = edgeTokens;
                state->selectionScope = "components";
            }
            std::ostringstream oss;
            oss << "{\"vertices\":[";
            for (size_t i = 0; i < loopOut.vertices.size(); ++i) {
                if (i) oss << ",";
                oss << loopOut.vertices[i];
            }
            oss << "],\"edges\":[";
            for (size_t i = 0; i < edgeTokens.size(); ++i) {
                if (i) oss << ",";
                oss << jsonEscapeStr(edgeTokens[i]);
            }
            oss << "],\"closed\":" << (loopOut.closed ? "true" : "false")
                << ",\"loopEdges\":" << edgeTokens.size() << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"selection.pick", "Pick entity or component at viewport CSS screen coordinates (x, y)",
         {{"x", ArgType::Double, true}, {"y", ArgType::Double, true}, {"view", ArgType::Int, false},
          {"connected", ArgType::Bool, false}, {"operation", ArgType::String, false}}},
        [&scene, meshes, state, readDouble, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const f64 x = readDouble(args, "x", 0.0);
            const f64 y = readDouble(args, "y", 0.0);
            if (!std::isfinite(x) || !std::isfinite(y)) return {false, "x and y must be finite"};
            const bool connected = CommandBus::getArg<bool>(args, "connected") && *CommandBus::getArg<bool>(args, "connected");
            std::string opStr = "replace";
            if (const auto* o = CommandBus::getArg<std::string>(args, "operation"); o && !o->empty()) {
                opStr = toLowerCopy(*o);
            }
            const std::string liveMode = getLiveSelectionMode(state);

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            ViewportCamera cam = state->activeViewCam;
            u32 vw = state->activeViewW, vh = state->activeViewH;
            if (state->viewport.getActive) state->viewport.getActive(cam, vw, vh);
            vw = std::max(vw, 1u);
            vh = std::max(vh, 1u);
            cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});

            // Component mode picking on active editable Mesh or Spline
            if (liveMode != "object") {
                EntityId target = scene.selectedEntity();
                if (!target.isValid() || !scene.isAlive(target)) {
                    const ScreenPickResult objHit = pickSceneAtScreenPx(scene, meshes, *state, x, y, true);
                    if (objHit.hit && objHit.ownerId.isValid() && scene.isAlive(objHit.ownerId)) {
                        target = objHit.ownerId;
                        scene.selectSingle(target);
                    }
                }
                if (target.isValid() && scene.isAlive(target) && scene.isSlotVisibleEffective(scene.toDense(target))) {
                    const u32 tSl = scene.toDense(target);
                    const EntityKind tk = scene.kinds()[tSl];
                    const auto [splineEid, sd] = resolveEditableSpline(target);
                    if (sd != nullptr && (tk == EntityKind::Spline || tk == EntityKind::SplinePatch)) {
                        const u32 spSl = scene.toDense(splineEid);
                        const Mat4d& wm = scene.worldTransforms()[spSl];
                        const auto& cage = sd->cage;
                        auto vKey = [&](u32 vi) -> std::string {
                            return (vi < cage.vertices.size() && !cage.vertices[vi].id.empty()) ? cage.vertices[vi].id : ("v" + std::to_string(vi));
                        };
                        auto sKey = [&](u32 si) -> std::string {
                            return (si < cage.segments.size() && !cage.segments[si].id.empty()) ? cage.segments[si].id : ("e" + std::to_string(si));
                        };
                        u32 hitV = kInvalidU32, hitS = kInvalidU32;
                        f64 bestD = 24.0;
                        if (liveMode == "vertex") {
                            for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
                                Vec2f sp{};
                                if (!cam.projectWorldToScreen(wm.transformPoint(cage.vertices[vi].pos), vw, vh, sp)) continue;
                                const f64 d = std::hypot(sp.x - x, sp.y - y);
                                if (d < bestD) { bestD = d; hitV = vi; }
                            }
                        } else if (liveMode == "edge") {
                            for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                                const auto& sg = cage.segments[si];
                                if (sg.a >= cage.vertices.size() || sg.b >= cage.vertices.size()) continue;
                                Vec2f prevSp{};
                                bool hasPrev = false;
                                for (int st = 0; st <= 16; ++st) {
                                    const f64 t = static_cast<f64>(st) / 16.0;
                                    const Vec3d lp = spline_edit::evalCubic(cage.vertices[sg.a].pos, sg.ha, sg.hb, cage.vertices[sg.b].pos, t);
                                    Vec2f sp{};
                                    const bool vis = cam.projectWorldToScreen(wm.transformPoint(lp), vw, vh, sp);
                                    if (vis && hasPrev) {
                                        const f64 dx = sp.x - prevSp.x, dy = sp.y - prevSp.y;
                                        const f64 l2 = dx * dx + dy * dy;
                                        const f64 frac = l2 > 1e-12 ? std::clamp(((x - prevSp.x) * dx + (y - prevSp.y) * dy) / l2, 0.0, 1.0) : 0.0;
                                        const f64 d = std::hypot(x - (prevSp.x + frac * dx), y - (prevSp.y + frac * dy));
                                        if (d < bestD) { bestD = d; hitS = si; }
                                    }
                                    prevSp = sp;
                                    hasPrev = vis;
                                }
                            }
                        }
                        if (hitV != kInvalidU32 || hitS != kInvalidU32) {
                            std::vector<std::string> picked;
                            if (connected) {
                                std::vector<std::vector<u32>> vSegs(cage.vertices.size());
                                for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                                    if (cage.segments[si].a < cage.vertices.size()) vSegs[cage.segments[si].a].push_back(si);
                                    if (cage.segments[si].b < cage.vertices.size()) vSegs[cage.segments[si].b].push_back(si);
                                }
                                std::vector<u8> visV(cage.vertices.size(), 0u), visS(cage.segments.size(), 0u);
                                std::vector<u32> qV;
                                if (hitV != kInvalidU32) {
                                    visV[hitV] = 1u;
                                    qV.push_back(hitV);
                                } else {
                                    visS[hitS] = 1u;
                                    const auto& sg = cage.segments[hitS];
                                    if (sg.a < cage.vertices.size() && !visV[sg.a]) { visV[sg.a] = 1u; qV.push_back(sg.a); }
                                    if (sg.b < cage.vertices.size() && !visV[sg.b]) { visV[sg.b] = 1u; qV.push_back(sg.b); }
                                }
                                for (size_t qi = 0; qi < qV.size(); ++qi) {
                                    const u32 v = qV[qi];
                                    for (u32 si : vSegs[v]) {
                                        visS[si] = 1u;
                                        const u32 oa = cage.segments[si].a, ob = cage.segments[si].b;
                                        if (oa < cage.vertices.size() && !visV[oa]) { visV[oa] = 1u; qV.push_back(oa); }
                                        if (ob < cage.vertices.size() && !visV[ob]) { visV[ob] = 1u; qV.push_back(ob); }
                                    }
                                }
                                if (liveMode == "edge") {
                                    for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                                        if (visS[si]) picked.push_back(sKey(si));
                                    }
                                } else {
                                    for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
                                        if (visV[vi]) picked.push_back(vKey(vi));
                                    }
                                }
                            } else {
                                if (liveMode == "edge" && hitS != kInvalidU32) picked.push_back(sKey(hitS));
                                else if (hitV != kInvalidU32) picked.push_back(vKey(hitV));
                            }
                            if (opStr == "replace") state->selectedComponents = picked;
                            else if (opStr == "add") {
                                for (const auto& p : picked) {
                                    if (std::find(state->selectedComponents.begin(), state->selectedComponents.end(), p) == state->selectedComponents.end()) {
                                        state->selectedComponents.push_back(p);
                                    }
                                }
                            } else if (opStr == "toggle") {
                                for (const auto& p : picked) {
                                    auto it = std::find(state->selectedComponents.begin(), state->selectedComponents.end(), p);
                                    if (it != state->selectedComponents.end()) state->selectedComponents.erase(it);
                                    else state->selectedComponents.push_back(p);
                                }
                            }
                            state->selectionScope = "components";
                            const std::string hx = scene.guids()[spSl].toHex();
                            std::ostringstream oss;
                            oss << "{\"hit\":true,\"id\":" << jsonEscapeStr(hx);
                            if (connected) oss << ",\"connected\":{\"hit\":true,\"count\":" << picked.size() << "}";
                            oss << "}";
                            return {true, oss.str(), splineEid};
                        }
                        if (opStr == "replace") state->selectedComponents.clear();
                        return {true, connected ? "{\"hit\":false,\"id\":null,\"connected\":{\"hit\":false,\"count\":0}}"
                                                : "{\"hit\":false,\"id\":null}"};
                    }

                    const u32 mi = scene.meshIndices()[tSl];
                    if (tk == EntityKind::Mesh && meshes && mi < meshes->size() && !(*meshes)[mi].indices.empty()) {
                        const CanonicalMesh& cm = (*meshes)[mi];
                        const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                        const Mat4d& wm = scene.worldTransforms()[tSl];
                        const u32 nVerts = topo.logicalVertexCount();
                        const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                        u32 hitV = kInvalidU32, hitE = kInvalidU32, hitF = kInvalidU32;
                        if (liveMode == "vertex") {
                            f64 bestD = 24.0;
                            for (u32 vi = 0; vi < nVerts; ++vi) {
                                const Vec3f& lp = topo.logicalPositions[vi];
                                Vec2f sp{};
                                if (!cam.projectWorldToScreen(wm.transformPoint({lp.x, lp.y, lp.z}), vw, vh, sp)) continue;
                                const f64 d = std::hypot(sp.x - x, sp.y - y);
                                if (d < bestD) { bestD = d; hitV = vi; }
                            }
                        } else if (liveMode == "edge") {
                            f64 bestD = 24.0;
                            for (u32 ei = 0; ei < topo.edgeCount(); ++ei) {
                                const auto ek = topo.uniqueEdges[ei];
                                const Vec3f& pa = topo.logicalPositions[ek.a];
                                const Vec3f& pb = topo.logicalPositions[ek.b];
                                Vec2f sa{}, sb{};
                                if (!cam.projectWorldToScreen(wm.transformPoint({pa.x, pa.y, pa.z}), vw, vh, sa)) continue;
                                if (!cam.projectWorldToScreen(wm.transformPoint({pb.x, pb.y, pb.z}), vw, vh, sb)) continue;
                                const f64 dx = sb.x - sa.x, dy = sb.y - sa.y;
                                const f64 l2 = dx * dx + dy * dy;
                                const f64 frac = l2 > 1e-12 ? std::clamp(((x - sa.x) * dx + (y - sa.y) * dy) / l2, 0.0, 1.0) : 0.0;
                                const f64 d = std::hypot(x - (sa.x + frac * dx), y - (sa.y + frac * dy));
                                if (d < bestD) { bestD = d; hitE = ei; }
                            }
                        } else if (liveMode == "polygon") {
                            const ScreenPickResult pr = pickSceneAtScreenPx(scene, meshes, *state, x, y, false);
                            if (pr.hit && pr.ownerId == target && pr.triIndex < nTris) {
                                hitF = pr.triIndex;
                            } else {
                                // Screen-space 2D triangle fallback (covers coplanar ortho triangles)
                                for (u32 fi = 0; fi < nTris; ++fi) {
                                    const Vec3f& fa = cm.positions[cm.indices[fi * 3u + 0u]];
                                    const Vec3f& fb = cm.positions[cm.indices[fi * 3u + 1u]];
                                    const Vec3f& fc = cm.positions[cm.indices[fi * 3u + 2u]];
                                    Vec2f sa{}, sb{}, sc{};
                                    if (!cam.projectWorldToScreen(wm.transformPoint({fa.x, fa.y, fa.z}), vw, vh, sa) ||
                                        !cam.projectWorldToScreen(wm.transformPoint({fb.x, fb.y, fb.z}), vw, vh, sb) ||
                                        !cam.projectWorldToScreen(wm.transformPoint({fc.x, fc.y, fc.z}), vw, vh, sc)) continue;
                                    const f64 c0 = (sb.x - sa.x) * (y - sa.y) - (sb.y - sa.y) * (x - sa.x);
                                    const f64 c1 = (sc.x - sb.x) * (y - sb.y) - (sc.y - sb.y) * (x - sb.x);
                                    const f64 c2 = (sa.x - sc.x) * (y - sc.y) - (sa.y - sc.y) * (x - sc.x);
                                    if ((c0 >= -1e-4 && c1 >= -1e-4 && c2 >= -1e-4) ||
                                        (c0 <=  1e-4 && c1 <=  1e-4 && c2 <=  1e-4)) {
                                        hitF = fi;
                                        break;
                                    }
                                }
                            }
                        }
                        if (hitV != kInvalidU32 || hitE != kInvalidU32 || hitF != kInvalidU32) {
                            std::vector<std::string> picked;
                            if (connected) {
                                // Vertex-sharing connected island BFS (handles vertex-welded bowties too!)
                                std::vector<std::vector<u32>> vertTris(nVerts);
                                for (u32 fi = 0; fi < nTris; ++fi) {
                                    for (u32 c = 0; c < 3u; ++c) {
                                        const u32 lv = topo.vertToLogical[cm.indices[fi * 3u + c]];
                                        if (lv < nVerts) vertTris[lv].push_back(fi);
                                    }
                                }
                                std::vector<u8> visV(nVerts, 0u), visF(nTris, 0u);
                                std::vector<u32> qV;
                                auto pushV = [&](u32 lv) {
                                    if (lv < nVerts && !visV[lv]) { visV[lv] = 1u; qV.push_back(lv); }
                                };
                                if (hitV != kInvalidU32) {
                                    pushV(hitV);
                                } else if (hitE != kInvalidU32) {
                                    pushV(topo.uniqueEdges[hitE].a);
                                    pushV(topo.uniqueEdges[hitE].b);
                                } else if (hitF != kInvalidU32) {
                                    visF[hitF] = 1u;
                                    for (u32 c = 0; c < 3u; ++c) pushV(topo.vertToLogical[cm.indices[hitF * 3u + c]]);
                                }
                                for (size_t qi = 0; qi < qV.size(); ++qi) {
                                    const u32 lv = qV[qi];
                                    for (u32 fi : vertTris[lv]) {
                                        if (visF[fi]) continue;
                                        visF[fi] = 1u;
                                        for (u32 c = 0; c < 3u; ++c) pushV(topo.vertToLogical[cm.indices[fi * 3u + c]]);
                                    }
                                }
                                if (liveMode == "vertex") {
                                    for (u32 vi = 0; vi < nVerts; ++vi) if (visV[vi]) picked.push_back(std::to_string(vi));
                                } else if (liveMode == "edge") {
                                    for (u32 ei = 0; ei < topo.edgeCount(); ++ei) {
                                        const auto ek = topo.uniqueEdges[ei];
                                        if (visV[ek.a] && visV[ek.b]) {
                                            picked.push_back(std::to_string(ek.a) + ":" + std::to_string(ek.b));
                                        }
                                    }
                                } else {
                                    for (u32 fi = 0; fi < nTris; ++fi) if (visF[fi]) picked.push_back(std::to_string(fi));
                                }
                            } else {
                                if (liveMode == "vertex") picked.push_back(std::to_string(hitV));
                                else if (liveMode == "edge") {
                                    const auto ek = topo.uniqueEdges[hitE];
                                    picked.push_back(std::to_string(ek.a) + ":" + std::to_string(ek.b));
                                } else picked.push_back(std::to_string(hitF));
                            }
                            if (opStr == "replace") state->selectedComponents = picked;
                            else if (opStr == "add") {
                                for (const auto& p : picked) {
                                    if (std::find(state->selectedComponents.begin(), state->selectedComponents.end(), p) == state->selectedComponents.end()) {
                                        state->selectedComponents.push_back(p);
                                    }
                                }
                            } else if (opStr == "toggle") {
                                for (const auto& p : picked) {
                                    auto it = std::find(state->selectedComponents.begin(), state->selectedComponents.end(), p);
                                    if (it != state->selectedComponents.end()) state->selectedComponents.erase(it);
                                    else state->selectedComponents.push_back(p);
                                }
                            }
                            state->selectionScope = "components";
                            const std::string hx = scene.guids()[tSl].toHex();
                            std::ostringstream oss;
                            oss << "{\"hit\":true,\"id\":" << jsonEscapeStr(hx);
                            if (connected) oss << ",\"connected\":{\"hit\":true,\"count\":" << picked.size() << "}";
                            oss << "}";
                            return {true, oss.str(), target};
                        }
                        if (opStr == "replace") state->selectedComponents.clear();
                        return {true, connected ? "{\"hit\":false,\"id\":null,\"connected\":{\"hit\":false,\"count\":0}}"
                                                : "{\"hit\":false,\"id\":null}"};
                    }
                }
            }

            // Object mode ray-picking (respects Instance owners, hidden ancestors, and visible splines)
            const ScreenPickResult hit = pickSceneAtScreenPx(scene, meshes, *state, x, y, true);
            if (!hit.hit || !hit.ownerId.isValid() || !scene.isAlive(hit.ownerId)) {
                if (opStr == "replace") scene.clearSelection();
                return {true, "{\"hit\":false,\"id\":null}"};
            }
            if (opStr == "replace") {
                scene.selectSingle(hit.ownerId);
            } else if (opStr == "add") {
                scene.setSelected(hit.ownerId, true);
            } else if (opStr == "toggle") {
                const bool curSel = (scene.flags()[scene.toDense(hit.ownerId)] & kEntitySelected) != 0u;
                scene.setSelected(hit.ownerId, !curSel);
            }
            state->selectionScope = "objects";
            return {true, "{\"hit\":true,\"id\":" + jsonEscapeStr(scene.guids()[scene.toDense(hit.ownerId)].toHex()) + "}", hit.ownerId};
        });

    bus.registerCommand(
        {"selection.rectangle", "Select entities within a viewport rectangle [x0, y0, x1, y1]",
         {{"rect", ArgType::Any, true}, {"operation", ArgType::String, false}}},
        [&scene, meshes, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const auto* rs = CommandBus::getArg<std::string>(args, "rect");
            if (!rs) return {false, "rect must be [x0,y0,x1,y1]", {}, "INVALID_ARGUMENT"};
            const auto nums = parseFlatNumbers(*rs);
            if (nums.size() != 4u) return {false, "rect must be [x0,y0,x1,y1]", {}, "INVALID_ARGUMENT"};
            for (f64 v : nums) {
                if (!std::isfinite(v)) return {false, "rect coordinates must be finite", {}, "INVALID_ARGUMENT"};
            }
            std::string opStr = "replace";
            if (const auto* o = CommandBus::getArg<std::string>(args, "operation"); o && !o->empty()) {
                opStr = toLowerCopy(*o);
            }
            if (opStr != "replace" && opStr != "add" && opStr != "toggle") {
                return {false, "operation must be replace, add, or toggle", {}, "INVALID_ARGUMENT"};
            }
            const f64 rx0 = std::min(nums[0], nums[2]);
            const f64 rx1 = std::max(nums[0], nums[2]);
            const f64 ry0 = std::min(nums[1], nums[3]);
            const f64 ry1 = std::max(nums[1], nums[3]);
            const f64 cx = 0.5 * (rx0 + rx1);
            const f64 cy = 0.5 * (ry0 + ry1);

            auto ptInRect = [&](Vec2f p) -> bool {
                return std::isfinite(p.x) && std::isfinite(p.y) &&
                       p.x >= rx0 && p.x <= rx1 && p.y >= ry0 && p.y <= ry1;
            };
            auto segHitsRect = [&](Vec2f a, Vec2f b) -> bool {
                if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y)) return false;
                f64 t0 = 0.0, t1 = 1.0;
                const f64 dx = static_cast<f64>(b.x) - a.x;
                const f64 dy = static_cast<f64>(b.y) - a.y;
                auto clip = [&](f64 p, f64 q) -> bool {
                    if (std::abs(p) < 1e-12) return q >= 0.0;
                    const f64 r = q / p;
                    if (p < 0.0) { if (r > t1) return false; if (r > t0) t0 = r; }
                    else         { if (r < t0) return false; if (r < t1) t1 = r; }
                    return true;
                };
                return clip(-dx, a.x - rx0) && clip(dx, rx1 - a.x) &&
                       clip(-dy, a.y - ry0) && clip(dy, ry1 - a.y);
            };
            auto triHitsRect = [&](Vec2f a, Vec2f b, Vec2f c) -> bool {
                if (!std::isfinite(a.x) || !std::isfinite(a.y) ||
                    !std::isfinite(b.x) || !std::isfinite(b.y) ||
                    !std::isfinite(c.x) || !std::isfinite(c.y)) return false;
                if ((a.x < rx0 && b.x < rx0 && c.x < rx0) || (a.x > rx1 && b.x > rx1 && c.x > rx1) ||
                    (a.y < ry0 && b.y < ry0 && c.y < ry0) || (a.y > ry1 && b.y > ry1 && c.y > ry1)) {
                    return false;
                }
                if (ptInRect(a) || ptInRect(b) || ptInRect(c)) return true;
                if (segHitsRect(a, b) || segHitsRect(b, c) || segHitsRect(c, a)) return true;
                const f64 d1 = (cx - b.x) * (a.y - b.y) - (a.x - b.x) * (cy - b.y);
                const f64 d2 = (cx - c.x) * (b.y - c.y) - (b.x - c.x) * (cy - c.y);
                const f64 d3 = (cx - a.x) * (c.y - a.y) - (c.x - a.x) * (cy - a.y);
                const bool hasNeg = (d1 < 0.0) || (d2 < 0.0) || (d3 < 0.0);
                const bool hasPos = (d1 > 0.0) || (d2 > 0.0) || (d3 > 0.0);
                return !(hasNeg && hasPos) && (hasNeg || hasPos);
            };

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            ViewportCamera cam = state->activeViewCam;
            u32 vw = state->activeViewW, vh = state->activeViewH;
            if (state->viewport.getActive) state->viewport.getActive(cam, vw, vh);
            vw = std::max(vw, 1u);
            vh = std::max(vh, 1u);
            cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});

            const std::string liveMode = getLiveSelectionMode(state);
            if (liveMode != "object") {
                const EntityId target = scene.selectedEntity();
                std::vector<std::string> hits;
                if (target.isValid() && scene.isAlive(target) && scene.isSlotVisibleEffective(scene.toDense(target))) {
                    const u32 tSl = scene.toDense(target);
                    const EntityKind tk = scene.kinds()[tSl];
                    const auto [splineEid, sd] = resolveEditableSpline(target);
                    if (sd != nullptr && (tk == EntityKind::Spline || tk == EntityKind::SplinePatch)) {
                        const Mat4d& wm = scene.worldTransforms()[scene.toDense(splineEid)];
                        const auto& cage = sd->cage;
                        if (liveMode == "vertex") {
                            for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
                                Vec2f sp{};
                                if (cam.projectWorldToScreen(wm.transformPoint(cage.vertices[vi].pos), vw, vh, sp) && ptInRect(sp)) {
                                    hits.push_back(cage.vertices[vi].id.empty() ? ("v" + std::to_string(vi)) : cage.vertices[vi].id);
                                }
                            }
                        } else if (liveMode == "edge") {
                            for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                                const auto& sg = cage.segments[si];
                                if (sg.a >= cage.vertices.size() || sg.b >= cage.vertices.size()) continue;
                                Vec2f prevSp{};
                                bool hasPrev = false, hitSeg = false;
                                for (int st = 0; st <= 16; ++st) {
                                    const Vec3d lp = spline_edit::evalCubic(cage.vertices[sg.a].pos, sg.ha, sg.hb, cage.vertices[sg.b].pos, static_cast<f64>(st) / 16.0);
                                    Vec2f sp{};
                                    const bool vis = cam.projectWorldToScreen(wm.transformPoint(lp), vw, vh, sp);
                                    if (vis && hasPrev && segHitsRect(prevSp, sp)) { hitSeg = true; break; }
                                    prevSp = sp;
                                    hasPrev = vis;
                                }
                                if (hitSeg) hits.push_back(sg.id.empty() ? ("e" + std::to_string(si)) : sg.id);
                            }
                        }
                    } else if (tk == EntityKind::Mesh && meshes) {
                        const u32 mi = scene.meshIndices()[tSl];
                        if (mi < meshes->size()) {
                            const CanonicalMesh& cm = (*meshes)[mi];
                            const Mat4d& wm = scene.worldTransforms()[tSl];
                            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                            if (liveMode == "vertex") {
                                for (u32 lv = 0; lv < topo.logicalVertexCount(); ++lv) {
                                    const Vec3f& lp = topo.logicalPositions[lv];
                                    Vec2f sp{};
                                    if (cam.projectWorldToScreen(wm.transformPoint({lp.x, lp.y, lp.z}), vw, vh, sp) && ptInRect(sp)) {
                                        hits.push_back(std::to_string(lv));
                                    }
                                }
                            } else if (liveMode == "edge") {
                                for (const auto& ek : topo.uniqueEdges) {
                                    const Vec3f& pa = topo.logicalPositions[ek.a];
                                    const Vec3f& pb = topo.logicalPositions[ek.b];
                                    Vec2f sa{}, sb{};
                                    if (cam.projectWorldToScreen(wm.transformPoint({pa.x, pa.y, pa.z}), vw, vh, sa) &&
                                        cam.projectWorldToScreen(wm.transformPoint({pb.x, pb.y, pb.z}), vw, vh, sb) &&
                                        segHitsRect(sa, sb)) {
                                        hits.push_back(std::to_string(ek.a) + ":" + std::to_string(ek.b));
                                    }
                                }
                            } else {
                                const size_t tc = cm.indices.size() / 3u;
                                for (size_t fi = 0; fi < tc; ++fi) {
                                    const Vec3f& p0 = cm.positions[cm.indices[fi * 3u + 0u]];
                                    const Vec3f& p1 = cm.positions[cm.indices[fi * 3u + 1u]];
                                    const Vec3f& p2 = cm.positions[cm.indices[fi * 3u + 2u]];
                                    Vec2f s0{}, s1{}, s2{};
                                    if (cam.projectWorldToScreen(wm.transformPoint({p0.x, p0.y, p0.z}), vw, vh, s0) &&
                                        cam.projectWorldToScreen(wm.transformPoint({p1.x, p1.y, p1.z}), vw, vh, s1) &&
                                        cam.projectWorldToScreen(wm.transformPoint({p2.x, p2.y, p2.z}), vw, vh, s2) &&
                                        triHitsRect(s0, s1, s2)) {
                                        hits.push_back(std::to_string(fi));
                                    }
                                }
                            }
                        }
                    }
                }
                if (opStr == "replace") state->selectedComponents = std::move(hits);
                else if (opStr == "add") {
                    for (const auto& h : hits) {
                        if (std::find(state->selectedComponents.begin(), state->selectedComponents.end(), h) == state->selectedComponents.end()) {
                            state->selectedComponents.push_back(h);
                        }
                    }
                } else {
                    for (const auto& h : hits) {
                        auto it = std::find(state->selectedComponents.begin(), state->selectedComponents.end(), h);
                        if (it != state->selectedComponents.end()) state->selectedComponents.erase(it);
                        else state->selectedComponents.push_back(h);
                    }
                }
                state->selectionScope = "components";
                return {true, "{\"selected\":" + std::to_string(state->selectedComponents.size()) + "}"};
            }

            std::vector<EntityId> hitIds;
            std::unordered_set<u32> seenHits;
            auto recordHit = [&](EntityId eid) {
                if (eid.isValid() && scene.isAlive(eid) && seenHits.insert(eid.raw).second) {
                    hitIds.push_back(eid);
                }
            };

            if (meshes && !meshes->empty()) {
                std::vector<EvaluatedOccurrence> occs;
                scene.collectEvaluatedOccurrences(occs, false);
                for (const auto& occ : occs) {
                    if (!occ.ownerId.isValid() || !scene.isAlive(occ.ownerId) || seenHits.contains(occ.ownerId.raw)) continue;
                    if (!scene.isSlotVisibleEffective(scene.toDense(occ.ownerId))) continue;
                    if (occ.meshIndex >= meshes->size()) continue;
                    const CanonicalMesh& cm = (*meshes)[occ.meshIndex];
                    if (cm.positions.empty()) continue;
                    std::vector<Vec2f> proj(cm.positions.size());
                    std::vector<u8> projOk(cm.positions.size(), 0u);
                    bool hit = false;
                    for (size_t vi = 0; vi < cm.positions.size(); ++vi) {
                        const Vec3f& p = cm.positions[vi];
                        if (cam.projectWorldToScreen(occ.world.transformPoint({p.x, p.y, p.z}), vw, vh, proj[vi])) {
                            projOk[vi] = 1u;
                            if (ptInRect(proj[vi])) { hit = true; break; }
                        }
                    }
                    if (!hit) {
                        const size_t tc = cm.indices.size() / 3u;
                        for (size_t fi = 0; fi < tc; ++fi) {
                            const u32 i0 = cm.indices[fi * 3u + 0u];
                            const u32 i1 = cm.indices[fi * 3u + 1u];
                            const u32 i2 = cm.indices[fi * 3u + 2u];
                            if (i0 < projOk.size() && i1 < projOk.size() && i2 < projOk.size() &&
                                projOk[i0] && projOk[i1] && projOk[i2] &&
                                triHitsRect(proj[i0], proj[i1], proj[i2])) {
                                hit = true;
                                break;
                            }
                        }
                    }
                    if (hit) recordHit(occ.ownerId);
                }
            }

            const u32 cnt = scene.count();
            for (u32 si = 0; si < cnt; ++si) {
                const EntityId eid = scene.entityIds()[si];
                if (seenHits.contains(eid.raw) || !scene.isSlotVisibleEffective(si)) continue;
                const EntityKind k = scene.kinds()[si];
                if (k != EntityKind::Spline && k != EntityKind::ParamSpline && k != EntityKind::SplinePatch) continue;
                const u32 pSl = scene.parentSlots()[si];
                if ((k == EntityKind::Spline || k == EntityKind::ParamSpline) && pSl != kInvalidU32) {
                    const EntityKind pk = scene.kinds()[pSl];
                    if ((pk == EntityKind::SplinePatch || pk == EntityKind::Extrude ||
                         pk == EntityKind::Lathe || pk == EntityKind::Sweep) &&
                        (scene.flags()[pSl] & kEntityEnabled) != 0u &&
                        scene.meshIndices()[pSl] != kInvalidU32) {
                        continue;
                    }
                }
                const auto* sd = scene.splineData(eid);
                if (!sd) continue;
                const Mat4d& wm = scene.worldTransforms()[si];
                bool hit = false;
                for (const auto& v : sd->cage.vertices) {
                    Vec2f sp{};
                    if (cam.projectWorldToScreen(wm.transformPoint(v.pos), vw, vh, sp) && ptInRect(sp)) {
                        hit = true;
                        break;
                    }
                }
                if (!hit) {
                    for (const auto& sg : sd->cage.segments) {
                        if (sg.a >= sd->cage.vertices.size() || sg.b >= sd->cage.vertices.size()) continue;
                        Vec2f prevSp{};
                        bool hasPrev = false;
                        for (int st = 0; st <= 16; ++st) {
                            const Vec3d lp = spline_edit::evalCubic(sd->cage.vertices[sg.a].pos, sg.ha, sg.hb, sd->cage.vertices[sg.b].pos, static_cast<f64>(st) / 16.0);
                            Vec2f sp{};
                            const bool vis = cam.projectWorldToScreen(wm.transformPoint(lp), vw, vh, sp);
                            if (vis && hasPrev && segHitsRect(prevSp, sp)) { hit = true; break; }
                            prevSp = sp;
                            hasPrev = vis;
                        }
                        if (hit) break;
                    }
                }
                if (hit) recordHit(eid);
            }

            if (opStr == "replace") {
                scene.clearSelection();
                for (EntityId eid : hitIds) scene.setSelected(eid, true);
            } else if (opStr == "add") {
                for (EntityId eid : hitIds) scene.setSelected(eid, true);
            } else {
                for (EntityId eid : hitIds) {
                    const bool curSel = (scene.flags()[scene.toDense(eid)] & kEntitySelected) != 0u;
                    scene.setSelected(eid, !curSel);
                }
            }
            state->selectionScope = "objects";
            return {true, "{\"selected\":" + std::to_string(scene.selectedCount()) + "}"};
        });

    bus.registerCommand(
        {"selection.soft", "Configure geodesic Soft Selection (enabled, radius)",
         {{"enabled", ArgType::Bool, true}, {"radius", ArgType::Double, false}}},
        [state, readDouble](const CommandArgs& args) -> CommandResult {
            const bool nextEnabled = *CommandBus::getArg<bool>(args, "enabled");
            f64 nextRadius = state->softSelRadius;
            if (args.contains("radius")) {
                const f64 r = readDouble(args, "radius", -1.0);
                if (!std::isfinite(r) || !(r > 0.0)) return {false, "Radius must be positive"};
                nextRadius = r;
            }
            state->softSelEnabled = nextEnabled;
            state->softSelRadius  = nextRadius;
            std::ostringstream oss;
            oss << "{\"enabled\":" << (state->softSelEnabled ? "true" : "false")
                << ",\"radius\":" << state->softSelRadius << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"transform.apply", "Set absolute Position/Rotation/Size in ONE native Undo (mm/deg, world or object coordinates)",
         {{"ids", ArgType::EntityList, false}, {"position", ArgType::Vec3d, false}, {"rotation", ArgType::Vec3d, false},
          {"size", ArgType::Vec3d, false}, {"coordinates", ArgType::String, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const Vec3d* reqPos = CommandBus::getArg<Vec3d>(args, "position");
            const Vec3d* reqRot = CommandBus::getArg<Vec3d>(args, "rotation");
            const Vec3d* reqSz  = CommandBus::getArg<Vec3d>(args, "size");
            if (!reqPos && !reqRot && !reqSz) return {false, "Provide position, rotation, or size"};
            if (reqSz && (reqSz->x < 0.0 || reqSz->y < 0.0 || reqSz->z < 0.0)) {
                return {false, "Size components must be non-negative"};
            }
            const auto* explicitIds = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool livePivot = state->viewport.isPivotEdit ? state->viewport.isPivotEdit() : state->pivotEdit;
            const bool liveObj   = state->viewport.isObjectCoords ? state->viewport.isObjectCoords() : (state->coordSpace == "object");
            const bool editPivot = !explicitIds && livePivot;
            if (editPivot && reqSz) return {false, "Cannot scale size while Pivot Edit is active"};
            std::vector<EntityId> roots;
            if (explicitIds) {
                if (explicitIds->empty()) return {false, "Provide non-empty transform targets"};
                std::unordered_set<u32> seenExplicit;
                for (EntityId id : *explicitIds) {
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                    seenExplicit.insert(id.raw);
                }
                // Reduce explicit ids to top-level transform roots (deduping and omitting descendants
                // whose transform-inheriting ancestor is also in ids, C-15.1 / C3-04).
                std::unordered_set<u32> added;
                for (EntityId id : *explicitIds) {
                    if (!added.insert(id.raw).second) continue;
                    bool hasSelectedAnc = false;
                    EntityId cur = scene.parentOf(id);
                    while (cur.isValid() && scene.isAlive(cur)) {
                        if (scene.kinds()[scene.toDense(cur)] == EntityKind::Cloner) break;
                        if (seenExplicit.contains(cur.raw)) { hasSelectedAnc = true; break; }
                        cur = scene.parentOf(cur);
                    }
                    if (!hasSelectedAnc) roots.push_back(id);
                }
            } else {
                roots = scene.selectedTransformRoots();
            }
            if (roots.empty()) return {false, "No entities selected"};

            bool worldSpace = explicitIds ? true : !liveObj;
            if (const auto* coords = CommandBus::getArg<std::string>(args, "coordinates"); coords && !coords->empty()) {
                const std::string c = toLowerCopy(*coords);
                if (c == "object") worldSpace = false;
                else if (c == "world") worldSpace = true;
                else return {false, "coordinates must be 'world' or 'object'"};
            }

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto aboutPivot = [](const Mat4d& m, Vec3d pivot) -> Mat4d {
                return Mat4d::mulAffine(Mat4d::translation(pivot),
                       Mat4d::mulAffine(m, Mat4d::translation(-pivot)));
            };

            const u32 leadSl = scene.toDense(roots[0]);
            const Mat4d leadWorld = scene.worldTransforms()[leadSl];
            const Mat4d leadFrame = Mat4d::mulAffine(leadWorld, scene.localPivots()[leadSl]);
            const u32 leadParentSl = scene.parentSlots()[leadSl];
            Mat4d ref = Mat4d::identity();
            if (!worldSpace && leadParentSl != kInvalidU32 && scene.kinds()[leadParentSl] != EntityKind::Cloner) {
                const Mat4d& pw = scene.worldTransforms()[leadParentSl];
                ref = Mat4d::polarDecomposeBasis(pw);
                ref.m[12] = pw.m[12]; ref.m[13] = pw.m[13]; ref.m[14] = pw.m[14];
            }
            const Mat4d refInv = Mat4d::inverseAffine(ref);
            const Mat4d relFrame = Mat4d::mulAffine(refInv, leadFrame);
            const Vec3d pivotW = leadFrame.translationVec();
            const Vec3d curPosMm = relFrame.translationVec() * 1000.0;
            const Mat4d curRotR  = Mat4d::polarDecomposeBasis(relFrame);

            auto makeBasis = [&]() -> Mat4d {
                const Mat4d curF = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
                Mat4d b = worldSpace ? Mat4d::identity() : Mat4d::polarDecomposeBasis(curF);
                b.m[12] = b.m[13] = b.m[14] = 0.0;
                return b;
            };
            const Mat4d basis = makeBasis();

            auto measureSizeMm = [&](const Mat4d& measBasis) -> Vec3d {
                const Mat4d bInv = Mat4d::inverseAffine(measBasis);
                Vec3d bmin{ 1e30,  1e30,  1e30};
                Vec3d bmax{-1e30, -1e30, -1e30};
                bool any = false;
                std::unordered_set<u32> subRaws, occOwners;
                std::vector<EvaluatedOccurrence> freshOccs;
                for (EntityId eid : roots) {
                    for (EntityId desc : scene.subtreeOf(eid)) {
                        if (!scene.isAlive(desc)) continue;
                        subRaws.insert(desc.raw);
                        const EntityKind dk = scene.kinds()[scene.toDense(desc)];
                        if (dk == EntityKind::Cloner || dk == EntityKind::Instance || dk == EntityKind::Symmetry) {
                            scene.collectGeneratorOccurrencesFor(desc, freshOccs);
                        }
                    }
                }
                for (const auto& occ : freshOccs) {
                    if (!subRaws.contains(occ.ownerId.raw)) continue;
                    if (meshes && occ.meshIndex < meshes->size() && !(*meshes)[occ.meshIndex].positions.empty()) {
                        occOwners.insert(occ.ownerId.raw);
                        const Mat4d m = Mat4d::mulAffine(bInv, occ.world);
                        for (const Vec3f& p : (*meshes)[occ.meshIndex].positions) {
                            const Vec3d q = m.transformPoint({p.x, p.y, p.z});
                            bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                            bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                            any = true;
                        }
                    }
                }
                auto consumedBySelectedGen = [&](EntityId desc) -> bool {
                    EntityId cur = scene.parentOf(desc);
                    while (cur.isValid() && scene.isAlive(cur)) {
                        if (occOwners.contains(cur.raw)) {
                            const EntityKind pk = scene.kinds()[scene.toDense(cur)];
                            if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                                pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                                return true;
                            }
                        }
                        cur = scene.parentOf(cur);
                    }
                    return false;
                };
                for (EntityId eid : roots) {
                    for (EntityId desc : scene.subtreeOf(eid)) {
                        if (!scene.isAlive(desc) || occOwners.contains(desc.raw) || consumedBySelectedGen(desc)) continue;
                        const u32 sl = scene.toDense(desc);
                        const Mat4d m = Mat4d::mulAffine(bInv, scene.worldTransforms()[sl]);
                        const u32 mi = scene.meshIndices()[sl];
                        if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                            for (const Vec3f& p : (*meshes)[mi].positions) {
                                const Vec3d q = m.transformPoint({p.x, p.y, p.z});
                                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                                any = true;
                            }
                        } else if (const auto* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                            for (const auto& v : sd->cage.vertices) {
                                const Vec3d q = m.transformPoint(v.pos);
                                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                                any = true;
                            }
                        }
                    }
                }
                if (any) return (bmax - bmin) * 1000.0;
                return Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]).columnLengths() * 1000.0;
            };

            const Vec3d curSizeMm = measureSizeMm(basis);
            bool hasStretch = false;
            f64 stretchFactors[3] = {1.0, 1.0, 1.0};
            Mat4d postDeltaW = Mat4d::identity();

            if (reqSz) {
                const f64 reqArr[3] = {reqSz->x, reqSz->y, reqSz->z};
                const f64 curArr[3] = {curSizeMm.x, curSizeMm.y, curSizeMm.z};
                for (int k = 0; k < 3; ++k) {
                    if (curArr[k] > 1e-9) {
                        if (reqArr[k] <= 1e-9) return {false, "Size is below minimum for non-flat dimension"};
                        stretchFactors[k] = reqArr[k] / curArr[k];
                        hasStretch = true;
                    } else {
                        if (std::abs(reqArr[k]) > 1e-9) return {false, "Cannot scale a zero-thickness dimension"};
                        stretchFactors[k] = 1.0;
                    }
                }
            }
            if (reqRot) {
                const Vec3d reqRad = (*reqRot) * (kPiD / 180.0);
                const Mat4d reqR = Mat4d::trs({0, 0, 0}, reqRad, {1, 1, 1});
                const Mat4d relDeltaR = Mat4d::mulAffine(reqR, Mat4d::inverseAffine(curRotR));
                Mat4d refR = Mat4d::polarDecomposeBasis(ref);
                refR.m[12] = refR.m[13] = refR.m[14] = 0.0;
                const Mat4d worldDeltaR = Mat4d::mulAffine(refR, Mat4d::mulAffine(relDeltaR, Mat4d::inverseAffine(refR)));
                postDeltaW = Mat4d::mulAffine(aboutPivot(worldDeltaR, pivotW), postDeltaW);
            }
            if (reqPos) {
                const Vec3d dPosM = ref.transformVector((*reqPos - curPosMm) * 0.001);
                postDeltaW = Mat4d::mulAffine(Mat4d::translation(dPosM), postDeltaW);
            }

            if (std::abs(postDeltaW.determinant3x3()) < 1e-24) return {false, "Transform is not invertible"};

            auto isIdentityMat = [](const Mat4d& m) -> bool {
                const Mat4d idM = Mat4d::identity();
                for (int i = 0; i < 16; ++i) {
                    if (std::abs(m.m[i] - idM.m[i]) > 1e-12) return false;
                }
                return true;
            };
            auto framesAlmostEq = [](const Mat4d& a, const Mat4d& b) -> bool {
                for (int i = 0; i < 16; ++i) {
                    const f64 tol = 1e-12 * std::max({1.0, std::abs(a.m[i]), std::abs(b.m[i])});
                    if (std::abs(a.m[i] - b.m[i]) > tol) return false;
                }
                return true;
            };
            const bool anyStretch = hasStretch &&
                                    (std::abs(stretchFactors[0] - 1.0) > 1e-12 ||
                                     std::abs(stretchFactors[1] - 1.0) > 1e-12 ||
                                     std::abs(stretchFactors[2] - 1.0) > 1e-12);
            const bool netNoop = !anyStretch && isIdentityMat(postDeltaW);

            struct StagedTransformEdit {
                EntityId   id;
                bool       editPivot = false;
                SceneFrame before{};
                Mat4d      after{};
                SceneFrame beforePiv{};
                Mat4d      afterPiv{};
                Guid128    guid{};
            };
            std::vector<StagedTransformEdit> staged;
            std::unordered_map<u32, Mat4d> stagedRootWorld;
            if (!netNoop) {
                staged.reserve(roots.size());
                for (EntityId id : roots) {
                    const u32 sl = scene.toDense(id);
                    const auto before = scene.localFrames()[sl];
                    const auto beforePiv = scene.pivotFrames()[sl];
                    const Mat4d beforeW = scene.worldTransforms()[sl];
                    if (editPivot) {
                        const Mat4d invBeforeW = Mat4d::inverseAffine(beforeW);
                        if (!mat4dAllFinite(invBeforeW)) return {false, "Transform overflows finite range"};
                        const Mat4d pivWNew = Mat4d::mulAffine(postDeltaW, Mat4d::mulAffine(beforeW, beforePiv.metres()));
                        const Mat4d afterPiv = Mat4d::mulAffine(invBeforeW, pivWNew);
                        if (!sceneFrameMatFinite(pivWNew) || !sceneFrameMatFinite(afterPiv)) {
                            return {false, "Transform overflows finite range"};
                        }
                        if (framesAlmostEq(beforePiv.metres(), afterPiv)) continue;
                        staged.push_back({id, true, before, before.metres(), beforePiv, afterPiv, scene.guids()[sl]});
                    } else {
                        const u32 pSlot = scene.parentSlots()[sl];
                        const Mat4d parentW = (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner)
                                                  ? scene.worldTransforms()[pSlot]
                                                  : Mat4d::identity();
                        const Mat4d invParentW = Mat4d::inverseAffine(parentW);
                        if (!mat4dAllFinite(invParentW)) return {false, "Transform overflows finite range"};
                        Mat4d newW = beforeW;
                        if (anyStretch) {
                            for (int k = 0; k < 3; ++k) {
                                if (std::abs(stretchFactors[k] - 1.0) > 1e-12) {
                                    const Vec3d ax{basis.m[k * 4], basis.m[k * 4 + 1], basis.m[k * 4 + 2]};
                                    newW = Mat4d::applyStretchAbout(newW, ax, stretchFactors[k], pivotW);
                                }
                            }
                        }
                        newW = Mat4d::mulAffine(postDeltaW, newW);
                        const Mat4d after = Mat4d::mulAffine(invParentW, newW);
                        if (!sceneFrameMatFinite(newW) || !sceneFrameMatFinite(after)) {
                            return {false, "Transform overflows finite range"};
                        }
                        if (framesAlmostEq(before.metres(), after)) continue;
                        stagedRootWorld.emplace(id.raw, newW);
                        staged.push_back({id, false, before, after, beforePiv, beforePiv.metres(), scene.guids()[sl]});
                    }
                }
                // Verify all affected descendants (not crossing Cloner boundaries) stay finite in metres & packedMm.
                for (const auto& s : staged) {
                    if (!s.editPivot && !descendantsWorldFinite(scene, s.id, stagedRootWorld.at(s.id.raw))) {
                        return {false, "Transform overflows finite range"};
                    }
                }
            }

            TransformDeltaEntry entry{};
            for (const auto& s : staged) {
                if (s.editPivot) {
                    scene.setLocalPivot(s.id, s.afterPiv);
                    entry.items.push_back({s.id, s.before, s.before, s.beforePiv, s.afterPiv, true, s.guid});
                } else {
                    scene.setLocalTransform(s.id, s.after);
                    entry.items.push_back({s.id, s.before, s.after, s.beforePiv, s.beforePiv, false, s.guid});
                }
            }
            if (!entry.items.empty()) scene.commitTransformDelta(std::move(entry));
            scene.evaluateHierarchy(jobs);

            const auto afterRel = scene.objectFrameMm(leadSl, !worldSpace);
            const auto outPos = afterRel.translationVec();
            const Vec3d outRot = Mat4d::extractEulerXYZ(afterRel) * (180.0 / kPiD);
            const Vec3d outSz  = measureSizeMm(makeBasis());
            std::ostringstream oss;
            oss.precision(std::numeric_limits<f64>::max_digits10);
            oss << "{\"position\":[" << outPos.x << "," << outPos.y << "," << outPos.z << "]"
                << ",\"rotation\":[" << outRot.x << "," << outRot.y << "," << outRot.z << "]"
                << ",\"size\":[" << outSz.x << "," << outSz.y << "," << outSz.z << "]}";
            return {true, oss.str(), roots[0]};
        });

    bus.registerCommand(
        {"transform.set", "Set absolute channel (position|rotation|size) axis (0|1|2) value on entities or components (1 Undo)",
         {{"ids", ArgType::EntityList, false}, {"channel", ArgType::String, true}, {"axis", ArgType::Int, true},
          {"value", ArgType::Double, true}, {"coordinates", ArgType::String, false}}},
        [&scene, meshes, state, readDouble, resolveEditableSpline, captureCompSel, commitMeshUndo](const CommandArgs& args) -> CommandResult {
            const auto* explicitIds = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool livePivot = state->viewport.isPivotEdit ? state->viewport.isPivotEdit() : state->pivotEdit;
            const bool liveObj   = state->viewport.isObjectCoords ? state->viewport.isObjectCoords() : (state->coordSpace == "object");
            const bool editPivot = !explicitIds && livePivot;
            std::vector<EntityId> roots;
            if (explicitIds) {
                std::unordered_set<u32> requested;
                for (EntityId id : *explicitIds) {
                    if (!scene.isAlive(id)) return {false, "Entity not alive"};
                    if (!requested.insert(id.raw).second) return {false, "Provide distinct transform targets"};
                }
                for (EntityId id : *explicitIds) {
                    EntityId parent = scene.parentOf(id);
                    while (parent.isValid() && scene.isAlive(parent)) {
                        if (scene.kinds()[scene.toDense(parent)] == EntityKind::Cloner) {
                            parent = EntityId::invalid();
                            break;
                        }
                        if (requested.contains(parent.raw)) break;
                        parent = scene.parentOf(parent);
                    }
                    if (!parent.isValid()) roots.push_back(id);
                }
            } else {
                roots = scene.selectedTransformRoots();
            }
            if (roots.empty()) return {false, "No entities selected"};
            const std::string ch = toLowerCopy(*CommandBus::getArg<std::string>(args, "channel"));
            const i64 axis = static_cast<i64>(std::llround(readDouble(args, "axis", -1.0)));
            const f64 val  = readDouble(args, "value", 0.0);
            if (axis < 0 || axis > 2) return {false, "axis must be 0, 1, or 2"};
            if (!std::isfinite(val)) return {false, "value must be finite"};
            if (ch != "position" && ch != "rotation" && ch != "size" && ch != "scale") {
                return {false, "channel must be position, rotation, or size"};
            }
            if (editPivot && (ch == "size" || ch == "scale")) {
                return {false, "Cannot scale size while Pivot Edit is active"};
            }
            bool worldSpace = explicitIds || !liveObj;
            if (const auto* coords = CommandBus::getArg<std::string>(args, "coordinates"); coords && !coords->empty()) {
                const std::string c = toLowerCopy(*coords);
                if (c == "object") worldSpace = false;
                else if (c == "world") worldSpace = true;
                else return {false, "coordinates must be 'world' or 'object'"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            // Component-mode transform (editable Mesh or Spline) with single-vertex Move Auto-Weld!
            const std::string liveMode = getLiveSelectionMode(state);
            if (!explicitIds && !editPivot && liveMode != "object" && !state->selectedComponents.empty() && roots.size() == 1u) {
                const EntityId compOwner = roots[0];
                const u32 cSl = scene.toDense(compOwner);
                const EntityKind ck = scene.kinds()[cSl];
                const Mat4d worldM = scene.worldTransforms()[cSl];
                const Mat4d invWorldM = Mat4d::inverseAffine(worldM);

                // Case 1: Editable polygon Mesh component transform
                if (ck == EntityKind::Mesh && meshes) {
                    const u32 mi = scene.meshIndices()[cSl];
                    if (mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                        CanonicalMesh& cm = (*meshes)[mi];
                        const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                        const u32 nVerts = topo.logicalVertexCount();
                        const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                        mesh_edit::ComponentSelection csel{};
                        csel.meshIndex = mi;
                        const mesh_edit::EditMode em =
                            (liveMode == "vertex") ? mesh_edit::EditMode::Vertex
                          : (liveMode == "edge") ? mesh_edit::EditMode::Edge
                                                 : mesh_edit::EditMode::Polygon;
                        for (const auto& tok : state->selectedComponents) {
                            if (em == mesh_edit::EditMode::Edge) {
                                const size_t col = tok.find(':');
                                if (col != std::string::npos) {
                                    const long a = std::strtol(tok.substr(0, col).c_str(), nullptr, 10);
                                    const long b = std::strtol(tok.substr(col + 1).c_str(), nullptr, 10);
                                    if (a >= 0 && b >= 0 && a != b && static_cast<u32>(a) < nVerts && static_cast<u32>(b) < nVerts) {
                                        csel.edges.push_back(mesh_edit::EdgeKey::make(static_cast<u32>(a), static_cast<u32>(b)));
                                    }
                                }
                            } else {
                                char* ep = nullptr;
                                const long idx = std::strtol(tok.c_str(), &ep, 10);
                                if (ep && *ep == '\0' && idx >= 0) {
                                    if (em == mesh_edit::EditMode::Vertex && static_cast<u32>(idx) < nVerts) csel.vertices.push_back(static_cast<u32>(idx));
                                    else if (em == mesh_edit::EditMode::Polygon && static_cast<u32>(idx) < nTris) csel.faces.push_back(static_cast<u32>(idx));
                                }
                            }
                        }
                        const auto affectedVerts = csel.affectedLogicalVertices(cm, topo, em);
                        if (!affectedVerts.empty()) {
                            const Mat4d objBasis = Mat4d::polarDecomposeBasis(worldM);
                            const Mat4d invObjBasis = Mat4d::inverseAffine(objBasis);
                            Vec3d bmin{ 1e30,  1e30,  1e30}, bmax{-1e30, -1e30, -1e30};
                            Vec3d lmin{ 1e30,  1e30,  1e30}, lmax{-1e30, -1e30, -1e30};
                            for (u32 lv : affectedVerts) {
                                const Vec3f& lp = topo.logicalPositions[lv];
                                const Vec3d lpD{lp.x, lp.y, lp.z};
                                lmin.x = std::min(lmin.x, lpD.x); lmin.y = std::min(lmin.y, lpD.y); lmin.z = std::min(lmin.z, lpD.z);
                                lmax.x = std::max(lmax.x, lpD.x); lmax.y = std::max(lmax.y, lpD.y); lmax.z = std::max(lmax.z, lpD.z);
                                const Vec3d wPos = worldM.transformPoint(lpD);
                                const Vec3d bp = worldSpace ? wPos : invObjBasis.transformVector(wPos);
                                bmin.x = std::min(bmin.x, bp.x); bmin.y = std::min(bmin.y, bp.y); bmin.z = std::min(bmin.z, bp.z);
                                bmax.x = std::max(bmax.x, bp.x); bmax.y = std::max(bmax.y, bp.y); bmax.z = std::max(bmax.z, bp.z);
                            }
                            const Vec3d centerB = (bmin + bmax) * 0.5;
                            const Vec3d centerW = worldSpace ? centerB : objBasis.transformVector(centerB);
                            const Vec3d centerPosM = worldSpace ? centerB : (lmin + lmax) * 0.5;
                            const Vec3d curPosMm = centerPosM * 1000.0;
                            const Vec3d curSzMm  = (bmax - bmin) * 1000.0;

                            Mat4d localDelta = Mat4d::identity();
                            bool isNoOp = false;
                            if (ch == "position") {
                                Vec3d reqPos = curPosMm;
                                if (axis == 0) reqPos.x = val; else if (axis == 1) reqPos.y = val; else reqPos.z = val;
                                const Vec3d dM = (reqPos - curPosMm) * 0.001;
                                if (length(dM) <= 1e-12) isNoOp = true;
                                else {
                                    const Mat4d dW = worldSpace ? Mat4d::translation(dM)
                                                                : Mat4d::mulAffine(worldM, Mat4d::mulAffine(Mat4d::translation(dM), invWorldM));
                                    localDelta = Mat4d::mulAffine(invWorldM, Mat4d::mulAffine(dW, worldM));
                                }
                            } else if (ch == "rotation") {
                                if (std::abs(val) <= 1e-12) isNoOp = true;
                                else {
                                    Vec3d rad{0.0, 0.0, 0.0};
                                    if (axis == 0) rad.x = val * (kPiD / 180.0);
                                    else if (axis == 1) rad.y = val * (kPiD / 180.0);
                                    else rad.z = val * (kPiD / 180.0);
                                    const Mat4d rotM = Mat4d::trs({0, 0, 0}, rad, {1, 1, 1});
                                    const Mat4d rotW = worldSpace ? rotM
                                                                  : Mat4d::mulAffine(objBasis, Mat4d::mulAffine(rotM, invObjBasis));
                                    const Mat4d dW = Mat4d::mulAffine(Mat4d::translation(centerW),
                                                     Mat4d::mulAffine(rotW, Mat4d::translation(centerW * -1.0)));
                                    localDelta = Mat4d::mulAffine(invWorldM, Mat4d::mulAffine(dW, worldM));
                                }
                            } else {
                                const f64 curExt = (axis == 0) ? curSzMm.x : ((axis == 1) ? curSzMm.y : curSzMm.z);
                                if (curExt <= 1e-9) {
                                    if (std::abs(val) > 1e-9) return {false, "Cannot scale a zero-thickness dimension"};
                                    isNoOp = true;
                                } else {
                                    if (val <= 1e-9) return {false, "Size is below minimum for non-flat dimension"};
                                    const f64 ratio = val / curExt;
                                    if (std::abs(ratio - 1.0) <= 1e-12) isNoOp = true;
                                    else {
                                        const Vec3d ax = worldSpace
                                            ? Vec3d{axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0}
                                            : Vec3d{objBasis.m[axis * 4], objBasis.m[axis * 4 + 1], objBasis.m[axis * 4 + 2]};
                                        const Mat4d dW = Mat4d::applyStretchAbout(Mat4d::identity(), ax, ratio, centerW);
                                        localDelta = Mat4d::mulAffine(invWorldM, Mat4d::mulAffine(dW, worldM));
                                    }
                                }
                            }

                            if (!isNoOp) {
                                const CompSelSnap beforeSel = captureCompSel();
                                CanonicalMesh before = cm;
                                CanonicalMesh working = before;
                                std::optional<std::vector<MaterialFaceTag>> beforeMatTags;
                                if (const auto* curTags = scene.materialTags(compOwner); curTags && !curTags->empty()) {
                                    beforeMatTags = *curTags;
                                }
                                const std::vector<Vec3f> beforePositions = working.positions;
                                const bool singleVertMove = (ch == "position" && em == mesh_edit::EditMode::Vertex && csel.vertices.size() == 1u);
                                std::vector<u32> movedAliases;
                                if (singleVertMove) movedAliases = topo.logicalToAliases[csel.vertices[0]];

                                if (!mat4dAllFinite(localDelta)) {
                                    return {false, "Component transform overflowed Float32 range", {}, "INVALID_ARGUMENT"};
                                }
                                for (u32 lv : affectedVerts) {
                                    if (lv >= topo.logicalToAliases.size()) continue;
                                    for (u32 aliasIdx : topo.logicalToAliases[lv]) {
                                        if (aliasIdx >= beforePositions.size()) continue;
                                        const Vec3f bp = beforePositions[aliasIdx];
                                        const Vec3f nf = localDelta.transformPoint({bp.x, bp.y, bp.z}).toFloat();
                                        if (!std::isfinite(nf.x) || !std::isfinite(nf.y) || !std::isfinite(nf.z)) {
                                            return {false, "Component transform overflowed Float32 range", {}, "INVALID_ARGUMENT"};
                                        }
                                    }
                                }
                                mesh_edit::applyLogicalVertexDelta(working, topo, affectedVerts, beforePositions, localDelta);
                                for (const Vec3f& wp : working.positions) {
                                    if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z)) {
                                        return {false, "Component transform overflowed Float32 range", {}, "INVALID_ARGUMENT"};
                                    }
                                }
                                working.recomputeBounds();
                                if (!std::isfinite(working.sphere.r) || !std::isfinite(working.sphere.x) ||
                                    !std::isfinite(working.sphere.y) || !std::isfinite(working.sphere.z)) {
                                    return {false, "Component transform overflowed Float32 range", {}, "INVALID_ARGUMENT"};
                                }

                                if (singleVertMove) {
                                    const f32 weldTol = std::max(working.sphere.r * 1e-4f, 1e-4f);
                                    std::vector<u32> oldToNewTri;
                                    const u32 destLv = mesh_edit::autoWeldSingleVertex(working, csel.vertices[0], weldTol, movedAliases, &oldToNewTri);
                                    if (destLv != kInvalidU32) {
                                        state->selectedComponents = {std::to_string(destLv)};
                                        if (!oldToNewTri.empty() && beforeMatTags.has_value()) {
                                            std::vector<i32> srcMap(working.indices.size() / 3u, -1);
                                            for (size_t oldFi = 0; oldFi < oldToNewTri.size(); ++oldFi) {
                                                const u32 nfi = oldToNewTri[oldFi];
                                                if (nfi < srcMap.size()) srcMap[nfi] = static_cast<i32>(oldFi);
                                            }
                                            scene.remapEntityMaterialFaceTagsBySourceFaces(compOwner, srcMap);
                                        }
                                    }
                                }
                                mesh_edit::recomputeCreaseNormalsPreservingUvs(working);
                                working.recomputeBounds();
                                u32 targetMi = mi;
                                if (isMeshSlotShared(scene, compOwner, mi)) {
                                    targetMi = static_cast<u32>(meshes->size());
                                    meshes->push_back(std::move(working));
                                } else {
                                    (*meshes)[mi] = std::move(working);
                                }
                                scene.setMeshIndex(compOwner, targetMi, (*meshes)[targetMi].sphere);
                                commitMeshUndo(compOwner, targetMi, std::move(before), "Transform Component",
                                               beforeSel, captureCompSel(), std::move(beforeMatTags), true, mi);
                            }
                            Vec3d outPos = curPosMm;
                            if (ch == "position") { if (axis == 0) outPos.x = val; else if (axis == 1) outPos.y = val; else outPos.z = val; }
                            std::ostringstream oss;
                            oss.precision(12);
                            oss << "{\"position\":[" << outPos.x << "," << outPos.y << "," << outPos.z << "]"
                                << ",\"rotation\":[0,0,0]"
                                << ",\"size\":[" << curSzMm.x << "," << curSzMm.y << "," << curSzMm.z << "]}";
                            return {true, oss.str(), compOwner};
                        }
                    }
                }

                // Case 2: Editable Spline component transform (with single-vertex Auto-Weld preserving curved lobes!)
                const auto [splineEid, curSd] = resolveEditableSpline(compOwner);
                if (curSd != nullptr && (ck == EntityKind::Spline || ck == EntityKind::SplinePatch)) {
                    const u32 spSl = scene.toDense(splineEid);
                    const Mat4d spWorldM = scene.worldTransforms()[spSl];
                    const Mat4d spInvWorldM = Mat4d::inverseAffine(spWorldM);
                    const auto& cage = curSd->cage;
                    spline_edit::SplineSelection ssel{};
                    for (const auto& tok : state->selectedComponents) {
                        if (liveMode == "vertex") {
                            for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
                                const std::string vk = cage.vertices[vi].id.empty() ? ("v" + std::to_string(vi)) : cage.vertices[vi].id;
                                if (vk == tok || std::to_string(vi) == tok) { ssel.vertices.push_back(vi); break; }
                            }
                        } else if (liveMode == "edge") {
                            for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                                const std::string sk = cage.segments[si].id.empty() ? ("e" + std::to_string(si)) : cage.segments[si].id;
                                if (sk == tok || std::to_string(si) == tok) { ssel.segments.push_back(si); break; }
                            }
                        }
                    }
                    const auto affVerts = ssel.affectedVertices(cage);
                    if (!affVerts.empty()) {
                        Vec3d bmin{ 1e30,  1e30,  1e30}, bmax{-1e30, -1e30, -1e30};
                        for (u32 vi : affVerts) {
                            const Vec3d wp = worldSpace ? spWorldM.transformPoint(cage.vertices[vi].pos) : cage.vertices[vi].pos;
                            bmin.x = std::min(bmin.x, wp.x); bmin.y = std::min(bmin.y, wp.y); bmin.z = std::min(bmin.z, wp.z);
                            bmax.x = std::max(bmax.x, wp.x); bmax.y = std::max(bmax.y, wp.y); bmax.z = std::max(bmax.z, wp.z);
                        }
                        const Vec3d centerM = (bmin + bmax) * 0.5;
                        const Vec3d centerW = worldSpace ? centerM : spWorldM.transformPoint(centerM);
                        const Vec3d curPosMm = centerM * 1000.0;
                        const Vec3d curSzMm  = (bmax - bmin) * 1000.0;

                        Mat4d localDelta = Mat4d::identity();
                        bool isNoOp = false;
                        if (ch == "position") {
                            Vec3d reqPos = curPosMm;
                            if (axis == 0) reqPos.x = val; else if (axis == 1) reqPos.y = val; else reqPos.z = val;
                            const Vec3d dM = (reqPos - curPosMm) * 0.001;
                            if (length(dM) <= 1e-12) isNoOp = true;
                            else {
                                const Mat4d dW = worldSpace ? Mat4d::translation(dM)
                                                            : Mat4d::mulAffine(spWorldM, Mat4d::mulAffine(Mat4d::translation(dM), spInvWorldM));
                                localDelta = Mat4d::mulAffine(spInvWorldM, Mat4d::mulAffine(dW, spWorldM));
                            }
                        } else if (ch == "rotation") {
                            if (std::abs(val) <= 1e-12) isNoOp = true;
                            else {
                                Vec3d rad{0.0, 0.0, 0.0};
                                if (axis == 0) rad.x = val * (kPiD / 180.0);
                                else if (axis == 1) rad.y = val * (kPiD / 180.0);
                                else rad.z = val * (kPiD / 180.0);
                                const Mat4d rotM = Mat4d::trs({0, 0, 0}, rad, {1, 1, 1});
                                const Mat4d dW = Mat4d::mulAffine(Mat4d::translation(centerW),
                                                 Mat4d::mulAffine(rotM, Mat4d::translation(centerW * -1.0)));
                                localDelta = Mat4d::mulAffine(spInvWorldM, Mat4d::mulAffine(dW, spWorldM));
                            }
                        } else {
                            const f64 curExt = (axis == 0) ? curSzMm.x : ((axis == 1) ? curSzMm.y : curSzMm.z);
                            if (curExt <= 1e-9) {
                                if (std::abs(val) > 1e-9) return {false, "Cannot scale a zero-thickness dimension"};
                                isNoOp = true;
                            } else {
                                if (val <= 1e-9) return {false, "Size is below minimum for non-flat dimension"};
                                const f64 ratio = val / curExt;
                                if (std::abs(ratio - 1.0) <= 1e-12) isNoOp = true;
                                else {
                                    Vec3d ax{axis == 0 ? 1.0 : 0.0, axis == 1 ? 1.0 : 0.0, axis == 2 ? 1.0 : 0.0};
                                    const Mat4d dW = Mat4d::applyStretchAbout(Mat4d::identity(), ax, ratio, centerW);
                                    localDelta = Mat4d::mulAffine(spInvWorldM, Mat4d::mulAffine(dW, spWorldM));
                                }
                            }
                        }

                        if (!isNoOp) {
                            const CompSelSnap beforeSel = captureCompSel();
                            const EntityKind beforeSpKind = scene.kinds()[spSl];
                            std::optional<parametric::ParamSplineDesc> beforeSpParamDesc;
                            if (beforeSpKind == EntityKind::ParamSpline) {
                                if (const auto* pd = scene.paramSplineDesc(splineEid)) beforeSpParamDesc = *pd;
                            }
                            const SplineNodeData beforeSd = *curSd;
                            SplineNodeData nextSd = beforeSd;
                            std::vector<Vec3d> beforeVerts;
                            beforeVerts.reserve(nextSd.cage.vertices.size());
                            for (const auto& v : nextSd.cage.vertices) beforeVerts.push_back(v.pos);
                            std::vector<spline_edit::HandlePair> beforeHandles;
                            beforeHandles.reserve(nextSd.cage.segments.size());
                            for (const auto& s : nextSd.cage.segments) beforeHandles.push_back({s.ha, s.hb});

                            spline_edit::applySplineTransformDelta(nextSd.cage, ssel, beforeVerts, beforeHandles, localDelta, false);
                            for (const auto& sv : nextSd.cage.vertices) {
                                if (!std::isfinite(sv.pos.x) || !std::isfinite(sv.pos.y) || !std::isfinite(sv.pos.z)) {
                                    return {false, "Spline component transform produced non-finite coordinates", {}, "INVALID_ARGUMENT"};
                                }
                            }
                            for (const auto& sg : nextSd.cage.segments) {
                                if (!std::isfinite(sg.ha.x) || !std::isfinite(sg.ha.y) || !std::isfinite(sg.ha.z) ||
                                    !std::isfinite(sg.hb.x) || !std::isfinite(sg.hb.y) || !std::isfinite(sg.hb.z)) {
                                    return {false, "Spline component transform produced non-finite handles", {}, "INVALID_ARGUMENT"};
                                }
                            }

                            if (ch == "position" && liveMode == "vertex" && ssel.vertices.size() == 1u) {
                                const u32 destV = spline_edit::autoWeldSplineVertex(nextSd.cage, ssel.vertices[0]);
                                if (destV != kInvalidU32 && destV < nextSd.cage.vertices.size()) {
                                    state->selectedComponents = {nextSd.cage.vertices[destV].id};
                                }
                            }
                            scene.setSplineData(splineEid, nextSd, false);
                            scene.markCadDirty();
                            if (meshes && scene.hasCadGenerators()) {
                                std::vector<u32> reb;
                                scene.evaluateCadGenerators(*meshes, reb);
                            }
                            const CompSelSnap afterSel = captureCompSel();
                            auto restoreCompSelFn = makeRestoreCompSel(scene, state);
                            const Guid128 spGuid = scene.guids()[spSl];
                            HistoryEntry he{};
                            he.label = "Transform Spline Component";
                            HistoryCustomOp op{};
                            op.approxBytes = 2048u;
                            const SceneStore* origScene = &scene;
                            op.sceneUndoFn = [origScene, meshes, restoreCompSelFn, spGuid, beforeSd, beforeSpKind, beforeSpParamDesc, beforeSel](SceneStore& self) {
                                if (EntityId eid = self.findByGuid(spGuid); eid.isValid() && self.isAlive(eid)) {
                                    self.restoreSplineDataNoUndo(eid, beforeSd, beforeSpKind, beforeSpParamDesc);
                                    self.markCadDirty();
                                    if (&self == origScene && meshes && self.hasCadGenerators()) {
                                        std::vector<u32> reb;
                                        self.evaluateCadGenerators(*meshes, reb);
                                    }
                                }
                                restoreCompSelFn(self, beforeSel);
                            };
                            op.sceneRedoFn = [origScene, meshes, restoreCompSelFn, spGuid, nextSd, afterSel](SceneStore& self) {
                                if (EntityId eid = self.findByGuid(spGuid); eid.isValid() && self.isAlive(eid)) {
                                    self.setSplineData(eid, nextSd, false);
                                    self.markCadDirty();
                                    if (&self == origScene && meshes && self.hasCadGenerators()) {
                                        std::vector<u32> reb;
                                        self.evaluateCadGenerators(*meshes, reb);
                                    }
                                }
                                restoreCompSelFn(self, afterSel);
                            };
                            he.ops.push_back(std::move(op));
                            scene.commitHistory(std::move(he));
                        }
                        Vec3d outPos = curPosMm;
                        if (ch == "position") { if (axis == 0) outPos.x = val; else if (axis == 1) outPos.y = val; else outPos.z = val; }
                        std::ostringstream oss;
                        oss.precision(12);
                        oss << "{\"position\":[" << outPos.x << "," << outPos.y << "," << outPos.z << "]"
                            << ",\"rotation\":[0,0,0]"
                            << ",\"size\":[" << curSzMm.x << "," << curSzMm.y << "," << curSzMm.z << "]}";
                        return {true, oss.str(), compOwner};
                    }
                }
            }

            auto aboutPivot = [](const Mat4d& linearW, const Vec3d& pivotW) {
                return Mat4d::mulAffine(Mat4d::translation(pivotW),
                                        Mat4d::mulAffine(linearW, Mat4d::translation(pivotW * -1.0)));
            };

            const EntityId lead = roots[0];
            const u32 leadSl = scene.toDense(lead);
            const Mat4d leadFrame = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
            const u32 leadParentSl = scene.parentSlots()[leadSl];
            Mat4d ref = Mat4d::identity();
            if (!worldSpace && leadParentSl != kInvalidU32 && scene.kinds()[leadParentSl] != EntityKind::Cloner) {
                const Mat4d& pw = scene.worldTransforms()[leadParentSl];
                ref = Mat4d::polarDecomposeBasis(pw);
                ref.m[12] = pw.m[12]; ref.m[13] = pw.m[13]; ref.m[14] = pw.m[14];
            }
            const Mat4d refInv = Mat4d::inverseAffine(ref);
            const Mat4d relFrame = Mat4d::mulAffine(refInv, leadFrame);
            const Vec3d pivotW = leadFrame.translationVec();
            const Vec3d curPosMm = relFrame.translationVec() * 1000.0;
            const Mat4d curRotR  = Mat4d::polarDecomposeBasis(relFrame);

            auto makeBasis = [&]() -> Mat4d {
                const Mat4d curF = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
                Mat4d b = worldSpace ? Mat4d::identity() : Mat4d::polarDecomposeBasis(curF);
                b.m[12] = b.m[13] = b.m[14] = 0.0;
                return b;
            };
            const Mat4d basis = makeBasis();

            auto measureSizeMm = [&](const Mat4d& measBasis) -> Vec3d {
                const Mat4d bInv = Mat4d::inverseAffine(measBasis);
                Vec3d bmin{ 1e30,  1e30,  1e30};
                Vec3d bmax{-1e30, -1e30, -1e30};
                bool any = false;
                std::unordered_set<u32> subRaws, occOwners;
                std::vector<EvaluatedOccurrence> freshOccs;
                for (EntityId eid : roots) {
                    for (EntityId desc : scene.subtreeOf(eid)) {
                        if (!scene.isAlive(desc)) continue;
                        subRaws.insert(desc.raw);
                        const EntityKind dk = scene.kinds()[scene.toDense(desc)];
                        if (dk == EntityKind::Cloner || dk == EntityKind::Instance || dk == EntityKind::Symmetry) {
                            scene.collectGeneratorOccurrencesFor(desc, freshOccs);
                        }
                    }
                }
                for (const auto& occ : freshOccs) {
                    if (!subRaws.contains(occ.ownerId.raw)) continue;
                    if (meshes && occ.meshIndex < meshes->size() && !(*meshes)[occ.meshIndex].positions.empty()) {
                        occOwners.insert(occ.ownerId.raw);
                        const Mat4d m = Mat4d::mulAffine(bInv, occ.world);
                        for (const Vec3f& p : (*meshes)[occ.meshIndex].positions) {
                            const Vec3d q = m.transformPoint({p.x, p.y, p.z});
                            bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                            bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                            any = true;
                        }
                    }
                }
                auto consumedBySelectedGen = [&](EntityId desc) -> bool {
                    EntityId cur = scene.parentOf(desc);
                    while (cur.isValid() && scene.isAlive(cur)) {
                        if (occOwners.contains(cur.raw)) {
                            const EntityKind pk = scene.kinds()[scene.toDense(cur)];
                            if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                                pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                                return true;
                            }
                        }
                        cur = scene.parentOf(cur);
                    }
                    return false;
                };
                for (EntityId eid : roots) {
                    for (EntityId desc : scene.subtreeOf(eid)) {
                        if (!scene.isAlive(desc) || occOwners.contains(desc.raw) || consumedBySelectedGen(desc)) continue;
                        const u32 sl = scene.toDense(desc);
                        const Mat4d m = Mat4d::mulAffine(bInv, scene.worldTransforms()[sl]);
                        const u32 mi = scene.meshIndices()[sl];
                        if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                            for (const Vec3f& p : (*meshes)[mi].positions) {
                                const Vec3d q = m.transformPoint({p.x, p.y, p.z});
                                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                                any = true;
                            }
                        } else if (const auto* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                            for (const auto& v : sd->cage.vertices) {
                                const Vec3d q = m.transformPoint(v.pos);
                                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                                any = true;
                            }
                        }
                    }
                }
                if (any) return (bmax - bmin) * 1000.0;
                return Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]).columnLengths() * 1000.0;
            };

            Mat4d deltaW = Mat4d::identity();
            bool useStretch = false;
            Vec3d stretchAxis{1.0, 0.0, 0.0};
            f64 stretchRatio = 1.0;

            const bool position = ch == "position" && !editPivot && roots.size() == 1 &&
                                  scene.kinds()[leadSl] != EntityKind::Camera;
            if (position) {
                if (!scene.setObjectPositionMm(lead, static_cast<u32>(axis), val, !worldSpace, true))
                    return {false, "Invalid position or parent frame", {}, "INVALID_ARGUMENT"};
            } else if (ch == "position") {
                Vec3d reqPos = curPosMm;
                if (axis == 0) reqPos.x = val; else if (axis == 1) reqPos.y = val; else reqPos.z = val;
                const Vec3d dPosM = ref.transformVector((reqPos - curPosMm) * 0.001);
                deltaW = Mat4d::mulAffine(Mat4d::translation(dPosM), deltaW);
            } else if (ch == "rotation") {
                Vec3d reqDeg = Mat4d::extractEulerXYZ(relFrame) * (180.0 / kPiD);
                if (axis == 0) reqDeg.x = val; else if (axis == 1) reqDeg.y = val; else reqDeg.z = val;
                const Mat4d reqR = Mat4d::trs({0, 0, 0}, reqDeg * (kPiD / 180.0), {1, 1, 1});
                const Mat4d relDeltaR = Mat4d::mulAffine(reqR, Mat4d::inverseAffine(curRotR));
                Mat4d refR = Mat4d::polarDecomposeBasis(ref);
                refR.m[12] = refR.m[13] = refR.m[14] = 0.0;
                const Mat4d worldDeltaR = Mat4d::mulAffine(refR, Mat4d::mulAffine(relDeltaR, Mat4d::inverseAffine(refR)));
                deltaW = Mat4d::mulAffine(aboutPivot(worldDeltaR, pivotW), deltaW);
            } else {
                const Vec3d curSizeMm = measureSizeMm(basis);
                const f64 curExtent = (axis == 0) ? curSizeMm.x : ((axis == 1) ? curSizeMm.y : curSizeMm.z);
                f64 sfAxis = 1.0;
                if (curExtent > 1e-9) {
                    if (val <= 1e-9) return {false, "Size is below minimum for non-flat dimension"};
                    sfAxis = val / curExtent;
                } else {
                    if (std::abs(val) > 1e-9) return {false, "Cannot scale a zero-thickness dimension"};
                    sfAxis = 1.0;
                }
                stretchAxis  = {basis.m[axis * 4], basis.m[axis * 4 + 1], basis.m[axis * 4 + 2]};
                stretchRatio = sfAxis;
                useStretch   = true;
            }

            if (std::abs(deltaW.determinant3x3()) < 1e-24) return {false, "Transform is not invertible"};

            auto isIdentityMatS = [](const Mat4d& m) -> bool {
                const Mat4d idM = Mat4d::identity();
                for (int i = 0; i < 16; ++i) {
                    if (std::abs(m.m[i] - idM.m[i]) > 1e-12) return false;
                }
                return true;
            };
            auto framesAlmostEqS = [](const Mat4d& a, const Mat4d& b) -> bool {
                for (int i = 0; i < 16; ++i) {
                    const f64 tol = 1e-12 * std::max({1.0, std::abs(a.m[i]), std::abs(b.m[i])});
                    if (std::abs(a.m[i] - b.m[i]) > tol) return false;
                }
                return true;
            };
            const bool setNoop = useStretch ? (std::abs(stretchRatio - 1.0) <= 1e-12) : isIdentityMatS(deltaW);

            struct StagedSetEdit {
                EntityId   id;
                bool       editPivot = false;
                SceneFrame before{};
                Mat4d      after{};
                SceneFrame beforePiv{};
                Mat4d      afterPiv{};
                Guid128    guid{};
            };
            std::vector<StagedSetEdit> stagedSet;
            std::unordered_map<u32, Mat4d> stagedSetWorld;
            if (!position && !setNoop) {
                stagedSet.reserve(roots.size());
                for (EntityId id : roots) {
                    const u32 sl = scene.toDense(id);
                    const auto before = scene.localFrames()[sl];
                    const auto beforePiv = scene.pivotFrames()[sl];
                    const Mat4d beforeW = scene.worldTransforms()[sl];
                    if (editPivot) {
                        const Mat4d invBeforeW = Mat4d::inverseAffine(beforeW);
                        if (!mat4dAllFinite(invBeforeW)) return {false, "Transform overflows finite range"};
                        const Mat4d pivWNew = Mat4d::mulAffine(deltaW, Mat4d::mulAffine(beforeW, beforePiv.metres()));
                        const Mat4d afterPiv = Mat4d::mulAffine(invBeforeW, pivWNew);
                        if (!sceneFrameMatFinite(pivWNew) || !sceneFrameMatFinite(afterPiv)) {
                            return {false, "Transform overflows finite range"};
                        }
                        if (framesAlmostEqS(beforePiv.metres(), afterPiv)) continue;
                        stagedSet.push_back({id, true, before, before.metres(), beforePiv, afterPiv, scene.guids()[sl]});
                    } else {
                        const u32 pSlot = scene.parentSlots()[sl];
                        const Mat4d parentW = (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner)
                                                  ? scene.worldTransforms()[pSlot]
                                                  : Mat4d::identity();
                        const Mat4d invParentW = Mat4d::inverseAffine(parentW);
                        if (!mat4dAllFinite(invParentW)) return {false, "Transform overflows finite range"};
                        const Mat4d newW = useStretch
                                               ? Mat4d::applyStretchAbout(beforeW, stretchAxis, stretchRatio, pivotW)
                                               : Mat4d::mulAffine(deltaW, beforeW);
                        const Mat4d after = Mat4d::mulAffine(invParentW, newW);
                        if (!sceneFrameMatFinite(newW) || !sceneFrameMatFinite(after)) {
                            return {false, "Transform overflows finite range"};
                        }
                        if (framesAlmostEqS(before.metres(), after)) continue;
                        stagedSetWorld.emplace(id.raw, newW);
                        stagedSet.push_back({id, false, before, after, beforePiv, beforePiv.metres(), scene.guids()[sl]});
                    }
                }
                for (const auto& s : stagedSet) {
                    if (!s.editPivot && !descendantsWorldFinite(scene, s.id, stagedSetWorld.at(s.id.raw))) {
                        return {false, "Transform overflows finite range"};
                    }
                }
            }
            if (explicitIds) {
                scene.setSelectionWithPrimary(*explicitIds, explicitIds->front());
                setLiveSelectionMode(state, "object");
                state->selectionScope = "objects";
                state->selectedComponents.clear();
                state->pivotEdit = false;
                state->coordSpace = worldSpace ? "world" : "object";
            }

            TransformDeltaEntry entry{};
            for (const auto& s : stagedSet) {
                if (s.editPivot) {
                    scene.setLocalPivot(s.id, s.afterPiv);
                    entry.items.push_back({s.id, s.before, s.before, s.beforePiv, s.afterPiv, true, s.guid});
                } else {
                    scene.setLocalTransform(s.id, s.after);
                    entry.items.push_back({s.id, s.before, s.after, s.beforePiv, s.beforePiv, false, s.guid});
                }
            }
            if (!entry.items.empty()) scene.commitTransformDelta(std::move(entry));
            scene.evaluateHierarchy(jobs);

            const auto afterRel = scene.objectFrameMm(leadSl, !worldSpace);
            const auto outPos = afterRel.translationVec();
            const Vec3d outRot = Mat4d::extractEulerXYZ(afterRel) * (180.0 / kPiD);
            const Vec3d outSz  = measureSizeMm(makeBasis());
            std::ostringstream oss;
            oss.precision(std::numeric_limits<f64>::max_digits10);
            oss << "{\"position\":[" << outPos.x << "," << outPos.y << "," << outPos.z << "]"
                << ",\"rotation\":[" << outRot.x << "," << outRot.y << "," << outRot.z << "]"
                << ",\"size\":[" << outSz.x << "," << outSz.y << "," << outSz.z << "]}";
            return {true, oss.str(), roots[0]};
        });

    bus.registerCommand(
        {"transform.setLiveBatch",
         "High-rate non-Undo batch transform update for virtual controllers and live kinematics (mm/degrees).",
         {{"items", ArgType::Any, true}, {"coordinates", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto* itemsStr = CommandBus::getArg<std::string>(args, "items");
            if (!itemsStr || itemsStr->empty()) return {false, "items must be a non-empty JSON array"};
            std::string coords = "local";
            if (const auto* cArg = CommandBus::getArg<std::string>(args, "coordinates"); cArg && !cArg->empty()) {
                coords = toLowerCopy(*cArg);
                if (coords != "local" && coords != "world") return {false, "coordinates must be 'local' or 'world'"};
            }
            const bool worldSpace = (coords == "world");

            MiniJson itemsJ{};
            if (!parseMiniJsonValue(*itemsStr, itemsJ) || itemsJ.kind != MiniJson::Kind::Array ||
                itemsJ.arr.empty() || itemsJ.arr.size() > 4096u) {
                return {false, "items must be an array of 1..4096 transform items"};
            }

            auto readVec3 = [](const MiniJson* j, Vec3d& out) -> bool {
                if (!j || j->kind != MiniJson::Kind::Array || j->arr.size() != 3u) return false;
                for (size_t k = 0; k < 3u; ++k) {
                    if (j->arr[k].kind != MiniJson::Kind::Number || !std::isfinite(j->arr[k].nVal)) return false;
                }
                out = {j->arr[0].nVal, j->arr[1].nVal, j->arr[2].nVal};
                return true;
            };

            auto resolveIdToken = [&](const std::string& tok) -> EntityId {
                if (auto g = Guid128::fromHex(tok)) {
                    const EntityId eid = scene.findByGuid(*g);
                    if (eid.isValid() && scene.isAlive(eid)) return eid;
                }
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.names()[i] == tok) return scene.entityIds()[i];
                }
                return EntityId::invalid();
            };

            JobSystem jobs(1);
            if (worldSpace) scene.evaluateHierarchy(jobs);

            struct PlannedLiveItem {
                EntityId id;
                Mat4d    target;
            };
            std::vector<PlannedLiveItem> planned;
            planned.reserve(itemsJ.arr.size());

            for (const MiniJson& item : itemsJ.arr) {
                if (item.kind != MiniJson::Kind::Object) return {false, "Each item must be an object"};
                const MiniJson* idJ = item.get("id");
                if (!idJ || idJ->kind != MiniJson::Kind::String || idJ->sVal.empty()) {
                    return {false, "Each item requires a valid string id"};
                }
                const EntityId eid = resolveIdToken(idJ->sVal);
                if (!eid.isValid() || !scene.isAlive(eid)) {
                    return {false, "Unknown entity id: " + idJ->sVal};
                }
                const MiniJson* matJ = item.get("matrix");
                const MiniJson* posJ = item.get("position");
                const MiniJson* rotJ = item.get("rotation");
                const MiniJson* sclJ = item.get("scale");
                if (!matJ && !posJ && !rotJ && !sclJ) {
                    return {false, "Each item requires matrix, position, rotation, or scale"};
                }

                Mat4d target = Mat4d::identity();
                if (matJ) {
                    if (matJ->kind != MiniJson::Kind::Array || matJ->arr.size() != 16u) {
                        return {false, "matrix must be a 16-element numeric array"};
                    }
                    for (size_t k = 0; k < 16u; ++k) {
                        if (matJ->arr[k].kind != MiniJson::Kind::Number || !std::isfinite(matJ->arr[k].nVal)) {
                            return {false, "matrix elements must be finite numbers"};
                        }
                        target.m[k] = matJ->arr[k].nVal;
                    }
                    if (std::abs(target.m[3]) > 1e-9 || std::abs(target.m[7]) > 1e-9 ||
                        std::abs(target.m[11]) > 1e-9 || std::abs(target.m[15] - 1.0) > 1e-9) {
                        return {false, "matrix must be a valid column-major 4x4 affine matrix"};
                    }
                    // Canonical API translation is in mm; native SceneStore stores metres.
                    target.m[12] *= 0.001;
                    target.m[13] *= 0.001;
                    target.m[14] *= 0.001;
                    target.m[15] = 1.0;
                    if (std::abs(target.determinant3x3()) < 1e-24) {
                        return {false, "matrix must be invertible"};
                    }
                } else {
                    const u32 sl = scene.toDense(eid);
                    const Mat4d cur = worldSpace ? scene.computeLiveWorldTransform(sl) : scene.localTransforms()[sl];
                    Vec3d posM = cur.translationVec();
                    if (posJ) {
                        Vec3d posMm{};
                        if (!readVec3(posJ, posMm)) return {false, "position must be a finite 3-vector in mm"};
                        posM = posMm * 0.001;
                    }
                    if (!rotJ && !sclJ) {
                        // Position-only update preserves the exact 3x3 linear part (shear & reflection intact, C-52).
                        target = cur;
                        target.m[12] = posM.x;
                        target.m[13] = posM.y;
                        target.m[14] = posM.z;
                        target.m[15] = 1.0;
                    } else {
                        f64 sx = std::sqrt(cur.m[0]*cur.m[0] + cur.m[1]*cur.m[1] + cur.m[2]*cur.m[2]);
                        f64 sy = std::sqrt(cur.m[4]*cur.m[4] + cur.m[5]*cur.m[5] + cur.m[6]*cur.m[6]);
                        f64 sz = std::sqrt(cur.m[8]*cur.m[8] + cur.m[9]*cur.m[9] + cur.m[10]*cur.m[10]);
                        if (sx < 1e-12) sx = 1.0;
                        if (sy < 1e-12) sy = 1.0;
                        if (sz < 1e-12) sz = 1.0;
                        Vec3d sc{sx, sy, sz};
                        if (sclJ) {
                            if (!readVec3(sclJ, sc) || sc.x <= 0.0 || sc.y <= 0.0 || sc.z <= 0.0) {
                                return {false, "scale must be a 3-vector of positive finite numbers"};
                            }
                        }
                        Mat4d basis = Mat4d::polarDecomposeBasis(cur);
                        if (rotJ) {
                            Vec3d rotDeg{};
                            if (!readVec3(rotJ, rotDeg)) return {false, "rotation must be a finite 3-vector in degrees"};
                            basis = Mat4d::trs({0.0, 0.0, 0.0}, rotDeg * (kPiD / 180.0), {1.0, 1.0, 1.0});
                        }
                        target = Mat4d::identity();
                        target.m[0]  = basis.m[0]  * sc.x; target.m[1]  = basis.m[1]  * sc.x; target.m[2]  = basis.m[2]  * sc.x;
                        target.m[4]  = basis.m[4]  * sc.y; target.m[5]  = basis.m[5]  * sc.y; target.m[6]  = basis.m[6]  * sc.y;
                        target.m[8]  = basis.m[8]  * sc.z; target.m[9]  = basis.m[9]  * sc.z; target.m[10] = basis.m[10] * sc.z;
                        target.m[12] = posM.x;             target.m[13] = posM.y;             target.m[14] = posM.z;
                        target.m[15] = 1.0;
                    }
                    if (std::abs(target.determinant3x3()) < 1e-24) {
                        return {false, "Transform is not invertible"};
                    }
                }
                planned.push_back({eid, target});
            }

            // Stage and preflight all post-inverse local/world transforms (and descendants)
            // BEFORE mutating any entity, with ZERO Undo entries!
            // In world coordinates, stage ancestors before descendants so [parent, child] batches
            // compose against the updated parent world frame and never double-translate (C-52 / C-135).
            std::vector<size_t> applyOrder(planned.size());
            for (size_t i = 0; i < planned.size(); ++i) applyOrder[i] = i;
            if (planned.size() > 1u) {
                std::stable_sort(applyOrder.begin(), applyOrder.end(), [&](size_t a, size_t b) {
                    return scene.depths()[scene.toDense(planned[a].id)] < scene.depths()[scene.toDense(planned[b].id)];
                });
            }
            std::unordered_map<u32, Mat4d> stagedLocal;
            std::unordered_map<u32, Mat4d> stagedWorld;
            stagedLocal.reserve(planned.size());
            stagedWorld.reserve(planned.size());
            auto stagedWorldOf = [&](auto& self, u32 slot) -> Mat4d {
                const u32 raw = scene.entityIds()[slot].raw;
                if (auto wit = stagedWorld.find(raw); wit != stagedWorld.end()) return wit->second;
                const auto lit = stagedLocal.find(raw);
                const Mat4d loc = (lit != stagedLocal.end()) ? lit->second : scene.localTransforms()[slot];
                const u32 pSlot = scene.parentSlots()[slot];
                if (pSlot == kInvalidU32 || scene.kinds()[pSlot] == EntityKind::Cloner) return loc;
                return Mat4d::mulAffine(self(self, pSlot), loc);
            };
            for (size_t idx : applyOrder) {
                const auto& p = planned[idx];
                const u32 sl = scene.toDense(p.id);
                const u32 pSlot = scene.parentSlots()[sl];
                const Mat4d parentW = (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner)
                                          ? stagedWorldOf(stagedWorldOf, pSlot)
                                          : Mat4d::identity();
                if (worldSpace) {
                    const Mat4d invParent = Mat4d::inverseAffine(parentW);
                    if (!mat4dAllFinite(invParent)) return {false, "Transform overflows finite range"};
                    const Mat4d local = Mat4d::mulAffine(invParent, p.target);
                    if (!sceneFrameMatFinite(local) || !sceneFrameMatFinite(p.target)) {
                        return {false, "Transform overflows finite range"};
                    }
                    stagedLocal[p.id.raw] = local;
                    stagedWorld[p.id.raw] = p.target;
                } else {
                    if (!sceneFrameMatFinite(p.target)) return {false, "Transform overflows finite range"};
                    const Mat4d world = Mat4d::mulAffine(parentW, p.target);
                    if (!sceneFrameMatFinite(world)) return {false, "Transform overflows finite range"};
                    stagedLocal[p.id.raw] = p.target;
                    stagedWorld[p.id.raw] = world;
                }
            }
            stagedWorld.clear();
            for (const auto& p : planned) {
                std::vector<EntityId> stack;
                stack.push_back(p.id);
                while (!stack.empty()) {
                    const EntityId cur = stack.back();
                    stack.pop_back();
                    if (!scene.isAlive(cur)) continue;
                    const u32 cSl = scene.toDense(cur);
                    const Mat4d cw = stagedWorldOf(stagedWorldOf, cSl);
                    if (!sceneFrameMatFinite(cw)) return {false, "Transform overflows finite range"};
                    if (scene.kinds()[cSl] != EntityKind::Cloner) {
                        for (EntityId childId : scene.childrenOf(cur)) stack.push_back(childId);
                    }
                }
            }
            for (size_t idx : applyOrder) {
                const auto& p = planned[idx];
                scene.setLocalTransform(p.id, stagedLocal.at(p.id.raw));
            }
            scene.evaluateHierarchy(jobs);

            return {true, "{\"updated\":" + std::to_string(planned.size()) + ",\"coordinates\":\"" + coords + "\"}",
                    planned.front().id};
        });

    // =========================================================================
    // 4. Geometry, Mesh, Spline & Instances (16 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(
        {"geometry.bevel", "Bevel spline corners or polygon edges/vertices on an entity (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"size", ArgType::Double, true},
          {"edges", ArgType::Any, false}, {"vertices", ArgType::Any, false}, {"round", ArgType::Bool, false}}},
        [&scene, meshes, commitMeshUndo, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            if (!reqId.isValid() || !scene.isAlive(reqId)) return {false, "Entity not alive"};
            const f64 sizeVal = readDouble(args, "size", 0.0);
            if (!std::isfinite(sizeVal) || sizeVal < 0.0) return {false, "size must be finite and >= 0"};
            EntityId id = reqId;
            const SplineNodeData* sd = scene.splineData(reqId);
            if (!sd && scene.kinds()[scene.toDense(reqId)] == EntityKind::SplinePatch) {
                for (EntityId ch : scene.childrenOf(reqId)) {
                    if (const auto* csd = scene.splineData(ch)) { id = ch; sd = csd; break; }
                }
            }
            if (sd) {
                if (sizeVal == 0.0) return {true, "Beveled 0 spline corner(s)", reqId};
                const f64 radius = sizeVal * 0.001;
                const bool round = CommandBus::getArg<bool>(args, "round") ? *CommandBus::getArg<bool>(args, "round") : true;
                SplineNodeData next = *sd;
                std::vector<u32> verts, edges;
                bool hasExplicitVerts = false;
                bool hasExplicitEdges = false;
                if (const auto* vs = CommandBus::getArg<std::string>(args, "vertices"); vs && !vs->empty()) {
                    hasExplicitVerts = true;
                    SimpleJson arr{};
                    if (parseSimpleJson(*vs, arr) && arr.k == SimpleJson::K::Arr) {
                        for (const auto& el : arr.a) {
                            i64 iv = -1;
                            if (el.asExactInt(iv)) {
                                if (iv < 0 || static_cast<size_t>(iv) >= next.cage.vertices.size()) {
                                    return {false, "Unknown spline vertex ID"};
                                }
                                verts.push_back(static_cast<u32>(iv));
                            } else if (el.k == SimpleJson::K::Str) {
                                bool foundV = false;
                                for (u32 i = 0; i < next.cage.vertices.size(); ++i) {
                                    const std::string vk = next.cage.vertices[i].id.empty() ? ("v" + std::to_string(i)) : next.cage.vertices[i].id;
                                    if (vk == el.s || next.cage.vertices[i].id == el.s) { verts.push_back(i); foundV = true; break; }
                                }
                                if (!foundV) return {false, "Unknown spline vertex ID"};
                            } else {
                                return {false, "Invalid spline vertex ID"};
                            }
                        }
                    } else {
                        const auto nums = parseFlatNumbers(*vs);
                        if (nums.empty()) return {false, "Unknown spline vertex ID"};
                        for (f64 n : nums) {
                            if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 ||
                                n >= static_cast<f64>(next.cage.vertices.size())) {
                                return {false, "Unknown spline vertex ID"};
                            }
                            verts.push_back(static_cast<u32>(n));
                        }
                    }
                }
                if (const auto* es = CommandBus::getArg<std::string>(args, "edges"); es && !es->empty()) {
                    hasExplicitEdges = true;
                    SimpleJson arr{};
                    if (parseSimpleJson(*es, arr) && arr.k == SimpleJson::K::Arr) {
                        for (const auto& el : arr.a) {
                            i64 iv = -1;
                            if (el.asExactInt(iv)) {
                                if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) {
                                    return {false, "Unknown spline edge ID"};
                                }
                                edges.push_back(static_cast<u32>(iv));
                            } else if (el.k == SimpleJson::K::Str) {
                                bool foundE = false;
                                for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                                    const std::string ek = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                                    if (ek == el.s || next.cage.segments[i].id == el.s) { edges.push_back(i); foundE = true; break; }
                                }
                                if (!foundE) return {false, "Unknown spline edge ID"};
                            } else {
                                return {false, "Invalid spline edge ID"};
                            }
                        }
                    } else {
                        const auto nums = parseFlatNumbers(*es);
                        if (nums.empty()) return {false, "Unknown spline edge ID"};
                        for (f64 n : nums) {
                            if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 ||
                                n >= static_cast<f64>(next.cage.segments.size())) {
                                return {false, "Unknown spline edge ID"};
                            }
                            edges.push_back(static_cast<u32>(n));
                        }
                    }
                }
                if ((hasExplicitVerts || hasExplicitEdges) && verts.empty() && edges.empty()) {
                    return {false, "No valid vertices or edges specified for bevel"};
                }
                if (!edges.empty() && verts.empty()) {
                    const u32 count = spline_edit::bevelSplineCageEdges(next.cage, edges, radius, round);
                    if (count > 0u) scene.setSplineData(id, next, true);
                    return {true, "Beveled " + std::to_string(count) + " spline edge(s)", reqId};
                }
                if (verts.empty()) {
                    verts.resize(next.cage.vertices.size());
                    for (u32 i = 0; i < verts.size(); ++i) verts[i] = i;
                }
                const u32 count = spline_edit::bevelSplineVertices(next.cage, verts, radius, round);
                if (count > 0u) scene.setSplineData(id, next, true);
                return {true, "Beveled " + std::to_string(count) + " spline corner(s)", reqId};
            }
            return {false, "Polygon bevel is unavailable; select an editable spline"};
        });

    bus.registerCommand(
        {"mesh.create", "Create a polygon mesh from flat vertices (mm) and triangle indices (1 Undo)",
         {{"name", ArgType::String, false}, {"vertices", ArgType::Any, true}, {"indices", ArgType::Any, true},
          {"storage", ArgType::String, false}, {"creaseAngle", ArgType::Double, false}}},
        [&scene, meshes, state, ensureMeshSlot, readDouble](const CommandArgs& args) -> CommandResult {
            const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "Mesh";
            if (const auto* st = CommandBus::getArg<std::string>(args, "storage"); st && !st->empty()) {
                const std::string ls = toLowerCopy(*st);
                if (ls != "auto" && ls != "buffer" && ls != "texture") {
                    return {false, "storage must be auto, buffer, or texture"};
                }
            }
            f64 creaseDeg = 44.0;
            if (args.contains("creaseAngle")) {
                creaseDeg = readDouble(args, "creaseAngle", -1.0);
                if (!std::isfinite(creaseDeg) || creaseDeg < 0.0 || creaseDeg > 180.0) {
                    return {false, "creaseAngle must be within [0, 180]"};
                }
            }
            const auto* vStr = CommandBus::getArg<std::string>(args, "vertices");
            const auto* iStr = CommandBus::getArg<std::string>(args, "indices");
            if (!vStr || !iStr) return {false, "vertices and indices arrays are required"};
            const auto pNums = parseFlatNumbers(*vStr);
            const auto iNums = parseFlatNumbers(*iStr);
            if (pNums.size() < 9u || (pNums.size() % 3u) != 0u) return {false, "vertices requires 3*N finite numbers (N>=3)"};
            if (iNums.size() < 3u || (iNums.size() % 3u) != 0u) return {false, "indices requires 3*M valid triangle indices"};
            CanonicalMesh cm{};
            cm.name = nm;
            cm.positions.resize(pNums.size() / 3u);
            for (size_t i = 0; i < cm.positions.size(); ++i) {
                const f32 x = static_cast<f32>(pNums[i * 3 + 0] * 0.001);
                const f32 y = static_cast<f32>(pNums[i * 3 + 1] * 0.001);
                const f32 z = static_cast<f32>(pNums[i * 3 + 2] * 0.001);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    return {false, "Vertex coordinates exceed Float32 range"};
                }
                cm.positions[i] = {x, y, z};
            }
            cm.indices.reserve(iNums.size());
            for (f64 v : iNums) {
                if (!std::isfinite(v) || std::trunc(v) != v || v < 0.0 || v >= static_cast<f64>(cm.positions.size())) {
                    return {false, "indices must be non-negative integers within vertex range"};
                }
                cm.indices.push_back(static_cast<u32>(v));
            }
            cm.creaseAngleDeg = static_cast<f32>(creaseDeg);
            mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            cm.recomputeBounds();
            const Mat4d meshPivot = polygonBoundsPivot(pNums, 0.001);
            if (!canonicalMeshMetricsFinite(cm) || !mat4dAllFinite(meshPivot)) {
                return {false, "Mesh bounds or normals exceed Float32 finite range"};
            }
            const u32 vc = static_cast<u32>(cm.positions.size());
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            EntityCreateDesc d{};
            d.name = nm;
            d.kind = EntityKind::Mesh;
            d.pivot = meshPivot;
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Mesh");
            ensureMeshSlot(id, std::move(cm));
            scene.refreshLastCreateUndoSnapshot(id);
            {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
            }
            const std::string hx = scene.guids()[scene.toDense(id)].toHex();
            const std::string stOut = (CommandBus::getArg<std::string>(args, "storage") &&
                                       toLowerCopy(*CommandBus::getArg<std::string>(args, "storage")) == "texture")
                                          ? "texture" : "buffer";
            state->meshStorageHints[hx] = stOut;
            (void)vc; (void)tc;
            return {true, formatCanonicalEntityJson(scene, meshes, id, false, &stOut), id};
        });

    bus.registerCommand(
        {"mesh.inspect", "Inspect canonical polygon mesh vertex/triangle counts, positions, faces, bounds, creaseAngle, UV & manifold health",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, false}, {"faces", ArgType::Any, false},
          {"topology", ArgType::Bool, false}, {"angle", ArgType::Double, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            if (!scene.ensureFullPatchMeshes(*meshes, id)) return {false, "Cannot resolve full patch detail"};
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
            const u32 vc = topo.logicalVertexCount();
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);

            std::vector<u32> wantVerts, wantFaces;
            const auto* vFilter = CommandBus::getArg<std::string>(args, "vertices");
            const auto* fFilter = CommandBus::getArg<std::string>(args, "faces");
            if (vFilter && !vFilter->empty()) {
                for (f64 n : parseFlatNumbers(*vFilter)) {
                    if (std::trunc(n) != n || n < 0.0 || n >= static_cast<f64>(vc)) return {false, "Vertex ID out of range"};
                    wantVerts.push_back(static_cast<u32>(n));
                }
            } else if (!fFilter || fFilter->empty()) {
                const u32 lim = std::min<u32>(vc, 10000u);
                wantVerts.resize(lim);
                for (u32 i = 0; i < lim; ++i) wantVerts[i] = i;
            }
            if (fFilter && !fFilter->empty()) {
                for (f64 n : parseFlatNumbers(*fFilter)) {
                    if (std::trunc(n) != n || n < 0.0 || n >= static_cast<f64>(tc)) return {false, "Face ID out of range"};
                    wantFaces.push_back(static_cast<u32>(n));
                }
            } else if (!vFilter || vFilter->empty()) {
                const u32 lim = std::min<u32>(tc, 10000u);
                wantFaces.resize(lim);
                for (u32 i = 0; i < lim; ++i) wantFaces[i] = i;
            }

            std::vector<std::array<u32, 2>> boundaryList, nonManifoldList;
            for (u32 e = 0; e < topo.edgeCount(); ++e) {
                const auto& inc = topo.edgeIncidentTris[e];
                if (inc.size() == 1u) boundaryList.push_back({topo.uniqueEdges[e].a, topo.uniqueEdges[e].b});
                else if (inc.size() > 2u) nonManifoldList.push_back({topo.uniqueEdges[e].a, topo.uniqueEdges[e].b});
            }
            f64 signedVolMm3 = 0.0;
            std::vector<u32> degenerateFaces;
            for (u32 f = 0; f < tc; ++f) {
                const Vec3f& a = cm.positions[cm.indices[f * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[f * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[f * 3 + 2]];
                const Vec3d pa{a.x * 1000.0, a.y * 1000.0, a.z * 1000.0};
                const Vec3d pb{b.x * 1000.0, b.y * 1000.0, b.z * 1000.0};
                const Vec3d pc{c.x * 1000.0, c.y * 1000.0, c.z * 1000.0};
                const Vec3d cr = cross(pb - pa, pc - pa);
                if (dot(cr, cr) <= 1e-24) degenerateFaces.push_back(f);
                signedVolMm3 += dot(pa, cross(pb, pc)) / 6.0;
            }

            std::ostringstream oss;
            oss.precision(9);
            oss << "{\"id\":" << jsonEscapeStr(scene.guids()[sl].toHex())
                << ",\"name\":" << jsonEscapeStr(cm.name)
                << ",\"vertexCount\":" << vc
                << ",\"triangleCount\":" << tc
                << ",\"triangles\":" << tc
                << ",\"logicalVertices\":" << topo.logicalVertexCount()
                << ",\"edges\":" << topo.edgeCount()
                << ",\"creaseAngleDeg\":" << cm.creaseAngleDeg
                << ",\"hasAuthoredUv\":" << (cm.hasAuthoredUv ? "true" : "false")
                << ",\"boundaryEdges\":" << boundaryList.size()
                << ",\"nonManifoldEdges\":" << nonManifoldList.size()
                << ",\"closed\":" << (boundaryList.empty() ? "true" : "false")
                << ",\"vertices\":[";
            for (size_t i = 0; i < wantVerts.size(); ++i) {
                if (i > 0) oss << ",";
                const u32 vi = wantVerts[i];
                const Vec3f& lp = topo.logicalPositions[vi];
                const f32 xm = static_cast<f32>(lp.x * 1000.0f);
                const f32 ym = static_cast<f32>(lp.y * 1000.0f);
                const f32 zm = static_cast<f32>(lp.z * 1000.0f);
                oss << "{\"id\":" << vi << ",\"position\":[" << xm << "," << ym << "," << zm << "]}";
            }
            oss << "],\"faces\":[";
            for (size_t i = 0; i < wantFaces.size(); ++i) {
                if (i > 0) oss << ",";
                const u32 fi = wantFaces[i];
                const u32 v0 = topo.vertToLogical[cm.indices[fi * 3 + 0]];
                const u32 v1 = topo.vertToLogical[cm.indices[fi * 3 + 1]];
                const u32 v2 = topo.vertToLogical[cm.indices[fi * 3 + 2]];
                oss << "{\"id\":" << fi << ",\"vertices\":[" << v0 << "," << v1 << "," << v2 << "]}";
            }
            oss << "]";
            if (const auto* wantTopo = CommandBus::getArg<bool>(args, "topology"); wantTopo && *wantTopo) {
                oss << ",\"topology\":{\"uniqueVertices\":" << topo.logicalVertexCount()
                    << ",\"edges\":" << topo.edgeCount()
                    << ",\"boundary\":[";
                for (size_t i = 0; i < boundaryList.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << "[" << boundaryList[i][0] << "," << boundaryList[i][1] << "]";
                }
                oss << "],\"nonmanifold\":[";
                for (size_t i = 0; i < nonManifoldList.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << "[" << nonManifoldList[i][0] << "," << nonManifoldList[i][1] << "]";
                }
                oss << "],\"degenerate\":[";
                for (size_t i = 0; i < degenerateFaces.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << degenerateFaces[i];
                }
                oss << "],\"orientationWarnings\":0"
                    << ",\"signedVolume\":" << signedVolMm3
                    << ",\"angle\":" << cm.creaseAngleDeg
                    << ",\"creaseMethod\":\"dihedral\"}";
            }
            oss << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"mesh.replace", "Replace canonical mesh vertices/indices on an entity (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}, {"indices", ArgType::Any, true},
          {"sourceFaces", ArgType::Any, false}, {"uv", ArgType::Any, false}}},
        [&scene, meshes, ensureMeshSlot, commitMeshUndo](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 entSlot = scene.toDense(id);
            if (scene.kinds()[entSlot] != EntityKind::Mesh || scene.morphTag(id) != nullptr) {
                return {false, "Choose editable polygons without Morph"};
            }
            const auto* vStr = CommandBus::getArg<std::string>(args, "vertices");
            const auto* iStr = CommandBus::getArg<std::string>(args, "indices");
            if (!vStr || !iStr) return {false, "vertices and indices are required"};
            const auto pNums = parseFlatNumbers(*vStr);
            const auto iNums = parseFlatNumbers(*iStr);
            if (pNums.size() < 9u || (pNums.size() % 3u) != 0u || iNums.size() < 3u || (iNums.size() % 3u) != 0u) {
                return {false, "Invalid vertices or indices"};
            }
            const u32 oldMi = scene.meshIndices()[scene.toDense(id)];
            const bool hadMesh = (meshes && oldMi < meshes->size());
            CanonicalMesh before = hadMesh ? (*meshes)[oldMi] : CanonicalMesh{};
            const u32 oldTriCount = static_cast<u32>(before.indices.size() / 3u);
            const u32 newTriCount = static_cast<u32>(iNums.size() / 3u);

            std::vector<i32> sourceFaces;
            bool hasSourceFaces = false;
            if (const auto* sfStr = CommandBus::getArg<std::string>(args, "sourceFaces"); sfStr && !sfStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*sfStr, arr) || arr.k != SimpleJson::K::Arr || arr.a.size() != newTriCount) {
                    return {false, "sourceFaces must map every triangle to an old face or -1"};
                }
                sourceFaces.reserve(newTriCount);
                for (const auto& el : arr.a) {
                    i64 sf = -2;
                    if (!el.asExactInt(sf) || sf < -1 || sf >= static_cast<i64>(oldTriCount)) {
                        return {false, "sourceFaces must map every triangle to an old face or -1"};
                    }
                    sourceFaces.push_back(static_cast<i32>(sf));
                }
                hasSourceFaces = true;
            }

            CanonicalMesh cm{};
            cm.name = scene.names()[scene.toDense(id)];
            cm.creaseAngleDeg = hadMesh ? before.creaseAngleDeg : 44.0f;
            cm.positions.resize(pNums.size() / 3u);
            for (size_t i = 0; i < cm.positions.size(); ++i) {
                const f32 x = static_cast<f32>(pNums[i * 3 + 0] * 0.001);
                const f32 y = static_cast<f32>(pNums[i * 3 + 1] * 0.001);
                const f32 z = static_cast<f32>(pNums[i * 3 + 2] * 0.001);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    return {false, "Vertex coordinates exceed Float32 range"};
                }
                cm.positions[i] = {x, y, z};
            }
            for (f64 v : iNums) {
                if (!std::isfinite(v) || std::trunc(v) != v || v < 0.0 || v >= static_cast<f64>(cm.positions.size())) {
                    return {false, "Index out of range"};
                }
                cm.indices.push_back(static_cast<u32>(v));
            }
            std::vector<Vec2f> cornerUvs;
            if (const auto* uvStr = CommandBus::getArg<std::string>(args, "uv"); uvStr && !uvStr->empty()) {
                const auto uNums = parseFlatNumbers(*uvStr);
                if (uNums.size() == static_cast<size_t>(newTriCount) * 6u) {
                    cornerUvs.resize(static_cast<size_t>(newTriCount) * 3u);
                    for (size_t c = 0; c < cornerUvs.size(); ++c) {
                        const f32 u = static_cast<f32>(uNums[c * 2u]);
                        const f32 v = static_cast<f32>(uNums[c * 2u + 1u]);
                        if (!std::isfinite(u) || !std::isfinite(v)) {
                            return {false, "Provide finite UVs for every new triangle corner"};
                        }
                        cornerUvs[c] = {u, v};
                    }
                    cm.hasAuthoredUv = true;
                } else if (uNums.size() == cm.positions.size() * 2u) {
                    cm.uvs.resize(cm.positions.size());
                    for (size_t i = 0; i < cm.positions.size(); ++i) {
                        const f32 u = static_cast<f32>(uNums[i * 2u]);
                        const f32 v = static_cast<f32>(uNums[i * 2u + 1u]);
                        if (!std::isfinite(u) || !std::isfinite(v)) {
                            return {false, "Provide finite UVs for every new triangle corner"};
                        }
                        cm.uvs[i] = {u, v};
                    }
                    cm.hasAuthoredUv = true;
                } else {
                    return {false, "Provide finite UVs for every new triangle corner"};
                }
            }
            if (hasSourceFaces && before.triMaterialIds.size() == oldTriCount) {
                cm.materialPalette = before.materialPalette;
                cm.triMaterialIds.resize(newTriCount, 0u);
                for (u32 f = 0; f < newTriCount; ++f) {
                    const i32 sf = sourceFaces[f];
                    if (sf >= 0 && static_cast<u32>(sf) < oldTriCount) {
                        cm.triMaterialIds[f] = before.triMaterialIds[static_cast<size_t>(sf)];
                    }
                }
            }
            cm.computeCreaseNormals(cornerUvs);
            cm.recomputeBounds();
            if (!canonicalMeshMetricsFinite(cm)) {
                return {false, "Mesh bounds or normals exceed Float32 finite range"};
            }
            const u32 outLogVerts = mesh_edit::LogicalMeshTopology::build(cm).logicalVertexCount();
            std::optional<std::vector<MaterialFaceTag>> beforeMatTags;
            if (const auto* curTags = scene.materialTags(id); curTags && !curTags->empty()) {
                beforeMatTags = *curTags;
                if (hasSourceFaces) {
                    scene.remapEntityMaterialFaceTagsBySourceFaces(id, sourceFaces);
                } else {
                    std::vector<i32> clearMap(newTriCount, -1);
                    scene.remapEntityMaterialFaceTagsBySourceFaces(id, clearMap);
                }
            }
            const u32 mi = ensureMeshSlot(id, std::move(cm));
            if (!hasSourceFaces && beforeMatTags.has_value() && meshes && mi < meshes->size()) {
                (*meshes)[mi].triMaterialIds.clear();
                (*meshes)[mi].materialPalette.clear();
                scene.applyMaterialTagsToMesh(id, (*meshes)[mi]);
            }
            commitMeshUndo(id, mi, std::move(before), "Replace Mesh", std::nullopt, std::nullopt,
                           std::move(beforeMatTags), hadMesh, hadMesh ? oldMi : kInvalidU32);
            const std::string hx = scene.guids()[scene.toDense(id)].toHex();
            return {true, "{\"id\":" + jsonEscapeStr(hx) + ",\"changed\":true,\"vertices\":" + std::to_string(outLogVerts) +
                          ",\"triangles\":" + std::to_string(newTriCount) + "}", id};
        });

    bus.registerCommand(
        {"mesh.edit", "Execute polygon mesh edit op (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"op", ArgType::String, true}, {"mode", ArgType::String, false},
          {"vertices", ArgType::Any, false}, {"faces", ArgType::Any, false}, {"edge", ArgType::String, false},
          {"t", ArgType::Double, false}, {"face", ArgType::Int, false}, {"barycentric", ArgType::Vec3d, false},
          {"visibleOnly", ArgType::Bool, false}, {"useSelection", ArgType::Bool, false}, {"edges", ArgType::Any, false},
          {"vertex", ArgType::Int, false}, {"line", ArgType::Any, false}}},
        [&scene, meshes, state, commitMeshUndo, captureCompSel, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 entSlot = scene.toDense(id);
            if (scene.kinds()[entSlot] != EntityKind::Mesh) {
                return {false, "Use an editable polygon object", {}, "UNSUPPORTED"};
            }
            if (const MorphTag* mt = scene.morphTag(id); mt && mt->mode != MorphMode::Modelling) {
                return {false, "Use Morph Modelling before changing topology", {}, "UNSUPPORTED"};
            }
            const u32 origMi = scene.meshIndices()[entSlot];
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const std::string op = toLowerCopy(*CommandBus::getArg<std::string>(args, "op"));
            // Copy-on-write if another live entity or history entry shares this mesh slot (C-62 / C-124).
            const bool sharedMeshSlot = isMeshSlotShared(scene, id, origMi);
            const CompSelSnap beforeSel = captureCompSel();
            bool captureSelHistory = false;
            CanonicalMesh before = (*meshes)[origMi];
            CanonicalMesh working = before;
            CanonicalMesh& cm = working;
            std::optional<std::vector<MaterialFaceTag>> beforeMatTags;
            if (const auto* curTags = scene.materialTags(id); curTags && !curTags->empty()) {
                beforeMatTags = *curTags;
            }
            std::vector<i32> sourceFaces;
            bool hasSourceFacesMap = false;
            std::optional<u32> createdVertexOut;

            auto parseEdgeToken = [&](std::string_view tok, u32 maxVerts, mesh_edit::EdgeKey& outEk) -> bool {
                const size_t colon = tok.find(':');
                if (colon == std::string_view::npos || colon == 0 || colon + 1 >= tok.size()) return false;
                char* e1 = nullptr; char* e2 = nullptr;
                const std::string sa(tok.substr(0, colon));
                const std::string sb(tok.substr(colon + 1));
                const long a = std::strtol(sa.c_str(), &e1, 10);
                const long b = std::strtol(sb.c_str(), &e2, 10);
                if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || a < 0 || b < 0 || a == b) return false;
                if (static_cast<u32>(a) >= maxVerts || static_cast<u32>(b) >= maxVerts) return false;
                outEk = mesh_edit::EdgeKey::make(static_cast<u32>(a), static_cast<u32>(b));
                return true;
            };
            auto parseStrictIntList = [&](const std::string& jsonText, u32 limit, std::vector<u32>& out, std::string& err) -> bool {
                SimpleJson arr{};
                if (!parseSimpleJson(jsonText, arr) || arr.k != SimpleJson::K::Arr) {
                    err = "Expected JSON array of integers";
                    return false;
                }
                out.clear();
                out.reserve(arr.a.size());
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (!el.asExactInt(iv) || iv < 0 || static_cast<u32>(iv) >= limit) {
                        err = "Component index must be a valid integer in range";
                        return false;
                    }
                    out.push_back(static_cast<u32>(iv));
                }
                return true;
            };

            if (op == "subdivide") {
                const size_t oldTc = cm.indices.size() / 3u;
                CanonicalMesh out{};
                if (!cad::subdivideMesh(cm, 1u, true, out)) return {false, "Subdivide failed"};
                cm = std::move(out);
                if (cm.indices.size() / 3u == oldTc * 4u) {
                    sourceFaces.resize(oldTc * 4u);
                    for (size_t t = 0u; t < oldTc; ++t) {
                        for (size_t k = 0u; k < 4u; ++k) sourceFaces[t * 4u + k] = static_cast<i32>(t);
                    }
                    hasSourceFacesMap = true;
                }
            } else if (op == "smooth") {
                cad::smoothMeshTaubin(cm, 3u);
            } else if (op == "addpoint" || op == "add_point") {
                u32 newLv = kInvalidU32;
                std::string polyErr;
                if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                    const size_t colon = edgeStr->find(':');
                    if (colon == std::string::npos) return {false, "edge must be 'u:v'"};
                    const std::string sa = edgeStr->substr(0, colon);
                    const std::string sb = edgeStr->substr(colon + 1);
                    char* e1 = nullptr; char* e2 = nullptr;
                    const long a = std::strtol(sa.c_str(), &e1, 10);
                    const long b = std::strtol(sb.c_str(), &e2, 10);
                    if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || a < 0 || b < 0 || a == b) {
                        return {false, "Invalid edge vertex indices"};
                    }
                    const u32 lowV  = static_cast<u32>(std::min(a, b));
                    const u32 highV = static_cast<u32>(std::max(a, b));
                    const f64 t = readDouble(args, "t", 0.5);
                    if (!std::isfinite(t) || !(t > 0.0 && t < 1.0)) {
                        return {false, "Edge point must lie strictly inside the edge"};
                    }
                    if (!mesh_edit::addPointOnEdge(cm, lowV, highV, t, newLv, &sourceFaces, &polyErr)) {
                        return {false, polyErr.empty() ? "Failed to insert vertex on edge" : polyErr};
                    }
                } else if (args.contains("face")) {
                    const i64 fi = *CommandBus::getArg<i64>(args, "face");
                    if (fi < 0 || static_cast<size_t>(fi) * 3u >= cm.indices.size()) return {false, "Invalid face index"};
                    Vec3d bary{1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0};
                    if (const auto* bv = CommandBus::getArg<Vec3d>(args, "barycentric")) {
                        bary = *bv;
                        const f64 bSum = bary.x + bary.y + bary.z;
                        if (!std::isfinite(bary.x) || !std::isfinite(bary.y) || !std::isfinite(bary.z) ||
                            !(bary.x > 0.0 && bary.y > 0.0 && bary.z > 0.0) || std::abs(bSum - 1.0) > 1e-8) {
                            return {false, "Point must lie inside the triangle"};
                        }
                    }
                    if (!mesh_edit::addPointOnFace(cm, static_cast<u32>(fi), bary, newLv, &sourceFaces, &polyErr)) {
                        return {false, polyErr.empty() ? "Failed to insert vertex on face" : polyErr};
                    }
                } else {
                    return {false, "addPoint requires edge or face"};
                }
                if (newLv != kInvalidU32) {
                    createdVertexOut = newLv;
                    scene.selectSingle(id);
                    setLiveSelectionMode(state, "vertex");
                    state->selectionScope = "components";
                    state->selectedComponents = {std::to_string(newLv)};
                    captureSelHistory = true;
                }
            } else if (op == "slice" || op == "linecut" || op == "line_cut") {
                const auto* lineStr = CommandBus::getArg<std::string>(args, "line");
                if (lineStr && !lineStr->empty()) {
                    std::vector<Vec2d> linePts;
                    SimpleJson lArr{};
                    if (parseSimpleJson(*lineStr, lArr) && lArr.k == SimpleJson::K::Arr && lArr.a.size() >= 2u &&
                        lArr.a[0].k == SimpleJson::K::Arr) {
                        linePts.reserve(lArr.a.size());
                        for (const auto& pt : lArr.a) {
                            if (pt.k != SimpleJson::K::Arr || pt.a.size() != 2u ||
                                pt.a[0].k != SimpleJson::K::Num || pt.a[1].k != SimpleJson::K::Num ||
                                !std::isfinite(pt.a[0].n) || !std::isfinite(pt.a[1].n)) {
                                return {false, "lineCut requires finite [x, y] screen points"};
                            }
                            linePts.push_back({pt.a[0].n, pt.a[1].n});
                        }
                    } else {
                        const auto nums = parseFlatNumbers(*lineStr);
                        if (nums.size() < 4u || (nums.size() % 2u) != 0u) return {false, "lineCut requires at least 2 screen points"};
                        linePts.reserve(nums.size() / 2u);
                        for (size_t pi = 0; pi < nums.size(); pi += 2u) linePts.push_back({nums[pi], nums[pi + 1u]});
                    }
                    const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                    const u32 nVerts = topo.logicalVertexCount();
                    const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                    const bool visOnly = CommandBus::getArg<bool>(args, "visibleOnly") ? *CommandBus::getArg<bool>(args, "visibleOnly") : false;
                    const bool useSel  = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                    std::vector<u32> allowedFaces;
                    std::vector<mesh_edit::EdgeKey> allowedEdges;
                    if (const auto* fStr = CommandBus::getArg<std::string>(args, "faces"); fStr && !fStr->empty()) {
                        std::string err;
                        if (!parseStrictIntList(*fStr, nTris, allowedFaces, err)) return {false, err};
                    }
                    if (const auto* eStr = CommandBus::getArg<std::string>(args, "edges"); eStr && !eStr->empty()) {
                        SimpleJson arr{};
                        if (!parseSimpleJson(*eStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "Invalid Line Cut selection"};
                        for (const auto& el : arr.a) {
                            mesh_edit::EdgeKey ek{};
                            if (el.k != SimpleJson::K::Str || !parseEdgeToken(el.s, nVerts, ek)) {
                                return {false, "Invalid Line Cut selection"};
                            }
                            allowedEdges.push_back(ek);
                        }
                    }
                    if (allowedFaces.empty() && allowedEdges.empty() && useSel && scene.selectedEntity() == id) {
                        if (state->selectionMode == "polygon") {
                            for (const auto& ck : state->selectedComponents) {
                                char* ep = nullptr;
                                const long fi = std::strtol(ck.c_str(), &ep, 10);
                                if (ep && *ep == '\0' && fi >= 0 && static_cast<u32>(fi) < nTris) {
                                    allowedFaces.push_back(static_cast<u32>(fi));
                                }
                            }
                        } else if (state->selectionMode == "edge") {
                            for (const auto& ck : state->selectedComponents) {
                                mesh_edit::EdgeKey ek{};
                                if (parseEdgeToken(ck, nVerts, ek)) allowedEdges.push_back(ek);
                            }
                        }
                    }
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    ViewportCamera cam = state->activeViewCam;
                    u32 vw = state->activeViewW, vh = state->activeViewH;
                    if (state->viewport.getActive) {
                        state->viewport.getActive(cam, vw, vh);
                    }
                    vw = std::max(vw, 1u);
                    vh = std::max(vh, 1u);
                    cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});
                    mesh_edit::LineCutCameraDesc desc{};
                    desc.worldMatrix     = cm.placedFrame(scene.worldTransforms()[scene.toDense(id)]);
                    desc.camPosWorld     = cam.positionWorld();
                    const Vec3f rv = cam.right(), uv = cam.up(), fv = cam.forward();
                    desc.rightWorld      = {rv.x, rv.y, rv.z};
                    desc.upWorld         = {uv.x, uv.y, uv.z};
                    desc.forwardWorld    = {fv.x, fv.y, fv.z};
                    desc.fovYRad         = static_cast<f64>(cam.fovYRad());
                    desc.orthoHalfHeight = cam.orthoHalfHeight();
                    desc.viewW           = vw;
                    desc.viewH           = vh;
                    desc.ortho           = cam.isOrtho();
                    std::string cutErr;
                    bool cutChanged = false;
                    mesh_edit::lineCutWithCamera(cm, desc, linePts, visOnly, allowedFaces, allowedEdges, &sourceFaces, &cutErr, &cutChanged);
                    if (!cutChanged && !cutErr.empty()) return {false, cutErr};
                } else {
                    CanonicalMesh out{};
                    const auto result = cad::sliceMeshWithPlane(cm, {}, {0.0f, 1.0f, 0.0f}, true, true, out, &sourceFaces);
                    if (result == cad::PlaneSliceResult::Failed) return {false, "Slice failed"};
                    if (result == cad::PlaneSliceResult::Sliced) {
                        cm = std::move(out);
                        hasSourceFacesMap = true;
                    }
                }
            } else if (op == "bridge") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                std::vector<mesh_edit::EdgeKey> edgePair;
                bool hasExplicitEdges = false;
                if (const auto* eStr = CommandBus::getArg<std::string>(args, "edges"); eStr && !eStr->empty()) {
                    SimpleJson arr{};
                    if (!parseSimpleJson(*eStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "edges must be a JSON array"};
                    for (const auto& el : arr.a) {
                        mesh_edit::EdgeKey ek{};
                        if (el.k == SimpleJson::K::Str) {
                            if (!parseEdgeToken(el.s, nVerts, ek)) return {false, "Invalid bridge edge token"};
                        } else if (el.k == SimpleJson::K::Arr && el.a.size() == 2) {
                            i64 va = -1, vb = -1;
                            if (!el.a[0].asExactInt(va) || !el.a[1].asExactInt(vb) || va < 0 || vb < 0 || va == vb ||
                                static_cast<u32>(va) >= nVerts || static_cast<u32>(vb) >= nVerts) {
                                return {false, "Invalid bridge edge pair"};
                            }
                            ek = mesh_edit::EdgeKey::make(static_cast<u32>(va), static_cast<u32>(vb));
                        } else {
                            return {false, "Invalid bridge edge entry"};
                        }
                        if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek) == topo.uniqueEdges.end()) {
                            return {false, "Bridge edge not found in mesh"};
                        }
                        edgePair.push_back(ek);
                    }
                    hasExplicitEdges = !edgePair.empty();
                } else if (useSel && state->selectionMode == "edge" && scene.selectedEntity() == id) {
                    for (const auto& tok : state->selectedComponents) {
                        mesh_edit::EdgeKey ek{};
                        if (parseEdgeToken(tok, nVerts, ek)) edgePair.push_back(ek);
                    }
                    hasExplicitEdges = !edgePair.empty();
                }
                std::string brErr;
                const u32 added = mesh_edit::bridge(cm, edgePair, hasExplicitEdges, &sourceFaces, &brErr);
                if (added == 0u) return {false, brErr.empty() ? "Bridge failed: edges must be valid open boundary edges with room for a new face" : brErr};
            } else if (op == "flipnormals" || op == "flip" || op == "reverse") {
                for (size_t i = 0; i + 2 < cm.indices.size(); i += 3) std::swap(cm.indices[i + 1], cm.indices[i + 2]);
                mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            } else if (op == "extrude") {
                mesh_edit::ComponentSelection sel{};
                sel.meshIndex = origMi;
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                if (const auto* fStr = CommandBus::getArg<std::string>(args, "faces"); fStr && !fStr->empty()) {
                    std::string err;
                    if (!parseStrictIntList(*fStr, static_cast<u32>(cm.indices.size() / 3u), sel.faces, err)) return {false, err};
                    if (sel.faces.empty()) return {false, "faces must be a non-empty array"};
                } else if (useSel && state->selectionMode == "polygon" && scene.selectedEntity() == id) {
                    const u32 nTris = static_cast<u32>(cm.indices.size() / 3u);
                    for (const auto& ck : state->selectedComponents) {
                        char* ep = nullptr;
                        const long fi = std::strtol(ck.c_str(), &ep, 10);
                        if (ep && *ep == '\0' && fi >= 0 && static_cast<u32>(fi) < nTris) sel.faces.push_back(static_cast<u32>(fi));
                    }
                }
                if (sel.faces.empty()) return {false, "Select or pass at least one face to extrude"};
                mesh_edit::extrudeSelectedFaces(cm, sel, 0.25f);
            } else if (op == "closehole" || op == "close_hole" || op == "fillhole") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                mesh_edit::CloseHoleRequest req{};
                std::vector<mesh_edit::EdgeKey> selEdges;
                std::vector<u32> selVerts, selFaces;
                if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                    mesh_edit::EdgeKey ek{};
                    if (!parseEdgeToken(*edgeStr, nVerts, ek)) return {false, "Invalid boundary edge token"};
                    req.hasEdge = true;
                    req.edge    = ek;
                } else if (const auto* vi = CommandBus::getArg<i64>(args, "vertex")) {
                    if (*vi < 0 || static_cast<u32>(*vi) >= nVerts) return {false, "Vertex index out of range"};
                    req.hasVertex = true;
                    req.vertex    = static_cast<u32>(*vi);
                } else if (useSel && scene.selectedEntity() == id && !state->selectedComponents.empty()) {
                    if (state->selectionMode == "edge") {
                        for (const auto& ck : state->selectedComponents) {
                            mesh_edit::EdgeKey ek{};
                            if (parseEdgeToken(ck, nVerts, ek)) selEdges.push_back(ek);
                        }
                        req.selectedEdges = selEdges;
                    } else if (state->selectionMode == "vertex") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long v = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && v >= 0 && static_cast<u32>(v) < nVerts) selVerts.push_back(static_cast<u32>(v));
                        }
                        req.selectedVertices = selVerts;
                    } else if (state->selectionMode == "polygon") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long f = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && f >= 0 && static_cast<u32>(f) < nTris) selFaces.push_back(static_cast<u32>(f));
                        }
                        req.selectedFaces = selFaces;
                    }
                }
                std::string chErr;
                const u32 closed = mesh_edit::closeHole(cm, req, &sourceFaces, &chErr);
                if (closed == 0u) return {false, chErr.empty() ? "Choose one closed boundary" : chErr};
            } else if (op == "delete") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : false;
                std::string modeStr = CommandBus::getArg<std::string>(args, "mode") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "mode")) : "";
                if (modeStr.empty()) {
                    if (args.contains("vertices")) modeStr = "vertex";
                    else if (args.contains("edges")) modeStr = "edge";
                    else if (args.contains("faces")) modeStr = "polygon";
                    else if (useSel && !state->selectionMode.empty()) modeStr = state->selectionMode;
                    else modeStr = "polygon";
                }
                mesh_edit::EditMode editMode = mesh_edit::EditMode::Polygon;
                if (modeStr == "vertex") editMode = mesh_edit::EditMode::Vertex;
                else if (modeStr == "edge") editMode = mesh_edit::EditMode::Edge;
                else if (modeStr == "polygon" || modeStr == "face") editMode = mesh_edit::EditMode::Polygon;
                else return {false, "Invalid delete mode: " + modeStr};

                mesh_edit::ComponentSelection sel{};
                sel.meshIndex = origMi;
                if (const auto* fStr = CommandBus::getArg<std::string>(args, "faces"); fStr && !fStr->empty()) {
                    std::string err;
                    if (!parseStrictIntList(*fStr, nTris, sel.faces, err)) return {false, err};
                }
                if (const auto* vStr = CommandBus::getArg<std::string>(args, "vertices"); vStr && !vStr->empty()) {
                    std::string err;
                    if (!parseStrictIntList(*vStr, nVerts, sel.vertices, err)) return {false, err};
                }
                if (const auto* eStr = CommandBus::getArg<std::string>(args, "edges"); eStr && !eStr->empty()) {
                    SimpleJson arr{};
                    if (!parseSimpleJson(*eStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "edges must be a JSON array"};
                    for (const auto& el : arr.a) {
                        mesh_edit::EdgeKey ek{};
                        if (el.k == SimpleJson::K::Str) {
                            if (!parseEdgeToken(el.s, nVerts, ek)) return {false, "Invalid edge token"};
                        } else if (el.k == SimpleJson::K::Arr && el.a.size() == 2) {
                            i64 va = -1, vb = -1;
                            if (!el.a[0].asExactInt(va) || !el.a[1].asExactInt(vb) || va < 0 || vb < 0 || va == vb ||
                                static_cast<u32>(va) >= nVerts || static_cast<u32>(vb) >= nVerts) {
                                return {false, "Invalid edge pair"};
                            }
                            ek = mesh_edit::EdgeKey::make(static_cast<u32>(va), static_cast<u32>(vb));
                        } else {
                            return {false, "Invalid edge entry"};
                        }
                        if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek) == topo.uniqueEdges.end()) {
                            return {false, "Edge not found in mesh"};
                        }
                        sel.edges.push_back(ek);
                    }
                }
                if (useSel && scene.selectedEntity() == id) {
                    if (editMode == mesh_edit::EditMode::Polygon && sel.faces.empty() && state->selectionMode == "polygon") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long fi = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && fi >= 0 && static_cast<u32>(fi) < nTris) sel.faces.push_back(static_cast<u32>(fi));
                        }
                    } else if (editMode == mesh_edit::EditMode::Vertex && sel.vertices.empty() && state->selectionMode == "vertex") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long vi = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && vi >= 0 && static_cast<u32>(vi) < nVerts) sel.vertices.push_back(static_cast<u32>(vi));
                        }
                    } else if (editMode == mesh_edit::EditMode::Edge && sel.edges.empty() && state->selectionMode == "edge") {
                        for (const auto& ck : state->selectedComponents) {
                            mesh_edit::EdgeKey ek{};
                            if (parseEdgeToken(ck, nVerts, ek)) sel.edges.push_back(ek);
                        }
                    }
                }
                const bool hasTarget = (editMode == mesh_edit::EditMode::Vertex && !sel.vertices.empty()) ||
                                       (editMode == mesh_edit::EditMode::Edge && !sel.edges.empty()) ||
                                       (editMode == mesh_edit::EditMode::Polygon && !sel.faces.empty());
                if (!hasTarget) return {false, "No valid components specified for delete"};
                mesh_edit::deleteSelectedComponents(cm, sel, editMode, &sourceFaces);
                hasSourceFacesMap = true;
                if (scene.selectedEntity() == id) state->selectedComponents.clear();
                captureSelHistory = true;
            } else {
                return {false, "Unsupported mesh.edit op: " + op};
            }
            auto meshUnchanged = [](const CanonicalMesh& a, const CanonicalMesh& b) -> bool {
                auto sameVec3 = [](const std::vector<Vec3f>& x, const std::vector<Vec3f>& y) {
                    if (x.size() != y.size()) return false;
                    for (size_t i = 0; i < x.size(); ++i) {
                        if (x[i].x != y[i].x || x[i].y != y[i].y || x[i].z != y[i].z) return false;
                    }
                    return true;
                };
                auto sameVec2 = [](const std::vector<Vec2f>& x, const std::vector<Vec2f>& y) {
                    if (x.size() != y.size()) return false;
                    for (size_t i = 0; i < x.size(); ++i) {
                        if (x[i].x != y[i].x || x[i].y != y[i].y) return false;
                    }
                    return true;
                };
                return sameVec3(a.positions, b.positions) &&
                       sameVec3(a.normals, b.normals) &&
                       sameVec2(a.uvs, b.uvs) &&
                       a.indices == b.indices &&
                       a.vertexEdgeFlags == b.vertexEdgeFlags &&
                       a.vertexSoftWeights == b.vertexSoftWeights &&
                       a.triEdgeFlags == b.triEdgeFlags &&
                       a.triCurvatureMask == b.triCurvatureMask &&
                       a.triCellIds == b.triCellIds &&
                       a.triMaterialIds == b.triMaterialIds &&
                       a.materialPalette == b.materialPalette &&
                       a.hasAuthoredUv == b.hasAuthoredUv &&
                       a.hasCustomUvProjection == b.hasCustomUvProjection &&
                       a.creaseAngleDeg == b.creaseAngleDeg;
            };
            const bool didMutate = !meshUnchanged(before, cm);
            u32 targetMi = origMi;
            if (didMutate) {
                if (sharedMeshSlot) {
                    targetMi = static_cast<u32>(meshes->size());
                    meshes->push_back(std::move(working));
                } else {
                    (*meshes)[origMi] = std::move(working);
                }
                scene.setMeshIndex(id, targetMi, (*meshes)[targetMi].sphere);
            }
            const CanonicalMesh& finalMesh = (*meshes)[targetMi];
            if (didMutate && (hasSourceFacesMap || !sourceFaces.empty()) && beforeMatTags.has_value()) {
                scene.remapEntityMaterialFaceTagsBySourceFaces(id, sourceFaces);
            }
            std::optional<MorphTag> beforeMorph;
            if (didMutate) {
                if (MorphTag* mt = scene.morphTag(id); mt && !mt->isSplineDomain && mt->mode == MorphMode::Modelling) {
                    beforeMorph = *mt;
                    mt->adaptPolygonReference(finalMesh);
                    scene.markCadDirty();
                }
            }
            if (captureSelHistory) {
                const CompSelSnap afterSel = captureCompSel();
                const bool selChanged = (beforeSel.mode != afterSel.mode || beforeSel.components != afterSel.components ||
                                         beforeSel.owners != afterSel.owners);
                if (didMutate || selChanged) {
                    commitMeshUndo(id, targetMi, std::move(before), "Mesh Edit (" + op + ")", beforeSel, afterSel,
                                   didMutate ? std::move(beforeMatTags) : std::nullopt, true, origMi,
                                   didMutate ? std::move(beforeMorph) : std::nullopt);
                }
            } else if (didMutate) {
                commitMeshUndo(id, targetMi, std::move(before), "Mesh Edit (" + op + ")", std::nullopt, std::nullopt,
                               std::move(beforeMatTags), true, origMi, std::move(beforeMorph));
            }
            const u32 outLogVerts = mesh_edit::LogicalMeshTopology::build(finalMesh).logicalVertexCount();
            const u32 outTris     = static_cast<u32>(finalMesh.indices.size() / 3u);
            std::ostringstream oss;
            oss << "{\"id\":" << jsonEscapeStr(scene.guids()[scene.toDense(id)].toHex())
                << ",\"changed\":" << (didMutate ? "true" : "false")
                << ",\"vertices\":" << outLogVerts
                << ",\"triangles\":" << outTris;
            if (createdVertexOut.has_value()) oss << ",\"createdVertex\":" << *createdVertexOut;
            oss << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"mesh.toSplinePatch", "Convert a polygon mesh entity into an editable SplinePatch in-place (1 Undo)",
         {{"id", ArgType::EntityId, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            SplineCageData cage{};
            const f32 ang = std::clamp((*meshes)[mi].creaseAngleDeg, 1.0f, 180.0f);
            if (!spline_edit::convertMeshToSplinePatch((*meshes)[mi], cage, ang)) return {false, "To SplinePatch failed"};
            if (!scene.convertMeshEntityToSplinePatchInPlace(id, std::move(cage), *meshes, true)) {
                return {false, "In-place SplinePatch conversion failed"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return {true, formatCanonicalEntityJson(scene, meshes, id, false, nullptr), id};
        });

    bus.registerCommand(
        {"spline.inspect", "Inspect spline/SplinePatch cage vertices, segments, cells, and patch settings",
         {{"id", ArgType::EntityId, true}, {"cells", ArgType::Bool, false}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            auto [splineEid, sd] = resolveEditableSpline(id);
            SplineNodeData generated;
            if (!sd) {
                SceneStore::ProfileSurface surface;
                if (!scene.buildGeneratorCage(id, surface, SceneStore::ProfilePurpose::Inspect))
                    return {false, surface.error.empty() ? "Entity has no spline cage" : surface.error};
                generated.cage = std::move(surface.cage);
                generated.isSurfacePatch = true;
                splineEid = id;
                sd = &generated;
            }
            const u32 ownerSl = scene.toDense(id);
            const u32 srcSl   = scene.toDense(splineEid);
            const bool isPatch = sd->isSurfacePatch || (scene.kinds()[ownerSl] == EntityKind::SplinePatch);
            const bool editable = (scene.kinds()[srcSl] == EntityKind::Spline || scene.kinds()[srcSl] == EntityKind::SplinePatch);
            const u32 subdiv = (scene.splinePatchParams(id)) ? scene.splinePatchParams(id)->subdiv : sd->subdiv;
            const auto& cage = sd->cage;

            auto vertKey = [&](u32 vi) -> std::string {
                if (vi < cage.vertices.size() && !cage.vertices[vi].id.empty()) return cage.vertices[vi].id;
                return "v" + std::to_string(vi);
            };
            auto segKey = [&](u32 si) -> std::string {
                if (si < cage.segments.size() && !cage.segments[si].id.empty()) return cage.segments[si].id;
                return "e" + std::to_string(si);
            };

            std::ostringstream oss;
            oss.precision(std::numeric_limits<f64>::max_digits10);
            auto writeMm = [&](Vec3d v) {
                const auto p = splineMillimetres(v);
                oss << "[" << p.x << "," << p.y << "," << p.z << "]";
            };
            oss << "{\"owner\":" << jsonEscapeStr(scene.guids()[ownerSl].toHex())
                << ",\"id\":" << jsonEscapeStr(scene.guids()[srcSl].toHex())
                << ",\"editable\":" << (editable ? "true" : "false")
                << ",\"vertices\":" << cage.vertices.size()
                << ",\"segments\":" << cage.segments.size()
                << ",\"cells\":" << cage.sourceCells.size()
                << ",\"isSurfacePatch\":" << (isPatch ? "true" : "false")
                << ",\"subdiv\":" << subdiv
                << ",\"data\":{\"vertices\":{";
            for (u32 i = 0; i < cage.vertices.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(vertKey(i)) << ":";
                writeMm(cage.vertices[i].pos);
            }
            oss << "},\"segments\":{";
            for (u32 i = 0; i < cage.segments.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& s = cage.segments[i];
                const auto key = jsonEscapeStr(segKey(i));
                oss << key << ":{\"id\":" << key << ",\"a\":" << jsonEscapeStr(vertKey(s.a))
                    << ",\"b\":" << jsonEscapeStr(vertKey(s.b)) << ",\"sequence\":" << jsonEscapeStr(s.sequence);
                oss << ",\"ha\":"; writeMm(s.ha);
                oss << ",\"hb\":"; writeMm(s.hb);
                if (s.hasSoft) oss << ",\"soft\":" << (s.soft ? "true" : "false");
                if (s.approxAngle) oss << ",\"approximation\":{\"angle\":" << *s.approxAngle << "}";
                if (s.hasBoundary) oss << ",\"boundary\":" << (s.boundary ? "true" : "false");
                oss << "}";
            }
            oss << "},\"sequences\":[";
            for (size_t i = 0; i < cage.sequences.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& seq = cage.sequences[i];
                oss << "{\"id\":" << jsonEscapeStr(seq.id.empty() ? ("s" + std::to_string(i)) : seq.id)
                    << ",\"closed\":" << (seq.closed ? "true" : "false")
                    << ",\"first\":" << (seq.first < cage.vertices.size() ? jsonEscapeStr(vertKey(seq.first)) : "null")
                    << ",\"segments\":[";
                for (size_t j = 0; j < seq.segments.size(); ++j) {
                    if (j > 0) oss << ",";
                    oss << jsonEscapeStr(segKey(seq.segments[j]));
                }
                oss << "]}";
            }
            oss << "],\"version\":" << cage.version << ",\"next\":" << cage.nextId
                << ",\"approximation\":{\"angle\":" << cage.approxAngle << "},\"freeHandles\":{";
            for (size_t i = 0; i < cage.freeHandles.size(); ++i) {
                if (i) oss << ",";
                const auto& h = cage.freeHandles[i];
                oss << jsonEscapeStr(vertKey(h.vertex)) << ":{\"in\":"; writeMm(h.in);
                oss << ",\"out\":"; writeMm(h.out);
                oss << "}";
            }
            oss << "}";
            if (editable && cage.version == 4) {
                oss << ",\"sourceCells\":[";
                for (size_t c = 0; c < cage.sourceCells.size(); ++c) {
                    if (c) oss << ",";
                    oss << "{\"loops\":[";
                    const auto& loops = cage.sourceCells[c].loops;
                    for (size_t j = 0; j < loops.size(); ++j) {
                        if (j) oss << ",";
                        oss << "[";
                        for (size_t k = 0; k < loops[j].size(); ++k) {
                            if (k) oss << ",";
                            const auto& ref = loops[j][k];
                            oss << "{\"edge\":" << jsonEscapeStr(segKey(ref.edge))
                                << ",\"reversed\":" << (ref.reversed ? "true" : "false") << "}";
                        }
                        oss << "]";
                    }
                    oss << "]}";
                }
                oss << "]";
            }
            oss << "}}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"spline.border", "Enable or disable SplinePatch border constraint on spline segments (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"segments", ArgType::Any, true}, {"enabled", ArgType::Bool, true}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            SplineNodeData next = *sd;
            std::vector<u32> segs;
            const auto* sStr = CommandBus::getArg<std::string>(args, "segments");
            if (!sStr || sStr->empty()) return {false, "segments array is required"};
            SimpleJson arr{};
            if (!parseSimpleJson(*sStr, arr) || arr.k != SimpleJson::K::Arr || arr.a.empty()) {
                return {false, "segments must be a non-empty JSON array"};
            }
            for (const auto& el : arr.a) {
                i64 iv = -1;
                if (el.asExactInt(iv)) {
                    if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) {
                        return {false, "Spline segment index out of range"};
                    }
                    segs.push_back(static_cast<u32>(iv));
                } else if (el.k == SimpleJson::K::Str) {
                    bool matched = false;
                    for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                        const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                        if (sk == el.s || next.cage.segments[i].id == el.s) {
                            segs.push_back(i);
                            matched = true;
                            break;
                        }
                    }
                    if (!matched) return {false, "Unknown spline segment: " + el.s};
                } else {
                    return {false, "Invalid spline segment reference"};
                }
            }
            bool borderChanged = false;
            for (u32 si : segs) {
                if (!next.cage.segments[si].hasBoundary || next.cage.segments[si].boundary != en) {
                    next.cage.segments[si].hasBoundary = true;
                    next.cage.segments[si].boundary    = en;
                    borderChanged = true;
                }
            }
            if (borderChanged) {
                next.cage.sourceCells.clear();
                scene.setSplineData(id, next, true);
            }
            return {true, en ? "Border enabled" : "Border cleared", reqId};
        });

    bus.registerCommand(
        {"spline.delete", "Delete specified spline vertices or segments (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, false}, {"segments", ArgType::Any, false}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            spline_edit::SplineSelection sel{};
            if (const auto* vStr = CommandBus::getArg<std::string>(args, "vertices"); vStr && !vStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*vStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "vertices must be a JSON array"};
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (el.asExactInt(iv)) {
                        if (iv < 0 || static_cast<size_t>(iv) >= next.cage.vertices.size()) return {false, "Spline vertex index out of range"};
                        sel.vertices.push_back(static_cast<u32>(iv));
                    } else if (el.k == SimpleJson::K::Str) {
                        bool matched = false;
                        for (u32 i = 0; i < next.cage.vertices.size(); ++i) {
                            const std::string vk = next.cage.vertices[i].id.empty() ? ("v" + std::to_string(i)) : next.cage.vertices[i].id;
                            if (vk == el.s || next.cage.vertices[i].id == el.s) { sel.vertices.push_back(i); matched = true; break; }
                        }
                        if (!matched) return {false, "Unknown spline vertex: " + el.s};
                    } else {
                        return {false, "Invalid spline vertex reference"};
                    }
                }
            }
            if (const auto* sStr = CommandBus::getArg<std::string>(args, "segments"); sStr && !sStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*sStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "segments must be a JSON array"};
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (el.asExactInt(iv)) {
                        if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) return {false, "Spline segment index out of range"};
                        sel.segments.push_back(static_cast<u32>(iv));
                    } else if (el.k == SimpleJson::K::Str) {
                        bool matched = false;
                        for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                            const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                            if (sk == el.s || next.cage.segments[i].id == el.s) { sel.segments.push_back(i); matched = true; break; }
                        }
                        if (!matched) return {false, "Unknown spline segment: " + el.s};
                    } else {
                        return {false, "Invalid spline segment reference"};
                    }
                }
            }
            if (sel.empty()) return {false, "Specify vertices or segments to delete"};
            const u32 removed = spline_edit::deleteSplineSelection(next.cage, sel, true);
            if (next.cage.segments.empty()) {
                // AGENTS.md Component Delete: deleting the last spline segment removes its source owner in the same transaction!
                scene.deleteEntitiesWithUndo(std::span<const EntityId>(&id, 1), true);
                return {true, "Deleted last spline segment and owner", reqId};
            }
            scene.setSplineData(id, next, true);
            return {true, "Deleted " + std::to_string(removed) + " spline element(s)", reqId};
        });

    bus.registerCommand(
        {"spline.lineCut", "Cut an editable spline with a finite polyline in active viewport screen coordinates (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"line", ArgType::Any, true},
          {"visibleOnly", ArgType::Bool, false}, {"useSelection", ArgType::Bool, false}, {"segments", ArgType::Any, false}}},
        [&scene, state, meshes, resolveEditableSpline, captureCompSel](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const auto* line = CommandBus::getArg<std::string>(args, "line");
            SimpleJson list{};
            if (!line || !parseSimpleJson(*line, list) || list.k != SimpleJson::K::Arr ||
                list.a.size() < 2 || list.a.size() > 1000) {
                return {false, "Line Cut requires 2 to 1000 screen points", {}, "INVALID_ARGUMENT"};
            }
            spline_line_cut::Options options{};
            options.line.reserve(list.a.size());
            for (const auto& pt : list.a) {
                if (pt.k != SimpleJson::K::Arr || pt.a.size() != 2 ||
                    pt.a[0].k != SimpleJson::K::Num || pt.a[1].k != SimpleJson::K::Num ||
                    !std::isfinite(pt.a[0].n) || !std::isfinite(pt.a[1].n)) {
                    return {false, "Expected finite [x,y] screen points", {}, "INVALID_ARGUMENT"};
                }
                options.line.push_back({pt.a[0].n, pt.a[1].n});
            }
            const auto* useSel = CommandBus::getArg<bool>(args, "useSelection");
            const auto mode = getLiveSelectionMode(state);
            const bool selected = scene.selectedEntity() == id || scene.selectedEntity() == reqId;
            if (args.contains("segments")) {
                const auto* segs = CommandBus::getArg<std::string>(args, "segments");
                SimpleJson array{};
                if (!segs || !parseSimpleJson(*segs, array) || array.k != SimpleJson::K::Arr || array.a.size() > 200000)
                    return {false, "Expected spline segment IDs", {}, "INVALID_ARGUMENT"};
                options.hasSegmentsFilter = true;
                options.segments.reserve(array.a.size());
                for (auto& v : array.a) {
                    if (v.k != SimpleJson::K::Str) return {false, "Expected a spline segment ID", {}, "INVALID_ARGUMENT"};
                    options.segments.push_back(std::move(v.s));
                }
            } else if ((!useSel || *useSel) && selected && !state->selectedComponents.empty()) {
                if (mode == "edge") {
                    options.hasSegmentsFilter = true;
                    options.segments = state->selectedComponents;
                } else if (mode == "polygon") {
                    for (const auto& tok : state->selectedComponents) {
                        const auto cell = splineCellIndex(tok);
                        if (!cell) return {false, "Invalid selected spline cell"};
                        options.cells.push_back(*cell);
                    }
                    options.hasCellsFilter = !options.cells.empty();
                }
            }

            refreshTransforms(scene, *state);
            const auto [camera, width, height] = activePane(*state);
            const auto* visible = CommandBus::getArg<bool>(args, "visibleOnly");
            const auto shading = scene.savedViewShading(static_cast<u8>(state->activeViewIndex));
            const bool testDepth = (!visible || *visible) && (state->viewport.surfaceShaded ?
                state->viewport.surfaceShaded() : (shading < 3 || shading > 5));
            spline_line_cut::Result cut{};
            std::string error;
            if (!cutSplineInView(scene, id, meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{},
                                 camera, width, height, testDepth, std::move(options), cut, error)) {
                return {false, error};
            }
            if (cut.changed) {
                HistoryCustomOp op{};
                if (selected && mode != "object") {
                    CompSelSnap before = captureCompSel();
                    CompSelSnap after{before.owners, mode, {}};
                    if (mode == "edge") after.components = cut.segments;
                    if (mode == "vertex") after.components = cut.vertices;
                    const auto restore = makeRestoreCompSel(scene, state);
                    const auto bytes = [](const CompSelSnap& s) {
                        u64 size = sizeof(s) + s.owners.capacity() * sizeof(Guid128) +
                            s.components.capacity() * sizeof(std::string) + s.mode.capacity() + 1;
                        for (const auto& id : s.components) size += id.capacity() + 1;
                        return size;
                    };
                    op.approxBytes += bytes(before) + bytes(after);
                    op.sceneUndoFn = [restore, snap = std::move(before)](SceneStore& self) { restore(self, snap); };
                    op.sceneRedoFn = [restore, snap = std::move(after)](SceneStore& self) { restore(self, snap); };
                    op.sceneRedoFn(scene);
                }
                commitSplineCut(scene, id, cut, std::move(op));
            }
            std::string reply = "{\"id\":" + jsonEscapeStr(scene.guids()[scene.toDense(id)].toHex()) +
                ",\"changed\":" + (cut.changed ? "true" : "false");
            const auto append = [&](const std::vector<std::string>& ids) {
                reply += "[";
                for (size_t i = 0; i < ids.size(); ++i) {
                    if (i) reply += ",";
                    reply += jsonEscapeStr(ids[i]);
                }
                reply += "]";
            };
            reply += ",\"vertices\":";
            append(cut.vertices);
            reply += ",\"segments\":";
            append(cut.segments);
            return {true, reply + "}", id};
        });

    bus.registerCommand(
        {"spline.outline", "Offset spline segments with optional inner/connect quad ring (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"distance", ArgType::Double, true},
          {"segments", ArgType::Any, false}, {"inner", ArgType::Bool, false}}},
        [&scene, readDouble, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            const f64 distMm = readDouble(args, "distance", 200.0);
            if (!std::isfinite(distMm)) return {false, "distance must be finite"};
            std::vector<u32> segs;
            if (const auto* sStr = CommandBus::getArg<std::string>(args, "segments"); sStr && !sStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*sStr, arr) || arr.k != SimpleJson::K::Arr) {
                    return {false, "segments must be a JSON array"};
                }
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (el.asExactInt(iv)) {
                        if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) {
                            return {false, "Spline segment index out of range"};
                        }
                        segs.push_back(static_cast<u32>(iv));
                    } else if (el.k == SimpleJson::K::Str) {
                        bool matched = false;
                        for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                            const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                            if (sk == el.s || next.cage.segments[i].id == el.s) {
                                segs.push_back(i);
                                matched = true;
                                break;
                            }
                        }
                        if (!matched) return {false, "Unknown spline segment: " + el.s};
                    } else {
                        return {false, "Invalid spline segment reference"};
                    }
                }
                if (segs.empty()) return {false, "segments must not be empty"};
            } else {
                segs.resize(next.cage.segments.size());
                for (u32 i = 0; i < segs.size(); ++i) segs[i] = i;
            }
            const bool inner = CommandBus::getArg<bool>(args, "inner") ? *CommandBus::getArg<bool>(args, "inner") : false;
            const f64 dist = distMm * 0.001;
            const auto added = spline_edit::outlineSplineSelection(next.cage, segs, dist, inner);
            if (!added.empty()) scene.setSplineData(id, next, true);
            std::ostringstream oss;
            oss << "{\"addedSegments\":" << added.size()
                << ",\"generated\":{\"segments\":[";
            for (size_t i = 0; i < added.size(); ++i) {
                if (i > 0) oss << ",";
                const u32 si = added[i];
                const std::string sk = (si < next.cage.segments.size() && !next.cage.segments[si].id.empty())
                                           ? next.cage.segments[si].id
                                           : ("e" + std::to_string(si));
                oss << jsonEscapeStr(sk);
            }
            oss << "]},\"report\":{\"backend\":\"offset-analytic-cubic-r48\"}}";
            return {true, oss.str(), reqId};
        });

    bus.registerCommand(
        {"spline.rebuild", "Rebuild SplinePatch surface cells and evaluate live CAD surface",
         {{"id", ArgType::EntityId, true}}},
        [&scene, meshes, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto [splineEid, sd] = resolveEditableSpline(id);
            (void)splineEid;
            if (!sd && scene.kinds()[scene.toDense(id)] != EntityKind::SplinePatch) {
                return {false, "Entity has no spline cage"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            scene.markCadDirty();
            if (meshes) {
                std::vector<u32> reb;
                scene.evaluateCadGenerators(*meshes, reb);
            }
            return {true, "Rebuilt spline surface", id};
        });

    bus.registerCommand(
        {"spline.replace", "Replace spline cage data from structured data object (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"data", ArgType::Any, true}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            if (!reqId.isValid() || !scene.isAlive(reqId)) return {false, "Entity not alive"};
            const EntityKind reqKind = scene.kinds()[scene.toDense(reqId)];
            if (reqKind == EntityKind::ParamSpline) {
                return {false, "Parametric spline is not editable; make it editable first"};
            }
            const auto [resId, curSd] = resolveEditableSpline(reqId);
            if (!curSd && reqKind == EntityKind::SplinePatch) {
                return {false, "SplinePatch has multiple or non-editable sources; edit a specific source spline"};
            }
            if (!curSd && reqKind != EntityKind::Spline) {
                return {false, "Entity is not a spline"};
            }
            const EntityId id = resId.isValid() ? resId : reqId;
            if (scene.kinds()[scene.toDense(id)] != EntityKind::Spline) {
                return {false, "Parametric spline is not editable; make it editable first"};
            }
            const auto* dStr = CommandBus::getArg<std::string>(args, "data");
            if (!dStr || dStr->empty()) return {false, "data is required"};
            SimpleJson root{};
            if (!parseSimpleJson(*dStr, root)) return {false, "data must be valid JSON"};

            auto parseVec3Mm = [](const SimpleJson& j, Vec3d& out) -> bool {
                if (j.k != SimpleJson::K::Arr || j.a.size() != 3u) return false;
                for (size_t i = 0; i < 3u; ++i) {
                    if (j.a[i].k != SimpleJson::K::Num || !std::isfinite(j.a[i].n)) return false;
                }
                out = {j.a[0].n, j.a[1].n, j.a[2].n};
                return true;
            };

            SplineNodeData next{};
            if (curSd) next = *curSd;
            next.cage = SplineCageData{};

            if (root.k == SimpleJson::K::Arr) {
                if (root.a.size() < 2u) return {false, "data must include at least 2 control points"};
                std::vector<Vec3d> pts;
                pts.reserve(root.a.size());
                for (const auto& el : root.a) {
                    Vec3d p{};
                    if (!parseVec3Mm(el, p)) return {false, "Each spline point must be a finite [x,y,z] triple"};
                    pts.push_back(p * 0.001);
                }
                u32 prev = kInvalidU32;
                for (const Vec3d& p : pts) {
                    prev = spline_edit::appendSplinePoint(next.cage, p, prev, false, false);
                }
                scene.setSplineData(id, next, true);
                return {true, "Replaced spline cage (" + std::to_string(pts.size()) + " pts)", reqId};
            }

            if (root.k == SimpleJson::K::Obj) {
                const SimpleJson* vertsJ = root.find("vertices");
                const SimpleJson* segsJ  = root.find("segments");
                if (!vertsJ || vertsJ->k != SimpleJson::K::Obj || vertsJ->o.empty()) {
                    return {false, "Structured spline data requires non-empty 'vertices' object"};
                }
                if (!segsJ || segsJ->k != SimpleJson::K::Obj) {
                    return {false, "Structured spline data requires 'segments' object"};
                }
                std::unordered_map<std::string, u32> vertIdxById;
                std::unordered_map<std::string, u32> segIdxById;
                auto readAngle = [](const SimpleJson& approx, f64& value) {
                    const auto* angle = approx.find("angle");
                    if (!angle || angle->k != SimpleJson::K::Num || !std::isfinite(angle->n) || angle->n <= 0) return false;
                    value = angle->n;
                    return true;
                };
                if (const auto* version = root.find("version")) {
                    i64 n;
                    if (!version->asExactInt(n) || n < 1 || n > std::numeric_limits<u16>::max())
                        return {false, "Invalid spline version"};
                    next.cage.version = static_cast<u16>(n);
                }
                if (const auto* approx = root.find("approximation"); approx && !readAngle(*approx, next.cage.approxAngle))
                    return {false, "Invalid spline approximation"};
                for (const auto& [vk, vv] : vertsJ->o) {
                    Vec3d p{};
                    if (!parseVec3Mm(vv, p)) return {false, "Structured vertex '" + vk + "' must be a finite [x,y,z] triple"};
                    const u32 idx = static_cast<u32>(next.cage.vertices.size());
                    if (vk.empty() || !vertIdxById.emplace(vk, idx).second) {
                        return {false, "Duplicate or empty spline vertex ID: " + vk};
                    }
                    next.cage.vertices.push_back({vk, p});
                }
                if (const auto* free = root.find("freeHandles")) {
                    if (free->k != SimpleJson::K::Obj) return {false, "freeHandles must be an object"};
                    std::unordered_set<u32> seen;
                    for (const auto& [v, pair] : free->o) {
                        const auto it = vertIdxById.find(v);
                        if (it == vertIdxById.end() || !seen.insert(it->second).second)
                            return {false, "Invalid free handle vertex: " + v};
                        const auto* in = pair.find("in");
                        const auto* out = pair.find("out");
                        SplineFreeHandle h{it->second};
                        if (!in || !out || !parseVec3Mm(*in, h.in) || !parseVec3Mm(*out, h.out))
                            return {false, "Invalid free handles at vertex: " + v};
                        next.cage.freeHandles.push_back(h);
                    }
                }
                for (const auto& [sk, sv] : segsJ->o) {
                    if (sv.k != SimpleJson::K::Obj) return {false, "Segment '" + sk + "' must be a JSON object"};
                    const SimpleJson* aJ = sv.find("a");
                    const SimpleJson* bJ = sv.find("b");
                    if (!aJ || aJ->k != SimpleJson::K::Str || !bJ || bJ->k != SimpleJson::K::Str) {
                        return {false, "Segment '" + sk + "' requires string endpoints 'a' and 'b'"};
                    }
                    auto itA = vertIdxById.find(aJ->s);
                    auto itB = vertIdxById.find(bJ->s);
                    if (itA == vertIdxById.end() || itB == vertIdxById.end()) {
                        return {false, "Segment '" + sk + "' references unknown vertex"};
                    }
                    if (itA->second == itB->second) {
                        return {false, "Segment '" + sk + "' cannot connect a vertex to itself"};
                    }
                    SplineSegment seg{};
                    seg.id = sk;
                    seg.a  = itA->second;
                    seg.b  = itB->second;
                    if (const SimpleJson* haJ = sv.find("ha")) {
                        if (!parseVec3Mm(*haJ, seg.ha)) return {false, "Segment '" + sk + "' has invalid 'ha'"};
                    }
                    if (const SimpleJson* hbJ = sv.find("hb")) {
                        if (!parseVec3Mm(*hbJ, seg.hb)) return {false, "Segment '" + sk + "' has invalid 'hb'"};
                    }
                    if (const auto* sequence = sv.find("sequence")) {
                        if (sequence->k != SimpleJson::K::Str) return {false, "Invalid spline segment sequence"};
                        seg.sequence = sequence->s;
                    }
                    if (const auto* soft = sv.find("soft")) {
                        if (soft->k != SimpleJson::K::Bool) return {false, "Invalid spline segment softness"};
                        seg.hasSoft = true;
                        seg.soft = soft->b;
                    }
                    if (const auto* approx = sv.find("approximation")) {
                        f64 angle;
                        if (!readAngle(*approx, angle)) return {false, "Invalid spline segment approximation"};
                        seg.approxAngle = angle;
                    }
                    if (const SimpleJson* bdJ = sv.find("boundary")) {
                        if (bdJ->k != SimpleJson::K::Bool) return {false, "Segment '" + sk + "' has invalid 'boundary'"};
                        seg.hasBoundary = true;
                        seg.boundary    = bdJ->b;
                    }
                    const u32 idx = static_cast<u32>(next.cage.segments.size());
                    if (sk.empty() || !segIdxById.emplace(sk, idx).second) {
                        return {false, "Duplicate or empty spline segment ID: " + sk};
                    }
                    next.cage.segments.push_back(std::move(seg));
                }
                if (const SimpleJson* seqsJ = root.find("sequences")) {
                    if (seqsJ->k != SimpleJson::K::Arr) return {false, "sequences must be a JSON array"};
                    std::vector<bool> owned(next.cage.segments.size());
                    for (size_t i = 0; i < seqsJ->a.size(); ++i) {
                        const auto& sqJ = seqsJ->a[i];
                        if (sqJ.k != SimpleJson::K::Obj) return {false, "Each sequence must be a JSON object"};
                        SplineSequence seq{};
                        if (const SimpleJson* idJ = sqJ.find("id"); idJ && idJ->k == SimpleJson::K::Str) seq.id = idJ->s;
                        else seq.id = "s" + std::to_string(i);
                        if (const SimpleJson* clJ = sqJ.find("closed"); clJ && clJ->k == SimpleJson::K::Bool) seq.closed = clJ->b;
                        if (const SimpleJson* fiJ = sqJ.find("first"); fiJ && fiJ->k == SimpleJson::K::Str) {
                            auto itF = vertIdxById.find(fiJ->s);
                            if (itF == vertIdxById.end()) return {false, "Sequence first vertex not found"};
                            seq.first = itF->second;
                        }
                        if (const SimpleJson* ssJ = sqJ.find("segments")) {
                            if (ssJ->k != SimpleJson::K::Arr) return {false, "Sequence segments must be an array"};
                            for (const auto& sIdJ : ssJ->a) {
                                if (sIdJ.k != SimpleJson::K::Str) return {false, "Sequence segment ID must be a string"};
                                auto itS = segIdxById.find(sIdJ.s);
                                if (itS == segIdxById.end()) return {false, "Sequence references unknown segment"};
                                auto& edge = next.cage.segments[itS->second];
                                if (owned[itS->second] || (!edge.sequence.empty() && edge.sequence != seq.id))
                                    return {false, "Invalid spline segment ownership"};
                                owned[itS->second] = true;
                                edge.sequence = seq.id;
                                seq.segments.push_back(itS->second);
                            }
                        }
                        next.cage.sequences.push_back(std::move(seq));
                    }
                }
                if (const auto* cells = root.find("sourceCells")) {
                    if (cells->k != SimpleJson::K::Arr) return {false, "Invalid spline source cells"};
                    next.cage.version = 4;
                    for (const auto& cell : cells->a) {
                        const auto* loops = cell.find("loops");
                        if (!loops || loops->k != SimpleJson::K::Arr)
                            return {false, "Invalid authored surface cell"};
                        auto& out = next.cage.sourceCells.emplace_back();
                        for (const auto& refs : loops->a) {
                            if (refs.k != SimpleJson::K::Arr)
                                return {false, "Invalid authored surface boundary"};
                            auto& loop = out.loops.emplace_back();
                            loop.reserve(refs.a.size());
                            for (const auto& ref : refs.a) {
                                const auto* edge = ref.find("edge");
                                const auto* reverse = ref.find("reversed");
                                if (!edge || edge->k != SimpleJson::K::Str || (reverse && reverse->k != SimpleJson::K::Bool))
                                    return {false, "Invalid authored surface edge"};
                                const auto it = segIdxById.find(edge->s);
                                if (it == segIdxById.end()) return {false, "Unknown authored surface edge"};
                                loop.push_back({it->second, reverse && reverse->b});
                            }
                        }
                    }
                    if (!validSplineBoundaries(next.cage)) return {false, "Invalid authored surface boundary"};
                }
                if (const auto* counter = root.find("next")) {
                    i64 n;
                    if (!counter->asExactInt(n) || n < 0 || n > std::numeric_limits<u32>::max())
                        return {false, "Invalid spline ID counter"};
                    next.cage.nextId = static_cast<u32>(n);
                } else next.cage.nextId = syncSplineNextId(next.cage);
                // Match the Web kernel's validation units before committing the scene in metres.
                const auto validation = spline_authoring::validateSpline(next.cage);
                if (!validation.ok) return {false, validation.errors.front()};
                rescaleSplineCage(next.cage, 0.001);
                scene.setSplineData(id, next, true);
                return {true, "Replaced structured spline cage (" + std::to_string(next.cage.vertices.size()) + " pts)", reqId};
            }

            return {false, "data must be a point array or structured cage object"};
        });

    bus.registerCommand(
        {"spline.tangents", "Set spline vertex tangent action (equal|hard|smooth|break|soft) (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}, {"action", ArgType::String, true}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const std::string m = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (m != "hard" && m != "soft" && m != "equal" && m != "smooth" && m != "break") {
                return {false, "Unknown spline.tangents action: " + m};
            }
            SplineNodeData next = *sd;
            std::vector<u32> verts;
            const auto* vStr = CommandBus::getArg<std::string>(args, "vertices");
            if (!vStr || vStr->empty()) return {false, "vertices array is required"};
            SimpleJson arr{};
            if (!parseSimpleJson(*vStr, arr) || arr.k != SimpleJson::K::Arr || arr.a.empty()) {
                return {false, "vertices must be a non-empty JSON array"};
            }
            std::unordered_map<std::string, u32> byId;
            for (const auto& el : arr.a) {
                i64 iv = -1;
                if (el.asExactInt(iv)) {
                    if (iv < 0 || static_cast<size_t>(iv) >= next.cage.vertices.size()) {
                        return {false, "Spline vertex index out of range"};
                    }
                    verts.push_back(static_cast<u32>(iv));
                } else if (el.k == SimpleJson::K::Str) {
                    if (byId.empty()) {
                        byId.reserve(next.cage.vertices.size());
                        for (u32 i = 0; i < next.cage.vertices.size(); ++i) {
                            const auto& key = next.cage.vertices[i].id;
                            byId.try_emplace(key, i);
                            if (key.empty()) byId.try_emplace("v" + std::to_string(i), i);
                        }
                    }
                    const auto it = byId.find(el.s);
                    if (it == byId.end()) return {false, "Unknown spline vertex: " + el.s};
                    verts.push_back(it->second);
                } else {
                    return {false, "Invalid spline vertex reference"};
                }
            }
            using Mode = spline_edit::TangentMode;
            const auto mode = m == "equal" ? Mode::Equal :
                              m == "hard" || m == "break" ? Mode::Hard : Mode::Soft;
            if (spline_edit::setVertexHandles(next.cage, verts, mode)) scene.setSplineData(id, next, true);
            return {true, "Updated spline tangents (" + m + ")", reqId};
        });

    bus.registerCommand(
        {"instance.files", "List external FileInstance links in the scene", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[";
            bool first = true;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (const auto* ip = scene.instanceParams(eid); ip && !ip->externalFile.empty()) {
                    if (!first) oss << ",";
                    first = false;
                    const std::string* err = scene.entityError(eid);
                    const std::string status = err ? "error" : "ready";
                    oss << "{\"id\":" << jsonEscapeStr(scene.guids()[i].toHex()) << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                        << ",\"path\":" << jsonEscapeStr(ip->externalFile)
                        << ",\"status\":" << jsonEscapeStr(status)
                        << ",\"version\":" << scene.structureRevision()
                        << ",\"error\":" << (err ? jsonEscapeStr(*err) : "null") << "}";
                }
            }
            oss << "]";
            return {true, oss.str()};
        });
}

} // namespace frame::editor::ai_detail
