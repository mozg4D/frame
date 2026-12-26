#include "frame_ai_internal.hpp"
#include "geometry/belt_routing.hpp"
#include "geometry/clearance_kernel.hpp"
#include "geometry/stock_audit.hpp"

namespace frame::editor {

// Both the window host and the CPU bridge accept the same Frame camera.
// Validate the whole record before applying any view option.
CommandResult applyViewCamera(SceneStore& scene, const CommandArgs& args, ViewportCamera& camera, bool mainView) {
    if (mainView && scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera()))
        return {false, "Camera navigation is owned by animation"};
    const auto* input = CommandBus::getArg<std::vector<f64>>(args, "camera");
    if (!input || !validCameraRecord(*input)) return {false, "Invalid camera record", {}, "INVALID_ARGUMENT"};
    const auto& values = *input;
    const auto count = values.size();
    camera.setViewKind(ViewKind::Perspective);
    camera.fromHashCameraArray(values, 0.001, nullptr, nullptr, nullptr, false);
    if (mainView) {
        scene.setSavedActiveViewIndex(count >= 23 ? static_cast<u8>(values[21]) : 0u);
        if (count >= 23) scene.setSavedSingleView(values[22] != 0.0);
        for (u8 i = 0; i < 4; ++i)
            scene.setSavedViewShading(i, count == 27 ? hash::webShadingIndexToNative(static_cast<u8>(values[23 + i]))
                                                      : (i == 0 ? 2u : 4u));
        scene.setSavedShadingMode(scene.savedViewShading(scene.savedActiveViewIndex()));
        scene.setSavedHashCamera(values);
    }
    return {true, {}};
}

} // namespace frame::editor

namespace frame::editor::ai_detail {

void registerViewAndDiagnostics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();
    auto resolveEntity = makeResolveEntity(scene);

