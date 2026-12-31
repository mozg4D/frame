#include "editor/frame_ai_bridge.hpp"

#include "core/job_system.hpp"
#include "core/text_encoding.hpp"
#include "editor/author_contract.hpp"
#include "editor/command_service.hpp"
#include "editor/history_edit.hpp"
#include "editor/host_effects.hpp"
#include "editor/frame_ai_json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace frame::editor {

namespace {

using namespace argument;
using namespace ai_protocol;

// Escape sequences can represent isolated UTF-16 units in Scene Doc text.
// Count affected string leaves during parsing. Validate only those requests,
// after tool selection and before a batch can mutate the document.
bool documentUnitTarget(std::string_view name, const FrameValue* args, const FrameValue* leaf) {
    if (!args || leaf->kind != FrameValue::Kind::String) return false;
    if (name == "docs.search") return leaf == args->findKey("query");
    if (name == "docs.replace" && leaf == args->findKey("expected")) return true;
    return (name == "docs.replace" || name == "docs.create" || name == "docs.update") &&
           leaf == args->findKey("text");
}

// JSON only accepts isolated units in Scene Doc text. Their WTF-8
// representation is unambiguous after strict validation of source UTF-8.
bool hasDocumentUnit(const FrameValue& value) {
    if (value.kind == FrameValue::Kind::String) {
        const auto& s = value.strVal;
        for (auto at = s.find('\xed'); at != std::string::npos; at = s.find('\xed', at + 1))
            if (at + 2 < s.size() && (s[at + 1] & 0xe0) == 0xa0) return true;
    }
    for (const auto& v : value.arrayVal) if (hasDocumentUnit(v)) return true;
    for (const auto& [_, v] : value.objectVal) if (hasDocumentUnit(v)) return true;
    return false;
}

bool validDocumentUnits(const FrameValue& root, uint32_t isolated) {
    const auto count = [](const FrameValue& call) {
        u32 accepted = 0;
        const auto* tool = call.findKey("tool");
        if (!tool) tool = call.findKey("name");
        if (const auto* args = call.findKey("args"); args && tool)
            for (const auto& entry : args->objectVal)
                if (documentUnitTarget(tool->strVal, args, &entry.second) && hasDocumentUnit(entry.second)) ++accepted;
        return accepted;
    };
    const auto* op = root.findKey("op");
    if (!op) return false;
    const FrameValue* list = nullptr;
    if (op->strVal == "call") {
        const auto* tool = root.findKey("tool");
        if (!tool) tool = root.findKey("name");
        if (!tool || tool->strVal != "api.batch") return count(root) == isolated;
        if (const auto* args = root.findKey("args")) list = args->findKey("commands");
    } else if (op->strVal == "batch" || op->strVal == "api.batch") {
        list = root.findKey("commands");
        if (!list) list = root.findKey("calls");
    }
    u32 accepted = 0;
    if (list) for (const auto& call : list->arrayVal) accepted += count(call);
    return accepted == isolated;
}

using ai_detail::jsonEscapeStr;

// Only protocol discovery needs a JSON Schema. Walk the immutable rules
// directly into the client's output stream. Nothing is cached or re-parsed.
std::ostream& operator<<(std::ostream& out, const Rule& rule) {
    out << '{';
    bool first = true;
    const auto key = [&](std::string_view name) {
        if (!first) out << ',';
        first = false;
        out << '"' << name << "\":";
    };
    if (rule.type != Type::Any) {
        key("type");
        if (rule.alternate == Type::Any) out << '"' << typeName(rule.type) << '"';
        else out << "[\"" << typeName(rule.type) << "\",\"" << typeName(rule.alternate) << "\"]";
    }
    if (rule.type == Type::Object) {
        key("properties");
        out << '{';
        bool comma = false;
        for (const auto& field : rule.properties) {
            if (comma) out << ',';
            out << jsonEscapeStr(field.name) << ':' << *field.rule;
            comma = true;
        }
        out << '}';
        key("additionalProperties");
        out << (rule.open ? "true" : "false");
        bool required = false;
        for (const auto& field : rule.properties) if (field.required) {
            if (!required) { key("required"); out << '['; }
            else out << ',';
            out << jsonEscapeStr(field.name);
            required = true;
        }
        if (required) out << ']';
    }
    if (rule.item) { key("items"); out << *rule.item; }
    if (!rule.tokens.empty()) {
        key("enum");
        out << '[';
        for (size_t i = 0; i < rule.tokens.size(); ++i) {
            if (i) out << ',';
            out << jsonEscapeStr(rule.tokens[i]);
        }
        out << ']';
    }
    if (!rule.choices.empty()) {
        key("anyOf");
        out << '[';
        for (size_t i = 0; i < rule.choices.size(); ++i) {
            if (i) out << ',';
            out << *rule.choices[i];
        }
        out << ']';
    }
    const bool array = rule.type == Type::Array || rule.alternate == Type::Array;
    const auto bound = [&](std::string_view name, double v) {
        if (!std::isfinite(v)) return;
        key(name);
        char text[64];
        const auto result = std::to_chars(text, text + sizeof(text), v);
        out.write(text, result.ptr - text);
    };
    if (rule.maxCount != Rule::unbounded) bound(array ? "maxItems" : "maxLength", rule.maxCount);
    if (rule.minCount != Rule::unbounded) bound(array ? "minItems" : "minLength", rule.minCount);
    bound(rule.exclusiveHigh ? "exclusiveMaximum" : "maximum", rule.high);
    bound(rule.exclusiveLow ? "exclusiveMinimum" : "minimum", rule.low);
    return out << '}';
}


const char* argTypeName(ArgType t) {
    switch (t) {
    case ArgType::Bool:           return "bool";
    case ArgType::Int:            return "int";
    case ArgType::Double:         return "number";
    case ArgType::UInt32:         return "u32";
    case ArgType::String:         return "string";
    case ArgType::Vec3d:          return "vec3";
    case ArgType::Mat4d:          return "mat4";
    case ArgType::EntityId:       return "entity";
    case ArgType::EntityList:     return "entity[]";
    case ArgType::TransformDelta: return "transformDelta";
    case ArgType::Material:       return "material";
    default:                      return "any";
    }
}

const char* jsonSchemaTypeName(ArgType t) {
    switch (t) {
    case ArgType::Bool:           return "boolean";
    case ArgType::Int:
    case ArgType::UInt32:         return "integer";
    case ArgType::Double:         return "number";
    case ArgType::String:
    case ArgType::EntityId:       return "string";
    case ArgType::Vec3d:
    case ArgType::Mat4d:
    case ArgType::EntityList:     return "array";
    case ArgType::Material:       return "object";
    default:                      return nullptr;
    }
}

bool bindArgument(const FrameValue& jv, ArgType expected, const SceneStore& scene, CommandArg& out,
                     bool legacy = false) {
    const auto readFiniteNumber = [](const FrameValue& v, f64& outNum) -> bool {
        if (v.kind == FrameValue::Kind::Double) {
            if (!std::isfinite(v.dblVal)) return false;
            outNum = v.dblVal;
            return true;
        }
        if (v.kind == FrameValue::Kind::Int) {
            outNum = static_cast<f64>(v.intVal);
            return true;
        }
        return false;
    };
    auto resolveEntity = [&](const FrameValue& v, EntityId& outId) -> bool {
        if (v.kind == FrameValue::Kind::Null) {
            outId = EntityId::invalid();
            return true;
        }
        if (v.kind == FrameValue::Kind::Int) {
            if (v.intVal < 0 || v.intVal > 4294967295ll) return false;
            outId = EntityId{static_cast<u32>(v.intVal)};
            return true;
        }
        if (v.kind == FrameValue::Kind::Double) {
            if (!std::isfinite(v.dblVal) || v.dblVal < 0.0 || v.dblVal > 4294967295.0 || std::trunc(v.dblVal) != v.dblVal) return false;
            outId = EntityId{static_cast<u32>(v.dblVal)};
            return true;
        }
        if (v.kind == FrameValue::Kind::String) {
            if (v.strVal.empty()) {
                outId = EntityId::invalid();
                return true;
            }
            if (auto g = Guid128::fromHex(v.strVal)) {
                outId = scene.findByGuid(*g);
                return outId.isValid();
            }
            {
                // Decimal handle strings must not wrap or accept signs/whitespace.
                u64 raw = 0;
                bool decimal = true;
                for (char digit : v.strVal) {
                    if (digit < '0' || digit > '9' || raw > (4294967295ull - static_cast<u64>(digit - '0')) / 10ull) {
                        decimal = false; break;
                    }
                    raw = raw * 10u + static_cast<u64>(digit - '0');
                }
                if (decimal) {
                    EntityId cand{static_cast<u32>(raw)};
                    if (scene.isAlive(cand)) { outId = cand; return true; }
                    // A deleted public ID must not retarget an unrelated
                    // owner whose display name happens to be those digits.
                    if (!legacy) return false;
                }
            }
            for (u32 i = 0; i < scene.count(); ++i) {
                if (scene.names()[i] == v.strVal) {
                    outId = scene.entityIds()[i];
                    return true;
                }
            }
        }
        return false;
    };

    switch (expected) {
    case ArgType::Bool:
        if (jv.kind != FrameValue::Kind::Bool) return false;
        out = jv.boolVal;
        return true;
    case ArgType::Int:
        if (jv.kind == FrameValue::Kind::Int) { out = jv.intVal; return true; }
        if (jv.kind != FrameValue::Kind::Double || !std::isfinite(jv.dblVal) || std::trunc(jv.dblVal) != jv.dblVal ||
            jv.dblVal < -9223372036854775808.0 || jv.dblVal >= 9223372036854775808.0) return false;
        out = static_cast<i64>(jv.dblVal);
        return true;
    case ArgType::Double: {
        f64 d = 0.0;
        if (!readFiniteNumber(jv, d)) return false;
        out = d;
        return true;
    }
    case ArgType::UInt32:
        if (jv.kind == FrameValue::Kind::Int) {
            if (jv.intVal < 0 || jv.intVal > 4294967295ll) return false;
            out = static_cast<u32>(jv.intVal);
            return true;
        }
        if (jv.kind != FrameValue::Kind::Double || !std::isfinite(jv.dblVal) || jv.dblVal < 0.0 ||
            jv.dblVal > 4294967295.0 || std::trunc(jv.dblVal) != jv.dblVal) return false;
        out = static_cast<u32>(jv.dblVal);
        return true;
    case ArgType::String:
        if (jv.kind == FrameValue::Kind::String) { out = jv.strVal; return true; }
        return false;
    case ArgType::Vec3d: {
        if (jv.kind != FrameValue::Kind::Array || jv.arrayVal.size() != 3) return false;
        f64 x = 0.0, y = 0.0, z = 0.0;
        if (!readFiniteNumber(jv.arrayVal[0], x) || !readFiniteNumber(jv.arrayVal[1], y) || !readFiniteNumber(jv.arrayVal[2], z)) return false;
        out = Vec3d{x, y, z};
        return true;
    }
    case ArgType::Mat4d: {
        if (jv.kind != FrameValue::Kind::Array || jv.arrayVal.size() != 16) return false;
        Mat4d m{};
        for (int i = 0; i < 16; ++i) {
            if (!readFiniteNumber(jv.arrayVal[i], m.m[i])) return false;
        }
        out = m;
        return true;
    }
    case ArgType::EntityId: {
        EntityId id{};
        if (!resolveEntity(jv, id)) return false;
        out = id;
        return true;
    }
    case ArgType::EntityList: {
        if (jv.kind != FrameValue::Kind::Array) return false;
        std::vector<EntityId> list;
        list.reserve(jv.arrayVal.size());
        for (const auto& el : jv.arrayVal) {
            EntityId id{};
            if (!resolveEntity(el, id) || !id.isValid()) return false;
            list.push_back(id);
        }
        out = std::move(list);
        return true;
    }
    case ArgType::Material: {
        if (jv.kind != FrameValue::Kind::Object) return false;
        MaterialRecord m{};
        for (const auto& [k, v] : jv.objectVal) {
            if (k == "name") {
                if (v.kind != FrameValue::Kind::String) return false;
                m.name = v.strVal;
            } else if (k == "uid") {
                if (v.kind != FrameValue::Kind::String) return false;
                if (auto g = Guid128::fromHex(v.strVal)) m.uid = *g;
                else return false;
            } else {
                f64 num = 0.0;
                if (!readFiniteNumber(v, num) || !m.setNumber(k, num)) return false;
            }
        }
        out = std::move(m);
        return true;
    }
    default:
        if (jv.kind == FrameValue::Kind::Null)   { out = std::monostate{}; return true; }
        if (jv.kind == FrameValue::Kind::Bool)   { out = jv.boolVal; return true; }
        if (jv.kind == FrameValue::Kind::Int)    { out = jv.intVal; return true; }
        if (jv.kind == FrameValue::Kind::Double) { if (!std::isfinite(jv.dblVal)) return false; out = jv.dblVal; return true; }
        if (jv.kind == FrameValue::Kind::String) { out = jv.strVal; return true; }
        return false;
    }
}

// The parsed request is private to this invocation. Record disjoint leaves
// once, then bind just those leaves without copying whole argument trees.
struct BatchLeaf {
    FrameValue* value;
    BatchBinding binding{};
    std::vector<BatchPathSegment> segments;
    BatchLeaf* next = nullptr;
    std::shared_ptr<FrameValue> captured;
};
using BatchRefs = std::vector<BatchLeaf>;
struct BatchStep {
    BatchRefs refs;
    BatchLeaf* pending = nullptr;
    uint32_t lastUse = 0;
    bool ok = false;
    // The legacy pipe exposes the command's printable status and native handle.
    EntityId affectedEntity = EntityId::invalid();
    std::string legacyMessage;
};
struct BatchInput {
    std::span<BatchStep> previous;
    std::span<const BatchLeaf> refs;
};

// The public API checks argument shapes and malformed placeholders before
// the shared command/alias/path checks. Remember the first protocol error
// while walking the request once, without a second token stream.
struct BatchChecks {
    BatchSymbols symbols;
    const char* firstError = nullptr;
    const char* check(Token type, std::string_view value, uint32_t index, bool atomic, bool legacy,
                      BatchBinding* binding = nullptr, std::vector<BatchPathSegment>* segs = nullptr) {
        if (!firstError) {
            if (type == Token::Reference && segs) {
                firstError = symbols.compilePath(value, index, binding, *segs);
            } else {
                firstError = symbols.validate(type, value, index, atomic, binding);
            }
        }
        return legacy ? firstError : nullptr;
    }
};

size_t batchChild(size_t depth, std::string_view key, bool array = false) {
    return depth && batchLiteralPath[depth].empty() == array && batchLiteralPath[depth] == key ? depth + 1 : 0;
}

bool validateRefsRecursive(FrameValue& v, size_t callIdx, BatchChecks& checks,
                           bool legacy, std::string& outErr, BatchRefs& refs, size_t depth) {
    if (depth == std::size(batchLiteralPath)) return true;
    std::string_view spec;
    if (extractRefSpec(v, spec, legacy)) {
        refs.push_back({&v});
        if (const auto* error = checks.check(Token::Reference, spec, static_cast<uint32_t>(callIdx), false, legacy,
                                             &refs.back().binding, &refs.back().segments)) {
            outErr = error;
            return false;
        }
        return true;
    }
    if (v.kind == FrameValue::Kind::Object && v.findKey("$ref")) {
        outErr = "Malformed batch reference";
        return false;
    }
    if (v.kind == FrameValue::Kind::Array) {
        const size_t next = batchChild(depth, {}, true);
        for (auto& el : v.arrayVal) {
            if (!validateRefsRecursive(el, callIdx, checks, legacy, outErr, refs, next)) return false;
        }
    } else if (v.kind == FrameValue::Kind::Object) {
        for (auto& [k, val] : v.objectVal) {
            if (!validateRefsRecursive(val, callIdx, checks, legacy, outErr, refs, batchChild(depth, k))) return false;
        }
    }
    return true;
}

bool preflightArgumentShape(const FrameValue& value, ArgType type, const SceneStore& scene, bool legacy) {
    std::string_view ref;
    if (extractRefSpec(value, ref, legacy)) return true;
    const auto entityShape = [](const FrameValue& entity, bool allowNull) {
        if (entity.kind == FrameValue::Kind::String) return allowNull || !entity.strVal.empty();
        if (entity.kind == FrameValue::Kind::Null) return allowNull;
        if (entity.kind == FrameValue::Kind::Int) return entity.intVal >= 0 && entity.intVal <= 4294967295ll;
        return entity.kind == FrameValue::Kind::Double && std::isfinite(entity.dblVal) &&
               entity.dblVal >= 0 && entity.dblVal <= 4294967295.0 && std::trunc(entity.dblVal) == entity.dblVal;
    };
    if (type == ArgType::EntityId) return entityShape(value, true);
    if (type == ArgType::EntityList || type == ArgType::Vec3d || type == ArgType::Mat4d) {
        if (value.kind != FrameValue::Kind::Array) return false;
        if (type == ArgType::Vec3d && value.arrayVal.size() != 3) return false;
        if (type == ArgType::Mat4d && value.arrayVal.size() != 16) return false;
        for (const auto& item : value.arrayVal) {
            if (extractRefSpec(item, ref, legacy)) continue;
            if (type == ArgType::EntityList) {
                if (!entityShape(item, false)) return false;
            } else if (item.kind != FrameValue::Kind::Int &&
                       (item.kind != FrameValue::Kind::Double || !std::isfinite(item.dblVal))) return false;
        }
        return true;
    }
    // The parser admitted the JSON shape. Do not serialize an arbitrary
    // record array once here and again after binding the actual inputs.
    if (type == ArgType::Any) return true;
    CommandArg converted{};
    return bindArgument(value, type, scene, converted);
}

// Interpret only the schema vocabulary used by the portable registry. The
// browser consumes these same descriptors synchronously before FIFO admission.
bool validateArguments(const Rule& schema, const FrameValue* args, std::string& error,
                       bool placeholders = false, bool legacy = false) {
    static const FrameValue empty = [] { FrameValue v; v.kind = FrameValue::Kind::Object; return v; }();
    return argument::validate(schema, JsonInput{args ? *args : empty, placeholders, legacy}, error);
}

bool acceptsHandleList(Operation op) {
    return op == Operation::Select || op == Operation::Duplicate;
}

const Rule* commandInputSchema(std::string_view name, bool legacy) {
    const auto* spec = publicCommand(name);
    if (!spec) return nullptr;
    // The internal batch protocol accepts native value types and handles.
    if (legacy && (spec->result == ResultType::Handler || acceptsHandleList(spec->operation))) return nullptr;
    return spec->input;
}

bool dataTool(std::string_view name) {
    const auto* spec = publicCommand(name);
    return spec && spec->has(command::Authoring);
}

// Some direct desktop clients still send native Morph action names and
// JSON-encoded weights. Normalize that transport before the public contract.
// CapturePose and DeletePose have distinct host effects and retain their
// names. Public batches accept only canonical arguments.
const Rule& nativeMorphInput() {
    static const auto& shape = *publicCommand(Operation::MorphEdit)->input;
    static const auto tokens = [] {
        auto actions = shape.find("action")->tokens;
        std::vector<std::string_view> result(actions.begin(), actions.end());
        result.insert(result.end(), {"addtag", "newpose", "capturepose", "addpose", "setmode", "renamepose",
            "rename", "deletepose", "delete", "setweight", "weights", "values", "setinterp", "interpolation"});
        return result;
    }();
    static const Rule actions{.tokens = tokens};
    static const auto fields = [] {
        std::vector<Property> result(shape.properties.begin(), shape.properties.end());
        for (auto& prop : result) if (prop.name == "action") prop.rule = &actions;
        return result;
    }();
    static const Rule input{.type = Type::Object, .properties = fields};
    return input;
}

bool decodeNativeMorph(FrameValue* args) {
    if (!args) return true;
    if (auto* action = args->findKeyMut("action"))
        for (auto& c : action->strVal) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    if (auto* values = args->findKeyMut("values"); values && values->kind == FrameValue::Kind::String) {
        FrameValue weights;
        if (!JsonParser(values->strVal).parse(weights) || weights.kind != FrameValue::Kind::Object) return false;
        *values = std::move(weights);
    }
    return true;
}

// Direct native calls also expose named FrameFields and single-record writes.
// Mixed inputs must not turn an invalid canonical write into a legacy edit.
bool nativeDataForm(const CommandSchema& command, const Rule& schema, const FrameValue* args) {
    const auto& name = command.name;
    if (!args) return name == "fields.list";
    if (args->kind != FrameValue::Kind::Object) return false;
    const auto isString = [&](std::string_view key) {
        const auto* field = args->findKey(key);
        return field && field->kind == FrameValue::Kind::String;
    };
    const bool named = (name == "fields.read" || name == "fields.write") && isString("name");
    const bool single = name == "authorData.replace" && isString("id") && isString("payload");
    if (name != "fields.list" && !named && !single) return false;
    // Every member must be declared only by the native extension.
    for (const auto& [key, value] : args->objectVal) {
        if (schema.find(key) || std::none_of(command.params.begin(), command.params.end(),
                [&](const auto& p) { return p.name == key; })) return false;
    }
    return true;
}

// Read only the requested paths while borrowed inspection rows are still
// current. Repeated references share storage until the last consumer. A
// missing path fails at its own command, never during an earlier mutation.
void captureFields(BatchStep& source, const reply::Data& data, bool legacy) {
    if (!source.pending) return;
    std::unordered_map<std::string_view, std::shared_ptr<FrameValue>> captured;
    FrameValue row;
    const auto readLazyKey = [&](const FrameValue* p, std::string_view seg, FrameValue& out) -> bool {
        const auto* rows = data.rows(p);
        if (!rows) return false;
        size_t index = 0;
        while (index < rows->count && rows->key(index) != seg) ++index;
        if (index == rows->count) { out = {}; return false; }
        out = {};
        rows->read(index, out);
        return true;
    };
    const auto readLazyItem = [&](const FrameValue* p, size_t index, FrameValue& out) -> bool {
        const auto* rows = data.rows(p);
        if (!rows) return false;
        if (index >= rows->count) { out = {}; return false; }
        out = {};
        rows->read(index, out);
        return true;
    };
    for (auto* p = std::exchange(source.pending, nullptr); p; p = p->next) {
        std::string_view spec;
        if (!extractRefSpec(*p->value, spec, legacy)) continue;
        const auto length = p->binding.keyLength;
        auto path = length < spec.size() ? spec.substr(length + 1) : std::string_view{};
        std::span<const BatchPathSegment> segs = p->segments;
        if (legacy && !segs.empty() && path.starts_with("value.")) {
            path.remove_prefix(6);
            segs = segs.subspan(1);
        }
        if (legacy && (path == "message" || (source.affectedEntity.isValid() &&
            (path.empty() || path == "entity" || path == "id")))) continue;
        auto [it, added] = captured.try_emplace(path);
        if (added) {
            const FrameValue* value = &data.root;
            bool ok = true;
            for (const auto& seg : segs) {
                if (!value) { ok = false; break; }
                value = data.resolve(value);
                if (!value) { ok = false; break; }
                if (value->kind == FrameValue::Kind::Object && data.rows(value)) {
                    if (!readLazyKey(value, spec.substr(seg.offset, seg.length), row)) { ok = false; break; }
                    value = &row;
                } else if (value->kind == FrameValue::Kind::Array && data.rows(value)) {
                    if (!(seg.flags & kBatchSegValidArrayIndex) || !readLazyItem(value, seg.arrayIndex, row)) { ok = false; break; }
                    value = &row;
                } else {
                    const BatchPathSegment one[1] = {seg};
                    value = history::resolveCompiledPath(*value, spec, one, row, nullptr);
                    if (!value) { ok = false; break; }
                }
            }
            if (ok && value) {
                value = data.resolve(value);
                if (value) {
                    it->second = std::make_shared<FrameValue>(*value);
                    data.expand(*value, *it->second);
                }
            }
        }
        p->captured = it->second;
    }
}

CommandResult bindBatchRefs(const BatchInput& batch, const SceneStore& scene, bool legacy) {
    auto resolveSingleRef = [&](const BatchLeaf& ref, const BatchStep& prev, std::string_view field, FrameValue& outResolved) -> bool {
        if (legacy && field.starts_with("value.")) field.remove_prefix(6);
        if (legacy && field == "message") {
            outResolved.kind = FrameValue::Kind::String;
            outResolved.strVal = prev.legacyMessage;
            return true;
        }
        if (legacy && (field == "guid" || field == "hash")) {
            if (prev.affectedEntity.isValid() && scene.isAlive(prev.affectedEntity)) {
                outResolved.kind = FrameValue::Kind::String;
                outResolved.strVal = scene.guids()[scene.toDense(prev.affectedEntity)].toHex();
                return true;
            }
        }
        if (legacy && prev.affectedEntity.isValid() && (field.empty() || field == "entity" || field == "id")) {
            outResolved.kind = FrameValue::Kind::Double;
            outResolved.dblVal = static_cast<f64>(prev.affectedEntity.raw);
            return true;
        }
        if (!ref.captured) return false;
        if (ref.captured.use_count() == 1) outResolved = std::move(*ref.captured);
        else outResolved = *ref.captured;
        return true;
    };

    for (const auto& item : batch.refs) {
        const auto [index, length] = item.binding;
        if (!length) continue; // already bound to a public scalar
        auto* leaf = item.value;
        std::string_view ref;
        if (!extractRefSpec(*leaf, ref, legacy)) return {false, "Malformed batch reference", {}, "INVALID_ARGUMENT"};
        if (index >= batch.previous.size() || !batch.previous[index].ok)
            return {false, "Unknown batch result: " + std::string(ref.substr(0, length)), {}, "INVALID_ARGUMENT"};
        const auto field = length < ref.size() ? ref.substr(length + 1) : std::string_view{};
        FrameValue resolved;
        if (!resolveSingleRef(item, batch.previous[index], field, resolved))
            return {false, "Unknown batch result path: " + std::string(ref), {}, "INVALID_ARGUMENT"};
        *leaf = std::move(resolved);
    }
    return {true, {}};
}

bool preflightBatchCall(FrameValue& callObj,
                        size_t callIdx,
                        const CommandBus& bus,
                        const SceneStore& scene,
                        BatchChecks& checks, BatchRefs& refs, bool atomic, bool legacy,
                        std::string& outErr,
                        bool allowHostCatalog = false) {
    if (callObj.kind != FrameValue::Kind::Object) {
        outErr = "Batch item " + std::to_string(callIdx) + " must be a JSON object";
        return false;
    }
    const FrameValue* toolV = callObj.findKey("tool");
    if (!toolV) toolV = callObj.findKey("name");
    if (!toolV || toolV->kind != FrameValue::Kind::String || (legacy && toolV->strVal.empty())) {
        outErr = "Batch item " + std::to_string(callIdx) + " missing string field 'tool'/'name'";
        return false;
    }
    const std::string& toolName = toolV->strVal;
    for (const auto& [k, _] : callObj.objectVal) {
        if (k != "name" && k != "as" && k != "args" && !(legacy && k == "tool" && !callObj.findKey("name"))) {
            outErr = "Unknown batch item field: " + k;
            return false;
        }
    }
    const auto* foundSchema = bus.schema(toolName);
    const auto* catalogSpec = allowHostCatalog ? publicCommand(toolName) : nullptr;
    if (!foundSchema && !catalogSpec) {
        outErr = "unknown tool: " + toolName;
        return false;
    }
    const auto index = static_cast<uint32_t>(callIdx);
    if (const auto* error = checks.check(Token::Command, toolName, index, atomic, legacy)) {
        outErr = error;
        return false;
    }
    if (const FrameValue* alias = callObj.findKey("as")) {
        if (alias->kind != FrameValue::Kind::String || checks.check(Token::Alias, alias->strVal, index, atomic, legacy)) {
            outErr = "Invalid or duplicate batch result name";
            return false;
        }
    }
    const size_t depth = toolName == batchLiteralPath[0] ? 1 : 0;
    FrameValue* argsV = callObj.findKeyMut("args");
    if (argsV && argsV->kind != FrameValue::Kind::Object) {
        outErr = "Batch item " + std::to_string(callIdx) + ": 'args' must be a JSON object";
        return false;
    }
    if (argsV && argsV->findKey("$ref")) {
        outErr = "Batch references belong inside arguments";
        return false;
    }
    if (const auto* schema = commandInputSchema(toolName, legacy)) {
        return (!argsV || validateRefsRecursive(*argsV, callIdx, checks, legacy, outErr, refs, depth)) &&
               validateArguments(*schema, argsV, outErr, true, legacy);
    }
    if (!foundSchema) {
        outErr = "unknown tool: " + toolName;
        return false;
    }
    if (argsV) {
        // The native batch accepts either form and its own reference syntax.
        // Distinguish the key sets before any prefix can run.
        const auto* keys = legacy && dataTool(toolName) ? commandInputSchema(toolName, false) : nullptr;
        bool canonical = false, extension = false;
        for (auto& [k, v] : argsV->objectVal) {
            const CommandParamSchema* param = nullptr;
            for (const auto& p : foundSchema->params) {
                if (p.name == k) { param = &p; break; }
            }
            if (!param) {
                outErr = "Batch item " + std::to_string(callIdx) + ": unknown parameter '" + k + "' for tool '" + toolName + "'";
                return false;
            }
            if (keys) {
                if (keys->find(k)) canonical = true;
                else extension = true;
                if (canonical && extension) {
                    outErr = "Batch item " + std::to_string(callIdx) + ": mixed canonical and native arguments for '" + toolName + "'";
                    return false;
                }
            }
            if (!validateRefsRecursive(v, callIdx, checks, legacy, outErr, refs, batchChild(depth, k))) return false;
            // Defer only unresolved values, never direct siblings/array shape.
            // Earlier steps may create referenced entities; their existence is
            // checked at dispatch, while direct scalar types are known now.
            if (!preflightArgumentShape(v, param->type, scene, legacy)) {
                outErr = "Batch item " + std::to_string(callIdx) + ": invalid JSON argument type for '" + k + "' in tool '" + toolName + "'";
                return false;
            }
        }
    }
    // Verify all required parameters are present
    for (const auto& p : foundSchema->params) {
        if (p.required && (!argsV || !argsV->findKey(p.name))) {
            outErr = "Batch item " + std::to_string(callIdx) + ": missing required parameter '" + p.name + "' for tool '" + toolName + "'";
            return false;
        }
    }
    return true;
}

CommandResult callDeclaredPlugin(CommandBus& bus, SceneStore& scene, const std::string& target,
                                 FrameValue& input);

CommandResult invokeTool(FrameValue* argsV, const std::string& toolName,
                                 CommandBus& bus,
                                 SceneStore& scene,
                                 uint32_t ticket = 0, bool legacy = false,
                                 const BatchInput& batch = {}, bool forwarded = false) {
    const auto* foundSchema = bus.schema(toolName);
    if (!foundSchema) {
        return {false, "Unknown tool: " + toolName, {}, "UNKNOWN_TOOL"};
    }

    if (!batch.refs.empty()) {
        auto bound = bindBatchRefs(batch, scene, legacy);
        if (!bound.ok) return bound;
        for (const auto& ref : batch.refs)
            if (hasDocumentUnit(*ref.value) && !documentUnitTarget(toolName, argsV, ref.value))
                return {false, "Invalid UTF-16 in batch result", {}, "INVALID_ARGUMENT"};
    }

    const auto* spec = commandSpec(toolName);
    const auto* entry = publicCommand(toolName);
    const bool observe = bus.observeApiCommand && !(entry && entry->has(command::Coordination)) && !isReadOnlyToolName(toolName);
    // Borrow every unique owner in request order, including large selections.
    std::vector<std::string_view> targets;
    std::unordered_set<std::string_view> seen;
    const auto hint = [&](const FrameValue* v) {
        if (v && v->kind == FrameValue::Kind::String && seen.insert(v->strVal).second) targets.push_back(v->strVal);
    };
    // Owner lookup belongs to an admitted command. Failed lookup publishes
    // the same activity as a handler failure without dispatching a mutation.
    const auto dispatchApi = [&](const CommandArgs& args, const std::string* missingOwner = nullptr) {
        if (observe) {
            if (argsV) {
                hint(argsV->findKey("id"));
                hint(argsV->findKey("owner"));
                for (std::string_view key : {"ids", "writes"}) {
                    if (const auto* input = argsV->findKey(key)) {
                        for (const auto& item : input->arrayVal) {
                            hint(key == "ids" ? &item : item.findKey("owner"));
                        }
                    }
                }
            }
            bus.observeApiCommand(toolName, targets, nullptr);
        }
        const auto reply = legacy && spec && spec->operation == Operation::Duplicate
            ? CommandBus::Reply::Status : CommandBus::Reply::Api;
        auto result = missingOwner ? CommandResult{false, "Object not found: " + *missingOwner, {}, "NOT_FOUND"}
            : forwarded ? bus.forward(toolName, args, reply) : bus.dispatch(toolName, args, ticket, reply);
        if (observe) bus.observeApiCommand(toolName, targets, &result);
        return result;
    };
    // The low-level batch protocol can reference numeric native handles.
    const bool typed = spec && !(legacy && acceptsHandleList(spec->operation));
    const bool create = !legacy && toolName == "scene.create";
    const bool update = !legacy && toolName == "scene.update";
    // Unbound steps already passed the same schema during preflight.
    if (!ticket || !batch.refs.empty()) {
        const auto* schema = !ticket && toolName == "morph.edit" ? &nativeMorphInput() : commandInputSchema(toolName, legacy);
        const bool data = !ticket && schema && entry && entry->has(command::Authoring);
        if (schema && !(data && entry->has(command::NativeFields) && nativeDataForm(*foundSchema, *schema, argsV))) {
            std::string error;
            if (!validateArguments(*schema, argsV, error)) return {false, error, {}, "INVALID_ARGUMENT"};
        }
        // Web checkAuthorIdle also fences data-only reads. Direct native
        // extensions must respect the same editor and gesture ownership.
        if (data && (forwarded ? bus.busy() : bus.service.blocked(bus.busy())))
            return {false, "Finish native authoring work first", {}, "BUSY"};
    }
    // Public admission follows schema validation and precedes both owner
    // lookup and activity. The bus still owns the actual transaction ticket.
    if (!forwarded && !ticket && entry && !entry->has(command::Coordination)) {
        const auto* action = entry->has(command::CloseView) && argsV ? argsV->findKey("action") : nullptr;
        if (bus.service.blocked(entry->operation, bus.busy(), action && action->strVal == "close"))
            return {false, CommandService::busyMessage, {}, "BUSY"};
    }
    CommandArgs cargs;
    if (argsV) {
        if (argsV->kind != FrameValue::Kind::Object) {
            return {false, "Field 'args' must be a JSON object"};
        }
        // Bind public scene owners in editor order, independent of the JSON
        // member order. An empty parent detaches, an empty owner is missing.
        if (create || update) {
            for (std::string_view key : {"id", "parent"}) {
                if (create && key == "id") continue;
                const auto* ref = argsV->findKey(key);
                if (!ref) continue;
                CommandArg owner{};
                if (!bindArgument(*ref, ArgType::EntityId, scene, owner) ||
                    (key == "id" && !std::get<EntityId>(owner).isValid()))
                    return dispatchApi(cargs, &ref->strVal);
                cargs.emplace(key, std::move(owner));
            }
        }
        for (auto& [k, v] : argsV->objectVal) {
            const CommandParamSchema* param = nullptr;
            for (const auto& p : foundSchema->params) {
                if (p.name == k) { param = &p; break; }
            }
            if (!param) {
                return {false, "Unknown parameter '" + k + "' for tool '" + toolName + "'"};
            }
            if ((create || update) && param->type == ArgType::EntityId) continue;
            if ((typed && k == "ids") || (create && k == "inputs")) {
                std::vector<EntityId> ids;
                ids.reserve(v.arrayVal.size());
                for (const auto& ref : v.arrayVal) {
                    if (create || acceptsHandleList(spec->operation)) {
                        CommandArg owner{};
                        if (!bindArgument(ref, ArgType::EntityId, scene, owner) || !std::get<EntityId>(owner).isValid())
                            return dispatchApi(cargs, &ref.strVal);
                        ids.push_back(std::get<EntityId>(owner));
                        continue;
                    }
                    const auto guid = Guid128::fromHex(ref.strVal);
                    const auto id = guid ? scene.findByGuid(*guid) : EntityId::invalid();
                    if (!id.isValid() || ref.strVal.find_first_of("ABCDEF") != std::string::npos)
                        return dispatchApi(cargs, &ref.strVal);
                    ids.push_back(id);
                }
                cargs[k] = std::move(ids);
                continue;
            }
            if (toolName == "plugins.command" && k == "args") {
                if (v.kind != FrameValue::Kind::Object) return {false, "Plugin args must be an object", {}, "INVALID_ARGUMENT"};
                cargs.emplace(k, DeclaredArguments{v.objectVal.empty(), [&bus, &scene, argsV](const std::string& target) {
                    return callDeclaredPlugin(bus, scene, target, *argsV);
                }, &v});
                continue;
            }
            if (toolName == "view.set" && k == "camera") {
                // Keep the decoded numbers typed across dispatch. An invalid
                // shape reaches the same admission check as a direct call.
                std::vector<f64> values;
                if (v.kind == FrameValue::Kind::Array && v.arrayVal.size() <= 27) {
                    values.reserve(v.arrayVal.size());
                    for (const auto& value : v.arrayVal) {
                        if (value.kind == FrameValue::Kind::Int) { values.push_back(static_cast<f64>(value.intVal)); continue; }
                        if (value.kind != FrameValue::Kind::Double) { values.clear(); break; }
                        values.push_back(value.dblVal);
                    }
                }
                cargs[k] = std::move(values);
                continue;
            }
            const bool parent = toolName == "scene.update" && k == "parent";
            if (parent && v.kind != FrameValue::Kind::String)
                return {false, "arguments.parent must be string", {}, "INVALID_ARGUMENT"};
            if (param->type == ArgType::Any &&
                (v.kind == FrameValue::Kind::Array || v.kind == FrameValue::Kind::Object)) {
                cargs.emplace(k, std::ref(v));
                continue;
            }
            CommandArg converted{};
            if (!bindArgument(v, param->type, scene, converted, legacy)) {
                if (parent) return {false, "Object not found: " + v.strVal, {}, "NOT_FOUND"};
                return {false, "Invalid JSON argument type for '" + k + "' in tool '" + toolName + "'"};
            }
            cargs[k] = std::move(converted);
        }
        // UI creation can consume the selection. API creation always uses
        // explicit inputs, including the empty set when they are omitted.
        if (create) cargs.try_emplace("inputs", std::vector<EntityId>{});
    }
    const auto replay = scene.historyReplayRevision();
    auto result = dispatchApi(cargs);
    if (result.ok && spec && spec->result == ResultType::History && !result.value && result.message.empty()) {
        result = CommandResult::data(liveSelectionValue(scene, "object", "objects", {}, scene.historyReplayRevision() != replay),
                                     result.affectedEntity);
    } else if (result.ok && spec && spec->result == ResultType::Selection && !result.value && result.message.empty()) {
        result = CommandResult::data(objectSelectionValue(scene), result.affectedEntity);
    }
    return result;
}

std::string serializeResult(const CommandResult& r, const SceneStore& scene, std::string_view data = {}) {
    std::ostringstream oss;
    oss << "{\"ok\":" << (r.ok ? "true" : "false")
        << ",\"message\":" << jsonEscapeStr(r.message);
    if (!data.empty()) oss << ",\"result\":" << data;
    if (r.code) oss << ",\"code\":" << jsonEscapeStr(r.code);
    if (r.affectedEntity.isValid()) {
        oss << ",\"entity\":" << r.affectedEntity.raw;
        if (scene.isAlive(r.affectedEntity)) {
            oss << ",\"guid\":" << jsonEscapeStr(scene.guids()[scene.toDense(r.affectedEntity)].toHex());
        }
    }
    oss << "}";
    return oss.str();
}

// The parent request already owns a ticket. Validate and bind the target,
// then preserve the plugin response contract at the protocol boundary.
CommandResult callDeclaredPlugin(CommandBus& bus, SceneStore& scene, const std::string& target,
                                 FrameValue& input) {
    auto result = invokeTool(input.findKeyMut("args"), target, bus, scene, 0, false, {}, true);
    if (!result.ok) return {false, std::move(result.message)};
    if (result.value) return result;
    if (target == "scene.duplicate")
        return duplicateStatus(scene.selectionOrder().size(), EntityId::invalid());
    return {true, std::move(result.message)};
}

std::string rejectedInput(LocalCallStatus* local, std::string_view error, const char* code = "INVALID_ARGUMENT",
                          bool reservationFailed = false) {
    if (local) {
        local->errorCode = code;
        local->errorMessage = error;
        if (local->capture) return {};
    }
    std::string out = R"({"ok":false)";
    if (reservationFailed) out += R"(,"atomic":true,"rolledBack":false,"completed":0)";
    return out + ",\"code\":" + jsonEscapeStr(code) + ",\"message\":" + jsonEscapeStr(error) + ",\"results\":[]}";
}

} // namespace

