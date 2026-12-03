#include "editor/command_bus.hpp"

#include "geometry/spline_edit.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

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

void registerCoreSceneCommands(CommandBus& bus, SceneStore& scene, SceneClipboard* clipboard) {
    auto readDouble = [](const CommandArgs& args, const std::string& key, f64 def) -> f64 {
        auto it = args.find(key);
        if (it == args.end()) return def;
        if (const auto* d = std::get_if<f64>(&it->second)) return *d;
        if (const auto* i = std::get_if<i64>(&it->second)) return static_cast<f64>(*i);
        return def;
    };

    // -------------------------------------------------------------------------
    // Selection
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"scene.select", "Select a single entity (or add/toggle with mode)",
         {{"entity", ArgType::EntityId, true}, {"mode", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity is not alive"};
            std::string mode = "replace";
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) mode = *m;
            if (mode == "add")           scene.setSelected(id, true);
            else if (mode == "toggle")   scene.toggleSelected(id);
            else                         scene.selectSingle(id);
            return {true, "Selected entity", id};
        });

    bus.registerCommand(
        {"scene.selectMany", "Replace, add, toggle, or subtract a list of entities in selection",
         {{"entities", ArgType::EntityList, true}, {"mode", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "entities");
            std::string mode = "replace";
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) mode = *m;
            if (mode == "replace")       scene.setSelection(list);
            else if (mode == "add")      { for (EntityId id : list) if (scene.isAlive(id)) scene.setSelected(id, true); }
            else if (mode == "toggle")   { for (EntityId id : list) if (scene.isAlive(id)) scene.toggleSelected(id); }
            else if (mode == "subtract") { for (EntityId id : list) if (scene.isAlive(id)) scene.setSelected(id, false); }
            return {true, "Updated selection (" + std::to_string(scene.selectedCount()) + " selected)"};
        });

    bus.registerCommand(
        {"scene.clearSelection", "Clear all selected entities", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            scene.clearSelection();
            return {true, "Selection cleared"};
        });

    // -------------------------------------------------------------------------
    // Visibility, Enable, Rename, Delete (ALL Undo-integrated!)
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"scene.setVisible", "Toggle entity visibility (with Undo)",
         {{"entity", ArgType::EntityId, true}, {"visible", ArgType::Bool, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            const bool vis = *CommandBus::getArg<bool>(args, "visible");
            if (!scene.isAlive(id)) return {false, "Entity not alive"};
            scene.setVisibleWithUndo(id, vis);
            return {true, vis ? "Entity shown" : "Entity hidden", id};
        });

    bus.registerCommand(
        {"scene.setEnabled", "Toggle generator/light enable state (with Undo)",
         {{"entity", ArgType::EntityId, true}, {"enabled", ArgType::Bool, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            if (!scene.isAlive(id)) return {false, "Entity not alive"};
            scene.setEnabledWithUndo(id, en);
            return {true, en ? "Entity enabled" : "Entity disabled", id};
        });

    bus.registerCommand(
        {"scene.rename", "Rename an entity (with Undo)",
         {{"entity", ArgType::EntityId, true}, {"name", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            const std::string& name = *CommandBus::getArg<std::string>(args, "name");
            if (!scene.isAlive(id)) return {false, "Entity not alive"};
            scene.setNameWithUndo(id, name);
            return {true, "Renamed to " + name, id};
        });

    bus.registerCommand(
        {"scene.deleteSelected", "Delete all currently selected entities (with Undo)", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            auto sel = scene.selectedEntities();
            if (sel.empty()) return {false, "No entities selected"};
            const size_t n = sel.size();
            scene.deleteEntitiesWithUndo(sel, false);
            return {true, "Deleted " + std::to_string(n) + " entities"};
        });

    // -------------------------------------------------------------------------
    // Hierarchy, Grouping, Duplicate, Clipboard, Rescale, AutoPivot
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"scene.reparent", "Reparent entity while preserving world affine frame (rejects cycles)",
         {{"entity", ArgType::EntityId, true}, {"parent", ArgType::EntityId, false}, {"preserveWorld", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "entity");
            EntityId parent = EntityId::invalid();
            if (const auto* p = CommandBus::getArg<EntityId>(args, "parent")) parent = *p;
            const bool preserve = CommandBus::getArg<bool>(args, "preserveWorld") ? *CommandBus::getArg<bool>(args, "preserveWorld") : true;
            if (!scene.isAlive(id)) return {false, "Entity not alive"};
            if (!scene.reparentEntity(id, parent, preserve, true)) {
                return {false, "Reparent rejected (cycle or unchanged parent)"};
            }
            return {true, "Reparented entity", id};
        });

    bus.registerCommand(
        {"scene.group", "Wrap selected roots in a new Group preserving world frames (one Undo)",
         {{"name", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            std::string nm = "Group";
            if (const auto* s = CommandBus::getArg<std::string>(args, "name"); s && !s->empty()) nm = *s;
            const EntityId gid = scene.groupSelected(nm, true);
            if (!gid.isValid()) return {false, "No entities selected to group"};
            return {true, "Grouped selection", gid};
        });

    bus.registerCommand(
        {"scene.ungroup", "Ungroup selected Group entities preserving child world frames (one Undo)", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            const u32 cnt = scene.ungroupSelected(true);
            if (cnt == 0) return {false, "No Group selected"};
            return {true, "Ungrouped " + std::to_string(cnt) + " group(s)"};
        });

    bus.registerCommand(
        {"scene.duplicate", "Duplicate selected root hierarchies (one Undo)", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            const auto roots = scene.selectedRoots();
            if (roots.empty()) return {false, "No entities selected to duplicate"};
            const auto created = scene.duplicateEntities(roots, true);
            if (created.empty()) return {false, "Duplicate failed"};
            return {true, "Duplicated " + std::to_string(created.size()) + " root(s)", created[0]};
        });

    bus.registerCommand(
        {"scene.copy", "Copy selected root hierarchies into scene clipboard", {}},
        [&scene, clipboard](const CommandArgs&) -> CommandResult {
            if (!clipboard) return {false, "Clipboard unavailable"};
            if (!clipboard->copySelected(scene)) return {false, "Nothing selected to copy"};
            return {true, "Copied " + std::to_string(clipboard->count()) + " node(s)"};
        });

    bus.registerCommand(
        {"scene.paste", "Paste clipboard hierarchies into scene (one Undo)", {}},
        [&scene, clipboard](const CommandArgs&) -> CommandResult {
            if (!clipboard || clipboard->empty()) return {false, "Clipboard is empty"};
            const auto pasted = clipboard->paste(scene, true);
            if (pasted.empty()) return {false, "Paste produced no nodes"};
            return {true, "Pasted " + std::to_string(pasted.size()) + " root(s)", pasted[0]};
        });

    bus.registerCommand(
        {"scene.rescale", "Rescale selected roots about pivots (or whole scene about origin) by factor",
         {{"factor", ArgType::Double, true}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const f64 factor = readDouble(args, "factor", 1.0);
            if (factor <= 1e-6 || factor > 1e6) return {false, "Invalid rescale factor"};
            if (!scene.rescaleSelectedOrScene(factor, true)) return {false, "Nothing to rescale"};
            return {true, factor > 1.0 ? "Rescaled x10" : "Rescaled /10"};
        });

    bus.registerCommand(
        {"scene.autoPivot", "Auto-set local pivot to farthest bounds corner without moving geometry", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            if (!scene.autoPivotSelected(true)) return {false, "No selection for Auto Pivot"};
            return {true, "Auto Pivot updated"};
        });

    // -------------------------------------------------------------------------
    // Core Non-Spline Generators (Group / Instance / Symmetry / Cloner / Light) & Make Editable
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"scene.createGroup", "Create an empty Group node", {{"name", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityCreateDesc d{};
            d.name = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "Group";
            d.kind = EntityKind::Group;
            const EntityId id = scene.createEntityWithUndo(d, "Create Group");
            scene.selectSingle(id);
            return {true, "Created Group", id};
        });

    bus.registerCommand(
        {"scene.createInstance", "Create a zero-copy Instance referencing selected (or given) entity",
         {{"source", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId src = scene.selectedEntity();
            if (const auto* s = CommandBus::getArg<EntityId>(args, "source")) src = *s;
            if (!src.isValid() || !scene.isAlive(src)) return {false, "Select a source entity for Instance"};
            const u32 sSlot = scene.toDense(src);
            EntityCreateDesc d{};
            // Frame contract: new Instance inherits exact source name!
            d.name = scene.names()[sSlot];
            d.kind = EntityKind::Instance;
            const Mat4d srcPivotW = Mat4d::mulAffine(scene.worldTransforms()[sSlot], scene.localPivots()[sSlot]);
            d.local = Mat4d::mulAffine(Mat4d::translation({1.8, 0.0, 0.0}), srcPivotW);
            d.instanceParams.sourceGuid = scene.guids()[sSlot];
            const EntityId id = scene.createEntityWithUndo(d, "Create Instance");
            scene.selectSingle(id);
            return {true, "Created Instance", id};
        });

    bus.registerCommand(
        {"scene.createSymmetry", "Wrap selected roots under a Symmetry mirror generator",
         {{"axis", ArgType::UInt32, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 axis = CommandBus::getArg<u32>(args, "axis") ? std::min(*CommandBus::getArg<u32>(args, "axis"), 2u) : 0u;
            const auto roots = scene.selectedRoots();
            EntityCreateDesc d{};
            d.name = "Symmetry";
            d.kind = EntityKind::Symmetry;
            d.symmetryParams.axis = static_cast<u8>(axis);
            d.symmetryParams.keepOriginal = true;
            const EntityId symId = scene.createEntity(d);
            HistoryEntry hist{};
            hist.label = "Create Symmetry";
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(symId)});
            for (EntityId r : roots) {
                const u32 rs = scene.toDense(r);
                const Guid128 rGuid = scene.guids()[rs];
                const Guid128 oldP  = (scene.parentSlots()[rs] != kInvalidU32) ? scene.guids()[scene.parentSlots()[rs]] : Guid128{};
                const Mat4d bLoc = scene.localTransforms()[rs];
                if (scene.reparentEntity(r, symId, true, false)) {
                    hist.ops.push_back(HistoryReparentOp{rGuid, oldP, scene.guids()[scene.toDense(symId)], bLoc, scene.localTransforms()[scene.toDense(r)]});
                }
            }
            scene.commitHistory(std::move(hist));
            scene.selectSingle(symId);
            return {true, "Created Symmetry", symId};
        });

    bus.registerCommand(
        {"scene.createCloner", "Wrap selected roots under a Grid/Linear/Radial Cloner generator",
         {{"mode", ArgType::UInt32, false}, {"countX", ArgType::UInt32, false}, {"countZ", ArgType::UInt32, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            EntityCreateDesc d{};
            d.name = "Cloner";
            d.kind = EntityKind::Cloner;
            if (const auto* m = CommandBus::getArg<u32>(args, "mode")) d.clonerParams.mode = static_cast<ClonerMode>(std::min(*m, 2u));
            if (const auto* cx = CommandBus::getArg<u32>(args, "countX")) d.clonerParams.countX = std::clamp(*cx, 1u, 64u);
            if (const auto* cz = CommandBus::getArg<u32>(args, "countZ")) d.clonerParams.countZ = std::clamp(*cz, 1u, 64u);
            const EntityId clId = scene.createEntity(d);
            HistoryEntry hist{};
            hist.label = "Create Cloner";
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(clId)});
            for (EntityId r : roots) {
                const u32 rs = scene.toDense(r);
                const Guid128 rGuid = scene.guids()[rs];
                const Guid128 oldP  = (scene.parentSlots()[rs] != kInvalidU32) ? scene.guids()[scene.parentSlots()[rs]] : Guid128{};
                const Mat4d bLoc = scene.localTransforms()[rs];
                if (scene.reparentEntity(r, clId, true, false)) {
                    hist.ops.push_back(HistoryReparentOp{rGuid, oldP, scene.guids()[scene.toDense(clId)], bLoc, scene.localTransforms()[scene.toDense(r)]});
                }
            }
            scene.commitHistory(std::move(hist));
            scene.selectSingle(clId);
            return {true, "Created Cloner", clId};
        });

    bus.registerCommand(
        {"scene.createLight", "Create a Directional or Point scene Light",
         {{"point", ArgType::Bool, false}, {"intensity", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const bool isPoint = CommandBus::getArg<bool>(args, "point") ? *CommandBus::getArg<bool>(args, "point") : false;
            EntityCreateDesc d{};
            d.name = isPoint ? "PointLight" : "SunLight";
            d.kind = EntityKind::Light;
            d.local = isPoint ? Mat4d::translation({3.0, 5.0, 3.0})
                              : Mat4d::trs({0.0, 6.0, 0.0}, {0.0, -0.65, 0.85}, {1.0, 1.0, 1.0});
            d.lightParams.kind      = isPoint ? LightKind::Point : LightKind::Directional;
            d.lightParams.intensity = static_cast<f32>(std::clamp(readDouble(args, "intensity", isPoint ? 28.0 : 2.8), 0.0, 1000.0));
            const EntityId lid = scene.createEntityWithUndo(d, "Create Light");
            scene.selectSingle(lid);
            return {true, "Created " + d.name, lid};
        });

    bus.registerCommand(
        {"scene.makeEditable", "Bake selected Instance/Symmetry/Cloner generator into real entities (one Undo)",
         {{"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "No entity selected"};
            const auto baked = scene.bakeGeneratorToEntities(target, true);
            if (baked.empty()) return {false, "Selected entity is not an active generator"};
            return {true, "Baked " + std::to_string(baked.size()) + " entity(s)", baked[0]};
        });

    // -------------------------------------------------------------------------
    // Transforms & Unified History
    // -------------------------------------------------------------------------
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
                e.items.push_back({id, before, m, Mat4d::identity(), Mat4d::identity(), false, scene.guids()[slot]});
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
                e.items.push_back({id, Mat4d::identity(), Mat4d::identity(), before, p, true, scene.guids()[slot]});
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
        {"history.undo", "Undo last transaction in unified chronological history", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            const std::string lbl = scene.lastUndoLabel();
            if (!scene.undo()) return {false, "Nothing to undo"};
            return {true, lbl.empty() ? "Undo applied" : ("Undo: " + lbl)};
        });

    bus.registerCommand(
        {"history.redo", "Redo last undone transaction in unified chronological history", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            const std::string lbl = scene.lastRedoLabel();
            if (!scene.redo()) return {false, "Nothing to redo"};
            return {true, lbl.empty() ? "Redo applied" : ("Redo: " + lbl)};
        });

    // -------------------------------------------------------------------------
    // Materials (Undo-aware!)
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"material.assign", "Assign a material index to an entity or all selected entities (with Undo)",
         {{"materialId", ArgType::UInt32, true}, {"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 matId = *CommandBus::getArg<u32>(args, "materialId");
            if (matId >= scene.materials().size()) return {false, "Material ID out of range"};
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*eid)) return {false, "Entity not alive"};
                scene.setEntityMaterialWithUndo(std::span<const EntityId>(eid, 1), matId);
                return {true, "Assigned material", *eid};
            }
            auto sel = scene.selectedEntities();
            if (sel.empty()) return {false, "No entities selected"};
            scene.setEntityMaterialWithUndo(sel, matId);
            return {true, "Assigned material to " + std::to_string(sel.size()) + " entities"};
        });

    bus.registerCommand(
        {"material.update", "Update material record parameters (optional Undo)",
         {{"materialId", ArgType::UInt32, true}, {"material", ArgType::Material, true}, {"recordUndo", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 matId = *CommandBus::getArg<u32>(args, "materialId");
            const MaterialRecord& mat = *CommandBus::getArg<MaterialRecord>(args, "material");
            if (matId >= scene.materials().size()) return {false, "Material ID out of range"};
            const bool rec = CommandBus::getArg<bool>(args, "recordUndo") ? *CommandBus::getArg<bool>(args, "recordUndo") : false;
            if (rec) {
                const MaterialRecord before = scene.materials()[matId];
                scene.updateMaterialWithUndo(matId, before, mat);
            } else {
                scene.updateMaterial(matId, mat);
            }
            return {true, "Material updated"};
        });

    bus.registerCommand(
        {"material.create", "Create a new PBR material in the scene library (with Undo)",
         {{"name", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            MaterialRecord m{};
            const u32 idx = static_cast<u32>(scene.materials().size()) + 1u;
            m.name  = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : ("Mat " + std::to_string(idx));
            m.h     = static_cast<f64>((idx * 53u) % 360u);
            m.s     = 52.0;
            m.l     = 50.0;
            m.rough = 38.0;
            m.metal = 15.0;
            scene.addMaterialWithUndo(std::move(m));
            return {true, "Created material " + std::to_string(idx)};
        });

    // -------------------------------------------------------------------------
    // Interactive Splines, Parametric CAD Generators (Extrude/Lathe/Sweep/Boolean) & Timeline Animation
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"spline.create", "Create an editable cubic Bezier spline (circle/square/ngon/helix/latheProfile/arc/hole/patch)",
         {{"kind", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string kind = CommandBus::getArg<std::string>(args, "kind") ? *CommandBus::getArg<std::string>(args, "kind") : "circle";
            EntityCreateDesc d{};
            d.kind = EntityKind::Spline;
            if (kind == "square") {
                d.name = "SquareSpline";
                d.splineData.cage = spline_edit::makeSquareSpline(1.6, 1.6, 0.18, 2);
            } else if (kind == "ngon") {
                d.name = "NGonSpline";
                d.splineData.cage = spline_edit::makeNGonSpline(1.0, 6, 2);
            } else if (kind == "helix") {
                d.name = "HelixSpline";
                d.splineData.cage = spline_edit::makeHelixSpline(0.75, 2.2, 2.5, 8);
            } else if (kind == "latheProfile") {
                d.name = "LatheProfile";
                d.splineData.cage = spline_edit::makeLatheProfileSpline(0.75, 2.0);
            } else if (kind == "arc") {
                d.name = "ArcSpline";
                d.splineData.cage = spline_edit::makeArcSpline(1.0, 0.0, 180.0, 2);
            } else if (kind == "hole") {
                d.name = "HollowProfile";
                d.splineData.cage = spline_edit::makeSplineWithHole(1.1, 0.45, 2);
            } else if (kind == "patch") {
                d.name = "SplinePatch";
                d.splineData.cage = makeTestCurvedCubeCage(0.8f, 0.35f);
                d.splineData.isSurfacePatch = true;
                d.splineData.subdiv = 6;
            } else {
                d.name = "CircleSpline";
                d.splineData.cage = spline_edit::makeCircleSpline(0.9, 2);
            }
            d.localSphere = spline_edit::computeCageSphere(d.splineData.cage);
            d.colorRgba8  = packRgba8(102, 208, 248, 255);
            const EntityId id = scene.createEntityWithUndo(d, "Create " + d.name);
            scene.selectSingle(id);
            return {true, "Created " + d.name, id};
        });

    bus.registerCommand(
        {"cad.createExtrude", "Create a live parametric Extrude generator over selected spline(s) (or a default hollow profile)",
         {{"depth", ArgType::Double, false}, {"bevelSize", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            std::vector<EntityId> splineKids;
            for (EntityId r : roots) {
                if (scene.isAlive(r) && scene.kinds()[scene.toDense(r)] == EntityKind::Spline) splineKids.push_back(r);
            }

            EntityCreateDesc d{};
            d.name = "Extrude";
            d.kind = EntityKind::Extrude;
            d.extrudeParams.depth     = readDouble(args, "depth", 0.85);
            d.extrudeParams.bevelSize = readDouble(args, "bevelSize", 0.06);
            d.colorRgba8 = packRgba8(118, 198, 246, 255);
            const EntityId exId = scene.createEntity(d);

            HistoryEntry hist{};
            hist.label = "Create Extrude";
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(exId)});

            if (splineKids.empty()) {
                EntityCreateDesc sp{};
                sp.name = "Profile_Hollow";
                sp.kind = EntityKind::Spline;
                sp.parent = exId;
                sp.splineData.cage = spline_edit::makeSplineWithHole(1.0, 0.42, 2);
                sp.localSphere = spline_edit::computeCageSphere(sp.splineData.cage);
                const EntityId spId = scene.createEntity(sp);
                hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(spId)});
            } else {
                for (EntityId r : splineKids) {
                    const u32 rs = scene.toDense(r);
                    const Guid128 rGuid = scene.guids()[rs];
                    const Guid128 oldP  = (scene.parentSlots()[rs] != kInvalidU32) ? scene.guids()[scene.parentSlots()[rs]] : Guid128{};
                    const Mat4d bLoc = scene.localTransforms()[rs];
                    if (scene.reparentEntity(r, exId, true, false)) {
                        hist.ops.push_back(HistoryReparentOp{rGuid, oldP, scene.guids()[scene.toDense(exId)], bLoc, scene.localTransforms()[scene.toDense(r)]});
                    }
                }
            }
            scene.markCadDirty();
            scene.commitHistory(std::move(hist));
            scene.selectSingle(exId);
            return {true, "Created Extrude", exId};
        });

    bus.registerCommand(
        {"cad.createLathe", "Create a live parametric Lathe revolution generator over selected spline (or default vase profile)",
         {{"segments", ArgType::UInt32, false}, {"angleDeg", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            EntityId prof = EntityId::invalid();
            for (EntityId r : roots) {
                if (scene.isAlive(r) && scene.kinds()[scene.toDense(r)] == EntityKind::Spline) { prof = r; break; }
            }

            EntityCreateDesc d{};
            d.name = "Lathe";
            d.kind = EntityKind::Lathe;
            if (const auto* s = CommandBus::getArg<u32>(args, "segments")) d.latheParams.segments = std::clamp(*s, 3u, 128u);
            d.latheParams.angleDeg = std::clamp(readDouble(args, "angleDeg", 360.0), 1.0, 360.0);
            d.colorRgba8 = packRgba8(140, 212, 198, 255);
            const EntityId latId = scene.createEntity(d);

            HistoryEntry hist{};
            hist.label = "Create Lathe";
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(latId)});

            if (!prof.isValid()) {
                EntityCreateDesc sp{};
                sp.name = "Lathe_Profile";
                sp.kind = EntityKind::Spline;
                sp.parent = latId;
                sp.splineData.cage = spline_edit::makeLatheProfileSpline(0.75, 2.0);
                sp.localSphere = spline_edit::computeCageSphere(sp.splineData.cage);
                const EntityId spId = scene.createEntity(sp);
                hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(spId)});
            } else {
                const u32 rs = scene.toDense(prof);
                const Guid128 rGuid = scene.guids()[rs];
                const Guid128 oldP  = (scene.parentSlots()[rs] != kInvalidU32) ? scene.guids()[scene.parentSlots()[rs]] : Guid128{};
                const Mat4d bLoc = scene.localTransforms()[rs];
                if (scene.reparentEntity(prof, latId, true, false)) {
                    hist.ops.push_back(HistoryReparentOp{rGuid, oldP, scene.guids()[scene.toDense(latId)], bLoc, scene.localTransforms()[scene.toDense(prof)]});
                }
            }
            scene.markCadDirty();
            scene.commitHistory(std::move(hist));
            scene.selectSingle(latId);
            return {true, "Created Lathe", latId};
        });

    bus.registerCommand(
        {"cad.createSweep", "Create a live RMF Sweep generator over 2 selected splines (or circle + helix)",
         {{"twistDeg", ArgType::Double, false}, {"scaleEnd", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            std::vector<EntityId> splineKids;
            for (EntityId r : roots) {
                if (scene.isAlive(r) && scene.kinds()[scene.toDense(r)] == EntityKind::Spline) splineKids.push_back(r);
            }

            EntityCreateDesc d{};
            d.name = "Sweep";
            d.kind = EntityKind::Sweep;
            d.sweepParams.twistDeg = readDouble(args, "twistDeg", 0.0);
            d.sweepParams.scaleEnd = std::clamp(readDouble(args, "scaleEnd", 1.0), 0.05, 10.0);
            d.colorRgba8 = packRgba8(122, 186, 246, 255);
            const EntityId swId = scene.createEntity(d);

            HistoryEntry hist{};
            hist.label = "Create Sweep";
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(swId)});

            if (splineKids.size() < 2) {
                EntityCreateDesc p1{};
                p1.name = "Sweep_Profile";
                p1.kind = EntityKind::Spline;
                p1.parent = swId;
                p1.splineData.cage = spline_edit::makeCircleSpline(0.18, 2);
                p1.localSphere = spline_edit::computeCageSphere(p1.splineData.cage);
                const EntityId id1 = scene.createEntity(p1);
                hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(id1)});

                EntityCreateDesc p2{};
                p2.name = "Sweep_Path";
                p2.kind = EntityKind::Spline;
                p2.parent = swId;
                p2.splineData.cage = spline_edit::makeHelixSpline(0.75, 2.4, 2.0, 8);
                p2.localSphere = spline_edit::computeCageSphere(p2.splineData.cage);
                const EntityId id2 = scene.createEntity(p2);
                hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(id2)});
            } else {
                for (size_t i = 0; i < 2; ++i) {
                    const EntityId r = splineKids[i];
                    const u32 rs = scene.toDense(r);
                    const Guid128 rGuid = scene.guids()[rs];
                    const Guid128 oldP  = (scene.parentSlots()[rs] != kInvalidU32) ? scene.guids()[scene.parentSlots()[rs]] : Guid128{};
                    const Mat4d bLoc = scene.localTransforms()[rs];
                    if (scene.reparentEntity(r, swId, true, false)) {
                        hist.ops.push_back(HistoryReparentOp{rGuid, oldP, scene.guids()[scene.toDense(swId)], bLoc, scene.localTransforms()[scene.toDense(r)]});
                    }
                }
            }
            scene.markCadDirty();
            scene.commitHistory(std::move(hist));
            scene.selectSingle(swId);
            return {true, "Created Sweep", swId};
        });

    bus.registerCommand(
        {"cad.createBoolean", "Wrap selected 2 solid meshes under a live CSG Boolean generator (0=Union, 1=Subtract, 2=Intersect)",
         {{"op", ArgType::UInt32, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            std::vector<EntityId> solids;
            for (EntityId r : roots) {
                if (!scene.isAlive(r)) continue;
                const u32 s = scene.toDense(r);
                if (scene.meshIndices()[s] != kInvalidU32) solids.push_back(r);
            }
            if (solids.size() < 2) return {false, "Select 2 solid meshes for Boolean"};

            const u32 opVal = CommandBus::getArg<u32>(args, "op") ? std::min(*CommandBus::getArg<u32>(args, "op"), 2u) : 1u;
            EntityCreateDesc d{};
            d.name = std::string("Boolean_") + cad::booleanOpLabel(static_cast<cad::BooleanOp>(opVal));
            d.kind = EntityKind::Boolean;
            d.booleanParams.op = static_cast<cad::BooleanOp>(opVal);
            d.local = scene.worldTransforms()[scene.toDense(solids[0])];
            d.colorRgba8 = scene.colors()[scene.toDense(solids[0])];
            const EntityId boolId = scene.createEntity(d);

            HistoryEntry hist{};
            hist.label = "Create Boolean";
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(boolId)});

            for (size_t i = 0; i < 2; ++i) {
                const EntityId r = solids[i];
                const u32 rs = scene.toDense(r);
                const Guid128 rGuid = scene.guids()[rs];
                const Guid128 oldP  = (scene.parentSlots()[rs] != kInvalidU32) ? scene.guids()[scene.parentSlots()[rs]] : Guid128{};
                const Mat4d bLoc = scene.localTransforms()[rs];
                if (scene.reparentEntity(r, boolId, true, false)) {
                    hist.ops.push_back(HistoryReparentOp{rGuid, oldP, scene.guids()[scene.toDense(boolId)], bLoc, scene.localTransforms()[scene.toDense(r)]});
                }
            }
            scene.markCadDirty();
            scene.commitHistory(std::move(hist));
            scene.selectSingle(boolId);
            return {true, "Created " + d.name, boolId};
        });

    bus.registerCommand(
        {"anim.setKey", "Set PSR (+ Light/Extrude) keyframes for selected entity at current or specified frame (1 Undo)",
         {{"frame", ArgType::Double, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Select an entity to keyframe"};
            const f64 frame = readDouble(args, "frame", scene.animation().timeline().currentFrame);
            if (!scene.animation().setEntityPsrKeysWithUndo(scene, target, frame)) return {false, "Failed to set keyframe"};
            return {true, "Keyframed @" + std::to_string(static_cast<int>(std::lround(frame))), target};
        });

    bus.registerCommand(
        {"anim.deleteKey", "Delete keyframes of selected entity at current or specified frame (1 Undo)",
         {{"frame", ArgType::Double, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "No entity selected"};
            const f64 frame = readDouble(args, "frame", scene.animation().timeline().currentFrame);
            if (!scene.animation().deleteEntityKeysAtFrameWithUndo(scene, target, frame)) return {false, "No keyframe at frame"};
            return {true, "Deleted keyframe", target};
        });

    bus.registerCommand(
        {"anim.setFrame", "Seek timeline playhead and evaluate all animated channels into scene",
         {{"frame", ArgType::Double, true}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            auto& tl = scene.animation().timeline();
            const f64 f = std::clamp(readDouble(args, "frame", tl.currentFrame), tl.startFrame, tl.endFrame);
            tl.currentFrame = f;
            scene.animation().evaluateIntoScene(scene, f);
            return {true, "Frame " + std::to_string(static_cast<int>(std::lround(f)))};
        });

    bus.registerCommand(
        {"anim.togglePlay", "Toggle 60fps timeline playback", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            auto& tl = scene.animation().timeline();
            tl.playing = !tl.playing;
            return {true, tl.playing ? "Playing" : "Paused"};
        });

    bus.registerCommand(
        {"anim.toggleLoop", "Toggle timeline loop playback", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            auto& tl = scene.animation().timeline();
            tl.loop = !tl.loop;
            return {true, tl.loop ? "Loop ON" : "Loop OFF"};
        });

    // -------------------------------------------------------------------------
    // Native Diagnostics (frameAI-style introspection)
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"diagnostics.scene", "Report scene counts, selection, history depth, lights, generators, animation, and Floating Origin", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::vector<GpuSceneLight> lights;
            scene.collectGpuLights(lights);
            std::ostringstream oss;
            oss << "{\"entities\":" << scene.count()
                << ",\"selected\":" << scene.selectedCount()
                << ",\"materials\":" << scene.materials().size()
                << ",\"assets\":" << scene.textureAssets().size()
                << ",\"lights\":" << lights.size()
                << ",\"hasGenerators\":" << (scene.hasActiveGenerators() ? "true" : "false")
                << ",\"hasCadGenerators\":" << (scene.hasCadGenerators() ? "true" : "false")
                << ",\"animTracks\":" << scene.animation().tracks().size()
                << ",\"currentFrame\":" << scene.animation().timeline().currentFrame
                << ",\"undoDepth\":" << scene.undoDepth()
                << ",\"redoDepth\":" << scene.redoDepth()
                << ",\"historyBytes\":" << scene.historyBytes()
                << ",\"gpuOrigin\":[" << scene.gpuOrigin().x << "," << scene.gpuOrigin().y << "," << scene.gpuOrigin().z << "]}";
            return {true, oss.str()};
        });
}

} // namespace frame::editor
