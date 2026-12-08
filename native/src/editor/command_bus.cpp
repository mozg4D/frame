#include "editor/command_bus.hpp"

#include "geometry/frame_parametric.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/spline_edit.hpp"
#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <sstream>

namespace frame::editor {

namespace {

std::string commandJsonString(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    result.reserve(text.size() + 2);
    for (const unsigned char c : text) {
        if (c == '"' || c == '\\') {
            result.push_back('\\');
            result.push_back(static_cast<char>(c));
        } else if (c < 0x20) {
            result += "\\u00";
            result.push_back(hex[c >> 4]);
            result.push_back(hex[c & 15]);
        } else result.push_back(static_cast<char>(c));
    }
    result.push_back('"');
    return result;
}

// Match index.html splineCreationFrame() / splineCreationPivot() for Native ViewKind:
// 0=Perspective (XZ + compensating pivot), 1=Top (XZ), 2=Front (YZ), 3=Right (XY).
void splineCreationFrameAndPivot(u32 viewKindRaw, Mat4d& outLocal, Mat4d& outPivot) {
    outLocal = Mat4d::identity();
    outPivot = Mat4d::identity();
    if (viewKindRaw == 2u) {
        // Front (+X view, YZ plane): col0=(0,0,-1), col1=(0,1,0), col2=(1,0,0)
        outLocal.m[0] = 0.0; outLocal.m[2] = -1.0;
        outLocal.m[8] = 1.0; outLocal.m[10] = 0.0;
    } else if (viewKindRaw != 3u) {
        // Perspective (0) & Top (1) -> XZ plane: col0=(1,0,0), col1=(0,0,1), col2=(0,-1,0)
        outLocal.m[5] = 0.0; outLocal.m[6]  = 1.0;
        outLocal.m[9] = -1.0; outLocal.m[10] = 0.0;
        if (viewKindRaw == 0u) {
            outPivot = Mat4d::inverseAffine(outLocal);
        }
    }
}

// Admission-time formula validation is pure: it never changes the scene, widget
// values, fields or history. Keep its grammar aligned with SceneStore's scalar
// evaluator. Only after every expression and target passes does the existing
// native evaluator apply the plan and create its usual single history entry.
class ProgramFormulaPreflight {
public:
    ProgramFormulaPreflight(std::string_view source,
                            const std::unordered_map<std::string, f64>& variables)
        : source_(source), variables_(variables) {}

    bool evaluate(f64& value) {
        value = expression(0);
        whitespace();
        return valid_ && at_ == source_.size() && std::isfinite(value);
    }

private:
    std::string_view source_;
    const std::unordered_map<std::string, f64>& variables_;
    size_t at_ = 0;
    bool valid_ = true;