struct ai_detail::BatchSession::Impl {
    CommandBus*             bus               = nullptr;
    SceneStore*             scene             = nullptr;
    HostEffectContext*      effects           = nullptr;
    std::function<bool(std::string_view)> forceHostStep;
    FrameValue              commands{};
    std::vector<BatchStep>  plan;
    std::vector<u32>        admissions;
    FrameValue              rows              = reply::array();
    u32                     ticket            = 0u;
    size_t                  curIndex          = 0u;
    u32                     suspendedRounds   = 0u;
    Decision                decision          = Decision::Next;
    bool                    stopOnError       = true;
    bool                    atomic            = false;
    bool                    legacy            = false;
    bool                    hostExecutesSteps = false;
    bool                    stepSuspended     = false;
    bool                    commitFailed      = false;
    bool                    inRollback        = false;
    bool                    active            = false;

    void releaseTicket() {
        if (ticket && bus) {
            bus->service.close(ticket);
            ticket = 0u;
        }
    }
    ~Impl() {
        if (effects && stepSuspended) effects->clearAll();
        releaseTicket();
    }
};

ai_detail::BatchSession::BatchSession() = default;
ai_detail::BatchSession::~BatchSession() = default;
ai_detail::BatchSession::BatchSession(BatchSession&&) noexcept = default;
ai_detail::BatchSession& ai_detail::BatchSession::operator=(BatchSession&&) noexcept = default;

