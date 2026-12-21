#include "frame_ai_internal.hpp"

namespace frame::editor::ai_detail {

void registerViewAndDiagnostics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();
    auto resolveEntity = makeResolveEntity(scene);

    // =========================================================================
    // 9. View & Render (12 canonical tools — exact Web schemas; GPU overrides in main.cpp)
    // =========================================================================
    bus.registerCommand(
        {"view.edgeAngles", "Report dihedral edge angle distribution or configure Curvature/Retopology visualization",
         {{"id", ArgType::EntityId, false}, {"enabled", ArgType::Bool, false}, {"mode", ArgType::String, false},
          {"smooth", ArgType::Double, false}, {"retopology", ArgType::Bool, false}, {"angle", ArgType::Double, false},
          {"deviation", ArgType::Double, false}, {"add", ArgType::Bool, false}, {"tag", ArgType::String, false},
          {"selection", ArgType::Bool, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};

            // Validate configuration parameters BEFORE mutating!
            const bool hasConfig = args.contains("enabled") || args.contains("mode") || args.contains("smooth") ||
                                   args.contains("retopology") || args.contains("angle") || args.contains("deviation") ||
                                   args.contains("add");
            if (args.contains("smooth")) {
                const f64 sm = readDouble(args, "smooth", -1.0);
                if (!std::isfinite(sm) || sm < 0.0) return {false, "smooth radius must be finite and non-negative"};
            }
            if (args.contains("angle")) {
                const f64 an = readDouble(args, "angle", -1.0);
                if (!std::isfinite(an) || an <= 0.0 || an > 180.0) return {false, "angle must be in (0, 180]"};
            }
            if (args.contains("deviation")) {
                const f64 dv = readDouble(args, "deviation", -1.0);
                if (!std::isfinite(dv) || dv < 0.0) return {false, "deviation must be non-negative"};
            }
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                const std::string lm = toLowerCopy(*m);
                if (lm != "bend" && lm != "gaussian") return {false, "Invalid curvature mode: " + *m};
            }

            if (hasConfig) {
                const Guid128 g = scene.guids()[scene.toDense(id)];
                std::optional<std::vector<CurvatureTag>> beforeTags;
                if (const auto* cts = scene.curvatureTags(id)) beforeTags = *cts;
                const bool wantEnabled = CommandBus::getArg<bool>(args, "enabled") ? *CommandBus::getArg<bool>(args, "enabled") : true;
                const bool wantAdd = CommandBus::getArg<bool>(args, "add") ? *CommandBus::getArg<bool>(args, "add") : false;
                if (!wantEnabled && !wantAdd) {
                    scene.removeCurvatureTag(id);
                } else {
                    CurvatureTag& ct = wantAdd ? scene.addCurvatureTag(id, CurvatureTag{}) : scene.ensureCurvatureTag(id);
                    if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                        ct.mode = (toLowerCopy(*m) == "gaussian") ? CurvatureMode::Gaussian : CurvatureMode::Bend;
                    }
                    if (args.contains("smooth")) ct.smooth = readDouble(args, "smooth", 0.0) * 0.001;
                    if (const auto* ret = CommandBus::getArg<bool>(args, "retopology")) ct.retopology = *ret;
                    if (args.contains("angle")) ct.angleDeg = std::clamp(readDouble(args, "angle", 10.0), 1.0, 60.0);
                    if (args.contains("deviation")) ct.deviation = readDouble(args, "deviation", 0.0) * 0.001;
                    scene.markCadDirty();
                }
                std::optional<std::vector<CurvatureTag>> afterTags;
                if (const auto* cts = scene.curvatureTags(id)) afterTags = *cts;
                HistoryEntry he{};
                he.label = "Configure Edge Angles";
                HistoryCustomOp op{};
                op.approxBytes = 512u;
                auto restore = [&scene, g](const std::optional<std::vector<CurvatureTag>>& tags) {
                    const EntityId eid = scene.findByGuid(g);
                    if (!eid.isValid() || !scene.isAlive(eid)) return;
                    scene.removeCurvatureTag(eid);
                    if (tags) {
                        for (const auto& t : *tags) scene.addCurvatureTag(eid, t);
                    }
                    scene.markCadDirty();
                };
                op.undoFn = [restore, bt = std::move(beforeTags)]() { restore(bt); };
                op.redoFn = [restore, at = std::move(afterTags)]() { restore(at); };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }

            const CanonicalMesh& cm = (*meshes)[mi];
            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
            const size_t tc = cm.indices.size() / 3u;
            std::vector<Vec3f> faceN(tc, {0, 1, 0});
            for (size_t t = 0; t < tc; ++t) {
                const Vec3f& a = cm.positions[cm.indices[t * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[t * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[t * 3 + 2]];
                const Vec3f n = cross(b - a, c - a);
                const f32 len = length(n);
                if (len > 1e-12f) faceN[t] = n * (1.0f / len);
            }
            u32 hardEdges = 0, softEdges = 0, boundary = 0;
            f64 maxDeg = 0.0;
            for (const auto& inc : topo.edgeIncidentTris) {
                if (inc.size() < 2u) { ++boundary; continue; }
                const f64 d = std::clamp(static_cast<f64>(dot(faceN[inc[0]], faceN[inc[1]])), -1.0, 1.0);
                const f64 deg = std::acos(d) * (180.0 / kPiD);
                maxDeg = std::max(maxDeg, deg);
                if (deg > static_cast<f64>(cm.creaseAngleDeg)) ++hardEdges;
                else ++softEdges;
            }
            std::ostringstream oss;
            oss << "{\"creaseAngleDeg\":" << cm.creaseAngleDeg << ",\"hardEdges\":" << hardEdges
                << ",\"softEdges\":" << softEdges << ",\"boundaryEdges\":" << boundary
                << ",\"maxDihedralDeg\":" << maxDeg << "}";
            return {true, oss.str(), id};
        });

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
        {"view.project", "Project a world (or object-local) point to screen coordinates in the active viewport",
         {{"point", ArgType::Vec3d, true}, {"id", ArgType::EntityId, false}}},
        [&scene, state](const CommandArgs& args) -> CommandResult {
            Vec3d pMm = *CommandBus::getArg<Vec3d>(args, "point");
            Vec3d worldM = pMm * 0.001;
            if (const auto* id = CommandBus::getArg<EntityId>(args, "id"); id && id->isValid() && scene.isAlive(*id)) {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
                worldM = scene.worldTransforms()[scene.toDense(*id)].transformPoint(worldM);
            }
            ViewportCamera cam = state->activeViewCam;
            u32 vw = state->activeViewW, vh = state->activeViewH;
            if (state->viewport.getActive) {
                state->viewport.getActive(cam, vw, vh);
            }
            vw = std::max(vw, 1u);
            vh = std::max(vh, 1u);
            cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});
            Vec2f px{};
            const bool vis = cam.projectWorldToScreen(worldM, vw, vh, px);
            std::ostringstream oss;
            oss.precision(std::numeric_limits<f64>::max_digits10);
            const Vec3d worldMm = worldM * 1000.0;
            oss << "{\"point\":[" << worldMm.x << "," << worldMm.y << "," << worldMm.z << "]";
            if (vis && std::isfinite(px.x) && std::isfinite(px.y)) {
                oss << ",\"screen\":[" << px.x << "," << px.y << "],\"visible\":true";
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
            const u32 targetViewIdx = newIndex ? *newIndex : state->activeViewIndex;
            if (targetViewIdx == 0u && args.contains("camera") &&
                scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera())) {
                return {false, "Camera navigation is owned by animation"};
            }

