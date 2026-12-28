#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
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
    HistoryCustomOp selection{};
    selection.approxBytes = static_cast<u64>(beforeSelection.ordered.capacity() + 2) * sizeof(Guid128);
    selection.sceneUndoFn = [beforeSelection = std::move(beforeSelection)](SceneStore& self) {
        std::vector<EntityId> selected;
        selected.reserve(beforeSelection.ordered.size());
        for (const Guid128& guid : beforeSelection.ordered) {
            const EntityId id = self.findByGuid(guid);
            if (id.isValid()) selected.push_back(id);
        }
        self.setSelectionWithPrimary(selected, self.findByGuid(beforeSelection.primary));
    };
    selection.sceneRedoFn = [createdGuid](SceneStore& self) {
        self.selectSingle(self.findByGuid(createdGuid));
    };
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
    const bool statusOnly = res.value || (spec && (spec->operation == Operation::Inspect || spec->operation == Operation::History)) ||
        name == "collab.run" || name == "collab.request" || name == "collab.events" ||
        (reply == Reply::Api && res.hasJsonPrefix());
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
    std::ostringstream oss;
    oss << "{\"entities\":" << scene.count()
        << ",\"coreSourceId\":\"" << coreSourceId << "\""
        << ",\"selected\":" << scene.selectedCount()
        << ",\"isolated\":" << (scene.isIsolated() ? "true" : "false")
        << ",\"materials\":" << scene.materials().size()
        << ",\"assets\":" << scene.textureAssets().size()
        << ",\"lights\":" << lights.size()
        << ",\"cameras\":" << camCount
        << ",\"targets\":" << tgtCount
        << ",\"plants\":" << plantCount
        << ",\"parametric\":" << paramCount
        << ",\"hasGenerators\":" << (scene.hasActiveGenerators() ? "true" : "false")
        << ",\"hasCadGenerators\":" << (scene.hasCadGenerators() ? "true" : "false")
        << ",\"hasPhysics\":" << (scene.hasActivePhysics() ? "true" : "false")
        << ",\"animTracks\":" << scene.animation().tracks().size()
        << ",\"currentFrame\":" << scene.animation().timeline().currentFrame
        << ",\"docRev\":" << scene.documentation().revision()
        << ",\"docBytes\":" << scene.documentation().text().size()
        << ",\"authorEnvelopes\":" << scene.authorData().all().size()
        << ",\"undoDepth\":" << scene.undoDepth()
        << ",\"redoDepth\":" << scene.redoDepth()
        << ",\"historyBytes\":" << scene.historyBytes()
        << ",\"gpuOrigin\":[" << scene.gpuOrigin().x << "," << scene.gpuOrigin().y << "," << scene.gpuOrigin().z << "]}";
    return {true, oss.str()};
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
            if (!clipboard->copySelected(scene)) return {false, "Nothing selected to copy"};
            return {true, "Copied " + std::to_string(clipboard->count()) + " node(s)"};
        });

    bus.registerCommand(
        {"edit.paste", "Paste clipboard hierarchies into scene (one Undo)", {}},
        [&scene, clipboard](const CommandArgs&) -> CommandResult {
            if (!clipboard || clipboard->empty()) return {false, "Clipboard is empty"};
            AuthorTransferError error;
            const auto pasted = clipboard->paste(scene, true, &error);
            if (error.code) return {false, std::move(error.message), EntityId::invalid(), error.code};
            if (pasted.empty()) return {false, "Paste produced no nodes"};
            return {true, "Pasted " + std::to_string(pasted.size()) + " root(s)", pasted[0]};
        });

    auto resolveMaterialRef = [&scene](const std::string& token, u32& outIdx) -> bool {
        if (token.empty()) return false;
        const auto& mats = scene.materials();
        if (auto g = Guid128::fromHex(token)) {
            for (u32 i = 0; i < static_cast<u32>(mats.size()); ++i) {
                if (mats[i].uid == *g) { outIdx = i; return true; }
            }
        }
        char* end = nullptr;
        const unsigned long idx = std::strtoul(token.c_str(), &end, 10);
        if (end && end != token.c_str() && *end == '\0' && idx < mats.size()) {
            outIdx = static_cast<u32>(idx);
            return true;
        }
        for (u32 i = 0; i < static_cast<u32>(mats.size()); ++i) {
            if (mats[i].name == token) { outIdx = i; return true; }
        }
        return false;
    };

    bus.registerCommand(
        {"material.rename", "Rename a non-default material (1 Undo)",
         {{"material", ArgType::String, true}, {"name", ArgType::String, true}}},
        [&scene, resolveMaterialRef](const CommandArgs& args) -> CommandResult {
            u32 mid = 0;
            if (!resolveMaterialRef(*CommandBus::getArg<std::string>(args, "material"), mid)) {
                return {false, "Material not found"};
            }
            const std::string& nm = *CommandBus::getArg<std::string>(args, "name");
            if (!scene.renameMaterialWithUndo(mid, nm)) return {false, "Rename rejected"};
            return {true, "Renamed material"};
        });

    // Managed ESM/DOM execution is a host capability, separate from the native
    // declarative evaluator. Expose the canonical API without claiming
    // that the portable CPU core owns a JavaScript realm or a popup host. A host
    // with an actual runtime can replace these registrations on the same bus.
    bus.registerCommand(
        {"programs.describe", "Describe Scene Control execution and native host capabilities without running source", {}},
        [](const CommandArgs&) -> CommandResult {
            return {true, "{\"format\":\"frame.scene-control\",\"version\":1,"
                          "\"declarative\":{\"available\":true,\"widgets\":[\"slider\",\"toggle\",\"button\"]},"
                          "\"managed\":{\"available\":false,\"reason\":\"No JavaScript/Worker runtime is attached\"},"
                          "\"panel\":{\"available\":false},\"surfaces\":{\"available\":false},\"sourceExecution\":false}"};
        });
    bus.registerCommand(
        {"programs.status", "Inspect managed Scene Control runtime availability without executing source",
         {{"owner", ArgType::String, false}, {"id", ArgType::String, false}}},
        [](const CommandArgs&) -> CommandResult {
            return {true, "{\"available\":false,\"runtime\":\"unavailable\",\"instances\":[],\"contexts\":[],"
                          "\"reason\":\"No JavaScript/Worker runtime is attached\"}"};
        });
    bus.registerCommand(
        {"programs.panel", "Inspect, open, focus, close or configure Scene Control panel or surface",
         {{"action", ArgType::String, false}, {"id", ArgType::String, false},
          {"mode", ArgType::String, false}, {"anchor", ArgType::String, false},
          {"x", ArgType::Any, false}, {"y", ArgType::Any, false}, {"right", ArgType::Any, false}, {"bottom", ArgType::Any, false},
          {"width", ArgType::Any, false}, {"height", ArgType::Any, false},
          {"minWidth", ArgType::Any, false}, {"minHeight", ArgType::Any, false},
          {"maxWidth", ArgType::Any, false}, {"maxHeight", ArgType::Any, false},
          {"zIndex", ArgType::Any, false}, {"visible", ArgType::Bool, false},
          {"title", ArgType::String, false}, {"resizable", ArgType::Bool, false}, {"background", ArgType::String, false}}},
        [](const CommandArgs& args) -> CommandResult {
            const auto* action = CommandBus::getArg<std::string>(args, "action");
            if (!action || *action == "inspect")
                return {true, "{\"available\":false,\"open\":false,\"panels\":0,\"mode\":\"auto\",\"fullscreen\":false,\"surfaces\":[],\"reason\":\"No Scene Control panel host is attached\"}"};
            if (*action != "open" && *action != "focus" && *action != "close")
                return {false, "Invalid Scene Control panel action"};
            return {false, "UNAVAILABLE: No Scene Control panel host is attached"};
        });
    bus.registerCommand(
        {"programs.surfaces", "Manage unlimited Scene Control inline overlays and external windows",
         {{"action", ArgType::String, false}, {"id", ArgType::String, false}, {"enabled", ArgType::Bool, false},
          {"mode", ArgType::String, false}, {"anchor", ArgType::String, false},
          {"x", ArgType::Any, false}, {"y", ArgType::Any, false}, {"right", ArgType::Any, false}, {"bottom", ArgType::Any, false},
          {"width", ArgType::Any, false}, {"height", ArgType::Any, false},
          {"minWidth", ArgType::Any, false}, {"minHeight", ArgType::Any, false},
          {"maxWidth", ArgType::Any, false}, {"maxHeight", ArgType::Any, false},
          {"zIndex", ArgType::Any, false}, {"visible", ArgType::Bool, false},
          {"title", ArgType::String, false}, {"resizable", ArgType::Bool, false}, {"background", ArgType::String, false}}},
        [](const CommandArgs& args) -> CommandResult {
            const auto* actionP = CommandBus::getArg<std::string>(args, "action");
            const std::string action = (actionP && !actionP->empty()) ? *actionP : "list";
            if (action == "list")
                return {true, "{\"available\":false,\"fullscreen\":false,\"surfaces\":[],\"reason\":\"No Scene Control panel host is attached\"}"};
            if (action == "inspect")
                return {true, "{\"available\":false,\"open\":false,\"panels\":0,\"mode\":\"auto\",\"fullscreen\":false,\"surfaces\":[]}"};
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

            auto physTagConfigEqual = [](const std::optional<SplinePhysicsTag>& a,
                                         const std::optional<SplinePhysicsTag>& b) -> bool {
                if (a.has_value() != b.has_value()) return false;
                if (!a.has_value()) return true;
                if (a->enabled != b->enabled ||
                    a->gravity.x != b->gravity.x || a->gravity.y != b->gravity.y || a->gravity.z != b->gravity.z ||
                    a->damping != b->damping || a->iterations != b->iterations ||
                    a->stretchStiff != b->stretchStiff || a->bendStiff != b->bendStiff ||
                    a->followStiff != b->followStiff || a->vertexMass != b->vertexMass ||
                    a->hasGroundY != b->hasGroundY || (a->hasGroundY && a->groundY != b->groundY) ||
                    a->namedMasses != b->namedMasses || a->colliders.size() != b->colliders.size()) {
                    return false;
                }
                for (size_t i = 0; i < a->colliders.size(); ++i) {
                    const auto& ca = a->colliders[i];
                    const auto& cb = b->colliders[i];
                    if (ca.kind != cb.kind || ca.radiusMm != cb.radiusMm ||
                        ca.aMm.x != cb.aMm.x || ca.aMm.y != cb.aMm.y || ca.aMm.z != cb.aMm.z ||
                        ca.bMm.x != cb.bMm.x || ca.bMm.y != cb.bMm.y || ca.bMm.z != cb.bMm.z) {
                        return false;
                    }
                }
                return true;
            };
            auto commitPhysUndo = [&](const std::string& label) -> bool {
                const std::optional<SplinePhysicsTag> afterTag = scene.physicsTag(target) ? std::optional<SplinePhysicsTag>(*scene.physicsTag(target)) : std::nullopt;
                const std::optional<SplineNodeData> afterSpline = (splineSrc.isValid() && scene.splineData(splineSrc)) ? std::optional<SplineNodeData>(*scene.splineData(splineSrc)) : std::nullopt;
                if (physTagConfigEqual(beforeTag, afterTag)) return false;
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
                return true;
            };

            if (const auto* rem = CommandBus::getArg<bool>(args, "remove"); rem && *rem) {
                if (!beforeTag.has_value()) {
                    return {true, "No SplinePhysicsTag to remove", target};
                }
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
            if (args.contains("defaultMass")) {
                const f64 dm = readDouble(args, "defaultMass", -1.0);
                if (!std::isfinite(dm) || dm < 0.0) return {false, "defaultMass must be finite and >= 0"};
            }
            if (!splineSrc.isValid()) return {false, "Physics requires a spline cage"};
            for (const char* key : {"damping", "stiffness", "bendStiffness", "followStiffness"}) {
                if (!args.contains(key)) continue;
                const f64 value = readDouble(args, key, -1.0);
                if (!std::isfinite(value) || value < 0 || value > 1)
                    return {false, std::string(key) + " must be in [0, 1]"};
            }
            if (args.contains("substeps")) {
                const auto steps = readDouble(args, "substeps", 0);
                if (!(steps >= 1 && steps <= 32 && std::floor(steps) == steps))
                    return {false, "substeps must be an integer in [1, 32]"};
            }
            std::optional<std::vector<PhysicsCollider>> parsedColliders;
            if (args.contains("colliders")) {
                const ai_detail::ValueArgument input(args, "colliders");
                const auto& values = input.value();
                if (values.kind != hash::FrameValue::Kind::Array)
                    return {false, "Invalid physics colliders", {}, "INVALID_ARGUMENT"};
                auto& colliders = parsedColliders.emplace();
                colliders.reserve(values.arrayVal.size());
                for (const auto& item : values.arrayVal) {
                    auto col = hash::physicsCollider(item);
                    if (!col) return {false, "Invalid physics collider", {}, "INVALID_ARGUMENT"};
                    colliders.push_back(*col);
                }
            }

            auto& pt = scene.ensurePhysicsTag(target);
            if (const auto* en = CommandBus::getArg<bool>(args, "enabled")) pt.enabled = *en;
            if (args.contains("defaultMass"))     pt.vertexMass   = readDouble(args, "defaultMass", pt.vertexMass);
            if (const auto* g = CommandBus::getArg<Vec3d>(args, "gravity")) pt.gravity = *g * 0.001;
            if (args.contains("damping"))         pt.damping      = std::clamp(readDouble(args, "damping", pt.damping), 0.0, 1.0);
            if (args.contains("stiffness"))       pt.stretchStiff = std::clamp(readDouble(args, "stiffness", pt.stretchStiff), 0.0, 1.0);
            if (args.contains("bendStiffness"))   pt.bendStiff    = std::clamp(readDouble(args, "bendStiffness", pt.bendStiff), 0.0, 1.0);
            if (args.contains("followStiffness")) pt.followStiff  = std::clamp(readDouble(args, "followStiffness", pt.followStiff), 0.0, 1.0);
            if (args.contains("substeps")) {
                const f64 sub = readDouble(args, "substeps", static_cast<f64>(pt.iterations));
                pt.iterations = static_cast<u32>(std::clamp(std::lround(sub), 1l, 32l));
            }
            if (auto git = args.find("groundY"); git != args.end()) {
                if (std::holds_alternative<std::monostate>(git->second)) {
                    pt.hasGroundY = false;
                } else {
                    pt.hasGroundY = true;
                    // Canonical API/HASH groundY is authored in millimetres; store metres internally.
                    pt.groundY = readDouble(args, "groundY", pt.groundY * 1000.0) * 0.001;
                }
            }
            if (parsedColliders.has_value()) {
                pt.colliders = std::move(*parsedColliders);
            }
            if (const auto* sd = scene.splineData(splineSrc)) {
                if (pt.enabled && !pt.initialized) pt.resetFromCage(sd->cage);
                else if (args.contains("defaultMass")) pt.syncNamedMasses(sd->cage);
            }
            commitPhysUndo("Configure Spline Physics");
            return {true, "Updated SplinePhysicsTag", target};
        });

    bus.registerCommand(
        {"material.create", "Create a new PBR material with optional name and params object",
         {{"name", ArgType::String, false}, {"params", ArgType::Any, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            MaterialRecord m{};
            m.name  = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : ("mat" + std::to_string(scene.materials().size()));
            const ai_detail::ValueArgument params(args, "params");
            if (args.contains("params") && !params.emptyText()) {
                const auto& input = params.value();
                if (input.kind != hash::FrameValue::Kind::Object)
                    return {false, "material.create params must be a JSON object"};
                for (const auto& [key, value] : input.objectVal) {
                    const f64 v = value.asNumber(std::numeric_limits<f64>::quiet_NaN());
                    if (!std::isfinite(v)) return {false, "Invalid numeric value for material parameter: " + key};
                    auto inRange = [&](f64 lo, f64 hi) { return v >= lo && v <= hi; };
                    if (key == "h" || key == "hue") {
                        if (!inRange(-360000.0, 360000.0)) return {false, "Invalid material parameter: " + key};
                        m.h = v;
                    } else if (key == "s" || key == "saturation") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.s = v;
                    } else if (key == "l" || key == "lightness") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.l = v;
                    } else if (key == "emm" || key == "emission") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.emm = v;
                    } else if (key == "rough" || key == "roughness") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.rough = v;
                    } else if (key == "metal" || key == "metallic") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.metal = v;
                    } else if (key == "opac" || key == "opacity") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.opac = v;
                    } else if (key == "bump") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.bump = v;
                    } else if (key == "heightBump") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.heightBump = v;
                    } else if (key == "sss") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.sss = v;
                    } else if (key == "sssRadius") {
                        if (v < 0.0 || v > 100000.0) return {false, "Invalid material parameter: " + key};
                        m.sssRadius = v;
                    } else if (key == "ior") {
                        if (!inRange(1.0, 4.0)) return {false, "Invalid material parameter: " + key};
                        m.ior = v;
                    } else if (key == "aoStrength") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.aoStrength = v;
                    } else if (key == "alphaCutoff") {
                        if (!inRange(0.0, 100.0)) return {false, "Invalid material parameter: " + key};
                        m.alphaCutoff = v;
                    } else if (key == "alphaMode") {
                        if (std::trunc(v) != v || !inRange(0.0, 2.0)) return {false, "Invalid material parameter: " + key};
                        m.alphaMode = static_cast<u32>(v);
                    } else if (key == "normalY") {
                        if (v != 1.0 && v != -1.0) return {false, "Invalid material parameter: " + key};
                        m.normalY = v;
                    } else if (key == "opacityChannel" || key == "roughChannel" || key == "metalChannel" || key == "aoChannel") {
                        if (std::trunc(v) != v || !inRange(0.0, 4.0)) return {false, "Invalid material parameter: " + key};
                        if (key == "opacityChannel") m.opacityChannel = static_cast<u32>(v);
                        else if (key == "roughChannel") m.roughChannel = static_cast<u32>(v);
                        else if (key == "metalChannel") m.metalChannel = static_cast<u32>(v);
                        else m.aoChannel = static_cast<u32>(v);
                    } else {
                        return {false, "Invalid material parameter: " + key};
                    }
                }
            }
            m.uid = scene.allocateFreshGuid();
            const u32 idx = scene.addMaterialWithUndo(std::move(m));
            const std::string uidHex = scene.materials()[idx].uid.toHex();
            return {true, "{\"id\":" + std::to_string(idx) + ",\"uid\":\"" + uidHex +
                          "\",\"material\":\"" + uidHex + "\",\"name\":" +
                          ai_detail::jsonEscapeStr(scene.materials()[idx].name) + "}"};
        });

    registerCanonicalFrameAiCommands(bus, scene, meshes, plugins, std::move(viewport));
}

} // namespace frame::editor