bool ai_detail::BatchSession::active() const noexcept { return impl_ && impl_->active; }
u32  ai_detail::BatchSession::ticket() const noexcept { return impl_ ? impl_->ticket : 0u; }

void ai_detail::BatchSession::abort() {
    if (!impl_) return;
    if (impl_->scene && impl_->scene->hasActiveTransfer()) impl_->scene->cancelTransfer();
    if (impl_->scene && impl_->scene->inAtomicBatch()) (void)impl_->scene->rollbackAtomicBatch();
    impl_->releaseTicket();
    impl_->active = false;
    impl_.reset();
}

ai_detail::BatchStepResult ai_detail::BatchSession::begin(
    FrameValue commands, bool stopOnError, bool atomic,
    CommandBus& bus, SceneStore& scene,
    bool legacy, bool hostExecutesSteps,
    HostEffectContext* effects,
    std::function<bool(std::string_view)> forceHostStep) {
    abort();
    const auto reject = [&](std::string_view err, const char* code = "INVALID_ARGUMENT", bool resFail = false) {
        BatchStepResult out{};
        out.kind              = BatchStepResult::Kind::Rejected;
        out.atomic            = atomic;
        out.errorCode         = code ? code : "INVALID_ARGUMENT";
        out.errorMessage      = std::string(err);
        out.reservationFailed = resFail;
        return out;
    };
    if (commands.kind != FrameValue::Kind::Array || commands.arrayVal.empty() || commands.arrayVal.size() > UINT32_MAX) {
        return reject("arguments.commands has invalid length");
    }
    if (atomic && !stopOnError) {
        return reject("atomic:true cannot be combined with continueOnError:true");
    }
    if (!legacy && bus.service.blocked(Operation::Batch, bus.busy())) {
        return reject(CommandService::busyMessage, "BUSY");
    }

    auto st = std::make_unique<Impl>();
    st->bus               = &bus;
    st->scene             = &scene;
    st->effects           = effects;
    st->forceHostStep     = std::move(forceHostStep);
    st->commands          = std::move(commands);
    st->stopOnError       = stopOnError;
    st->atomic            = atomic;
    st->legacy            = legacy;
    st->hostExecutesSteps = hostExecutesSteps;
    st->plan.resize(st->commands.arrayVal.size());
    st->admissions.resize(st->commands.arrayVal.size(), 0u);
    st->rows = reply::array(st->commands.arrayVal.size());

    size_t writes = 0u;
    {
        BatchChecks checks;
        for (size_t i = 0u; i < st->commands.arrayVal.size(); ++i) {
            std::string err;
            const bool relaxBusCheck = hostExecutesSteps || static_cast<bool>(st->forceHostStep);
            if (!preflightBatchCall(st->commands.arrayVal[i], i, bus, scene, checks, st->plan[i].refs,
                                    atomic, legacy, err, relaxBusCheck)) {
                return reject(err);
            }
            if (checks.firstError) continue;
            for (auto& leaf : st->plan[i].refs) {
                auto& source = st->plan[leaf.binding.source];
                leaf.next = std::exchange(source.pending, &leaf);
                source.lastUse = static_cast<uint32_t>(i);
            }
            if (relaxBusCheck) {
                const auto& c = st->commands.arrayVal[i];
                const auto* nm = c.findKey("name");
                if (!nm) nm = c.findKey("tool");
                if (nm) {
                    if (const auto* spec = publicCommand(nm->strVal)) {
                        const auto* args = c.findKey("args");
                        const auto* act = spec->has(command::CloseView) && args ? args->findKey("action") : nullptr;
                        st->admissions[i] = commandAdmission(*spec, act && act->kind == FrameValue::Kind::String && act->strVal == "close", false);
                    }
                }
            }
        }
        if (checks.firstError) return reject(checks.firstError);
        writes = checks.symbols.writes;
    }

    st->ticket = bus.service.open(Operation::Batch, static_cast<uint32_t>(st->commands.arrayVal.size()),
                                  atomic, !stopOnError, bus.busy());
    if (!st->ticket) return reject(CommandService::busyMessage, "BUSY");
    if (atomic && !scene.beginAtomicBatch(writes)) {
        st->releaseTicket();
        return reject("Cannot reserve atomic history", "COMMAND_FAILED", true);
    }
    st->active = true;
    impl_ = std::move(st);
    return advance();
}

