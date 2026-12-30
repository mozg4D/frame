#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/physics_edit.hpp"
#include "io/hash_codec.hpp"
#include "frame_core_id.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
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
    case ArgType::UInt32:         return std::holds_alternative<u32>(arg) || std::holds_alternative<i64>(arg);
    case ArgType::String:         return std::holds_alternative<std::string>(arg);
    case ArgType::Vec3d:          return std::holds_alternative<Vec3d>(arg);
    case ArgType::Mat4d:          return std::holds_alternative<Mat4d>(arg);
    case ArgType::EntityId:       return std::holds_alternative<EntityId>(arg);
    case ArgType::EntityList:     return std::holds_alternative<std::vector<EntityId>>(arg);
    case ArgType::TransformDelta: return std::holds_alternative<TransformDeltaEntry>(arg);
    case ArgType::Material:       return std::holds_alternative<MaterialRecord>(arg);
    default:                      return false;
    }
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
        if (p.type == ArgType::UInt32) {
            if (const auto* n = std::get_if<i64>(&ait->second);
                n && (*n < 0 || static_cast<u64>(*n) > std::numeric_limits<u32>::max())) {
                outError = "Out-of-range UInt32 for parameter '" + p.name + "'";
                return false;
            }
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
        } else if (const auto* m = std::get_if<Mat4d>(&ait->second)) {
            for (f64 e : m->m) {
                if (!std::isfinite(e)) {
                    outError = "Non-finite Mat4d for parameter '" + p.name + "'";
                    return false;
                }
            }
        } else if (const auto* delta = std::get_if<TransformDeltaEntry>(&ait->second)) {
            for (const auto& item : delta->items) {
                if (!item.finite()) {
                    outError = "Non-finite TransformDelta for parameter '" + p.name + "'";
                    return false;
                }
            }
        } else if (const auto* material = std::get_if<MaterialRecord>(&ait->second)) {
            for (f64 e : material->toParamsArray()) {
                if (!std::isfinite(e)) {
                    outError = "Non-finite Material for parameter '" + p.name + "'";
                    return false;
                }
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
            if (p.type == ArgType::UInt32) {
                if (const auto* n = std::get_if<i64>(&arg->second)) value = static_cast<u32>(*n);
            } else if (p.type == ArgType::Int) {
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
            uint32_t& current;
            uint32_t previous;
            ~HandlerScope() { current = previous; }
        } scope{handlerTicket_, handlerTicket_};
        handlerTicket_ = ticket;
        res = it->second.handler(normalized ? *normalized : args);
    }

    if (spec && spec->result != ResultType::Handler && !res.ok && !res.code) res.code = "INVALID_ARGUMENT";
    if (log_.size() >= kMaxLogEntries) {
        log_.erase(log_.begin());
    }
    // The log also sees commands inside a batch or attributed request. Keep
    // their status and owner without pinning successful API payloads.
    const bool statusOnly = res.value || (spec && (spec->has(command::ReadOnly) ||
        spec->has(command::Coordination) || spec->operation == Operation::History));
    log_.push_back(CommandLogEntry{nextSeq_++, std::string(name),
        res.ok && statusOnly ? CommandResult{true, {}, res.affectedEntity, res.code, res.projection} : res});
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
    return CommandResult::fields({{"entities", scene.count()}, {"coreSourceId", coreSourceId},
        {"selected", scene.selectedCount()}, {"isolated", scene.isIsolated()}, {"materials", scene.materials().size()},
        {"assets", scene.textureAssets().size()}, {"lights", lights.size()}, {"cameras", camCount},
        {"targets", tgtCount}, {"plants", plantCount}, {"parametric", paramCount},
        {"hasGenerators", scene.hasActiveGenerators()}, {"hasCadGenerators", scene.hasCadGenerators()},
        {"hasPhysics", scene.hasActivePhysics()}, {"animTracks", scene.animation().tracks().size()},
        {"currentFrame", scene.animation().timeline().currentFrame}, {"docRev", scene.documentation().revision()},
        {"docBytes", scene.documentation().text().size()}, {"authorEnvelopes", scene.authorData().all().size()},
        {"undoDepth", scene.undoDepth()}, {"redoDepth", scene.redoDepth()}, {"historyBytes", scene.historyBytes()},
        {"gpuOrigin", reply::xyz(scene.gpuOrigin())}});
}