    bool enter(unsigned depth) {
        if (depth > 64) valid_ = false;
        return valid_;
    }
    void whitespace() {
        while (at_ < source_.size() && std::isspace(static_cast<unsigned char>(source_[at_]))) ++at_;
    }
    bool take(char c) {
        whitespace();
        if (at_ == source_.size() || source_[at_] != c) return false;
        ++at_;
        return true;
    }
    f64 finite(f64 value) {
        if (!std::isfinite(value)) valid_ = false;
        return value;
    }
    f64 expression(unsigned depth) {
        // Match the native evaluator's expression nesting limit exactly.
        if (depth > 32) { valid_ = false; return 0; }
        if (!enter(depth)) return 0;
        f64 value = term(depth + 1);
        while (valid_) {
            if (take('+')) value = finite(value + term(depth + 1));
            else if (take('-')) value = finite(value - term(depth + 1));
            else break;
        }
        return value;
    }
    f64 term(unsigned depth) {
        if (!enter(depth)) return 0;
        f64 value = power(depth + 1);
        while (valid_) {
            if (take('*')) value = finite(value * power(depth + 1));
            else if (take('/')) {
                const f64 divisor = power(depth + 1);
                if (!valid_ || std::abs(divisor) < 1e-15) { valid_ = false; return 0; }
                value = finite(value / divisor);
            } else break;
        }
        return value;
    }
    f64 power(unsigned depth) {
        if (!enter(depth)) return 0;
        f64 value = unary(depth + 1);
        if (valid_ && take('^')) value = finite(std::pow(value, power(depth + 1)));
        return value;
    }
    f64 unary(unsigned depth) {
        if (!enter(depth)) return 0;
        if (take('+')) return unary(depth + 1);
        if (take('-')) return -unary(depth + 1);
        return primary(depth + 1);
    }
    f64 primary(unsigned depth) {
        if (!enter(depth)) return 0;
        whitespace();
        if (at_ == source_.size()) { valid_ = false; return 0; }
        if (take('(')) {
            const f64 value = expression(depth + 1);
            if (!take(')')) valid_ = false;
            return value;
        }
        const auto digit = [](char c) { return c >= '0' && c <= '9'; };
        if (digit(source_[at_]) || source_[at_] == '.') {
            const size_t start = at_;
            bool hasDigit = false;
            while (at_ < source_.size() && digit(source_[at_])) { hasDigit = true; ++at_; }
            if (at_ < source_.size() && source_[at_] == '.') {
                ++at_;
                while (at_ < source_.size() && digit(source_[at_])) { hasDigit = true; ++at_; }
            }
            if (!hasDigit) { valid_ = false; return 0; }
            if (at_ < source_.size() && (source_[at_] == 'e' || source_[at_] == 'E')) {
                ++at_;
                if (at_ < source_.size() && (source_[at_] == '+' || source_[at_] == '-')) ++at_;
                const size_t exponent = at_;
                while (at_ < source_.size() && digit(source_[at_])) ++at_;
                if (at_ == exponent) { valid_ = false; return 0; }
            }
            f64 value = 0;
            const auto result = std::from_chars(source_.data() + start, source_.data() + at_, value);
            if (result.ec != std::errc{} || result.ptr != source_.data() + at_) valid_ = false;
            return finite(value);
        }
        if (std::isalpha(static_cast<unsigned char>(source_[at_])) || source_[at_] == '_') {
            const size_t start = at_;
            while (at_ < source_.size() &&
                   (std::isalnum(static_cast<unsigned char>(source_[at_])) || source_[at_] == '_' || source_[at_] == '.')) ++at_;
            const std::string name(source_.substr(start, at_ - start));
            if (!take('(')) {
                const auto found = variables_.find(name);
                if (found != variables_.end()) return finite(found->second);
                valid_ = false;
                return 0;
            }
            std::vector<f64> args;
            if (!take(')')) {
                do {
                    args.push_back(expression(depth + 1));
                    if (!valid_ || args.size() > 3) { valid_ = false; return 0; }
                } while (take(','));
                if (!take(')')) { valid_ = false; return 0; }
            }
            if (args.size() == 1) {
                if (name == "sin") return finite(std::sin(args[0]));
                if (name == "cos") return finite(std::cos(args[0]));
                if (name == "tan") return finite(std::tan(args[0]));
                if (name == "abs") return std::abs(args[0]);
                if (name == "sqrt" && args[0] >= 0) return std::sqrt(args[0]);
                if (name == "floor") return std::floor(args[0]);
                if (name == "ceil") return std::ceil(args[0]);
            } else if (args.size() == 2) {
                if (name == "min") return std::min(args[0], args[1]);
                if (name == "max") return std::max(args[0], args[1]);
            } else if (args.size() == 3) {
                if (name == "clamp") return std::clamp(args[0], std::min(args[1], args[2]), std::max(args[1], args[2]));
                if (name == "lerp") return finite(args[0] + (args[1] - args[0]) * args[2]);
            }
        }
        valid_ = false;
        return 0;
    }
};

EntityId programTargetEntity(const SceneStore& scene, const std::string& token) {
    if (token.empty()) return scene.selectedEntity();
    if (const auto guid = Guid128::fromHex(token)) return scene.findByGuid(*guid);
    for (u32 slot = 0; slot < scene.count(); ++slot)
        if (scene.names()[slot] == token) return scene.entityIds()[slot];
    return EntityId::invalid();
}

bool validateProgramProperty(const SceneStore& scene, const std::string& target,
                             const std::string& property, f64 value) {
    if (!std::isfinite(value)) return false;
    const EntityId entity = programTargetEntity(scene, target);
    const bool alive = entity.isValid() && scene.isAlive(entity);
    if (property.starts_with("field."))
        return property.size() > 6 && property.size() <= 134 && (target.empty() || alive);
    if (target.starts_with("material:") || property.starts_with("mat.")) {
        const std::string key = target.starts_with("material:") ? target.substr(9) : target;
        u32 index = kInvalidU32;
        for (u32 i = 0; i < scene.materials().size(); ++i)
            if (scene.materials()[i].name == key) { index = i; break; }
        if (index == kInvalidU32 && !key.empty()) {
            u32 parsed = 0;
            const auto result = std::from_chars(key.data(), key.data() + key.size(), parsed);
            if (result.ec == std::errc{} && result.ptr == key.data() + key.size()) index = parsed;
        }
        if (index == kInvalidU32 && target.empty() && alive) index = scene.materialIds()[scene.toDense(entity)];
        const std::string sub = property.starts_with("mat.") ? property.substr(4) : property;
        return index < scene.materials().size() && !scene.isDefaultMaterial(index) &&
               (sub == "h" || sub == "s" || sub == "l" || sub == "rough" || sub == "metal" || sub == "opac");
    }
    if (!alive) return false;
    if (property == "visible" || property == "enabled" ||
        property == "pos.x" || property == "pos.y" || property == "pos.z" ||
        property == "rot.x" || property == "rot.y" || property == "rot.z" ||
        property == "scl.x" || property == "scl.y" || property == "scl.z") return true;
    if (property == "physics.enabled" || property == "physics.gravityY") return scene.physicsTag(entity) != nullptr;
    if (property.starts_with("morph.")) {
        const auto* tag = scene.morphTag(entity);
        const std::string_view suffix(property.data() + 6, property.size() - 6);
        u32 index = 0;
        const auto result = std::from_chars(suffix.data(), suffix.data() + suffix.size(), index);
        return tag && result.ec == std::errc{} && result.ptr == suffix.data() + suffix.size() && index < tag->poses.size();
    }
    if (property == "extrude.depth" || property == "extrude.bevel") return scene.extrudeParams(entity) != nullptr;
    if (property == "plant.growth" || property == "plant.day" || property == "plant.density") return scene.plantParams(entity) != nullptr;
    if (property == "camera.fov") return scene.cameraParams(entity) != nullptr;
    if (property == "light.intensity" || property == "light.radius")
        return scene.lightParams(entity) && value <= std::numeric_limits<f32>::max();
    if (property == "lathe.angle") return scene.latheParams(entity) != nullptr;
    if (property == "sweep.twist") return scene.sweepParams(entity) != nullptr;
    if (property == "cloner.radius" || property == "cloner.countX" || property == "cloner.countZ")
        return scene.clonerParams(entity) &&
               (property == "cloner.radius" || (value >= static_cast<f64>(std::numeric_limits<i64>::min()) &&
                                                value < static_cast<f64>(std::numeric_limits<i64>::max())));
    return false;
}

bool preflightSceneControlProgram(const SceneStore& scene, const SceneControlProgram& plan, std::string& error) {
    std::unordered_map<std::string, f64> variables{{"pi", kPiD}, {"frame", scene.animation().timeline().currentFrame}};
    for (const auto& field : scene.fields().list()) {
        if (field.kind == "number") variables[field.name] = field.numVal;
        else if (field.kind == "bool") variables[field.name] = field.boolVal ? 1.0 : 0.0;
    }
    const auto prepare = [&](const std::string& target, const std::string& property,
                             const std::string& expression, f64 fallback) -> bool {
        f64 value = fallback;
        if (!expression.empty() && !ProgramFormulaPreflight(expression, variables).evaluate(value)) {
            error = "Invalid Scene Control expression: " + expression;
            return false;
        }
        if (!validateProgramProperty(scene, target, property, value)) {
            error = "Unavailable Scene Control binding: " + target + " " + property;
            return false;
        }
        return true;
    };
    for (const auto& widget : plan.widgets) {
        const f64 value = widget.kind == "toggle" ? (widget.boolVal ? 1.0 : 0.0) : widget.value;
        if (!std::isfinite(value) || !std::isfinite(widget.minVal) || !std::isfinite(widget.maxVal) ||
            widget.minVal > widget.maxVal) {
            error = "Invalid Scene Control widget bounds/value";
            return false;
        }
        if (!widget.id.empty()) variables[widget.id] = value;
        if (widget.kind != "button" && !widget.propertyPath.empty() &&
            !prepare(widget.targetEntity, widget.propertyPath, widget.formula, value)) return false;
    }
    for (const auto& formula : plan.formulas)
        if (formula.expression.empty() || !prepare(formula.targetEntity, formula.propertyPath, formula.expression, 0)) {
            if (error.empty()) error = "Empty Scene Control expression";
            return false;
        }
    return true;
}

} // namespace

std::vector<Guid128> captureSelectionGuids(const SceneStore& scene) {
    const auto selected = scene.selectedEntities();
    const EntityId primary = scene.selectedEntity();
    std::vector<Guid128> guids;
    guids.reserve(selected.size());
    for (EntityId id : selected) {
        if (id != primary) guids.push_back(scene.guids()[scene.toDense(id)]);
    }
    if (std::find(selected.begin(), selected.end(), primary) != selected.end()) {
        guids.push_back(scene.guids()[scene.toDense(primary)]);
    }
    return guids;
}

void commitCreationWithSelection(SceneStore& scene,
                                 HistoryEntry&& history,
                                 EntityId created,
                                 std::vector<Guid128> beforeSelection) {
    const Guid128 createdGuid = scene.guids()[scene.toDense(created)];
    HistoryCustomOp selection{};
    selection.approxBytes = static_cast<u64>(beforeSelection.capacity() + 1) * sizeof(Guid128);
    selection.undoFn = [&scene, beforeSelection = std::move(beforeSelection)]() {
        std::vector<EntityId> selected;
        selected.reserve(beforeSelection.size());
        for (const Guid128& guid : beforeSelection) {
            const EntityId id = scene.findByGuid(guid);
            if (id.isValid()) selected.push_back(id);
        }
        scene.setSelection(selected);
    };
    selection.redoFn = [&scene, createdGuid]() {
        scene.selectSingle(scene.findByGuid(createdGuid));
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
    auto beforeSelection = captureSelectionGuids(scene);
    const EntityId id = scene.createEntity(desc);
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
                const Mat4d* matrices[] = {&item.beforeLocal, &item.afterLocal, &item.beforePivot, &item.afterPivot};
                for (const Mat4d* matrix : matrices) for (f64 e : matrix->m) {
                    if (!std::isfinite(e)) {
                        outError = "Non-finite TransformDelta for parameter '" + p.name + "'";
                        return false;
                    }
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

CommandResult CommandBus::dispatch(std::string_view name, const CommandArgs& args) {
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
        res = it->second.handler(normalized ? *normalized : args);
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

    // -------------------------------------------------------------------------
    // Selection
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"scene.select", "Select entities by ids with Web-canonical mode (object|vertex|edge|polygon) and optional components",
         {{"ids", ArgType::EntityList, true}, {"mode", ArgType::String, false}, {"components", ArgType::Any, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            std::string mode = "object";
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) mode = *m;
            if (mode != "object" && mode != "vertex" && mode != "edge" && mode != "polygon") {
                return {false, "Invalid selection mode: " + mode + " (expected object|vertex|edge|polygon)"};
            }
            scene.setSelection(list);
            return {true, "Updated selection (" + std::to_string(scene.selectedCount()) + " selected, mode=" + mode + ")",
                    !list.empty() ? list[0] : EntityId::invalid()};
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
            scene.deleteEntitiesWithUndo(sel, true);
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
        {"scene.group", "Wrap specified entity ids in a new Group preserving world frames (one Undo)",
         {{"ids", ArgType::EntityList, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "No entities provided to group"};
            for (EntityId id : ids) if (!scene.isAlive(id)) return {false, "Entity not alive"};
            scene.setSelection(ids);
            const EntityId gid = scene.groupSelected("Group", true);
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
        {"scene.duplicate", "Duplicate specified entity hierarchies (one Undo)",
         {{"ids", ArgType::EntityList, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "No entities provided to duplicate"};
            for (EntityId id : ids) if (!scene.isAlive(id)) return {false, "Entity not alive"};
            const auto created = scene.duplicateEntities(ids, true);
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
        {"scene.autoPivot", "Auto-set local pivot to farthest bounds corner from camera without moving geometry",
         {{"eye", ArgType::Vec3d, false}}},
        [&scene, meshes, getActiveCam = viewport.getActive](const CommandArgs& args) -> CommandResult {
            Vec3d eyeW{};
            bool hasEye = false;
            if (const auto* e = CommandBus::getArg<Vec3d>(args, "eye")) {
                eyeW = *e;
                hasEye = true;
            } else if (getActiveCam) {
                ViewportCamera cam;
                u32 vw = 0, vh = 0;
                if (getActiveCam(cam, vw, vh)) {
                    eyeW = cam.positionWorld();
                    hasEye = true;
                }
            }
            const std::span<const CanonicalMesh> meshSpan =
                meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            if (!scene.autoPivotSelected(true, hasEye ? &eyeW : nullptr, meshSpan)) {
                return {false, "No selection for Auto Pivot"};
            }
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
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Group");
            return {true, "Created Group", id};
        });

    bus.registerCommand(
        {"scene.createInstance", "Create a zero-copy Instance referencing selected (or given) entity",
         {{"source", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId src = scene.selectedEntity();
            if (const auto* s = CommandBus::getArg<EntityId>(args, "source")) src = *s;
            EntityCreateDesc d{};
            d.kind = EntityKind::Instance;
            if (src.isValid() && scene.isAlive(src)) {
                const u32 sSlot = scene.toDense(src);
                // Frame contract: new Instance inherits exact source name (including empty) and source pivot world pose!
                d.name = scene.names()[sSlot];
                const Mat4d srcPivotW = Mat4d::mulAffine(scene.worldTransforms()[sSlot], scene.localPivots()[sSlot]);
                d.local = srcPivotW;
                d.instanceParams.sourceGuid = scene.guids()[sSlot];
            } else {
                // Canonical HTML contract: unbound Instance retains default name "Instance".
                d.name = "Instance";
            }
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Instance");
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
            d.symmetryParams.axisX = (axis == 0u);
            d.symmetryParams.axisY = (axis == 1u);
            d.symmetryParams.axisZ = (axis == 2u);
            d.symmetryParams.keepOriginal = true;
            auto beforeSelection = captureSelectionGuids(scene);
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
            commitCreationWithSelection(scene, std::move(hist), symId, std::move(beforeSelection));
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
            d.clonerParams.radialOrObjectCount = 5u;
            if (const auto* m = CommandBus::getArg<u32>(args, "mode")) d.clonerParams.mode = static_cast<ClonerMode>(std::min(*m, 3u));
            if (const auto* cx = CommandBus::getArg<u32>(args, "countX")) {
                d.clonerParams.countX = std::clamp(*cx, 1u, 64u);
                if (d.clonerParams.mode == ClonerMode::Radial || d.clonerParams.mode == ClonerMode::Surface) {
                    d.clonerParams.radialOrObjectCount = d.clonerParams.countX;
                }
            }
            if (const auto* cz = CommandBus::getArg<u32>(args, "countZ")) d.clonerParams.countZ = std::clamp(*cz, 1u, 64u);
            auto beforeSelection = captureSelectionGuids(scene);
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
            commitCreationWithSelection(scene, std::move(hist), clId, std::move(beforeSelection));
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
            if (isPoint) {
                d.local = Mat4d::translation({3.0, 5.0, 3.0});
            } else {
                // Canonical Frame HTML infinitePlacement(): origin strictly (0, 0, 0), emits along local +X!
                u32 dirCount = 0u;
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.kinds()[i] == EntityKind::Light) {
                        const auto* lp = scene.lightParams(scene.entityIds()[i]);
                        if (!lp || lp->kind == LightKind::Directional) ++dirCount;
                    }
                }
                const Vec3d emitDir = normalize((dirCount & 1u) ? Vec3d{-0.7, -0.5, 0.4} : Vec3d{0.4, -0.65, -1.0});
                const Vec3d axZ     = normalize(cross(emitDir, Vec3d{0.0, 1.0, 0.0}));
                const Vec3d axY     = cross(axZ, emitDir);
                Mat4d sunMat        = Mat4d::identity();
                sunMat.m[0] = emitDir.x; sunMat.m[1] = emitDir.y; sunMat.m[2]  = emitDir.z;
                sunMat.m[4] = axY.x;     sunMat.m[5] = axY.y;     sunMat.m[6]  = axY.z;
                sunMat.m[8] = axZ.x;     sunMat.m[9] = axZ.y;     sunMat.m[10] = axZ.z;
                d.local = sunMat;
            }
            d.lightParams.kind      = isPoint ? LightKind::Point : LightKind::Directional;
            d.lightParams.intensity = static_cast<f32>(std::clamp(readDouble(args, "intensity", isPoint ? 28.0 : 1.0), 0.0, 1000.0));
            d.lightParams.radius    = isPoint ? 0.45f : 30.0f;
            const EntityId lid = createSelectedEntityWithUndo(scene, d, "Create Light");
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

    // -------------------------------------------------------------------------
    // Materials (Undo-aware!)
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"material.assign", "Assign a material to an entity (or face mask) with Undo",
         {{"id", ArgType::EntityId, true}, {"material", ArgType::String, true},
          {"selection", ArgType::Bool, false}, {"faces", ArgType::Any, false}}},
        [&scene, resolveMaterialRef](const CommandArgs& args) -> CommandResult {
            const EntityId eid = *CommandBus::getArg<EntityId>(args, "id");
            if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Entity not alive"};
            u32 matId = 0;
            if (!resolveMaterialRef(*CommandBus::getArg<std::string>(args, "material"), matId)) {
                return {false, "Material not found"};
            }
            scene.setEntityMaterialWithUndo(std::span<const EntityId>(&eid, 1), matId);
            return {true, "Assigned material", eid};
        });

    bus.registerCommand(
        {"material.update", "Update material record parameters (optional Undo)",
         {{"materialId", ArgType::UInt32, true}, {"material", ArgType::Material, true}, {"recordUndo", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 matId = *CommandBus::getArg<u32>(args, "materialId");
            MaterialRecord mat = *CommandBus::getArg<MaterialRecord>(args, "material");
            if (matId >= scene.materials().size()) return {false, "Material ID out of range"};
            if (scene.isDefaultMaterial(matId)) return {false, "Default material is immutable"};
            const MaterialRecord before = scene.materials()[matId];
            // Updating parameters over JSON omits UID/name/map bindings; preserve them intact.
            if (!mat.uid.isValid()) {
                mat.uid = before.uid;
                if (mat.name.empty()) mat.name = before.name;
                bool anyMapProvided = false;
                for (u32 k = 0; k < kMapSlotCount; ++k) {
                    if (mat.mapAssets[k] != kInvalidU32 || mat.mapGuids[k].isValid()) { anyMapProvided = true; break; }
                }
                if (!anyMapProvided) {
                    mat.mapAssets = before.mapAssets;
                    mat.mapGuids  = before.mapGuids;
                }
            }
            const bool rec = CommandBus::getArg<bool>(args, "recordUndo") ? *CommandBus::getArg<bool>(args, "recordUndo") : false;
            if (rec) {
                scene.updateMaterialWithUndo(matId, before, mat);
            } else {
                scene.updateMaterial(matId, mat);
            }
            return {true, "Material updated"};
        });

    bus.registerCommand(
        {"material.autoSplitEdit", "Edit a material for target entities using SceneStore auto-split / auto-rejoin transactions",
         {{"materialId", ArgType::UInt32, true}, {"targets", ArgType::EntityList, true}, {"material", ArgType::Material, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 matId = *CommandBus::getArg<u32>(args, "materialId");
            const auto& targets = *CommandBus::getArg<std::vector<EntityId>>(args, "targets");
            const MaterialRecord incoming = *CommandBus::getArg<MaterialRecord>(args, "material");
            if (matId >= scene.materials().size()) return {false, "Material ID out of range"};
            if (targets.empty()) return {false, "Target entities list must not be empty"};
            for (EntityId eid : targets) {
                if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Target entity not alive"};
            }
            auto applyIncoming = [](MaterialRecord& dst, const MaterialRecord& src) {
                const Guid128 keepUid = dst.uid;
                const std::string keepName = dst.name;
                const auto keepMapAssets = dst.mapAssets;
                const auto keepMapGuids  = dst.mapGuids;
                dst = src;
                if (!dst.uid.isValid()) {
                    dst.uid = keepUid;
                    if (dst.name.empty()) dst.name = keepName;
                    bool anyMap = false;
                    for (u32 k = 0; k < kMapSlotCount; ++k) {
                        if (dst.mapAssets[k] != kInvalidU32 || dst.mapGuids[k].isValid()) { anyMap = true; break; }
                    }
                    if (!anyMap) {
                        dst.mapAssets = keepMapAssets;
                        dst.mapGuids  = keepMapGuids;
                    }
                }
            };
            std::vector<std::pair<EntityId, u32>> beforeAssigns;
            const u32 tempId = scene.beginAutoSplitMaterialEdit(matId, targets, beforeAssigns);
            u32 finalId = matId;
            bool didSplit = false;
            bool didRejoin = false;
            if (tempId != kInvalidU32) {
                MaterialRecord edited = scene.materials()[tempId];
                applyIncoming(edited, incoming);
                scene.updateMaterial(tempId, edited);
                finalId = scene.commitAutoSplitMaterialEdit(tempId, matId, beforeAssigns);
                didSplit = (finalId == tempId);
                didRejoin = (finalId != tempId);
            } else {
                if (scene.isDefaultMaterial(matId)) {
                    return {false, "Default material requires target entities assigned to it"};
                }
                const MaterialRecord before = scene.materials()[matId];
                MaterialRecord edited = before;
                applyIncoming(edited, incoming);
                scene.updateMaterialWithUndo(matId, before, edited);
                finalId = scene.deduplicateMaterialIfIdenticalWithUndo(matId);
                didRejoin = (finalId != matId);
            }
            const std::string uidStr = (finalId < scene.materials().size())
                ? scene.materials()[finalId].uid.toHex() : std::string{};
            return {true, "{\"materialId\":" + std::to_string(finalId) +
                          ",\"uid\":" + commandJsonString(uidStr) +
                          ",\"split\":" + (didSplit ? "true" : "false") +
                          ",\"rejoined\":" + (didRejoin ? "true" : "false") + "}"};
        });

    bus.registerCommand(
        {"material.cleanup", "Cleanup unused materials and deduplicate identical materials with 1 Undo",
         {}},
        [&scene, meshes](const CommandArgs&) -> CommandResult {
            std::span<CanonicalMesh> meshSpan = meshes ? std::span<CanonicalMesh>(*meshes) : std::span<CanonicalMesh>{};
            const u32 removed = scene.cleanupAndDeduplicateMaterialsWithUndo(meshSpan);
            return {true, "{\"removed\":" + std::to_string(removed) +
                          ",\"remaining\":" + std::to_string(scene.materials().size()) + "}"};
        });

    // -------------------------------------------------------------------------
    // Interactive Splines, Parametric CAD Generators (Extrude/Lathe/Sweep/Boolean) & Timeline Animation
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"spline.create", "Create an editable cubic Bezier spline (circle/square/ngon/helix/latheProfile/arc/hole/patch)",
         {{"kind", ArgType::String, false}, {"viewKind", ArgType::UInt32, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string kind = CommandBus::getArg<std::string>(args, "kind") ? *CommandBus::getArg<std::string>(args, "kind") : "circle";
            const u32 viewKindRaw = CommandBus::getArg<u32>(args, "viewKind") ? *CommandBus::getArg<u32>(args, "viewKind") : 0u;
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
            if (kind != "patch") {
                splineCreationFrameAndPivot(viewKindRaw, d.local, d.pivot);
            }
            d.localSphere = spline_edit::computeCageSphere(d.splineData.cage);
            d.colorRgba8  = packRgba8(128, 128, 128, 255);
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
            return {true, "Created " + d.name, id};
        });

    bus.registerCommand(
        {"cad.createExtrude", "Create a live parametric Extrude generator over selected spline(s) (or a default hollow profile)",
         {{"depth", ArgType::Double, false}, {"bevelSize", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            std::vector<EntityId> splineKids;
            for (EntityId r : roots) {
                if (!scene.isAlive(r)) continue;
                const EntityKind rk = scene.kinds()[scene.toDense(r)];
                if (rk == EntityKind::Spline || rk == EntityKind::ParamSpline) splineKids.push_back(r);
            }

            EntityCreateDesc d{};
            d.name = "Extrude";
            d.kind = EntityKind::Extrude;
            d.extrudeParams.depth     = readDouble(args, "depth", 0.01);
            d.extrudeParams.bevelSize = readDouble(args, "bevelSize", 0.0);
            d.colorRgba8 = packRgba8(128, 128, 128, 255);
            auto beforeSelection = captureSelectionGuids(scene);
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
            commitCreationWithSelection(scene, std::move(hist), exId, std::move(beforeSelection));
            return {true, "Created Extrude", exId};
        });

    bus.registerCommand(
        {"cad.createLathe", "Create a live parametric Lathe revolution generator over selected spline (or default vase profile)",
         {{"segments", ArgType::UInt32, false}, {"angleDeg", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            EntityId prof = EntityId::invalid();
            for (EntityId r : roots) {
                if (!scene.isAlive(r)) continue;
                const EntityKind rk = scene.kinds()[scene.toDense(r)];
                if (rk == EntityKind::Spline || rk == EntityKind::ParamSpline) { prof = r; break; }
            }

            EntityCreateDesc d{};
            d.name = "Lathe";
            d.kind = EntityKind::Lathe;
            if (const auto* s = CommandBus::getArg<u32>(args, "segments")) d.latheParams.segments = std::clamp(*s, 3u, 128u);
            d.latheParams.angleDeg = std::clamp(readDouble(args, "angleDeg", 360.0), 1.0, 360.0);
            d.colorRgba8 = packRgba8(128, 128, 128, 255);
            auto beforeSelection = captureSelectionGuids(scene);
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
            commitCreationWithSelection(scene, std::move(hist), latId, std::move(beforeSelection));
            return {true, "Created Lathe", latId};
        });

    bus.registerCommand(
        {"cad.createSweep", "Create a live RMF Sweep generator over 2 selected splines (or circle + helix)",
         {{"twistDeg", ArgType::Double, false}, {"scaleEnd", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            std::vector<EntityId> splineKids;
            for (EntityId r : roots) {
                if (!scene.isAlive(r)) continue;
                const EntityKind rk = scene.kinds()[scene.toDense(r)];
                if (rk == EntityKind::Spline || rk == EntityKind::ParamSpline) splineKids.push_back(r);
            }

            EntityCreateDesc d{};
            d.name = "Sweep";
            d.kind = EntityKind::Sweep;
            d.sweepParams.twistDeg = readDouble(args, "twistDeg", 0.0);
            d.sweepParams.scaleEnd = std::clamp(readDouble(args, "scaleEnd", 1.0), 0.05, 10.0);
            d.sweepParams.parallelMovement = false;
            d.colorRgba8 = packRgba8(128, 128, 128, 255);
            auto beforeSelection = captureSelectionGuids(scene);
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
            commitCreationWithSelection(scene, std::move(hist), swId, std::move(beforeSelection));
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
                const EntityKind rk = scene.kinds()[s];
                const bool isSolidCapable =
                    scene.meshIndices()[s] != kInvalidU32 ||
                    rk == EntityKind::Group || rk == EntityKind::ParamSolid || rk == EntityKind::SplinePatch ||
                    rk == EntityKind::Extrude || rk == EntityKind::Lathe || rk == EntityKind::Sweep ||
                    rk == EntityKind::Boolean || rk == EntityKind::Unite ||
                    rk == EntityKind::Instance || rk == EntityKind::Symmetry || rk == EntityKind::Cloner;
                if (isSolidCapable) solids.push_back(r);
            }
            if (solids.size() < 2) return {false, "Select 2 solid meshes for Boolean"};

            const u32 opVal = CommandBus::getArg<u32>(args, "op") ? std::min(*CommandBus::getArg<u32>(args, "op"), 2u) : 1u;
            EntityCreateDesc d{};
            d.name = std::string("Boolean_") + cad::booleanOpLabel(static_cast<cad::BooleanOp>(opVal));
            d.kind = EntityKind::Boolean;
            d.booleanParams.op = static_cast<cad::BooleanOp>(opVal);
            d.local = scene.worldTransforms()[scene.toDense(solids[0])];
            d.colorRgba8 = scene.colors()[scene.toDense(solids[0])];
            auto beforeSelection = captureSelectionGuids(scene);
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
            commitCreationWithSelection(scene, std::move(hist), boolId, std::move(beforeSelection));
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
            scene.animation().stopPlayback();
            const f64 f = std::clamp(readDouble(args, "frame", tl.currentFrame), tl.startFrame, tl.endFrame);
            tl.currentFrame = f;
            if (f <= 0.0) scene.restoreAllSplinePhysicsToRest();
            scene.animation().evaluateIntoScene(scene, f);
            return {true, "Frame " + std::to_string(static_cast<int>(std::lround(f)))};
        });

    bus.registerCommand(
        {"anim.togglePlay", "Toggle 60fps timeline playback", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            auto& tl = scene.animation().timeline();
            if (tl.playing) {
                scene.animation().stopPlayback();
            } else {
                scene.animation().resetPlaybackClock();
                tl.playing = true;
            }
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
    // Parametric Solids, DIN Hardware, Parametric Splines, Plants, Unite, Target, Camera, SplinePatch
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"param.createSolid", "Create a live parametric solid or DIN hardware (cube/cylinder/tube/sphere/capsule/nut/washer/bolt)",
         {{"type", ArgType::String, true},
          {"sizeX", ArgType::Double, false}, {"sizeY", ArgType::Double, false}, {"sizeZ", ArgType::Double, false},
          {"diameter", ArgType::Double, false}, {"outerDiameter", ArgType::Double, false}, {"innerDiameter", ArgType::Double, false},
          {"height", ArgType::Double, false}, {"hardwareSize", ArgType::String, false}, {"hardwareType", ArgType::String, false},
          {"boltLength", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            std::string t = *CommandBus::getArg<std::string>(args, "type");
            for (char& c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            EntityCreateDesc d{};
            d.kind = EntityKind::ParamSolid;
            auto& ps = d.paramSolidDesc;
            ps.unitScale = 0.001;
            ps.approxAngleDeg = 10.0;
            if (t == "cube") {
                ps.shape = SplineShapeType::Cube;
                ps.sizeX = std::max(readDouble(args, "sizeX", 0.1), 1e-4);
                ps.sizeY = std::max(readDouble(args, "sizeY", 0.1), 1e-4);
                ps.sizeZ = std::max(readDouble(args, "sizeZ", 0.1), 1e-4);
                d.name = "Cube";
            } else if (t == "cylinder") {
                ps.shape = SplineShapeType::Cylinder;
                ps.diameter = std::max(readDouble(args, "diameter", 0.1), 1e-4);
                ps.height   = std::max(readDouble(args, "height", 0.1), 1e-4);
                d.name = "Cylinder";
            } else if (t == "tube") {
                ps.shape = SplineShapeType::Tube;
                ps.outerDiameter = std::max(readDouble(args, "outerDiameter", 0.1), 1e-4);
                ps.innerDiameter = std::clamp(readDouble(args, "innerDiameter", 0.05), 1e-4, ps.outerDiameter * 0.98);
                ps.height        = std::max(readDouble(args, "height", 0.1), 1e-4);
                d.name = "Tube";
            } else if (t == "sphere") {
                ps.shape = SplineShapeType::Sphere;
                ps.diameter = std::max(readDouble(args, "diameter", 0.1), 1e-4);
                d.name = "Sphere";
            } else if (t == "capsule") {
                ps.shape = SplineShapeType::Capsule;
                ps.diameter    = std::max(readDouble(args, "diameter", 0.1), 1e-4);
                ps.height      = std::max(readDouble(args, "height", 0.1), 1e-4);
                ps.totalHeight = ps.height + ps.diameter;
                d.name = "Capsule";
            } else if (t == "nut" || t == "washer" || t == "bolt") {
                ps.approxAngleDeg = 20.0;
                ps.hardwareSize = CommandBus::getArg<std::string>(args, "hardwareSize") ? *CommandBus::getArg<std::string>(args, "hardwareSize") : "M6";
                if (t == "nut") {
                    ps.shape = SplineShapeType::Nut;
                    ps.hardwareType = CommandBus::getArg<std::string>(args, "hardwareType") ? *CommandBus::getArg<std::string>(args, "hardwareType") : "regular";
                    d.name = "Nut";
                } else if (t == "washer") {
                    ps.shape = SplineShapeType::Washer;
                    ps.hardwareType = CommandBus::getArg<std::string>(args, "hardwareType") ? *CommandBus::getArg<std::string>(args, "hardwareType") : "DIN 125";
                    d.name = "Washer";
                } else {
                    ps.shape = SplineShapeType::Bolt;
                    ps.hardwareType = CommandBus::getArg<std::string>(args, "hardwareType") ? *CommandBus::getArg<std::string>(args, "hardwareType") : "DIN 912";
                    ps.boltLength   = std::max(readDouble(args, "boltLength", 0.02), 1e-3);
                    d.name = "Bolt";
                }
            } else {
                return {false, "Unknown parametric solid type: " + t};
            }
            d.materialId = kInvalidU32;
            d.colorRgba8 = packRgba8(128, 128, 128, 255);
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
            scene.markCadDirty();
            return {true, "Created " + d.name, id};
        });

    bus.registerCommand(
        {"param.createSpline", "Create a live parametric spline (square/circle/polyhedron/text/helix/gear/pulley)",
         {{"type", ArgType::String, true}, {"viewKind", ArgType::UInt32, false},
          {"text", ArgType::String, false}, {"teeth", ArgType::UInt32, false}, {"faces", ArgType::UInt32, false},
          {"diameter", ArgType::Double, false}, {"module", ArgType::Double, false}, {"turns", ArgType::Double, false},
          {"pitch", ArgType::Double, false}, {"profile", ArgType::String, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            std::string t = *CommandBus::getArg<std::string>(args, "type");
            for (char& c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const u32 viewKindRaw = CommandBus::getArg<u32>(args, "viewKind") ? *CommandBus::getArg<u32>(args, "viewKind") : 0u;
            EntityCreateDesc d{};
            d.kind = EntityKind::ParamSpline;
            auto& ps = d.paramSplineDesc;
            ps.unitScale = 0.001;
            ps.approxAngleDeg = 10.0;
            if (t == "square") {
                ps.shape = SplineShapeType::Square;
                ps.side1 = std::max(readDouble(args, "diameter", 0.1), 1e-4);
                ps.side2 = ps.side1;
                d.name = "Square";
            } else if (t == "circle") {
                ps.shape = SplineShapeType::Circle;
                ps.diameter = std::max(readDouble(args, "diameter", 0.1), 1e-4);
                d.name = "Circle";
            } else if (t == "polyhedron" || t == "ngon") {
                ps.shape = SplineShapeType::Polyhedron;
                ps.faces = CommandBus::getArg<u32>(args, "faces") ? std::clamp(*CommandBus::getArg<u32>(args, "faces"), 3u, 64u) : 6u;
                ps.diameter = std::max(readDouble(args, "diameter", 0.1), 1e-4);
                d.name = "Polyhedron";
            } else if (t == "text") {
                ps.shape = SplineShapeType::Text;
                ps.text = CommandBus::getArg<std::string>(args, "text") ? *CommandBus::getArg<std::string>(args, "text") : "Text";
                ps.textHeight = std::max(readDouble(args, "diameter", 0.1), 1e-3);
                d.name = "Text";
            } else if (t == "helix") {
                ps.shape = SplineShapeType::Helix;
                ps.startDiameter = std::max(readDouble(args, "diameter", 0.02), 1e-4);
                ps.endDiameter   = ps.startDiameter;
                ps.pitch         = std::max(readDouble(args, "pitch", 0.01), 0.0);
                ps.turns         = std::clamp(readDouble(args, "turns", 5.0), 0.001, 256.0);
                d.name = "Helix";
            } else if (t == "gear") {
                ps.shape = SplineShapeType::Gear;
                ps.teeth        = CommandBus::getArg<u32>(args, "teeth") ? std::clamp(*CommandBus::getArg<u32>(args, "teeth"), 4u, 200u) : 20u;
                ps.moduleMm     = std::clamp(readDouble(args, "module", 2.0), 0.05, 100.0);
                ps.boreDiameter = 0.005;
                d.name = "Gear";
            } else if (t == "pulley") {
                ps.shape = SplineShapeType::Pulley;
                ps.teeth         = CommandBus::getArg<u32>(args, "teeth") ? std::clamp(*CommandBus::getArg<u32>(args, "teeth"), 8u, 200u) : 20u;
                ps.pulleyProfile = CommandBus::getArg<std::string>(args, "profile") ? *CommandBus::getArg<std::string>(args, "profile") : "GT2";
                ps.boreDiameter  = 0.005;
                d.name = "Pulley";
            } else {
                return {false, "Unknown parametric spline type: " + t};
            }
            splineCreationFrameAndPivot(viewKindRaw, d.local, d.pivot);
            d.materialId = kInvalidU32;
            d.colorRgba8 = packRgba8(128, 128, 128, 255);
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
            scene.markCadDirty();
            return {true, "Created " + d.name, id};
        });

    bus.registerCommand(
        {"plant.create", "Create a live procedural Plant (16 canonical presets: oak/spruce/pine/birch/palm/willow/bush/fern/grass/daisy/poppy/lavender/iris...)",
         {{"preset", ArgType::String, false}, {"growth", ArgType::Double, false}, {"density", ArgType::Double, false}, {"seed", ArgType::UInt32, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const std::string pStr = CommandBus::getArg<std::string>(args, "preset") ? *CommandBus::getArg<std::string>(args, "preset") : "oak";
            plants::PlantPreset preset = plants::PlantPreset::Oak;
            if (!plants::tryParsePlantPreset(pStr, preset)) {
                return {false, "Unknown plant preset: " + pStr};
            }
            EntityCreateDesc d{};
            d.kind = EntityKind::Plant;
            d.plantParams = plants::defaultPlantParams(preset, 0.001);
            if (args.contains("growth"))  d.plantParams.growth  = std::clamp(readDouble(args, "growth", 100.0), 0.0, 100.0);
            if (args.contains("density")) d.plantParams.density = std::clamp(readDouble(args, "density", 100.0), 0.0, 100.0);
            if (const auto* s = CommandBus::getArg<u32>(args, "seed")) d.plantParams.seed = std::min(*s, 99999u);
            d.name = plants::plantPresetDisplayName(preset);
            d.colorRgba8 = packRgba8(128, 128, 128, 255);
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
            scene.markCadDirty();
            return {true, "Created Plant (" + d.name + ")", id};
        });

    bus.registerCommand(
        {"cad.createSplinePatch", "Create a live dual-mode GPU SplinePatch (CAD or Organic, subdiv 1..256) wrapping selected spline(s) or a curved cube cage",
         {{"mode", ArgType::String, false}, {"subdiv", ArgType::UInt32, false}, {"autoLod", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            std::vector<EntityId> splineKids;
            for (EntityId r : roots) {
                if (!scene.isAlive(r)) continue;
                const EntityKind rk = scene.kinds()[scene.toDense(r)];
                if (rk == EntityKind::Spline || rk == EntityKind::ParamSpline) splineKids.push_back(r);
            }
            EntityCreateDesc d{};
            d.name = "SplinePatch";
            d.kind = EntityKind::SplinePatch;
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                d.splinePatchParams.mode = (*m == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
            }
            if (const auto* s = CommandBus::getArg<u32>(args, "subdiv")) {
                d.splinePatchParams.subdiv = std::clamp(*s, 1u, kFastPatchMaxSubdiv);
            }
            if (const auto* lod = CommandBus::getArg<bool>(args, "autoLod")) {
                d.splinePatchParams.autoLod = *lod;
            }
            if (splineKids.empty()) {
                d.splineData.cage = makeTestCurvedCubeCage(0.8f, 0.35f);
                d.splineData.isSurfacePatch = true;
                d.splineData.patchMode = d.splinePatchParams.mode;
                d.splineData.subdiv = d.splinePatchParams.subdiv;
                d.splineData.autoLod = d.splinePatchParams.autoLod;
            }
            d.colorRgba8 = packRgba8(128, 128, 128, 255);
            auto beforeSelection = captureSelectionGuids(scene);
            const EntityId pid = scene.createEntity(d);
            HistoryEntry hist{};
            hist.label = "Create SplinePatch";
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(pid)});
            for (EntityId r : splineKids) {
                const u32 rs = scene.toDense(r);
                const Guid128 rGuid = scene.guids()[rs];
                const Guid128 oldP  = (scene.parentSlots()[rs] != kInvalidU32) ? scene.guids()[scene.parentSlots()[rs]] : Guid128{};
                const Mat4d bLoc = scene.localTransforms()[rs];
                if (scene.reparentEntity(r, pid, true, false)) {
                    hist.ops.push_back(HistoryReparentOp{rGuid, oldP, scene.guids()[scene.toDense(pid)], bLoc, scene.localTransforms()[scene.toDense(r)]});
                }
            }
            scene.markCadDirty();
            commitCreationWithSelection(scene, std::move(hist), pid, std::move(beforeSelection));
            return {true, "Created SplinePatch", pid};
        });

    bus.registerCommand(
        {"cad.setSplinePatchParams", "Configure SplinePatch mode (cad/organic), subdivision (1..256), and autoLod",
         {{"entity", ArgType::EntityId, false}, {"mode", ArgType::String, false}, {"subdiv", ArgType::UInt32, false}, {"autoLod", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Select a SplinePatch"};
            if (const auto* sp = scene.splinePatchParams(target)) {
                SplinePatchParams next = *sp;
                if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) next.mode = (*m == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
                if (const auto* s = CommandBus::getArg<u32>(args, "subdiv")) next.subdiv = std::clamp(*s, 1u, kFastPatchMaxSubdiv);
                if (const auto* l = CommandBus::getArg<bool>(args, "autoLod")) next.autoLod = *l;
                scene.setSplinePatchParams(target, next, true);
                return {true, "Updated SplinePatch", target};
            }
            if (const auto* sd = scene.splineData(target)) {
                SplineNodeData next = *sd;
                next.isSurfacePatch = true;
                if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) next.patchMode = (*m == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
                if (const auto* s = CommandBus::getArg<u32>(args, "subdiv")) next.subdiv = std::clamp(*s, 1u, kFastPatchMaxSubdiv);
                if (const auto* l = CommandBus::getArg<bool>(args, "autoLod")) next.autoLod = *l;
                scene.setSplineData(target, next, true);
                return {true, "Updated SplinePatch", target};
            }
            return {false, "Entity is not a SplinePatch"};
        });

    bus.registerCommand(
        {"cad.createUnite", "Wrap selected solids under a volumetric SDF/Dual-Contouring Unite generator",
         {{"resolution", ArgType::UInt32, false}, {"smoothing", ArgType::Double, false}, {"optimize", ArgType::UInt32, false}, {"fast", ArgType::Bool, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const auto roots = scene.selectedRoots();
            EntityCreateDesc d{};
            d.name = "Unite";
            d.kind = EntityKind::Unite;
            if (const auto* r = CommandBus::getArg<u32>(args, "resolution")) d.uniteParams.resolution = std::clamp(*r, 8u, 2048u);
            d.uniteParams.smoothing = std::max(readDouble(args, "smoothing", 0.0), 0.0);
            if (const auto* o = CommandBus::getArg<u32>(args, "optimize")) d.uniteParams.optimize = std::min(*o, 100u);
            if (const auto* f = CommandBus::getArg<bool>(args, "fast")) d.uniteParams.fast = *f;
            d.colorRgba8 = packRgba8(128, 128, 128, 255);
            auto beforeSelection = captureSelectionGuids(scene);
            const EntityId uid = scene.createEntity(d);
            HistoryEntry hist{};
            hist.label = "Create Unite";
            hist.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(uid)});
            for (EntityId r : roots) {
                const u32 rs = scene.toDense(r);
                const Guid128 rGuid = scene.guids()[rs];
                const Guid128 oldP  = (scene.parentSlots()[rs] != kInvalidU32) ? scene.guids()[scene.parentSlots()[rs]] : Guid128{};
                const Mat4d bLoc = scene.localTransforms()[rs];
                if (scene.reparentEntity(r, uid, true, false)) {
                    hist.ops.push_back(HistoryReparentOp{rGuid, oldP, scene.guids()[scene.toDense(uid)], bLoc, scene.localTransforms()[scene.toDense(r)]});
                }
            }
            scene.markCadDirty();
            commitCreationWithSelection(scene, std::move(hist), uid, std::move(beforeSelection));
            return {true, "Created Unite", uid};
        });

    bus.registerCommand(
        {"scene.createTarget", "Create a root-level Target shortest-rotation aim locator at world origin",
         {{"target", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId tgt = EntityId::invalid();
            if (const auto* t = CommandBus::getArg<EntityId>(args, "target")) tgt = *t;
            EntityCreateDesc d{};
            d.name   = "Target";
            d.kind   = EntityKind::Target;
            d.parent = EntityId::invalid();
            d.local  = Mat4d::identity();
            if (tgt.isValid() && scene.isAlive(tgt) && scene.kinds()[scene.toDense(tgt)] != EntityKind::Target) {
                d.targetParams.targetGuid = scene.guids()[scene.toDense(tgt)];
            }
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Target");
            return {true, "Created Target constraint", id};
        });

    bus.registerCommand(
        {"scene.createCamera", "Create an authored Render Camera node (resX, resY, samples, fov, local)",
         {{"resX", ArgType::UInt32, false}, {"resY", ArgType::UInt32, false}, {"samples", ArgType::UInt32, false},
          {"fov", ArgType::Double, false}, {"local", ArgType::Mat4d, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityCreateDesc d{};
            d.name = "Camera";
            d.kind = EntityKind::Camera;
            if (const auto* loc = CommandBus::getArg<Mat4d>(args, "local")) {
                d.local = *loc;
            } else {
                d.local = Mat4d::translation({0.0, 2.5, 6.0});
            }
            if (const auto* w = CommandBus::getArg<u32>(args, "resX")) d.cameraParams.resX = std::clamp(*w, 8u, 8192u);
            if (const auto* h = CommandBus::getArg<u32>(args, "resY")) d.cameraParams.resY = std::clamp(*h, 8u, 8192u);
            if (const auto* s = CommandBus::getArg<u32>(args, "samples")) d.cameraParams.samples = std::max(*s, 1u);
            d.cameraParams.fovDeg = std::clamp(readDouble(args, "fov", 45.0), 10.0, 140.0);

            // Disable all previously enabled Cameras atomically in the SAME Undo entry (OP-14.02 contract)!
            std::vector<std::pair<EntityId, bool>> disablePrevCams;
            for (u32 i = 0; i < scene.count(); ++i) {
                if (scene.kinds()[i] == EntityKind::Camera && (scene.flags()[i] & kEntityEnabled) != 0u) {
                    disablePrevCams.emplace_back(scene.entityIds()[i], false);
                }
            }
            const u32 startDepth = scene.undoDepth();
            if (!disablePrevCams.empty()) {
                scene.setEnabledBatchWithUndo(disablePrevCams);
            }
            const EntityId cid = createSelectedEntityWithUndo(scene, d, "Create Camera");
            scene.coalesceUndoEntriesSince(startDepth, "Create Camera");
            return {true, "Created Camera", cid};
        });

    // -------------------------------------------------------------------------
    // Tags: Morph, Spline Physics, Curvature Retopology
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"morph.setWeight", "Set MorphTag pose weight (0..100%) on entity",
         {{"entity", ArgType::EntityId, false}, {"poseIndex", ArgType::UInt32, true}, {"weight", ArgType::Double, true}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Entity not alive"};
            const EntityId mOwner = scene.resolveMorphOwner(target);
            auto* mt = mOwner.isValid() ? scene.morphTag(mOwner) : nullptr;
            if (!mt) return {false, "Entity has no MorphTag"};
            const u32 idx = *CommandBus::getArg<u32>(args, "poseIndex");
            const f64 w   = readDouble(args, "weight", 0.0);
            const MorphTag before = *mt;
            if (!mt->setPoseWeight(idx, w)) return {false, "Pose index out of range"};
            const MorphTag after = *mt;
            const Guid128 ownerGuid = scene.guids()[scene.toDense(mOwner)];
            HistoryCustomOp op{};
            op.approxBytes = 512u;
            op.undoFn = [&scene, ownerGuid, before]() {
                if (EntityId eid = scene.findByGuid(ownerGuid); eid.isValid()) { scene.ensureMorphTag(eid) = before; scene.markCadDirty(); }
            };
            op.redoFn = [&scene, ownerGuid, after]() {
                if (EntityId eid = scene.findByGuid(ownerGuid); eid.isValid()) { scene.ensureMorphTag(eid) = after; scene.markCadDirty(); }
            };
            scene.commitHistory(HistoryEntry{"Set Morph Weight", {std::move(op)}});
            scene.markCadDirty();
            return {true, "Updated Morph weight", mOwner};
        });

    bus.registerCommand(
        {"physics.setEnabled", "Enable or disable XPBD SplinePhysicsTag on a spline entity",
         {{"entity", ArgType::EntityId, false}, {"enabled", ArgType::Bool, true}, {"groundY", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Select a Spline/SplinePatch"};
            auto& pt = scene.ensurePhysicsTag(target);
            pt.enabled = *CommandBus::getArg<bool>(args, "enabled");
            if (args.contains("groundY")) {
                pt.hasGroundY = true;
                pt.groundY    = readDouble(args, "groundY", 0.0);
            }
            if (pt.enabled && !pt.initialized) {
                const EntityId src = scene.resolveSplineSource(target);
                if (src.isValid()) {
                    if (const auto* sd = scene.splineData(src)) pt.resetFromCage(sd->cage);
                }
            }
            return {true, pt.enabled ? "Spline Physics ON" : "Spline Physics OFF", target};
        });

    bus.registerCommand(
        {"curvature.setTag", "Configure live non-destructive CurvatureTag retopology on selected mesh",
         {{"entity", ArgType::EntityId, false}, {"retopology", ArgType::Bool, true}, {"angleDeg", ArgType::Double, false}, {"gaussian", ArgType::Bool, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Select a mesh"};
            auto& ct = scene.ensureCurvatureTag(target);
            ct.retopology = *CommandBus::getArg<bool>(args, "retopology");
            if (args.contains("angleDeg")) ct.angleDeg = std::clamp(readDouble(args, "angleDeg", 10.0), 1.0, 60.0);
            if (const auto* g = CommandBus::getArg<bool>(args, "gaussian")) ct.mode = *g ? CurvatureMode::Gaussian : CurvatureMode::Bend;
            scene.markCadDirty();
            return {true, ct.retopology ? "Live Curvature Retopo ON" : "Live Curvature Retopo OFF", target};
        });

    // -------------------------------------------------------------------------
    // Scene Documentation (Doc) & AuthorData Store (CAS + Tombstones)
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"doc.get", "Read current Scene Documentation markdown/text", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            return {true, scene.documentation().text()};
        });

    bus.registerCommand(
        {"doc.set", "Replace Scene Documentation text (with bounded local Doc undo)",
         {{"text", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string& txt = *CommandBus::getArg<std::string>(args, "text");
            scene.documentation().setText(txt, true);
            return {true, "Doc updated (rev " + std::to_string(scene.documentation().revision()) + ")"};
        });

    bus.registerCommand(
        {"doc.undo", "Undo last Scene Documentation edit", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            if (!scene.documentation().undo()) return {false, "Doc undo empty"};
            return {true, "Doc undo applied"};
        });

    bus.registerCommand(
        {"doc.redo", "Redo last Scene Documentation edit", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            if (!scene.documentation().redo()) return {false, "Doc redo empty"};
            return {true, "Doc redo applied"};
        });

    bus.registerCommand(
        {"authorData.replace", "Store or replace an inert AuthorData record (with optional CAS expectedRevision)",
         {{"id", ArgType::String, true}, {"payload", ArgType::String, true},
          {"kind", ArgType::String, false}, {"format", ArgType::String, false},
          {"entity", ArgType::EntityId, false}, {"expectedRevision", ArgType::Int, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            Guid128 owner{};
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "entity"); eid && eid->isValid() && scene.isAlive(*eid)) {
                owner = scene.guids()[scene.toDense(*eid)];
            }
            AuthorRecord rec{};
            rec.id      = *CommandBus::getArg<std::string>(args, "id");
            rec.payload = *CommandBus::getArg<std::string>(args, "payload");
            if (const auto* k = CommandBus::getArg<std::string>(args, "kind")) rec.kind = *k;
            if (const auto* f = CommandBus::getArg<std::string>(args, "format")) rec.format = *f;
            const u64 expRev = CommandBus::getArg<i64>(args, "expectedRevision")
                                   ? static_cast<u64>(std::max<i64>(0, *CommandBus::getArg<i64>(args, "expectedRevision")))
                                   : 0ull;
            std::string err;
            if (!scene.authorData().replace(owner, std::move(rec), expRev, &err)) {
                return {false, err};
            }
            return {true, "AuthorData saved"};
        });

    bus.registerCommand(
        {"authorData.remove", "Permanently remove & tombstone an AuthorData record",
         {{"id", ArgType::String, true}, {"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            Guid128 owner{};
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "entity"); eid && eid->isValid() && scene.isAlive(*eid)) {
                owner = scene.guids()[scene.toDense(*eid)];
            }
            std::string err;
            if (!scene.authorData().remove(owner, *CommandBus::getArg<std::string>(args, "id"), &err)) {
                return {false, err.empty() ? "AuthorData record not found" : err};
            }
            return {true, "AuthorData retired"};
        });

    // -------------------------------------------------------------------------
    // Isolate Mode, External File Instance, Material Ops, Light/Camera Config
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"scene.isolate", "Toggle or enter non-destructive Isolate Mode (Solo view without mutating visibility or Undo)",
         {{"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!eid->isValid() || !scene.isAlive(*eid)) return {false, "Entity not alive"};
                const EntityId arr[1] = {*eid};
                scene.setIsolated(arr);
                return {true, "Isolated entity", *eid};
            }
            const bool nowIso = scene.toggleIsolateSelected();
            return {true, nowIso ? "Isolate Mode ON" : "Isolate Mode OFF"};
        });

    bus.registerCommand(
        {"scene.clearIsolate", "Exit Isolate Mode and restore full scene visibility", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            scene.clearIsolate();
            return {true, "Isolate Mode OFF"};
        });

    bus.registerCommand(
        {"scene.createFileInstance", "Create an External File Instance linked to an external 3D/CAD file path",
         {{"path", ArgType::String, true}, {"name", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string& p = *CommandBus::getArg<std::string>(args, "path");
            if (p.empty()) return {false, "External file path must not be empty"};
            EntityCreateDesc d{};
            d.name = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "FileInstance";
            d.kind = EntityKind::Instance;
            d.instanceParams.externalFile = p;
            d.flags = kEntityVisible | kEntityEnabled;
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create File Instance");
            return {true, "Created External File Instance", id};
        });

    bus.registerCommand(
        {"material.duplicate", "Duplicate a material by index (1 Undo)",
         {{"materialId", ArgType::UInt32, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 mid = *CommandBus::getArg<u32>(args, "materialId");
            const u32 nid = scene.duplicateMaterialWithUndo(mid);
            if (nid == kInvalidU32) return {false, "Material index out of range"};
            return {true, "Duplicated material #" + std::to_string(nid)};
        });

    bus.registerCommand(
        {"material.delete", "Delete a non-default material by index with atomic Undo",
         {{"materialId", ArgType::UInt32, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const u32 mid = *CommandBus::getArg<u32>(args, "materialId");
            if (!scene.deleteMaterialWithUndo(mid)) return {false, "Cannot delete Default or last material"};
            return {true, "Deleted material"};
        });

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

    bus.registerCommand(
        {"light.configure", "Configure scene Light color (r,g,b), intensity, radius, and helper visibility",
         {{"entity", ArgType::EntityId, false}, {"r", ArgType::Double, false}, {"g", ArgType::Double, false},
          {"b", ArgType::Double, false}, {"intensity", ArgType::Double, false}, {"radius", ArgType::Double, false},
          {"showHelper", ArgType::Bool, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Light entity not alive"};
            const auto* lp = scene.lightParams(target);
            if (!lp) return {false, "Entity is not a Light"};
            LightParams np = *lp;
            if (args.contains("r")) np.color.x = static_cast<f32>(std::clamp(readDouble(args, "r", np.color.x), 0.0, 10.0));
            if (args.contains("g")) np.color.y = static_cast<f32>(std::clamp(readDouble(args, "g", np.color.y), 0.0, 10.0));
            if (args.contains("b")) np.color.z = static_cast<f32>(std::clamp(readDouble(args, "b", np.color.z), 0.0, 10.0));
            if (args.contains("intensity")) np.intensity = static_cast<f32>(std::max(0.0, readDouble(args, "intensity", np.intensity)));
            if (args.contains("radius")) np.radius = static_cast<f32>(std::max(0.01, readDouble(args, "radius", np.radius)));
            if (const auto* sh = CommandBus::getArg<bool>(args, "showHelper")) np.showHelper = *sh;
            scene.setLightParams(target, np, true);
            return {true, "Updated Light", target};
        });

    bus.registerCommand(
        {"camera.configure", "Configure Camera resolution, samples, FOV, clip planes, projection, renderer, realtime, and environment",
         {{"entity", ArgType::EntityId, false}, {"resX", ArgType::UInt32, false}, {"resY", ArgType::UInt32, false},
          {"samples", ArgType::UInt32, false}, {"fov", ArgType::Double, false},
          {"near", ArgType::Double, false}, {"far", ArgType::Double, false}, {"projection", ArgType::String, false},
          {"usePathTracer", ArgType::Bool, false}, {"realtime", ArgType::Bool, false},
          {"realtimeDuringNav", ArgType::Bool, false},
          {"environment", ArgType::String, false}, {"envImagePath", ArgType::String, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Camera entity not alive"};
            const auto* cp = scene.cameraParams(target);
            if (!cp) return {false, "Entity is not a Camera"};
            CameraParams np = *cp;
            if (const auto* proj = CommandBus::getArg<std::string>(args, "projection")) {
                std::string pLow = *proj;
                for (char& ch : pLow) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (pLow != "perspective" && pLow != "orthographic") {
                    return {false, "Invalid camera projection (expected perspective|orthographic): " + *proj};
                }
                np.projection = std::move(pLow);
            }
            if (const auto* w = CommandBus::getArg<u32>(args, "resX")) np.resX = std::clamp(*w, 64u, 8192u);
            if (const auto* h = CommandBus::getArg<u32>(args, "resY")) np.resY = std::clamp(*h, 64u, 8192u);
            if (const auto* s = CommandBus::getArg<u32>(args, "samples")) np.samples = std::clamp(*s, 1u, 4096u);
            if (args.contains("fov"))  np.fovDeg   = std::clamp(readDouble(args, "fov", np.fovDeg), 10.0, 140.0);
            if (args.contains("near")) np.nearClip = std::clamp(readDouble(args, "near", np.nearClip), 1e-4, 1e6);
            if (args.contains("far"))  np.farClip  = std::clamp(readDouble(args, "far", np.farClip), 1e-3, 1e9);
            if (np.farClip <= np.nearClip) np.farClip = np.nearClip + 1.0;
            if (const auto* pt = CommandBus::getArg<bool>(args, "usePathTracer")) np.usePathTracer = *pt;
            if (const auto* rt = CommandBus::getArg<bool>(args, "realtime")) np.realtime = *rt;
            if (const auto* nr = CommandBus::getArg<bool>(args, "realtimeDuringNav")) np.realtimeDuringNav = *nr;
            if (const auto* ev = CommandBus::getArg<std::string>(args, "environment")) {
                if (*ev == "off" || *ev == "default" || *ev == "image") np.environment = *ev;
            }
            if (const auto* ep = CommandBus::getArg<std::string>(args, "envImagePath")) np.envImagePath = *ep;
            scene.setCameraParams(target, np, true);
            return {true, "Updated Camera", target};
        });

    bus.registerCommand(
        {"cloner.setSurfaceTarget", "Assign Surface Cloner target surface entity",
         {{"cloner", ArgType::EntityId, false}, {"target", ArgType::EntityId, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId cl = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "cloner")) cl = *e;
            const EntityId tgt = *CommandBus::getArg<EntityId>(args, "target");
            if (!cl.isValid() || !scene.isAlive(cl) || !tgt.isValid() || !scene.isAlive(tgt) || cl == tgt) {
                return {false, "Invalid Cloner or Surface target entity"};
            }
            const auto* cp = scene.clonerParams(cl);
            if (!cp) return {false, "Entity is not a Cloner"};
            ClonerParams np = *cp;
            np.mode = ClonerMode::Surface;
            np.targetGuid = scene.guids()[scene.toDense(tgt)];
            scene.setClonerParams(cl, np, true);
            return {true, "Updated Cloner Surface Target", cl};
        });

    // -------------------------------------------------------------------------
    // Native Diagnostics (frameAI-style introspection)
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"diagnostics.scene", "Report scene counts, selection, isolate, history depth, lights, generators, animation, Doc, AuthorData, and Floating Origin", {}},
        [&scene](const CommandArgs&) -> CommandResult {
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
        });

    // -------------------------------------------------------------------------
    // FrameFields CAS Store (`fields.list/read/write/delete`)
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"fields.list", "List FrameFields entries for scene root or entity",
         {{"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            Guid128 owner{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity"); e && e->isValid() && scene.isAlive(*e)) {
                owner = scene.guids()[scene.toDense(*e)];
            }
            const auto list = scene.fields().list(owner);
            std::ostringstream oss;
            oss << "[";
            for (size_t i = 0; i < list.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "{\"name\":\"" << list[i].name << "\",\"kind\":\"" << list[i].kind
                    << "\",\"rev\":" << list[i].revision << "}";
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"fields.read", "Read a typed FrameField value by name",
         {{"name", ArgType::String, true}, {"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            Guid128 owner{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity"); e && e->isValid() && scene.isAlive(*e)) {
                owner = scene.guids()[scene.toDense(*e)];
            }
            const std::string& nm = *CommandBus::getArg<std::string>(args, "name");
            const auto* fe = scene.fields().read(owner, nm);
            if (!fe) return {false, "FrameField not found: " + nm};
            std::ostringstream oss;
            oss << "{\"name\":\"" << fe->name << "\",\"kind\":\"" << fe->kind << "\",\"rev\":" << fe->revision;
            if (fe->kind == "number") oss << ",\"value\":" << fe->numVal;
            else if (fe->kind == "bool") oss << ",\"value\":" << (fe->boolVal ? "true" : "false");
            else oss << ",\"value\":\"" << fe->strVal << "\"";
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"fields.write", "Write a typed FrameField with optional CAS expectedRevision",
         {{"name", ArgType::String, true}, {"kind", ArgType::String, false},
          {"numValue", ArgType::Double, false}, {"boolValue", ArgType::Bool, false},
          {"value", ArgType::String, false}, {"entity", ArgType::EntityId, false},
          {"expectedRevision", ArgType::Int, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            Guid128 owner{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity"); e && e->isValid() && scene.isAlive(*e)) {
                owner = scene.guids()[scene.toDense(*e)];
            }
            FrameFieldEntry fe{};
            fe.name = *CommandBus::getArg<std::string>(args, "name");
            if (const auto* k = CommandBus::getArg<std::string>(args, "kind")) fe.kind = *k;
            else if (args.contains("numValue")) fe.kind = "number";
            else if (args.contains("boolValue")) fe.kind = "bool";
            else fe.kind = "string";
            if (args.contains("numValue")) fe.numVal = readDouble(args, "numValue", 0.0);
            if (const auto* b = CommandBus::getArg<bool>(args, "boolValue")) fe.boolVal = *b;
            if (const auto* s = CommandBus::getArg<std::string>(args, "value")) fe.strVal = *s;
            const u64 expRev = CommandBus::getArg<i64>(args, "expectedRevision")
                                   ? static_cast<u64>(std::max<i64>(0, *CommandBus::getArg<i64>(args, "expectedRevision")))
                                   : 0ull;
            std::string err;
            if (!scene.fields().write(owner, std::move(fe), expRev, &err)) return {false, err};
            return {true, "FrameField saved"};
        });

    bus.registerCommand(
        {"fields.delete", "Delete a FrameField by name",
         {{"name", ArgType::String, true}, {"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            Guid128 owner{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity"); e && e->isValid() && scene.isAlive(*e)) {
                owner = scene.guids()[scene.toDense(*e)];
            }
            if (!scene.fields().remove(owner, *CommandBus::getArg<std::string>(args, "name"))) {
                return {false, "FrameField not found"};
            }
            return {true, "FrameField deleted"};
        });

    // -------------------------------------------------------------------------
    // Declarative Scene Control Programs (`programs.list/get/set/delete/run`)
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"programs.list", "List registered Scene Control programs", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[";
            const auto& all = scene.programs().all();
            for (size_t i = 0; i < all.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "{\"id\":" << commandJsonString(all[i].id) << ",\"title\":" << commandJsonString(all[i].title)
                    << ",\"widgets\":" << all[i].widgets.size()
                    << ",\"enabled\":" << (all[i].enabled ? "true" : "false") << "}";
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"programs.get", "Read a Scene Control program by id",
         {{"id", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto* p = scene.programs().get(*CommandBus::getArg<std::string>(args, "id"));
            if (!p) return {false, "Program not found"};
            return {true, p->source};
        });

    bus.registerCommand(
        {"programs.set", "Create or update a declarative Scene Control program",
         {{"id", ArgType::String, true}, {"title", ArgType::String, false},
          {"source", ArgType::String, true}, {"enabled", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "id");
            const SceneControlProgram* existing = scene.programs().get(pid);
            const bool existed = (existing != nullptr);
            const SceneControlProgram beforeProg = existed ? *existing : SceneControlProgram{};
            SceneControlProgram prog{};
            prog.id     = pid;
            prog.source = *CommandBus::getArg<std::string>(args, "source");
            if (const auto* t = CommandBus::getArg<std::string>(args, "title")) prog.title = *t;
            if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) prog.enabled = *e;
            if (!scene.programs().set(std::move(prog))) return {false, "Invalid program id"};
            const SceneControlProgram* saved = scene.programs().get(pid);
            if (saved) {
                SceneControlProgram afterProg = *saved;
                HistoryEntry hist{};
                hist.label = existed ? "Update Program" : "Create Program";
                HistoryCustomOp op{};
                op.approxBytes = beforeProg.source.size() + afterProg.source.size() + 256u;
                op.undoFn = [&scene, existed, pid, beforeProg]() {
                    if (existed) scene.programs().set(beforeProg);
                    else         scene.programs().remove(pid);
                };
                op.redoFn = [&scene, afterProg]() {
                    scene.programs().set(afterProg);
                };
                hist.ops.push_back(std::move(op));
                scene.commitHistory(std::move(hist));
            }
            return {true, "Program saved (" + std::to_string(saved ? saved->widgets.size() : 0u) + " widgets)"};
        });

    bus.registerCommand(
        {"programs.delete", "Delete a Scene Control program by id",
         {{"id", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "id");
            const SceneControlProgram* existing = scene.programs().get(pid);
            if (!existing) return {false, "Program not found"};
            SceneControlProgram beforeProg = *existing;
            if (!scene.programs().remove(pid)) return {false, "Program not found"};
            HistoryEntry hist{};
            hist.label = "Delete Program";
            HistoryCustomOp op{};
            op.approxBytes = beforeProg.source.size() + 256u;
            op.undoFn = [&scene, beforeProg]() { scene.programs().set(beforeProg); };
            op.redoFn = [&scene, pid]()        { scene.programs().remove(pid); };
            hist.ops.push_back(std::move(op));
            scene.commitHistory(std::move(hist));
            return {true, "Program deleted"};
        });

    bus.registerCommand(
        {"programs.run", "Apply all widgets and declarative formulas of a Scene Control program (or single widgetId)",
         {{"id", ArgType::String, true}, {"widgetId", ArgType::String, false}, {"value", ArgType::Double, false}}},
        [&scene, &bus, readDouble](const CommandArgs& args) -> CommandResult {
            auto* p = scene.programs().get(*CommandBus::getArg<std::string>(args, "id"));
            if (!p) return {false, "Program not found"};
            if (!p->enabled) return {true, "Executed program (0 effect(s); disabled)"};
            const SceneControlProgram beforeProg = *p;
            SceneControlProgram plan = beforeProg;
            const std::string* wFilter = CommandBus::getArg<std::string>(args, "widgetId");
            bool foundWidget = !wFilter || wFilter->empty();
            std::vector<std::string> buttonCommands;
            for (auto& w : plan.widgets) {
                if (wFilter && !wFilter->empty() && w.id != *wFilter) continue;
                foundWidget = true;
                if (!std::isfinite(w.minVal) || !std::isfinite(w.maxVal) || w.minVal > w.maxVal)
                    return {false, "Invalid Scene Control widget bounds"};
                if (args.contains("value")) {
                    const f64 nv = readDouble(args, "value", w.value);
                    w.value   = std::clamp(nv, w.minVal, w.maxVal);
                    w.boolVal = (nv > 0.5);
                }
                if (w.kind == "button" && !w.command.empty()) {
                    std::string error;
                    if (w.command == "programs.run" || !bus.validate(w.command, {}, error))
                        return {false, "Invalid Scene Control button command: " + w.command + (error.empty() ? "" : ": " + error)};
                    buttonCommands.push_back(w.command);
                }
            }
            if (!foundWidget) return {false, "Scene Control widget not found"};
            std::string error;
            if (!preflightSceneControlProgram(scene, plan, error)) return {false, std::move(error)};
            *p = plan;
            u32 applied = scene.evaluateSceneControlProgramWithUndo(*p, "Run Program", &beforeProg);
            // Buttons dispatch ordinary native commands after the scalar pass.
            // Their effects retain their commands' history/lifecycle semantics;
            // keep no program-store pointers across a possible scene replacement.
            for (const auto& command : buttonCommands) {
                const auto result = bus.dispatch(command);
                if (!result.ok) return {false, "Scene Control button failed: " + result.message};
                ++applied;
            }
            return {true, "Executed program (" + std::to_string(applied) + " effect(s))"};
        });

    // Managed ESM/DOM execution is a host capability, separate from the native
    // declarative evaluator above. Expose the canonical API without claiming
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

    // -------------------------------------------------------------------------
    // Generic Property Animation, Morph, Physics, Shading & Material AI Tools
    // -------------------------------------------------------------------------
    bus.registerCommand(
        {"anim.setPropertyKey", "Keyframe any generic propertyPath (morph.0, camera.fov, plant.growth, extrude.depth, etc.)",
         {{"propertyPath", ArgType::String, true}, {"value", ArgType::Double, true},
          {"frame", ArgType::Double, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Entity not alive"};
            const Guid128 g = scene.guids()[scene.toDense(target)];
            const std::string& pp = *CommandBus::getArg<std::string>(args, "propertyPath");
            const f64 val = readDouble(args, "value", 0.0);
            const f64 fr  = args.contains("frame") ? readDouble(args, "frame", 0.0) : scene.animation().timeline().currentFrame;
            scene.animation().setSingleChannelKeyWithUndo(scene, g, AnimChannelKind::CustomProperty, fr, val, pp);
            return {true, "Keyed " + pp + " at frame " + std::to_string(static_cast<i64>(std::llround(fr))), target};
        });

    bus.registerCommand(
        {"anim.setRange", "Set animation timeline start/end frames and FPS",
         {{"startFrame", ArgType::Double, false}, {"endFrame", ArgType::Double, false}, {"fps", ArgType::Double, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            auto& tl = scene.animation().timeline();
            auto next = tl;
            if (args.contains("startFrame")) {
                const f64 v = readDouble(args, "startFrame", next.startFrame);
                if (!std::isfinite(v)) return {false, "Invalid startFrame"};
                next.startFrame = v;
            }
            if (args.contains("endFrame")) {
                const f64 v = readDouble(args, "endFrame", next.endFrame);
                if (!std::isfinite(v)) return {false, "Invalid endFrame"};
                next.endFrame = std::max(next.startFrame + 1.0, v);
            }
            if (args.contains("fps")) {
                const f64 v = readDouble(args, "fps", next.fps);
                if (!std::isfinite(v)) return {false, "Invalid fps"};
                next.fps = std::clamp(v, 1.0, 240.0);
            }
            if (!(next.startFrame <= next.endFrame)) {
                return {false, "Timeline startFrame cannot exceed endFrame"};
            }
            tl = next;
            return {true, "Updated timeline range"};
        });

    bus.registerCommand(
        {"anim.listTracks", "List all animation tracks and key counts", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[";
            const auto& trs = scene.animation().tracks();
            for (size_t i = 0; i < trs.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "{\"target\":\"" << trs[i].targetGuid.toHex()
                    << "\",\"channel\":" << static_cast<u32>(trs[i].channel)
                    << ",\"propertyPath\":\"" << trs[i].propertyPath
                    << "\",\"keys\":" << trs[i].keys.size() << "}";
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"morph.setMode", "Set MorphTag mode (solve/modelling/edit) and optional activePoseIndex",
         {{"mode", ArgType::String, true}, {"activePose", ArgType::UInt32, false}, {"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Entity not alive"};
            const EntityId mOwner = scene.resolveMorphOwner(target);
            auto* mt = mOwner.isValid() ? scene.morphTag(mOwner) : nullptr;
            if (!mt) return {false, "Entity has no MorphTag"};
            const MorphTag before = *mt;
            const std::string& m = *CommandBus::getArg<std::string>(args, "mode");
            if (m == "edit") {
                scene.enterMorphEditSession(mOwner);
            } else {
                if (mt->editSession.active) scene.exitMorphEditSession(mOwner);
                if (m == "solve") mt->mode = MorphMode::Solve;
                else mt->mode = MorphMode::Modelling;
            }
            if (const auto* ap = CommandBus::getArg<u32>(args, "activePose"); ap && *ap < mt->poses.size()) {
                mt->activePoseIndex = *ap;
            }
            const MorphTag after = *mt;
            const Guid128 ownerGuid = scene.guids()[scene.toDense(mOwner)];
            HistoryCustomOp op{};
            op.approxBytes = 512u;
            op.undoFn = [&scene, ownerGuid, before]() {
                if (EntityId eid = scene.findByGuid(ownerGuid); eid.isValid()) { scene.ensureMorphTag(eid) = before; scene.markCadDirty(); }
            };
            op.redoFn = [&scene, ownerGuid, after]() {
                if (EntityId eid = scene.findByGuid(ownerGuid); eid.isValid()) { scene.ensureMorphTag(eid) = after; scene.markCadDirty(); }
            };
            scene.commitHistory(HistoryEntry{"Set Morph Mode", {std::move(op)}});
            scene.markCadDirty();
            return {true, "Updated Morph mode", mOwner};
        });

    bus.registerCommand(
        {"morph.setInterp", "Set MorphTag pose interpolation (linear/arc/spline)",
         {{"poseIndex", ArgType::UInt32, true}, {"interp", ArgType::String, true}, {"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            if (!target.isValid() || !scene.isAlive(target)) return {false, "Entity not alive"};
            const EntityId mOwner = scene.resolveMorphOwner(target);
            auto* mt = mOwner.isValid() ? scene.morphTag(mOwner) : nullptr;
            if (!mt) return {false, "Entity has no MorphTag"};
            const MorphTag before = *mt;
            const std::string& s = *CommandBus::getArg<std::string>(args, "interp");
            const MorphInterp mi = (s == "arc") ? MorphInterp::Arc : (s == "spline" ? MorphInterp::Spline : MorphInterp::Linear);
            if (!mt->setPoseInterp(*CommandBus::getArg<u32>(args, "poseIndex"), mi)) return {false, "Pose index out of range"};
            const MorphTag after = *mt;
            const Guid128 ownerGuid = scene.guids()[scene.toDense(mOwner)];
            HistoryCustomOp op{};
            op.approxBytes = 512u;
            op.undoFn = [&scene, ownerGuid, before]() {
                if (EntityId eid = scene.findByGuid(ownerGuid); eid.isValid()) { scene.ensureMorphTag(eid) = before; scene.markCadDirty(); }
            };
            op.redoFn = [&scene, ownerGuid, after]() {
                if (EntityId eid = scene.findByGuid(ownerGuid); eid.isValid()) { scene.ensureMorphTag(eid) = after; scene.markCadDirty(); }
            };
            scene.commitHistory(HistoryEntry{"Set Morph Interp", {std::move(op)}});
            scene.markCadDirty();
            return {true, "Updated Morph interpolation", mOwner};
        });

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

            auto commitPhysUndo = [&](const std::string& label) {
                const std::optional<SplinePhysicsTag> afterTag = scene.physicsTag(target) ? std::optional<SplinePhysicsTag>(*scene.physicsTag(target)) : std::nullopt;
                const std::optional<SplineNodeData> afterSpline = (splineSrc.isValid() && scene.splineData(splineSrc)) ? std::optional<SplineNodeData>(*scene.splineData(splineSrc)) : std::nullopt;
                HistoryCustomOp op{};
                op.approxBytes = 1024u;
                op.undoFn = [&scene, targetGuid, srcGuid, beforeTag, beforeSpline]() {
                    if (EntityId eid = scene.findByGuid(targetGuid); eid.isValid()) {
                        if (beforeTag) scene.ensurePhysicsTag(eid) = *beforeTag;
                        else scene.removePhysicsTag(eid);
                    }
                    if (beforeSpline && srcGuid.isValid()) {
                        if (EntityId sid = scene.findByGuid(srcGuid); sid.isValid()) scene.setSplineData(sid, *beforeSpline, false);
                    }
                    scene.markCadDirty();
                };
                op.redoFn = [&scene, targetGuid, srcGuid, afterTag, afterSpline]() {
                    if (EntityId eid = scene.findByGuid(targetGuid); eid.isValid()) {
                        if (afterTag) scene.ensurePhysicsTag(eid) = *afterTag;
                        else scene.removePhysicsTag(eid);
                    }
                    if (afterSpline && srcGuid.isValid()) {
                        if (EntityId sid = scene.findByGuid(srcGuid); sid.isValid()) scene.setSplineData(sid, *afterSpline, false);
                    }
                    scene.markCadDirty();
                };
                scene.commitHistory(HistoryEntry{label, {std::move(op)}});
            };

            if (const auto* rem = CommandBus::getArg<bool>(args, "remove"); rem && *rem) {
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
            // Parse optional analytic colliders JSON array before mutating
            std::optional<std::vector<PhysicsCollider>> parsedColliders;
            if (const auto* colStr = CommandBus::getArg<std::string>(args, "colliders"); colStr && !colStr->empty()) {
                std::vector<PhysicsCollider> cols;
                auto extractVec3 = [](const std::string& objStr, const char* key, Vec3d& out) -> bool {
                    const size_t k = objStr.find(std::string("\"") + key + "\"");
                    if (k == std::string::npos) return false;
                    const size_t lb = objStr.find('[', k);
                    const size_t rb = (lb != std::string::npos) ? objStr.find(']', lb) : std::string::npos;
                    if (lb == std::string::npos || rb == std::string::npos) return false;
                    f64 vals[3] = {0, 0, 0};
                    int cnt = 0;
                    const char* cur = objStr.c_str() + lb + 1;
                    const char* end = objStr.c_str() + rb;
                    while (cur < end && cnt < 3) {
                        while (cur < end && (*cur == ' ' || *cur == ',' || *cur == '\t')) ++cur;
                        char* next = nullptr;
                        const f64 v = std::strtod(cur, &next);
                        if (next == cur) break;
                        vals[cnt++] = v;
                        cur = next;
                    }
                    if (cnt < 3) return false;
                    out = {vals[0] * 0.001, vals[1] * 0.001, vals[2] * 0.001};
                    return true;
                };
                auto extractNum = [](const std::string& objStr, const char* key, f64& out) -> bool {
                    const size_t k = objStr.find(std::string("\"") + key + "\"");
                    if (k == std::string::npos) return false;
                    const size_t colon = objStr.find(':', k);
                    if (colon == std::string::npos) return false;
                    char* next = nullptr;
                    const f64 v = std::strtod(objStr.c_str() + colon + 1, &next);
                    if (next == objStr.c_str() + colon + 1 || !std::isfinite(v)) return false;
                    out = v;
                    return true;
                };
                size_t p = 0;
                while ((p = colStr->find('{', p)) != std::string::npos) {
                    const size_t q = colStr->find('}', p);
                    if (q == std::string::npos) break;
                    const std::string item = colStr->substr(p, q - p + 1);
                    p = q + 1;
                    f64 radMm = 0.0;
                    if (!extractNum(item, "radius", radMm) || radMm <= 0.0) continue;
                    PhysicsCollider col{};
                    col.radius = radMm * 0.001;
                    if (item.find("\"capsule\"") != std::string::npos) {
                        col.kind = PhysicsCollider::Kind::Capsule;
                        if (extractVec3(item, "a", col.a) && extractVec3(item, "b", col.b)) cols.push_back(col);
                    } else if (item.find("\"sphere\"") != std::string::npos) {
                        col.kind = PhysicsCollider::Kind::Sphere;
                        if (extractVec3(item, "center", col.a)) cols.push_back(col);
                    }
                }
                parsedColliders = std::move(cols);
            }

            auto& pt = scene.ensurePhysicsTag(target);
            if (const auto* en = CommandBus::getArg<bool>(args, "enabled")) pt.enabled = *en;
            if (args.contains("defaultMass"))     pt.vertexMass   = std::clamp(readDouble(args, "defaultMass", pt.vertexMass), 0.0, 1000.0);
            if (const auto* g = CommandBus::getArg<Vec3d>(args, "gravity")) pt.gravity = *g;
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
            if (pt.enabled && !pt.initialized && splineSrc.isValid()) {
                if (const auto* sd = scene.splineData(splineSrc)) pt.resetFromCage(sd->cage);
            }
            commitPhysUndo("Configure Spline Physics");
            return {true, "Updated SplinePhysicsTag", target};
        });

    bus.registerCommand(
        {"physics.bindCollider", "Bind a scene entity as dynamic sphere collider on a SplinePhysicsTag",
         {{"collider", ArgType::EntityId, true}, {"entity", ArgType::EntityId, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            EntityId target = scene.selectedEntity();
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) target = *e;
            const EntityId col = *CommandBus::getArg<EntityId>(args, "collider");
            if (!target.isValid() || !scene.isAlive(target) || !col.isValid() || !scene.isAlive(col)) return {false, "Invalid entity"};
            auto& pt = scene.ensurePhysicsTag(target);
            const Guid128 cg = scene.guids()[scene.toDense(col)];
            if (std::find(pt.colliderEntityGuids.begin(), pt.colliderEntityGuids.end(), cg) == pt.colliderEntityGuids.end()) {
                pt.colliderEntityGuids.push_back(cg);
            }
            return {true, "Bound physics collider", target};
        });

    bus.registerCommand(
        {"scene.setShading", "Set scene saved shading mode (0..8 or solid/solid-wire/solid-isoparms/wire/isoparms/off/render/render-wire/render-isoparms)",
         {{"mode", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string& s = *CommandBus::getArg<std::string>(args, "mode");
            u8 m = 2u;
            if (s == "solid" || s == "0")                     m = 0u;
            else if (s == "solid-wire" || s == "1")           m = 1u;
            else if (s == "solid-isoparms" || s == "2")       m = 2u;
            else if (s == "wire" || s == "wireframe" || s == "3") m = 3u;
            else if (s == "isoparms" || s == "4")             m = 4u;
            else if (s == "off" || s == "5")                  m = 5u;
            else if (s == "render" || s == "6")               m = 6u;
            else if (s == "render-wire" || s == "7")          m = 7u;
            else if (s == "render-isoparms" || s == "8")      m = 8u;
            else return {false, "Unknown shading mode: " + s};
            scene.setSavedShadingMode(m);
            return {true, "Set shading mode " + s};
        });

    bus.registerCommand(
        {"material.create", "Create a new PBR material with optional name and params object",
         {{"name", ArgType::String, false}, {"params", ArgType::Any, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            MaterialRecord m{};
            m.uid   = scene.allocateFreshGuid();
            m.name  = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : ("mat" + std::to_string(scene.materials().size()));
            if (const auto* pj = CommandBus::getArg<std::string>(args, "params"); pj && !pj->empty()) {
                // Strictly validate every top-level key & numeric range before mutating scene.
                const std::string& src = *pj;
                size_t p = 0;
                auto skipWs = [&]() {
                    while (p < src.size() && std::isspace(static_cast<unsigned char>(src[p]))) ++p;
                };
                skipWs();
                if (p >= src.size() || src[p] != '{') return {false, "material.create params must be a JSON object"};
                ++p;
                skipWs();
                while (p < src.size() && src[p] != '}') {
                    if (src[p] != '"') return {false, "Invalid JSON key in material.create params"};
                    ++p;
                    std::string key;
                    while (p < src.size() && src[p] != '"') {
                        if (src[p] == '\\' && p + 1 < src.size()) { ++p; key.push_back(src[p++]); }
                        else key.push_back(src[p++]);
                    }
                    if (p >= src.size() || src[p] != '"') return {false, "Unterminated key in material.create params"};
                    ++p;
                    skipWs();
                    if (p >= src.size() || src[p] != ':') return {false, "Expected ':' in material.create params"};
                    ++p;
                    skipWs();
                    const char* numStart = src.c_str() + p;
                    char* numEnd = nullptr;
                    const f64 v = std::strtod(numStart, &numEnd);
                    if (!numEnd || numEnd == numStart || !std::isfinite(v)) {
                        return {false, "Invalid numeric value for material parameter: " + key};
                    }
                    p = static_cast<size_t>(numEnd - src.c_str());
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
                    skipWs();
                    if (p < src.size() && src[p] == ',') { ++p; skipWs(); }
                    else if (p < src.size() && src[p] != '}') return {false, "Expected ',' or '}' in material.create params"};
                }
            }
            const u32 idx = scene.addMaterialWithUndo(std::move(m));
            const std::string uidHex = scene.materials()[idx].uid.toHex();
            std::string escapedName;
            escapedName.reserve(scene.materials()[idx].name.size() + 2);
            for (char c : scene.materials()[idx].name) {
                if (c == '"') escapedName += "\\\"";
                else if (c == '\\') escapedName += "\\\\";
                else escapedName.push_back(c);
            }
            return {true, "{\"id\":" + std::to_string(idx) + ",\"uid\":\"" + uidHex +
                          "\",\"material\":\"" + uidHex + "\",\"name\":\"" + escapedName + "\"}"};
        });

    bus.registerCommand(
        {"scene.listMaterials", "List all scene materials (index, name, HSL, rough, metal, opac)", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[";
            const auto& mats = scene.materials();
            for (size_t i = 0; i < mats.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "{\"index\":" << i << ",\"name\":\"" << mats[i].name
                    << "\",\"h\":" << mats[i].h << ",\"s\":" << mats[i].s << ",\"l\":" << mats[i].l
                    << ",\"rough\":" << mats[i].rough << ",\"metal\":" << mats[i].metal << ",\"opac\":" << mats[i].opac << "}";
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.selection", "Report currently selected entity IDs and GUIDs", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            const auto sel = scene.selectedEntities();
            std::ostringstream oss;
            oss << "[";
            for (size_t i = 0; i < sel.size(); ++i) {
                if (i > 0) oss << ",";
                const u32 sl = scene.toDense(sel[i]);
                oss << "{\"id\":" << sel[i].raw << ",\"guid\":\"" << scene.guids()[sl].toHex()
                    << "\",\"name\":\"" << scene.names()[sl] << "\"}";
            }
            oss << "]";
            return {true, oss.str()};
        });

    registerCanonicalFrameAiCommands(bus, scene, meshes, clipboard, plugins, std::move(viewport));
}

} // namespace frame::editor