ai_detail::BatchStepResult ai_detail::BatchSession::advance() {
    auto& st = *impl_;
    auto& bus = *st.bus;
    auto& scene = *st.scene;
    JobSystem batchJobs(1);

    while (st.curIndex < st.commands.arrayVal.size()) {
        const size_t i = st.curIndex;
        auto& c = st.commands.arrayVal[i];
        const auto* command = c.findKey("name");
        if (!command) command = c.findKey("tool");
        auto& step = st.plan[i];

        const bool bounceToHost = st.hostExecutesSteps ||
            (st.forceHostStep && st.forceHostStep(command->strVal));
        if (bounceToHost) {
            FrameValue* argsV = c.findKeyMut("args");
            CommandResult refCheck{true, {}};
            if (!step.refs.empty()) {
                refCheck = bindBatchRefs({std::span(st.plan).first(i), step.refs}, scene, false);
                if (refCheck.ok) {
                    for (const auto& ref : step.refs) {
                        if (hasDocumentUnit(*ref.value) && !documentUnitTarget(command->strVal, argsV, ref.value)) {
                            refCheck = {false, "Invalid UTF-16 in batch result", {}, "INVALID_ARGUMENT"};
                            break;
                        }
                    }
                }
            }
            const bool hadRefs = !step.refs.empty();
            if (!refCheck.ok) {
                for (auto& leaf : step.refs) {
                    *leaf.value = {};
                    leaf.captured.reset();
                }
                const auto* code = refCheck.code ? refCheck.code : "INVALID_ARGUMENT";
                auto item = reply::record({{"index", i}, {"name", command->strVal}, {"ok", false}});
                reply::field(item, "error", reply::record({{"code", code}, {"message", std::move(refCheck.message)}}));
                reply::item(st.rows, std::move(item));
                st.decision = bus.service.step(st.ticket, false);
                step.ok = false;
                ++st.curIndex;
                if (st.decision != Decision::Next) break;
                continue;
            }
            BatchStepResult out{};
            out.kind          = BatchStepResult::Kind::InvokeHost;
            out.index         = static_cast<u32>(i);
            out.name          = command->strVal;
            out.resolvedArgs  = argsV ? *argsV : FrameValue::makeObject();
            out.hasRefBinding = hadRefs;
            out.admission     = st.admissions[i];
            out.atomic        = st.atomic;
            for (auto& leaf : step.refs) {
                *leaf.value = {};
                leaf.captured.reset();
            }
            return out;
        }

        if (st.effects) {
            if (!st.stepSuspended) st.effects->clearStepState();
            st.effects->beginRound();
        }
        CommandResult r = invokeTool(c.findKeyMut("args"), command->strVal, bus, scene, st.ticket, st.legacy,
                                     st.stepSuspended ? BatchInput{} : BatchInput{std::span(st.plan).first(i), step.refs});
        if (!r.ok && isSuspendForHostEffects(r.code) && st.effects && st.effects->hasPendingRequests()) {
            ++st.suspendedRounds;
            if (st.suspendedRounds <= HostEffectContext::kMaxExecRounds) {
                st.stepSuspended = true;
                BatchStepResult out{};
                out.kind   = BatchStepResult::Kind::NeedHostEffects;
                out.index  = static_cast<u32>(i);
                out.name   = command->strVal;
                out.atomic = st.atomic;
                return out;
            }
            r = {false, "Host effect round limit exceeded", {}, "COMMAND_FAILED"};
        }
        st.stepSuspended   = false;
        st.suspendedRounds = 0u;
        for (auto& leaf : step.refs) {
            *leaf.value = {};
            leaf.captured.reset();
            auto& source = st.plan[leaf.binding.source];
            if (st.legacy && source.lastUse == i) std::string{}.swap(source.legacyMessage);
        }
        scene.evaluateHierarchy(batchJobs);
        if (st.atomic && scene.atomicBatchFailed()) {
            r = {false, "Atomic history budget exceeded", {}, "HISTORY_BUDGET"};
        }
        if (r.ok) {
            step.affectedEntity = r.affectedEntity;
            if (!r.value && !st.legacy) {
                r = CommandResult::fields({{"message", std::move(r.message)}}, r.affectedEntity);
            }
            if (r.value) {
                captureFields(step, *r.value, st.legacy);
            } else if (step.pending) {
                captureFields(step, reply::Data(FrameValue::makeString(r.message)), true);
            }
        }
        const auto* code = r.code ? r.code : commandSpec(command->strVal) ? "INVALID_ARGUMENT" : "COMMAND_FAILED";
        auto item = reply::record({{"index", i}, {"name", command->strVal}, {"ok", r.ok}});
        if (r.ok) reply::field(item, "result", r.value->take());
        else reply::field(item, "error", reply::record({{"code", code}, {"message", std::move(r.message)}}));
        reply::item(st.rows, std::move(item));
        st.decision = bus.service.step(st.ticket, r.ok);
        step.ok = r.ok;
        ++st.curIndex;
        if (st.decision != Decision::Next) break;
    }

    return finalizeBatch();
}