void registerCoreSceneCommands(CommandBus& bus,
                               SceneStore& scene,
                               SceneClipboard* clipboard,
                               std::vector<CanonicalMesh>* meshes,
                               PluginHost* plugins,
                               HostViewportAccessor viewport) {
    auto readDouble = [](const CommandArgs& args, const std::string& key, f64 def) -> f64 {
        auto it = args.find(key);
        if (it == args.end()) return def;
        if (const auto* d = std::get_if<f64>(&it->second)) return *d;
        if (const auto* i = std::get_if<i64>(&it->second)) return static_cast<f64>(*i);
        return def;
    };

    bus.registerCommand(
        {"scene.group", std::string(commandSpec("scene.group")->description),
         {{"ids", ArgType::EntityList, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const EntityId gid = scene.group(ids, defaultGroupName, true);
            if (!gid.isValid()) return {false, "Choose objects"};
            return {true, "Grouped selection", gid};
        });

    bus.registerCommand(
        {"scene.ungroup", std::string(commandSpec("scene.ungroup")->description),
         {{"ids", ArgType::EntityList, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto* ids = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const u32 cnt = ids ? scene.ungroup(*ids) : scene.ungroupSelected();
            if (cnt == 0) return {false, "Choose Group objects"};
            return {true, "Ungrouped"};
        });

    bus.registerCommand(
        {"scene.duplicate", std::string(commandSpec("scene.duplicate")->description),
         {{"ids", ArgType::EntityList, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "No entities provided to duplicate"};
            for (EntityId id : ids) if (!scene.isAlive(id)) return {false, "Entity not alive"};
            std::string authorError;
            const auto created = scene.duplicateEntities(ids, true, &authorError);
            if (created.empty() && !authorError.empty()) return {false, std::move(authorError), {}, "LIMIT_EXCEEDED"};
            if (created.empty()) return {false, "Duplicate failed"};
            return duplicateStatus(created.size(), created[0]);
        });

    bus.registerCommand(
        {"edit.copy", "Copy selected root hierarchies into scene clipboard", {}},
        [&scene, clipboard](const CommandArgs&) -> CommandResult {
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

    bus.registerCommand(
        {"edit.paste", "Paste clipboard hierarchies into scene (one Undo)", {}},
        [&scene, clipboard](const CommandArgs&) -> CommandResult {
            if (!clipboard) return {false, "Clipboard unavailable"};
            if (clipboard->empty()) return {true, "Pasted 0 root(s)", EntityId::invalid()};
            AuthorTransferError error;
            const auto pasted = clipboard->paste(scene, true, &error);
            if (error.code) return {false, std::move(error.message), EntityId::invalid(), error.code};
            if (pasted.empty()) return {false, "Paste produced no nodes"};
            return {true, "Pasted " + std::to_string(pasted.size()) + " root(s)", pasted[0]};
        });

    bus.registerCommand(
        {"material.rename", "Rename a non-default material (1 Undo)",
         {{"material", ArgType::String, true}, {"name", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& mats = scene.materials();
            std::vector<material::LookupRow> rows;
            rows.reserve(mats.size());
            for (const auto& m : mats) rows.push_back({m.uid, m.name});
            const u32 mid = material::resolveMaterialToken(rows, *CommandBus::getArg<std::string>(args, "material"));
            if (mid >= mats.size()) return {false, "Material UID not found", {}, "NOT_FOUND"};
            const std::string& nm = *CommandBus::getArg<std::string>(args, "name");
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

    // Managed ESM/DOM execution is a host capability, separate from the native
    // declarative evaluator. Expose the canonical API without claiming
    // that the portable CPU core owns a JavaScript realm or a popup host. A host
    // with an actual runtime can replace these registrations on the same bus.
    bus.registerCommand(
        {"programs.describe", "Describe Scene Control execution and native host capabilities without running source", {}},
        [](const CommandArgs&) -> CommandResult {
            return CommandResult::fields({{"format", "frame.scene-control"}, {"version", 1},
                {"declarative", reply::record({{"available", true}, {"widgets", reply::list(std::array{"slider", "toggle", "button"})}})},
                {"managed", reply::record({{"available", false}, {"reason", "No JavaScript/Worker runtime is attached"}})},
                {"panel", reply::record({{"available", false}})}, {"surfaces", reply::record({{"available", false}})},
                {"sourceExecution", false}});
        });
    bus.registerCommand(
        {"programs.status", "Inspect managed Scene Control runtime availability without executing source",
         {{"owner", ArgType::String, false}, {"id", ArgType::String, false}}},
        [](const CommandArgs&) -> CommandResult {
            return CommandResult::fields({{"available", false}, {"runtime", "unavailable"}, {"instances", reply::array()},
                {"contexts", reply::array()}, {"reason", "No JavaScript/Worker runtime is attached"}});
        });
    std::vector<CommandParamSchema> surfaceParams = {{"action", ArgType::String, false}, {"id", ArgType::String, false},
          {"mode", ArgType::String, false}, {"anchor", ArgType::String, false},
          {"x", ArgType::Any, false}, {"y", ArgType::Any, false}, {"right", ArgType::Any, false}, {"bottom", ArgType::Any, false},
          {"width", ArgType::Any, false}, {"height", ArgType::Any, false},
          {"minWidth", ArgType::Any, false}, {"minHeight", ArgType::Any, false},
          {"maxWidth", ArgType::Any, false}, {"maxHeight", ArgType::Any, false},
          {"zIndex", ArgType::Any, false}, {"visible", ArgType::Bool, false},
          {"title", ArgType::String, false}, {"resizable", ArgType::Bool, false}, {"background", ArgType::String, false}};
    bus.registerCommand(
        {"programs.panel", "Inspect, open, focus, close or configure Scene Control panel or surface", surfaceParams},
        [](const CommandArgs& args) -> CommandResult {
            const auto* action = CommandBus::getArg<std::string>(args, "action");
            if (!action || *action == "inspect")
                return CommandResult::fields({{"available", false}, {"open", false}, {"panels", 0}, {"mode", "auto"},
                    {"fullscreen", false}, {"surfaces", reply::array()}, {"reason", "No Scene Control panel host is attached"}});
            if (*action != "open" && *action != "focus" && *action != "close")
                return {false, "Invalid Scene Control panel action"};
            return {false, "UNAVAILABLE: No Scene Control panel host is attached"};
        });
    surfaceParams.insert(surfaceParams.begin() + 2, {"enabled", ArgType::Bool, false});
    bus.registerCommand(
        {"programs.surfaces", "Manage unlimited Scene Control inline overlays and external windows", std::move(surfaceParams)},
        [](const CommandArgs& args) -> CommandResult {
            const auto* actionP = CommandBus::getArg<std::string>(args, "action");
            const std::string action = (actionP && !actionP->empty()) ? *actionP : "list";
            if (action == "list")
                return CommandResult::fields({{"available", false}, {"fullscreen", false}, {"surfaces", reply::array()},
                    {"reason", "No Scene Control panel host is attached"}});
            if (action == "inspect")
                return CommandResult::fields({{"available", false}, {"open", false}, {"panels", 0},
                    {"mode", "auto"}, {"fullscreen", false}, {"surfaces", reply::array()}});
            if (action != "open" && action != "focus" && action != "close" && action != "update" && action != "remove" && action != "fullscreen")
                return {false, "Unsupported surface action: " + action};
            return {false, "UNAVAILABLE: No Scene Control panel host is attached"};
        });
    const auto unavailableManagedProgram = [](const CommandArgs&) -> CommandResult {
        return {false, "UNAVAILABLE: Managed Scene Control requires an attached JavaScript/Worker runtime; persisted source remains inert"};
    };
    bus.registerCommand(
        {"programs.start", "Managed Scene Control lifecycle (requires an attached JavaScript/Worker runtime)",
         {{"owner", ArgType::String, true}, {"id", ArgType::String, true}}}, unavailableManagedProgram);
    bus.registerCommand(
        {"programs.stop", "Managed Scene Control lifecycle (requires an attached JavaScript/Worker runtime)",
         {{"owner", ArgType::String, true}, {"id", ArgType::String, true}}}, unavailableManagedProgram);
    bus.registerCommand(
        {"programs.restart", "Managed Scene Control lifecycle (requires an attached JavaScript/Worker runtime)",
         {{"owner", ArgType::String, true}, {"id", ArgType::String, true}}}, unavailableManagedProgram);
    bus.registerCommand(
        {"programs.invoke", "Invoke a managed program method (requires an attached JavaScript/Worker runtime)",
         {{"owner", ArgType::String, true}, {"id", ArgType::String, true},
          {"method", ArgType::String, true}, {"args", ArgType::Any, false}}}, unavailableManagedProgram);
    bus.registerCommand(
        {"programs.job", "Read a managed program job (requires an attached JavaScript/Worker runtime)",
         {{"jobId", ArgType::String, true}}}, unavailableManagedProgram);
    bus.registerCommand(
        {"programs.terminateContext", "Terminate a managed Worker (requires an attached JavaScript/Worker runtime)",
         {{"context", ArgType::String, true}}}, unavailableManagedProgram);

    bus.registerCommand(
        {"physics.configure", "Configure SplinePhysicsTag enabled/defaultMass/gravity/damping/stiffness/bendStiffness/followStiffness/substeps/groundY/colliders/remove",
         {{"id", ArgType::EntityId, true}, {"enabled", ArgType::Bool, false}, {"defaultMass", ArgType::Double, false},
          {"gravity", ArgType::Vec3d, false}, {"damping", ArgType::Double, false}, {"stiffness", ArgType::Double, false},
          {"bendStiffness", ArgType::Double, false}, {"followStiffness", ArgType::Double, false},
          {"substeps", ArgType::Int, false}, {"groundY", ArgType::Any, false},
          {"colliders", ArgType::Any, false}, {"remove", ArgType::Bool, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId target = *CommandBus::getArg<EntityId>(args, "id");
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Entity not alive"};
            const EntityId splineSrc = scene.resolveSplineSource(target);
            const Guid128 targetGuid = scene.guids()[scene.toDense(target)];
            const Guid128 srcGuid    = splineSrc.isValid() ? scene.guids()[scene.toDense(splineSrc)] : Guid128{};
            const std::optional<SplinePhysicsTag> beforeTag = scene.physicsTag(target) ? std::optional<SplinePhysicsTag>(*scene.physicsTag(target)) : std::nullopt;
            const std::optional<SplineNodeData> beforeSpline = (splineSrc.isValid() && scene.splineData(splineSrc)) ? std::optional<SplineNodeData>(*scene.splineData(splineSrc)) : std::nullopt;

            auto tagToCfgMm = [](const SplinePhysicsTag& t) -> physics_edit::PhysicsConfigMm {
                physics_edit::PhysicsConfigMm cfg{};
                cfg.version = t.version;
                cfg.enabled = t.enabled;
                cfg.defaultMass = t.vertexMass;
                cfg.gravityMm = t.gravity * 1000.0;
                cfg.damping = t.damping;
                cfg.stiffness = t.stretchStiff;
                cfg.bendStiffness = t.bendStiff;
                cfg.followStiffness = t.followStiff;
                cfg.substeps = t.iterations;
                cfg.hasGroundY = t.hasGroundY;
                cfg.groundYMm = t.groundY * 1000.0;
                cfg.colliders = t.colliders;
                cfg.masses = t.namedMasses;
                return cfg;
            };
            std::optional<physics_edit::PhysicsConfigMm> beforeCfg;
            if (beforeTag.has_value()) beforeCfg = tagToCfgMm(*beforeTag);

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
            if (args.contains("colliders")) {
                const ai_detail::ValueArgument input(args, "colliders");
                const auto& values = input.value();
                if (values.kind != hash::FrameValue::Kind::Array)
                    return {false, "Invalid physics colliders", {}, "INVALID_ARGUMENT"};
                patch.hasColliders = true;
                patch.colliders.reserve(values.arrayVal.size());
                for (const auto& item : values.arrayVal) {
                    auto col = hash::physicsCollider(item);
                    if (!col) return {false, "Invalid physics collider", {}, "INVALID_ARGUMENT"};
                    patch.colliders.push_back(*col);
                }
            }

            physics_edit::PhysicsConfigPlan plan{};
            std::string err;
            const auto st = physics_edit::planPhysicsConfigure(beforeCfg, splineSrc.isValid(), patch, plan, &err);
            if (st == physics_edit::Status::NoOp) {
                return {true, patch.remove ? "No SplinePhysicsTag to remove" : "Updated SplinePhysicsTag", target};
            }
            if (st != physics_edit::Status::Ok) {
                return {false, err, {}, physics_edit::statusErrorCode(st)};
            }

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

            const Vec3d nextGravityM = plan.next.gravityMm * 0.001;
            const f64   nextGroundYM = plan.next.groundYMm * 0.001;
            if (beforeTag.has_value()) {
                const auto& bt = *beforeTag;
                bool sameCols = bt.colliders.size() == plan.next.colliders.size();
                for (size_t i = 0; sameCols && i < bt.colliders.size(); ++i) {
                    const auto& ca = bt.colliders[i];
                    const auto& cb = plan.next.colliders[i];
                    sameCols = (ca.kind == cb.kind &&
                                ca.aMm.x == cb.aMm.x && ca.aMm.y == cb.aMm.y && ca.aMm.z == cb.aMm.z &&
                                (ca.kind != PhysicsCollider::Kind::Capsule ||
                                 (ca.bMm.x == cb.bMm.x && ca.bMm.y == cb.bMm.y && ca.bMm.z == cb.bMm.z)) &&
                                ca.radiusMm == cb.radiusMm);
                }
                const bool sameMetreTag =
                    bt.version == plan.next.version &&
                    bt.enabled == plan.next.enabled &&
                    bt.vertexMass == plan.next.defaultMass &&
                    bt.gravity.x == nextGravityM.x && bt.gravity.y == nextGravityM.y && bt.gravity.z == nextGravityM.z &&
                    bt.damping == plan.next.damping &&
                    bt.stretchStiff == plan.next.stiffness &&
                    bt.bendStiff == plan.next.bendStiffness &&
                    bt.followStiff == plan.next.followStiffness &&
                    bt.iterations == plan.next.substeps &&
                    bt.hasGroundY == plan.next.hasGroundY &&
                    (!bt.hasGroundY || bt.groundY == nextGroundYM) &&
                    sameCols;
                if (sameMetreTag) {
                    return {true, "Updated SplinePhysicsTag", target};
                }
            }

            auto& pt = scene.ensurePhysicsTag(target);
            pt.version      = plan.next.version;
            pt.enabled      = plan.next.enabled;
            pt.vertexMass   = plan.next.defaultMass;
            pt.gravity      = nextGravityM;
            pt.damping      = plan.next.damping;
            pt.stretchStiff = plan.next.stiffness;
            pt.bendStiff    = plan.next.bendStiffness;
            pt.followStiff  = plan.next.followStiffness;
            pt.iterations   = plan.next.substeps;
            pt.hasGroundY   = plan.next.hasGroundY;
            pt.groundY      = nextGroundYM;
            pt.colliders    = std::move(plan.next.colliders);
            if (const auto* sd = scene.splineData(splineSrc)) {
                if (pt.enabled && !pt.initialized) pt.resetFromCage(sd->cage);
                else if (patch.hasDefaultMass) pt.syncNamedMasses(sd->cage);
            }
            commitPhysUndo("Configure Spline Physics");
            return {true, "Updated SplinePhysicsTag", target};
        });

    bus.registerCommand(
        {"material.create", "Create a new PBR material with optional name and params object",
         {{"name", ArgType::String, false}, {"params", ArgType::Any, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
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
            m.uid = scene.allocateFreshGuid();
            const u32 idx = scene.addMaterialWithUndo(std::move(m));
            const std::string uidHex = scene.materials()[idx].uid.toHex();
            return CommandResult::fields({{"id", idx}, {"uid", uidHex}, {"material", uidHex}, {"name", scene.materials()[idx].name}});
        });

    registerCanonicalFrameAiCommands(bus, scene, meshes, plugins, std::move(viewport));
}

} // namespace frame::editor
