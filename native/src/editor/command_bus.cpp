#include "editor/command_bus.hpp"
#include "editor/command_validation.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/frame_ai_internal.hpp"
#include "io/hash_codec.hpp"
#include "frame_core_id.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>

namespace frame::editor {

void commitCreationWithSelection(SceneStore& scene,
                                 HistoryEntry&& history,
                                 EntityId created,
                                 HistorySelection beforeSelection) {
    const Guid128 createdGuid = scene.guids()[scene.toDense(created)];
    history::SelectionEdit selection{};
    selection.modeFlags     = history::kSelApplyUndo | history::kSelApplyRedo;
    selection.beforeOrdered = std::move(beforeSelection.ordered);
    selection.beforePrimary = beforeSelection.primary;
    selection.afterOrdered  = {createdGuid};
    selection.afterPrimary  = createdGuid;
    // Undo runs this last operation first, before deleting created entities.
    // Redo runs it after all snapshots/reparents, replacing any selected flags
    // restored by refreshLastCreateUndoSnapshot with the actual final selection.
    history.ops.push_back(std::move(selection));
    scene.selectSingle(created);
    scene.commitHistory(std::move(history));
}

EntityId createSelectedEntityWithUndo(SceneStore& scene,
                                     const EntityCreateDesc& desc,
                                     const std::string& label) {
    auto beforeSelection = scene.captureSelection();
    const EntityId id = scene.createEntity(desc, SceneStore::Insert::Front);
    HistoryEntry history{};
    history.label = label;
    history.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(id)});
    commitCreationWithSelection(scene, std::move(history), id, std::move(beforeSelection));
    return id;
}

bool CommandBus::matchesType(const CommandArg& arg, ArgType expected) {
    if (expected == ArgType::Any) return true;
    switch (expected) {
    case ArgType::Bool:           return std::holds_alternative<bool>(arg);
    case ArgType::Int:            return std::holds_alternative<i64>(arg) || std::holds_alternative<u32>(arg);
    case ArgType::Double:         return std::holds_alternative<f64>(arg) || std::holds_alternative<i64>(arg) || std::holds_alternative<u32>(arg);
    case ArgType::String:         return std::holds_alternative<std::string>(arg);
    case ArgType::Vec3d:          return std::holds_alternative<Vec3d>(arg);
    case ArgType::EntityId:       return std::holds_alternative<EntityId>(arg);
    case ArgType::EntityList:     return std::holds_alternative<std::vector<EntityId>>(arg);
    default:                      return false;
    }
}

static ArgType parameterType(const argument::Property& property) {
    using namespace argument;
    switch (property.binding) {
    case Binding::Entity:   return ArgType::EntityId;
    case Binding::Entities: return ArgType::EntityList;
    case Binding::Vector:   return ArgType::Vec3d;
    case Binding::Value:    return ArgType::Any;
    case Binding::Automatic: break;
    }
    const auto& rule = *property.rule;
    if (rule.alternate != Type::Any || !rule.choices.empty()) return ArgType::Any;
    if (!rule.tokens.empty()) return ArgType::String;
    switch (rule.type) {
    case Type::Boolean: return ArgType::Bool;
    case Type::Integer: return ArgType::Int;
    case Type::Number:  return ArgType::Double;
    case Type::String:  return ArgType::String;
    default:            return ArgType::Any;
    }
}

void CommandBus::registerCommand(Operation op, Handler handler) {
    const auto& spec = *publicCommand(op);
    CommandSchema schema{std::string(spec.name), std::string(spec.description), {}};
    schema.params.reserve(spec.input->properties.size());
    for (const auto& prop : spec.input->properties)
        schema.params.push_back({std::string(prop.name), parameterType(prop), prop.required});
    registerCommand(std::move(schema), std::move(handler));
}

void CommandBus::registerCommand(CommandSchema schema, Handler handler) {
    std::string key = schema.name;
    registry_[std::move(key)] = Entry{std::move(schema), std::move(handler)};
}

bool CommandBus::hasCommand(std::string_view name) const {
    return registry_.find(std::string(name)) != registry_.end();
}