ai_detail::BatchStepResult ai_detail::BatchSession::resumeHostEffects() {
    if (!impl_ || !impl_->active || impl_->inRollback || !impl_->stepSuspended ||
        impl_->curIndex >= impl_->commands.arrayVal.size()) {
        BatchStepResult out{};
        out.kind = BatchStepResult::Kind::Rejected;
        out.errorCode = "INVALID_ARGUMENT";
        out.errorMessage = "No active batch step awaiting host effects";
        return out;
    }
    return advance();
}

ai_detail::BatchStepResult ai_detail::BatchSession::stepHostReply(const BatchHostReply& replyIn) {
    if (!impl_ || !impl_->active || impl_->inRollback || impl_->curIndex >= impl_->commands.arrayVal.size()) {
        BatchStepResult out{};
        out.kind = BatchStepResult::Kind::Rejected;
        out.errorCode = "INVALID_ARGUMENT";
        out.errorMessage = "No active batch step awaiting host reply";
        return out;
    }
    auto& st = *impl_;
    const size_t i = st.curIndex;
    auto& c = st.commands.arrayVal[i];
    const auto* command = c.findKey("name");
    if (!command) command = c.findKey("tool");
    auto& step = st.plan[i];

    bool ok = replyIn.ok;
    std::string errCode = replyIn.errorCode.empty() ? "COMMAND_FAILED" : replyIn.errorCode;
    std::string errMsg  = replyIn.errorMessage;
    if (ok && st.atomic && st.scene->atomicBatchFailed()) {
        ok = false;
        errCode = "HISTORY_BUDGET";
        errMsg = "Atomic history budget exceeded";
    }
    if (ok && step.pending) {
        reply::Data data(replyIn.result);
        captureFields(step, data, false);
    }
    auto item = reply::record({{"index", i}, {"name", command->strVal}, {"ok", ok}});
    if (ok) {
        reply::field(item, "result", replyIn.result);
    } else {
        auto errObj = reply::record({{"code", errCode}, {"message", errMsg}});
        if (replyIn.errorCompleted) {
            reply::field(errObj, "completed", true);
            if (replyIn.hasErrorReceipt) reply::field(errObj, "receipt", replyIn.errorReceipt);
        }
        reply::field(item, "error", std::move(errObj));
    }
    reply::item(st.rows, std::move(item));
    st.decision = st.bus->service.step(st.ticket, ok);
    step.ok = ok;
    ++st.curIndex;
    if (st.decision != Decision::Next || st.curIndex >= st.commands.arrayVal.size()) {
        return finalizeBatch();
    }
    return advance();
}

