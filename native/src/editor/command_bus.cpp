#include "editor/command_bus.hpp"

#include <algorithm>
#include <cmath>

namespace frame::editor {

bool CommandBus::matchesType(const CommandArg& arg, ArgType expected) {
    if (expected == ArgType::Any) return true;
    switch (expected) {
    case ArgType::Bool:           return std::holds_alternative<bool>(arg);
    case ArgType::Int:            return std::holds_alternative<i64>(arg);
    case ArgType::Double:         return std::holds_alternative<f64>(arg) || std::holds_alternative<i64>(arg);
    case ArgType::UInt32:         return std::holds_alternative<u32>(arg);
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

bool CommandBus::validate(std::string_view name, const CommandArgs& args, std::string& outError) const {
    auto it = registry_.find(std::string(name));
    if (it == registry_.end()) {
        outError = "Unknown command: " + std::string(name);
        return false;
    }
    const CommandSchema& schema = it->second.schema;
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
        // Reject non-finite Double/Vec3d/Mat4d inputs before mutation!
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
        }
    }
    return true;
}

CommandResult CommandBus::dispatch(std::string_view name, const CommandArgs& args) {
    std::string err;
    CommandResult res{};
    if (!validate(name, args, err)) {
        res.ok = false;
        res.message = std::move(err);
    } else {
        auto it = registry_.find(std::string(name));
        res = it->second.handler(args);
    }

    if (log_.size() >= kMaxLogEntries) {
        log_.erase(log_.begin());
    }
    log_.push_back(CommandLogEntry{nextSeq_++, std::string(name), res});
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

void registerCoreSceneCommands(CommandBus& bus, SceneStore& scene) {
    bus.registerCommand(
        {"scene.select", "Select a single entity (or add/toggle with mode)",
         {{"entity", ArgType::EntityId, true}, {"mode", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            if (!id.isValid() || !scene.isAlive(id)) {
                return {false, "Entity is not alive"};
            }
            std::string mode = "replace";
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) mode = *m;
            if (mode == "add")         scene.setSelected(id, true);
            else if (mode == "toggle") scene.toggleSelected(id);
            else                       scene.selectSingle(id);
            return {true, "Selected entity", id};
        });

    bus.registerCommand(
        {"scene.selectMany", "Replace, add, or toggle a list of entities in selection",
         {{"entities", ArgType::EntityList, true}, {"mode", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "entities");
            std::string mode = "replace";
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) mode = *m;
            if (mode == "replace") {
                scene.setSelection(list);
            } else if (mode == "add") {
                for (EntityId id : list) if (scene.isAlive(id)) scene.setSelected(id, true);
            } else if (mode == "toggle") {
                for (EntityId id : list) if (scene.isAlive(id)) scene.toggleSelected(id);
            } else if (mode == "subtract") {
                for (EntityId id : list) if (scene.isAlive(id)) scene.setSelected(id, false);
            }
            return {true, "Updated selection (" + std::to_string(scene.selectedCount()) + " selected)"};
        });

    bus.registerCommand(
        {"scene.clearSelection", "Clear all selected entities", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            scene.clearSelection();
            return {true, "Selection cleared"};
        });

    bus.registerCommand(
        {"scene.setVisible", "Toggle entity visibility",
         {{"entity", ArgType::EntityId, true}, {"visible", ArgType::Bool, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            const bool vis = *CommandBus::getArg<bool>(args, "visible");
            if (!scene.isAlive(id)) return {false, "Entity not alive"};
            scene.setVisible(id, vis);
            return {true, vis ? "Entity shown" : "Entity hidden", id};
        });

    bus.registerCommand(
        {"scene.deleteSelected", "Delete all currently selected entities", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            auto sel = scene.selectedEntities();
            if (sel.empty()) return {false, "No entities selected"};
            for (EntityId id : sel) {
                if (scene.isAlive(id)) scene.destroyEntity(id);
            }
            return {true, "Deleted " + std::to_string(sel.size()) + " entities"};
        });

    bus.registerCommand(
        {"transform.setLocal", "Set entity local affine matrix (with Undo entry)",
         {{"entity", ArgType::EntityId, true}, {"matrix", ArgType::Mat4d, true}, {"recordUndo", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            const Mat4d m = *CommandBus::getArg<Mat4d>(args, "matrix");
            if (!scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 slot = scene.toDense(id);
            const Mat4d before = scene.localTransforms()[slot];
            scene.setLocalTransform(id, m);
            const bool recordUndo = CommandBus::getArg<bool>(args, "recordUndo") ? *CommandBus::getArg<bool>(args, "recordUndo") : true;
            if (recordUndo) {
                TransformDeltaEntry e{};
                e.items.push_back({id, before, m, Mat4d::identity(), Mat4d::identity(), false});
                scene.commitTransformDelta(std::move(e));
            }
            return {true, "Local transform updated", id};
        });

    bus.registerCommand(
        {"transform.setPivot", "Set entity local pivot matrix (with Undo entry)",
         {{"entity", ArgType::EntityId, true}, {"pivot", ArgType::Mat4d, true}, {"recordUndo", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            const Mat4d p = *CommandBus::getArg<Mat4d>(args, "pivot");
            if (!scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 slot = scene.toDense(id);
            const Mat4d before = scene.localPivots()[slot];
            scene.setLocalPivot(id, p);
            const bool recordUndo = CommandBus::getArg<bool>(args, "recordUndo") ? *CommandBus::getArg<bool>(args, "recordUndo") : true;
            if (recordUndo) {
                TransformDeltaEntry e{};
                e.items.push_back({id, Mat4d::identity(), Mat4d::identity(), before, p, true});
                scene.commitTransformDelta(std::move(e));
            }
            return {true, "Local pivot updated", id};
        });

    bus.registerCommand(
        {"transform.commitDelta", "Commit a completed multi-entity transform or pivot delta into Undo history",
         {{"delta", ArgType::TransformDelta, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            TransformDeltaEntry entry = *CommandBus::getArg<TransformDeltaEntry>(args, "delta");
            if (entry.items.empty()) return {false, "Empty transform delta"};
            const size_t n = entry.items.size();
            scene.commitTransformDelta(std::move(entry));
            return {true, "Committed delta (" + std::to_string(n) + " items)"};
        });

    bus.registerCommand(
        {"history.undo", "Undo last transform/pivot transaction", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            if (!scene.undo()) return {false, "Nothing to undo"};
            return {true, "Undo applied"};
        });

    bus.registerCommand(
        {"history.redo", "Redo last undone transaction", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            if (!scene.redo()) return {false, "Nothing to redo"};
            return {true, "Redo applied"};
        });

    bus.registerCommand(
        {"material.assign", "Assign a material index to an entity or all selected entities",
         {{"materialId", ArgType::UInt32, true}, {"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 matId = *CommandBus::getArg<u32>(args, "materialId");
            if (matId >= scene.materials().size()) return {false, "Material ID out of range"};
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*eid)) return {false, "Entity not alive"};
                scene.setEntityMaterial(*eid, matId);
                return {true, "Assigned material", *eid};
            }
            auto sel = scene.selectedEntities();
            if (sel.empty()) return {false, "No entities selected"};
            for (EntityId id : sel) scene.setEntityMaterial(id, matId);
            return {true, "Assigned material to " + std::to_string(sel.size()) + " entities"};
        });

    bus.registerCommand(
        {"material.update", "Update material record parameters",
         {{"materialId", ArgType::UInt32, true}, {"material", ArgType::Material, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 matId = *CommandBus::getArg<u32>(args, "materialId");
            const MaterialRecord& mat = *CommandBus::getArg<MaterialRecord>(args, "material");
            if (matId >= scene.materials().size()) return {false, "Material ID out of range"};
            scene.updateMaterial(matId, mat);
            return {true, "Material updated"};
        });
}

} // namespace frame::editor