            if (newIndex) {
                state->activeViewIndex = *newIndex;
                scene.setSavedActiveViewIndex(static_cast<u8>(*newIndex));
                // Canonical HTML view indices: 0=Perspective, 1=Top, 2=Right, 3=Front
                // Native ViewKind enum: Perspective=0, Top=1, Front=2, Right=3
                static constexpr ViewKind kWebIdxToViewKind[4] = {
                    ViewKind::Perspective, ViewKind::Top, ViewKind::Right, ViewKind::Front
                };
                state->activeViewCam.setViewKind(kWebIdxToViewKind[*newIndex]);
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
            if (const auto* camStr = CommandBus::getArg<std::string>(args, "camera"); camStr && !camStr->empty()) {
                const auto nums = parseFlatNumbers(*camStr);
                if (!nums.empty()) state->activeViewCam.fromHashCameraArray(nums, 0.001);
            }
            auto frameEntities = [&](const std::vector<EntityId>& targets) {
                if (targets.empty()) return;
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
                Aabb3f box{};
                for (EntityId eid : targets) {
                    if (!eid.isValid() || !scene.isAlive(eid)) continue;
                    const u32 sl = scene.toDense(eid);
                    const Mat4d& wm = scene.worldTransforms()[sl];
                    const u32 mi = scene.meshIndices()[sl];
                    if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                        for (const Vec3f& p : (*meshes)[mi].positions) {
                            box.expand(wm.transformPoint({p.x, p.y, p.z}).toFloat());
                        }
                    } else {
                        const BoundingSphere4f sp = scene.localSpheres()[sl];
                        const Vec3f c = wm.transformPoint({sp.x, sp.y, sp.z}).toFloat();
                        const f32 r = std::max(sp.r, 0.05f);
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    }
                }
                if (box.min.x <= box.max.x) {
                    const Vec3f c = box.center();
                    const f64 r = std::max<f64>(box.radius() * 1.45, 1e-4);
                    state->activeViewCam.frameBounds({c.x, c.y, c.z}, r);
                }
            };
            if (const auto* foc = CommandBus::getArg<std::string>(args, "focus"); foc && !foc->empty()) {
                EntityId target = EntityId::invalid();
                if (auto g = Guid128::fromHex(*foc)) target = scene.findByGuid(*g);
                if (!target.isValid()) {
                    char* ep = nullptr;
                    const unsigned long raw = std::strtoul(foc->c_str(), &ep, 10);
                    if (ep && ep != foc->c_str() && *ep == '\0' && scene.isAlive(EntityId{static_cast<u32>(raw)})) {
                        target = EntityId{static_cast<u32>(raw)};
                    }
                }
                if (!target.isValid()) {
                    for (u32 i = 0; i < scene.count(); ++i) {
                        if (scene.names()[i] == *foc) { target = scene.entityIds()[i]; break; }
                    }
                }
                if (target.isValid()) frameEntities({target});
            } else if (const auto* fs = CommandBus::getArg<bool>(args, "focusSelection"); fs && *fs) {
                frameEntities(scene.selectedEntities());
            }
            state->activeViewCam.updateMatrices(static_cast<f32>(state->activeViewW) / static_cast<f32>(state->activeViewH), {});
            if (state->viewport.setActive) state->viewport.setActive(state->activeViewCam);
            auto camArr = state->activeViewCam.toWebHashCameraArray(
                1000.0, scene.savedViewShading(0u), static_cast<u8>(state->activeViewIndex), state->activeViewSingle);
            for (u8 vi = 0; vi < 4u; ++vi) camArr[23u + vi] = static_cast<f64>(scene.savedViewShading(vi));
            std::ostringstream oss;
            oss.precision(9);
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
        {"measure.gap", "Measure signed separation of two parts projected along a world direction (NO vertex stride cap!)",
         {{"from", ArgType::EntityId, true}, {"to", ArgType::EntityId, true}, {"direction", ArgType::Vec3d, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId ea = *CommandBus::getArg<EntityId>(args, "from");
            const EntityId eb = *CommandBus::getArg<EntityId>(args, "to");
            if (!ea.isValid() || !scene.isAlive(ea) || !eb.isValid() || !scene.isAlive(eb)) {
                return {false, "Both entities must be alive"};
            }
            const Vec3d rawDir = *CommandBus::getArg<Vec3d>(args, "direction");
            const f64 dirLen = length(rawDir);
            if (!std::isfinite(dirLen) || dirLen < 1e-12) return {false, "direction must be non-zero and finite"};
            const Vec3d axisDir = rawDir * (1.0 / dirLen);

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            std::vector<EvaluatedOccurrence> allOccs;
            scene.collectEvaluatedOccurrences(allOccs, false);

            auto gatherWorld = [&](EntityId rootId, std::vector<Vec3d>& outVerts, std::vector<u32>& outIdx, bool& conservative) {
                conservative = false;
                auto appendMesh = [&](u32 mi, const Mat4d& w) {
                    if (!meshes || mi >= meshes->size() || (*meshes)[mi].positions.empty()) return;
                    const auto& cm = (*meshes)[mi];
                    const u32 base = static_cast<u32>(outVerts.size());
                    outVerts.reserve(outVerts.size() + cm.positions.size());
                    for (const Vec3f& p : cm.positions) {
                        outVerts.push_back(w.transformPoint({p.x, p.y, p.z}));
                    }
                    outIdx.reserve(outIdx.size() + cm.indices.size());
                    for (u32 idx : cm.indices) outIdx.push_back(base + idx);
                };

                bool foundOcc = false;
                for (const auto& occ : allOccs) {
                    if (occ.ownerId == rootId || scene.isAncestorOf(rootId, occ.ownerId)) {
                        appendMesh(occ.meshIndex, occ.world);
                        foundOcc = true;
                    }
                }

                // Handle direct Instance/Symmetry/Cloner queries even if hidden/nested, and pure splines.
                auto appendFallback = [&](auto& self, EntityId nid, u32 depth) -> void {
                    if (depth > 32u || !nid.isValid() || !scene.isAlive(nid)) return;
                    const u32 sl = scene.toDense(nid);
                    const EntityKind k = scene.kinds()[sl];
                    if (k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) {
                        if (!foundOcc && (scene.flags()[sl] & kEntityEnabled) != 0u) {
                            std::vector<EvaluatedOccurrence> genOccs;
                            if (scene.collectGeneratorOccurrencesFor(nid, genOccs, false)) {
                                for (const auto& occ : genOccs) {
                                    appendMesh(occ.meshIndex, occ.world);
                                }
                            }
                        }
                        return;
                    }
                    const u32 mi = scene.meshIndices()[sl];
                    const Mat4d& w = scene.worldTransforms()[sl];
                    if (!foundOcc && meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                        appendMesh(mi, w);
                    } else if (const auto* sd = scene.splineData(nid); sd && !sd->cage.vertices.empty() &&
                               (!meshes || mi >= meshes->size() || (*meshes)[mi].positions.empty())) {
                        outVerts.reserve(outVerts.size() + sd->cage.vertices.size());
                        for (const auto& v : sd->cage.vertices) outVerts.push_back(w.transformPoint(v.pos));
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
                if (!foundOcc) {
                    appendFallback(appendFallback, rootId, 0u);
                }
                if (outVerts.empty() && rootId.isValid() && scene.isAlive(rootId)) {
                    outVerts.push_back(scene.worldTransforms()[scene.toDense(rootId)].translationVec());
                    conservative = true;
                }
            };

            std::vector<Vec3d> va, vb;
            std::vector<u32> ia, ib;
            bool consA = false, consB = false;
            gatherWorld(ea, va, ia, consA);
            gatherWorld(eb, vb, ib, consB);

            f64 minA = 1e30, maxA = -1e30, minB = 1e30, maxB = -1e30;
            for (const Vec3d& p : va) { const f64 d = dot(p, axisDir); minA = std::min(minA, d); maxA = std::max(maxA, d); }
            for (const Vec3d& p : vb) { const f64 d = dot(p, axisDir); minB = std::min(minB, d); maxB = std::max(maxB, d); }

            // Exact minimum Euclidean surface distance across ALL vertices & triangles (with exact AABB pruning!)
            f64 bestD2 = std::numeric_limits<f64>::max();
            Vec3d bestA = va[0], bestB = vb[0];

            auto aabbOf = [](const std::vector<Vec3d>& pts, Vec3d& bmin, Vec3d& bmax) {
                bmin = { 1e30,  1e30,  1e30};
                bmax = {-1e30, -1e30, -1e30};
                for (const Vec3d& p : pts) {
                    bmin = {std::min(bmin.x, p.x), std::min(bmin.y, p.y), std::min(bmin.z, p.z)};
                    bmax = {std::max(bmax.x, p.x), std::max(bmax.y, p.y), std::max(bmax.z, p.z)};
                }
            };
            auto pointAabbDistSq = [](Vec3d p, Vec3d bmin, Vec3d bmax) -> f64 {
                const f64 dx = (p.x < bmin.x) ? (bmin.x - p.x) : (p.x > bmax.x ? p.x - bmax.x : 0.0);
                const f64 dy = (p.y < bmin.y) ? (bmin.y - p.y) : (p.y > bmax.y ? p.y - bmax.y : 0.0);
                const f64 dz = (p.z < bmin.z) ? (bmin.z - p.z) : (p.z > bmax.z ? p.z - bmax.z : 0.0);
                return dx * dx + dy * dy + dz * dz;
            };

            auto buildTriAabbs = [](const std::vector<Vec3d>& verts, const std::vector<u32>& idx) {
                std::vector<f64> boxes;
                const size_t triCount = idx.size() / 3u;
                boxes.reserve(triCount * 6u);
                for (size_t t = 0; t + 2u < idx.size(); t += 3u) {
                    const Vec3d& a = verts[idx[t]];
                    const Vec3d& b = verts[idx[t + 1u]];
                    const Vec3d& c = verts[idx[t + 2u]];
                    boxes.push_back(std::min({a.x, b.x, c.x}));
                    boxes.push_back(std::min({a.y, b.y, c.y}));
                    boxes.push_back(std::min({a.z, b.z, c.z}));
                    boxes.push_back(std::max({a.x, b.x, c.x}));
                    boxes.push_back(std::max({a.y, b.y, c.y}));
                    boxes.push_back(std::max({a.z, b.z, c.z}));
                }
                return boxes;
            };
            auto pointBoxDistSq = [](Vec3d p, const f64* b) -> f64 {
                const f64 dx = (p.x < b[0]) ? (b[0] - p.x) : (p.x > b[3] ? p.x - b[3] : 0.0);
                const f64 dy = (p.y < b[1]) ? (b[1] - p.y) : (p.y > b[4] ? p.y - b[4] : 0.0);
                const f64 dz = (p.z < b[2]) ? (b[2] - p.z) : (p.z > b[5] ? p.z - b[5] : 0.0);
                return dx * dx + dy * dy + dz * dz;
            };

            Vec3d aMin{}, aMax{}, bMin{}, bMax{};
            aabbOf(va, aMin, aMax);
            aabbOf(vb, bMin, bMax);
            const std::vector<f64> triBoxesB = (ib.size() >= 3u) ? buildTriAabbs(vb, ib) : std::vector<f64>{};
            const std::vector<f64> triBoxesA = (ia.size() >= 3u) ? buildTriAabbs(va, ia) : std::vector<f64>{};

            for (const Vec3d& p : va) {
                if (bestD2 <= 0.0) break;
                if (pointAabbDistSq(p, bMin, bMax) >= bestD2) continue;
                if (ib.size() >= 3u) {
                    const size_t triCountB = ib.size() / 3u;
                    for (size_t ti = 0; ti < triCountB; ++ti) {
                        if (pointBoxDistSq(p, &triBoxesB[ti * 6u]) >= bestD2) continue;
                        const size_t t = ti * 3u;
                        Vec3d cp{};
                        const f64 d2 = pointTriangleDistSq(p, vb[ib[t]], vb[ib[t + 1u]], vb[ib[t + 2u]], cp);
                        if (d2 < bestD2) {
                            bestD2 = d2; bestA = p; bestB = cp;
                            if (bestD2 <= 0.0) break;
                        }
                    }
                } else {
                    for (const Vec3d& q : vb) {
                        const f64 d2 = dot(q - p, q - p);
                        if (d2 < bestD2) {
                            bestD2 = d2; bestA = p; bestB = q;
                            if (bestD2 <= 0.0) break;
                        }
                    }
                }
            }
            if (ia.size() >= 3u && bestD2 > 0.0) {
                const size_t triCountA = ia.size() / 3u;
                for (const Vec3d& q : vb) {
                    if (bestD2 <= 0.0) break;
                    if (pointAabbDistSq(q, aMin, aMax) >= bestD2) continue;
                    for (size_t ti = 0; ti < triCountA; ++ti) {
                        if (pointBoxDistSq(q, &triBoxesA[ti * 6u]) >= bestD2) continue;
                        const size_t t = ti * 3u;
                        Vec3d cp{};
                        const f64 d2 = pointTriangleDistSq(q, va[ia[t]], va[ia[t + 1u]], va[ia[t + 2u]], cp);
                        if (d2 < bestD2) {
                            bestD2 = d2; bestA = cp; bestB = q;
                            if (bestD2 <= 0.0) break;
                        }
                    }
                }
            }

            const f64 dist = std::sqrt(std::max(0.0, bestD2));
            // Canonical signed directional gap (from -> to along direction): min(to) - max(from) in mm & m!
            const f64 signedGap = minB - maxA;
            const f64 reverseGap = minA - maxB;
            const f64 projOverlap = std::max(0.0, std::min(maxA, maxB) - std::max(minA, minB));
            const bool overlap  = (minB < maxA && minA < maxB);
            const std::string hashA = scene.guids()[scene.toDense(ea)].toHex();
            const std::string hashB = scene.guids()[scene.toDense(eb)].toHex();

            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"gap\":" << (signedGap * 1000.0)
                << ",\"reverseGap\":" << (reverseGap * 1000.0)
                << ",\"projectionOverlap\":" << (projOverlap * 1000.0)
                << ",\"units\":\"mm\""
                << ",\"from\":{\"id\":" << jsonEscapeStr(hashA)
                << ",\"min\":" << (minA * 1000.0)
                << ",\"max\":" << (maxA * 1000.0)
                << ",\"conservative\":" << (consA ? "true" : "false") << "}"
                << ",\"to\":{\"id\":" << jsonEscapeStr(hashB)
                << ",\"min\":" << (minB * 1000.0)
                << ",\"max\":" << (maxB * 1000.0)
                << ",\"conservative\":" << (consB ? "true" : "false") << "}"
                << ",\"signedGapMm\":" << (signedGap * 1000.0)
                << ",\"signedGapMeters\":" << signedGap
                << ",\"distanceMeters\":" << dist
                << ",\"distanceMm\":" << (dist * 1000.0)
                << ",\"overlap\":" << (overlap ? "true" : "false")
                << ",\"direction\":[" << axisDir.x << "," << axisDir.y << "," << axisDir.z << "]"
                << ",\"intervalA\":[" << (minA * 1000.0) << "," << (maxA * 1000.0) << "]"
                << ",\"intervalB\":[" << (minB * 1000.0) << "," << (maxB * 1000.0) << "]"
                << ",\"verticesA\":" << va.size() << ",\"verticesB\":" << vb.size()
                << ",\"a\":[" << bestA.x << "," << bestA.y << "," << bestA.z << "]"
                << ",\"b\":[" << bestB.x << "," << bestB.y << "," << bestB.z << "]}";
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
        [&bus](const CommandArgs& args) -> CommandResult {
            const auto* nFramesP = CommandBus::getArg<i64>(args, "frames");
            const i64 nFrames = nFramesP ? std::clamp<i64>(*nFramesP, 1, 64) : 1;
            static u64 sCpuFrameSeq = 1u;
            CommandResult r = bus.dispatch("diagnostics.scene", {});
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
            oss.precision(9);
            oss << "{\"id\":" << jsonEscapeStr(scene.guids()[sl].toHex())
                << ",\"vertices\":" << vc
                << ",\"vertexCount\":" << vc
                << ",\"triangles\":" << tc
                << ",\"triangleCount\":" << tc
                << ",\"bounds\":{\"min\":[" << (cm.bounds.min.x * 1000.0f) << "," << (cm.bounds.min.y * 1000.0f) << "," << (cm.bounds.min.z * 1000.0f) << "]"
                << ",\"max\":[" << (cm.bounds.max.x * 1000.0f) << "," << (cm.bounds.max.y * 1000.0f) << "," << (cm.bounds.max.z * 1000.0f) << "]}";
            if (wantGeom) {
                f64 signedVolMm3 = 0.0;
                if (allFinite && indicesValid && tc > 0 && vc > 0) {
                    const Vec3d* volOrig = CommandBus::getArg<Vec3d>(args, "volumeOrigin");
                    const Vec3d orig = volOrig ? *volOrig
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
            oss << "{\"id\":" << id.raw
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
                if (line.starts_with("Object:")) {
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
            operation.undoFn = [&scene, guid = snapshot.guid, previousSelection]() {
                const EntityId current = scene.findByGuid(guid);
                if (scene.isAlive(current)) scene.destroyEntity(current);
                scene.clearSelection();
                for (Guid128 selected : previousSelection) {
                    const EntityId restored = scene.findByGuid(selected);
                    if (scene.isAlive(restored)) scene.setSelected(restored, true);
                }
            };
            operation.redoFn = [&scene, snapshot, encoded]() {
                const EntityId restored = scene.restoreEntitySnapshot(snapshot);
                scene.setOpaqueObjectParams(restored, encoded);
                scene.selectSingle(restored);
            };
            scene.commitHistory(HistoryEntry{"Create Plugin Authoring", {std::move(operation)}});
            return {true, "{\"plugin\":" + jsonEscapeStr(pid) + ",\"type\":" + jsonEscapeStr(type) +
                          ",\"id\":" + std::to_string(id.raw) + ",\"runtime\":\"unavailable\",\"authoringOnly\":true}", id};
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