ai_detail::BatchStepResult ai_detail::BatchSession::finalizeBatch() {
    auto& st = *impl_;
    auto& bus = *st.bus;
    auto& scene = *st.scene;

    bool rolledBack = false;
    if (st.atomic) {
        st.commitFailed = (st.decision == Decision::Commit) && !scene.commitAtomicBatch();
        if (st.commitFailed) st.decision = bus.service.commitFailed(st.ticket);
        if (st.decision == Decision::Rollback) {
            st.inRollback = true;
            auto rb = scene.beginAtomicRollback();
            if (rb.kind == TransferStepResult::Kind::NeedHostLease) {
                BatchStepResult out{};
                out.kind         = BatchStepResult::Kind::NeedRollback;
                out.atomic       = true;
                out.rollbackStep = std::move(rb);
                return out;
            }
            rolledBack = (rb.kind == TransferStepResult::Kind::Done);
            JobSystem batchJobs(1);
            scene.evaluateHierarchy(batchJobs);
        }
    }

    const auto summary = bus.service.batchReceipt(st.ticket, rolledBack, st.commitFailed);
    st.releaseTicket();
    auto receipt = reply::record({{"results", std::move(st.rows)}, {"ok", summary.ok}, {"completed", summary.completed}});
    if (st.atomic) {
        reply::field(receipt, "atomic", true);
        reply::field(receipt, "rolledBack", rolledBack);
        if (summary.failedIndex >= 0) reply::field(receipt, "failedIndex", summary.failedIndex);
        if (summary.message) reply::field(receipt, "message", summary.message);
    }
    BatchStepResult done{};
    done.kind    = BatchStepResult::Kind::Done;
    done.atomic  = st.atomic;
    done.allOk   = summary.ok;
    done.receipt = std::move(receipt);
    st.active = false;
    impl_.reset();
    return done;
}

ai_detail::BatchStepResult ai_detail::BatchSession::stepRollback(bool hostOk, std::string hostError) {
    if (!impl_ || !impl_->active || !impl_->inRollback) {
        BatchStepResult out{};
        out.kind = BatchStepResult::Kind::Rejected;
        out.errorCode = "INVALID_ARGUMENT";
        out.errorMessage = "No active atomic rollback";
        return out;
    }
    auto& st = *impl_;
    auto rb = st.scene->stepTransfer(hostOk, std::nullopt, std::move(hostError));
    if (rb.kind == TransferStepResult::Kind::NeedHostLease) {
        BatchStepResult out{};
        out.kind         = BatchStepResult::Kind::NeedRollback;
        out.atomic       = true;
        out.rollbackStep = std::move(rb);
        return out;
    }
    const bool rolledBack = (rb.kind == TransferStepResult::Kind::Done);
    const auto summary = st.bus->service.batchReceipt(st.ticket, rolledBack, st.commitFailed);
    st.releaseTicket();
    auto receipt = reply::record({{"results", std::move(st.rows)}, {"ok", summary.ok}, {"completed", summary.completed}});
    reply::field(receipt, "atomic", true);
    reply::field(receipt, "rolledBack", rolledBack);
    if (summary.failedIndex >= 0) reply::field(receipt, "failedIndex", summary.failedIndex);
    if (summary.message) reply::field(receipt, "message", summary.message);
    BatchStepResult done{};
    done.kind    = BatchStepResult::Kind::Done;
    done.atomic  = true;
    done.allOk   = summary.ok;
    done.receipt = std::move(receipt);
    st.active = false;
    impl_.reset();
    return done;
}

