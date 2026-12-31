#include "editor/command_service.hpp"
#include "frame_ai_internal.hpp"
#include "core/text_encoding.hpp"
#include "editor/inspection.hpp"
#include "editor/pixel_plan.hpp"
#include "editor/render_diagnostics.hpp"
#include "editor/replica_graph.hpp"
#include "editor/selection.hpp"
#include "editor/view_state.hpp"
#include "geometry/belt_routing.hpp"
#include "geometry/clearance_kernel.hpp"
#include "geometry/patch_mask.hpp"
#include "geometry/stock_audit.hpp"
#include "geometry/mesh_incidence.hpp"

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
    auto next = camera;
    next.setViewKind(ViewKind::Perspective);
    if (!next.fromHashCameraArray(values, 0.001, nullptr, nullptr, nullptr, false))
        return {false, "Camera outside projection range", {}, "INVALID_ARGUMENT"};
    camera = next;
    if (mainView) {
        scene.setSavedActiveViewIndex(count >= 23 ? static_cast<u8>(values[21]) : 0u);
        if (count >= 23) scene.setSavedSingleView(values[22] != 0.0);
        for (u8 i = 0; i < 4; ++i)
            scene.setSavedViewShading(i, count == 27 ? shadingSavedCode(static_cast<u8>(values[23 + i]))
                                                      : (i == 0 ? 2u : 4u));
        scene.setSavedShadingMode(scene.savedViewShading(scene.savedActiveViewIndex()));
        scene.setSavedHashCamera(values);
    }
    return {true, {}};
}

} // namespace frame::editor

namespace frame::editor::ai_detail {

void registerCoreDocumentation(CommandBus& bus, SceneStore& scene,
                               const std::shared_ptr<FrameAiSessionState>& state) {
    // =========================================================================
    // 11. Docs (7 canonical tools — exact Web schemas, UTF-16 range & CAS version!)
    // =========================================================================
    auto docVersionStr = [&scene]() -> std::string {
        return scene.documentation().versionToken();
    };
    auto readDoc = [&scene, docVersionStr](bool withBytes = false) -> CommandResult {
        const auto& doc = scene.documentation();
        auto data = reply::object(withBytes ? 4 : 3);
        reply::field(data, "version", docVersionStr());
        reply::field(data, "revision", doc.revision());
        reply::field(data, "text", doc.text());
        if (withBytes) reply::field(data, "bytes", doc.text().size());
        return CommandResult::data(std::move(data));
    };
    auto writeDoc = [&scene, state, readDoc](std::string text, bool created = false) -> CommandResult {
        if (!SceneDocStore::fits(text))
            return {false, "Documentation offset exceeds uint32", {}, "INVALID_ARGUMENT"};
        if (SceneDocStore::isWhitespaceOnly(text)) text.clear();
        auto& doc = scene.documentation();
        if (text != doc.text()) {
            doc.sealUndoBarrier();
            doc.setText(std::move(text), true);
            if (state && state->effects) {
                state->effects->emitPostEffect(HostEffectKind::DocsPopupNotify, reply::record({
                    {"version", doc.versionToken()},
                    {"revision", doc.revision()},
                    {"text", doc.text()},
                    {"deleted", doc.text().empty()}
                }));
            }
        }
        return readDoc(created);
    };
    auto staleDoc = [docVersionStr](const CommandArgs& args) {
        return *CommandBus::getArg<std::string>(args, "version") != docVersionStr();
    };
    const CommandResult docConflict{false, "Documentation changed; read current version before editing", {}, "CONFLICT"};

    bus.registerCommand(
        {"docs.create", "Create Scene Documentation text at expected concurrency version",
         {{"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&scene, staleDoc, docConflict, writeDoc](const CommandArgs& args) -> CommandResult {
            if (staleDoc(args)) return docConflict;
            if (!scene.documentation().text().empty()) return {false, "Documentation already exists"};
            return writeDoc(*CommandBus::getArg<std::string>(args, "text"), true);
        });

    bus.registerCommand(
        {"docs.delete", "Clear Scene Documentation text at expected concurrency version (with Undo)",
         {{"version", ArgType::String, true}}},
        [staleDoc, docConflict, writeDoc](const CommandArgs& args) -> CommandResult {
            if (staleDoc(args)) return docConflict;
            return writeDoc({});
        });

    bus.registerCommand(
        {"docs.get", "Read current Scene Documentation text and concurrency version", {}},
        [readDoc](const CommandArgs&) { return readDoc(); });

    bus.registerCommand(
        {"docs.inspect", "Inspect Scene Documentation metadata (version, UTF-16 length, undo/redo depth, references, cap)", {}},
        [&scene, state, docVersionStr](const CommandArgs&) -> CommandResult {
            const auto& d = scene.documentation();
            const size_t u16Len = SceneDocStore::utf16CodeUnitCount(d.text());
            const bool exists = !SceneDocStore::isWhitespaceOnly(d.text());
            const std::string_view text = d.text();
            const auto refs = doc::references(text);
            auto data = reply::object(11);
            reply::field(data, "version", docVersionStr());
            reply::field(data, "revision", d.revision());
            reply::field(data, "present", !text.empty());
            reply::field(data, "exists", exists);
            reply::field(data, "length", u16Len);
            reply::field(data, "bytes", text.size());
            reply::field(data, "utf16Units", u16Len);
            reply::field(data, "maxUtf16Units", SceneDocStore::kMaxUtf16CodeUnits);
            reply::field(data, "undoDepth", d.undoDepth());
            reply::field(data, "redoDepth", d.redoDepth());
            auto& references = reply::field(data, "references", reply::array(refs.size()));
            for (const auto& ref : refs) {
                auto& row = reply::item(references, reply::object(3));
                reply::field(row, "line", ref.line);
                reply::field(row, "hash", text.substr(ref.start, ref.end - ref.start));
                const size_t owners = !ref.id ? 0u
                    : (state && state->hostAmbiguousGuids.contains(*ref.id)) ? 2u
                    : (scene.isAlive(scene.findByGuid(*ref.id)) ? 1u : 0u);
                reply::field(row, "status", doc::referenceStatus(ref.id.has_value(), owners));
            }
            return CommandResult::data(std::move(data));
        });

    bus.registerCommand(
        {"docs.replace", "Replace an exact UTF-16 text range [start, end) with expected text and CAS version checks (BUG-P002)",
         {{"start", ArgType::Int, true}, {"end", ArgType::Int, true}, {"expected", ArgType::String, true},
          {"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&scene, staleDoc, docConflict, writeDoc](const CommandArgs& args) -> CommandResult {
            if (staleDoc(args)) return docConflict;
            const i64 start = *CommandBus::getArg<i64>(args, "start");
            const i64 end = *CommandBus::getArg<i64>(args, "end");
            const auto& expected = *CommandBus::getArg<std::string>(args, "expected");
            const auto& added = *CommandBus::getArg<std::string>(args, "text");
            auto cur = hash::utf16Units(scene.documentation().text());
            const auto status = start < 0 || end < start || end > doc::limit || static_cast<u64>(expected.size()) > 3ull * doc::limit
                ? doc::Edit::Conflict
                : doc::replacement(cur, static_cast<u32>(start), static_cast<u32>(end),
                                   hash::utf16Units(expected), SceneDocStore::utf16CodeUnitCount(added));
            if (status == doc::Edit::TooLong)
                return {false, "Documentation offset exceeds uint32", {}, "INVALID_ARGUMENT"};
            if (status == doc::Edit::Split)
                return {false, "Replacement splits a Unicode surrogate pair", {}, "INVALID_ARGUMENT"};
            if (status != doc::Edit::Ok)
                return {false, "Documentation replacement precondition failed", {}, "CONFLICT"};
            const auto units = hash::utf16Units(added);
            cur.erase(cur.begin() + start, cur.begin() + end);
            cur.insert(cur.begin() + start, units.begin(), units.end());
            std::string updated = hash::fromUtf16(cur);
            return writeDoc(std::move(updated));
        });

    bus.registerCommand(
        {"docs.search", "Search literal text in Scene Documentation",
         {{"query", ArgType::String, true}}},
        [&scene, docVersionStr](const CommandArgs& args) -> CommandResult {
            const std::string& q = *CommandBus::getArg<std::string>(args, "query");
            if (q.empty()) return {false, "Search query must not be empty"};
            auto query = hash::utf16Units(q);
            auto matches = doc::search(hash::utf16Units(scene.documentation().text()), query);
            auto data = reply::object(3);
            reply::field(data, "version", docVersionStr());
            reply::field(data, "matches", reply::array());
            reply::field(data, "truncated", false);
            auto result = CommandResult::data(std::move(data));
            result.value->bind(result.value->root, "matches", std::move(matches),
                [width = query.size()](u32 at, FrameValue& row) {
                    row.kind = FrameValue::Kind::Object;
                    row.objectVal.clear();
                    reply::field(row, "start", at);
                    reply::field(row, "end", at + width);
                });
            return result;
        });

    bus.registerCommand(
        {"docs.update", "Replace current Scene Documentation text only at expected concurrency version",
         {{"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [staleDoc, docConflict, writeDoc](const CommandArgs& args) -> CommandResult {
            if (staleDoc(args)) return docConflict;
            return writeDoc(*CommandBus::getArg<std::string>(args, "text"));
        });
}

void registerCorePluginsReadOnly(CommandBus& bus, const std::shared_ptr<FrameAiSessionState>& state) {
    bus.registerCommand(
        {"plugins.list", "List discovered and registered Frame plugins", {}},
        [state](const CommandArgs&) -> CommandResult {
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::PluginRuntimeOp,
                    reply::record({{"op", "list"}}));
            }
            return CommandResult::data(state->plugins->listValue(false));
        });

    bus.registerCommand(
        {"plugins.describe", "Describe a plugin manifest, commands, objects, and tags by plugin id",
         {{"plugin", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "plugin");
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::PluginRuntimeOp,
                    reply::record({{"op", "describe"}, {"plugin", pid}}));
            }
            if (!state->plugins->find(pid)) return {false, "Plugin not found: " + pid};
            return CommandResult::data(state->plugins->describeValue(pid));
        });
}

void registerViewAndDiagnostics(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();

    // =========================================================================
    // 9. View & Render (12 canonical tools — exact Web schemas; GPU overrides in main.cpp)
    // =========================================================================
    bus.registerCommand(
        {"view.pick", "Read the navigation surface under a viewport point",
         {{"x", ArgType::Double, true}, {"y", ArgType::Double, true}}},
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const f64 x = readDouble(args, "x", 0.0);
            const f64 y = readDouble(args, "y", 0.0);
            if (!std::isfinite(x) || !std::isfinite(y)) return {false, "x and y must be finite"};
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 rSlot = fx->nextRequestSlot();
                if (const auto* rep = fx->replyFor(rSlot)) {
                    if (!rep->ok) {
                        return {false, rep->errorMessage.empty() ? "Viewport pick failed" : rep->errorMessage,
                                {}, staticErrorCode(rep->errorCode)};
                    }
                    EntityId hitId = EntityId::invalid();
                    if (const auto* idF = rep->data.findKey("id"); idF && idF->kind == FrameValue::Kind::String) {
                        if (auto g = Guid128::fromHex(idF->strVal)) hitId = scene.findByGuid(*g);
                    }
                    return CommandResult::data(rep->data, hitId);
                }
                fx->queueRequest(rSlot, HostEffectKind::GpuRayPick, reply::record({
                    {"op", "viewPick"}, {"x", x}, {"y", y}, {"view", state->activeViewIndex}
                }));
                return CommandResult::suspendForHostEffects();
            }
            const ScreenPickResult pick = pickSceneAtScreenPx(scene, meshes, *state, x, y, SplinePick::Navigation);
            if (!pick.hit || !pick.ownerId.isValid() || !scene.isAlive(pick.ownerId)) {
                return CommandResult::data(reply::record({{"hit", false}, {"point", nullptr},
                    {"entity", nullptr}, {"id", nullptr}}));
            }
            return CommandResult::data(reply::record({{"hit", true}, {"entity", pick.ownerId.raw},
                {"id", scene.guids()[scene.toDense(pick.ownerId)].toHex()},
                {"point", reply::xyz(pick.worldPos * 1000.0)}}), pick.ownerId);
        });

    bus.registerCommand(
        {"view.project", "Project a world point (or local point on an object) to CSS screen coordinates in the active view.",
         {{"point", ArgType::Vec3d, true}, {"id", ArgType::EntityId, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::ViewWindowOp, "viewProject", args);
            }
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
                refreshTransforms(scene, *state);
                packedWorld = scene.worldFrames()[scene.toDense(*id)].packedMm();
                world12 = packedWorld.data();
            }
            const auto [cam, vw, vh] = activePane(*state);
            const ProjectedPoint proj = cam.projectWorldMmToScreen(world12, pMm, vw, vh, false);
            if (!std::isfinite(proj.worldMm.x) || !std::isfinite(proj.worldMm.y) || !std::isfinite(proj.worldMm.z)) {
                return {false, "Projected point is not finite"};
            }
            const bool visible = proj.visible && std::isfinite(proj.screen.x) && std::isfinite(proj.screen.y);
            return CommandResult::data(reply::record({{"point", reply::xyz(proj.worldMm)},
                {"screen", visible ? reply::numbers(proj.screen.x, proj.screen.y) : FrameValue{}},
                {"visible", visible}, {"viewport", reply::numbers(vw, vh)}}));
        });

    auto hostView = [state]() -> const HostViewRuntime* {
        return (state && state->viewport.view && state->viewport.view->activeViewIndex)
            ? state->viewport.view.get() : nullptr;
    };
    auto hostRender = [state]() -> const HostRenderRuntime* {
        return (state && state->viewport.render && state->viewport.render->start)
            ? state->viewport.render.get() : nullptr;
    };
    auto parsePixelPoints = [](const CommandArgs& args, std::vector<std::array<f64, 2>>& outPts) -> bool {
        outPts.clear();
        const ValueArgument input{args, "points"};
        if (!input || input.value().kind != FrameValue::Kind::Array) return false;
        const auto& pts = input.value().arrayVal;
        outPts.reserve(pts.size());
        for (const auto& pt : pts) {
            if (pt.kind != FrameValue::Kind::Array || pt.arrayVal.size() != 2u) return false;
            if (!pt.arrayVal[0].isNumber() || !pt.arrayVal[1].isNumber()) return false;
            outPts.push_back({pt.arrayVal[0].asNumber(), pt.arrayVal[1].asNumber()});
        }
        return true;
    };
    auto buildPixelReply = [](const HostPixelSampleResult& res, bool rendered, bool linear) -> CommandResult {
        if (!res.ok) {
            return {false, res.error.empty() ? "Pixel readback failed" : res.error, {}, res.errorCode};
        }
        const auto summary = diag::summarizePixelProbe(res.rgba, rendered, linear);
        auto result = CommandResult::fields({{rendered ? "sampled" : "available", true},
            {"width", res.width}, {"height", res.height},
            {"pixels", reply::array()}, {"colors", reply::array()}});
        auto& data = *result.value;
        if (linear) reply::field(data.root, "samples", res.samples);
        if (rendered) reply::field(data.root, "meanLuma", summary.meanLuma);
        else reply::field(data.root, "nonBackgroundPixels", summary.nonBackgroundPixels);
        auto xs = std::make_shared<std::vector<u32>>(res.xs);
        auto ys = std::make_shared<std::vector<u32>>(res.ys);
        auto rgba = std::make_shared<std::vector<std::array<f64, 4>>>(res.rgba);
        data.view("pixels", rgba->size(), [xs, ys, rgba](size_t i, auto& row) {
            row = reply::record({{"x", (*xs)[i]}, {"y", (*ys)[i]}, {"rgba", reply::list((*rgba)[i])}});
        });
        data.view("colors", rgba->size(), [rgba](size_t i, auto& row) {
            row = reply::list((*rgba)[i]);
        });
        return result;
    };

    bus.registerCommand(
        {"view.set", "Configure active viewport, single/quad, camera, shading, selection mode, or framing",
         {{"index", ArgType::Int, false}, {"single", ArgType::Bool, false}, {"camera", ArgType::Any, false},
          {"shading", ArgType::String, false}, {"mode", ArgType::String, false}, {"coordinates", ArgType::String, false},
          {"snap", ArgType::Bool, false}, {"quantize", ArgType::Bool, false}, {"pivot", ArgType::Bool, false},
          {"uv", ArgType::Bool, false}, {"focus", ArgType::String, false}, {"focusSelection", ArgType::Bool, false}}},
        [&scene, meshes, state, hostView](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::ViewWindowOp, "viewSet", args);
            }
            const auto* hv = hostView();
            std::vector<u32> openDetached;
            if (hv && hv->openDetachedIndices) {
                openDetached = hv->openDetachedIndices();
            } else {
                for (const auto& e : state->windowRegistry.entries()) {
                    if (e.detached) openDetached.push_back(e.index);
                }
            }

            // Build atomic ViewSetRequest and validate all inputs BEFORE mutating viewport state.
            view::ViewSetRequest req{};
            req.allowLegacyShadingAliases = true;
            if (const auto* idxP = CommandBus::getArg<i64>(args, "index")) {
                req.presentMask |= view::kViewHasIndex;
                req.index = *idxP;
            }
            if (const auto* sg = CommandBus::getArg<bool>(args, "single")) {
                req.presentMask |= view::kViewHasSingle;
                req.single = *sg;
            }
            const auto* camVec = CommandBus::getArg<std::vector<f64>>(args, "camera");
            if (args.contains("camera")) {
                req.presentMask |= view::kViewHasCamera;
                if (camVec) req.camera = *camVec;
            }
            if (const auto* s = CommandBus::getArg<std::string>(args, "shading")) {
                req.presentMask |= view::kViewHasShading;
                req.shading = *s;
            }
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                req.presentMask |= view::kViewHasMode;
                req.mode = *m;
            }
            if (const auto* c = CommandBus::getArg<std::string>(args, "coordinates"); c && !c->empty()) {
                req.presentMask |= view::kViewHasCoordinates;
                req.coordinates = *c;
            }
            if (const auto* sn = CommandBus::getArg<bool>(args, "snap")) {
                req.presentMask |= view::kViewHasSnap;
                req.snap = *sn;
            }
            if (const auto* qn = CommandBus::getArg<bool>(args, "quantize")) {
                req.presentMask |= view::kViewHasQuantize;
                req.quantize = *qn;
            }
            if (const auto* pv = CommandBus::getArg<bool>(args, "pivot")) {
                req.presentMask |= view::kViewHasPivot;
                req.pivot = *pv;
            }
            if (const auto* uv = CommandBus::getArg<bool>(args, "uv")) {
                req.presentMask |= view::kViewHasUv;
                req.uv = *uv;
            }
            if (const auto* foc = CommandBus::getArg<std::string>(args, "focus"); foc && !foc->empty()) {
                req.presentMask |= view::kViewHasFocus;
                req.focus = *foc;
            }
            if (const auto* fs = CommandBus::getArg<bool>(args, "focusSelection"); fs && *fs) {
                req.presentMask |= view::kViewHasFocusSelection;
                req.focusSelection = true;
            }