const CommandSchema* CommandBus::schema(const std::string& name) const {
    const auto it = registry_.find(name);
    return it != registry_.end() ? &it->second.schema : nullptr;
}

bool CommandBus::validate(std::string_view name, const CommandArgs& args, std::string& outError) const {
    auto it = registry_.find(std::string(name));
    if (it == registry_.end()) {
        outError = "Unknown command: " + std::string(name);
        return false;
    }
    const CommandSchema& schema = it->second.schema;
    // Reject undeclared argument keys BEFORE mutating state (canonical frameAI contract / BUG-P003)
    for (const auto& [argName, _] : args) {
        bool declared = false;
        for (const auto& p : schema.params) {
            if (p.name == argName) { declared = true; break; }
        }
        if (!declared) {
            outError = "Unknown parameter '" + argName + "' for command '" + schema.name + "'";
            return false;
        }
    }
    for (const auto& p : schema.params) {
        auto ait = args.find(p.name);
        if (ait == args.end()) {
            if (p.required) {
                outError = "Missing required parameter '" + p.name + "' for command '" + schema.name + "'";
                return false;
            }
            continue;
        }
        if (!matchesType(ait->second, p.type)) {
            outError = "Type mismatch for parameter '" + p.name + "' in command '" + schema.name + "'";
            return false;
        }
        if (const auto* d = std::get_if<f64>(&ait->second)) {
            if (!std::isfinite(*d)) {
                outError = "Non-finite Double for parameter '" + p.name + "'";
                return false;
            }
        } else if (const auto* v = std::get_if<Vec3d>(&ait->second)) {
            if (!std::isfinite(v->x) || !std::isfinite(v->y) || !std::isfinite(v->z)) {
                outError = "Non-finite Vec3d for parameter '" + p.name + "'";
                return false;
            }
        }
    }
    return true;
}

CommandResult CommandBus::dispatch(std::string_view name, const CommandArgs& args, uint32_t batchTicket, Reply reply) {
    const auto* spec = publicCommand(name);
    const bool managed = spec && !spec->has(command::Coordination) && spec->operation != Operation::Batch;
    const bool direct = managed && !batchTicket;
    const auto* action = managed && spec->has(command::CloseView) ? getArg<std::string>(args, "action") : nullptr;
    const auto ticket = direct ? service.open(spec->operation, 1, false, false, busy(), action && *action == "close") : batchTicket;
    if (managed && (!service.owns(ticket) || (!direct && busy())))
        return {false, CommandService::busyMessage, {}, "BUSY"};
    struct Release {
        CommandService& service;
        uint32_t ticket;
        ~Release() { if (ticket) service.close(ticket); }
    } release{service, direct ? ticket : 0};
    std::string err;
    CommandResult res{};
    if (!validate(name, args, err)) {
        res.ok = false;
        res.message = std::move(err);
    } else {
        auto it = registry_.find(std::string(name));
        // matchesType accepts safe numeric alternatives. Handlers consume the schema's
        // exact variant type, so normalize those alternatives after successful validation.
        // Canonically typed calls avoid copying their argument map.
        std::optional<CommandArgs> normalized;
        for (const auto& p : it->second.schema.params) {
            const auto arg = args.find(p.name);
            if (arg == args.end()) continue;
            std::optional<CommandArg> value;
            if (p.type == ArgType::Int) {
                if (const auto* n = std::get_if<u32>(&arg->second)) value = static_cast<i64>(*n);
            } else if (p.type == ArgType::Double) {
                if (const auto* ni = std::get_if<i64>(&arg->second)) value = static_cast<f64>(*ni);
                else if (const auto* nu = std::get_if<u32>(&arg->second)) value = static_cast<f64>(*nu);
            }
            if (value) {
                if (!normalized) normalized = args;
                (*normalized)[p.name] = std::move(*value);
            }
        }
        struct HandlerScope {
            CommandBus& bus;
            uint32_t ticket;
            const CommandSpec* previous;
            ~HandlerScope() { bus.handlerTicket_ = ticket; bus.activeCommand_ = previous; }
        } scope{*this, handlerTicket_, activeCommand_};
        activeCommand_ = spec;
        handlerTicket_ = ticket;
        res = it->second.handler(normalized ? *normalized : args);
    }

    if (!res.ok && res.code && std::strcmp(res.code, "__HOST_EFFECTS__") == 0) {
        return res;
    }

    if (spec && spec->result != ResultType::Handler && !res.ok && !res.code) res.code = "INVALID_ARGUMENT";
    if (reply == Reply::Api && res.ok && managed && projectReply) projectReply(spec->operation, res);
    if (reply == Reply::Status && res.value) ai_detail::projectCommandData(res);
    if (direct) service.step(ticket, res.ok);
    return res;
}