namespace {

std::string dispatchBatch(FrameValue& commands, bool stopOnError, bool atomic, CommandBus& bus,
                          SceneStore& scene, bool legacy, LocalCallStatus* local) {
    CommandResult batchStatus{false, {}, {}, "INVALID_ARGUMENT"};
    const auto reject = [local, &batchStatus](std::string_view error, const char* code = "INVALID_ARGUMENT",
                                              bool reservationFailed = false) {
        batchStatus.code = code;
        return rejectedInput(local, error, code, reservationFailed);
    };
    const auto staticCode = [](std::string_view sv) -> const char* {
        if (sv == "INVALID_ARGUMENT") return "INVALID_ARGUMENT";
        if (sv == "BUSY")             return "BUSY";
        if (sv == "CONFLICT")         return "CONFLICT";
        if (sv == "NOT_FOUND")        return "NOT_FOUND";
        if (sv == "UNKNOWN_TOOL")     return "UNKNOWN_TOOL";
        if (sv == "UNAVAILABLE")      return "UNAVAILABLE";
        if (sv == "NOT_READY")        return "NOT_READY";
        if (sv == "HISTORY_CONFLICT") return "HISTORY_CONFLICT";
        if (sv == "SESSION_EXPIRED")  return "SESSION_EXPIRED";
        return "COMMAND_FAILED";
    };
    const auto executeValidatedBatch = [&]() -> std::string {
        if (local && local->capture && !legacy) {
            ai_detail::BatchSession session;
            auto res = session.begin(std::move(commands), stopOnError, atomic, bus, scene, false, false);
            if (res.kind == ai_detail::BatchStepResult::Kind::Rejected) {
                return reject(res.errorMessage, staticCode(res.errorCode), res.reservationFailed);
            }
            batchStatus.ok = true;
            local->completed = true;
            local->ok = res.allOk;
            *local->capture = std::make_shared<reply::Data>(std::move(res.receipt));
            return {};
        }
        std::vector<BatchStep> plan(commands.arrayVal.size());
        size_t writes = 0;
        {
            BatchChecks checks;
            for (size_t i = 0; i < commands.arrayVal.size(); ++i) {
                std::string err;
                if (!preflightBatchCall(commands.arrayVal[i], i, bus, scene, checks, plan[i].refs, atomic, legacy, err))
                    return reject(err);
                if (checks.firstError) continue;
                // Link only after the step has collected its final leaf. The
                // buffers no longer grow and each source lists later uses first.
                for (auto& leaf : plan[i].refs) {
                    auto& source = plan[leaf.binding.source];
                    leaf.next = std::exchange(source.pending, &leaf);
                    source.lastUse = static_cast<uint32_t>(i);
                }
            }
            if (checks.firstError) return reject(checks.firstError);
            writes = checks.symbols.writes;
        }
        const auto ticket = bus.service.open(Operation::Batch, static_cast<uint32_t>(commands.arrayVal.size()),
                                             atomic, !stopOnError, bus.busy());
        if (!ticket) return reject(CommandService::busyMessage, "BUSY");
        struct Release {
            CommandService& service;
            uint32_t ticket;
            ~Release() { service.close(ticket); }
        } release{bus.service, ticket};
        Decision decision{};
        JobSystem batchJobs(1);
        const bool capture = local && local->capture && !legacy;
        auto rows = reply::array(capture ? commands.arrayVal.size() : 0);
        std::string wire;
        if (atomic && !scene.beginAtomicBatch(writes))
            return reject("Cannot reserve atomic history", "COMMAND_FAILED", true);
        if (!capture) wire = R"({"results":[)";
        for (size_t i = 0; i < commands.arrayVal.size(); ++i) {
            if (i && !capture) wire.push_back(',');
            auto& c = commands.arrayVal[i];
            const auto* command = c.findKey("name");
            if (!command) command = c.findKey("tool");
            auto& step = plan[i];
            CommandResult r = invokeTool(c.findKeyMut("args"), command->strVal, bus, scene, ticket, legacy,
                                                 {std::span(plan).first(i), step.refs});
            for (auto& leaf : step.refs) {
                *leaf.value = {};
                leaf.captured.reset();
                auto& source = plan[leaf.binding.source];
                if (legacy && source.lastUse == i) std::string{}.swap(source.legacyMessage);
            }
            scene.evaluateHierarchy(batchJobs);
            if (atomic && scene.atomicBatchFailed()) r = {false, "Atomic history budget exceeded", {}, "HISTORY_BUDGET"};
            if (r.ok) {
                step.affectedEntity = r.affectedEntity;
                if (!r.value && !legacy)
                    r = CommandResult::fields({{"message", std::move(r.message)}}, r.affectedEntity);
                if (r.value) {
                    captureFields(step, *r.value, legacy);
                    if (legacy) ai_detail::projectCommandData(r);
                } else if (step.pending) {
                    captureFields(step, reply::Data(FrameValue::makeString(r.message)), true);
                }
            }
            if (legacy) {
                wire += serializeResult(r, scene);
                if (r.ok && step.lastUse) step.legacyMessage = std::move(r.message);
            } else {
                const auto* code = r.code ? r.code : commandSpec(command->strVal) ? "INVALID_ARGUMENT" : "COMMAND_FAILED";
                if (capture) {
                    auto item = reply::record({{"index", i}, {"name", command->strVal}, {"ok", r.ok}});
                    if (r.ok) reply::field(item, "result", r.value->take());
                    else reply::field(item, "error", reply::record({{"code", code}, {"message", std::move(r.message)}}));
                    reply::item(rows, std::move(item));
                } else {
                    wire += R"({"index":)" + std::to_string(i) + R"(,"name":)" + jsonEscapeStr(command->strVal);
                    if (r.ok) {
                        const auto start = wire.size();
                        wire += R"(,"ok":true,"result":)";
                        if (!author::appendFrameValueJson(r.value->root, wire, true, r.value.get())) {
                            wire.resize(start);
                            r = {false, "Invalid command result", {}, "COMMAND_FAILED"};
                        }
                    }
                    if (!r.ok) {
                        wire += R"(,"ok":false,"error":{"code":)" + jsonEscapeStr(r.code ? r.code : code) +
                                R"(,"message":)" + jsonEscapeStr(r.message) + "}";
                    }
                    wire.push_back('}');
                }
            }
            decision = bus.service.step(ticket, r.ok);
            step.ok = r.ok;
            if (decision != Decision::Next) break;
        }
        bool rolledBack = false;
        const bool commitFailed = decision == Decision::Commit && !scene.commitAtomicBatch();
        if (commitFailed) decision = bus.service.commitFailed(ticket);
        if (decision == Decision::Rollback) {
            rolledBack = scene.rollbackAtomicBatch();
            scene.evaluateHierarchy(batchJobs);
        }
        const auto summary = bus.service.batchReceipt(ticket, rolledBack, commitFailed);
        const bool allOk = summary.ok;
        const auto completedCount = summary.completed;
        const auto failedIndex = summary.failedIndex;
        // A returned batch receipt is a completed invocation even when a
        // step failed. Preserve the rollback and individual result details.
        batchStatus.ok = true;
        if (local) { local->completed = true; local->ok = allOk; }
        const char* message = summary.message;
        if (capture) {
            auto out = reply::record({{"results", std::move(rows)}, {"ok", allOk}, {"completed", completedCount}});
            if (atomic) {
                reply::field(out, "atomic", true);
                reply::field(out, "rolledBack", rolledBack);
                if (failedIndex >= 0) reply::field(out, "failedIndex", failedIndex);
                if (message) reply::field(out, "message", message);
            }
            *local->capture = std::make_shared<reply::Data>(std::move(out));
            return {};
        }
        wire += allOk ? R"(],"ok":true,"completed":)" : R"(],"ok":false,"completed":)";
        wire += std::to_string(completedCount);
        if (atomic) {
            wire += rolledBack ? R"(,"atomic":true,"rolledBack":true)" : R"(,"atomic":true,"rolledBack":false)";
            if (failedIndex >= 0) wire += R"(,"failedIndex":)" + std::to_string(failedIndex);
            if (message) wire += R"(,"message":)" + jsonEscapeStr(message);
        }
        wire.push_back('}');
        return wire;
    };
    if (commands.arrayVal.empty() || commands.arrayVal.size() > UINT32_MAX) return reject("arguments.commands has invalid length");
    if (atomic && !stopOnError) return reject("atomic:true cannot be combined with continueOnError:true");
    if (!legacy && bus.service.blocked(Operation::Batch, bus.busy()))
        return reject(CommandService::busyMessage, "BUSY");
    // Invalid options never enter the public batch handler. Step preflight
    // runs inside it and can fail with an attributed command event.
    if (legacy || !bus.observeApiCommand) return executeValidatedBatch();
    bus.observeApiCommand("api.batch", {}, nullptr);
    auto response = executeValidatedBatch();
    bus.observeApiCommand("api.batch", {}, &batchStatus);
    return response;
}

} // namespace

CommandResult ai_detail::executeBatchInput(FrameValue& commands, bool stopOnError, bool atomic,
                                            CommandBus& bus, SceneStore& scene) {
    LocalCallStatus status;
    std::string error;
    const auto* rule = publicCommand(Operation::Batch)->input->find("commands");
    if (!validateArguments(*rule, &commands, error)) return {false, rejectedInput(nullptr, error)};
    auto response = dispatchBatch(commands, stopOnError, atomic, bus, scene, false, &status);
    return {status.ok, std::move(response)};
}

std::string ai_detail::executeCommand(const std::string& tool, FrameValue* input, CommandBus& bus, SceneStore& scene,
                                       LocalCallStatus* local) {
    if (tool == "api.batch") {
        auto* aV = input;
        if (!aV) return rejectedInput(local, "arguments.commands is required");
        std::string error;
        if (!validateArguments(*publicCommand(Operation::Batch)->input, aV, error)) return rejectedInput(local, error);
        FrameValue* cmdsV = aV->findKeyMut("commands");
        const FrameValue* contV = aV->findKey("continueOnError");
        const FrameValue* atomV = aV->findKey("atomic");
        const bool stopOnError = (!contV || !contV->boolVal);
        const bool atomic = (atomV && atomV->boolVal);
        return dispatchBatch(*cmdsV, stopOnError, atomic, bus, scene, false, local);
    }
    if (tool == "morph.edit" && !decodeNativeMorph(input))
        return rejectedInput(local, "arguments.values must be object");
    auto result = invokeTool(input, tool, bus, scene, local ? local->ticket : 0u);
    if (local && !result.ok && isSuspendForHostEffects(result.code)) {
        local->completed = false;
        local->ok = false;
        local->errorCode = kSuspendForHostEffects;
        local->errorMessage.clear();
        return {};
    }
    if (local && local->capture && result.ok) {
        local->completed = local->ok = true;
        if (!result.value) result = CommandResult::fields({{"message", std::move(result.message)}});
        *local->capture = std::move(result.value);
        return {};
    }
    if (result.value) projectCommandData(result);
    if (local) local->completed = local->ok = result.ok;
    if (result.projection || commandSpec(tool)) {
        if (local && result.ok) return result.message;
        // Direct pipe clients also read the primary copy/paste handle and GUID.
        if (result.ok && tool == "scene.duplicate")
            return serializeResult(duplicateStatus(scene.selectionOrder().size(), result.affectedEntity), scene, result.message);
        if (result.ok && tool == "edit.paste" && result.affectedEntity.isValid())
            return serializeResult(
                CommandResult{true, "Pasted " + std::to_string(scene.selectionOrder().size()) + " root(s)", result.affectedEntity},
                scene, result.message);
        if (result.ok) return R"({"ok":true,"result":)" + result.message + "}";
        if (!result.code) result.code = "INVALID_ARGUMENT";
    }
    if (local) {
        if (result.ok) {
            if (result.value) return std::move(result.message);
            return "{\"message\":" + jsonEscapeStr(result.message) + "}";
        }
        if (result.code) local->errorCode = result.code;
        local->errorMessage = std::move(result.message);
        return {};
    }
    return serializeResult(result, scene);
}

