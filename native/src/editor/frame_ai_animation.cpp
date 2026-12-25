#include "frame_ai_internal.hpp"

namespace frame::editor::ai_detail {

void registerAnimationAndUv(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();
    auto resolveEntity = makeResolveEntity(scene);
    auto commitMeshUndo = makeCommitMeshUndo(scene, meshes, state);

    // =========================================================================
    // 7. Animation & Curves (12 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(
        {"animation.capture", "Capture PSR keyframes for entity at current frame",
         {{"id", ArgType::EntityId, false}, {"vertices", ArgType::Any, false}}},
        [&scene, resolveEntity](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args, "id");
            if (!scene.isAlive(id)) return {false, "Select an entity to keyframe"};
            const f64 frame = scene.animation().timeline().currentFrame;
            if (!scene.animation().setEntityPsrKeysWithUndo(scene, id, frame)) return {false, "Failed to set keyframe"};
            return {true, "Keyframed @" + std::to_string(static_cast<int>(std::lround(frame))), id};
        });

    bus.registerCommand(
        {"animation.inspect", "Inspect timeline range, playhead, FPS, playback state, and tracks",
         {{"id", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& tl = scene.animation().timeline();
            const EntityId filterId = CommandBus::getArg<EntityId>(args, "id") ? *CommandBus::getArg<EntityId>(args, "id") : EntityId::invalid();
            const Guid128 filterGuid = (filterId.isValid() && scene.isAlive(filterId)) ? scene.guids()[scene.toDense(filterId)] : Guid128{};
            std::ostringstream oss;
            oss << "{\"currentFrame\":" << tl.currentFrame
                << ",\"frame\":" << tl.currentFrame
                << ",\"startFrame\":" << tl.startFrame
                << ",\"endFrame\":" << tl.endFrame
                << ",\"total\":" << tl.endFrame
                << ",\"fps\":" << tl.fps
                << ",\"playing\":" << (tl.playing ? "true" : "false")
                << ",\"loop\":" << (tl.loop ? "true" : "false")
                << ",\"tracks\":" << scene.animation().tracks().size()
                << ",\"channels\":[";
            bool firstCh = true;
            for (const auto& tr : scene.animation().tracks()) {
                if (filterGuid.isValid() && tr.targetGuid != filterGuid) continue;
                if (!firstCh) oss << ",";
                firstCh = false;
                const std::string chPath = (tr.channel == AnimChannelKind::CustomProperty && !tr.propertyPath.empty())
                                               ? tr.propertyPath
                                               : std::string(animChannelName(tr.channel));
                oss << "{\"target\":" << jsonEscapeStr(tr.targetGuid.toHex())
                    << ",\"path\":" << jsonEscapeStr(chPath)
                    << ",\"keys\":" << tr.keys.size() << "}";
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"animation.key", "Set a keyframe on an entity or material channel/path at frame",
         {{"id", ArgType::Any, true}, {"path", ArgType::String, true},
          {"frame", ArgType::Int, true}, {"value", ArgType::Any, true}, {"interpolation", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId id = EntityId::invalid();
            Guid128 g{};
            bool isMatTarget = false;
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "id")) {
                id = *eid;
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                g = scene.guids()[scene.toDense(id)];
            } else if (const auto* iRaw = CommandBus::getArg<i64>(args, "id")) {
                id = EntityId{static_cast<u32>(*iRaw)};
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                g = scene.guids()[scene.toDense(id)];
            } else if (const auto* sId = CommandBus::getArg<std::string>(args, "id"); sId && !sId->empty()) {
                if (sId->rfind("mat:", 0) == 0) {
                    const auto mg = Guid128::fromHex(sId->substr(4));
                    if (!mg) return {false, "Invalid material UID"};
                    const u32 mid = scene.findMaterialByGuid(*mg);
                    if (mid >= scene.materials().size() || scene.isDefaultMaterial(mid)) {
                        return {false, "Address an editable material"};
                    }
                    g = *mg;
                    isMatTarget = true;
                } else if (auto eg = Guid128::fromHex(*sId)) {
                    id = scene.findByGuid(*eg);
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                    g = *eg;
                } else {
                    char* ep = nullptr;
                    const unsigned long raw = std::strtoul(sId->c_str(), &ep, 10);
                    if (ep && *ep == '\0') id = EntityId{static_cast<u32>(raw)};
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                    g = scene.guids()[scene.toDense(id)];
                }
            } else {
                return {false, "id is required"};
            }
            const std::string& path = *CommandBus::getArg<std::string>(args, "path");
            const std::string pLo = toLowerCopy(path);
            const i64 fInt = *CommandBus::getArg<i64>(args, "frame");
            if (fInt < 0 || fInt > 10000000) return {false, "frame must be in [0, 10000000]", {}, "INVALID_ARGUMENT"};
            const f64 frame = static_cast<f64>(fInt);

            InterpMode interp = (pLo == "position" || pLo == "rotation" || pLo == "scale")
                                    ? InterpMode::CubicBezier : InterpMode::Linear;
            if (const auto* is = CommandBus::getArg<std::string>(args, "interpolation"); is && !is->empty()) {
                const std::string il = toLowerCopy(*is);
                if (il == "hard" || il == "linear") interp = InterpMode::Linear;
                else if (il == "soft" || il == "cubic" || il == "bezier") interp = InterpMode::CubicBezier;
                else if (il == "step") interp = InterpMode::Step;
                else return {false, "Invalid interpolation mode: " + *is};
            }

            std::vector<f64> vals;
            if (const auto* d = CommandBus::getArg<f64>(args, "value")) vals.push_back(*d);
            else if (const auto* iv = CommandBus::getArg<i64>(args, "value")) vals.push_back(static_cast<f64>(*iv));
            else if (const auto* v3 = CommandBus::getArg<Vec3d>(args, "value")) {
                vals = {v3->x, v3->y, v3->z};
            } else if (const auto* s = CommandBus::getArg<std::string>(args, "value")) {
                vals = parseFlatNumbers(*s);
            }
            if (vals.empty()) return {false, "value is required"};
            for (f64 v : vals) {
                if (!std::isfinite(v)) return {false, "Keyframe value must be finite"};
            }

            auto& anim = scene.animation();
            std::vector<AnimationTrack> beforeTracks = anim.tracks();
            const f64 beforeEndFrame = anim.timeline().endFrame;
            const u64 beforeRev = anim.revision();
            std::vector<std::function<void(SceneStore&)>> restoreBefore;
            auto noteRestorer = [&](AnimChannelKind ch, std::string_view prop = {}) {
                if (auto fn = anim.captureUnkeyedAuthoringRestorer(scene, g, ch, prop)) {
                    restoreBefore.push_back(std::move(fn));
                }
            };

            if (isMatTarget) {
                std::string prop = path;
                if (prop.rfind("material:", 0) == 0) prop.erase(0, 9);
                else if (prop.rfind("mat.", 0) == 0) prop.erase(0, 4);
                if (prop == "h") { noteRestorer(AnimChannelKind::MatHue); anim.setKey(g, AnimChannelKind::MatHue, frame, vals[0], interp); }
                else if (prop == "rough") { noteRestorer(AnimChannelKind::MatRough); anim.setKey(g, AnimChannelKind::MatRough, frame, vals[0], interp); }
                else if (prop == "metal") { noteRestorer(AnimChannelKind::MatMetal); anim.setKey(g, AnimChannelKind::MatMetal, frame, vals[0], interp); }
                else if (prop == "opac") { noteRestorer(AnimChannelKind::MatOpac); anim.setKey(g, AnimChannelKind::MatOpac, frame, vals[0], interp); }
                else { const std::string mp = "mat." + prop; noteRestorer(AnimChannelKind::CustomProperty, mp); anim.setKey(g, AnimChannelKind::CustomProperty, frame, vals[0], interp, mp); }
            } else if (pLo == "position" || pLo == "rotation" || pLo == "scale") {
                if (vals.size() != 3u) return {false, "PSR key requires a 3-element vector"};
                if (pLo == "scale") {
                    for (int k = 0; k < 3; ++k) {
                        if (vals[k] < 1e-9 || vals[k] > 1e150) {
                            return {false, "Scale must be positive finite numbers within safe range", {}, "INVALID_ARGUMENT"};
                        }
                    }
                } else {
                    for (int k = 0; k < 3; ++k) {
                        if (std::abs(vals[k]) > 1e150) {
                            return {false, "Keyframe transform value overflows safe finite range", {}, "INVALID_ARGUMENT"};
                        }
                    }
                }
                const f64 unitMul = (pLo == "position") ? 0.001 : 1.0;
                const AnimChannelKind chs[3] = {
                    (pLo == "position") ? AnimChannelKind::PosX : (pLo == "rotation" ? AnimChannelKind::RotX : AnimChannelKind::SclX),
                    (pLo == "position") ? AnimChannelKind::PosY : (pLo == "rotation" ? AnimChannelKind::RotY : AnimChannelKind::SclY),
                    (pLo == "position") ? AnimChannelKind::PosZ : (pLo == "rotation" ? AnimChannelKind::RotZ : AnimChannelKind::SclZ),
                };
                for (int k = 0; k < 3; ++k) {
                    noteRestorer(chs[k]);
                    anim.setKey(g, chs[k], frame, vals[k] * unitMul, interp);
                }
                auto worldMatSafe = [](const Mat4d& m) -> bool {
                    for (f64 v : m.m) {
                        if (!std::isfinite(v)) return false;
                    }
                    return SceneFrame(m).finite();
                };
                if (!worldMatSafe(anim.evaluateEntityWorldAt(scene, id, frame)) ||
                    !worldMatSafe(anim.evaluateEntityWorldAt(scene, id, anim.timeline().currentFrame))) {
                    anim.tracksMut() = std::move(beforeTracks);
                    anim.timeline().endFrame = beforeEndFrame;
                    return {false, "Animated transform overflows finite range", {}, "INVALID_ARGUMENT"};
                }
            } else {
                noteRestorer(AnimChannelKind::CustomProperty, path);
                anim.setKey(g, AnimChannelKind::CustomProperty, frame, vals[0], interp, path);
            }

            const f64 afterEndFrame = std::max(beforeEndFrame, frame);
            anim.timeline().endFrame = afterEndFrame;
            if (anim.revision() == beforeRev && afterEndFrame == beforeEndFrame) {
                return {true, "{\"id\":" + jsonEscapeStr(g.toHex()) + ",\"path\":" + jsonEscapeStr(path) +
                              ",\"frame\":" + std::to_string(static_cast<i64>(std::llround(frame))) + "}", id};
            }
            std::vector<AnimationTrack> afterTracks = anim.tracks();
            HistoryCustomOp op{};
            op.approxBytes = AnimationSystem::trackSnapshotBytes(beforeTracks) +
                             AnimationSystem::trackSnapshotBytes(afterTracks) +
                             sizeof(op) +
                             restoreBefore.capacity() * (sizeof(std::function<void(SceneStore&)>) + 256u) + 256u;
            op.sceneUndoFn = [b = std::move(beforeTracks), beforeEndFrame,
                              restore = std::move(restoreBefore)](SceneStore& self) {
                self.animation().tracksMut() = b;
                self.animation().timeline().endFrame = beforeEndFrame;
                for (const auto& apply : restore) apply(self);
                self.animation().evaluateIntoScene(self, self.animation().timeline().currentFrame);
            };
            op.sceneRedoFn = [a = std::move(afterTracks), afterEndFrame](SceneStore& self) {
                self.animation().tracksMut() = a;
                self.animation().timeline().endFrame = afterEndFrame;
                self.animation().evaluateIntoScene(self, self.animation().timeline().currentFrame);
            };
            scene.commitHistory(HistoryEntry{"Set Animation Key", {std::move(op)}});
            anim.evaluateIntoScene(scene, anim.timeline().currentFrame);
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return {true, "{\"id\":" + jsonEscapeStr(g.toHex()) + ",\"path\":" + jsonEscapeStr(path) +
                          ",\"frame\":" + std::to_string(static_cast<i64>(std::llround(frame))) + "}", id};
        });

    bus.registerCommand(
        {"animation.loop", "Enable or disable timeline loop playback",
         {{"enabled", ArgType::Bool, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            auto& tl = scene.animation().timeline();
            tl.loop = *CommandBus::getArg<bool>(args, "enabled");
            return {true, tl.loop ? "Loop ON" : "Loop OFF"};
        });

    bus.registerCommand({"animation.play", "Start timeline playback", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            scene.animation().resetPlaybackClock();
            scene.animation().timeline().playing = true;
            return {true, "Playing"};
        });
    bus.registerCommand({"animation.pause", "Pause timeline playback", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            scene.animation().stopPlayback();
            return {true, "Paused"};
        });

    bus.registerCommand(
        {"animation.seek", "Seek timeline to frame and evaluate animation",
         {{"frame", ArgType::Int, true}, {"fromFrame", ArgType::Int, false}, {"includeObjects", ArgType::Bool, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const i64 fInt = *CommandBus::getArg<i64>(args, "frame");
            if (fInt < 0 || fInt > 10000000) return {false, "frame must be in [0, 10000000]", {}, "INVALID_ARGUMENT"};
            auto& tl = scene.animation().timeline();
            if (const auto* fromF = CommandBus::getArg<i64>(args, "fromFrame")) {
                if (tl.playing || std::llround(tl.currentFrame) != *fromF) {
                    return {false, "STALE_FRAME: The native playhead moved before this seek"};
                }
            }
            scene.animation().stopPlayback();
            const f64 f = static_cast<f64>(fInt);
            tl.endFrame = std::max(tl.endFrame, f);
            tl.currentFrame = f;
            if (fInt == 0) {
                scene.restoreAllSplinePhysicsToRest();
            }
            scene.animation().evaluateIntoScene(scene, f);
            if (meshes) {
                scene.animation().evaluatePointDeforms(scene, *meshes, f);
            }
            if (meshes && fInt == 0 && scene.hasActivePhysics()) {
                std::vector<u32> reb;
                scene.evaluateCadGenerators(*meshes, reb);
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            return {true, "{\"frame\":" + std::to_string(fInt) + "}"};
        });

    bus.registerCommand(
        {"animation.sampleTransforms", "Sample entity world transforms at timeSec",
         {{"ids", ArgType::EntityList, true}, {"timeSec", ArgType::Double, true}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "ids must not be empty"};
            // Validate every entity BEFORE temporarily evaluating another frame!
            for (EntityId eid : ids) {
                if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Entity not alive"};
            }
            const f64 tSec = readDouble(args, "timeSec", 0.0);
            if (!std::isfinite(tSec)) return {false, "timeSec must be finite"};
            const auto& tl = scene.animation().timeline();
            const f64 targetF = tSec * std::max(1.0, tl.fps);
            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"timeSec\":" << tSec << ",\"items\":[";
            for (size_t i = 0; i < ids.size(); ++i) {
                // Pure read-only world evaluation at targetF (never clobbers live transforms or transformRevision, C13-01c)
                const Mat4d wm = scene.animation().evaluateEntityWorldAt(scene, ids[i], targetF);
                const Vec3d wp = wm.translationVec();
                if (i > 0) oss << ",";
                oss << "{\"id\":" << jsonEscapeStr(scene.guids()[scene.toDense(ids[i])].toHex())
                    << ",\"pos\":[" << wp.x << "," << wp.y << "," << wp.z << "]"
                    << ",\"matrix\":[";
                for (int c = 0; c < 16; ++c) {
                    if (c > 0) oss << ",";
                    const f64 val = (c == 12 || c == 13 || c == 14) ? (wm.m[c] * 1000.0) : wm.m[c];
                    oss << val;
                }
                oss << "]}";
            }
            oss << "]}";
            return {true, oss.str(), ids[0]};
        });

    bus.registerCommand(
        {"animation.tangent", "Configure keyframe tangent handle vector on an entity's tracks",
         {{"id", ArgType::EntityId, true}, {"frame", ArgType::Int, true},
          {"side", ArgType::String, true}, {"vector", ArgType::Vec3d, true}, {"independent", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const Guid128 g = scene.guids()[scene.toDense(id)];
            const f64 targetF = static_cast<f64>(*CommandBus::getArg<i64>(args, "frame"));
            const std::string side = toLowerCopy(*CommandBus::getArg<std::string>(args, "side"));
            if (side != "in" && side != "out") {
                return {false, "Invalid tangent side: " + side + " (expected in|out)"};
            }
            const Vec3d vec = *CommandBus::getArg<Vec3d>(args, "vector");
            if (!std::isfinite(vec.x) || !std::isfinite(vec.y) || !std::isfinite(vec.z)) {
                return {false, "Tangent vector must be finite"};
            }
            const bool indep = CommandBus::getArg<bool>(args, "independent") ? *CommandBus::getArg<bool>(args, "independent") : false;

            // Locate matching position tracks at targetF BEFORE mutating
            bool foundAny = false;
            for (const auto& tr : scene.animation().tracks()) {
                if (tr.targetGuid != g) continue;
                if (tr.channel != AnimChannelKind::PosX && tr.channel != AnimChannelKind::PosY && tr.channel != AnimChannelKind::PosZ) continue;
                for (const auto& k : tr.keys) {
                    if (std::abs(k.frame - targetF) <= 1e-3) { foundAny = true; break; }
                }
            }
            if (!foundAny) return {false, "No position keyframe found at frame"};

            struct TrackKeysSnap {
                AnimChannelKind       channel;
                std::vector<Keyframe> keys;
            };
            std::vector<TrackKeysSnap> beforeSnaps, afterSnaps;
            // Compute existing 3D spatial in/out lengths BEFORE editing so opposite handle preserves |other|/|old| ratio!
            Vec3d oldInM{0, 0, 0}, oldOutM{0, 0, 0};
            for (const auto& tr : scene.animation().tracks()) {
                if (tr.targetGuid != g) continue;
                const int ax = (tr.channel == AnimChannelKind::PosX) ? 0 : (tr.channel == AnimChannelKind::PosY ? 1 : (tr.channel == AnimChannelKind::PosZ ? 2 : -1));
                if (ax < 0) continue;
                for (const auto& k : tr.keys) {
                    if (std::abs(k.frame - targetF) <= 1e-3) {
                        if (ax == 0) { oldInM.x = k.inTangent.y; oldOutM.x = k.outTangent.y; }
                        else if (ax == 1) { oldInM.y = k.inTangent.y; oldOutM.y = k.outTangent.y; }
                        else { oldInM.z = k.inTangent.y; oldOutM.z = k.outTangent.y; }
                    }
                }
            }
            const f64 oldSideLen = (side == "in") ? length(oldInM) : length(oldOutM);
            const f64 oldOtherLen = (side == "in") ? length(oldOutM) : length(oldInM);
            const f64 oppRatio = (oldSideLen > 1e-9 && oldOtherLen > 1e-9) ? (oldOtherLen / oldSideLen) : 1.0;

            u32 touched = 0;
            for (auto& tr : scene.animation().tracksMut()) {
                if (tr.targetGuid != g) continue;
                f64 dvMeters = 0.0;
                if (tr.channel == AnimChannelKind::PosX) dvMeters = vec.x * 0.001;
                else if (tr.channel == AnimChannelKind::PosY) dvMeters = vec.y * 0.001;
                else if (tr.channel == AnimChannelKind::PosZ) dvMeters = vec.z * 0.001;
                else continue;

                bool hitTrack = false;
                for (size_t ki = 0; ki < tr.keys.size(); ++ki) {
                    if (std::abs(tr.keys[ki].frame - targetF) > 1e-3) continue;
                    if (!hitTrack) {
                        beforeSnaps.push_back({tr.channel, tr.keys});
                        // Freeze auto-tangents across track so neighbor tangents remain intact
                        for (auto& fk : tr.keys) fk.autoTangent = false;
                        hitTrack = true;
                    }
                    auto& k = tr.keys[ki];
                    k.autoTangent = false;
                    k.interp = InterpMode::CubicBezier;
                    const f64 dtPrev = (ki > 0) ? (k.frame - tr.keys[ki - 1].frame) / 3.0 : 5.0;
                    const f64 dtNext = (ki + 1 < tr.keys.size()) ? (tr.keys[ki + 1].frame - k.frame) / 3.0 : 5.0;
                    const f64 inDt  = (k.inTangent.x < -1e-6) ? k.inTangent.x : -dtPrev;
                    const f64 outDt = (k.outTangent.x >  1e-6) ? k.outTangent.x :  dtNext;
                    if (side == "in") {
                        k.inTangent = {inDt, dvMeters};
                        k.hasInTangent = true;
                        if (!indep) { k.outTangent = {outDt, -dvMeters * oppRatio}; k.hasOutTangent = true; }
                    } else {
                        k.outTangent = {outDt, dvMeters};
                        k.hasOutTangent = true;
                        if (!indep) { k.inTangent = {inDt, -dvMeters * oppRatio}; k.hasInTangent = true; }
                    }
                    ++touched;
                }
                if (hitTrack) afterSnaps.push_back({tr.channel, tr.keys});
            }
            auto sameKeyframe = [](const Keyframe& a, const Keyframe& b) -> bool {
                return a.frame == b.frame && a.value == b.value && a.interp == b.interp &&
                       a.autoTangent == b.autoTangent &&
                       a.hasInTangent == b.hasInTangent && a.hasOutTangent == b.hasOutTangent &&
                       std::abs(a.inTangent.x - b.inTangent.x) <= 1e-12 &&
                       std::abs(a.inTangent.y - b.inTangent.y) <= 1e-12 &&
                       std::abs(a.outTangent.x - b.outTangent.x) <= 1e-12 &&
                       std::abs(a.outTangent.y - b.outTangent.y) <= 1e-12;
            };
            bool anyChanged = (beforeSnaps.size() != afterSnaps.size());
            for (size_t si = 0; !anyChanged && si < beforeSnaps.size(); ++si) {
                if (beforeSnaps[si].keys.size() != afterSnaps[si].keys.size()) { anyChanged = true; break; }
                for (size_t ki = 0; ki < beforeSnaps[si].keys.size(); ++ki) {
                    if (!sameKeyframe(beforeSnaps[si].keys[ki], afterSnaps[si].keys[ki])) { anyChanged = true; break; }
                }
            }
            if (touched > 0 && anyChanged) {
                HistoryEntry he{};
                he.label = "Edit Animation Tangent";
                HistoryCustomOp op{};
                op.approxBytes = 512u;
                auto applySnap = [g](SceneStore& self, const std::vector<TrackKeysSnap>& snaps) {
                    for (const auto& s : snaps) {
                        if (auto* tr = self.animation().findTrack(g, s.channel)) {
                            tr->keys = s.keys;
                        }
                    }
                    self.animation().evaluateIntoScene(self, self.animation().timeline().currentFrame);
                    JobSystem jobs(1);
                    self.evaluateHierarchy(jobs);
                };
                op.sceneUndoFn = [applySnap, bs = std::move(beforeSnaps)](SceneStore& self) { applySnap(self, bs); };
                op.sceneRedoFn = [applySnap, as = std::move(afterSnaps)](SceneStore& self) { applySnap(self, as); };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
                scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
            }
            return {touched > 0, "{\"updatedKeys\":" + std::to_string(touched) + "}", id};
        });

    bus.registerCommand(
        {"animation.trajectory", "Sample 3D motion path trajectory and keyframe points for an entity",
         {{"id", ArgType::EntityId, true}, {"frame", ArgType::Int, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            std::vector<Vec3d> pts, keys;
            std::vector<f64> keyFrames;
            if (!scene.animation().sampleEntityMotionPath(scene, id, 32u, pts, keys, &keyFrames)) {
                return {true, "{\"samples\":[],\"keys\":[],\"sample\":null}", id};
            }
            const f64 reqFrame = CommandBus::getArg<i64>(args, "frame")
                                     ? static_cast<f64>(*CommandBus::getArg<i64>(args, "frame"))
                                     : scene.animation().timeline().currentFrame;
            // Pure read-only world evaluation at reqFrame preserving shear & reflection (C20-05c)
            const Mat4d acc = scene.animation().evaluateEntityWorldAt(scene, id, reqFrame);
            const Vec3d sampleW = acc.translationVec() * 1000.0;

            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"samples\":[";
            for (size_t i = 0; i < pts.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "[" << (pts[i].x * 1000.0) << "," << (pts[i].y * 1000.0) << "," << (pts[i].z * 1000.0) << "]";
            }
            const Guid128 ownerGuid = scene.guids()[scene.toDense(id)];
            const Mat4d& ownerLoc = scene.localTransforms()[scene.toDense(id)];
            oss << "],\"keys\":[";
            for (size_t i = 0; i < keys.size(); ++i) {
                if (i > 0) oss << ",";
                const f64 kf = (i < keyFrames.size()) ? keyFrames[i] : 0.0;
                Vec3d localPos = ownerLoc.translationVec();
                Vec3d inV{0, 0, 0}, outV{0, 0, 0};
                for (int a = 0; a < 3; ++a) {
                    const auto* tr = scene.animation().findTrack(ownerGuid, static_cast<AnimChannelKind>(a));
                    if (!tr || tr->keys.empty()) continue;
                    const f64 v = tr->evaluate(kf);
                    if (a == 0) localPos.x = v; else if (a == 1) localPos.y = v; else localPos.z = v;
                    for (const auto& k : tr->keys) {
                        if (std::abs(k.frame - kf) <= 1e-3) {
                            if (a == 0) { inV.x = k.inTangent.y; outV.x = k.outTangent.y; }
                            else if (a == 1) { inV.y = k.inTangent.y; outV.y = k.outTangent.y; }
                            else { inV.z = k.inTangent.y; outV.z = k.outTangent.y; }
                            break;
                        }
                    }
                }
                oss << "{\"frame\":" << kf
                    << ",\"position\":[" << (localPos.x * 1000.0) << "," << (localPos.y * 1000.0) << "," << (localPos.z * 1000.0) << "]"
                    << ",\"in\":[" << (inV.x * 1000.0) << "," << (inV.y * 1000.0) << "," << (inV.z * 1000.0) << "]"
                    << ",\"out\":[" << (outV.x * 1000.0) << "," << (outV.y * 1000.0) << "," << (outV.z * 1000.0) << "]"
                    << ",\"world\":[" << (keys[i].x * 1000.0) << "," << (keys[i].y * 1000.0) << "," << (keys[i].z * 1000.0) << "]}";
            }
            oss << "],\"sample\":{\"frame\":" << reqFrame << ",\"world\":[" << sampleW.x << "," << sampleW.y << "," << sampleW.z << "]}}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"curves.inspect", "Inspect Curves Editor visibility, mode, and animated track count", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            bool open = state->curvesVisible;
            std::string mode = state->curvesMode;
            std::vector<u32> axes = state->curvesAxes;
            u32 channels = static_cast<u32>(scene.animation().tracks().size());
            u32 samples = 0u, triangles = 0u;
            if (state->viewport.getCurvesState) {
                state->viewport.getCurvesState(open, mode, axes, channels, samples, triangles);
            }
            std::ostringstream oss;
            oss << "{\"open\":" << (open ? "true" : "false")
                << ",\"visible\":" << (open ? "true" : "false")
                << ",\"mode\":" << jsonEscapeStr(mode)
                << ",\"axes\":[";
            for (size_t i = 0; i < axes.size(); ++i) {
                if (i > 0) oss << ",";
                oss << axes[i];
            }
            oss << "],\"tracks\":" << scene.animation().tracks().size()
                << ",\"samples\":" << samples
                << ",\"triangles\":" << triangles << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"curves.view", "Configure Curves Editor visibility, mode, axes, and fit",
         {{"open", ArgType::Bool, false}, {"mode", ArgType::String, false},
          {"axes", ArgType::Any, false}, {"fit", ArgType::Bool, false}}},
        [&scene, state](const CommandArgs& args) -> CommandResult {
            std::string nextMode = state->curvesMode;
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                const std::string lm = toLowerCopy(*m);
                if (lm != "time" && lm != "2d" && lm != "3d") {
                    return {false, "Invalid curves mode: " + *m + " (expected time|2d|3d)"};
                }
                nextMode = lm;
            }
            const size_t trackCount = scene.animation().tracks().size();
            const bool nextOpen = CommandBus::getArg<bool>(args, "open") ? *CommandBus::getArg<bool>(args, "open") : state->curvesVisible;
            if (!nextOpen && CommandBus::getArg<std::string>(args, "mode") == nullptr) {
                nextMode = "time";
            }
            if (nextOpen || CommandBus::getArg<std::string>(args, "mode") != nullptr) {
                if (nextMode == "2d" && trackCount < 2u) {
                    return {false, "2d dependency mode requires at least 2 animation channels"};
                }
                if (nextMode == "3d" && trackCount < 3u) {
                    return {false, "3d dependency mode requires at least 3 animation channels"};
                }
            }
            std::vector<u32> nextAxes = state->curvesAxes;
            if (const auto* aStr = CommandBus::getArg<std::string>(args, "axes"); aStr && !aStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*aStr, arr) || arr.k != SimpleJson::K::Arr || arr.a.empty()) {
                    return {false, "axes must be a non-empty JSON array of channel indices"};
                }
                std::vector<u32> parsed;
                std::unordered_set<u32> seen;
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (!el.asExactInt(iv) || iv < 0 || static_cast<size_t>(iv) >= trackCount) {
                        return {false, "Curves axis index out of range"};
                    }
                    const u32 idx = static_cast<u32>(iv);
                    if (!seen.insert(idx).second) {
                        return {false, "Duplicate curves axis index"};
                    }
                    parsed.push_back(idx);
                }
                if (nextMode == "2d" && parsed.size() != 2u) return {false, "2d mode requires exactly 2 distinct axes"};
                if (nextMode == "3d" && parsed.size() != 3u) return {false, "3d mode requires exactly 3 distinct axes"};
                nextAxes = std::move(parsed);
            } else if (nextMode == "2d" && nextAxes.size() != 2u && trackCount >= 2u) {
                nextAxes = {0u, 1u};
            } else if (nextMode == "3d" && nextAxes.size() != 3u && trackCount >= 3u) {
                nextAxes = {0u, 1u, 2u};
            }

            const bool doFit = CommandBus::getArg<bool>(args, "fit") ? *CommandBus::getArg<bool>(args, "fit") : false;
            state->curvesVisible = nextOpen;
            state->curvesMode    = nextMode;
            state->curvesAxes    = std::move(nextAxes);
            if (state->viewport.setCurvesView) {
                state->viewport.setCurvesView(state->curvesVisible, state->curvesMode, state->curvesAxes, doFit);
            }

            std::ostringstream oss;
            oss << "{\"open\":" << (state->curvesVisible ? "true" : "false")
                << ",\"mode\":" << jsonEscapeStr(state->curvesMode)
                << ",\"axes\":[";
            for (size_t i = 0; i < state->curvesAxes.size(); ++i) {
                if (i > 0) oss << ",";
                oss << state->curvesAxes[i];
            }
            oss << "]}";
            return {true, oss.str()};
        });

    // =========================================================================
    // 8. UV Tools (6 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(
        {"uv.inspect", "Inspect UV diagnostics (islands, coverage, flipped tris, texel density, custom cubic box projection)",
         {{"id", ArgType::EntityId, true}, {"includeCells", ArgType::Bool, false},
          {"includeTriangles", ArgType::Bool, false}, {"maxItems", ArgType::Int, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const auto d = uv_tools::computeUvDiagnostics(cm);
            const size_t tc = cm.indices.size() / 3u;
            const bool hasUv = cm.hasAuthoredUv && cm.uvs.size() == cm.positions.size();
            f64 totalUvArea = 0.0;
            if (hasUv) {
                for (size_t f = 0; f < tc; ++f) {
                    const Vec2f& a = cm.uvs[cm.indices[f * 3 + 0]];
                    const Vec2f& b = cm.uvs[cm.indices[f * 3 + 1]];
                    const Vec2f& c = cm.uvs[cm.indices[f * 3 + 2]];
                    const f64 area2 = static_cast<f64>(b.x - a.x) * static_cast<f64>(c.y - a.y) -
                                      static_cast<f64>(b.y - a.y) * static_cast<f64>(c.x - a.x);
                    totalUvArea += std::abs(area2) * 0.5;
                }
            }
            const bool incTris = CommandBus::getArg<bool>(args, "includeTriangles") ? *CommandBus::getArg<bool>(args, "includeTriangles") : false;
            const size_t maxItems = CommandBus::getArg<i64>(args, "maxItems")
                                        ? static_cast<size_t>(std::clamp<i64>(*CommandBus::getArg<i64>(args, "maxItems"), 1, 100000))
                                        : 10000u;
            std::ostringstream oss;
            oss.precision(9);
            oss << "{\"id\":" << jsonEscapeStr(scene.guids()[scene.toDense(id)].toHex())
                << ",\"hasUV\":" << (hasUv ? "true" : "false")
                << ",\"hasAuthoredUv\":" << (hasUv ? "true" : "false")
                << ",\"uvArea\":" << totalUvArea
                << ",\"coverage\":" << d.uvCoverage
                << ",\"islandCount\":" << d.islandCount
                << ",\"islands\":" << d.islandCount
                << ",\"flippedCount\":" << d.flippedTris
                << ",\"flippedTris\":" << d.flippedTris
                << ",\"triangleCount\":" << tc
                << ",\"hasCustomUvProjection\":" << (cm.hasCustomUvProjection ? "true" : "false");
            if (incTris && hasUv) {
                const size_t lim = std::min(tc, maxItems);
                oss << ",\"triangles\":[";
                for (size_t f = 0; f < lim; ++f) {
                    if (f > 0) oss << ",";
                    const Vec2f& u0 = cm.uvs[cm.indices[f * 3 + 0]];
                    const Vec2f& u1 = cm.uvs[cm.indices[f * 3 + 1]];
                    const Vec2f& u2 = cm.uvs[cm.indices[f * 3 + 2]];
                    oss << "{\"face\":" << f << ",\"uv\":[[" << u0.x << "," << u0.y << "],["
                        << u1.x << "," << u1.y << "],[" << u2.x << "," << u2.y << "]]}";
                }
                oss << "]";
            }
            oss << "}";
            return {true, oss.str(), id};
        });

    auto remapPolygonMorphForUvMesh = [](const CanonicalMesh& before, const CanonicalMesh& next, MorphTag& mt) -> bool {
        if (mt.isSplineDomain || mt.restPositions.empty()) return true;
        const size_t beforeCount = before.positions.size();
        const size_t newCount = next.positions.size();
        if (mt.restPositions.size() != beforeCount) return false;
        if (newCount == beforeCount && next.indices == before.indices) return true;
        if (next.indices.size() != before.indices.size()) return false;

        std::vector<u32> newToOld(newCount, kInvalidU32);
        for (size_t c = 0u; c < next.indices.size(); ++c) {
            const u32 nv = next.indices[c];
            const u32 ov = before.indices[c];
            if (nv >= newCount || ov >= beforeCount) return false;
            if (newToOld[nv] == kInvalidU32) newToOld[nv] = ov;
        }
        for (size_t nv = 0u; nv < newCount; ++nv) {
            if (newToOld[nv] == kInvalidU32) {
                if (nv < beforeCount) newToOld[nv] = static_cast<u32>(nv);
                else return false;
            }
        }
        std::vector<std::vector<u32>> oldToNew(beforeCount);
        for (size_t nv = 0u; nv < newCount; ++nv) {
            oldToNew[newToOld[nv]].push_back(static_cast<u32>(nv));
        }

        std::vector<Vec3f> newRest(newCount);
        for (size_t nv = 0u; nv < newCount; ++nv) {
            newRest[nv] = mt.restPositions[newToOld[nv]];
        }
        mt.restPositions = std::move(newRest);
        mt.restIndices = next.indices;

        for (auto& pose : mt.poses) {
            std::vector<std::pair<u32, Vec3f>> remapped;
            remapped.reserve(pose.deltas.size() * 2u);
            std::unordered_set<u32> emitted;
            for (const auto& [ov, dv] : pose.deltas) {
                if (ov >= beforeCount) continue;
                for (u32 nv : oldToNew[ov]) {
                    if (emitted.insert(nv).second) remapped.emplace_back(nv, dv);
                }
            }
            pose.deltas = std::move(remapped);
        }

        if (!mt.polygonVertexIds.empty()) {
            if (mt.polygonVertexIds.size() != beforeCount) {
                mt.polygonVertexIds.clear();
            } else if (newCount == beforeCount) {
                std::vector<std::string> newIds(newCount);
                for (size_t nv = 0u; nv < newCount; ++nv) newIds[nv] = mt.polygonVertexIds[newToOld[nv]];
                mt.polygonVertexIds = std::move(newIds);
            } else {
                bool anyRegionKeys = false;
                for (const auto& pose : mt.poses) {
                    if (!pose.keys.empty() || pose.hasKeysField || pose.nativeCurves) {
                        anyRegionKeys = true;
                        break;
                    }
                }
                if (anyRegionKeys) {
                    const morph_math::MorphModel beforeModel = mt.buildMathModel(-1, 1.0);
                    std::vector<std::string> beforeIds;
                    beforeIds.reserve(beforeModel.reference.vertices.size());
                    for (const auto& [vid, _] : beforeModel.reference.vertices) beforeIds.push_back(vid);
                    std::vector<f32> flatPos(next.positions.size() * 3u);
                    for (size_t i = 0u; i < next.positions.size(); ++i) {
                        flatPos[i * 3u + 0u] = next.positions[i].x;
                        flatPos[i * 3u + 1u] = next.positions[i].y;
                        flatPos[i * 3u + 2u] = next.positions[i].z;
                    }
                    const auto adapted = morph_math::adaptPolygonModel(beforeModel, beforeIds, flatPos, next.indices);
                    for (size_t pi = 0u; pi < mt.poses.size() && pi < adapted.morphs.size(); ++pi) {
                        if (!mt.poses[pi].keys.empty() || mt.poses[pi].hasKeysField || mt.poses[pi].nativeCurves) {
                            mt.poses[pi].keys = adapted.morphs[pi].keys;
                        }
                    }
                    mt.polygonVertexIds = adapted.vertexIds;
                } else {
                    const auto oldIds = std::move(mt.polygonVertexIds);
                    std::vector<std::string> newIds(newCount);
                    std::unordered_set<std::string> usedIds(oldIds.begin(), oldIds.end());
                    std::unordered_map<std::string, std::vector<std::string>> expandedByOldId;
                    for (size_t ov = 0u; ov < beforeCount; ++ov) {
                        const auto& list = oldToNew[ov];
                        if (list.empty()) continue;
                        std::vector<std::string> exp;
                        exp.reserve(list.size());
                        for (size_t k = 0u; k < list.size(); ++k) {
                            std::string idStr = oldIds[ov];
                            if (k > 0u) {
                                u32 suffix = static_cast<u32>(k);
                                do {
                                    idStr = oldIds[ov] + "#" + std::to_string(suffix++);
                                } while (!usedIds.insert(idStr).second);
                            }
                            newIds[list[k]] = idStr;
                            exp.push_back(std::move(idStr));
                        }
                        if (exp.size() > 1u) expandedByOldId.emplace(oldIds[ov], std::move(exp));
                    }
                    for (auto& pose : mt.poses) {
                        for (auto& tg : pose.transformGroups) {
                            std::vector<std::string> nextTg;
                            nextTg.reserve(tg.ids.size());
                            for (const auto& idStr : tg.ids) {
                                if (auto it = expandedByOldId.find(idStr); it != expandedByOldId.end()) {
                                    nextTg.insert(nextTg.end(), it->second.begin(), it->second.end());
                                } else {
                                    nextTg.push_back(idStr);
                                }
                            }
                            tg.ids = std::move(nextTg);
                        }
                    }
                    mt.polygonVertexIds = std::move(newIds);
                }
                mt.polygonLogicalAliases.clear();
                ++mt.evalRevision;
                return true;
            }
        }

        if (!mt.polygonLogicalAliases.empty()) {
            for (auto& group : mt.polygonLogicalAliases) {
                std::vector<u32> nextGroup;
                std::unordered_set<u32> seen;
                for (u32 oa : group) {
                    if (oa >= beforeCount) continue;
                    for (u32 nv : oldToNew[oa]) {
                        if (seen.insert(nv).second) nextGroup.push_back(nv);
                    }
                }
                group = std::move(nextGroup);
            }
        } else if (newCount != beforeCount) {
            mt.polygonLogicalAliases = std::move(oldToNew);
        }
        ++mt.evalRevision;
        return true;
    };

    bus.registerCommand(
        {"uv.unwrap", "Run Smart UV Unwrap or projection & shelf packing on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"method", ArgType::String, false}, {"axis", ArgType::String, false},
          {"padding", ArgType::Double, false}, {"scale", ArgType::Double, false},
          {"cells", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, commitMeshUndo, readDouble, remapPolygonMorphForUvMesh](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 origMi = scene.meshIndices()[scene.toDense(id)];
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            CanonicalMesh before = (*meshes)[origMi];
            CanonicalMesh working = before;
            const std::string meth = CommandBus::getArg<std::string>(args, "method") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "method")) : "smart";
            if (meth != "smart" && meth != "atlas" && meth != "grid" && meth != "box" && meth != "cubic" &&
                meth != "planar" && meth != "cylindrical" && meth != "spherical") {
                return {false, "Unknown UV unwrap method: " + meth, {}, "INVALID_ARGUMENT"};
            }
            u8 projAxis = 1u;
            bool hasExplicitAxis = false;
            if (const auto* axStr = CommandBus::getArg<std::string>(args, "axis"); axStr && !axStr->empty()) {
                const std::string ax = toLowerCopy(*axStr);
                if (ax == "x") { projAxis = 0u; hasExplicitAxis = true; }
                else if (ax == "y") { projAxis = 1u; hasExplicitAxis = true; }
                else if (ax == "z") { projAxis = 2u; hasExplicitAxis = true; }
                else return {false, "Unknown UV axis: " + *axStr, {}, "INVALID_ARGUMENT"};
            }
            bool ok = false;
            if (meth == "box" || meth == "cubic") {
                ok = uv_tools::applyUvProjection(working, uv_tools::UvProjectionKind::Box);
            } else if (meth == "planar") {
                ok = uv_tools::projectUvPlanar(working, hasExplicitAxis ? projAxis : 3u);
            } else if (meth == "cylindrical") {
                ok = uv_tools::projectUvCylindrical(working, projAxis);
            } else if (meth == "spherical") {
                ok = uv_tools::projectUvSpherical(working, projAxis);
            } else {
                uv_tools::UvUnwrapParams p{};
                p.angleLimitDeg = (meth == "grid") ? 44.0f : 62.0f;
                p.islandMargin  = static_cast<f32>(std::clamp(readDouble(args, "padding", 0.012), 0.0, 0.25));
                ok = uv_tools::unwrapUvSmart(working, p);
            }
            if (!ok) return {false, "UV unwrap failed"};
            if (args.contains("scale")) {
                const f64 scD = readDouble(args, "scale", 1.0);
                const f32 sc = static_cast<f32>(scD);
                if (!std::isfinite(scD) || !(scD > 0.0) || !std::isfinite(sc)) {
                    return {false, "UV scale must be finite and positive in Float32 range"};
                }
                uv_tools::UvTransformParams tp{};
                tp.scale = {std::max(1e-4f, sc), std::max(1e-4f, sc)};
                if (!uv_tools::transformUv(working, tp)) return {false, "UV scale transform failed"};
            }
            std::optional<MorphTag> beforeMorph;
            if (MorphTag* mt = scene.morphTag(id); mt && !mt->isSplineDomain && !mt->restPositions.empty()) {
                MorphTag remapped = *mt;
                if (!remapPolygonMorphForUvMesh(before, working, remapped)) {
                    return {false, "UV unwrap cannot preserve polygon Morph vertex domain", {}, "UNSUPPORTED"};
                }
                beforeMorph = *mt;
                *mt = std::move(remapped);
                scene.markCadDirty();
            }
            u32 targetMi = origMi;
            if (isMeshSlotShared(scene, id, origMi)) {
                targetMi = static_cast<u32>(meshes->size());
                meshes->push_back(std::move(working));
            } else {
                (*meshes)[origMi] = std::move(working);
            }
            scene.setMeshIndex(id, targetMi, (*meshes)[targetMi].sphere);
            commitMeshUndo(id, targetMi, std::move(before), "UV Unwrap", std::nullopt, std::nullopt, std::nullopt, true, origMi, std::move(beforeMorph));
            const auto d = uv_tools::computeUvDiagnostics((*meshes)[targetMi]);
            return {true, "{\"islands\":" + std::to_string(d.islandCount) + ",\"coverage\":" + std::to_string(d.uvCoverage) + "}", id};
        });

    bus.registerCommand(
        {"uv.set", "Set or remove explicit cell/triangle UVs on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"cells", ArgType::Any, false},
          {"triangles", ArgType::Any, false}, {"remove", ArgType::Bool, false}}},
        [&scene, meshes, commitMeshUndo, remapPolygonMorphForUvMesh](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 origMi = scene.meshIndices()[scene.toDense(id)];
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const bool hasRemove = (CommandBus::getArg<bool>(args, "remove") && *CommandBus::getArg<bool>(args, "remove"));
            const auto* triStr = CommandBus::getArg<std::string>(args, "triangles");
            const bool hasTriangles = (triStr && !triStr->empty());
            const bool hasCells = args.contains("cells");
            if (hasRemove && (hasTriangles || hasCells)) {
                return {false, "remove cannot be combined with cells or triangles", {}, "INVALID_ARGUMENT"};
            }
            if (hasCells) {
                if (scene.kinds()[scene.toDense(id)] != EntityKind::SplinePatch) {
                    return {false, "uv.set cells is only supported on spline_patch; polygon mesh requires triangles", {}, "INVALID_ARGUMENT"};
                }
                return {false, "uv.set cells is not supported on native spline_patch without cell UV payload", {}, "UNSUPPORTED"};
            }
            CanonicalMesh before = (*meshes)[origMi];
            auto publishUvMesh = [&](CanonicalMesh&& next, const std::string& label, std::optional<MorphTag> beforeMorph = std::nullopt) {
                u32 targetMi = origMi;
                if (isMeshSlotShared(scene, id, origMi)) {
                    targetMi = static_cast<u32>(meshes->size());
                    meshes->push_back(std::move(next));
                } else {
                    (*meshes)[origMi] = std::move(next);
                }
                scene.setMeshIndex(id, targetMi, (*meshes)[targetMi].sphere);
                commitMeshUndo(id, targetMi, std::move(before), label, std::nullopt, std::nullopt, std::nullopt, true, origMi, std::move(beforeMorph));
            };
            if (hasRemove) {
                if (!before.hasAuthoredUv && before.uvs.empty()) {
                    return {true, "{\"hasUV\":false}", id};
                }
                CanonicalMesh next = before;
                next.hasAuthoredUv = false;
                next.uvs.clear();
                publishUvMesh(std::move(next), "Remove UVs");
                return {true, "{\"hasUV\":false}", id};
            }
            if (hasTriangles) {
                const auto nums = parseFlatNumbers(*triStr);
                const size_t tc = before.indices.size() / 3u;
                if (nums.size() != tc * 6u) {
                    return {false, "triangles requires exactly 6 * triangleCount finite UV floats"};
                }
                CanonicalMesh next = before;
                const size_t cornerCount = tc * 3u;
                next.positions.resize(cornerCount);
                next.normals.resize(cornerCount);
                next.uvs.resize(cornerCount);
                next.indices.resize(cornerCount);
                const bool hasEdgeFlags   = !before.vertexEdgeFlags.empty();
                const bool hasSoftWeights = !before.vertexSoftWeights.empty();
                if (hasEdgeFlags)   next.vertexEdgeFlags.resize(cornerCount);
                if (hasSoftWeights) next.vertexSoftWeights.resize(cornerCount);
                for (size_t f = 0; f < tc; ++f) {
                    for (size_t k = 0; k < 3u; ++k) {
                        const size_t ci = f * 3u + k;
                        const u32 oldVi = before.indices[ci];
                        next.positions[ci] = before.positions[oldVi];
                        next.normals[ci] = (oldVi < before.normals.size()) ? before.normals[oldVi] : Vec3f{0.0f, 1.0f, 0.0f};
                        if (hasEdgeFlags)   next.vertexEdgeFlags[ci]   = (oldVi < before.vertexEdgeFlags.size()) ? before.vertexEdgeFlags[oldVi] : 0u;
                        if (hasSoftWeights) next.vertexSoftWeights[ci] = (oldVi < before.vertexSoftWeights.size()) ? before.vertexSoftWeights[oldVi] : 0.0f;
                        const f32 u = static_cast<f32>(nums[ci * 2u + 0u]);
                        const f32 v = static_cast<f32>(nums[ci * 2u + 1u]);
                        if (!std::isfinite(u) || !std::isfinite(v)) return {false, "UV coordinates must be finite"};
                        next.uvs[ci] = {u, v};
                        next.indices[ci] = static_cast<u32>(ci);
                    }
                }
                next.hasAuthoredUv = true;
                next.recomputeBounds();
                std::optional<MorphTag> beforeMorph;
                if (MorphTag* mt = scene.morphTag(id); mt && !mt->isSplineDomain && !mt->restPositions.empty()) {
                    MorphTag remapped = *mt;
                    if (!remapPolygonMorphForUvMesh(before, next, remapped)) {
                        return {false, "uv.set cannot preserve polygon Morph vertex domain", {}, "UNSUPPORTED"};
                    }
                    beforeMorph = *mt;
                    *mt = std::move(remapped);
                    scene.markCadDirty();
                }
                publishUvMesh(std::move(next), "Set UVs", std::move(beforeMorph));
                return {true, "{\"hasUV\":true,\"domain\":\"mesh\",\"triangleCount\":" + std::to_string(tc) + "}", id};
            }
            return {false, "uv.set requires triangles, cells, or remove:true", {}, "INVALID_ARGUMENT"};
        });

    bus.registerCommand(
        {"uv.transform", "Translate, rotate, scale, flip, or normalize UVs on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"translate", ArgType::Any, false}, {"scale", ArgType::Any, false},
          {"rotate", ArgType::Double, false}, {"pivot", ArgType::Any, false}, {"flipU", ArgType::Bool, false},
          {"flipV", ArgType::Bool, false}, {"normalize", ArgType::Bool, false}, {"padding", ArgType::Double, false},
          {"cells", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, commitMeshUndo, readDouble, remapPolygonMorphForUvMesh](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 origMi = scene.meshIndices()[scene.toDense(id)];
            if (origMi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            CanonicalMesh before = (*meshes)[origMi];
            if (before.uvs.empty() || before.uvs.size() != before.positions.size()) {
                return {false, "Mesh has no UV coordinates", {}, "INVALID_ARGUMENT"};
            }
            const size_t tc = before.indices.size() / 3u;
            f64 tx = 0.0, ty = 0.0;
            if (const auto* tStr = CommandBus::getArg<std::string>(args, "translate"); tStr && !tStr->empty()) {
                const auto nums = parseFlatNumbers(*tStr);
                if (nums.size() != 2u || !std::isfinite(nums[0]) || !std::isfinite(nums[1]) ||
                    !std::isfinite(static_cast<f32>(nums[0])) || !std::isfinite(static_cast<f32>(nums[1]))) {
                    return {false, "UV translate requires [u, v] finite numbers in Float32 range", {}, "INVALID_ARGUMENT"};
                }
                tx = nums[0]; ty = nums[1];
            }
            f64 sx = 1.0, sy = 1.0;
            if (const auto* sStr = CommandBus::getArg<std::string>(args, "scale"); sStr && !sStr->empty()) {
                const auto nums = parseFlatNumbers(*sStr);
                if (nums.size() == 2u) {
                    if (!std::isfinite(nums[0]) || !std::isfinite(nums[1]) ||
                        !std::isfinite(static_cast<f32>(nums[0])) || !std::isfinite(static_cast<f32>(nums[1]))) {
                        return {false, "UV scale must be finite in Float32 range", {}, "INVALID_ARGUMENT"};
                    }
                    sx = nums[0]; sy = nums[1];
                } else if (nums.size() == 1u) {
                    if (!std::isfinite(nums[0]) || !std::isfinite(static_cast<f32>(nums[0]))) {
                        return {false, "UV scale must be finite in Float32 range", {}, "INVALID_ARGUMENT"};
                    }
                    sx = nums[0]; sy = nums[0];
                } else {
                    return {false, "UV scale requires [u, v] or scalar finite number", {}, "INVALID_ARGUMENT"};
                }
            }
            if (const auto* fu = CommandBus::getArg<bool>(args, "flipU"); fu && *fu) sx = -sx;
            if (const auto* fv = CommandBus::getArg<bool>(args, "flipV"); fv && *fv) sy = -sy;
            const f64 rotD = readDouble(args, "rotate", 0.0);
            if (!std::isfinite(rotD) || !std::isfinite(static_cast<f32>(rotD))) {
                return {false, "UV rotate must be finite in Float32 range", {}, "INVALID_ARGUMENT"};
            }
            const f64 rad = rotD * (kPiD / 180.0);
            const f64 cosR = std::cos(rad), sinR = std::sin(rad);
            if (!std::isfinite(cosR) || !std::isfinite(sinR)) {
                return {false, "UV rotate produced non-finite trig value", {}, "INVALID_ARGUMENT"};
            }
            bool hasPivot = false;
            f64 pu = 0.5, pv = 0.5;
            if (const auto* pStr = CommandBus::getArg<std::string>(args, "pivot"); pStr && !pStr->empty()) {
                const auto nums = parseFlatNumbers(*pStr);
                if (nums.size() != 2u || !std::isfinite(nums[0]) || !std::isfinite(nums[1])) {
                    return {false, "UV pivot requires [u, v] finite numbers", {}, "INVALID_ARGUMENT"};
                }
                hasPivot = true;
                pu = nums[0]; pv = nums[1];
            }
            const bool doNormalize = (CommandBus::getArg<bool>(args, "normalize") && *CommandBus::getArg<bool>(args, "normalize"));
            const f64 pad = args.contains("padding") ? readDouble(args, "padding", 0.01) : 0.01;
            if (!std::isfinite(pad) || pad < 0.0 || pad > 0.4) {
                return {false, "UV padding must be finite in [0, 0.4]", {}, "INVALID_ARGUMENT"};
            }

            std::vector<u32> selectedFaces;
            if (args.contains("faces") && args.contains("cells")) {
                return {false, "Specify either faces or cells, not both", {}, "INVALID_ARGUMENT"};
            }
            if (const auto* fStr = CommandBus::getArg<std::string>(args, "faces"); fStr && !fStr->empty()) {
                MiniJson fj{};
                if (!parseMiniJsonValue(*fStr, fj) || fj.kind != MiniJson::Kind::Array) {
                    return {false, "faces must be an array of integer face indices", {}, "INVALID_ARGUMENT"};
                }
                std::vector<u8> seenF(tc, 0u);
                selectedFaces.reserve(fj.arr.size());
                for (const auto& el : fj.arr) {
                    if (el.kind != MiniJson::Kind::Number || !std::isfinite(el.nVal) || std::floor(el.nVal) != el.nVal) {
                        return {false, "Invalid face index in faces array", {}, "INVALID_ARGUMENT"};
                    }
                    const i64 fi = static_cast<i64>(el.nVal);
                    if (fi < 0 || static_cast<size_t>(fi) >= tc) {
                        return {false, "Invalid face index: " + std::to_string(fi), {}, "INVALID_ARGUMENT"};
                    }
                    if (!seenF[static_cast<size_t>(fi)]) {
                        seenF[static_cast<size_t>(fi)] = 1u;
                        selectedFaces.push_back(static_cast<u32>(fi));
                    }
                }
            } else if (const auto* cStr = CommandBus::getArg<std::string>(args, "cells"); cStr && !cStr->empty()) {
                if (scene.kinds()[scene.toDense(id)] != EntityKind::SplinePatch || before.triCellIds.size() != tc) {
                    return {false, "cells is only supported on spline_patch", {}, "INVALID_ARGUMENT"};
                }
                MiniJson cj{};
                if (!parseMiniJsonValue(*cStr, cj) || cj.kind != MiniJson::Kind::Array) {
                    return {false, "cells must be an array of integer cell indices", {}, "INVALID_ARGUMENT"};
                }
                std::unordered_set<u32> wantCells;
                for (const auto& el : cj.arr) {
                    if (el.kind != MiniJson::Kind::Number || !std::isfinite(el.nVal) || std::floor(el.nVal) != el.nVal || el.nVal < 0.0) {
                        return {false, "Invalid cell index in cells array", {}, "INVALID_ARGUMENT"};
                    }
                    wantCells.insert(static_cast<u32>(el.nVal));
                }
                std::unordered_set<u32> foundCells;
                for (size_t fi = 0; fi < tc; ++fi) {
                    if (wantCells.contains(before.triCellIds[fi])) {
                        foundCells.insert(before.triCellIds[fi]);
                        selectedFaces.push_back(static_cast<u32>(fi));
                    }
                }
                if (foundCells.size() != wantCells.size()) {
                    return {false, "Invalid cell index for spline_patch", {}, "INVALID_ARGUMENT"};
                }
            } else if (args.contains("cells")) {
                return {false, "cells is only supported on spline_patch", {}, "INVALID_ARGUMENT"};
            } else {
                selectedFaces.reserve(tc);
                for (size_t fi = 0; fi < tc; ++fi) selectedFaces.push_back(static_cast<u32>(fi));
            }

            std::vector<std::array<f64, 2>> outCorners;
            outCorners.reserve(selectedFaces.size() * 3u);
            f64 minU = std::numeric_limits<f64>::infinity(), minV = std::numeric_limits<f64>::infinity();
            f64 maxU = -std::numeric_limits<f64>::infinity(), maxV = -std::numeric_limits<f64>::infinity();
            for (u32 fi : selectedFaces) {
                for (size_t k = 0; k < 3u; ++k) {
                    const u32 vi = before.indices[static_cast<size_t>(fi) * 3u + k];
                    const f64 u = static_cast<f64>(before.uvs[vi].x);
                    const f64 v = static_cast<f64>(before.uvs[vi].y);
                    if (!std::isfinite(u) || !std::isfinite(v)) {
                        return {false, "Mesh contains non-finite UV coordinates", {}, "INVALID_ARGUMENT"};
                    }
                    minU = std::min(minU, u); maxU = std::max(maxU, u);
                    minV = std::min(minV, v); maxV = std::max(maxV, v);
                    outCorners.push_back({u, v});
                }
            }
            if (!hasPivot && !outCorners.empty()) {
                pu = 0.5 * (minU + maxU);
                pv = 0.5 * (minV + maxV);
            }
            f64 loU = std::numeric_limits<f64>::infinity(), loV = std::numeric_limits<f64>::infinity();
            f64 hiU = -std::numeric_limits<f64>::infinity(), hiV = -std::numeric_limits<f64>::infinity();
            for (auto& c : outCorners) {
                const f64 dx = (c[0] - pu) * sx;
                const f64 dy = (c[1] - pv) * sy;
                c[0] = pu + dx * cosR - dy * sinR + tx;
                c[1] = pv + dx * sinR + dy * cosR + ty;
                loU = std::min(loU, c[0]); hiU = std::max(hiU, c[0]);
                loV = std::min(loV, c[1]); hiV = std::max(hiV, c[1]);
            }
            if (doNormalize && !outCorners.empty()) {
                const f64 span = std::max({1e-6, hiU - loU, hiV - loV});
                const f64 avail = 1.0 - 2.0 * pad;
                for (auto& c : outCorners) {
                    c[0] = pad + (c[0] - loU) / span * avail;
                    c[1] = pad + (c[1] - loV) / span * avail;
                }
            }
            for (const auto& c : outCorners) {
                if (!std::isfinite(c[0]) || !std::isfinite(c[1]) ||
                    !std::isfinite(static_cast<f32>(c[0])) || !std::isfinite(static_cast<f32>(c[1]))) {
                    return {false, "UV transform produced non-finite coordinates", {}, "INVALID_ARGUMENT"};
                }
            }

            CanonicalMesh working = before;
            const bool isFullMesh = (selectedFaces.size() == tc);
            std::vector<u8> isSelFace(tc, isFullMesh ? 1u : 0u);
            std::vector<u8> usedByUnsel(before.positions.size(), 0u);
            if (!isFullMesh) {
                for (u32 fi : selectedFaces) isSelFace[fi] = 1u;
                for (size_t fi = 0; fi < tc; ++fi) {
                    if (isSelFace[fi]) continue;
                    for (size_t k = 0; k < 3u; ++k) {
                        const u32 vi = before.indices[fi * 3u + k];
                        if (vi < usedByUnsel.size()) usedByUnsel[vi] = 1u;
                    }
                }
            }
            const bool hasNrm = (working.normals.size() == working.positions.size());
            const bool hasEf  = (working.vertexEdgeFlags.size() == working.positions.size());
            const bool hasSw  = (working.vertexSoftWeights.size() == working.positions.size());
            std::unordered_map<u32, u32> splitMap;
            bool uvChanged = false;
            for (size_t sIdx = 0; sIdx < selectedFaces.size(); ++sIdx) {
                const u32 fi = selectedFaces[sIdx];
                for (size_t k = 0; k < 3u; ++k) {
                    const size_t ci = static_cast<size_t>(fi) * 3u + k;
                    const u32 oldVi = before.indices[ci];
                    const Vec2f nextUv{static_cast<f32>(outCorners[sIdx * 3u + k][0]),
                                       static_cast<f32>(outCorners[sIdx * 3u + k][1])};
                    if (nextUv.x != before.uvs[oldVi].x || nextUv.y != before.uvs[oldVi].y) {
                        uvChanged = true;
                    }
                    u32 dstVi = oldVi;
                    if (!isFullMesh && oldVi < usedByUnsel.size() && usedByUnsel[oldVi]) {
                        auto it = splitMap.find(oldVi);
                        if (it == splitMap.end()) {
                            dstVi = static_cast<u32>(working.positions.size());
                            working.positions.push_back(before.positions[oldVi]);
                            if (hasNrm) working.normals.push_back(before.normals[oldVi]);
                            working.uvs.push_back(before.uvs[oldVi]);
                            if (hasEf) working.vertexEdgeFlags.push_back(before.vertexEdgeFlags[oldVi]);
                            if (hasSw) working.vertexSoftWeights.push_back(before.vertexSoftWeights[oldVi]);
                            splitMap.emplace(oldVi, dstVi);
                        } else {
                            dstVi = it->second;
                        }
                        working.indices[ci] = dstVi;
                    }
                    working.uvs[dstVi] = nextUv;
                }
            }
            if (uvChanged || !before.hasAuthoredUv) {
                working.hasAuthoredUv = true;
                std::optional<MorphTag> beforeMorph;
                if (!splitMap.empty()) {
                    if (MorphTag* mt = scene.morphTag(id); mt && !mt->isSplineDomain && !mt->restPositions.empty()) {
                        MorphTag remapped = *mt;
                        if (!remapPolygonMorphForUvMesh(before, working, remapped)) {
                            return {false, "uv.transform cannot preserve polygon Morph vertex domain", {}, "UNSUPPORTED"};
                        }
                        beforeMorph = *mt;
                        *mt = std::move(remapped);
                        scene.markCadDirty();
                    }
                }
                u32 targetMi = origMi;
                if (isMeshSlotShared(scene, id, origMi)) {
                    targetMi = static_cast<u32>(meshes->size());
                    meshes->push_back(std::move(working));
                } else {
                    (*meshes)[origMi] = std::move(working);
                }
                scene.setMeshIndex(id, targetMi, (*meshes)[targetMi].sphere);
                commitMeshUndo(id, targetMi, std::move(before), "Transform UVs", std::nullopt, std::nullopt, std::nullopt, true, origMi, std::move(beforeMorph));
            }
            return {true, "Transformed UVs", id};
        });

    bus.registerCommand(
        {"uv.renderTemplate", "Rasterize UV wireframe layout template into RGBA8 buffer",
         {{"id", ArgType::EntityId, true}, {"width", ArgType::Int, false}, {"height", ArgType::Int, false},
          {"background", ArgType::String, false}, {"lineColor", ArgType::String, false}, {"lineWidth", ArgType::Double, false},
          {"fillIslands", ArgType::Bool, false}, {"includeTexture", ArgType::Bool, false}, {"labels", ArgType::Bool, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const u32 w = CommandBus::getArg<i64>(args, "width")  ? static_cast<u32>(std::clamp<i64>(*CommandBus::getArg<i64>(args, "width"),  64, 2048)) : 512u;
            const u32 h = CommandBus::getArg<i64>(args, "height") ? static_cast<u32>(std::clamp<i64>(*CommandBus::getArg<i64>(args, "height"), 64, 2048)) : w;
            std::vector<u8> rgba;
            if (!uv_tools::renderUvTemplateRgba((*meshes)[mi], w, h, rgba, false)) return {false, "UV template render failed"};
            return {true, "{\"width\":" + std::to_string(w) + ",\"height\":" + std::to_string(h) + ",\"bytes\":" + std::to_string(rgba.size()) + "}", id};
        });

    bus.registerCommand(
        {"uv.window", "Open, close, toggle, or inspect standalone UV Editor window",
         {{"action", ArgType::String, true}, {"id", ArgType::EntityId, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act == "open" || act == "focus") state->uvWindowOpen = true;
            else if (act == "close") state->uvWindowOpen = false;
            else if (act == "toggle") state->uvWindowOpen = !state->uvWindowOpen;
            else if (act != "inspect" && act != "status") return {false, "Unknown uv.window action: " + act};
            return {true, "{\"open\":" + std::string(state->uvWindowOpen ? "true" : "false") + "}"};
        });
}

} // namespace frame::editor::ai_detail