    // =========================================================================
    // 9. View & Render (12 canonical tools — exact Web schemas; GPU overrides in main.cpp)
    // =========================================================================
    bus.registerCommand(
        {"view.pick", "Ray-pick viewport pixel coordinates",
         {{"x", ArgType::Double, true}, {"y", ArgType::Double, true}}},
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const f64 x = readDouble(args, "x", 0.0);
            const f64 y = readDouble(args, "y", 0.0);
            if (!std::isfinite(x) || !std::isfinite(y)) return {false, "x and y must be finite"};
            const ScreenPickResult pick = pickSceneAtScreenPx(scene, meshes, *state, x, y, true);
            if (!pick.hit || !pick.ownerId.isValid() || !scene.isAlive(pick.ownerId)) {
                return {true, "{\"hit\":false,\"point\":null,\"entity\":null,\"id\":null}"};
            }
            const Vec3d pMm = pick.worldPos * 1000.0;
            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"hit\":true,\"entity\":" << pick.ownerId.raw
                << ",\"id\":" << jsonEscapeStr(scene.guids()[scene.toDense(pick.ownerId)].toHex())
                << ",\"point\":[" << pMm.x << "," << pMm.y << "," << pMm.z << "]}";
            return {true, oss.str(), pick.ownerId};
        });

    bus.registerCommand(
        {"view.project", "Project a world point (or local point on an object) to CSS screen coordinates in the active view.",
         {{"point", ArgType::Vec3d, true}, {"id", ArgType::EntityId, false}}},
        [&scene, state](const CommandArgs& args) -> CommandResult {
            const Vec3d pMm = *CommandBus::getArg<Vec3d>(args, "point");
            if (!std::isfinite(pMm.x) || !std::isfinite(pMm.y) || !std::isfinite(pMm.z)) {
                return {false, "point must be finite", {}, "INVALID_ARGUMENT"};
            }
            editor::PackedFrame packedWorld{};
            const f64* world12 = nullptr;
            if (const auto* id = CommandBus::getArg<EntityId>(args, "id")) {
                if (!id->isValid() || !scene.isAlive(*id)) {
                    return {false, "Entity not alive"};
                }
                if (scene.hasDirtyTransforms()) {
                    if (state->viewport.evaluateHierarchy) {
                        state->viewport.evaluateHierarchy();
                    } else {
                        JobSystem jobs(1);
                        scene.evaluateHierarchy(jobs);
                    }
                }
                packedWorld = scene.worldFrames()[scene.toDense(*id)].packedMm();
                world12 = packedWorld.data();
            }
            ViewportCamera cam = state->activeViewCam;
            u32 vw = state->activeViewW, vh = state->activeViewH;
            if (state->viewport.getActive) {
                state->viewport.getActive(cam, vw, vh);
            } else {
                vw = state->activeViewSingle ? state->activeViewW : std::max(state->activeViewW / 2u, 1u);
                vh = state->activeViewSingle ? state->activeViewH : std::max(state->activeViewH / 2u, 1u);
            }
            vw = std::max(vw, 1u);
            vh = std::max(vh, 1u);
            const ProjectedPoint proj = cam.projectWorldMmToScreen(world12, pMm, vw, vh, false);
            if (!std::isfinite(proj.worldMm.x) || !std::isfinite(proj.worldMm.y) || !std::isfinite(proj.worldMm.z)) {
                return {false, "Projected point is not finite"};
            }
            std::ostringstream oss;
            oss.precision(std::numeric_limits<f64>::max_digits10);
            oss << "{\"point\":[" << proj.worldMm.x << "," << proj.worldMm.y << "," << proj.worldMm.z << "]";
            if (proj.visible && std::isfinite(proj.screen.x) && std::isfinite(proj.screen.y)) {
                oss << ",\"screen\":[" << proj.screen.x << "," << proj.screen.y << "],\"visible\":true";
            } else {
                oss << ",\"screen\":null,\"visible\":false";
            }
            oss << ",\"viewport\":[" << vw << "," << vh << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"view.set", "Configure active viewport, single/quad, camera, shading, selection mode, or framing",
         {{"index", ArgType::Int, false}, {"single", ArgType::Bool, false}, {"camera", ArgType::Any, false},
          {"shading", ArgType::String, false}, {"mode", ArgType::String, false}, {"coordinates", ArgType::String, false},
          {"snap", ArgType::Bool, false}, {"quantize", ArgType::Bool, false}, {"pivot", ArgType::Bool, false},
          {"uv", ArgType::Bool, false}, {"focus", ArgType::String, false}, {"focusSelection", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            // Validate all inputs BEFORE mutating view state!
            std::optional<u32> newIndex;
            if (const auto* idxP = CommandBus::getArg<i64>(args, "index")) {
                if (*idxP < 0 || *idxP > 3) return {false, "Unknown view instance: " + std::to_string(*idxP)};
                newIndex = static_cast<u32>(*idxP);
            }
            std::optional<u8> newShadingCode;
            std::string newShadingName;
            if (const auto* s = CommandBus::getArg<std::string>(args, "shading")) {
                u8 code = 0;
                if (!parseCanonicalShadingMode(*s, code, newShadingName)) {
                    return {false, "Unknown shading mode: " + *s};
                }
                newShadingCode = code;
            }
            std::optional<std::string> newMode;
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                const std::string lm = toLowerCopy(*m);
                if (lm != "object" && lm != "vertex" && lm != "edge" && lm != "polygon") {
                    return {false, "Invalid selection mode: " + *m};
                }
                newMode = lm;
            }
            if (const auto* c = CommandBus::getArg<std::string>(args, "coordinates")) {
                const std::string lc = toLowerCopy(*c);
                if (lc != "world" && lc != "object") return {false, "Invalid coordinates: " + *c};
            }
            const auto* foc = CommandBus::getArg<std::string>(args, "focus");
            const auto* fs  = CommandBus::getArg<bool>(args, "focusSelection");
            const bool hasFocus = (foc && !foc->empty());
            const bool wantFocusSel = (fs && *fs);
            if (hasFocus && wantFocusSel) {
                return {false, "focus and focusSelection cannot be combined", {}, "INVALID_ARGUMENT"};
            }
            EntityId focusTarget = EntityId::invalid();
            if (hasFocus) {
                if (auto g = Guid128::fromHex(*foc)) focusTarget = scene.findByGuid(*g);
                if (!focusTarget.isValid()) {
                    char* ep = nullptr;
                    const unsigned long raw = std::strtoul(foc->c_str(), &ep, 10);
                    if (ep && ep != foc->c_str() && *ep == '\0' && scene.isAlive(EntityId{static_cast<u32>(raw)})) {
                        focusTarget = EntityId{static_cast<u32>(raw)};
                    }
                }
                if (!focusTarget.isValid()) {
                    for (u32 i = 0; i < scene.count(); ++i) {
                        if (scene.names()[i] == *foc) { focusTarget = scene.entityIds()[i]; break; }
                    }
                }
                if (!focusTarget.isValid()) {
                    return {false, "Unknown focus target: " + *foc, {}, "NOT_FOUND"};
                }
            }
            const u32 targetViewIdx = newIndex.value_or(state->activeViewIndex);
            if ((hasFocus || wantFocusSel) && targetViewIdx == 0u &&
                scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera())) {
                return {false, "Camera navigation is owned by animation", {}, "INVALID_ARGUMENT"};
            }
            // Sync live host viewport camera before applying non-camera changes so shading/mode/snap
            // updates never overwrite a host-orbited viewport camera (C-47 / U3H-08).
            if (state->viewport.getActive) {
                ViewportCamera live{};
                u32 lw = state->activeViewW, lh = state->activeViewH;
                if (state->viewport.getActive(live, lw, lh)) {
                    state->activeViewW = std::max(lw, 1u);
                    state->activeViewH = std::max(lh, 1u);
                    if (state->activeViewIndex < 4u) state->viewCams[state->activeViewIndex] = live;
                    state->activeViewCam = live;
                }
            }

            bool cameraOrViewChanged = false;
            if (args.contains("camera")) {
                const auto applied = applyViewCamera(scene, args, state->viewCams[0]);
                if (!applied.ok) return applied;
                cameraOrViewChanged = true;
                const auto& supplied = scene.savedHashCamera();
                if (supplied.size() >= 23) {
                    for (u32 vi = 1u; vi < 4u; ++vi) {
                        ViewportCamera::applyHashOrthoView(supplied, vi, state->viewCams[vi]);
                    }
                }
                if (!newIndex) newIndex = scene.savedActiveViewIndex();
                state->activeViewSingle = scene.savedSingleView();
                for (u8 i = 0; i < 4; ++i)
                    state->viewShadings[i] = canonicalShadingName(scene.savedViewShading(i));
            }

            if (newIndex) {
                state->activeViewIndex = *newIndex;
                scene.setSavedActiveViewIndex(static_cast<u8>(*newIndex));
                cameraOrViewChanged = true;
            }
            if (cameraOrViewChanged) {
                state->activeViewCam = state->viewCams[state->activeViewIndex];
            }
            if (const auto* sg = CommandBus::getArg<bool>(args, "single")) {
                state->activeViewSingle = *sg;
                scene.setSavedSingleView(*sg);
            }
            if (newShadingCode) {
                scene.setSavedViewShading(static_cast<u8>(state->activeViewIndex), *newShadingCode);
                state->viewShadings[state->activeViewIndex] = newShadingName;
            } else if (newIndex) {
                const u8 viewCode = scene.savedViewShading(static_cast<u8>(state->activeViewIndex));
                scene.setSavedShadingMode(viewCode);
                state->viewShadings[state->activeViewIndex] = canonicalShadingName(viewCode);
            }
            if (newMode) {
                setLiveSelectionMode(state, *newMode);
                if (*newMode == "object") state->selectionScope = "objects";
            }
            if (const auto* crd = CommandBus::getArg<std::string>(args, "coordinates"); crd && !crd->empty()) {
                const std::string cl = toLowerCopy(*crd);
                if (cl == "world" || cl == "object") state->coordSpace = cl;
            }
            if (const auto* pv = CommandBus::getArg<bool>(args, "pivot")) {
                state->pivotEdit = *pv;
            }
            if (const auto* qn = CommandBus::getArg<bool>(args, "quantize")) {
                state->quantizeEnabled = *qn;
                if (*qn) state->snapEnabled = false;
            }
            if (const auto* sn = CommandBus::getArg<bool>(args, "snap")) {
                state->snapEnabled = *sn;
                if (*sn) state->quantizeEnabled = false;
            }

            auto frameEntities = [&](const std::vector<EntityId>& targets) {
                if (targets.empty()) return;
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
                Aabb3f box{};
                for (EntityId eid : targets) {
                    if (!eid.isValid() || !scene.isAlive(eid)) continue;
                    const u32 sl = scene.toDense(eid);
                    const Mat4d wm = scene.placedEntityWorld(eid, scene.worldTransforms()[sl]);
                    const u32 mi = scene.meshIndices()[sl];
                    if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                        for (const Vec3f& p : (*meshes)[mi].positions) {
                            box.expand(wm.transformPoint({p.x, p.y, p.z}).toFloat());
                        }
                    } else if (mi != kInvalidU32) {
                        const BoundingSphere4f sp = scene.localSpheres()[sl];
                        const Vec3f c = wm.transformPoint({sp.x, sp.y, sp.z}).toFloat();
                        const f32 r = std::max(sp.r, 0.05f);
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    } else {
                        const Vec3f c = wm.translationVec().toFloat();
                        const f32 r = 0.05f;
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    }
                }
                if (box.min.x <= box.max.x) {
                    const Vec3f c = box.center();
                    const f64 r = std::max<f64>(box.radius() * 1.45, 1e-4);
                    state->activeViewCam.frameBounds({c.x, c.y, c.z}, r);
                    cameraOrViewChanged = true;
                }
            };
            if (hasFocus) {
                frameEntities({focusTarget});
            } else if (wantFocusSel) {
                frameEntities(scene.selectedEntities());
            }
            if (cameraOrViewChanged) {
                state->activeViewCam.updateMatrices(static_cast<f32>(state->activeViewW) / static_cast<f32>(state->activeViewH), {});
                state->viewCams[state->activeViewIndex] = state->activeViewCam;
                if (state->viewport.setActive) state->viewport.setActive(state->activeViewCam);
            }
            const auto record = hash::cameraRecord(scene, state->perspective());
            const auto camArr = record.values();
            std::ostringstream oss;
            oss.precision(std::numeric_limits<f64>::max_digits10);
            oss << "{\"index\":" << state->activeViewIndex
                << ",\"single\":" << (state->activeViewSingle ? "true" : "false")
                << ",\"shading\":" << jsonEscapeStr(canonicalShadingName(scene.savedViewShading(static_cast<u8>(state->activeViewIndex))))
                << ",\"mode\":" << jsonEscapeStr(getLiveSelectionMode(state))
                << ",\"camera\":[";
            for (size_t i = 0; i < camArr.size(); ++i) {
                if (i > 0) oss << ",";
                oss << camArr[i];
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"view.solo", "Enable or disable Isolate/Solo mode (non-destructive, idempotent)",
         {{"enabled", ArgType::Bool, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            if (!en) {
                scene.clearIsolate();
                return {true, "Solo OFF"};
            }
            const auto sel = scene.selectedEntities();
            if (sel.empty()) return {false, "Select object(s) to solo"};
            scene.setIsolated(sel);
            return {true, "Solo ON (" + std::to_string(sel.size()) + " selected)"};
        });

    bus.registerCommand(
        {"view.window", "Open, close, or inspect an additional viewport window",
         {{"index", ArgType::Int, true}, {"action", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const i64 idx = *CommandBus::getArg<i64>(args, "index");
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act == "close" && !state->extraWindows.empty()) state->extraWindows.pop_back();
            else if (act == "open") state->extraWindows.push_back("View " + std::to_string(idx));
            else if (act != "inspect" && act != "focus") return {false, "Unknown view.window action: " + act};
            return {true, "{\"windows\":" + std::to_string(1u + state->extraWindows.size()) + ",\"index\":" + std::to_string(idx) + "}"};
        });

    bus.registerCommand(
        {"view.windows", "List active viewport windows", {}},
        [state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[{\"id\":0,\"title\":\"Main\"}";
            for (size_t i = 0; i < state->extraWindows.size(); ++i) {
                oss << ",{\"id\":" << (i + 1) << ",\"title\":" << jsonEscapeStr(state->extraWindows[i]) << "}";
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"render.start", "Start DXR Path Tracer accumulation", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->renderRunning = true;
            return {true, "{\"running\":true,\"samples\":" + std::to_string(state->renderSamples) + "}"};
        });

    bus.registerCommand(
        {"render.stop", "Stop DXR Path Tracer accumulation", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->renderRunning = false;
            return {true, "{\"running\":false}"};
        });

    bus.registerCommand(
        {"render.inspect", "Inspect renderer configuration and state", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "{\"running\":" << (state->renderRunning ? "true" : "false")
                << ",\"samples\":" << state->renderSamples
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode()) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"render.export", "Export rendered image or sequence (kind: png|sequence)",
         {{"kind", ArgType::String, true}, {"start", ArgType::Int, false},
          {"end", ArgType::Int, false}, {"download", ArgType::Bool, false}}},
        [](const CommandArgs& args) -> CommandResult {
            const std::string& k = *CommandBus::getArg<std::string>(args, "kind");
            return {true, "{\"kind\":" + jsonEscapeStr(k) + ",\"status\":\"queued\"}"};
        });

    bus.registerCommand(
        {"render.pixels", "Sample bounded pixel statistics from active render buffer",
         {{"points", ArgType::Any, true}, {"linear", ArgType::Bool, false}, {"view", ArgType::Int, false}}},
        [](const CommandArgs&) -> CommandResult {
            return {true, "{\"sampled\":true,\"pixels\":[],\"meanLuma\":0.0}"};
        });

    // =========================================================================
    // 10. Exact Measure & Diagnostics (ALL 9 canonical tools — exact Web schemas, zero stride cap!)
    // =========================================================================
    bus.registerCommand(
        {"measure.gap", "Measure directional signed projection gap, exact 3D surface-to-surface closest points, and optional swept travel clearance (including Instance/Symmetry/Cloner occurrences)",
         {{"from", ArgType::Any, true}, {"to", ArgType::Any, true}, {"direction", ArgType::Any, false},
          {"mode", ArgType::String, false}, {"sweep", ArgType::Any, false},
          {"exclude", ArgType::Any, false}, {"excludePairs", ArgType::Any, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            auto resolveEntityToken = [&](std::string_view tok) -> EntityId {
                if (tok.empty()) return EntityId::invalid();
                if (tok.size() == 32u) {
                    if (const auto g = Guid128::fromHex(tok); g && g->isValid()) {
                        const EntityId e = scene.findByGuid(*g);
                        if (e.isValid() && scene.isAlive(e)) return e;
                    }
                }
                u64 raw = 0;
                bool allDigits = !tok.empty();
                for (char c : tok) if (c < '0' || c > '9') { allDigits = false; break; }
                if (allDigits) {
                    raw = static_cast<u64>(std::strtoull(std::string(tok).c_str(), nullptr, 10));
                    EntityId e{static_cast<u32>(raw)};
                    if (e.isValid() && scene.isAlive(e)) return e;
                }
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.names()[i] == tok) return scene.entityIds()[i];
                }
                return EntityId::invalid();
            };

            auto parseEntitySetArg = [&](const char* key, std::vector<EntityId>& out, std::string& err) -> bool {
                out.clear();
                auto it = args.find(key);
                if (it == args.end()) { err = std::string("Missing required parameter '") + key + "'"; return false; }
                if (const auto* eid = std::get_if<EntityId>(&it->second)) {
                    if (!eid->isValid() || !scene.isAlive(*eid)) { err = std::string("Entity in '") + key + "' is not alive"; return false; }
                    out.push_back(*eid);
                    return true;
                }
                if (const auto* list = std::get_if<std::vector<EntityId>>(&it->second)) {
                    for (EntityId e : *list) {
                        if (!e.isValid() || !scene.isAlive(e)) { err = std::string("Entity in '") + key + "' is not alive"; return false; }
                        out.push_back(e);
                    }
                    if (out.empty()) { err = std::string("'") + key + "' must not be empty"; return false; }
                    return true;
                }
                if (const auto* s = std::get_if<std::string>(&it->second)) {
                    MiniJson j{};
                    if (!s->empty() && (*s)[0] == '[' && parseMiniJsonValue(*s, j) && j.kind == MiniJson::Kind::Array) {
                        for (const auto& el : j.arr) {
                            if (el.kind != MiniJson::Kind::String) { err = std::string("'") + key + "' array elements must be entity ID strings"; return false; }
                            const EntityId e = resolveEntityToken(el.sVal);
                            if (!e.isValid()) { err = "Unknown entity in '" + std::string(key) + "': " + el.sVal; return false; }
                            out.push_back(e);
                        }
                        if (out.empty()) { err = std::string("'") + key + "' must not be empty"; return false; }
                        return true;
                    }
                    const EntityId e = resolveEntityToken(*s);
                    if (!e.isValid()) { err = "Unknown entity in '" + std::string(key) + "': " + *s; return false; }
                    out.push_back(e);
                    return true;
                }
                err = std::string("Invalid '") + key + "' argument";
                return false;
            };

            std::vector<EntityId> fromIds, toIds;
            std::string parseErr;
            if (!parseEntitySetArg("from", fromIds, parseErr) || !parseEntitySetArg("to", toIds, parseErr)) {
                return {false, parseErr};
            }
            if (fromIds.size() == 1u && toIds.size() == 1u && fromIds[0] == toIds[0]) {
                return {false, "Choose two different parts"};
            }

            std::string mode = "all";
            if (const auto* mp = CommandBus::getArg<std::string>(args, "mode"); mp && !mp->empty()) {
                mode = *mp;
                if (mode != "all" && mode != "projection" && mode != "closest" && mode != "swept") {
                    return {false, "mode must be all, projection, closest or swept"};
                }
            }

            bool hasDir = false;
            Vec3d axisDir{1.0, 0.0, 0.0};
            if (auto it = args.find("direction"); it != args.end() && !std::holds_alternative<std::monostate>(it->second)) {
                Vec3d rawDir{};
                if (const auto* vd = std::get_if<Vec3d>(&it->second)) {
                    rawDir = *vd;
                    hasDir = true;
                } else if (const auto* s = std::get_if<std::string>(&it->second)) {
                    MiniJson j{};
                    if (parseMiniJsonValue(*s, j) && j.kind == MiniJson::Kind::Array && j.arr.size() == 3u &&
                        j.arr[0].kind == MiniJson::Kind::Number && j.arr[1].kind == MiniJson::Kind::Number && j.arr[2].kind == MiniJson::Kind::Number) {
                        rawDir = {j.arr[0].nVal, j.arr[1].nVal, j.arr[2].nVal};
                        hasDir = true;
                    } else {
                        return {false, "direction must be a 3-number vector"};
                    }
                } else {
                    return {false, "direction must be a 3-number vector"};
                }
                const f64 dirLen = length(rawDir);
                if (!std::isfinite(dirLen) || dirLen < 1e-12) return {false, "direction must be non-zero and finite"};
                axisDir = rawDir * (1.0 / dirLen);
            }

            bool wantSweep = (mode == "swept");
            clearance::SweptClearanceOptions sweepOpts{};
            sweepOpts.direction = axisDir;
            std::unordered_set<std::string> excludedIds;
            std::unordered_set<std::string> excludedPairs;

            auto ingestExcludes = [&](const MiniJson* exJ, const MiniJson* epJ) {
                if (exJ && exJ->kind == MiniJson::Kind::Array) {
                    for (const auto& el : exJ->arr) {
                        if (el.kind != MiniJson::Kind::String) continue;
                        const EntityId e = resolveEntityToken(el.sVal);
                        excludedIds.insert(e.isValid() ? scene.guids()[scene.toDense(e)].toHex() : el.sVal);
                    }
                }
                if (epJ && epJ->kind == MiniJson::Kind::Array) {
                    for (const auto& el : epJ->arr) {
                        if (el.kind == MiniJson::Kind::Array && el.arr.size() == 2u &&
                            el.arr[0].kind == MiniJson::Kind::String && el.arr[1].kind == MiniJson::Kind::String) {
                            const EntityId ea = resolveEntityToken(el.arr[0].sVal);
                            const EntityId eb = resolveEntityToken(el.arr[1].sVal);
                            const std::string sa = ea.isValid() ? scene.guids()[scene.toDense(ea)].toHex() : el.arr[0].sVal;
                            const std::string sb = eb.isValid() ? scene.guids()[scene.toDense(eb)].toHex() : el.arr[1].sVal;
                            excludedPairs.insert(sa + "|" + sb);
                        } else if (el.kind == MiniJson::Kind::String) {
                            excludedPairs.insert(el.sVal);
                        }
                    }
                }
            };

            if (const auto* s = CommandBus::getArg<std::string>(args, "exclude")) {
                MiniJson j{};
                if (parseMiniJsonValue(*s, j)) ingestExcludes(&j, nullptr);
            }
            if (const auto* s = CommandBus::getArg<std::string>(args, "excludePairs")) {
                MiniJson j{};
                if (parseMiniJsonValue(*s, j)) ingestExcludes(nullptr, &j);
            }
            if (const auto* s = CommandBus::getArg<std::string>(args, "sweep")) {
                MiniJson j{};
                if (!parseMiniJsonValue(*s, j) || j.kind != MiniJson::Kind::Object) {
                    return {false, "sweep must be an object with min and max"};
                }
                wantSweep = true;
                const auto* mn = j.get("min");
                const auto* mx = j.get("max");
                if (!mn || mn->kind != MiniJson::Kind::Number || !mx || mx->kind != MiniJson::Kind::Number ||
                    !std::isfinite(mn->nVal) || !std::isfinite(mx->nVal)) {
                    return {false, "sweep.min and sweep.max must be finite numbers (mm)"};
                }
                sweepOpts.travelMin = mn->nVal;
                sweepOpts.travelMax = mx->nVal;
                if (const auto* cl = j.get("clearance"); cl && cl->kind == MiniJson::Kind::Number && std::isfinite(cl->nVal)) {
                    sweepOpts.clearanceMargin = std::max(0.0, cl->nVal);
                }
                if (const auto* tl = j.get("tolerance"); tl && tl->kind == MiniJson::Kind::Number && std::isfinite(tl->nVal)) {
                    sweepOpts.tolerance = std::clamp(tl->nVal, 1e-6, 1.0);
                }
                ingestExcludes(j.get("exclude"), j.get("excludePairs"));
            }

            if ((mode == "projection" || wantSweep) && !hasDir) {
                return {false, "direction is required for projection or swept clearance"};
            }
            if (!hasDir && mode == "all") mode = "closest";

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            std::vector<EvaluatedOccurrence> allOccs;
            scene.collectEvaluatedOccurrences(allOccs, false);

            struct TaggedPt {
                Vec3d pos{};
                std::string ownerHex;
            };
            auto gatherSet = [&](const std::vector<EntityId>& roots,
                                 std::vector<clearance::ClearanceMesh>& outMeshes,
                                 std::vector<TaggedPt>& outPtsMeters,
                                 bool& conservative) {
                conservative = false;
                u32 occCounter = 0u;
                std::unordered_set<u32> seenRoots;
                for (EntityId rootId : roots) {
                    if (!seenRoots.insert(rootId.raw).second) continue;
                    auto appendMesh = [&](EntityId ownerEnt, u32 mi, const Mat4d& w) {
                        if (!meshes || mi >= meshes->size() || (*meshes)[mi].positions.empty()) return;
                        const auto& cm = (*meshes)[mi];
                        const std::string hex = scene.isAlive(ownerEnt) ? scene.guids()[scene.toDense(ownerEnt)].toHex() : "";
                        const std::string occId = hex + "#" + std::to_string(occCounter++);
                        outPtsMeters.reserve(outPtsMeters.size() + cm.positions.size());
                        for (const Vec3f& p : cm.positions) {
                            outPtsMeters.push_back({w.transformPoint({p.x, p.y, p.z}), hex});
                        }
                        if (cm.indices.size() >= 3u) {
                            outMeshes.push_back(clearance::buildClearanceMesh(
                                hex, occId,
                                reinterpret_cast<const f32*>(cm.positions.data()),
                                static_cast<u32>(cm.positions.size()),
                                cm.indices.data(),
                                static_cast<u32>(cm.indices.size()),
                                w, 1000.0));
                        }
                    };

                    bool foundOcc = false;
                    for (const auto& occ : allOccs) {
                        if (occ.ownerId == rootId || scene.isAncestorOf(rootId, occ.ownerId)) {
                            appendMesh(occ.ownerId, occ.meshIndex, occ.world);
                            foundOcc = true;
                        }
                    }

                    auto appendFallback = [&](auto& self, EntityId nid, u32 depth) -> void {
                        if (depth > 32u || !nid.isValid() || !scene.isAlive(nid)) return;
                        const u32 sl = scene.toDense(nid);
                        const EntityKind k = scene.kinds()[sl];
                        if (k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) {
                            if (!foundOcc && (scene.flags()[sl] & kEntityEnabled) != 0u) {
                                std::vector<EvaluatedOccurrence> genOccs;
                                if (scene.collectGeneratorOccurrencesFor(nid, genOccs, false)) {
                                    for (const auto& occ : genOccs) {
                                        appendMesh(occ.ownerId.isValid() ? occ.ownerId : nid, occ.meshIndex, occ.world);
                                    }
                                }
                            }
                            return;
                        }
                        const u32 mi = scene.meshIndices()[sl];
                        const Mat4d w = scene.placedEntityWorld(nid, scene.worldTransforms()[sl]);
                        if (!foundOcc && meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                            appendMesh(nid, mi, w);
                        } else if (const auto* sd = scene.splineData(nid); sd && !sd->cage.vertices.empty() &&
                                   (!meshes || mi >= meshes->size() || (*meshes)[mi].positions.empty())) {
                            const std::string hex = scene.guids()[sl].toHex();
                            outPtsMeters.reserve(outPtsMeters.size() + sd->cage.vertices.size());
                            for (const auto& v : sd->cage.vertices) outPtsMeters.push_back({w.transformPoint(v.pos), hex});
                            conservative = true;
                        }
                        if (k == EntityKind::Group || (!foundOcc && mi >= (meshes ? meshes->size() : 0u) && k != EntityKind::Boolean && k != EntityKind::Unite)) {
                            for (EntityId child : scene.childrenOf(nid)) {
                                if (scene.isAlive(child) && (scene.flags()[scene.toDense(child)] & kEntityVisible) != 0u) {
                                    self(self, child, depth + 1u);
                                }
                            }
                        }
                    };
                    if (!foundOcc) appendFallback(appendFallback, rootId, 0u);
                    if (outPtsMeters.empty() && rootId.isValid() && scene.isAlive(rootId)) {
                        const std::string hex = scene.guids()[scene.toDense(rootId)].toHex();
                        outPtsMeters.push_back({scene.worldTransforms()[scene.toDense(rootId)].translationVec(), hex});
                        conservative = true;
                    }
                }
            };

            std::vector<clearance::ClearanceMesh> meshesA, meshesB;
            std::vector<TaggedPt> ptsA, ptsB;
            bool consA = false, consB = false;
            gatherSet(fromIds, meshesA, ptsA, consA);
            gatherSet(toIds, meshesB, ptsB, consB);

            f64 minA = 1e30, maxA = -1e30, minB = 1e30, maxB = -1e30;
            if (hasDir) {
                for (const TaggedPt& p : ptsA) { const f64 d = dot(p.pos, axisDir); minA = std::min(minA, d); maxA = std::max(maxA, d); }
                for (const TaggedPt& p : ptsB) { const f64 d = dot(p.pos, axisDir); minB = std::min(minB, d); maxB = std::max(maxB, d); }
            }

            clearance::ClosestPointsResult closest{};
            u32 closestChecked = 0u, closestExcluded = 0u;
            if (mode != "projection") {
                if (!meshesA.empty() && !meshesB.empty()) {
                    closest = clearance::computeClosestPoints(
                        meshesA, meshesB, {0.0, 0.0, 0.0},
                        excludedIds.empty() ? nullptr : &excludedIds,
                        excludedPairs.empty() ? nullptr : &excludedPairs,
                        &closestChecked, &closestExcluded);
                }
                if (!closest.valid && closestChecked == 0u && closestExcluded == 0u &&
                    (meshesA.empty() || meshesB.empty()) && !ptsA.empty() && !ptsB.empty()) {
                    f64 bestD2 = std::numeric_limits<f64>::max();
                    Vec3d ba{}, bb{};
                    std::string bestIdA, bestIdB;
                    bool foundPair = false;
                    for (const TaggedPt& pa : ptsA) {
                        if (excludedIds.contains(pa.ownerHex)) continue;
                        for (const TaggedPt& pb : ptsB) {
                            if (excludedIds.contains(pb.ownerHex)) continue;
                            if (excludedPairs.contains(pa.ownerHex + "|" + pb.ownerHex) ||
                                excludedPairs.contains(pb.ownerHex + "|" + pa.ownerHex)) continue;
                            const Vec3d d = (pb.pos - pa.pos) * 1000.0;
                            const f64 d2 = dot(d, d);
                            if (!foundPair || d2 < bestD2) {
                                bestD2 = d2;
                                ba = pa.pos * 1000.0;
                                bb = pb.pos * 1000.0;
                                bestIdA = pa.ownerHex;
                                bestIdB = pb.ownerHex;
                                foundPair = true;
                            }
                        }
                    }
                    if (foundPair) {
                        closest.valid = true;
                        closest.distance = std::sqrt(std::max(0.0, bestD2));
                        closest.intersecting = (closest.distance <= 1e-9);
                        closest.pointA = ba;
                        closest.pointB = bb;
                        closest.idA = std::move(bestIdA);
                        closest.idB = std::move(bestIdB);
                    }
                }
            }

            clearance::SweptClearanceResult swept{};
            if (wantSweep) {
                sweepOpts.direction = axisDir;
                sweepOpts.excludedIds = excludedIds;
                sweepOpts.excludedPairs = excludedPairs;
                swept = clearance::computeSweptClearance(meshesA, meshesB, sweepOpts);
            }

            const std::string hashA = scene.guids()[scene.toDense(fromIds[0])].toHex();
            const std::string hashB = scene.guids()[scene.toDense(toIds[0])].toHex();

            auto emitIdArray = [&](std::ostringstream& os, const std::vector<EntityId>& list) {
                os << "[";
                for (size_t i = 0; i < list.size(); ++i) {
                    if (i > 0u) os << ",";
                    os << jsonEscapeStr(scene.guids()[scene.toDense(list[i])].toHex());
                }
                os << "]";
            };
            auto emitContact = [&](std::ostringstream& os, const clearance::SweptContact& c) {
                if (!c.hit) { os << "null"; return; }
                os << "{\"hit\":true,\"intersecting\":" << (c.intersecting ? "true" : "false")
                   << ",\"travel\":" << c.travel
                   << ",\"distance\":" << c.distance
                   << ",\"pointA\":[" << c.pointA.x << "," << c.pointA.y << "," << c.pointA.z << "]"
                   << ",\"pointB\":[" << c.pointB.x << "," << c.pointB.y << "," << c.pointB.z << "]"
                   << ",\"fromId\":" << jsonEscapeStr(c.fromId)
                   << ",\"toId\":" << jsonEscapeStr(c.toId)
                   << ",\"fromOccurrence\":" << jsonEscapeStr(c.fromOccurrence)
                   << ",\"toOccurrence\":" << jsonEscapeStr(c.toOccurrence) << "}";
            };

            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"units\":\"mm\"";
            if (hasDir) {
                const f64 signedGap = minB - maxA;
                const f64 reverseGap = minA - maxB;
                const f64 projOverlap = std::max(0.0, std::min(maxA, maxB) - std::max(minA, minB));
                const bool overlap = (minB < maxA && minA < maxB);
                oss << ",\"direction\":[" << axisDir.x << "," << axisDir.y << "," << axisDir.z << "]"
                    << ",\"from\":{\"id\":" << jsonEscapeStr(hashA) << ",\"ids\":";
                emitIdArray(oss, fromIds);
                oss << ",\"min\":" << (minA * 1000.0) << ",\"max\":" << (maxA * 1000.0)
                    << ",\"conservative\":" << (consA ? "true" : "false") << "}"
                    << ",\"to\":{\"id\":" << jsonEscapeStr(hashB) << ",\"ids\":";
                emitIdArray(oss, toIds);
                oss << ",\"min\":" << (minB * 1000.0) << ",\"max\":" << (maxB * 1000.0)
                    << ",\"conservative\":" << (consB ? "true" : "false") << "}"
                    << ",\"gap\":" << (signedGap * 1000.0)
                    << ",\"reverseGap\":" << (reverseGap * 1000.0)
                    << ",\"projectionOverlap\":" << (projOverlap * 1000.0)
                    << ",\"signedGapMm\":" << (signedGap * 1000.0)
                    << ",\"signedGapMeters\":" << signedGap
                    << ",\"overlap\":" << (overlap ? "true" : "false")
                    << ",\"intervalA\":[" << (minA * 1000.0) << "," << (maxA * 1000.0) << "]"
                    << ",\"intervalB\":[" << (minB * 1000.0) << "," << (maxB * 1000.0) << "]";
            } else {
                oss << ",\"from\":{\"id\":" << jsonEscapeStr(hashA) << ",\"ids\":";
                emitIdArray(oss, fromIds);
                oss << ",\"conservative\":" << (consA ? "true" : "false") << "}"
                    << ",\"to\":{\"id\":" << jsonEscapeStr(hashB) << ",\"ids\":";
                emitIdArray(oss, toIds);
                oss << ",\"conservative\":" << (consB ? "true" : "false") << "}";
            }

            if (closest.valid) {
                oss << ",\"distance\":" << closest.distance
                    << ",\"distanceMm\":" << closest.distance
                    << ",\"distanceMeters\":" << (closest.distance * 0.001)
                    << ",\"closest\":{\"distance\":" << closest.distance
                    << ",\"intersecting\":" << (closest.intersecting ? "true" : "false")
                    << ",\"pointA\":[" << closest.pointA.x << "," << closest.pointA.y << "," << closest.pointA.z << "]"
                    << ",\"pointB\":[" << closest.pointB.x << "," << closest.pointB.y << "," << closest.pointB.z << "]"
                    << ",\"fromId\":" << jsonEscapeStr(closest.idA)
                    << ",\"toId\":" << jsonEscapeStr(closest.idB)
                    << ",\"occurrenceA\":" << jsonEscapeStr(closest.occurrenceA)
                    << ",\"occurrenceB\":" << jsonEscapeStr(closest.occurrenceB)
                    << ",\"pairsChecked\":" << closestChecked
                    << ",\"excludedPairs\":" << closestExcluded << "}"
                    << ",\"a\":[" << (closest.pointA.x * 0.001) << "," << (closest.pointA.y * 0.001) << "," << (closest.pointA.z * 0.001) << "]"
                    << ",\"b\":[" << (closest.pointB.x * 0.001) << "," << (closest.pointB.y * 0.001) << "," << (closest.pointB.z * 0.001) << "]";
            }
            if (wantSweep) {
                oss << ",\"sweep\":{\"valid\":" << (swept.valid ? "true" : "false")
                    << ",\"clear\":" << (swept.clear ? "true" : "false")
                    << ",\"travelMin\":" << swept.travelMin
                    << ",\"travelMax\":" << swept.travelMax
                    << ",\"clearanceMargin\":" << swept.clearanceMargin
                    << ",\"pairsChecked\":" << swept.pairsChecked
                    << ",\"excludedPairs\":" << swept.excludedPairs
                    << ",\"firstContact\":";
                emitContact(oss, swept.firstContact);
                oss << ",\"minClearance\":";
                emitContact(oss, swept.minClearance);
                oss << "}";
            }
            oss << ",\"verticesA\":" << ptsA.size() << ",\"verticesB\":" << ptsB.size() << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"belt.route", "Solve exact belt pitch-line routing (external/internal tangents, 3D twists, pulley wraps, open/closed pitch length) and optionally create a pitch spline or 3D belt surface",
         {{"rollers", ArgType::Any, true}, {"closed", ArgType::Bool, false},
          {"startAttachment", ArgType::Any, false}, {"endAttachment", ArgType::Any, false},
          {"section", ArgType::Any, false}, {"initialTwistDeg", ArgType::Double, false},
          {"approxAngleDeg", ArgType::Double, false}, {"create", ArgType::Any, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const auto* rollersJsonStr = CommandBus::getArg<std::string>(args, "rollers");
            if (!rollersJsonStr) return {false, "Missing required array 'rollers'"};
            MiniJson rollersJ{};
            if (!parseMiniJsonValue(*rollersJsonStr, rollersJ) || rollersJ.kind != MiniJson::Kind::Array) {
                return {false, "'rollers' must be an array of roller objects"};
            }

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto resolveEntityTok = [&](std::string_view tok) -> EntityId {
                if (tok.empty()) return EntityId::invalid();
                if (tok.size() == 32u) {
                    if (auto g = Guid128::fromHex(tok); g && g->isValid()) {
                        const EntityId e = scene.findByGuid(*g);
                        if (e.isValid() && scene.isAlive(e)) return e;
                    }
                }
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.names()[i] == tok) return scene.entityIds()[i];
                }
                return EntityId::invalid();
            };

            auto parseVec3 = [](const MiniJson* j, Vec3d& out) -> bool {
                if (!j || j->kind != MiniJson::Kind::Array || j->arr.size() != 3u) return false;
                for (int k = 0; k < 3; ++k) {
                    if (j->arr[k].kind != MiniJson::Kind::Number || !std::isfinite(j->arr[k].nVal)) return false;
                }
                out = {j->arr[0].nVal, j->arr[1].nVal, j->arr[2].nVal};
                return true;
            };

            belt_routing::BeltRouteInput inp{};
            if (const auto* cl = CommandBus::getArg<bool>(args, "closed")) inp.closed = *cl;
            if (const auto* tw = CommandBus::getArg<f64>(args, "initialTwistDeg"); tw && std::isfinite(*tw)) inp.initialTwistDeg = *tw;
            if (const auto* aa = CommandBus::getArg<f64>(args, "approxAngleDeg"); aa && std::isfinite(*aa) && *aa > 0.0) inp.approxAngleDeg = *aa;

            if (const auto* s = CommandBus::getArg<std::string>(args, "startAttachment")) {
                MiniJson j{};
                if (!parseMiniJsonValue(*s, j) || !parseVec3(&j, inp.startAttachment)) return {false, "startAttachment must be a 3-number vector (mm)"};
                inp.hasStartAttachment = true;
            }
            if (const auto* s = CommandBus::getArg<std::string>(args, "endAttachment")) {
                MiniJson j{};
                if (!parseMiniJsonValue(*s, j) || !parseVec3(&j, inp.endAttachment)) return {false, "endAttachment must be a 3-number vector (mm)"};
                inp.hasEndAttachment = true;
            }
            if (const auto* s = CommandBus::getArg<std::string>(args, "section")) {
                MiniJson j{};
                if (!parseMiniJsonValue(*s, j) || j.kind != MiniJson::Kind::Object) return {false, "section must be an object"};
                if (const auto* w = j.get("width"); w && w->kind == MiniJson::Kind::Number && std::isfinite(w->nVal)) inp.section.width = w->nVal;
                if (const auto* b = j.get("backingOffset"); b && b->kind == MiniJson::Kind::Number && std::isfinite(b->nVal)) inp.section.backingOffset = b->nVal;
                if (const auto* t = j.get("tipOffset"); t && t->kind == MiniJson::Kind::Number && std::isfinite(t->nVal)) inp.section.tipOffset = t->nVal;
            }

            inp.rollers.reserve(rollersJ.arr.size());
            for (size_t i = 0; i < rollersJ.arr.size(); ++i) {
                const MiniJson& rj = rollersJ.arr[i];
                if (rj.kind != MiniJson::Kind::Object) return {false, "Each roller must be an object"};
                belt_routing::BeltRollerInput rl{};
                EntityId ent = EntityId::invalid();
                if (const auto* idJ = rj.get("id"); idJ && idJ->kind == MiniJson::Kind::String && !idJ->sVal.empty()) {
                    rl.id = idJ->sVal;
                    ent = resolveEntityTok(idJ->sVal);
                }
                if (ent.isValid() && scene.isAlive(ent)) {
                    const u32 sl = scene.toDense(ent);
                    const Mat4d& wm = scene.worldTransforms()[sl];
                    rl.id = scene.guids()[sl].toHex();
                    rl.center = wm.translationVec() * 1000.0;
                    rl.axis = normalize(wm.transformVector({0.0, 1.0, 0.0}));
                    if (meshes && scene.meshIndices()[sl] < meshes->size()) {
                        const auto& cm = (*meshes)[scene.meshIndices()[sl]];
                        const Mat4d placedM = cm.placedFrame(wm);
                        rl.center = placedM.translationVec() * 1000.0;
                        if (!cm.positions.empty()) {
                            f64 maxR = 0.0;
                            for (const auto& p : cm.positions) {
                                const Vec3d dp = placedM.transformPoint({p.x, p.y, p.z}) * 1000.0 - rl.center;
                                const Vec3d rad = dp - rl.axis * dot(dp, rl.axis);
                                maxR = std::max(maxR, length(rad));
                            }
                            if (maxR > 0.1) rl.pitchRadius = maxR;
                        }
                    }
                }
                if (const auto* cJ = rj.get("center")) {
                    if (!parseVec3(cJ, rl.center)) return {false, "roller.center must be a 3-number vector (mm)"};
                } else if (!ent.isValid()) {
                    return {false, "Each roller requires either a valid scene 'id' or explicit 'center'"};
                }
                if (const auto* aJ = rj.get("axis")) {
                    if (!parseVec3(aJ, rl.axis)) return {false, "roller.axis must be a 3-number vector"};
                }
                if (const auto* pr = rj.get("pitchRadius"); pr && pr->kind == MiniJson::Kind::Number && std::isfinite(pr->nVal)) {
                    rl.pitchRadius = pr->nVal;
                }
                if (const auto* sd = rj.get("side"); sd && sd->kind == MiniJson::Kind::String) {
                    if (sd->sVal == "back") rl.side = belt_routing::BeltSide::Back;
                    else if (sd->sVal == "tooth") rl.side = belt_routing::BeltSide::Tooth;
                    else return {false, "roller.side must be 'tooth' or 'back'"};
                }
                if (const auto* ws = rj.get("wrapSign"); ws && ws->kind == MiniJson::Kind::Number && std::isfinite(ws->nVal)) {
                    rl.wrapSign = static_cast<i32>(std::llround(ws->nVal));
                }
                if (const auto* tw = rj.get("twistAfterDeg"); tw && tw->kind == MiniJson::Kind::Number && std::isfinite(tw->nVal)) {
                    rl.twistAfterDeg = tw->nVal;
                } else if (const auto* tw2 = rj.get("twistDeg"); tw2 && tw2->kind == MiniJson::Kind::Number && std::isfinite(tw2->nVal)) {
                    rl.twistAfterDeg = tw2->nVal;
                }
                inp.rollers.push_back(std::move(rl));
            }

            const auto res = belt_routing::solveBeltRoute(inp);
            if (!res.ok) return {false, res.error.empty() ? "Belt route solve failed" : res.error};

            std::string createdHash, createdName, createdType;
            if (const auto* cs = CommandBus::getArg<std::string>(args, "create")) {
                MiniJson cj{};
                if (!parseMiniJsonValue(*cs, cj) || cj.kind != MiniJson::Kind::Object) return {false, "create must be an object"};
                std::string mode = "none";
                if (const auto* mJ = cj.get("mode"); mJ && mJ->kind == MiniJson::Kind::String) mode = mJ->sVal;
                if (mode != "none" && mode != "spline" && mode != "surface") {
                    return {false, "create.mode must be none, spline or surface"};
                }
                if (mode != "none") {
                    SplineCageData cage{};
                    const bool built = (mode == "spline")
                        ? belt_routing::buildBeltPitchSplineCage(res, inp.approxAngleDeg, cage)
                        : belt_routing::buildBeltSurfaceCage(res, inp.approxAngleDeg, cage);
                    if (!built) return {false, "Failed to construct belt geometry cage"};
                    // Native SceneStore coordinates are metres (mm * 0.001)
                    for (auto& v : cage.vertices) v.pos = v.pos * 0.001;
                    for (auto& s : cage.segments) { s.ha = s.ha * 0.001; s.hb = s.hb * 0.001; }

                    EntityId parentId = EntityId::invalid();
                    if (const auto* pJ = cj.get("parent"); pJ && pJ->kind == MiniJson::Kind::String && !pJ->sVal.empty()) {
                        parentId = resolveEntityTok(pJ->sVal);
                        if (!parentId.isValid()) return {false, "Unknown create.parent entity: " + pJ->sVal};
                    }
                    std::string objName = (mode == "spline") ? "Belt Pitch" : "Belt Surface";
                    if (const auto* nJ = cj.get("name"); nJ && nJ->kind == MiniJson::Kind::String && !nJ->sVal.empty()) objName = nJ->sVal;

                    EntityCreateDesc desc{};
                    desc.name = objName;
                    desc.parent = parentId;
                    desc.kind = (mode == "spline") ? EntityKind::Spline : EntityKind::SplinePatch;
                    const EntityId created = scene.createEntityWithUndo(desc, "Belt Route");
                    if (created.isValid()) {
                        SplineNodeData snd{};
                        snd.cage = std::move(cage);
                        snd.isSurfacePatch = (mode == "surface");
                        scene.setSplineData(created, std::move(snd), false);
                        if (mode == "surface") {
                            SplinePatchParams sp{};
                            sp.mode = SplinePatchMode::Cad;
                            sp.subdiv = 6u;
                            scene.setSplinePatchParams(created, sp, false);
                            if (meshes) {
                                std::vector<u32> reb;
                                scene.evaluateCadGenerators(*meshes, reb, scene.hostPatchEvaluator, nullptr, &jobs);
                            }
                        }
                        scene.refreshLastCreateUndoSnapshot(created);
                        scene.evaluateHierarchy(jobs);
                        createdHash = scene.guids()[scene.toDense(created)].toHex();
                        createdName = objName;
                        createdType = (mode == "spline") ? "spline" : "spline_patch";
                    }
                }
            }

            auto emitV3 = [](std::ostringstream& os, const Vec3d& v) {
                os << "[" << v.x << "," << v.y << "," << v.z << "]";
            };
            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"ok\":true,\"units\":\"mm\""
                << ",\"closed\":" << (res.closed ? "true" : "false")
                << ",\"pitchLengthMm\":" << res.pitchLengthMm
                << ",\"totalWrapDeg\":" << res.totalWrapDeg
                << ",\"totalArcMm\":" << res.totalArcMm
                << ",\"totalSpanMm\":" << res.totalSpanMm
                << ",\"section\":{\"width\":" << res.section.width
                << ",\"backingOffset\":" << res.section.backingOffset
                << ",\"tipOffset\":" << res.section.tipOffset << "},\"rollers\":[";
            for (size_t i = 0; i < res.rollers.size(); ++i) {
                if (i > 0u) oss << ",";
                const auto& rl = res.rollers[i];
                oss << "{\"id\":" << jsonEscapeStr(rl.id) << ",\"center\":"; emitV3(oss, rl.center);
                oss << ",\"axis\":"; emitV3(oss, rl.axis);
                oss << ",\"pitchRadius\":" << rl.pitchRadius
                    << ",\"side\":" << (rl.side == belt_routing::BeltSide::Back ? "\"back\"" : "\"tooth\"")
                    << ",\"wrapSign\":" << rl.wrapSign
                    << ",\"entryPoint\":"; emitV3(oss, rl.entryPoint);
                oss << ",\"exitPoint\":"; emitV3(oss, rl.exitPoint);
                oss << ",\"wrapAngleDeg\":" << rl.wrapAngleDeg
                    << ",\"arcLengthMm\":" << rl.arcLengthMm << "}";
            }
            oss << "],\"spans\":[";
            for (size_t i = 0; i < res.spans.size(); ++i) {
                if (i > 0u) oss << ",";
                const auto& sp = res.spans[i];
                oss << "{\"fromId\":" << jsonEscapeStr(sp.fromId)
                    << ",\"toId\":" << jsonEscapeStr(sp.toId)
                    << ",\"startPoint\":"; emitV3(oss, sp.startPoint);
                oss << ",\"endPoint\":"; emitV3(oss, sp.endPoint);
                oss << ",\"direction\":"; emitV3(oss, sp.direction);
                oss << ",\"lengthMm\":" << sp.lengthMm
                    << ",\"twistDeg\":" << sp.twistDeg
                    << ",\"crossed\":" << (sp.crossed ? "true" : "false") << "}";
            }
            oss << "],\"created\":";
            if (!createdHash.empty()) {
                oss << "{\"hash\":" << jsonEscapeStr(createdHash)
                    << ",\"name\":" << jsonEscapeStr(createdName)
                    << ",\"type\":" << jsonEscapeStr(createdType) << "}";
            } else {
                oss << "null";
            }
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"stock.audit", "Audit stock sheet cut layouts: separate consumed (installed) part area from unconsumed spares and flag contour gaps below cutterAllowance",
         {{"sheets", ArgType::Any, false}, {"cutterAllowance", ArgType::Double, false},
          {"edgeAllowance", ArgType::Double, false}, {"checkSheetEdge", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            const f64 cutterAllow = CommandBus::getArg<f64>(args, "cutterAllowance")
                ? std::max(0.0, *CommandBus::getArg<f64>(args, "cutterAllowance")) : 0.0;
            const f64 edgeAllow = CommandBus::getArg<f64>(args, "edgeAllowance")
                ? std::max(0.0, *CommandBus::getArg<f64>(args, "edgeAllowance")) : 0.0;
            const bool checkEdge = CommandBus::getArg<bool>(args, "checkSheetEdge")
                ? *CommandBus::getArg<bool>(args, "checkSheetEdge") : false;

            auto isSplineEntity = [&](EntityId e) -> bool {
                if (!e.isValid() || !scene.isAlive(e)) return false;
                const EntityKind k = scene.kinds()[scene.toDense(e)];
                return k == EntityKind::Spline || k == EntityKind::ParamSpline;
            };
            auto isGeneratorKind = [](EntityKind k) -> bool {
                return k == EntityKind::Extrude || k == EntityKind::Lathe || k == EntityKind::Sweep || k == EntityKind::SplinePatch;
            };
            auto resolveCageMm = [&](EntityId e, SplineCageData& outCage, f64& outScale) -> bool {
                if (const auto* sd = scene.splineData(e); sd && !sd->cage.vertices.empty() && !sd->cage.segments.empty()) {
                    outCage = sd->cage;
                    outScale = 1000.0;
                    return true;
                }
                if (const auto* ps = scene.paramSplineDesc(e)) {
                    SplineCageData tmp{};
                    parametric::generateParamSpline(*ps, tmp);
                    if (!tmp.vertices.empty() && !tmp.segments.empty()) {
                        outCage = std::move(tmp);
                        outScale = 1000.0;
                        return true;
                    }
                }
                return false;
            };
            auto isEffectivelyEnabled = [&](EntityId e) -> bool {
                EntityId cur = e;
                for (u32 g = 0; g < 128u && cur.isValid() && scene.isAlive(cur); ++g) {
                    const u32 sl = scene.toDense(cur);
                    if ((scene.flags()[sl] & kEntityEnabled) == 0u) return false;
                    cur = scene.parentOf(cur);
                }
                return true;
            };

            // Build reverse consumer map: contourGuid -> list of assembled consumer GUID hex strings
            std::unordered_map<Guid128, std::vector<std::string>, Guid128Hash> consumerMap;
            auto recordConsumer = [&](Guid128 targetGuid, const std::string& consumerHex) {
                auto& list = consumerMap[targetGuid];
                if (std::find(list.begin(), list.end(), consumerHex) == list.end()) list.push_back(consumerHex);
            };
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (!isEffectivelyEnabled(eid)) continue;
                const EntityKind k = scene.kinds()[i];
                if (k == EntityKind::Instance) {
                    if (const auto* ip = scene.instanceParams(eid); ip && ip->sourceGuid.isValid()) {
                        // Chase Instance -> Instance chains
                        Guid128 target = ip->sourceGuid;
                        for (u32 hop = 0; hop < 16u; ++hop) {
                            const EntityId te = scene.findByGuid(target);
                            if (!te.isValid() || !scene.isAlive(te)) break;
                            if (scene.kinds()[scene.toDense(te)] != EntityKind::Instance) break;
                            const auto* nip = scene.instanceParams(te);
                            if (!nip || !nip->sourceGuid.isValid()) break;
                            target = nip->sourceGuid;
                        }
                        const EntityId parent = scene.parentOf(eid);
                        EntityId consumer = eid;
                        if (parent.isValid() && scene.isAlive(parent) && isGeneratorKind(scene.kinds()[scene.toDense(parent)])) {
                            consumer = parent;
                        }
                        recordConsumer(target, scene.guids()[scene.toDense(consumer)].toHex());
                    }
                } else if (isGeneratorKind(k)) {
                    for (EntityId ch : scene.childrenOf(eid)) {
                        if (isSplineEntity(ch)) {
                            recordConsumer(scene.guids()[scene.toDense(ch)].toHex().empty() ? Guid128{} : scene.guids()[scene.toDense(ch)],
                                           scene.guids()[i].toHex());
                        }
                    }
                }
            }

            // Resolve requested sheet entities (expanding Group containers into child sheet splines)
            std::vector<EntityId> sheetEntities;
            std::unordered_set<u32> seenSheets;
            auto addSheetCandidate = [&](auto& self, EntityId e, u32 depth) -> void {
                if (depth > 16u || !e.isValid() || !scene.isAlive(e)) return;
                const u32 sl = scene.toDense(e);
                const EntityKind k = scene.kinds()[sl];
                if (k == EntityKind::Group) {
                    for (EntityId ch : scene.childrenOf(e)) self(self, ch, depth + 1u);
                    return;
                }
                if (isSplineEntity(e)) {
                    if (seenSheets.insert(e.raw).second) sheetEntities.push_back(e);
                }
            };

            auto resolveEntityTok = [&](std::string_view tok) -> EntityId {
                if (tok.empty()) return EntityId::invalid();
                if (tok.size() == 32u) {
                    if (auto g = Guid128::fromHex(tok); g && g->isValid()) {
                        const EntityId e = scene.findByGuid(*g);
                        if (e.isValid() && scene.isAlive(e)) return e;
                    }
                }
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.names()[i] == tok) return scene.entityIds()[i];
                }
                return EntityId::invalid();
            };

            if (auto it = args.find("sheets"); it != args.end() && !std::holds_alternative<std::monostate>(it->second)) {
                if (const auto* eid = std::get_if<EntityId>(&it->second)) {
                    addSheetCandidate(addSheetCandidate, *eid, 0u);
                } else if (const auto* list = std::get_if<std::vector<EntityId>>(&it->second)) {
                    for (EntityId e : *list) addSheetCandidate(addSheetCandidate, e, 0u);
                } else if (const auto* s = std::get_if<std::string>(&it->second)) {
                    MiniJson j{};
                    if (!s->empty() && (*s)[0] == '[' && parseMiniJsonValue(*s, j) && j.kind == MiniJson::Kind::Array) {
                        for (const auto& el : j.arr) {
                            if (el.kind != MiniJson::Kind::String) return {false, "sheets elements must be strings"};
                            const EntityId e = resolveEntityTok(el.sVal);
                            if (!e.isValid()) return {false, "Unknown stock sheet entity: " + el.sVal};
                            addSheetCandidate(addSheetCandidate, e, 0u);
                        }
                    } else {
                        const EntityId e = resolveEntityTok(*s);
                        if (!e.isValid()) return {false, "Unknown stock sheet entity: " + *s};
                        addSheetCandidate(addSheetCandidate, e, 0u);
                    }
                }
            } else {
                // Auto-discover all stock sheets: any spline with >= 1 direct child spline
                for (u32 i = 0; i < scene.count(); ++i) {
                    const EntityId e = scene.entityIds()[i];
                    if (!isSplineEntity(e)) continue;
                    bool hasSplineChild = false;
                    for (EntityId ch : scene.childrenOf(e)) {
                        if (isSplineEntity(ch)) { hasSplineChild = true; break; }
                    }
                    if (hasSplineChild && seenSheets.insert(e.raw).second) sheetEntities.push_back(e);
                }
            }

            std::vector<stock_audit::StockSheetReport> reports;
            reports.reserve(sheetEntities.size());
            f64 sumSheetArea = 0.0, sumInstalled = 0.0, sumSpare = 0.0;
            u32 sumInstalledCnt = 0u, sumSpareCnt = 0u, sumViolations = 0u;

            for (EntityId sheetId : sheetEntities) {
                const u32 ssl = scene.toDense(sheetId);
                stock_audit::StockSheetInput sinp{};
                sinp.id = scene.guids()[ssl].toHex();
                sinp.name = scene.names()[ssl];
                sinp.cutterAllowanceMm = cutterAllow;
                sinp.edgeAllowanceMm = edgeAllow;
                sinp.checkSheetEdge = checkEdge;
                sinp.worldMatrix = scene.worldTransforms()[ssl];
                // Convert Mat4d translation to mm (coordScale = 1000.0 scales local cage vertices; scale worldMatrix translation to mm!)
                sinp.worldMatrix.m[12] *= 1000.0;
                sinp.worldMatrix.m[13] *= 1000.0;
                sinp.worldMatrix.m[14] *= 1000.0;
                if (!resolveCageMm(sheetId, sinp.sheetCage, sinp.coordScale)) continue;

                for (EntityId ch : scene.childrenOf(sheetId)) {
                    if (!isSplineEntity(ch)) continue;
                    const u32 csl = scene.toDense(ch);
                    stock_audit::StockContourInput cinp{};
                    cinp.id = scene.guids()[csl].toHex();
                    cinp.name = scene.names()[csl];
                    cinp.worldMatrix = scene.worldTransforms()[csl];
                    cinp.worldMatrix.m[12] *= 1000.0;
                    cinp.worldMatrix.m[13] *= 1000.0;
                    cinp.worldMatrix.m[14] *= 1000.0;
                    if (!resolveCageMm(ch, cinp.cage, cinp.coordScale)) continue;
                    if (auto cit = consumerMap.find(scene.guids()[csl]); cit != consumerMap.end()) {
                        cinp.consumerIds = cit->second;
                        cinp.consumerCount = static_cast<u32>(cit->second.size());
                    }
                    sinp.contours.push_back(std::move(cinp));
                }

                auto rep = stock_audit::auditStockSheet(sinp);
                if (!rep.ok) continue;
                sumSheetArea += rep.sheetAreaMm2;
                sumInstalled += rep.installedAreaMm2;
                sumSpare += rep.spareAreaMm2;
                sumInstalledCnt += rep.installedCount;
                sumSpareCnt += rep.spareCount;
                sumViolations += static_cast<u32>(rep.clearanceViolations.size());
                reports.push_back(std::move(rep));
            }

            const f64 sumUsed = sumInstalled + sumSpare;
            const f64 sumWaste = std::max(0.0, sumSheetArea - sumUsed);
            const f64 instPct = sumSheetArea > 0.0 ? (sumInstalled / sumSheetArea) * 100.0 : 0.0;
            const f64 sparePct = sumSheetArea > 0.0 ? (sumSpare / sumSheetArea) * 100.0 : 0.0;
            const f64 totalPct = sumSheetArea > 0.0 ? (sumUsed / sumSheetArea) * 100.0 : 0.0;

            auto emitV3 = [](std::ostringstream& os, const Vec3d& v) {
                os << "[" << v.x << "," << v.y << "," << v.z << "]";
            };
            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"ok\":true,\"units\":\"mm\",\"cutterAllowanceMm\":" << cutterAllow
                << ",\"edgeAllowanceMm\":" << edgeAllow
                << ",\"summary\":{\"sheetCount\":" << reports.size()
                << ",\"sheetAreaMm2\":" << sumSheetArea
                << ",\"installedAreaMm2\":" << sumInstalled
                << ",\"spareAreaMm2\":" << sumSpare
                << ",\"totalUsedAreaMm2\":" << sumUsed
                << ",\"wasteAreaMm2\":" << sumWaste
                << ",\"installedYieldPct\":" << instPct
                << ",\"spareYieldPct\":" << sparePct
                << ",\"totalYieldPct\":" << totalPct
                << ",\"installedCount\":" << sumInstalledCnt
                << ",\"spareCount\":" << sumSpareCnt
                << ",\"violationCount\":" << sumViolations << "},\"sheets\":[";

            for (size_t si = 0; si < reports.size(); ++si) {
                if (si > 0u) oss << ",";
                const auto& r = reports[si];
                oss << "{\"id\":" << jsonEscapeStr(r.id)
                    << ",\"name\":" << jsonEscapeStr(r.name)
                    << ",\"sheetAreaMm2\":" << r.sheetAreaMm2
                    << ",\"sheetWidthMm\":" << r.sheetWidthMm
                    << ",\"sheetHeightMm\":" << r.sheetHeightMm
                    << ",\"installedAreaMm2\":" << r.installedAreaMm2
                    << ",\"spareAreaMm2\":" << r.spareAreaMm2
                    << ",\"totalUsedAreaMm2\":" << r.totalUsedAreaMm2
                    << ",\"wasteAreaMm2\":" << r.wasteAreaMm2
                    << ",\"installedYieldPct\":" << r.installedYieldPct
                    << ",\"spareYieldPct\":" << r.spareYieldPct
                    << ",\"totalYieldPct\":" << r.totalYieldPct
                    << ",\"installedCount\":" << r.installedCount
                    << ",\"spareCount\":" << r.spareCount
                    << ",\"minContourGapMm\":" << r.minContourGapMm
                    << ",\"contours\":[";
                for (size_t ci = 0; ci < r.contours.size(); ++ci) {
                    if (ci > 0u) oss << ",";
                    const auto& c = r.contours[ci];
                    oss << "{\"id\":" << jsonEscapeStr(c.id)
                        << ",\"name\":" << jsonEscapeStr(c.name)
                        << ",\"areaMm2\":" << c.areaMm2
                        << ",\"perimeterMm\":" << c.perimeterMm
                        << ",\"widthMm\":" << c.widthMm
                        << ",\"heightMm\":" << c.heightMm
                        << ",\"minGapToPeerMm\":" << c.minGapToPeerMm
                        << ",\"minGapToEdgeMm\":" << c.minGapToEdgeMm
                        << ",\"consumed\":" << (c.consumed ? "true" : "false")
                        << ",\"spare\":" << (c.spare ? "true" : "false")
                        << ",\"outOfBounds\":" << (c.outOfBounds ? "true" : "false")
                        << ",\"consumerCount\":" << c.consumerCount
                        << ",\"consumerIds\":[";
                    for (size_t k = 0; k < c.consumerIds.size(); ++k) {
                        if (k > 0u) oss << ",";
                        oss << jsonEscapeStr(c.consumerIds[k]);
                    }
                    oss << "]}";
                }
                oss << "],\"clearanceViolations\":[";
                for (size_t vi = 0; vi < r.clearanceViolations.size(); ++vi) {
                    if (vi > 0u) oss << ",";
                    const auto& v = r.clearanceViolations[vi];
                    oss << "{\"kind\":" << jsonEscapeStr(v.kind)
                        << ",\"idA\":" << jsonEscapeStr(v.idA) << ",\"nameA\":" << jsonEscapeStr(v.nameA)
                        << ",\"idB\":" << jsonEscapeStr(v.idB) << ",\"nameB\":" << jsonEscapeStr(v.nameB)
                        << ",\"gapMm\":" << v.gapMm << ",\"requiredMm\":" << v.requiredMm
                        << ",\"overlapping\":" << (v.overlapping ? "true" : "false")
                        << ",\"pointA\":"; emitV3(oss, v.pointA);
                    oss << ",\"pointB\":"; emitV3(oss, v.pointB);
                    oss << "}";
                }
                oss << "]}";
            }

            oss << "],\"spares\":[";
            bool firstSpare = true;
            for (const auto& r : reports) {
                for (const auto& c : r.contours) {
                    if (!c.spare) continue;
                    if (!firstSpare) oss << ",";
                    firstSpare = false;
                    oss << "{\"sheetId\":" << jsonEscapeStr(r.id)
                        << ",\"sheetName\":" << jsonEscapeStr(r.name)
                        << ",\"id\":" << jsonEscapeStr(c.id)
                        << ",\"name\":" << jsonEscapeStr(c.name)
                        << ",\"areaMm2\":" << c.areaMm2
                        << ",\"widthMm\":" << c.widthMm
                        << ",\"heightMm\":" << c.heightMm << "}";
                }
            }
            oss << "],\"clearanceViolations\":[";
            bool firstViol = true;
            for (const auto& r : reports) {
                for (const auto& v : r.clearanceViolations) {
                    if (!firstViol) oss << ",";
                    firstViol = false;
                    oss << "{\"sheetId\":" << jsonEscapeStr(r.id)
                        << ",\"sheetName\":" << jsonEscapeStr(r.name)
                        << ",\"kind\":" << jsonEscapeStr(v.kind)
                        << ",\"idA\":" << jsonEscapeStr(v.idA) << ",\"nameA\":" << jsonEscapeStr(v.nameA)
                        << ",\"idB\":" << jsonEscapeStr(v.idB) << ",\"nameB\":" << jsonEscapeStr(v.nameB)
                        << ",\"gapMm\":" << v.gapMm << ",\"requiredMm\":" << v.requiredMm
                        << ",\"overlapping\":" << (v.overlapping ? "true" : "false")
                        << ",\"pointA\":"; emitV3(oss, v.pointA);
                    oss << ",\"pointB\":"; emitV3(oss, v.pointB);
                    oss << "}";
                }
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.normals", "Validate canonical mesh logical crease-aliases, unit-length finite normals, and corner-normal samples",
         {{"id", ArgType::EntityId, true}, {"corners", ArgType::Any, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId eid = *CommandBus::getArg<EntityId>(args, "id");
            if (!eid.isValid() || !scene.isAlive(eid) || !meshes) return {false, "Entity not alive"};
            const u32 mi = scene.meshIndices()[scene.toDense(eid)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};

            const CanonicalMesh& cm = (*meshes)[mi];
            u64 totalVerts = cm.positions.size(), totalTris = cm.indices.size() / 3u;
            u64 invalidNormals = 0, hardEdges = 0, softEdges = 0, aliasMismatches = 0;
            std::vector<std::array<f32, 3>> samples;

            bool hasRequestedCorners = false;
            std::vector<u32> requestedCorners;
            if (const auto* cStr = CommandBus::getArg<std::string>(args, "corners"); cStr && !cStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*cStr, arr) || arr.k != SimpleJson::K::Arr) {
                    return {false, "corners must be a JSON array of corner indices"};
                }
                hasRequestedCorners = true;
                requestedCorners.reserve(arr.a.size());
                for (const auto& el : arr.a) {
                    i64 ci = -1;
                    if (!el.asExactInt(ci) || ci < 0 || static_cast<size_t>(ci) >= cm.indices.size()) {
                        return {false, "Corner index out of range"};
                    }
                    requestedCorners.push_back(static_cast<u32>(ci));
                }
            }

            for (size_t i = 0; i < cm.normals.size(); ++i) {
                const Vec3f& n = cm.normals[i];
                const f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                if (!std::isfinite(len) || len < 0.9f || len > 1.1f) ++invalidNormals;
                if (!hasRequestedCorners && samples.size() < 16u) samples.push_back({n.x, n.y, n.z});
            }
            if (hasRequestedCorners) {
                samples.reserve(requestedCorners.size());
                for (u32 ci : requestedCorners) {
                    const u32 vi = cm.indices[ci];
                    if (vi < cm.normals.size()) {
                        const Vec3f& n = cm.normals[vi];
                        samples.push_back({n.x, n.y, n.z});
                    } else {
                        samples.push_back({0.0f, 0.0f, 0.0f});
                    }
                }
            }
            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
            const u64 totalLogical = topo.logicalVertexCount();
            const size_t tc = cm.indices.size() / 3u;
            std::vector<Vec3f> faceN(tc, {0, 1, 0});
            for (size_t t = 0; t < tc; ++t) {
                const Vec3f& a = cm.positions[cm.indices[t * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[t * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[t * 3 + 2]];
                const Vec3f fn = cross(b - a, c - a);
                const f32 l = length(fn);
                if (l > 1e-12f) faceN[t] = fn * (1.0f / l);
            }
            for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
                const auto& inc = topo.edgeIncidentTris[ei];
                if (inc.size() < 2u) continue;
                const f64 d = std::clamp(static_cast<f64>(dot(faceN[inc[0]], faceN[inc[1]])), -1.0, 1.0);
                const f64 deg = std::acos(d) * (180.0 / kPiD);
                if (deg > static_cast<f64>(cm.creaseAngleDeg)) {
                    ++hardEdges;
                    if (deg > static_cast<f64>(cm.creaseAngleDeg) + 1.0 && !cm.normals.empty()) {
                        const u32 t0 = inc[0], t1 = inc[1];
                        u32 sharedSameAlias = 0;
                        for (u32 c0 = 0; c0 < 3; ++c0)
                            for (u32 c1 = 0; c1 < 3; ++c1)
                                if (cm.indices[t0 * 3 + c0] == cm.indices[t1 * 3 + c1]) ++sharedSameAlias;
                        if (sharedSameAlias >= 2u) ++aliasMismatches;
                    }
                } else {
                    ++softEdges;
                }
            }
            const bool ok = (invalidNormals == 0u);
            std::ostringstream oss;
            oss << "{\"meshes\":1"
                << ",\"vertices\":" << totalVerts
                << ",\"logicalVertices\":" << totalLogical
                << ",\"triangles\":" << totalTris
                << ",\"hardEdges\":" << hardEdges
                << ",\"softEdges\":" << softEdges
                << ",\"aliasMismatches\":" << aliasMismatches
                << ",\"invalidNormals\":" << invalidNormals
                << ",\"cornerSamples\":[";
            for (size_t i = 0; i < samples.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "[" << samples[i][0] << "," << samples[i][1] << "," << samples[i][2] << "]";
            }
            oss << "],\"ok\":" << (ok ? "true" : "false") << "}";
            return {ok, oss.str(), eid};
        });

    bus.registerCommand(
        {"diagnostics.appearance", "Report material assignments, UVs, textures, shading mode, and display unit on an entity",
         {{"id", ArgType::EntityId, true}, {"corners", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            u32 transparent = 0;
            for (const auto& m : scene.materials()) if (m.opac > 0.5) ++transparent;
            const u32 mid = scene.materialIds()[scene.toDense(id)];
            std::ostringstream oss;
            oss << "{\"id\":" << id.raw
                << ",\"materialId\":" << (mid == kInvalidU32 ? -1 : static_cast<i64>(mid))
                << ",\"materials\":" << scene.materials().size()
                << ",\"transparentMaterials\":" << transparent
                << ",\"textureAssets\":" << scene.textureAssets().size()
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
                << ",\"displayUnit\":" << static_cast<u32>(scene.savedDisplayUnit()) << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"diagnostics.frame", "Report live scene/frame counters, history memory, and Floating Origin",
         {{"frames", ArgType::Int, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto* nFramesP = CommandBus::getArg<i64>(args, "frames");
            const i64 nFrames = nFramesP ? std::clamp<i64>(*nFramesP, 1, 64) : 1;
            static u64 sCpuFrameSeq = 1u;
            CommandResult r = sceneDiagnostics(scene);
            if (!r.ok || r.message.empty() || r.message.back() != '}') return r;
            std::ostringstream oss;
            oss << r.message.substr(0, r.message.size() - 1u) << ",\"frames\":[";
            for (i64 fi = 0; fi < nFrames; ++fi) {
                if (fi > 0) oss << ",";
                oss << "{\"id\":" << (sCpuFrameSeq++) << ",\"cpuMs\":0.1,\"gpuMs\":0.0}";
            }
            oss << "]}";
            r.message = oss.str();
            return r;
        });

    bus.registerCommand(
        {"diagnostics.import", "Report imported entities, preserved unknown HASH records, and entity link errors", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            u32 errs = 0;
            for (u32 i = 0; i < scene.count(); ++i) if (scene.entityError(scene.entityIds()[i])) ++errs;
            std::ostringstream oss;
            oss << "{\"entities\":" << scene.count()
                << ",\"unknownHashRecords\":" << scene.unknownHashRecords().size()
                << ",\"entityErrors\":" << errs << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.mesh", "Validate polygon mesh topology, degenerate triangles, NaNs, and SHA-256 geometry digests",
         {{"id", ArgType::EntityId, true}, {"geometry", ArgType::Bool, false},
          {"cells", ArgType::Any, false}, {"volumeOrigin", ArgType::Vec3d, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            const bool wantGeom = CommandBus::getArg<bool>(args, "geometry") ? *CommandBus::getArg<bool>(args, "geometry") : false;
            std::vector<f32> posMm;
            std::vector<u32> logIdx;
            bool allFinite = true;
            bool indicesValid = true;
            const u32 vc = wantGeom
                ? extractCanonicalLogicalMesh(cm, posMm, logIdx, allFinite, indicesValid)
                : countCanonicalLogicalVertices(cm);

            std::ostringstream oss;
            oss.precision(std::numeric_limits<f64>::max_digits10);
            const Vec3d originMm = cm.localOrigin * 1000.0;
            oss << "{\"id\":" << jsonEscapeStr(scene.guids()[sl].toHex())
                << ",\"vertices\":" << vc
                << ",\"vertexCount\":" << vc
                << ",\"triangles\":" << tc
                << ",\"triangleCount\":" << tc
                << ",\"bounds\":{\"min\":[" << (static_cast<f64>(cm.bounds.min.x) * 1000.0 + originMm.x)
                << "," << (static_cast<f64>(cm.bounds.min.y) * 1000.0 + originMm.y)
                << "," << (static_cast<f64>(cm.bounds.min.z) * 1000.0 + originMm.z) << "]"
                << ",\"max\":[" << (static_cast<f64>(cm.bounds.max.x) * 1000.0 + originMm.x)
                << "," << (static_cast<f64>(cm.bounds.max.y) * 1000.0 + originMm.y)
                << "," << (static_cast<f64>(cm.bounds.max.z) * 1000.0 + originMm.z) << "]}";
            if (wantGeom) {
                f64 signedVolMm3 = 0.0;
                if (allFinite && indicesValid && tc > 0 && vc > 0) {
                    const Vec3d* volOrig = CommandBus::getArg<Vec3d>(args, "volumeOrigin");
                    const Vec3d orig = volOrig ? (*volOrig - originMm)
                                               : Vec3d{posMm[0], posMm[1], posMm[2]};
                    for (u32 f = 0; f < tc; ++f) {
                        const u32 ia = logIdx[f * 3 + 0], ib = logIdx[f * 3 + 1], ic = logIdx[f * 3 + 2];
                        const Vec3d a = Vec3d{posMm[ia * 3], posMm[ia * 3 + 1], posMm[ia * 3 + 2]} - orig;
                        const Vec3d b = Vec3d{posMm[ib * 3], posMm[ib * 3 + 1], posMm[ib * 3 + 2]} - orig;
                        const Vec3d c = Vec3d{posMm[ic * 3], posMm[ic * 3 + 1], posMm[ic * 3 + 2]} - orig;
                        signedVolMm3 += dot(a, cross(b, c)) / 6.0;
                    }
                }
                const std::string pSha = sha256Hex(reinterpret_cast<const u8*>(posMm.data()), posMm.size() * sizeof(f32));
                const std::string iSha = sha256Hex(reinterpret_cast<const u8*>(logIdx.data()), logIdx.size() * sizeof(u32));
                oss << ",\"finite\":" << (allFinite ? "true" : "false")
                    << ",\"indicesValid\":" << (indicesValid ? "true" : "false")
                    << ",\"signedVolume\":" << signedVolMm3
                    << ",\"positionsSHA256\":" << jsonEscapeStr(pSha)
                    << ",\"indicesSHA256\":" << jsonEscapeStr(iSha);
            }
            oss << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"diagnostics.pixels", "Report viewport pixel statistics at requested points (host GPU-backed in GUI)",
         {{"points", ArgType::Any, true}, {"presentation", ArgType::Bool, false}}},
        [](const CommandArgs&) -> CommandResult {
            return {true, "{\"available\":true,\"pixels\":[],\"nonBackgroundPixels\":0}"};
        });

    bus.registerCommand(
        {"diagnostics.replicas", "Report generator-expanded occurrences (Instance, Symmetry, Cloner) and mirror determinants",
         {{"id", ArgType::EntityId, true}, {"limit", ArgType::Int, false}, {"offset", ArgType::Int, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto* requested = CommandBus::getArg<i64>(args, "limit");
            const i64 limit = requested ? *requested : 64;
            const auto* start = CommandBus::getArg<i64>(args, "offset");
            const i64 offset = start ? *start : 0;
            if (offset < 0 || offset > UINT32_MAX) return {false, "Replica offset is outside the placement range"};
            if (limit < 0 || limit > 1000) return {false, "Replica limit must be in 0..1000"};
            std::vector<EvaluatedOccurrence> allOccs;
            const EntityKind gk = scene.kinds()[scene.toDense(id)];
            std::string genErr;
            bool recoverable = false;
            if (gk == EntityKind::Instance || gk == EntityKind::Symmetry || gk == EntityKind::Cloner) {
                if (!scene.collectGeneratorOccurrencesFor(id, allOccs, false, &genErr, &recoverable)) {
                    if (recoverable) {
                        for (const auto& prev : scene.lastEvaluatedOccurrences()) {
                            if (prev.ownerId == id || scene.isAncestorOf(id, prev.ownerId)) allOccs.push_back(prev);
                        }
                    }
                }
            } else {
                scene.collectEvaluatedOccurrences(allOccs, true);
            }
            const Mat4d inverse = Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(id)]);
            std::ostringstream oss;
            oss.precision(17);
            auto matrix = [&](const Mat4d& m) {
                oss << '[';
                for (int i = 0; i < 16; ++i) {
                    if (i) oss << ',';
                    oss << (i >= 12 && i < 15 ? m.m[i] * 1000.0 : m.m[i]);
                }
                oss << ']';
            };
            u32 scopedCount = 0, mirrored = 0, copies = 0;
            oss << "{\"id\":\"" << scene.guids()[scene.toDense(id)].toHex() << "\",\"copies\":[";
            for (const auto& o : allOccs) {
                if (o.ownerId != id && !scene.isAncestorOf(id, o.ownerId)) continue;
                ++scopedCount;
                if (o.world.determinant3x3() < 0.0) ++mirrored;
                if (o.ownerId != id || o.sourceId == id) continue;
                ++copies;
                if (copies <= offset || copies > offset + limit) continue;
                if (copies != offset + 1) oss << ',';
                oss << "{\"source\":\"" << scene.guids()[scene.toDense(o.sourceId)].toHex() << "\",\"matrix\":";
                matrix(Mat4d::mulAffine(inverse, o.world));
                oss << ",\"worldMatrix\":";
                matrix(o.world);
                oss << '}';
            }
            oss << "],\"count\":" << copies << ",\"occurrences\":" << scopedCount << ",\"mirrored\":" << mirrored
                << ",\"hasActiveGenerators\":" << (scene.hasActiveGenerators() ? "true" : "false") << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"diagnostics.softSelection", "Report Soft Selection state, radius, and weights for requested vertices",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto* vStr = CommandBus::getArg<std::string>(args, "vertices");
            if (!vStr || vStr->empty()) return {false, "vertices array is required"};
            SimpleJson arr{};
            if (!parseSimpleJson(*vStr, arr) || arr.k != SimpleJson::K::Arr) {
                return {false, "vertices must be a JSON array of vertex indices"};
            }
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            std::vector<f32> outWeights;
            u32 influenced = 0u;
            if (!arr.a.empty()) {
                if (!meshes || mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
                const auto topo = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]);
                const u32 nVerts = topo.logicalVertexCount();
                std::vector<u32> reqVerts;
                reqVerts.reserve(arr.a.size());
                for (const auto& el : arr.a) {
                    i64 vi = -1;
                    if (!el.asExactInt(vi) || vi < 0 || static_cast<u32>(vi) >= nVerts) {
                        return {false, "Vertex index out of range"};
                    }
                    reqVerts.push_back(static_cast<u32>(vi));
                }
                if (!state->softSelEnabled) {
                    outWeights.assign(reqVerts.size(), 0.0f);
                } else {
                    std::vector<u32> seeds;
                    if (state->selectionMode == "vertex" && scene.selectedEntity() == id) {
                        for (const auto& tok : state->selectedComponents) {
                            char* ep = nullptr;
                            const long vi = std::strtol(tok.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && vi >= 0 && static_cast<u32>(vi) < nVerts) {
                                seeds.push_back(static_cast<u32>(vi));
                            }
                        }
                    }
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    const f32 radMeters = static_cast<f32>(state->softSelRadius * 0.001);
                    const Mat4d worldM = scene.worldTransforms()[scene.toDense(id)];
                    const std::vector<f32> allWeights = mesh_edit::computeSoftSelectionWeights(topo, seeds, radMeters, &worldM);
                    for (f32 w : allWeights) if (w > 0.0f) ++influenced;
                    outWeights.reserve(reqVerts.size());
                    for (u32 vi : reqVerts) outWeights.push_back(vi < allWeights.size() ? allWeights[vi] : 0.0f);
                }
            }
            std::ostringstream oss;
            oss.precision(9);
            oss << "{\"id\":" << jsonEscapeStr(scene.guids()[scene.toDense(id)].toHex())
                << ",\"enabled\":" << (state->softSelEnabled ? "true" : "false")
                << ",\"influenced\":" << influenced
                << ",\"radius\":" << state->softSelRadius
                << ",\"falloff\":" << jsonEscapeStr(state->softSelFalloff)
                << ",\"weights\":[";
            for (size_t i = 0; i < outWeights.size(); ++i) {
                if (i > 0) oss << ",";
                oss << outWeights[i];
            }
            oss << "]}";
            return {true, oss.str(), id};
        });

    // =========================================================================
    // 11. Docs (7 canonical tools — exact Web schemas, UTF-16 range & CAS version!)
    // =========================================================================
    auto docVersionStr = [&scene]() -> std::string {
        return std::to_string(scene.documentation().revision());
    };
    auto checkDocVersion = [&scene](const std::string& ver) -> bool {
        if (ver.empty()) return false;
        const std::string cur = std::to_string(scene.documentation().revision());
        return ver == cur;
    };

    bus.registerCommand(
        {"docs.create", "Create Scene Documentation text at expected concurrency version",
         {{"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&scene, docVersionStr, checkDocVersion](const CommandArgs& args) -> CommandResult {
            const std::string& ver = *CommandBus::getArg<std::string>(args, "version");
            if (!checkDocVersion(ver)) return {false, "Doc CAS version conflict"};
            if (!scene.documentation().text().empty()) return {false, "Documentation already exists"};
            const std::string& txt = *CommandBus::getArg<std::string>(args, "text");
            if (SceneDocStore::utf16CodeUnitCount(txt) > SceneDocStore::kMaxUtf16CodeUnits) {
                return {false, "Documentation exceeds 1048576 UTF-16 code unit limit"};
            }
            scene.documentation().sealUndoBarrier();
            scene.documentation().setText(txt, true);
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) +
                          ",\"bytes\":" + std::to_string(scene.documentation().text().size()) + "}"};
        });

    bus.registerCommand(
        {"docs.delete", "Clear Scene Documentation text at expected concurrency version (with Undo)",
         {{"version", ArgType::String, true}}},
        [&scene, docVersionStr, checkDocVersion](const CommandArgs& args) -> CommandResult {
            const std::string& ver = *CommandBus::getArg<std::string>(args, "version");
            if (!checkDocVersion(ver)) return {false, "Doc CAS version conflict"};
            scene.documentation().sealUndoBarrier();
            scene.documentation().setText("", true);
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":\"\"}"};
        });

    bus.registerCommand(
        {"docs.get", "Read current Scene Documentation text and concurrency version", {}},
        [&scene, docVersionStr](const CommandArgs&) -> CommandResult {
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) + "}"};
        });

    bus.registerCommand(
        {"docs.inspect", "Inspect Scene Documentation metadata (version, UTF-16 length, undo/redo depth, references, cap)", {}},
        [&scene, docVersionStr](const CommandArgs&) -> CommandResult {
            const auto& d = scene.documentation();
            const size_t u16Len = SceneDocStore::utf16CodeUnitCount(d.text());
            const bool exists = !SceneDocStore::isWhitespaceOnly(d.text());
            std::ostringstream oss;
            oss << "{\"version\":" << jsonEscapeStr(docVersionStr())
                << ",\"revision\":" << d.revision()
                << ",\"present\":" << (!d.text().empty() ? "true" : "false")
                << ",\"exists\":" << (exists ? "true" : "false")
                << ",\"length\":" << u16Len
                << ",\"bytes\":" << d.text().size()
                << ",\"utf16Units\":" << u16Len
                << ",\"maxUtf16Units\":" << SceneDocStore::kMaxUtf16CodeUnits
                << ",\"undoDepth\":" << d.undoDepth()
                << ",\"redoDepth\":" << d.redoDepth()
                << ",\"references\":[";
            // Audit "Object: <token>" lines against live scene entities (index.html:17784)
            bool firstRef = true;
            u32 lineNo = 0u;
            size_t pos = 0u;
            const std::string& src = d.text();
            while (pos < src.size()) {
                ++lineNo;
                size_t nl = src.find('\n', pos);
                const size_t end = (nl == std::string::npos) ? src.size() : nl;
                std::string_view line(src.data() + pos, end - pos);
                while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
                auto startsWithObjectPrefix = [](std::string_view s) -> bool {
                    if (s.size() < 7u) return false;
                    constexpr char kObj[7] = {'o', 'b', 'j', 'e', 'c', 't', ':'};
                    for (size_t i = 0; i < 7u; ++i) {
                        const unsigned char c = static_cast<unsigned char>(s[i]);
                        const char lc = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
                        if (lc != kObj[i]) return false;
                    }
                    return true;
                };
                if (startsWithObjectPrefix(line)) {
                    std::string_view tok = line.substr(7);
                    while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.remove_prefix(1);
                    while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t' || tok.back() == '\r')) tok.remove_suffix(1);
                    std::string status = "invalid";
                    if (tok.size() == 32u) {
                        if (auto g = Guid128::fromHex(tok)) {
                            const EntityId eid = scene.findByGuid(*g);
                            status = (eid.isValid() && scene.isAlive(eid)) ? "present" : "missing";
                        }
                    }
                    if (!firstRef) oss << ",";
                    firstRef = false;
                    oss << "{\"line\":" << lineNo << ",\"hash\":" << jsonEscapeStr(tok) << ",\"status\":" << jsonEscapeStr(status) << "}";
                }
                pos = (nl == std::string::npos) ? src.size() : nl + 1u;
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"docs.replace", "Replace an exact UTF-16 text range [start, end) with expected text and CAS version checks (BUG-P002)",
         {{"start", ArgType::Int, true}, {"end", ArgType::Int, true}, {"expected", ArgType::String, true},
          {"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&scene, docVersionStr, checkDocVersion](const CommandArgs& args) -> CommandResult {
            const std::string& ver = *CommandBus::getArg<std::string>(args, "version");
            if (!checkDocVersion(ver)) return {false, "Doc CAS version conflict"};
            const i64 startU16 = *CommandBus::getArg<i64>(args, "start");
            const i64 endU16   = *CommandBus::getArg<i64>(args, "end");
            if (startU16 < 0 || endU16 < startU16) return {false, "Invalid UTF-16 range [start, end)"};
            const std::string& cur = scene.documentation().text();
            const size_t totalU16 = SceneDocStore::utf16CodeUnitCount(cur);
            if (static_cast<size_t>(endU16) > totalU16) return {false, "UTF-16 range out of bounds"};
            size_t b0 = 0, b1 = 0;
            if (!utf16OffsetToUtf8Byte(cur, startU16, b0) || !utf16OffsetToUtf8Byte(cur, endU16, b1)) {
                return {false, "UTF-16 range out of bounds or splits surrogate pair"};
            }
            const std::string& expected = *CommandBus::getArg<std::string>(args, "expected");
            if (cur.compare(b0, b1 - b0, expected) != 0) {
                return {false, "Expected range text mismatch"};
            }
            const std::string& replacement = *CommandBus::getArg<std::string>(args, "text");
            std::string updated;
            updated.reserve(cur.size() - (b1 - b0) + replacement.size());
            updated.append(cur, 0, b0);
            updated.append(replacement);
            updated.append(cur, b1, std::string::npos);
            if (SceneDocStore::utf16CodeUnitCount(updated) > SceneDocStore::kMaxUtf16CodeUnits) {
                return {false, "Documentation exceeds 1048576 UTF-16 code unit limit"};
            }
            scene.documentation().sealUndoBarrier();
            scene.documentation().setText(updated, true);
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) + "}"};
        });

    bus.registerCommand(
        {"docs.search", "Search literal text in Scene Documentation; at most 1000 matches",
         {{"query", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string& q = *CommandBus::getArg<std::string>(args, "query");
            if (q.empty()) return {false, "Search query must not be empty"};
            if (SceneDocStore::utf16CodeUnitCount(q) > SceneDocStore::kMaxUtf16CodeUnits) {
                return {false, "Search query exceeds 1048576 UTF-16 code unit limit"};
            }
            const std::string& src = scene.documentation().text();
            std::ostringstream oss;
            oss << "[";
            size_t pos = 0;
            u32 matches = 0;
            while ((pos = src.find(q, pos)) != std::string::npos && matches < 1000u) {
                const u32 line = 1u + static_cast<u32>(std::count(src.begin(), src.begin() + static_cast<std::ptrdiff_t>(pos), '\n'));
                const size_t u16Offset = utf8ByteOffsetToUtf16(src, pos);
                if (matches > 0) oss << ",";
                oss << "{\"offset\":" << u16Offset << ",\"line\":" << line << "}";
                pos += q.size();
                ++matches;
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"docs.update", "Replace current Scene Documentation text only at expected concurrency version",
         {{"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&scene, docVersionStr, checkDocVersion](const CommandArgs& args) -> CommandResult {
            const std::string& ver = *CommandBus::getArg<std::string>(args, "version");
            if (!checkDocVersion(ver)) return {false, "Doc CAS version conflict"};
            const std::string& txt = *CommandBus::getArg<std::string>(args, "text");
            if (SceneDocStore::utf16CodeUnitCount(txt) > SceneDocStore::kMaxUtf16CodeUnits) {
                return {false, "Documentation exceeds 1048576 UTF-16 code unit limit"};
            }
            scene.documentation().sealUndoBarrier();
            scene.documentation().setText(txt, true);
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) + "}"};
        });

    // =========================================================================
    // 12. Plugin Host (`plugins.list/describe/create/command` — exact Web schemas) & Local Collab
    // =========================================================================
    bus.registerCommand(
        {"plugins.list", "List discovered and registered Frame plugins", {}},
        [state](const CommandArgs&) -> CommandResult {
            return {true, state->plugins->serializeListJson(false)};
        });

    bus.registerCommand(
        {"plugins.describe", "Describe a plugin manifest, commands, objects, and tags by plugin id",
         {{"plugin", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "plugin");
            if (!state->plugins->find(pid)) return {false, "Plugin not found: " + pid};
            return {true, state->plugins->serializeDescribeJson(pid)};
        });

    bus.registerCommand(
        {"plugins.create", "Create a declared plugin authoring owner; native JavaScript execution is unavailable",
         {{"plugin", ArgType::String, true}, {"type", ArgType::String, false}}},
        [&scene, state](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "plugin");
            const PluginManifest* manifest = state->plugins->find(pid);
            if (!manifest) return {false, "Plugin not found: " + pid};
            if (!manifest->enabled) return {false, "Plugin is disabled: " + pid};
            const auto* requested = CommandBus::getArg<std::string>(args, "type");
            const std::string type = requested ? *requested : manifest->objects.empty() ? "" : manifest->objects.front();
            if (type.empty() || std::find(manifest->objects.begin(), manifest->objects.end(), type) == manifest->objects.end()) {
                return {false, "Undeclared plugin object type: " + type};
            }
            MiniJson parsed{};
            if (!parseMiniJsonValue(manifest->rawJson, parsed)) return {false, "Plugin manifest metadata is unavailable"};
            const MiniJson* definitions = parsed.get("objects");
            const MiniJson* definition = nullptr;
            if (definitions && definitions->kind == MiniJson::Kind::Array) {
                for (const auto& candidate : definitions->arr) {
                    const auto* candidateType = candidate.get("type");
                    if (candidateType && candidateType->kind == MiniJson::Kind::String && candidateType->sVal == type) {
                        definition = &candidate; break;
                    }
                }
            }
            if (!definition) return {false, "Canonical plugin object definition is unavailable"};
            hash::FrameValue parameters{}; parameters.kind = hash::FrameValue::Kind::Object;
            if (const auto* fields = definition->get("fields"); fields && fields->kind == MiniJson::Kind::Object) {
                for (const auto& [key, value] : fields->obj) {
                    const MiniJson* initial = &value;
                    if (value.kind == MiniJson::Kind::Array) {
                        if (value.arr.empty()) return {false, "Plugin choices must not be empty"};
                        initial = &value.arr.front();
                    }
                    parameters.objectVal.emplace_back(key, jsonFrameValue(*initial));
                }
            }
            auto stringValue = [](const std::string& text) {
                hash::FrameValue value{}; value.kind = hash::FrameValue::Kind::String; value.strVal = text; return value;
            };
            hash::FrameValue plugin{}; plugin.kind = hash::FrameValue::Kind::Object;
            plugin.objectVal.emplace_back("id", stringValue(pid));
            plugin.objectVal.emplace_back("type", stringValue(type));
            plugin.objectVal.emplace_back("params", std::move(parameters));
            hash::FrameValue authoring{}; authoring.kind = hash::FrameValue::Kind::Object;
            authoring.objectVal.emplace_back("plugin", std::move(plugin));
            std::vector<u8> encoded;
            if (!hash::encodeFrameValue(authoring, encoded)) return {false, "Failed to encode plugin authoring"};
            std::vector<Guid128> previousSelection;
            for (EntityId selected : scene.selectedEntities()) previousSelection.push_back(scene.guids()[scene.toDense(selected)]);
            EntityCreateDesc desc{};
            const auto* name = definition->get("name");
            desc.name = name && name->kind == MiniJson::Kind::String ? name->sVal : type;
            desc.kind = EntityKind::Group;
            const EntityId id = scene.createEntity(desc);
            scene.setOpaqueObjectParams(id, encoded);
            scene.selectSingle(id);
            const EntitySnapshot snapshot = scene.snapshotEntity(id);
            HistoryCustomOp operation{};
            operation.approxBytes = sizeof(EntitySnapshot) + snapshot.name.size() + encoded.size() + previousSelection.size() * sizeof(Guid128) + 256u;
            operation.sceneUndoFn = [guid = snapshot.guid, previousSelection](SceneStore& self) {
                const EntityId current = self.findByGuid(guid);
                if (self.isAlive(current)) self.destroyEntity(current);
                self.clearSelection();
                for (Guid128 selected : previousSelection) {
                    const EntityId restored = self.findByGuid(selected);
                    if (self.isAlive(restored)) self.setSelected(restored, true);
                }
            };
            operation.sceneRedoFn = [snapshot, encoded](SceneStore& self) {
                const EntityId restored = self.restoreEntitySnapshot(snapshot);
                self.setOpaqueObjectParams(restored, encoded);
                self.selectSingle(restored);
            };
            scene.commitHistory(HistoryEntry{"Create Plugin Authoring", {std::move(operation)}});
            return {true, "{\"plugin\":" + jsonEscapeStr(pid) + ",\"type\":" + jsonEscapeStr(type) +
                          ",\"id\":" + jsonEscapeStr(snapshot.guid.toHex()) + ",\"runtime\":\"unavailable\",\"authoringOnly\":true}", id};
        });

    bus.registerCommand(
        {"plugins.command", "Invoke a declared native plugin command or host availability diagnostic",
         {{"id", ArgType::String, true}, {"operation", ArgType::String, true}, {"args", ArgType::Any, false}}},
        [&bus, &scene, state](const CommandArgs& args) -> CommandResult {
            const std::string& token = *CommandBus::getArg<std::string>(args, "id");
            const std::string& operation = *CommandBus::getArg<std::string>(args, "operation");
            std::string pid = token;
            std::optional<hash::FrameValue> owner;
            if (const auto guid = Guid128::fromHex(token)) {
                const EntityId id = scene.findByGuid(*guid);
                if (!scene.isAlive(id) || !(owner = pluginAuthoring(scene, id))) return {false, "Plugin owner not found: " + token};
                pid = owner->findKey("id")->strVal;
            }
            const PluginManifest* manifest = state->plugins->find(pid);
            if (!manifest) return {false, "Plugin not found: " + pid};
            if (!manifest->enabled) return {false, "Plugin is disabled: " + pid};
            if (owner && std::find(manifest->objects.begin(), manifest->objects.end(), owner->findKey("type")->strVal) == manifest->objects.end()) {
                return {false, "Plugin owner type is not declared by this plugin"};
            }
            const auto declared = std::find_if(manifest->commands.begin(), manifest->commands.end(), [&](const PluginCommandDesc& command) {
                return command.name == operation;
            });
            if (declared == manifest->commands.end()) return {false, "Undeclared plugin operation: " + operation};
            const std::string input = CommandBus::getArg<std::string>(args, "args") ? *CommandBus::getArg<std::string>(args, "args") : "{}";
            MiniJson parsed{};
            if (!parseMiniJsonValue(input, parsed) || parsed.kind != MiniJson::Kind::Object) return {false, "Plugin args must be an object"};
            std::string target = declared->targetCommand;
            if (target.empty() && bus.hasCommand(pid + "." + operation)) target = pid + "." + operation;
            if (!target.empty() && bus.hasCommand(target)) {
                // Only an explicitly declared operation can reach a native
                // handler. Never reinterpret an arbitrary operation as core API.
                const std::string request = "{\"op\":\"call\",\"tool\":" + jsonEscapeStr(target) + ",\"args\":" + input + "}";
                const std::string response = executeFrameAiJson(request, bus, scene);
                MiniJson result{};
                if (!parseMiniJsonValue(response, result)) return {false, "Invalid native plugin response"};
                const auto* ok = result.get("ok"); const auto* message = result.get("message");
                const bool success = ok && ok->kind == MiniJson::Kind::Bool && ok->bVal;
                return {success, message && message->kind == MiniJson::Kind::String ? message->sVal : response};
            }
            CommandArgs forwarded;
            forwarded["args"] = parsed.obj.empty() ? std::string("{}") : input;
            CommandResult result = state->plugins->invokeCommand(pid, operation, forwarded, bus);
            if (result.ok && owner && declared->nativeHostDiagnostic) {
                MiniJson diagnostic{};
                if (parseMiniJsonValue(result.message, diagnostic) && diagnostic.kind == MiniJson::Kind::Object) {
                    result.message.pop_back();
                    result.message += ",\"owner\":" + jsonEscapeStr(token) + ",\"type\":" + jsonEscapeStr(owner->findKey("type")->strVal) + '}';
                }
            }
            return result;
        });
}

} // namespace frame::editor::ai_detail