CommandResult ai_detail::callDeclaredPluginText(CommandBus& bus, SceneStore& scene, const std::string& target,
                                                std::string_view input, bool diagnostic) {
    FrameValue call;
    call.kind = FrameValue::Kind::Object;
    if (!input.empty()) {
        FrameValue& value = call.objectVal.emplace_back("args", FrameValue{}).second;
        if (!JsonParser(input).parse(value) || value.kind != FrameValue::Kind::Object)
            return {false, "Plugin args must be an object"};
        if (diagnostic && !value.objectVal.empty()) return {false, "Invalid plugin status arguments"};
    }
    return diagnostic ? CommandResult{true, {}} : callDeclaredPlugin(bus, scene, target, call);
}

bool isReadOnlyToolName(std::string_view name) {
    const auto* spec = publicCommand(name);
    return spec && spec->has(command::ReadOnly);
}

std::string executeFrameAiJson(std::string_view requestJson, CommandBus& bus, SceneStore& scene,
                               LocalCallStatus* local, bool* quitPipe) {
    if (local) *local = {};
    if (quitPipe) *quitPipe = false;
    JsonParser parser(requestJson);
    FrameValue root{};
    uint32_t isolated = 0;
    if (!parser.parse(root, &isolated)) return R"({"ok":false,"message":"Invalid JSON request object"})";
    if (quitPipe && !isolated && root.kind == FrameValue::Kind::Object && root.getString("op") == "quit") {
        *quitPipe = true;
        return R"({"ok":true,"message":"bye"})";
    }
    return executeFrameAiRequest(root, isolated, bus, scene, local);
}

std::string executeFrameAiRequest(FrameValue& root, u32 isolated, CommandBus& bus,
                                  SceneStore& scene, LocalCallStatus* local) {
    if (root.kind != FrameValue::Kind::Object || (isolated && !validDocumentUnits(root, isolated))) {
        return "{\"ok\":false,\"message\":\"Invalid JSON request object\"}";
    }
    const FrameValue* opV = root.findKey("op");
    if (!opV || opV->kind != FrameValue::Kind::String) {
        return "{\"ok\":false,\"message\":\"Missing string field 'op'\"}";
    }
    const std::string& op = opV->strVal;

    if (op == "listTools") {
        std::ostringstream oss;
        oss << "{\"ok\":true,\"version\":\"1.3.0\",\"tools\":[";
        const auto list = bus.schemas();
        for (size_t i = 0; i < list.size(); ++i) {
            if (i > 0) oss << ",";
            const CommandSchema* s = list[i];
            oss << "{\"name\":" << jsonEscapeStr(s->name)
                << ",\"description\":" << jsonEscapeStr(s->description)
                << ",\"annotations\":{\"readOnlyHint\":" << (isReadOnlyToolName(s->name) ? "true" : "false") << "}"
                << ",\"inputSchema\":";
            // The four native fields extensions keep their wider input form.
            // getSchema also reports the exact common contract alongside params.
            const auto* entry = publicCommand(s->name);
            if (entry && !entry->has(command::NativeFields)) {
                oss << *entry->input;
            } else {
                oss << "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{";
                bool firstReq = true;
                std::ostringstream reqOss;
                for (size_t pi = 0; pi < s->params.size(); ++pi) {
                    if (pi > 0) oss << ",";
                    const auto& p = s->params[pi];
                    oss << jsonEscapeStr(p.name) << ":{";
                    if (const char* jst = jsonSchemaTypeName(p.type)) {
                        oss << "\"type\":" << jsonEscapeStr(jst);
                    }
                    oss << "}";
                    if (p.required) {
                        if (!firstReq) reqOss << ",";
                        firstReq = false;
                        reqOss << jsonEscapeStr(p.name);
                    }
                }
                oss << "}";
                if (!firstReq) oss << ",\"required\":[" << reqOss.str() << "]";
                oss << "}";
            }
            oss << ",\"params\":[";
            for (size_t pi = 0; pi < s->params.size(); ++pi) {
                if (pi > 0) oss << ",";
                const auto& p = s->params[pi];
                oss << "{\"name\":" << jsonEscapeStr(p.name)
                    << ",\"type\":" << jsonEscapeStr(argTypeName(p.type))
                    << ",\"required\":" << (p.required ? "true" : "false") << "}";
            }
            oss << "]}";
        }
        oss << "]}";
        return oss.str();
    }

    if (op == "getSchema") {
        const FrameValue* tV = root.findKey("tool");
        if (!tV || tV->kind != FrameValue::Kind::String) return "{\"ok\":false,\"message\":\"Missing string field 'tool'\"}";
        for (const CommandSchema* s : bus.schemas()) {
            if (s->name == tV->strVal) {
                std::ostringstream oss;
                oss << "{\"ok\":true,\"name\":" << jsonEscapeStr(s->name)
                    << ",\"description\":" << jsonEscapeStr(s->description);
                if (const auto* entry = publicCommand(s->name)) oss << ",\"inputSchema\":" << *entry->input;
                oss << ",\"params\":[";
                for (size_t pi = 0; pi < s->params.size(); ++pi) {
                    if (pi > 0) oss << ",";
                    oss << "{\"name\":" << jsonEscapeStr(s->params[pi].name)
                        << ",\"type\":" << jsonEscapeStr(argTypeName(s->params[pi].type))
                        << ",\"required\":" << (s->params[pi].required ? "true" : "false") << "}";
                }
                oss << "]";
                oss << "}";
                return oss.str();
            }
        }
        return "{\"ok\":false,\"message\":\"Unknown tool\"}";
    }

    if (op == "sceneSnapshot") {
        std::ostringstream oss;
        oss.precision(std::numeric_limits<f64>::max_digits10);
        oss << "{\"ok\":true,\"count\":" << scene.count()
            << ",\"isolated\":" << (scene.isIsolated() ? "true" : "false")
            << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
            << ",\"materials\":" << scene.materials().size()
            << ",\"animTracks\":" << scene.animation().tracks().size()
            << ",\"fields\":" << scene.fields().all().size()
            << ",\"programs\":" << scene.programs().all().size()
            << ",\"docRev\":" << scene.documentation().revision()
            << ",\"doc\":" << jsonEscapeStr(scene.documentation().text())
            << ",\"entities\":[";
        const u32 lim = scene.count();
        for (u32 i = 0; i < lim; ++i) {
            if (i > 0) oss << ",";
            const Vec3d wp = scene.worldFrames()[i].millimetres().translationVec();
            oss << "{\"id\":" << scene.entityIds()[i].raw
                << ",\"guid\":" << jsonEscapeStr(scene.guids()[i].toHex())
                << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                << ",\"kind\":" << jsonEscapeStr(entityKindBadge(scene.kinds()[i]))
                << ",\"visible\":" << ((scene.flags()[i] & kEntityVisible) ? "true" : "false")
                << ",\"enabled\":" << ((scene.flags()[i] & kEntityEnabled) ? "true" : "false")
                << ",\"selected\":" << ((scene.flags()[i] & kEntitySelected) ? "true" : "false")
                << ",\"pos\":[" << wp.x << "," << wp.y << "," << wp.z << "]}";
        }
        oss << "]}";
        return oss.str();
    }

    if (op == "call") {
        const auto* name = root.findKey("tool");
        if (!name) name = root.findKey("name");
        if (!name || name->kind != FrameValue::Kind::String || (!local && name->strVal.empty()))
            return serializeResult({false, "Missing string field 'tool'"}, scene);
        return ai_detail::executeCommand(name->strVal, root.findKeyMut("args"), bus, scene, local);
    }
    if (op == "batch" || op == "api.batch") {
        FrameValue* callsV = root.findKeyMut("commands");
        if (!callsV) callsV = root.findKeyMut("calls");
        if (!callsV || callsV->kind != FrameValue::Kind::Array) {
            return "{\"ok\":false,\"message\":\"Missing array field 'commands'/'calls'\"}";
        }
        bool stopOnError = true;
        const FrameValue* contV = root.findKey("continueOnError");
        const FrameValue* stopV = root.findKey("stopOnError");
        const FrameValue* atomV = root.findKey("atomic");
        if ((contV && contV->kind != FrameValue::Kind::Bool) ||
            (stopV && stopV->kind != FrameValue::Kind::Bool) ||
            (atomV && atomV->kind != FrameValue::Kind::Bool))
            return "{\"ok\":false,\"message\":\"Batch flags must be boolean\",\"results\":[]}";
        if (contV) {
            stopOnError = !contV->boolVal;
        } else if (stopV) {
            stopOnError = stopV->boolVal;
        }
        const bool atomic = (atomV && atomV->boolVal);
        return dispatchBatch(*callsV, stopOnError, atomic, bus, scene, true, local);
    }

    return "{\"ok\":false,\"message\":" + jsonEscapeStr("Unsupported op: " + op) + "}";
}

} // namespace frame::editor