            view::ViewSetContext ctx{};
            ctx.currentIndex            = hv ? hv->activeViewIndex() : state->activeViewIndex;
            ctx.currentDetached         = hv && hv->isActiveDetached ? hv->isActiveDetached()
                : (std::find(openDetached.begin(), openDetached.end(), state->activeViewIndex) != openDetached.end());
            ctx.mainNavOwnedByAnimation = scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera());
            ctx.currentSnap             = hv && hv->isSnapEnabled ? hv->isSnapEnabled() : state->snapEnabled;
            ctx.currentQuantize         = hv && hv->isQuantizeEnabled ? hv->isQuantizeEnabled() : state->quantizeEnabled;
            ctx.currentPivot            = hv && hv->isPivotEdit ? hv->isPivotEdit() : state->pivotEdit;
            ctx.currentUv               = hv && hv->isUvProjection ? hv->isUvProjection() : state->uvProjection;
            ctx.openDetachedIndices     = openDetached;

            view::ViewSetPlan plan{};
            std::string planErr;
            const auto planSt = view::planViewSet(req, ctx, plan, planErr);
            if (planSt != view::ViewStatus::Ok) {
                return {false, planErr, {}, planSt == view::ViewStatus::Busy ? "BUSY" : "INVALID_ARGUMENT"};
            }

            EntityId focusTarget = EntityId::invalid();
            if (plan.applyMask & view::kViewHasFocus) {
                if (auto g = Guid128::fromHex(req.focus)) focusTarget = scene.findByGuid(*g);
                if (!focusTarget.isValid()) {
                    std::string fStr(req.focus);
                    char* ep = nullptr;
                    const unsigned long raw = std::strtoul(fStr.c_str(), &ep, 10);
                    if (ep && ep != fStr.c_str() && *ep == '\0' && scene.isAlive(EntityId{static_cast<u32>(raw)})) {
                        focusTarget = EntityId{static_cast<u32>(raw)};
                    }
                }
                if (!focusTarget.isValid()) {
                    for (u32 i = 0; i < scene.count(); ++i) {
                        if (scene.names()[i] == req.focus) { focusTarget = scene.entityIds()[i]; break; }
                    }
                }
                if (!focusTarget.isValid()) {
                    return {false, "Unknown focus target: " + std::string(req.focus), {}, "NOT_FOUND"};
                }
            }

            // Host-backed GUI viewport path (replaces shadowed main.cpp view.set override)
            if (hv) {
                if (plan.applyMask & view::kViewHasCamera) {
                    bool applyMain = true;
                    const std::optional<u32> reqIdxOpt = (plan.applyMask & view::kViewHasIndex)
                        ? std::optional<u32>(plan.targetIndex) : std::nullopt;
                    ViewportCamera* camDst = hv->perspectiveForCameraApply ? hv->perspectiveForCameraApply(reqIdxOpt, applyMain) : nullptr;
                    if (!camDst) return {false, "Active camera unavailable"};
                    const auto applied = applyViewCamera(scene, args, *camDst, applyMain);
                    if (!applied.ok) return applied;
                    if (hv->onCameraApplied) hv->onCameraApplied(applyMain);
                }
                if ((plan.applyMask & view::kViewHasIndex) && hv->setActiveViewIndex) {
                    hv->setActiveViewIndex(plan.targetIndex);
                }
                if ((plan.applyMask & view::kViewHasSingle) && hv->setSingleView) {
                    hv->setSingleView(plan.single);
                }
                if (plan.applyMask & view::kViewHasShading) {
                    if (hv->setActiveSavedShading) hv->setActiveSavedShading(plan.shadingSaved);
                } else if (hv->activeSavedShading) {
                    scene.setSavedShadingMode(hv->activeSavedShading());
                }
                if (plan.applyMask & view::kViewHasMode) {
                    applyLiveModeSwitch(scene, meshes, state, static_cast<comp_sel::Mode>(plan.modeCode));
                }
                if ((plan.applyMask & view::kViewHasCoordinates) && hv->setCoordinates) {
                    hv->setCoordinates(plan.coordsCode == 1u);
                }
                if ((plan.applyMask & (view::kViewHasSnap | view::kViewHasQuantize | view::kViewHasPivot | view::kViewHasUv)) &&
                    hv->setTransformFlags) {
                    hv->setTransformFlags(plan.finalSnap, plan.finalQuantize, plan.finalPivot);
                }
                if ((plan.applyMask & view::kViewHasUv) && hv->setUvProjection) {
                    hv->setUvProjection(plan.finalUv);
                }
                ViewportCamera* targetCam = hv->activeTargetCamera ? hv->activeTargetCamera() : nullptr;
                if (targetCam) {
                    if (plan.applyMask & view::kViewHasFocus) {
                        refreshTransforms(scene, *state);
                        Aabb3f box{};
                        const u32 sl = scene.toDense(focusTarget);
                        const Mat4d wm = scene.placedEntityWorld(focusTarget, scene.worldTransforms()[sl]);
                        const u32 mi = scene.meshIndices()[sl];
                        if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                            for (const Vec3f& pt : (*meshes)[mi].positions) {
                                box.expand(wm.transformPoint({pt.x, pt.y, pt.z}).toFloat());
                            }
                        } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(mi, meta) &&
                                   meta.localBounds.min.x <= meta.localBounds.max.x) {
                            for (int ix = 0; ix < 2; ++ix)
                                for (int iy = 0; iy < 2; ++iy)
                                    for (int iz = 0; iz < 2; ++iz)
                                        box.expand(wm.transformPoint({
                                            ix ? meta.localBounds.max.x : meta.localBounds.min.x,
                                            iy ? meta.localBounds.max.y : meta.localBounds.min.y,
                                            iz ? meta.localBounds.max.z : meta.localBounds.min.z}).toFloat());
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
                        if (box.min.x <= box.max.x) {
                            const Vec3f c = box.center();
                            targetCam->frameBounds({c.x, c.y, c.z}, std::max<f64>(box.radius() * 1.45, 0.05));
                        }
                    } else if ((plan.applyMask & view::kViewHasFocusSelection) && hv->frameSelectionOrScene) {
                        hv->frameSelectionOrScene();
                    }
                    u32 vpW = 1440u, vpH = 860u;
                    if (hv->activeViewportSize) hv->activeViewportSize(vpW, vpH);
                    targetCam->updateMatrices(static_cast<f32>(std::max(vpW, 1u)) / static_cast<f32>(std::max(vpH, 1u)), scene.gpuOrigin());
                }
                const u8 activeShadeCode = hv->activeSavedShading ? hv->activeSavedShading() : scene.savedShadingMode();
                const u32 reportedIdx = hv->activeViewIndex();
                const bool reportedSingle = hv->isSingleView ? hv->isSingleView() : scene.savedSingleView();
                auto record = hash::cameraRecord(scene, state->perspective());
                if (hv->activeDetachedCameraRecord) {
                    u8 dPane = 0u;
                    bool dSingle = reportedSingle;
                    if (auto detRec = hv->activeDetachedCameraRecord(dPane, dSingle)) {
                        const size_t n = std::min<size_t>(detRec->size(), record.data.size());
                        for (size_t i = 0u; i < n; ++i) record.data[i] = (*detRec)[i];
                        record.count = n;
                    }
                }
                const auto camArr = record.values();
                return CommandResult::fields({{"index", reportedIdx}, {"single", reportedSingle},
                    {"shading", shadingName(activeShadeCode)}, {"mode", getLiveSelectionMode(state)},
                    {"camera", reply::list(camArr)}});
            }

            // Headless / bridge viewport path (preserves C-47 / U3H-08 getActive/setActive host sync)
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
            std::optional<u32> newIndex = (plan.applyMask & view::kViewHasIndex)
                ? std::optional<u32>(plan.targetIndex) : std::nullopt;
            if (plan.applyMask & view::kViewHasCamera) {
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
            if (plan.applyMask & view::kViewHasSingle) {
                state->activeViewSingle = plan.single;
                scene.setSavedSingleView(plan.single);
            }
            if (plan.applyMask & view::kViewHasShading) {
                scene.setSavedViewShading(static_cast<u8>(state->activeViewIndex), plan.shadingSaved);
                state->viewShadings[state->activeViewIndex] = std::string(view::shadingToken(plan.shadingHash));
            } else if (newIndex) {
                const u8 viewCode = scene.savedViewShading(static_cast<u8>(state->activeViewIndex));
                scene.setSavedShadingMode(viewCode);
                state->viewShadings[state->activeViewIndex] = canonicalShadingName(viewCode);
            }
            if (plan.applyMask & view::kViewHasMode) {
                applyLiveModeSwitch(scene, meshes, state, static_cast<comp_sel::Mode>(plan.modeCode));
            }
            if (plan.applyMask & view::kViewHasCoordinates) {
                state->coordSpace = (plan.coordsCode == 1u) ? "object" : "world";
            }
            state->pivotEdit       = plan.finalPivot;
            state->quantizeEnabled = plan.finalQuantize;
            state->snapEnabled     = plan.finalSnap;
            state->uvProjection    = plan.finalUv;

            auto frameEntities = [&](const std::vector<EntityId>& targets) {
                if (targets.empty()) return;
                refreshTransforms(scene, *state);
                Aabb3f box{};
                auto expandEntity = [&](EntityId eid) {
                    if (!eid.isValid() || !scene.isAlive(eid)) return;
                    const u32 sl = scene.toDense(eid);
                    const Mat4d wm = scene.placedEntityWorld(eid, scene.worldTransforms()[sl]);
                    const u32 mi = scene.meshIndices()[sl];
                    if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                        for (const Vec3f& p : (*meshes)[mi].positions) {
                            box.expand(wm.transformPoint({p.x, p.y, p.z}).toFloat());
                        }
                    } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(mi, meta) &&
                               meta.localBounds.min.x <= meta.localBounds.max.x) {
                        for (int ix = 0; ix < 2; ++ix)
                            for (int iy = 0; iy < 2; ++iy)
                                for (int iz = 0; iz < 2; ++iz)
                                    box.expand(wm.transformPoint({
                                        ix ? meta.localBounds.max.x : meta.localBounds.min.x,
                                        iy ? meta.localBounds.max.y : meta.localBounds.min.y,
                                        iz ? meta.localBounds.max.z : meta.localBounds.min.z}).toFloat());
                    } else if (const auto* sd = scene.splineData(eid); sd && !sd->cage.vertices.empty()) {
                        for (const auto& sv : sd->cage.vertices) {
                            box.expand(wm.transformPoint(sv.pos).toFloat());
                        }
                    } else if (mi != kInvalidU32) {
                        const BoundingSphere4f sp = scene.localSpheres()[sl];
                        const Vec3f c = wm.transformPoint({sp.x, sp.y, sp.z}).toFloat();
                        const f32 r = std::max(sp.r, 0.05f);
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    }
                };
                for (EntityId root : targets) {
                    if (!root.isValid() || !scene.isAlive(root)) continue;
                    const EntityKind gk = scene.kinds()[scene.toDense(root)];
                    if (gk == EntityKind::Instance || gk == EntityKind::Symmetry || gk == EntityKind::Cloner) {
                        std::vector<EvaluatedOccurrence> occs;
                        if (scene.collectGeneratorOccurrencesFor(root, occs, true)) {
                            for (const auto& o : occs) {
                                HostMeshMeta meta{};
                                if (meshes && o.meshIndex < meshes->size() && !(*meshes)[o.meshIndex].positions.empty()) {
                                    for (const Vec3f& p : (*meshes)[o.meshIndex].positions)
                                        box.expand(o.world.transformPoint({p.x, p.y, p.z}).toFloat());
                                } else if (!meshes && scene.resolveMeshMeta(o.meshIndex, meta) &&
                                           meta.localBounds.min.x <= meta.localBounds.max.x) {
                                    for (int ix = 0; ix < 2; ++ix)
                                        for (int iy = 0; iy < 2; ++iy)
                                            for (int iz = 0; iz < 2; ++iz)
                                                box.expand(o.world.transformPoint({
                                                    ix ? meta.localBounds.max.x : meta.localBounds.min.x,
                                                    iy ? meta.localBounds.max.y : meta.localBounds.min.y,
                                                    iz ? meta.localBounds.max.z : meta.localBounds.min.z}).toFloat());
                                }
                            }
                        }
                    }
                    const auto sub = scene.subtreeOf(root);
                    for (EntityId eid : sub) expandEntity(eid);
                    if (box.min.x > box.max.x) {
                        const u32 sl = scene.toDense(root);
                        const Vec3f c = scene.worldTransforms()[sl].translationVec().toFloat();
                        const f32 r = 0.05f;
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    }
                }
                if (box.min.x <= box.max.x) {
                    const Vec3f c = box.center();
                    const f64 r = std::max<f64>(box.radius() * 1.45, 0.05);
                    state->activeViewCam.frameBounds({c.x, c.y, c.z}, r);
                    cameraOrViewChanged = true;
                }
            };
            if (plan.applyMask & view::kViewHasFocus) {
                frameEntities({focusTarget});
            } else if (plan.applyMask & view::kViewHasFocusSelection) {
                frameEntities(scene.selectedEntities());
            }
            if (cameraOrViewChanged) {
                state->activeViewCam.updateMatrices(static_cast<f32>(state->activeViewW) / static_cast<f32>(state->activeViewH), scene.gpuOrigin());
                state->viewCams[state->activeViewIndex] = state->activeViewCam;
                if (state->viewport.setActive) state->viewport.setActive(state->activeViewCam);
            }
            ++state->viewRevision;
            const auto record = hash::cameraRecord(scene, state->perspective());
            const auto camArr = record.values();
            const std::string shadeTok = canonicalShadingName(scene.savedViewShading(static_cast<u8>(state->activeViewIndex)));
            const std::string modeTok = getLiveSelectionMode(state);
            if (state->effects) {
                const std::string focusHex = ((plan.applyMask & view::kViewHasFocus) && focusTarget.isValid() && scene.isAlive(focusTarget))
                    ? scene.guids()[scene.toDense(focusTarget)].toHex() : std::string{};
                state->effects->emitPostEffect(HostEffectKind::ViewApply, reply::record({
                    {"applyMask", plan.applyMask},
                    {"index", state->activeViewIndex},
                    {"single", state->activeViewSingle},
                    {"shading", shadeTok},
                    {"shadingSaved", plan.shadingSaved},
                    {"mode", modeTok},
                    {"coordinates", state->coordSpace},
                    {"pivotEdit", state->pivotEdit},
                    {"quantize", state->quantizeEnabled},
                    {"snap", state->snapEnabled},
                    {"uvProjection", plan.finalUv},
                    {"focus", focusHex},
                    {"focusSelection", (plan.applyMask & view::kViewHasFocusSelection) != 0u},
                    {"cameraChanged", cameraOrViewChanged},
                    {"camera", reply::list(camArr)}
                }));
            }
            return CommandResult::fields({{"index", state->activeViewIndex}, {"single", state->activeViewSingle},
                {"shading", shadeTok},
                {"mode", modeTok}, {"camera", reply::list(camArr)}});
        });

    bus.registerCommand(
        {"view.solo", "Enable or disable Isolate/Solo mode (non-destructive, idempotent)",
         {{"enabled", ArgType::Bool, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            const auto sel = en ? scene.selectedEntities() : std::vector<EntityId>{};
            const auto st = scene.setSolo(en, sel);
            if (st == editor::solo::Status::EmptySelection) {
                return {false, "Select object(s) to solo", {}, "INVALID_ARGUMENT"};
            }
            return CommandResult::fields({{"enabled", scene.isIsolated()}});
        });

    bus.registerCommand(
        {"view.window", "Open, close, or inspect an additional viewport window",
         {{"index", ArgType::Int, true}, {"action", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const i64 idx = *CommandBus::getArg<i64>(args, "index");
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act != "open" && act != "close" && act != "focus" && act != "inspect")
                return {false, "Unknown view.window action: " + act, {}, "INVALID_ARGUMENT"};
            if (act == "open" && (idx < 0 || idx > 3))
                return {false, "Invalid view instance", {}, "INVALID_ARGUMENT"};
            if (idx < 0 || idx > static_cast<i64>(UINT32_MAX))
                return {false, "Invalid view instance", {}, "INVALID_ARGUMENT"};
            if (state->effects) {
                ++state->viewRevision;
                return suspendForHostEffect(*state, HostEffectKind::ViewWindowOp,
                    reply::record({{"op", "window"}, {"action", act}, {"index", idx}}));
            }
            std::string err;
            if (act == "open") {
                u32 newIdx = 0u, slot = 0u;
                if (state->windowRegistry.open(static_cast<u8>(idx), false, newIdx, slot, err) != view::ViewStatus::Ok) {
                    return {false, err, {}, "INVALID_ARGUMENT"};
                }
                return CommandResult::fields({{"windows", state->windowRegistry.entries().size()}, {"index", newIdx}, {"slot", slot}});
            }
            if (act == "close") {
                u32 fb = 0u;
                if (state->windowRegistry.close(static_cast<u32>(idx), false, fb, err) != view::ViewStatus::Ok) {
                    return {false, err, {}, "INVALID_ARGUMENT"};
                }
                return CommandResult::fields({{"windows", state->windowRegistry.entries().size()}, {"index", idx}, {"active", fb}});
            }
            if (act == "focus") {
                if (state->windowRegistry.focus(static_cast<u32>(idx), err) != view::ViewStatus::Ok) {
                    return {false, err, {}, "INVALID_ARGUMENT"};
                }
                return CommandResult::fields({{"windows", state->windowRegistry.entries().size()}, {"index", idx}});
            }
            return CommandResult::fields({{"windows", state->windowRegistry.entries().size()}, {"index", idx}});
        });

    bus.registerCommand(
        {"view.windows", "List active viewport windows", {}},
        [state](const CommandArgs&) -> CommandResult {
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::ViewWindowOp,
                    reply::record({{"op", "windows"}}));
            }
            const auto& rows = state->windowRegistry.entries();
            auto views = reply::array(rows.size());
            for (const auto& e : rows) {
                reply::item(views, reply::record({{"index", e.index}, {"kind", e.kind}, {"slot", e.slot},
                    {"single", e.single}, {"ready", e.ready}, {"detached", e.detached}}));
            }
            return CommandResult::fields({{"sharedScene", true}, {"sharedDevice", true},
                {"active", state->windowRegistry.activeIndex()}, {"views", std::move(views)},
                {"pending", reply::array()}});
        });

    bus.registerCommand(
        {"render.start", "Start Camera / DXR Path Tracer rendering", {}},
        [state, hostRender](const CommandArgs&) -> CommandResult {
            if (const auto* hr = hostRender()) {
                const auto out = hr->start();
                if (!out.ok) return {false, out.error.empty() ? "Camera render failed. Check resolution and available GPU memory" : out.error};
                return CommandResult::fields({{"running", out.running}, {"ready", true}, {"visible", out.visible},
                    {"samples", out.samples}, {"width", out.width}, {"height", out.height}, {"dxr", out.dxr}});
            }
            if (state->effects) {
                state->renderRunning = true;
                return suspendForHostEffect(*state, HostEffectKind::RenderRuntimeOp, reply::record({{"op", "start"}}));
            }
            state->renderRunning = true;
            return CommandResult::fields({{"running", true}, {"samples", state->renderSamples}});
        });

    bus.registerCommand(
        {"render.stop", "Stop Camera rendering or export", {}},
        [state, hostRender](const CommandArgs&) -> CommandResult {
            if (const auto* hr = hostRender()) {
                if (hr->stop) hr->stop();
                return CommandResult::fields({{"running", false}, {"visible", false}});
            }
            if (state->effects) {
                state->renderRunning = false;
                return suspendForHostEffect(*state, HostEffectKind::RenderRuntimeOp, reply::record({{"op", "stop"}}));
            }
            state->renderRunning = false;
            return CommandResult::fields({{"running", false}, {"visible", false}});
        });

    bus.registerCommand(
        {"render.inspect", "Inspect Camera viewport preview and export status", {}},
        [&scene, state, hostRender](const CommandArgs&) -> CommandResult {
            if (const auto* hr = hostRender(); hr && hr->inspect) {
                const auto st = hr->inspect();
                render_cfg::RenderPhaseInput pin{};
                pin.isPathTracer   = st.dxr;
                pin.hasCamera      = scene.firstEnabledCamera().isValid();
                pin.previewActive  = st.visible;
                pin.hasOutputImage = st.hasImage;
                pin.outputSamples  = st.samples;
                pin.targetSamples  = std::max(1u, st.samples);
                const auto summary = render_cfg::computeRenderPhase(pin);
                return CommandResult::fields({{"running", st.running}, {"visible", st.visible},
                    {"hasImage", st.hasImage}, {"sharedDevice", st.sharedDevice},
                    {"phase", render_cfg::renderPhaseName(summary.phase)}, {"progress", summary.progress},
                    {"samples", st.samples}, {"width", st.width}, {"height", st.height},
                    {"renderer", st.dxr ? "Path tracer" : "Viewport"},
                    {"shadingMode", static_cast<u32>(scene.savedShadingMode())}});
            }
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::RenderRuntimeOp, reply::record({
                    {"op", "inspect"},
                    {"hasCamera", scene.firstEnabledCamera().isValid()},
                    {"shadingMode", static_cast<u32>(scene.savedShadingMode())}
                }));
            }
            return CommandResult::fields({{"running", state->renderRunning}, {"samples", state->renderSamples},
                {"shadingMode", static_cast<u32>(scene.savedShadingMode())}});
        });

    bus.registerCommand(
        {"render.export", "Render current frame or sequence synchronously and return PNG/MP4 bytes/metadata",
         {{"kind", ArgType::String, true}, {"start", ArgType::Int, false},
          {"end", ArgType::Int, false}, {"download", ArgType::Bool, false}}},
        [&scene, state, hostRender](const CommandArgs& args) -> CommandResult {
            const std::string& k = *CommandBus::getArg<std::string>(args, "kind");
            render_cfg::RenderExportKind ek{};
            if (!render_cfg::parseRenderExportKind(k, true, ek)) {
                return {false, "Invalid render.export kind: " + k, {}, "INVALID_ARGUMENT"};
            }
            if (const auto* hr = hostRender(); hr && hr->exportImage) {
                const std::string_view canonicalKind =
                    (ek == render_cfg::RenderExportKind::View) ? "view" :
                    (ek == render_cfg::RenderExportKind::Image) ? "image" :
                    (ek == render_cfg::RenderExportKind::Video) ? "video" :
                    (ek == render_cfg::RenderExportKind::Sequence) ? "sequence" : "png";
                const auto exp = hr->exportImage(canonicalKind);
                if (!exp.ok) return {false, exp.error.empty() ? "Camera render failed. Check resolution and available GPU memory" : exp.error};
                return CommandResult::fields({{"kind", k}, {"status", "complete"}, {"ready", true},
                    {"width", exp.width}, {"height", exp.height}, {"samples", exp.samples}, {"dxr", exp.dxr},
                    {"mime", "image/png"}, {"bytes", exp.pngBytes.size()},
                    {"dataUrl", "data:image/png;base64," + hash::encodeBase64(exp.pngBytes)}});
            }
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::RenderRuntimeOp, reply::record({
                    {"op", "export"}, {"args", commandArgsToFrameValue(scene, args)}
                }));
            }
            return CommandResult::fields({{"kind", k}, {"status", "queued"}});
        });

    bus.registerCommand(
        {"render.pixels", "Sample display RGBA or linear radiance at coordinates in the rendered buffer",
         {{"points", ArgType::Any, true}, {"linear", ArgType::Bool, false}, {"view", ArgType::Int, false}}},
        [&scene, state, hostRender, parsePixelPoints, buildPixelReply](const CommandArgs& args) -> CommandResult {
            std::vector<std::array<f64, 2>> pts;
            if (!parsePixelPoints(args, pts)) {
                return {false, "Expected pixel coordinates", {}, "INVALID_ARGUMENT"};
            }
            const bool linear = CommandBus::getArg<bool>(args, "linear") && *CommandBus::getArg<bool>(args, "linear");
            if (const auto* hr = hostRender(); hr && hr->readRenderPixels) {
                return buildPixelReply(hr->readRenderPixels(pts, linear), true, linear);
            }
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::RenderRuntimeOp, reply::record({
                    {"op", "renderPixels"}, {"args", commandArgsToFrameValue(scene, args)}
                }));
            }
            return CommandResult::fields({{"sampled", false}, {"pixels", reply::array()}, {"meanLuma", nullptr}});
        });

    // =========================================================================
    // 10. Exact Measure & Diagnostics (ALL 9 canonical tools — exact Web schemas, zero stride cap!)
    // =========================================================================
    bus.registerCommand(
        {"measure.gap", "Measure directional signed projection gap, exact 3D surface-to-surface closest points, and optional swept travel clearance (including Instance/Symmetry/Cloner occurrences)",
         {{"from", ArgType::Any, true}, {"to", ArgType::Any, true}, {"direction", ArgType::Any, false},
          {"mode", ArgType::String, false}, {"sweep", ArgType::Any, false},
          {"exclude", ArgType::Any, false}, {"excludePairs", ArgType::Any, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            auto resolveEntityToken = [&](std::string_view tok) -> EntityId {
                if (tok.empty()) return EntityId::invalid();
                if (tok.size() == 32u) {
                    if (const auto g = Guid128::fromHex(tok); g && g->isValid()) {
                        const EntityId e = scene.findByGuid(*g);
                        if (e.isValid() && scene.isAlive(e)) return e;
                    }
                }
                u32 raw = 0;
                const auto end = tok.data() + tok.size();
                const auto [ptr, ec] = std::from_chars(tok.data(), end, raw);
                if (ec == std::errc{} && ptr == end && scene.isAlive(EntityId{raw})) return EntityId{raw};
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.names()[i] == tok) return scene.entityIds()[i];
                }
                return EntityId::invalid();
            };

            auto invalid = [](std::string message) {
                return CommandResult{false, std::move(message), {}, "INVALID_ARGUMENT"};
            };
            auto parseEntitySetArg = [&](const char* key, std::vector<EntityId>& out) -> CommandResult {
                const auto it = args.find(key);
                if (it == args.end()) return invalid(std::string("Missing required parameter '") + key + "'");
                if (const auto* eid = std::get_if<EntityId>(&it->second)) {
                    out.push_back(*eid);
                } else if (const auto* list = std::get_if<std::vector<EntityId>>(&it->second)) {
                    out = *list;
                } else if (const ValueArgument input{it->second}) {
                    const auto& j = input.value();
                    if (j.kind == FrameValue::Kind::Array) {
                        out.reserve(j.arrayVal.size());
                        for (const auto& el : j.arrayVal) {
                            if (el.kind != FrameValue::Kind::String) return invalid("Expected object IDs");
                            out.push_back(resolveEntityToken(el.strVal));
                            if (!out.back().isValid()) return {false, "Object not found: " + el.strVal, {}, "NOT_FOUND"};
                        }
                    } else if (const auto* s = input.literal()) {
                        out.push_back(resolveEntityToken(*s));
                        if (!out.back().isValid()) return {false, "Object not found: " + *s, {}, "NOT_FOUND"};
                    }
                }
                if (out.empty()) return invalid(std::string("'") + key + "' must not be empty");
                for (EntityId e : out) if (!scene.isAlive(e)) return {false, "Object not found", {}, "NOT_FOUND"};
                return {true, {}};
            };

            std::vector<EntityId> fromIds, toIds;
            if (auto result = parseEntitySetArg("from", fromIds); !result.ok) return result;
            if (auto result = parseEntitySetArg("to", toIds); !result.ok) return result;

            clearance::ClearanceQueryOptions qOpt{};
            qOpt.sameSingleton = (fromIds.size() == 1u && toIds.size() == 1u && fromIds[0] == toIds[0]);
            if (const auto* mp = CommandBus::getArg<std::string>(args, "mode"); mp && !mp->empty()) {
                if (*mp == "all")             qOpt.mode = clearance::QueryMode::All;
                else if (*mp == "projection") qOpt.mode = clearance::QueryMode::Projection;
                else if (*mp == "closest")    qOpt.mode = clearance::QueryMode::Closest;
                else if (*mp == "swept")      qOpt.mode = clearance::QueryMode::Swept;
                else return invalid("mode must be all, projection, closest or swept");
            }

            if (auto it = args.find("direction"); it != args.end() && !std::holds_alternative<std::monostate>(it->second)) {
                if (const auto* vd = std::get_if<Vec3d>(&it->second)) {
                    qOpt.direction = *vd;
                    qOpt.hasDirection = true;
                } else if (const ValueArgument input{it->second}) {
                    const auto& j = input.value();
                    if (j.kind == FrameValue::Kind::Array && j.arrayVal.size() == 3u &&
                        j.arrayVal[0].kind == FrameValue::Kind::Double && j.arrayVal[1].kind == FrameValue::Kind::Double && j.arrayVal[2].kind == FrameValue::Kind::Double) {
                        qOpt.direction = {j.arrayVal[0].dblVal, j.arrayVal[1].dblVal, j.arrayVal[2].dblVal};
                        qOpt.hasDirection = true;
                    } else {
                        return invalid("direction must be a 3-number vector");
                    }
                } else {
                    return invalid("direction must be a 3-number vector");
                }
            }

            auto ingestExcludes = [&](const FrameValue* exJ, const FrameValue* epJ) {
                if (exJ && exJ->kind == FrameValue::Kind::Array) {
                    for (const auto& el : exJ->arrayVal) {
                        if (el.kind != FrameValue::Kind::String) continue;
                        const EntityId e = resolveEntityToken(el.strVal);
                        qOpt.excludedIds.push_back(e.isValid() ? scene.guids()[scene.toDense(e)].toHex() : el.strVal);
                    }
                }
                if (epJ && epJ->kind == FrameValue::Kind::Array) {
                    for (const auto& el : epJ->arrayVal) {
                        if (el.kind == FrameValue::Kind::Array && el.arrayVal.size() == 2u &&
                            el.arrayVal[0].kind == FrameValue::Kind::String && el.arrayVal[1].kind == FrameValue::Kind::String) {
                            const EntityId ea = resolveEntityToken(el.arrayVal[0].strVal);
                            const EntityId eb = resolveEntityToken(el.arrayVal[1].strVal);
                            const std::string sa = ea.isValid() ? scene.guids()[scene.toDense(ea)].toHex() : el.arrayVal[0].strVal;
                            const std::string sb = eb.isValid() ? scene.guids()[scene.toDense(eb)].toHex() : el.arrayVal[1].strVal;
                            qOpt.excludedPairTuples.emplace_back(sa, sb);
                        } else if (el.kind == FrameValue::Kind::String) {
                            qOpt.excludedPairRaw.push_back(el.strVal);
                        }
                    }
                }
            };

            if (const ValueArgument names{args, "exclude"}) ingestExcludes(&names.value(), nullptr);
            if (const ValueArgument pairs{args, "excludePairs"}) ingestExcludes(nullptr, &pairs.value());
            if (const ValueArgument s{args, "sweep"}) {
                const auto& j = s.value();
                if (j.kind != FrameValue::Kind::Object) {
                    return invalid("sweep must be an object with min and max");
                }
                qOpt.hasSweep = true;
                const auto* mn = j.findKey("min");
                const auto* mx = j.findKey("max");
                if (!mn || mn->kind != FrameValue::Kind::Double || !mx || mx->kind != FrameValue::Kind::Double) {
                    return invalid("sweep.min and sweep.max must be finite numbers (mm)");
                }
                qOpt.travelMin = mn->dblVal;
                qOpt.travelMax = mx->dblVal;
                if (const auto* cl = j.findKey("clearance"); cl && cl->kind == FrameValue::Kind::Double) {
                    qOpt.clearanceMargin = cl->dblVal;
                }
                if (const auto* tl = j.findKey("tolerance"); tl && tl->kind == FrameValue::Kind::Double) {
                    qOpt.tolerance = tl->dblVal;
                }
                ingestExcludes(j.findKey("exclude"), j.findKey("excludePairs"));
            }

            clearance::ClearanceQueryPlan qPlan{};
            std::string qErr;
            if (clearance::planClearanceQuery(qOpt, qPlan, &qErr) != clearance::QueryPlanStatus::Ok) {
                return invalid(qErr);
            }

            const bool hasDir = qPlan.hasDirection;
            const Vec3d axisDir = qPlan.unitDirection;
            const bool wantSweep = qPlan.wantSweep;
            const bool surfaces = qPlan.needSurfaces;
            const bool isProjectionMode = (qPlan.resolvedMode == clearance::QueryMode::Projection);
            clearance::SweptClearanceOptions sweepOpts{};
            sweepOpts.direction       = axisDir;
            sweepOpts.travelMin       = qPlan.travelMin;
            sweepOpts.travelMax       = qPlan.travelMax;
            sweepOpts.clearanceMargin = qPlan.clearanceMargin;
            sweepOpts.tolerance       = qPlan.tolerance;
            std::unordered_set<std::string> excludedIds(qPlan.excludedIds.begin(), qPlan.excludedIds.end());
            std::unordered_set<std::string> excludedPairs(qPlan.excludedPairs.begin(), qPlan.excludedPairs.end());

            refreshTransforms(scene, *state);
            std::vector<EvaluatedOccurrence> allOccs;
            scene.collectEvaluatedOccurrences(allOccs, false);
            auto guid = [&](EntityId id) { return scene.guids()[scene.toDense(id)].toHex(); };
            struct Parts : clearance::ProjectionInterval {
                std::vector<clearance::ClearanceMesh> meshes;
                size_t vertices = 0;
                bool conservative = false;
            };
            using clearance::PartRow;
            std::vector<PartRow> rows(scene.count());
            for (u32 slot = 0; slot < rows.size(); ++slot) {
                rows[slot].parent = scene.parentSlots()[slot];
                if (const auto* surface = scene.resolvedSplineSummary(scene.entityIds()[slot]);
                    surface && (surface->activeLod || surface->requestedLod)) {
                    rows[slot].flags |= PartRow::ReducedLod;
                }
            }
            for (const auto& occ : allOccs)
                if (const u32 slot = scene.toDense(occ.ownerId); slot < rows.size()) rows[slot].flags |= PartRow::Visible;
            for (u32 side : {0u, 1u}) {
                const auto& roots = side ? toIds : fromIds;
                for (size_t i = roots.size(); i-- > 0;)
                    rows[scene.toDense(roots[i])].roots[side] = static_cast<u32>(i);
            }
            if (!clearance::groupParts(rows)) return {false, "Invalid part hierarchy"};
            if (!meshes && state->effects) {
                std::vector<u32> neededMeshes;
                std::unordered_set<u32> seenMi;
                auto noteMi = [&](u32 mi) {
                    HostMeshMeta meta{};
                    if (mi != kInvalidU32 && seenMi.insert(mi).second && scene.resolveMeshMeta(mi, meta) && meta.vertexCount > 0u) {
                        neededMeshes.push_back(mi);
                    }
                };
                for (const auto& occ : allOccs) {
                    const u32 slot = scene.toDense(occ.ownerId);
                    if (slot < rows.size() && (rows[slot].roots[0] != kInvalidU32 || rows[slot].roots[1] != kInvalidU32))
                        noteMi(occ.meshIndex);
                }
                for (u32 side : {0u, 1u}) {
                    for (EntityId root : (side ? toIds : fromIds)) {
                        scene.visitSubtree(root, [&](EntityId, u32 sl) { noteMi(scene.meshIndices()[sl]); return true; });
                    }
                }
                {
                    auto* fx = state->effects;
                    const u32 rSlot = fx->nextRequestSlot();
                    if (const auto* rep = fx->replyFor(rSlot)) {
                        if (!rep->ok) {
                            return {false, rep->errorMessage.empty() ? "Mesh readback failed" : rep->errorMessage,
                                    {}, staticErrorCode(rep->errorCode)};
                        }
                        return CommandResult::data(rep->data);
                    } else {
                        hash::FrameValue params = commandArgsToFrameValue(scene, args);
                        params.set("op", hash::FrameValue::makeString("measureMeshes"));
                        params.set("fullLod", hash::FrameValue::makeBool(true));
                        auto miArr = reply::array(neededMeshes.size());
                        for (u32 mi : neededMeshes) reply::item(miArr, mi);
                        params.set("meshIndices", std::move(miArr));
                        fx->queueRequest(rSlot, HostEffectKind::MeshReadback, std::move(params));
                        return CommandResult::suspendForHostEffects();
                    }
                }
            }
            std::vector<EntityId> fullDetail;
            if (meshes && scene.hasReducedPatchMeshes()) {
                for (u32 slot = 0; slot < rows.size(); ++slot) {
                    if (rows[slot].flags & PartRow::NeedsFullLod) fullDetail.push_back(scene.entityIds()[slot]);
                }
            }
            std::unordered_map<u32, u32> logicalCounts;
            auto gatherSet = [&](const std::vector<EntityId>& roots, u32 side, bool preflight = false) {
                Parts out;
                std::vector<std::vector<const EvaluatedOccurrence*>> groups(roots.size());
                for (const auto& occ : allOccs) {
                    const u32 slot = scene.toDense(occ.ownerId);
                    if (slot < rows.size() && rows[slot].roots[side] != kInvalidU32)
                        groups[rows[slot].roots[side]].push_back(&occ);
                }
                std::vector<clearance::ProjectionCopy> copies;
                auto appendMesh = [&](EntityId owner, EntityId source, u32 mi, const Mat4d& w, bool measure = true) {
                    if (!meshes || mi >= meshes->size() || (*meshes)[mi].positions.empty()) return;
                    if (preflight) {
                        const auto* surface = scene.resolvedSplineSummary(source);
                        if (surface && (surface->activeLod || surface->requestedLod)) fullDetail.push_back(source);
                        return;
                    }
                    const auto& cm = (*meshes)[mi];
                    auto [it, first] = logicalCounts.try_emplace(mi);
                    if (first) it->second = countCanonicalLogicalVertices(cm);
                    out.vertices += it->second;
                    if (!measure) return;
                    if (surfaces && cm.indices.size() >= 3u) {
                        const auto hex = guid(owner);
                        auto& placed = out.meshes.emplace_back(clearance::buildClearanceMesh(hex,
                            hex + "#" + std::to_string(out.meshes.size()), cm.positions.data(),
                            static_cast<u32>(cm.positions.size()), cm.indices.data(),
                            static_cast<u32>(cm.indices.size()), w, 1000.0, true));
                        if (hasDir) out.project(placed.vertices, axisDir);
                    } else if (hasDir) {
                        for (Vec3f p : cm.positions)
                            out.include(dot(w.transformPoint({p.x, p.y, p.z}) * 1000.0, axisDir));
                    }
                };
                for (size_t i = 0; i < roots.size(); ++i) {
                    const EntityId rootId = roots[i];
                    const bool foundOcc = (rows[scene.toDense(rootId)].flags & PartRow::Visible) != 0;
                    const auto& list = groups[i];
                    if (!preflight && hasDir && !surfaces && list.size() > 1 && list.size() <= kInvalidU32) {
                        copies.resize(list.size());
                        std::unordered_map<u32, u32> last;
                        const auto projection = clearance::projectionFrame(axisDir);
                        for (u32 j = 0; j < list.size(); ++j) {
                            const auto m = Mat4d::mulAffine(projection, list[j]->world);
                            auto& prev = last.try_emplace(list[j]->meshIndex, kInvalidU32).first->second;
                            copies[j] = {{m.m[0], m.m[4], m.m[8]}, m.m[12], std::exchange(prev, j)};
                        }
                        if (!clearance::selectProjectionCopies(copies)) copies.clear();
                    } else copies.clear();
                    for (size_t j = 0; j < list.size(); ++j) {
                        const auto& occ = *list[j];
                        appendMesh(occ.ownerId, occ.sourceId, occ.meshIndex, occ.world, copies.empty() || copies[j].keep);
                    }
                    // A consumed source below a Symmetry has no published owner
                    // occurrence. Its mesh and its ordinary children still form a part.
                    scene.visitSubtree(rootId, [&](EntityId nid, u32 sl) {
                        if (rows[sl].roots[side] != kInvalidU32 && rows[sl].roots[side] != i) return false;
                        const auto k = scene.kinds()[sl];
                        const auto mi = scene.meshIndices()[sl];
                        const auto& world = scene.worldTransforms()[sl];
                        if (const auto* sd = scene.splineData(nid); !preflight && sd && !sd->cage.vertices.empty() &&
                            (!meshes || mi >= meshes->size() || (*meshes)[mi].positions.empty())) {
                            // Controls bound a curve but do not form a triangle surface.
                            out.conservative = true;
                            if (hasDir) {
                                SplineCageData::Bounds display;
                                sd->cage.controlBounds(&display);
                                const Mat4d worldMm = Mat4d::unpackAffine(scene.worldFrames()[sl].packedMm().data());
                                clearance::projectControlBox(axisDir, worldMm, display.min * 1000.0, display.max * 1000.0, out);
                            }
                        }
                        if (foundOcc) return true;
                        if ((k == EntityKind::Instance || k == EntityKind::Symmetry || k == EntityKind::Cloner) &&
                            (scene.flags()[sl] & kEntityEnabled)) {
                            std::vector<EvaluatedOccurrence> occurrences;
                            if (scene.collectGeneratorOccurrencesFor(nid, occurrences, false)) {
                                for (const auto& occ : occurrences)
                                    appendMesh(occ.ownerId.isValid() ? occ.ownerId : nid, occ.sourceId, occ.meshIndex, occ.world);
                            }
                            return false;
                        }
                        appendMesh(nid, nid, mi, scene.placedEntityWorld(nid, world));
                        return k != EntityKind::Boolean && k != EntityKind::Unite;
                    });
                }
                return out;
            };

            if (meshes && scene.hasReducedPatchMeshes()) {
                gatherSet(fromIds, 0u, true);
                gatherSet(toIds, 1u, true);
                if (!fullDetail.empty()) {
                    if (!scene.ensureFullPatchMeshes(*meshes, fullDetail))
                        return {false, "Cannot resolve full patch detail"};
                    allOccs.clear();
                    scene.collectEvaluatedOccurrences(allOccs, false);
                }
            }
            const auto a = gatherSet(fromIds, 0u), b = gatherSet(toIds, 1u);
            if (hasDir && (a.empty() || b.empty()))
                return {false, "Part has no measurable geometry: " + guid((a.empty() ? fromIds : toIds).front()), {}, "NO_GEOMETRY"};

            clearance::Nearest nearest;
            auto& closest = nearest.closest;
            clearance::SweptClearanceResult swept;
            if (wantSweep) {
                sweepOpts.direction = axisDir;
                sweepOpts.excludedIds = std::move(excludedIds);
                sweepOpts.excludedPairs = std::move(excludedPairs);
                swept = clearance::computeSweptClearance(a.meshes, b.meshes, sweepOpts,
                                                        isProjectionMode ? nullptr : &nearest);
            } else if (!isProjectionMode) {
                closest = clearance::computeClosestPoints(a.meshes, b.meshes, {}, &excludedIds, &excludedPairs,
                                                          &nearest.checked, &nearest.excluded);
            }

            auto part = [&](const Parts& set, const auto& roots) {
                auto ids = reply::array(roots.size());
                for (auto id : roots) reply::item(ids, guid(id));
                auto row = reply::record({{"id", guid(roots.front())}, {"ids", std::move(ids)}});
                if (hasDir) {
                    reply::field(row, "min", set.min);
                    reply::field(row, "max", set.max);
                }
                reply::field(row, "conservative", set.conservative);
                return row;
            };
            auto out = reply::object(23);
            reply::field(out, "units", "mm");
            if (hasDir) reply::field(out, "direction", reply::xyz(axisDir));
            reply::field(out, "from", part(a, fromIds));
            reply::field(out, "to", part(b, toIds));
            if (hasDir) {
                const auto projected = clearance::measureProjection(a, b);
                reply::field(out, "gap", projected.gap);
                reply::field(out, "reverseGap", projected.reverseGap);
                reply::field(out, "projectionOverlap", projected.projectionOverlap);
                reply::field(out, "signedGapMm", projected.gap);
                reply::field(out, "signedGapMeters", projected.signedGapMeters);
                reply::field(out, "overlap", projected.overlap);
                reply::field(out, "intervalA", reply::numbers(a.min, a.max));
                reply::field(out, "intervalB", reply::numbers(b.min, b.max));
            }
            if (closest.valid) {
                reply::field(out, "distance", closest.distance);
                reply::field(out, "distanceMm", closest.distance);
                reply::field(out, "distanceMeters", closest.distance * 0.001);
                reply::field(out, "closest", reply::record({{"distance", closest.distance},
                    {"intersecting", closest.intersecting}, {"pointA", reply::xyz(closest.pointA)},
                    {"pointB", reply::xyz(closest.pointB)}, {"fromId", closest.idA}, {"toId", closest.idB},
                    {"occurrenceA", closest.occurrenceA}, {"occurrenceB", closest.occurrenceB},
                    {"pairsChecked", nearest.checked}, {"excludedPairs", nearest.excluded}}));
                reply::field(out, "a", reply::xyz(closest.pointA * 0.001));
                reply::field(out, "b", reply::xyz(closest.pointB * 0.001));
            }
            if (wantSweep) {
                auto contact = [](const clearance::SweptContact& c) {
                    if (!c.hit) return FrameValue{};
                    return reply::record({{"hit", true}, {"intersecting", c.intersecting}, {"travel", c.travel},
                        {"distance", c.distance}, {"pointA", reply::xyz(c.pointA)}, {"pointB", reply::xyz(c.pointB)},
                        {"fromId", c.fromId}, {"toId", c.toId}, {"fromOccurrence", c.fromOccurrence},
                        {"toOccurrence", c.toOccurrence}});
                };
                reply::field(out, "sweep", reply::record({{"valid", swept.valid}, {"clear", swept.clear},
                    {"travelMin", swept.travelMin}, {"travelMax", swept.travelMax}, {"clearanceMargin", swept.clearanceMargin},
                    {"pairsChecked", swept.pairsChecked}, {"excludedPairs", swept.excludedPairs},
                    {"firstContact", contact(swept.firstContact)}, {"minClearance", contact(swept.minClearance)}}));
            }
            reply::field(out, "verticesA", a.vertices);
            reply::field(out, "verticesB", b.vertices);
            return CommandResult::data(std::move(out));
        });

    bus.registerCommand(
        {"belt.route", "Solve exact belt pitch-line routing (external/internal tangents, 3D twists, pulley wraps, open/closed pitch length) and optionally create a pitch spline or 3D belt surface",
         {{"rollers", ArgType::Any, true}, {"closed", ArgType::Bool, false},
          {"startAttachment", ArgType::Any, false}, {"endAttachment", ArgType::Any, false},
          {"section", ArgType::Any, false}, {"initialTwistDeg", ArgType::Double, false},
          {"approxAngleDeg", ArgType::Double, false}, {"create", ArgType::Any, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MeshEditKernel, "beltRoute", args);
            }
            const ValueArgument rollersInput{args, "rollers"};
            if (!rollersInput) return {false, "Missing required array 'rollers'"};
            const auto& rollersJ = rollersInput.value();
            if (rollersJ.kind != FrameValue::Kind::Array) {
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

            auto parseVec3 = [](const FrameValue* j, Vec3d& out) -> bool {
                if (!j || j->kind != FrameValue::Kind::Array || j->arrayVal.size() != 3u) return false;
                for (int k = 0; k < 3; ++k) {
                    if (j->arrayVal[k].kind != FrameValue::Kind::Double || !std::isfinite(j->arrayVal[k].dblVal)) return false;
                }
                out = {j->arrayVal[0].dblVal, j->arrayVal[1].dblVal, j->arrayVal[2].dblVal};
                return true;
            };

            belt_routing::BeltRouteInput inp{};
            if (const auto* cl = CommandBus::getArg<bool>(args, "closed")) inp.closed = *cl;
            if (const auto* tw = CommandBus::getArg<f64>(args, "initialTwistDeg"); tw && std::isfinite(*tw)) inp.initialTwistDeg = *tw;
            if (const auto* aa = CommandBus::getArg<f64>(args, "approxAngleDeg"); aa && std::isfinite(*aa) && *aa > 0.0) inp.approxAngleDeg = *aa;

            if (const ValueArgument s{args, "startAttachment"}) {
                const auto& j = s.value();
                if (!parseVec3(&j, inp.startAttachment)) return {false, "startAttachment must be a 3-number vector (mm)"};
                inp.hasStartAttachment = true;
            }
            if (const ValueArgument s{args, "endAttachment"}) {
                const auto& j = s.value();
                if (!parseVec3(&j, inp.endAttachment)) return {false, "endAttachment must be a 3-number vector (mm)"};
                inp.hasEndAttachment = true;
            }
            if (const ValueArgument s{args, "section"}) {
                const auto& j = s.value();
                if (j.kind != FrameValue::Kind::Object) return {false, "section must be an object"};
                if (const auto* w = j.findKey("width"); w && w->kind == FrameValue::Kind::Double && std::isfinite(w->dblVal)) inp.section.width = w->dblVal;
                if (const auto* b = j.findKey("backingOffset"); b && b->kind == FrameValue::Kind::Double && std::isfinite(b->dblVal)) inp.section.backingOffset = b->dblVal;
                if (const auto* t = j.findKey("tipOffset"); t && t->kind == FrameValue::Kind::Double && std::isfinite(t->dblVal)) inp.section.tipOffset = t->dblVal;
            }

            inp.rollers.reserve(rollersJ.arrayVal.size());
            for (size_t i = 0; i < rollersJ.arrayVal.size(); ++i) {
                const FrameValue& rj = rollersJ.arrayVal[i];
                if (rj.kind != FrameValue::Kind::Object) return {false, "Each roller must be an object"};
                belt_routing::BeltRollerInput rl{};
                EntityId ent = EntityId::invalid();
                if (const auto* idJ = rj.findKey("id"); idJ && idJ->kind == FrameValue::Kind::String && !idJ->strVal.empty()) {
                    rl.id = idJ->strVal;
                    ent = resolveEntityTok(idJ->strVal);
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
                                maxR = std::max(maxR, std::hypot(rad.x, rad.y, rad.z));
                            }
                            if (maxR > 0.0) rl.pitchRadius = maxR;
                        }
                    } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(scene.meshIndices()[sl], meta) &&
                               meta.localBounds.min.x <= meta.localBounds.max.x) {
                        const Mat4d placedM = scene.meshPlacedFrame(scene.meshIndices()[sl], wm);
                        rl.center = placedM.translationVec() * 1000.0;
                        f64 maxR = 0.0;
                        for (int ix = 0; ix < 2; ++ix)
                            for (int iy = 0; iy < 2; ++iy)
                                for (int iz = 0; iz < 2; ++iz) {
                                    const Vec3d lp{
                                        ix ? meta.localBounds.max.x : meta.localBounds.min.x,
                                        iy ? meta.localBounds.max.y : meta.localBounds.min.y,
                                        iz ? meta.localBounds.max.z : meta.localBounds.min.z};
                                    const Vec3d dp = placedM.transformPoint(lp) * 1000.0 - rl.center;
                                    const Vec3d rad = dp - rl.axis * dot(dp, rl.axis);
                                    maxR = std::max(maxR, std::hypot(rad.x, rad.y, rad.z));
                                }
                        if (maxR > 0.0) rl.pitchRadius = maxR;
                    }
                }
                if (const auto* cJ = rj.findKey("center")) {
                    if (!parseVec3(cJ, rl.center)) return {false, "roller.center must be a 3-number vector (mm)"};
                } else if (!ent.isValid()) {
                    return {false, "Each roller requires either a valid scene 'id' or explicit 'center'"};
                }
                if (const auto* aJ = rj.findKey("axis")) {
                    if (!parseVec3(aJ, rl.axis)) return {false, "roller.axis must be a 3-number vector"};
                }
                if (const auto* pr = rj.findKey("pitchRadius"); pr && pr->kind == FrameValue::Kind::Double && std::isfinite(pr->dblVal)) {
                    rl.pitchRadius = pr->dblVal;
                }
                if (const auto* sd = rj.findKey("side"); sd && sd->kind == FrameValue::Kind::String) {
                    if (sd->strVal == "back") rl.side = belt_routing::BeltSide::Back;
                    else if (sd->strVal == "tooth") rl.side = belt_routing::BeltSide::Tooth;
                    else return {false, "roller.side must be 'tooth' or 'back'"};
                }
                if (const auto* ws = rj.findKey("wrapSign"); ws && ws->kind == FrameValue::Kind::Double && std::isfinite(ws->dblVal)) {
                    rl.wrapSign = static_cast<i32>(std::llround(ws->dblVal));
                }
                if (const auto* tw = rj.findKey("twistAfterDeg"); tw && tw->kind == FrameValue::Kind::Double && std::isfinite(tw->dblVal)) {
                    rl.twistAfterDeg = tw->dblVal;
                } else if (const auto* tw2 = rj.findKey("twistDeg"); tw2 && tw2->kind == FrameValue::Kind::Double && std::isfinite(tw2->dblVal)) {
                    rl.twistAfterDeg = tw2->dblVal;
                }
                inp.rollers.push_back(std::move(rl));
            }

            auto res = belt_routing::solveBeltRoute(inp);
            if (!res.ok) return {false, res.error.empty() ? "Belt route solve failed" : res.error};

            std::string createdHash, createdName, createdType;
            if (const ValueArgument cs{args, "create"}) {
                const auto& cj = cs.value();
                if (cj.kind != FrameValue::Kind::Object) return {false, "create must be an object"};
                std::string mode = "none";
                if (const auto* mJ = cj.findKey("mode"); mJ && mJ->kind == FrameValue::Kind::String) mode = mJ->strVal;
                if (mode != "none" && mode != "spline" && mode != "surface") {
                    return {false, "create.mode must be none, spline or surface"};
                }
                if (mode != "none") {
                    SplineCageData cage{};
                    const bool built = (mode == "spline")
                        ? belt_routing::buildBeltPitchSplineCage(res, inp.approxAngleDeg, cage)
                        : belt_routing::buildBeltSurfaceCage(res, inp.approxAngleDeg, cage);
                    if (!built) return {false, "Belt geometry is degenerate or exceeds expansion storage"};
                    // Native SceneStore coordinates are metres (mm * 0.001)
                    rescaleSplineCage(cage, 0.001);

                    EntityId parentId = EntityId::invalid();
                    if (const auto* pJ = cj.findKey("parent"); pJ && pJ->kind == FrameValue::Kind::String && !pJ->strVal.empty()) {
                        parentId = resolveEntityTok(pJ->strVal);
                        if (!parentId.isValid()) return {false, "Unknown create.parent entity: " + pJ->strVal};
                    }
                    std::string objName = (mode == "spline") ? "Belt Pitch" : "Belt Surface";
                    if (const auto* nJ = cj.findKey("name"); nJ && nJ->kind == FrameValue::Kind::String && !nJ->strVal.empty()) objName = nJ->strVal;

                    EntityCreateDesc desc{};
                    desc.name = objName;
                    desc.parent = parentId;
                    desc.kind = (mode == "spline") ? EntityKind::Spline : EntityKind::SplinePatch;
                    if (const auto* matJ = cj.findKey("material"); matJ && matJ->kind == FrameValue::Kind::String && !matJ->strVal.empty()) {
                        u32 mIdx = kInvalidU32;
                        if (!resolveMaterialToken(scene, matJ->strVal, mIdx)) {
                            return {false, "Unknown create.material: " + matJ->strVal, {}, "NOT_FOUND"};
                        }
                        desc.materialId = mIdx;
                    }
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
                                scene.publishCad(*meshes, &jobs);
                            } else if (state->effects) {
                                state->effects->emitPostEffect(HostEffectKind::CadPublish, reply::record({
                                    {"owners", reply::list(std::array<std::string, 1>{scene.guids()[scene.toDense(created)].toHex()})},
                                    {"forceFullLod", false}
                                }));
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

            using namespace reply;
            Value created;
            if (!createdHash.empty())
                created = record({{"hash", std::move(createdHash)}, {"name", std::move(createdName)}, {"type", std::move(createdType)}});
            auto result = CommandResult::fields({{"ok", true}, {"units", "mm"}, {"closed", res.closed},
                {"pitchLengthMm", res.pitchLengthMm}, {"totalWrapDeg", res.totalWrapDeg},
                {"totalArcMm", res.totalArcMm}, {"totalSpanMm", res.totalSpanMm},
                {"section", record({{"width", res.section.width}, {"backingOffset", res.section.backingOffset},
                    {"tipOffset", res.section.tipOffset}})}, {"rollers", array()}, {"spans", array()}, {"created", std::move(created)}});
            auto& data = *result.value;
            data.bind(data.root, "rollers", std::move(res.rollers), [](const auto& r, Value& row) {
                row = record({{"id", r.id}, {"center", xyz(r.center)}, {"axis", xyz(r.axis)},
                    {"pitchRadius", r.pitchRadius}, {"side", r.side == belt_routing::BeltSide::Back ? "back" : "tooth"},
                    {"wrapSign", r.wrapSign}, {"entryPoint", xyz(r.entryPoint)}, {"exitPoint", xyz(r.exitPoint)},
                    {"wrapAngleDeg", r.wrapAngleDeg}, {"arcLengthMm", r.arcLengthMm}});
            });
            data.bind(data.root, "spans", std::move(res.spans), [](const auto& s, Value& row) {
                row = record({{"fromId", s.fromId}, {"toId", s.toId}, {"startPoint", xyz(s.startPoint)},
                    {"endPoint", xyz(s.endPoint)}, {"direction", xyz(s.direction)}, {"lengthMm", s.lengthMm},
                    {"twistDeg", s.twistDeg}, {"crossed", s.crossed}});
            });
            return result;
        });

    bus.registerCommand(
        {"stock.audit", "Audit stock sheet cut layouts: separate consumed (installed) part area from unconsumed spares and flag contour gaps below cutterAllowance",
         {{"sheets", ArgType::Any, false}, {"cutterAllowance", ArgType::Double, false},
          {"edgeAllowance", ArgType::Double, false}, {"checkSheetEdge", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MeshReadback, "stockAudit", args);
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            const f64 cutterAllow = CommandBus::getArg<f64>(args, "cutterAllowance")
                ? *CommandBus::getArg<f64>(args, "cutterAllowance") : 0.0;
            const f64 edgeAllow = CommandBus::getArg<f64>(args, "edgeAllowance")
                ? *CommandBus::getArg<f64>(args, "edgeAllowance") : 0.0;
            const bool checkEdge = CommandBus::getArg<bool>(args, "checkSheetEdge")
                ? *CommandBus::getArg<bool>(args, "checkSheetEdge") : false;
            if (!std::isfinite(cutterAllow) || cutterAllow < 0.0 ||
                !std::isfinite(edgeAllow) || edgeAllow < 0.0) {
                return {false, "cutterAllowance and edgeAllowance must be finite and nonnegative", {}, "INVALID_ARGUMENT"};
            }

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
            std::vector<u32> roots;
            bool discover = true;
            const auto addSheetCandidate = [&](EntityId root) { roots.push_back(scene.toDense(root)); };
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
                discover = false;
                if (const auto* eid = std::get_if<EntityId>(&it->second)) {
                    addSheetCandidate(*eid);
                } else if (const auto* list = std::get_if<std::vector<EntityId>>(&it->second)) {
                    for (EntityId e : *list) addSheetCandidate(e);
                } else if (const ValueArgument input{it->second}) {
                    const auto& j = input.value();
                    if (j.kind == FrameValue::Kind::Array) {
                        for (const auto& el : j.arrayVal) {
                            if (el.kind != FrameValue::Kind::String) return {false, "sheets elements must be strings"};
                            const EntityId e = resolveEntityTok(el.strVal);
                            if (!e.isValid()) return {false, "Unknown stock sheet entity: " + el.strVal};
                            addSheetCandidate(e);
                        }
                    } else {
                        const auto* s = input.literal();
                        if (!s) return {false, "Invalid sheets"};
                        const EntityId e = resolveEntityTok(*s);
                        if (!e.isValid()) return {false, "Unknown stock sheet entity: " + *s};
                        addSheetCandidate(e);
                    }
                }
            }
            using S = StockRow;
            std::vector<BrowserNode> tree(scene.count());
            std::vector<BrowserRow> sheets(scene.count());
            std::vector<S> stock(scene.count());
            for (u32 i = 0; i < scene.count(); ++i) {
                const auto id = scene.entityIds()[i];
                tree[i] = {scene.parentSlots()[i], scene.siblingOrderOf(id), 0};
                auto& row = stock[i];
                switch (scene.kinds()[i]) {
                    case EntityKind::Group: row.flags = S::Group; break;
                    case EntityKind::Spline: case EntityKind::ParamSpline: row.flags = S::Profile; break;
                    case EntityKind::Extrude: case EntityKind::Lathe: case EntityKind::Sweep:
                    case EntityKind::SplinePatch: row.flags = S::Generator; break;
                    case EntityKind::Instance:
                        row.flags = S::Instance;
                        if (auto* p = scene.instanceParams(id); p && p->sourceGuid.isValid())
                            row.source = scene.toDense(scene.findByGuid(p->sourceGuid));
                        break;
                    default: break;
                }
                if (!(scene.flags()[i] & kEntityEnabled)) row.flags |= S::Disabled;
            }
            const auto count = projectStock(tree, stock, sheets, roots, discover);
            if (count == kInvalidU32) return {false, "Invalid stock hierarchy", {}, "INVALID_ARGUMENT"};
            std::vector<stock_audit::StockSheetInput> sheetInputs;
            sheetInputs.reserve(count);

            for (u32 i = 0; i < count; ++i) {
                const u32 ssl = sheets[i].denseSlot;
                const EntityId sheetId = scene.entityIds()[ssl];
                stock_audit::StockSheetInput sinp{};
                sinp.id = scene.guids()[ssl].toHex();
                sinp.name = scene.names()[ssl];
                sinp.worldMatrix = Mat4d::unpackAffine(scene.worldFrames()[ssl].packedMm().data());
                if (!resolveCageMm(sheetId, sinp.sheetCage, sinp.coordScale)) continue;

                for (u32 csl = tree[ssl].first; csl != kInvalidU32; csl = tree[csl].next) {
                    if (!(stock[csl].flags & S::Profile)) continue;
                    const auto ch = scene.entityIds()[csl];
                    stock_audit::StockContourInput cinp{};
                    cinp.id = scene.guids()[csl].toHex();
                    cinp.name = scene.names()[csl];
                    cinp.worldMatrix = Mat4d::unpackAffine(scene.worldFrames()[csl].packedMm().data());
                    if (!resolveCageMm(ch, cinp.cage, cinp.coordScale)) continue;
                    for (u32 k = stock[csl].firstUse; k != kInvalidU32; k = stock[k].nextUse)
                        cinp.consumerIds.push_back(scene.guids()[stock[k].consumer].toHex());
                    cinp.consumerCount = static_cast<u32>(cinp.consumerIds.size());
                    sinp.contours.push_back(std::move(cinp));
                }
                sheetInputs.push_back(std::move(sinp));
            }

            auto batch = stock_audit::auditStockBatch(sheetInputs, cutterAllow, edgeAllow, checkEdge);
            if (!batch.ok) {
                return {false, batch.error.empty() ? "Stock audit failed" : batch.error, {}, "INVALID_ARGUMENT"};
            }

            using namespace reply;
            const auto& sum = batch.summary;
            auto summary = record({{"sheetCount", sum.sheetCount}, {"sheetAreaMm2", sum.sheetAreaMm2},
                {"installedAreaMm2", sum.installedAreaMm2}, {"spareAreaMm2", sum.spareAreaMm2},
                {"totalUsedAreaMm2", sum.totalUsedAreaMm2}, {"wasteAreaMm2", sum.wasteAreaMm2},
                {"installedYieldPct", sum.installedYieldPct}, {"spareYieldPct", sum.spareYieldPct},
                {"totalYieldPct", sum.totalYieldPct}, {"installedCount", sum.installedCount},
                {"spareCount", sum.spareCount}, {"violationCount", sum.violationCount}});
            const auto violation = [](const auto& v, const stock_audit::StockSheetReport* sheet = nullptr) {
                auto row = object(sheet ? 12 : 10);
                if (sheet) {
                    field(row, "sheetId", sheet->id);
                    field(row, "sheetName", sheet->name);
                }
                field(row, "kind", v.kind);
                field(row, "idA", v.idA); field(row, "nameA", v.nameA);
                field(row, "idB", v.idB); field(row, "nameB", v.nameB);
                field(row, "gapMm", v.gapMm); field(row, "requiredMm", v.requiredMm);
                field(row, "overlapping", v.overlapping);
                field(row, "pointA", xyz(v.pointA)); field(row, "pointB", xyz(v.pointB));
                return row;
            };
            auto spares = array(batch.spares.size()), violations = array(batch.clearanceViolations.size());
            for (const auto& sp : batch.spares) {
                const auto& r = batch.sheets[sp.sheetIndex];
                const auto& c = r.contours[sp.contourIndex];
                item(spares, record({{"sheetId", r.id}, {"sheetName", r.name}, {"id", c.id}, {"name", c.name},
                    {"areaMm2", c.areaMm2}, {"widthMm", c.widthMm}, {"heightMm", c.heightMm}}));
            }
            for (const auto& bv : batch.clearanceViolations) {
                const auto& r = batch.sheets[bv.sheetIndex];
                item(violations, violation(r.clearanceViolations[bv.violationIndex], &r));
            }
            auto result = CommandResult::fields({{"ok", true}, {"units", "mm"}, {"cutterAllowanceMm", batch.cutterAllowanceMm},
                {"edgeAllowanceMm", batch.edgeAllowanceMm}, {"summary", std::move(summary)}, {"sheets", array()},
                {"spares", std::move(spares)}, {"clearanceViolations", std::move(violations)}});
            result.value->bind(result.value->root, "sheets", std::move(batch.sheets), [violation](const auto& r, Value& row) {
                auto contours = array(r.contours.size()), errors = array(r.clearanceViolations.size());
                for (const auto& c : r.contours)
                    item(contours, record({{"id", c.id}, {"name", c.name}, {"areaMm2", c.areaMm2},
                        {"perimeterMm", c.perimeterMm}, {"widthMm", c.widthMm}, {"heightMm", c.heightMm},
                        {"minGapToPeerMm", c.minGapToPeerMm}, {"minGapToEdgeMm", c.minGapToEdgeMm},
                        {"consumed", c.consumed}, {"spare", c.spare}, {"outOfBounds", c.outOfBounds},
                        {"consumerCount", c.consumerCount}, {"consumerIds", list(c.consumerIds)}}));
                for (const auto& v : r.clearanceViolations) item(errors, violation(v));
                row = record({{"id", r.id}, {"name", r.name}, {"sheetAreaMm2", r.sheetAreaMm2},
                    {"sheetWidthMm", r.sheetWidthMm}, {"sheetHeightMm", r.sheetHeightMm},
                    {"installedAreaMm2", r.installedAreaMm2}, {"spareAreaMm2", r.spareAreaMm2},
                    {"totalUsedAreaMm2", r.totalUsedAreaMm2}, {"wasteAreaMm2", r.wasteAreaMm2},
                    {"installedYieldPct", r.installedYieldPct}, {"spareYieldPct", r.spareYieldPct},
                    {"totalYieldPct", r.totalYieldPct}, {"installedCount", r.installedCount}, {"spareCount", r.spareCount},
                    {"minContourGapMm", r.minContourGapMm}, {"contours", std::move(contours)},
                    {"clearanceViolations", std::move(errors)}});
            });
            return result;
        });

    bus.registerCommand(
        {"diagnostics.normals", "Validate canonical mesh logical crease-aliases, unit-length finite normals, and corner-normal samples",
         {{"id", ArgType::EntityId, true}, {"corners", ArgType::Any, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId eid = *CommandBus::getArg<EntityId>(args, "id");
            if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Entity not alive"};
            if (!meshes) {
                const u32 sl = scene.toDense(eid);
                u32 mi = scene.meshIndices()[sl];
                if (state->effects) {
                    hash::FrameValue params = commandArgsToFrameValue(scene, args);
                    params.set("op", hash::FrameValue::makeString("diagnostics.normals"));
                    params.set("meshIndex", hash::FrameValue::makeNumber(static_cast<f64>(mi)));
                    return suspendForHostEffect(*state, HostEffectKind::MeshReadback, std::move(params));
                }
                return {false, "Mesh diagnostics unavailable without GPU host", {}, "UNAVAILABLE"};
            }
            const auto* mesh = inspectionMesh(scene, *meshes, eid);
            if (!mesh) return {false, "Object has no mesh", {}, "UNSUPPORTED"};
            const CanonicalMesh& cm = *mesh;
            bool hasRequestedCorners = false;
            std::vector<u32> requestedCorners;
            if (const ValueArgument cStr{args, "corners"}; cStr && !cStr.emptyText()) {
                const auto& arr = cStr.value();
                if (arr.kind != FrameValue::Kind::Array) {
                    return {false, "corners must be a JSON array of corner indices", {}, "INVALID_ARGUMENT"};
                }
                hasRequestedCorners = true;
                requestedCorners.reserve(arr.arrayVal.size());
                for (const auto& el : arr.arrayVal) {
                    i64 ci = -1;
                    if (!exactIndex(el, ci) || ci < 0 || static_cast<size_t>(ci) >= cm.indices.size()) {
                        return {false, "Corner index out of range", {}, "INVALID_ARGUMENT"};
                    }
                    requestedCorners.push_back(static_cast<u32>(ci));
                }
            }
            diag::NormalsAuditReport rep{};
            std::string nErr;
            if (diag::evaluateNormalsF32(cm.normals, cm.indices, requestedCorners, hasRequestedCorners, rep, nErr) != view::ViewStatus::Ok) {
                return {false, nErr, {}, "INVALID_ARGUMENT"};
            }
            std::vector<std::array<f32, 3>> cornerSamples;
            cornerSamples.reserve(rep.samples.size());
            for (const auto& s : rep.samples) cornerSamples.push_back({s.normal[0], s.normal[1], s.normal[2]});
            const auto t = geometry::inspectTopology(cm.positions, cm.indices, cm.creaseAngleDeg, cm.patchHardEdges, false);
            using namespace reply;
            auto result = CommandResult::data(object(15), eid);
            auto& root = result.value->root;
            field(root, "meshes", 1);
            field(root, "vertices", cm.positions.size());
            field(root, "logicalVertices", cm.hasSourceRows() ? cm.sourceRows.count : t.uniqueVertices);
            field(root, "triangles", cm.indices.size() / 3);
            field(root, "records", rep.records);
            field(root, "corners", rep.corners);
            field(root, "invalidAliases", rep.invalidAliases);
            field(root, "logicalVertexMismatches", rep.logicalVertexMismatches);
            field(root, "hardEdges", t.hard);
            field(root, "softEdges", t.soft);
            field(root, "aliasMismatches", t.aliasMismatches);
            field(root, "invalidNormals", rep.invalidNormals);
            field(root, "cornerSamples", array());
            field(root, "samples", array());
            field(root, "ok", rep.invalidNormals == 0u);
            result.value->bind(root, "cornerSamples", std::move(cornerSamples), [](auto v, Value& row) {
                tuple(row, v[0], v[1], v[2]);
            });
            result.value->bind(root, "samples", std::move(rep.samples), [](const diag::NormalSample& s, Value& row) {
                row = record({{"corner", s.corner}, {"vertex", s.vertex},
                    {"normal", numbers(s.normal[0], s.normal[1], s.normal[2])}});
            });
            if (rep.invalidNormals) return {false, "Invalid mesh normals"};
            return result;
        });

    bus.registerCommand(
        {"diagnostics.appearance", "Report authored UV corner SHA-256/samples and per-tag material face coverage on an entity",
         {{"id", ArgType::EntityId, true}, {"corners", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive", {}, "NOT_FOUND"};
            if (!meshes) {
                const u32 sl = scene.toDense(id);
                const u32 mi = scene.meshIndices()[sl];
                if (state->effects) {
                    hash::FrameValue params = commandArgsToFrameValue(scene, args);
                    params.set("op", hash::FrameValue::makeString("appearance"));
                    params.set("meshIndex", hash::FrameValue::makeNumber(static_cast<f64>(mi)));
                    return suspendForHostEffect(*state, HostEffectKind::MeshReadback, std::move(params));
                }
                return {false, "Object has no mesh", {}, "INVALID_ARGUMENT"};
            }
            if (!scene.ensureFullPatchMeshes(*meshes, id)) {
                return {false, "Cannot resolve full patch detail", {}, "NOT_READY"};
            }
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (mi >= meshes->size() || (*meshes)[mi].indices.size() < 3u) {
                return {false, "Object has no mesh", {}, "INVALID_ARGUMENT"};
            }
            const CanonicalMesh& cm = (*meshes)[mi];
            const u32 cornerCount = static_cast<u32>(cm.indices.size());
            const u32 triCount = cornerCount / 3u;

            std::vector<u32> reqCorners, reqFaces;
            if (ValueArgument ca{args, "corners"}; ca) {
                std::vector<i64> raw;
                if (!integerList(ca.value(), raw)) return {false, "Invalid corners array", {}, "INVALID_ARGUMENT"};
                for (i64 v : raw) {
                    if (v < 0 || static_cast<u64>(v) >= cornerCount) return {false, "Sample is outside mesh", {}, "INVALID_ARGUMENT"};
                    reqCorners.push_back(static_cast<u32>(v));
                }
            }
            if (ValueArgument fa{args, "faces"}; fa) {
                std::vector<i64> raw;
                if (!integerList(fa.value(), raw)) return {false, "Invalid faces array", {}, "INVALID_ARGUMENT"};
                for (i64 v : raw) {
                    if (v < 0 || static_cast<u64>(v) >= triCount) return {false, "Sample is outside mesh", {}, "INVALID_ARGUMENT"};
                    reqFaces.push_back(static_cast<u32>(v));
                }
            }

            std::vector<f32> cornerUvs;
            if (cm.hasAuthoredUv && cm.uvs.size() == cm.positions.size()) {
                cornerUvs.resize(static_cast<size_t>(cornerCount) * 2u);
                for (u32 c = 0; c < cornerCount; ++c) {
                    const u32 vi = cm.indices[c];
                    const Vec2f uv = (vi < cm.uvs.size()) ? cm.uvs[vi] : Vec2f{0.0f, 0.0f};
                    cornerUvs[static_cast<size_t>(c) * 2u + 0u] = uv.x;
                    cornerUvs[static_cast<size_t>(c) * 2u + 1u] = uv.y;
                }
            }

            struct TagStorage {
                std::string      tagUid;
                std::string      matUid;
                bool             hasMask = false;
                std::vector<u32> words;
            };
            std::vector<TagStorage> tagStore;
            const auto* liveTags = scene.materialTags(id);
            const u32 wordCount = (triCount + 31u) / 32u;
            if (liveTags && !liveTags->empty()) {
                std::optional<PatchCellIndex> idx;
                std::vector<patch_mask::Range> ranges;
                tagStore.reserve(liveTags->size());
                for (const auto& t : *liveTags) {
                    auto& ts = tagStore.emplace_back();
                    ts.tagUid = t.tagUid.isValid() ? t.tagUid.toHex() : "";
                    const u32 matIdx = (t.materialId < scene.materials().size()) ? t.materialId : 0u;
                    ts.matUid = matIdx < scene.materials().size() ? scene.materials()[matIdx].uid.toHex() : "";
                    ts.hasMask = !SceneStore::isUnmaskedMaterialTag(t);
                    if (ts.hasMask) {
                        ts.words.assign(wordCount, 0u);
                        if (t.hasCells()) {
                            if (!cm.triCellIds.empty()) {
                                if (!idx) idx.emplace(scene.patchCellKeysForEntity(id));
                                if (ranges.empty()) ranges = patch_mask::ranges(cm.triCellIds, idx->keys.size());
                                std::vector<u32> resolved;
                                scene.resolveMaterialTagCells(id, t, resolved, nullptr, nullptr, nullptr, &*idx);
                                for (u32 ci : resolved) {
                                    if (ci >= ranges.size()) continue;
                                    const auto [first, cnt] = ranges[ci];
                                    for (u32 f = first; f < first + cnt && f < triCount; ++f) {
                                        ts.words[f >> 5u] |= (1u << (f & 31u));
                                    }
                                }
                            }
                        } else if (!t.maskTriangleCount || t.maskTriangleCount == triCount) {
                            for (u32 f : t.faceIndices) {
                                if (f < triCount) ts.words[f >> 5u] |= (1u << (f & 31u));
                            }
                        }
                    }
                }
            } else if (const u32 baseMid = scene.materialIds()[sl]; baseMid < scene.materials().size()) {
                auto& ts = tagStore.emplace_back();
                ts.tagUid = "";
                ts.matUid = scene.materials()[baseMid].uid.toHex();
                ts.hasMask = false;
            }

            std::vector<material::AppearanceTagInput> tagInputs;
            tagInputs.reserve(tagStore.size());
            for (const auto& ts : tagStore) {
                tagInputs.push_back({ts.tagUid, ts.matUid, ts.hasMask, ts.words});
            }

            material::AppearanceReport rep;
            std::string err;
            const auto st = material::buildAppearanceReport(cornerCount, triCount, cornerUvs, reqCorners, reqFaces, tagInputs, rep, err);
            if (st != material::Status::Ok) {
                return {false, err, {}, material::statusErrorCode(st)};
            }

            reply::Value uvVal;
            if (rep.hasUv) {
                auto uvSamples = reply::array(reqCorners.size());
                for (size_t i = 0; i < reqCorners.size(); ++i) {
                    reply::item(uvSamples, reply::record({
                        {"corner", reqCorners[i]},
                        {"value", reply::numbers(rep.uvSamples[i][0], rep.uvSamples[i][1])}
                    }));
                }
                uvVal = reply::record({
                    {"corners", rep.uvCorners},
                    {"sha256", std::move(rep.uvSha256)},
                    {"samples", std::move(uvSamples)}
                });
            }
            auto matsArr = reply::array(rep.materials.size());
            for (const auto& mr : rep.materials) {
                auto fSamples = reply::array(reqFaces.size());
                for (size_t i = 0; i < reqFaces.size(); ++i) {
                    reply::item(fSamples, reply::record({
                        {"face", reqFaces[i]},
                        {"selected", mr.faceSamples[i] != 0u}
                    }));
                }
                reply::item(matsArr, reply::record({
                    {"tag", mr.tagUid},
                    {"material", mr.materialUid},
                    {"triangles", mr.triangles},
                    {"samples", std::move(fSamples)}
                }));
            }
            return CommandResult::fields({{"uv", std::move(uvVal)}, {"materials", std::move(matsArr)}}, id);
        });

    bus.registerCommand(
        {"diagnostics.frame", "Render N live DX12 frames and report distinct per-frame CPU/GPU timings, scene stats, and Floating Origin",
         {{"frames", ArgType::Int, false}}},
        [&scene, state, hostRender](const CommandArgs& args) -> CommandResult {
            const auto* nFramesP = CommandBus::getArg<i64>(args, "frames");
            const i64 nFrames = nFramesP ? *nFramesP : ((!hostRender() && state->effects) ? 3 : 1);
            if (nFrames < 1) return {false, "frames must be positive", {}, "INVALID_ARGUMENT"};
            if (const auto* hr = hostRender(); hr && hr->measureFrames) {
                std::vector<HostFrameTiming> measured;
                HostWorklistStats wl{};
                u32 rw = 0u, rh = 0u;
                if (!hr->measureFrames(static_cast<u32>(std::min<i64>(nFrames, 1024)), measured, wl, rw, rh)) {
                    return {false, "Failed to measure frame timing"};
                }
                auto frames = reply::array(measured.size());
                for (const auto& t : measured) {
                    reply::item(frames, reply::record({{"id", t.id},
                        {"cpuMs", t.cpuMs}, {"gpuMs", t.gpuMs}, {"prepareMs", t.prepareMs}}));
                }
                auto base = sceneDiagnostics(scene);
                reply::field(base.value->root, "width", rw);
                reply::field(base.value->root, "height", rh);
                reply::field(base.value->root, "timestampQueries", true);
                reply::field(base.value->root, "worklist", reply::record({{"pages", wl.pages},
                    {"visMeshlets", wl.visMeshlets}, {"drawOverflow", wl.drawOverflow},
                    {"largeOverflow", wl.largeOverflow}, {"occludedOverflow", wl.occludedOverflow}}));
                reply::field(base.value->root, "frames", std::move(frames));
                return base;
            }
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::RenderRuntimeOp, reply::record({
                    {"op", "measureFrames"}, {"frames", std::min<i64>(nFrames, 1024)}
                }));
            }
            // Only a rendering host can publish measured frames.
            auto r = sceneDiagnostics(scene);
            reply::field(r.value->root, "frames", reply::array());
            return r;
        });

    bus.registerCommand(
        {"diagnostics.import", "Report imported entities, preserved unknown HASH records, and entity link errors", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            if (state->hasHostImportReport) {
                return CommandResult::data(state->hostImportReport ? *state->hostImportReport : FrameValue::makeNull());
            }
            u32 errs = 0;
            for (u32 i = 0; i < scene.count(); ++i) if (scene.entityError(scene.entityIds()[i])) ++errs;
            return CommandResult::fields({{"entities", scene.count()}, {"unknownHashRecords", scene.unknownHashRecords().size()},
                {"entityErrors", errs}});
        });

    bus.registerCommand(
        {"diagnostics.mesh", "Validate polygon mesh topology, degenerate triangles, NaNs, and SHA-256 geometry digests",
         {{"id", ArgType::EntityId, true}, {"geometry", ArgType::Bool, false},
          {"cells", ArgType::Any, false}, {"volumeOrigin", ArgType::Vec3d, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Mesh not available"};
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            const bool wantGeom = CommandBus::getArg<bool>(args, "geometry") ? *CommandBus::getArg<bool>(args, "geometry") : false;
            if (!meshes) {
                if (state->effects) {
                    hash::FrameValue params = commandArgsToFrameValue(scene, args);
                    params.set("op", hash::FrameValue::makeString("diagnostics.mesh"));
                    params.set("meshIndex", hash::FrameValue::makeNumber(static_cast<f64>(mi)));
                    return suspendForHostEffect(*state, HostEffectKind::MeshReadback, std::move(params));
                }
                HostMeshMeta meta{};
                if (!scene.resolveMeshMeta(mi, meta)) return {false, "Entity has no polygon mesh"};
                if (!wantGeom && !args.contains("cells")) {
                    const Vec3d originMm = scene.meshLocalOrigin(mi) * 1000.0;
                    const auto world = [originMm](Vec3f v) {
                        return reply::xyz(Vec3d{v.x, v.y, v.z} * 1000.0 + originMm);
                    };
                    return CommandResult::fields({{"id", scene.guids()[sl].toHex()},
                        {"vertices", meta.vertexCount}, {"vertexCount", meta.vertexCount},
                        {"triangles", meta.triCount}, {"triangleCount", meta.triCount},
                        {"bounds", reply::record({{"min", world(meta.localBounds.min)}, {"max", world(meta.localBounds.max)}})}}, id);
                }
                return {false, "Mesh not available"};
            }
            if (!scene.ensureFullPatchMeshes(*meshes, id)) return {false, "Cannot resolve full patch detail"};
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            std::vector<f32> posMm;
            std::vector<u32> logIdx;
            bool allFinite = true;
            bool indicesValid = true;
            const u32 vc = wantGeom
                ? extractCanonicalLogicalMesh(cm, posMm, logIdx, allFinite, indicesValid)
                : countCanonicalLogicalVertices(cm);

            const Vec3d originMm = cm.localOrigin * 1000.0;
            const auto world = [originMm](Vec3f v) {
                return reply::xyz(Vec3d{v.x, v.y, v.z} * 1000.0 + originMm);
            };
            auto result = CommandResult::fields({{"id", scene.guids()[sl].toHex()},
                {"vertices", vc}, {"vertexCount", vc}, {"triangles", tc}, {"triangleCount", tc},
                {"bounds", reply::record({{"min", world(cm.bounds.min)}, {"max", world(cm.bounds.max)}})}}, id);
            if (wantGeom) {
                const Vec3d* volOrig = CommandBus::getArg<Vec3d>(args, "volumeOrigin");
                diag::MeshDiagReport mrep{};
                std::string merr;
                const auto mst = diag::evaluateMeshDiagnostics(
                    posMm, logIdx, volOrig != nullptr, volOrig ? *volOrig : Vec3d{}, originMm, {}, mrep, merr);
                if (mst != view::ViewStatus::Ok) {
                    return {false, merr, {}, "INVALID_ARGUMENT"};
                }
                const bool effFinite = allFinite && mrep.finite;
                const bool effIdxOk  = indicesValid && mrep.indicesValid;
                auto& root = result.value->root;
                reply::field(root, "finite", effFinite);
                reply::field(root, "indicesValid", effIdxOk);
                reply::field(root, "signedVolume", (effFinite && effIdxOk) ? mrep.signedVolume : 0.0);
                reply::field(root, "positionsSHA256", mrep.positionsSHA256);
                reply::field(root, "indicesSHA256", mrep.indicesSHA256);
            }
            return result;
        });

    bus.registerCommand(
        {"diagnostics.pixels", "Read exact viewport framebuffer RGBA colors at CSS screen coordinates",
         {{"points", ArgType::Any, true}, {"presentation", ArgType::Bool, false}}},
        [&scene, state, hostRender, parsePixelPoints, buildPixelReply](const CommandArgs& args) -> CommandResult {
            std::vector<std::array<f64, 2>> pts;
            if (!parsePixelPoints(args, pts)) {
                return {false, "Expected pixel coordinates", {}, "INVALID_ARGUMENT"};
            }
            if (const auto* hr = hostRender(); hr && hr->readViewportPixels) {
                return buildPixelReply(hr->readViewportPixels(pts), false, false);
            }
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::RenderRuntimeOp, reply::record({
                    {"op", "viewportPixels"}, {"args", commandArgsToFrameValue(scene, args)}
                }));
            }
            return CommandResult::fields({{"available", false}, {"pixels", reply::array()}, {"nonBackgroundPixels", 0}});
        });

    bus.registerCommand(
        {"diagnostics.replicas", "Report generator-expanded occurrences (Instance, Symmetry, Cloner) and mirror determinants",
         {{"id", ArgType::EntityId, true}, {"limit", ArgType::Int, false}, {"offset", ArgType::Int, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            if (!meshes && state->effects) {
                return suspendHostCommand(*state, scene, HostEffectKind::MeshReadback, "diagnosticsReplicas", args);
            }
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto* requested = CommandBus::getArg<i64>(args, "limit");
            const i64 limit = requested ? *requested : INT64_MAX;
            const auto* start = CommandBus::getArg<i64>(args, "offset");
            const i64 offset = start ? *start : 0;
            if (offset < 0 || limit < 0) return {false, "Offset and limit must be non-negative"};
            std::vector<EvaluatedOccurrence> allOccs;
            const u32 ownerSlot = scene.toDense(id);
            const EntityKind gk = scene.kinds()[ownerSlot];
            const bool isFileInst = (gk == EntityKind::Instance) &&
                scene.instanceParams(id) && !scene.instanceParams(id)->externalFile.empty() &&
                !scene.instanceParams(id)->sourceGuid.isValid();
            std::string genErr;
            bool recoverable = false;
            if (gk == EntityKind::Instance || gk == EntityKind::Symmetry || gk == EntityKind::Cloner) {
                if (!scene.collectGeneratorOccurrencesFor(id, allOccs, true, &genErr, &recoverable)) {
                    if (recoverable) {
                        for (const auto& prev : scene.lastEvaluatedOccurrences()) {
                            if (prev.ownerId == id || scene.isAncestorOf(id, prev.ownerId)) allOccs.push_back(prev);
                        }
                    }
                }
            } else {
                scene.collectEvaluatedOccurrences(allOccs, true);
            }
            const bool ownerVisible = scene.isSlotVisibleEffective(ownerSlot);
            std::vector<replica::DiagCopyInput> inputs;
            inputs.reserve(allOccs.size());
            for (const auto& o : allOccs) {
                const bool inScope = (o.ownerId == id || scene.isAncestorOf(id, o.ownerId));
                if (!inScope) continue;
                const bool isDirect = (o.ownerId == id) && (o.sourceId != id || isFileInst);
                const u32 srcSlot = scene.isAlive(o.sourceId) ? scene.toDense(o.sourceId) : ownerSlot;
                u32 vCount = 0u, tCount = 0u;
                bool isCurve = false;
                if (meshes && o.meshIndex < meshes->size()) {
                    vCount = static_cast<u32>((*meshes)[o.meshIndex].positions.size());
                    tCount = static_cast<u32>((*meshes)[o.meshIndex].indices.size() / 3u);
                } else if (HostMeshMeta meta{}; !meshes && scene.resolveMeshMeta(o.meshIndex, meta)) {
                    vCount = meta.vertexCount;
                    tCount = meta.triCount;
                } else if (o.meshIndex == kInvalidU32) {
                    isCurve = true;
                }
                Mat4d worldMm = o.world;
                for (int k = 12; k < 15; ++k) worldMm.m[k] *= 1000.0;
                replica::DiagCopyInput d{};
                d.ownerSlot     = ownerSlot;
                d.sourceSlot    = srcSlot;
                d.vertexCount   = vCount;
                d.triangleCount = tCount;
                d.flags         = ((ownerVisible && (o.flags & kEntityVisible)) ? replica::kOccVisible : 0u) |
                                  (isCurve ? replica::kOccCurve : 0u);
                d.worldMm       = worldMm.packedAffine();
                d.inOwnerScope  = true;
                d.isDirectCopy  = isDirect;
                inputs.push_back(d);
            }
            Mat4d ownerWorldMm = scene.worldTransforms()[ownerSlot];
            for (int k = 12; k < 15; ++k) ownerWorldMm.m[k] *= 1000.0;
            replica::ReplicaDiagReport rep{};
            std::string diagErr;
            if (!replica::sliceReplicaDiagnostics(ownerWorldMm,
                                                  inputs, offset, limit, rep, &diagErr)) {
                return {false, diagErr};
            }
            struct CopyOut {
                Guid128 source;
                bool curve;
                bool visible;
                u32 vertices;
                u32 triangles;
                PackedFrame matrixMm;
                PackedFrame worldMm;
            };
            std::vector<CopyOut> selected;
            selected.reserve(rep.copies.size());
            for (const auto& c : rep.copies) {
                const Guid128 srcGuid = (c.sourceSlot < scene.count()) ? scene.guids()[c.sourceSlot] : scene.guids()[ownerSlot];
                selected.push_back({srcGuid, c.curve, c.visible, c.vertexCount, c.triangleCount, c.matrixMm, c.worldMm});
            }
            auto result = CommandResult::fields({
                {"id", scene.guids()[ownerSlot].toHex()},
                {"count", rep.count},
                {"visible", rep.visible},
                {"triangles", rep.triangles},
                {"occurrences", rep.occurrences},
                {"mirrored", rep.mirrored},
                {"hasActiveGenerators", scene.hasActiveGenerators()},
                {"distribution", reply::Value{}},
                {"resources", reply::Value{}},
                {"copies", reply::array()}
            }, id);
            result.value->bind(result.value->root, "copies", std::move(selected), [](const CopyOut& copy, auto& row) {
                row = reply::record({
                    {"source", copy.source.toHex()},
                    {"curve", copy.curve},
                    {"visible", copy.visible},
                    {"matrix", reply::matrix(Mat4d::unpackAffine(copy.matrixMm.data()), 4)},
                    {"worldMatrix", reply::matrix(Mat4d::unpackAffine(copy.worldMm.data()), 4)},
                    {"vertices", copy.vertices},
                    {"triangles", copy.triangles}
                });
            });
            return result;
        });

    bus.registerCommand(
        {"diagnostics.softSelection", "Report Soft Selection state, radius, and weights for requested vertices",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const ValueArgument vStr{args, "vertices"};
            if (!vStr || vStr.emptyText()) return {false, "vertices array is required"};
            const auto& arr = vStr.value();
            if (arr.kind != FrameValue::Kind::Array) {
                return {false, "vertices must be a JSON array of vertex indices"};
            }
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            std::vector<f32> outWeights;
            u32 influenced = 0u;
            if (!meshes && state->effects) {
                hash::FrameValue params = commandArgsToFrameValue(scene, args);
                params.set("op", hash::FrameValue::makeString("diagnostics.softSelection"));
                params.set("meshIndex", hash::FrameValue::makeNumber(static_cast<f64>(mi)));
                return suspendForHostEffect(*state, HostEffectKind::MeshReadback, std::move(params));
            }
            if (!arr.arrayVal.empty()) {
                if (!meshes) {
                    HostMeshMeta meta{};
                    if (!scene.resolveMeshMeta(mi, meta)) return {false, "Entity has no polygon mesh"};
                    const u32 nVerts = meta.vertexCount;
                    std::vector<u32> reqVerts;
                    reqVerts.reserve(arr.arrayVal.size());
                    for (const auto& el : arr.arrayVal) {
                        i64 vi = -1;
                        if (!exactIndex(el, vi) || vi < 0 || static_cast<u32>(vi) >= nVerts) {
                            return {false, "Vertex index out of range"};
                        }
                        reqVerts.push_back(static_cast<u32>(vi));
                    }
                    if (!state->softSelEnabled) {
                        outWeights.assign(reqVerts.size(), 0.0f);
                    } else if (state->effects) {
                        hash::FrameValue params = commandArgsToFrameValue(scene, args);
                        params.set("op", hash::FrameValue::makeString("diagnostics.softSelection"));
                        params.set("meshIndex", hash::FrameValue::makeNumber(static_cast<f64>(mi)));
                        return suspendForHostEffect(*state, HostEffectKind::MeshReadback, std::move(params));
                    } else {
                        return {false, "Entity has no polygon mesh"};
                    }
                } else {
                    if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
                    const auto topo = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]);
                    const u32 nVerts = topo.logicalVertexCount();
                    std::vector<u32> reqVerts;
                    reqVerts.reserve(arr.arrayVal.size());
                    for (const auto& el : arr.arrayVal) {
                        i64 vi = -1;
                        if (!exactIndex(el, vi) || vi < 0 || static_cast<u32>(vi) >= nVerts) {
                            return {false, "Vertex index out of range"};
                        }
                        reqVerts.push_back(static_cast<u32>(vi));
                    }
                    bool softEn = state->softSelEnabled;
                    f64 softRadMm = state->softSelRadius;
                    if (state->viewport.getSoftSelection) state->viewport.getSoftSelection(softEn, softRadMm);
                    if (!softEn) {
                        outWeights.assign(reqVerts.size(), 0.0f);
                    } else {
                        std::vector<u32> seeds;
                        if (getLiveSelectionMode(state) == "vertex" && scene.selectedEntity() == id) {
                            for (const auto& tok : state->selectedComponents) {
                                u32 vi = 0;
                                if (comp_sel::parseStrictU32(tok, vi) && vi < nVerts) seeds.push_back(vi);
                            }
                        }
                        JobSystem jobs(1);
                        scene.evaluateHierarchy(jobs);
                        const f64 radMeters = softRadMm * 0.001;
                        const Mat4d worldM = scene.worldTransforms()[scene.toDense(id)];
                        const std::vector<f32> allWeights = mesh_edit::computeSoftSelectionWeights(topo, seeds, radMeters, &worldM);
                        for (f32 w : allWeights) if (w > 0.0f) ++influenced;
                        outWeights.reserve(reqVerts.size());
                        for (u32 vi : reqVerts) outWeights.push_back(vi < allWeights.size() ? allWeights[vi] : 0.0f);
                    }
                }
            }
            bool repEn = state->softSelEnabled;
            f64 repRadMm = state->softSelRadius;
            if (state->viewport.getSoftSelection) state->viewport.getSoftSelection(repEn, repRadMm);
            auto result = CommandResult::fields({{"id", scene.guids()[scene.toDense(id)].toHex()},
                {"enabled", repEn}, {"influenced", influenced}, {"radius", repRadMm},
                {"falloff", state->softSelFalloff}, {"weights", reply::array()}}, id);
            result.value->bind(result.value->root, "weights", std::move(outWeights),
                [](f32 weight, auto& target) { reply::assign(target, weight); });
            return result;
        });

    registerCoreDocumentation(bus, scene, state);

    // =========================================================================
    // 12. Plugin Host (`plugins.list/describe/create/command` — exact Web schemas) & Local Collab
    // =========================================================================
    registerCorePluginsReadOnly(bus, state);

    bus.registerCommand(
        {"plugins.create", "Create a declared plugin authoring owner; native JavaScript execution is unavailable",
         {{"plugin", ArgType::String, true}, {"type", ArgType::String, false}}},
        [&scene, state](const CommandArgs& args) -> CommandResult {
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::PluginRuntimeOp,
                    reply::record({{"op", "create"}, {"args", commandArgsToFrameValue(scene, args)}}));
            }
            const std::string& pid = *CommandBus::getArg<std::string>(args, "plugin");
            const PluginManifest* manifest = state->plugins->find(pid);
            if (!manifest) return {false, "Plugin not found: " + pid};
            if (!manifest->enabled) return {false, "Plugin is disabled: " + pid};
            const auto* requested = CommandBus::getArg<std::string>(args, "type");
            const std::string type = requested ? *requested : manifest->objects.empty() ? "" : manifest->objects.front();
            if (type.empty() || std::find(manifest->objects.begin(), manifest->objects.end(), type) == manifest->objects.end()) {
                return {false, "Undeclared plugin object type: " + type};
            }
            const FrameValue* definitions = manifest->metadata.findKey("objects");
            const FrameValue* definition = nullptr;
            if (definitions && definitions->kind == FrameValue::Kind::Array) {
                for (const auto& candidate : definitions->arrayVal) {
                    const auto* candidateType = candidate.findKey("type");
                    if (candidateType && candidateType->kind == FrameValue::Kind::String && candidateType->strVal == type) {
                        definition = &candidate; break;
                    }
                }
            }
            if (!definition) return {false, "Canonical plugin object definition is unavailable"};
            hash::FrameValue parameters{}; parameters.kind = hash::FrameValue::Kind::Object;
            if (const auto* fields = definition->findKey("fields"); fields && fields->kind == FrameValue::Kind::Object) {
                for (const auto& [key, value] : fields->objectVal) {
                    const FrameValue* initial = &value;
                    if (value.kind == FrameValue::Kind::Array) {
                        if (value.arrayVal.empty()) return {false, "Plugin choices must not be empty"};
                        initial = &value.arrayVal.front();
                    }
                    parameters.objectVal.emplace_back(key, *initial);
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
            auto previousSelection = scene.captureSelection();
            EntityCreateDesc desc{};
            const auto* name = definition->findKey("name");
            desc.name = name && name->kind == FrameValue::Kind::String ? name->strVal : type;
            desc.kind = EntityKind::Group;
            const EntityId id = scene.createEntity(desc);
            scene.setOpaqueObjectParams(id, encoded);
            scene.selectSingle(id);
            const EntitySnapshot snapshot = scene.snapshotEntity(id);
            history::SelectionEdit selOp{};
            selOp.modeFlags     = history::kSelApplyUndo | history::kSelApplyRedo;
            selOp.beforeOrdered = std::move(previousSelection.ordered);
            selOp.beforePrimary = previousSelection.primary;
            selOp.afterOrdered  = {snapshot.guid};
            selOp.afterPrimary  = snapshot.guid;
            HistoryEntry h{"Create Plugin Authoring", {}};
            h.ops.push_back(HistoryEntityCreateOp{snapshot});
            h.ops.push_back(std::move(selOp));
            scene.commitHistory(std::move(h));
            return CommandResult::fields({{"plugin", pid}, {"type", type}, {"id", snapshot.guid.toHex()},
                {"runtime", "unavailable"}, {"authoringOnly", true}}, id);
        });

    bus.registerCommand(
        {"plugins.command", "Invoke a declared native plugin command or host availability diagnostic",
         {{"id", ArgType::String, true}, {"operation", ArgType::String, true}, {"args", ArgType::Any, false}}},
        [&bus, &scene, state](const CommandArgs& args) -> CommandResult {
            if (state->effects) {
                return suspendForHostEffect(*state, HostEffectKind::PluginRuntimeOp,
                    reply::record({{"op", "command"}, {"args", commandArgsToFrameValue(scene, args)}}));
            }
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
            std::string target = declared->targetCommand;
            if (target.empty()) target = pid + "." + operation;
            const bool available = bus.hasCommand(target);
            // Resolve the manifest before lending admission. Only this synchronous
            // call may reuse the plugin ticket. A reentrant public request stays busy.
            if (const auto* input = CommandBus::getArg<DeclaredArguments>(args, "args")) {
                if (available) return input->invoke(target);
                if (declared->nativeHostDiagnostic && !input->empty) return {false, "Invalid plugin status arguments"};
            } else {
                const auto* text = CommandBus::getArg<std::string>(args, "args");
                if (text && text->empty()) return {false, "Plugin args must be an object"};
                auto direct = callDeclaredPluginText(bus, scene, target, text ? std::string_view(*text) : std::string_view{}, !available);
                if (available || !direct.ok) return direct;
            }
            if (!declared->nativeHostDiagnostic)
                return {false, "Plugin command is unavailable: '" + pid + "." + operation + "' has no registered native handler"};
            auto status = CommandResult::fields({{"plugin", pid}, {"runtime", "unavailable"}, {"available", false},
                {"reason", "JavaScript plugin activation is not available in the native host"}});
            if (owner) {
                reply::field(status.value->root, "owner", token);
                reply::field(status.value->root, "type", owner->findKey("type")->strVal);
            }
            return status;
        });
}

} // namespace frame::editor::ai_detail