std::vector<const CommandSchema*> CommandBus::schemas() const {
    std::vector<const CommandSchema*> out;
    out.reserve(registry_.size());
    for (const auto& [k, e] : registry_) out.push_back(&e.schema);
    std::sort(out.begin(), out.end(), [](const CommandSchema* a, const CommandSchema* b) {
        return a->name < b->name;
    });
    return out;
}

CommandResult sceneDiagnostics(const SceneStore& scene) {
    std::vector<GpuSceneLight> lights;
    scene.collectGpuLights(lights);
    u32 camCount = 0, tgtCount = 0, plantCount = 0, paramCount = 0;
    for (EntityKind k : scene.kinds()) {
        if (k == EntityKind::Camera) ++camCount;
        else if (k == EntityKind::Target) ++tgtCount;
        else if (k == EntityKind::Plant) ++plantCount;
        else if (k == EntityKind::ParamSolid || k == EntityKind::ParamSpline) ++paramCount;
    }
    const auto& fo = scene.floatingOrigin();
    return CommandResult::fields({{"entities", scene.count()}, {"coreSourceId", coreSourceId},
        {"selected", scene.selectedCount()}, {"isolated", scene.isIsolated()}, {"materials", scene.materials().size()},
        {"assets", scene.textureAssets().size()}, {"lights", lights.size()}, {"cameras", camCount},
        {"targets", tgtCount}, {"plants", plantCount}, {"parametric", paramCount},
        {"hasGenerators", scene.hasActiveGenerators()}, {"hasCadGenerators", scene.hasCadGenerators()},
        {"hasPhysics", scene.hasActivePhysics()}, {"animTracks", scene.animation().tracks().size()},
        {"currentFrame", scene.animation().timeline().currentFrame}, {"docRev", scene.documentation().revision()},
        {"docBytes", scene.documentation().text().size()}, {"authorEnvelopes", scene.authorData().all().size()},
        {"undoDepth", scene.undoDepth()}, {"redoDepth", scene.redoDepth()}, {"historyBytes", scene.historyBytes()},
        {"gpuOrigin", reply::xyz(scene.gpuOrigin())},
        {"floatingOrigin", reply::record({
            {"origin", reply::xyz(fo.originMm)},
            {"radiusMm", editor::view::kRebaseRadiusMm},
            {"rebases", fo.rebaseCount},
            {"pathTracerOrigin", reply::xyz(fo.pathTracerOriginMm)},
            {"pathTracerRebases", fo.pathTracerRebases}
        })}});
}

void registerCoreSceneCommands(CommandBus& bus,
                               SceneStore& scene,
                               SceneClipboard* clipboard,
                               std::vector<CanonicalMesh>* meshes,
                               PluginHost* plugins,
                               HostViewportAccessor viewport,
                               std::shared_ptr<ai_detail::FrameAiSessionState> sharedState) {
    auto readDouble = [](const CommandArgs& args, const std::string& key, f64 def) -> f64 {
        auto it = args.find(key);
        if (it == args.end()) return def;
        if (const auto* d = std::get_if<f64>(&it->second)) return *d;
        if (const auto* i = std::get_if<i64>(&it->second)) return static_cast<f64>(*i);
        return def;
    };

    bus.registerCommand(Operation::Group,
        [&scene, meshes, sharedState](const CommandArgs& args) -> CommandResult {
            if (!meshes && sharedState && sharedState->effects) {
                return ai_detail::suspendHostCommand(*sharedState, scene, args);
            }
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const EntityId gid = scene.group(ids, defaultGroupName, true);
            if (!gid.isValid()) return {false, "Choose objects"};
            return {true, "Grouped selection", gid};
        });

    bus.registerCommand(Operation::Ungroup,
        [&scene, meshes, sharedState](const CommandArgs& args) -> CommandResult {
            if (!meshes && sharedState && sharedState->effects) {
                return ai_detail::suspendHostCommand(*sharedState, scene, args);
            }
            const auto* ids = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const u32 cnt = ids ? scene.ungroup(*ids) : scene.ungroupSelected();
            if (cnt == 0) return {false, "Choose Group objects"};
            return {true, "Ungrouped"};
        });

    bus.registerCommand(Operation::Duplicate,
        [&scene, meshes, sharedState](const CommandArgs& args) -> CommandResult {
            if (!meshes && sharedState && sharedState->effects) {
                return ai_detail::suspendHostCommand(*sharedState, scene, args);
            }
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "No entities provided to duplicate"};
            for (EntityId id : ids) if (!scene.isAlive(id)) return {false, "Entity not alive"};
            std::string authorError;
            const auto created = scene.duplicateEntities(ids, true, &authorError);
            if (created.empty() && !authorError.empty()) return {false, std::move(authorError), {}, "LIMIT_EXCEEDED"};
            if (created.empty()) return {false, "Duplicate failed"};
            return duplicateStatus(created.size(), created[0]);
        });

    bus.registerCommand(Operation::EditCopy,
        [&scene, clipboard, meshes, sharedState](const CommandArgs& args) -> CommandResult {
            if (!meshes && sharedState && sharedState->effects) {
                return ai_detail::suspendHostCommand(*sharedState, scene, args);
            }
            if (!clipboard) return {false, "Clipboard unavailable"};
            if (scene.selectedRoots().empty()) {
                return CommandResult::fields({{"objects", static_cast<i64>(0)}, {"roots", static_cast<i64>(0)}});
            }
            if (!clipboard->copySelected(scene)) return {false, "Copy failed"};
            return CommandResult::fields({
                {"objects", static_cast<i64>(clipboard->count())},
                {"roots", static_cast<i64>(clipboard->rootCount())}
            });
        });

    bus.registerCommand(Operation::EditPaste,
        [&scene, clipboard, meshes, sharedState](const CommandArgs& args) -> CommandResult {
            if (!meshes && sharedState && sharedState->effects) {
                return ai_detail::suspendHostCommand(*sharedState, scene, args);
            }
            if (!clipboard) return {false, "Clipboard unavailable"};
            if (clipboard->empty()) {
                return {true, "Pasted 0 root(s)", EntityId::invalid()};
            }
            AuthorTransferError error;
            const auto pasted = clipboard->paste(scene, true, &error);
            if (error.code) return {false, std::move(error.message), EntityId::invalid(), error.code};
            if (pasted.empty()) return {false, "Paste produced no nodes"};
            return {true, "Pasted " + std::to_string(pasted.size()) + " root(s)", pasted[0]};
        });

    bus.registerCommand(Operation::MaterialRename,
        [&scene, meshes, sharedState](const CommandArgs& args) -> CommandResult {
            const std::string& matTok = *CommandBus::getArg<std::string>(args, "material");
            const std::string& nm = *CommandBus::getArg<std::string>(args, "name");
            if (matTok.empty()) return {false, "Material UID not found", {}, "NOT_FOUND"};
            if (auto* host = (!meshes && sharedState) ? sharedState->effects : nullptr) {
                const u32 querySlot = host->nextRequestSlot();
                auto* queryRep = host->replyFor(querySlot);
                if (!queryRep) {
                    host->queueRequest(querySlot, reply::record({{"phase", "query"}}));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return ai_detail::finishHostReply(*queryRep);
                const auto* matsVal = queryRep->data.findKey("materials");
                if (!matsVal || !matsVal->isArray()) {
                    return {false, "Missing host material table", {}, "INVALID_ARGUMENT"};
                }
                struct HostMatRow {
                    Guid128          uid{};
                    std::string_view uidHex;
                    std::string_view name;
                    bool             isDefault = false;
                };
                std::vector<HostMatRow> hostMats;
                std::vector<material::LookupRow> rows;
                hostMats.reserve(matsVal->arrayVal.size());
                rows.reserve(matsVal->arrayVal.size());
                for (const auto& el : matsVal->arrayVal) {
                    if (!el.isObject()) continue;
                    const auto* uV = el.findKey("uid");
                    const auto* nV = el.findKey("name");
                    if (!uV || !uV->isString() || !nV || !nV->isString()) continue;
                    HostMatRow row{};
                    if (auto g = Guid128::fromHex(uV->strVal)) row.uid = *g;
                    row.uidHex = uV->strVal;
                    row.name = nV->strVal;
                    row.isDefault = el.getBool("isDefault", false);
                    rows.push_back({row.uid, row.name});
                    hostMats.push_back(row);
                }
                const u32 mid = material::resolveMaterialToken(rows, matTok);
                if (mid >= hostMats.size()) return {false, "Material UID not found", {}, "NOT_FOUND"};
                std::string trimmed, err;
                const auto st = material::validateRename(nm, hostMats[mid].isDefault, trimmed, err);
                if (st != material::Status::Ok) {
                    return {false, err, {}, material::statusErrorCode(st)};
                }
                const std::string resolvedUid(hostMats[mid].uidHex);
                if (hostMats[mid].name == trimmed) {
                    return CommandResult::fields({{"uid", resolvedUid}, {"name", trimmed}});
                }
                const u32 applySlot = host->nextRequestSlot();
                if (auto* applyRep = host->replyFor(applySlot)) {
                    if (!applyRep->ok) return ai_detail::finishHostReply(*applyRep);
                    const std::string outUid = applyRep->data.getString("uid");
                    const std::string outName = applyRep->data.getString("name");
                    return CommandResult::fields({
                        {"uid", outUid.empty() ? resolvedUid : outUid},
                        {"name", outName.empty() ? trimmed : outName},
                    });
                }
                host->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"uid", resolvedUid},
                    {"name", trimmed},
                }));
                return CommandResult::suspendForHostEffects();
            }
            const auto& mats = scene.materials();
            std::vector<material::LookupRow> rows;
            rows.reserve(mats.size());
            for (const auto& m : mats) rows.push_back({m.uid, m.name});
            const u32 mid = material::resolveMaterialToken(rows, matTok);
            if (mid >= mats.size()) return {false, "Material UID not found", {}, "NOT_FOUND"};
            std::string trimmed, err;
            const auto st = material::validateRename(nm, scene.isDefaultMaterial(mid), trimmed, err);
            if (st != material::Status::Ok) {
                return {false, err, {}, material::statusErrorCode(st)};
            }
            if (mats[mid].name == trimmed) {
                return CommandResult::fields({{"uid", mats[mid].uid.toHex()}, {"name", trimmed}});
            }
            if (!scene.renameMaterialWithUndo(mid, trimmed)) {
                return {false, "Rename rejected", {}, "INVALID_ARGUMENT"};
            }
            return CommandResult::fields({{"uid", scene.materials()[mid].uid.toHex()}, {"name", scene.materials()[mid].name}});
        });

    bus.registerCommand(Operation::PhysicsConfigure,
        [&scene, meshes, sharedState, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId target = *CommandBus::getArg<EntityId>(args, "id");
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Entity not alive"};
            auto* host = !meshes && sharedState ? sharedState->effects : nullptr;
            ai_detail::PhysicsEdit edit{scene.guids()[scene.toDense(target)]};
            EntityId splineSrc = EntityId::invalid();
            if (host) {
                if (auto result = edit.read(*host, false)) return std::move(*result);
            } else {
                splineSrc = scene.resolveSplineSource(target);
                if (const auto* tag = scene.physicsTag(target)) edit.before = physics_edit::configuration(*tag);
            }

            physics_edit::PhysicsConfigurePatch patch{};
            if (const auto* rem = CommandBus::getArg<bool>(args, "remove"); rem && *rem) patch.remove = true;
            if (const auto* en = CommandBus::getArg<bool>(args, "enabled")) { patch.hasEnabled = true; patch.enabled = *en; }
            if (args.contains("defaultMass")) { patch.hasDefaultMass = true; patch.defaultMass = readDouble(args, "defaultMass", -1.0); }
            if (const auto* g = CommandBus::getArg<Vec3d>(args, "gravity")) { patch.hasGravity = true; patch.gravityMm = *g; }
            if (args.contains("damping")) { patch.hasDamping = true; patch.damping = readDouble(args, "damping", -1.0); }
            if (args.contains("stiffness")) { patch.hasStiffness = true; patch.stiffness = readDouble(args, "stiffness", -1.0); }
            if (args.contains("bendStiffness")) { patch.hasBendStiff = true; patch.bendStiffness = readDouble(args, "bendStiffness", -1.0); }
            if (args.contains("followStiffness")) { patch.hasFollowStiff = true; patch.followStiffness = readDouble(args, "followStiffness", -1.0); }
            if (args.contains("substeps")) { patch.hasSubsteps = true; patch.substepsRaw = readDouble(args, "substeps", 0.0); }
            if (auto git = args.find("groundY"); git != args.end()) {
                patch.hasGroundY = true;
                if (std::holds_alternative<std::monostate>(git->second)) {
                    patch.groundYIsNull = true;
                } else {
                    patch.groundYMm = readDouble(args, "groundY", std::numeric_limits<f64>::quiet_NaN());
                }
            }
            std::string err;
            if (args.contains("colliders")) {
                const ai_detail::ValueArgument input(args, "colliders");
                patch.hasColliders = true;
                if (!hash::readPhysicsColliders(input.value(), patch.colliders, err))
                    return {false, err, {}, "INVALID_ARGUMENT"};
            }

            physics_edit::PhysicsConfigPlan plan{};
            const auto st = physics_edit::planPhysicsConfigure(edit.before, host || splineSrc.isValid(), patch, plan, &err);
            if (st != physics_edit::Status::Ok && st != physics_edit::Status::NoOp)
                return {false, err, {}, physics_edit::statusErrorCode(st)};
            if (host) return edit.publish(*host, st, plan);
            if (st == physics_edit::Status::NoOp)
                return {true, patch.remove ? "No SplinePhysicsTag to remove" : "Updated SplinePhysicsTag", target};

            const Guid128 targetGuid = edit.owner;
            const Guid128 srcGuid    = splineSrc.isValid() ? scene.guids()[scene.toDense(splineSrc)] : Guid128{};
            const std::optional<SplinePhysicsTag> beforeTag = scene.physicsTag(target) ? std::optional<SplinePhysicsTag>(*scene.physicsTag(target)) : std::nullopt;
            const std::optional<SplineNodeData> beforeSpline = (splineSrc.isValid() && scene.splineData(splineSrc)) ? std::optional<SplineNodeData>(*scene.splineData(splineSrc)) : std::nullopt;

            auto commitPhysUndo = [&](const std::string& label) {
                const std::optional<SplinePhysicsTag> afterTag = scene.physicsTag(target) ? std::optional<SplinePhysicsTag>(*scene.physicsTag(target)) : std::nullopt;
                const std::optional<SplineNodeData> afterSpline = (splineSrc.isValid() && scene.splineData(splineSrc)) ? std::optional<SplineNodeData>(*scene.splineData(splineSrc)) : std::nullopt;
                HistoryCustomOp op{};
                op.approxBytes = 1024u;
                op.sceneUndoFn = [targetGuid, srcGuid, beforeTag, beforeSpline](SceneStore& self) {
                    if (EntityId eid = self.findByGuid(targetGuid); eid.isValid()) {
                        if (beforeTag) self.ensurePhysicsTag(eid) = *beforeTag;
                        else self.removePhysicsTag(eid);
                    }
                    if (beforeSpline && srcGuid.isValid()) {
                        if (EntityId sid = self.findByGuid(srcGuid); sid.isValid()) self.setSplineData(sid, *beforeSpline, false);
                    }
                    self.markCadDirty();
                };
                op.sceneRedoFn = [targetGuid, srcGuid, afterTag, afterSpline](SceneStore& self) {
                    if (EntityId eid = self.findByGuid(targetGuid); eid.isValid()) {
                        if (afterTag) self.ensurePhysicsTag(eid) = *afterTag;
                        else self.removePhysicsTag(eid);
                    }
                    if (afterSpline && srcGuid.isValid()) {
                        if (EntityId sid = self.findByGuid(srcGuid); sid.isValid()) self.setSplineData(sid, *afterSpline, false);
                    }
                    self.markCadDirty();
                };
                scene.commitHistory(HistoryEntry{label, {std::move(op)}});
            };

            if (plan.removed) {
                if (auto* pt = scene.physicsTag(target)) {
                    if (splineSrc.isValid()) {
                        if (auto* sd = scene.splineDataMut(splineSrc)) pt->restoreToRest(sd->cage);
                    }
                }
                scene.removePhysicsTag(target);
                scene.markCadDirty();
                commitPhysUndo("Remove Spline Physics");
                return {true, "Removed SplinePhysicsTag", target};
            }

            auto& pt = scene.ensurePhysicsTag(target);
            if (!physics_edit::applyConfiguration(pt, std::move(plan.next), .001) && beforeTag)
                return {true, "Updated SplinePhysicsTag", target};
            if (const auto* sd = scene.splineData(splineSrc)) {
                if (pt.enabled && !pt.initialized) pt.resetFromCage(sd->cage);
                else if (patch.hasDefaultMass) pt.syncNamedMasses(sd->cage);
            }
            commitPhysUndo("Configure Spline Physics");
            return {true, "Updated SplinePhysicsTag", target};
        });

    bus.registerCommand(Operation::MaterialCreate,
        [&scene, meshes, sharedState](const CommandArgs& args) -> CommandResult {
            const auto* nameArg = CommandBus::getArg<std::string>(args, "name");
            std::optional<std::string_view> rawName;
            if (nameArg) rawName = *nameArg;
            const ai_detail::ValueArgument params(args, "params");
            const hash::FrameValue* paramsPtr = (args.contains("params") && !params.emptyText()) ? &params.value() : nullptr;
            MaterialRecord m{};
            std::string err;
            const auto st = material::validateCreate(paramsPtr, rawName, false, static_cast<u32>(scene.materials().size()), m, err);
            if (st != material::Status::Ok) {
                return {false, err, {}, material::statusErrorCode(st)};
            }
            if (auto* host = (!meshes && sharedState) ? sharedState->effects : nullptr) {
                const u32 applySlot = host->nextRequestSlot();
                if (auto* rep = host->replyFor(applySlot)) {
                    if (!rep->ok) return ai_detail::finishHostReply(*rep);
                    std::string uidHex = rep->data.getString("uid");
                    if (uidHex.empty()) uidHex = rep->data.getString("material");
                    if (uidHex.empty()) return {false, "Missing created material UID", {}, "COMMAND_FAILED"};
                    const auto* nameVal = rep->data.findKey("name");
                    const std::string outName = (nameVal && nameVal->isString()) ? nameVal->strVal : m.name;
                    const f64 idNum = rep->data.getNumber("id", 0.0);
                    const u32 idx = (std::isfinite(idNum) && idNum >= 0.0 && idNum <= static_cast<f64>(UINT32_MAX))
                        ? static_cast<u32>(idNum) : 0u;
                    return CommandResult::fields({{"id", idx}, {"uid", uidHex}, {"material", uidHex}, {"name", outName}});
                }
                const auto values = m.toParamsArray();
                host->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"name", m.name},
                    {"values", reply::list(values)},
                }));
                return CommandResult::suspendForHostEffects();
            }
            m.uid = scene.allocateFreshGuid();
            const u32 idx = scene.addMaterialWithUndo(std::move(m));
            const std::string uidHex = scene.materials()[idx].uid.toHex();
            return CommandResult::fields({{"id", idx}, {"uid", uidHex}, {"material", uidHex}, {"name", scene.materials()[idx].name}});
        });

    registerCanonicalFrameAiCommands(bus, scene, meshes, plugins, std::move(viewport), std::move(sharedState));
}

} // namespace frame::editor
