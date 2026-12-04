#include "editor/frame_ai_bridge.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <unordered_map>
#include <variant>
#include <vector>

namespace frame::editor {

namespace {

struct JsonVal;
using JsonObj = std::vector<std::pair<std::string, JsonVal>>;
using JsonArr = std::vector<JsonVal>;

struct JsonVal {
    enum class Kind : u8 { Null, Bool, Number, String, Array, Object };
    Kind        kind   = Kind::Null;
    bool        bVal   = false;
    f64         nVal   = 0.0;
    std::string sVal;
    JsonArr     aVal;
    JsonObj     oVal;

    const JsonVal* find(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : oVal) {
            if (k == key) return &v;
        }
        return nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : src_(src) {}

    bool parse(JsonVal& out) {
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        return pos_ == src_.size();
    }

private:
    std::string_view src_;
    size_t           pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) ++pos_;
    }

    bool parseValue(JsonVal& out, int depth) {
        if (depth > 32) return false;
        skipWs();
        if (pos_ >= src_.size()) return false;
        const char c = src_[pos_];
        if (c == '{') return parseObject(out, depth + 1);
        if (c == '[') return parseArray(out, depth + 1);
        if (c == '"') { out.kind = JsonVal::Kind::String; return parseString(out.sVal); }
        if (c == 't' && src_.substr(pos_, 4) == "true")  { pos_ += 4; out.kind = JsonVal::Kind::Bool; out.bVal = true;  return true; }
        if (c == 'f' && src_.substr(pos_, 5) == "false") { pos_ += 5; out.kind = JsonVal::Kind::Bool; out.bVal = false; return true; }
        if (c == 'n' && src_.substr(pos_, 4) == "null")  { pos_ += 4; out.kind = JsonVal::Kind::Null; return true; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parseNumber(out);
        return false;
    }

    bool parseString(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                char e = src_[pos_++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(JsonVal& out) {
        const size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        const std::string sub(src_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        const f64 v = std::strtod(sub.c_str(), &endPtr);
        if (!endPtr || endPtr == sub.c_str() || !std::isfinite(v)) return false;
        out.kind = JsonVal::Kind::Number;
        out.nVal = v;
        return true;
    }

    bool parseArray(JsonVal& out, int depth) {
        ++pos_; // '['
        out.kind = JsonVal::Kind::Array;
        out.aVal.clear();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return true; }
        while (pos_ < src_.size()) {
            JsonVal elem{};
            if (!parseValue(elem, depth)) return false;
            out.aVal.push_back(std::move(elem));
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return true; }
            return false;
        }
        return false;
    }

    bool parseObject(JsonVal& out, int depth) {
        ++pos_; // '{'
        out.kind = JsonVal::Kind::Object;
        out.oVal.clear();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            JsonVal val{};
            if (!parseValue(val, depth)) return false;
            out.oVal.emplace_back(std::move(key), std::move(val));
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') { ++pos_; continue; }
            if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
            return false;
        }
        return false;
    }
};

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                out += buf;
            } else {
                out.push_back(c);
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string jsonSerialize(const JsonVal& v) {
    switch (v.kind) {
    case JsonVal::Kind::Null:   return "null";
    case JsonVal::Kind::Bool:   return v.bVal ? "true" : "false";
    case JsonVal::Kind::Number: {
        std::ostringstream oss;
        oss << v.nVal;
        return oss.str();
    }
    case JsonVal::Kind::String: return jsonEscape(v.sVal);
    case JsonVal::Kind::Array: {
        std::ostringstream oss;
        oss << "[";
        for (size_t i = 0; i < v.aVal.size(); ++i) {
            if (i > 0) oss << ",";
            oss << jsonSerialize(v.aVal[i]);
        }
        oss << "]";
        return oss.str();
    }
    case JsonVal::Kind::Object: {
        std::ostringstream oss;
        oss << "{";
        for (size_t i = 0; i < v.oVal.size(); ++i) {
            if (i > 0) oss << ",";
            oss << jsonEscape(v.oVal[i].first) << ":" << jsonSerialize(v.oVal[i].second);
        }
        oss << "}";
        return oss.str();
    }
    }
    return "null";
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

bool coerceJsonToArg(const JsonVal& jv, ArgType expected, const SceneStore& scene, CommandArg& out) {
    auto resolveEntity = [&](const JsonVal& v, EntityId& outId) -> bool {
        if (v.kind == JsonVal::Kind::Number) {
            outId = EntityId{static_cast<u32>(std::max<i64>(0, std::llround(v.nVal)))};
            return true;
        }
        if (v.kind == JsonVal::Kind::String) {
            if (auto g = Guid128::fromHex(v.sVal)) {
                outId = scene.findByGuid(*g);
                return outId.isValid();
            }
            for (u32 i = 0; i < scene.count(); ++i) {
                if (scene.names()[i] == v.sVal) {
                    outId = scene.entityIds()[i];
                    return true;
                }
            }
        }
        return false;
    };

    switch (expected) {
    case ArgType::Bool:
        if (jv.kind != JsonVal::Kind::Bool) return false;
        out = jv.bVal;
        return true;
    case ArgType::Int:
        if (jv.kind != JsonVal::Kind::Number) return false;
        out = static_cast<i64>(std::llround(jv.nVal));
        return true;
    case ArgType::Double:
        if (jv.kind != JsonVal::Kind::Number) return false;
        out = jv.nVal;
        return true;
    case ArgType::UInt32:
        if (jv.kind != JsonVal::Kind::Number || jv.nVal < 0.0) return false;
        out = static_cast<u32>(std::llround(jv.nVal));
        return true;
    case ArgType::String:
        if (jv.kind == JsonVal::Kind::String) { out = jv.sVal; return true; }
        if (jv.kind == JsonVal::Kind::Array || jv.kind == JsonVal::Kind::Object) { out = jsonSerialize(jv); return true; }
        return false;
    case ArgType::Vec3d:
        if (jv.kind != JsonVal::Kind::Array || jv.aVal.size() < 3) return false;
        if (jv.aVal[0].kind != JsonVal::Kind::Number || jv.aVal[1].kind != JsonVal::Kind::Number || jv.aVal[2].kind != JsonVal::Kind::Number) return false;
        out = Vec3d{jv.aVal[0].nVal, jv.aVal[1].nVal, jv.aVal[2].nVal};
        return true;
    case ArgType::Mat4d: {
        if (jv.kind != JsonVal::Kind::Array || jv.aVal.size() < 16) return false;
        Mat4d m{};
        for (int i = 0; i < 16; ++i) {
            if (jv.aVal[i].kind != JsonVal::Kind::Number) return false;
            m.m[i] = jv.aVal[i].nVal;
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
        if (jv.kind != JsonVal::Kind::Array) return false;
        std::vector<EntityId> list;
        list.reserve(jv.aVal.size());
        for (const auto& el : jv.aVal) {
            EntityId id{};
            if (!resolveEntity(el, id)) return false;
            list.push_back(id);
        }
        out = std::move(list);
        return true;
    }
    default:
        if (jv.kind == JsonVal::Kind::Bool)   { out = jv.bVal; return true; }
        if (jv.kind == JsonVal::Kind::Number) { out = jv.nVal; return true; }
        if (jv.kind == JsonVal::Kind::String) { out = jv.sVal; return true; }
        return false;
    }
}

CommandResult invokeToolFromJson(const JsonVal& callObj,
                                 CommandBus& bus,
                                 SceneStore& scene,
                                 const std::vector<CommandResult>* prevResults = nullptr) {
    const JsonVal* toolV = callObj.find("tool");
    if (!toolV || toolV->kind != JsonVal::Kind::String || toolV->sVal.empty()) {
        return {false, "Missing string field 'tool'"};
    }
    const std::string& toolName = toolV->sVal;
    const CommandSchema* foundSchema = nullptr;
    for (const CommandSchema* s : bus.schemas()) {
        if (s->name == toolName) { foundSchema = s; break; }
    }
    if (!foundSchema) {
        return {false, "Unknown tool: " + toolName};
    }

    auto resolveRefVal = [&](const JsonVal& v, JsonVal& outResolved) -> bool {
        if (!prevResults || v.kind != JsonVal::Kind::String || !v.sVal.starts_with("$ref:")) return false;
        const std::string_view spec = std::string_view(v.sVal).substr(5);
        size_t dot = spec.find('.');
        const std::string idxStr(spec.substr(0, dot));
        const std::string_view field = (dot == std::string_view::npos) ? std::string_view{} : spec.substr(dot + 1);
        char* endP = nullptr;
        const long idx = std::strtol(idxStr.c_str(), &endP, 10);
        if (!endP || endP == idxStr.c_str() || idx < 0 || static_cast<size_t>(idx) >= prevResults->size()) {
            return false;
        }
        const CommandResult& prev = (*prevResults)[static_cast<size_t>(idx)];
        if (field == "message") {
            outResolved.kind = JsonVal::Kind::String;
            outResolved.sVal = prev.message;
            return true;
        }
        if (field == "guid") {
            outResolved.kind = JsonVal::Kind::String;
            if (prev.affectedEntity.isValid() && scene.isAlive(prev.affectedEntity)) {
                outResolved.sVal = scene.guids()[scene.toDense(prev.affectedEntity)].toHex();
            }
            return true;
        }
        if (field.empty() || field == "entity" || field == "id") {
            if (prev.affectedEntity.isValid()) {
                outResolved.kind = JsonVal::Kind::Number;
                outResolved.nVal = static_cast<f64>(prev.affectedEntity.raw);
                return true;
            }
            outResolved.kind = JsonVal::Kind::String;
            outResolved.sVal = prev.message;
            return true;
        }
        return false;
    };

    CommandArgs cargs;
    if (const JsonVal* argsV = callObj.find("args"); argsV && argsV->kind == JsonVal::Kind::Object) {
        for (const auto& [k, v] : argsV->oVal) {
            ArgType expected = ArgType::Any;
            for (const auto& p : foundSchema->params) {
                if (p.name == k) { expected = p.type; break; }
            }
            JsonVal resolvedV{};
            const JsonVal* useV = &v;
            if (resolveRefVal(v, resolvedV)) {
                useV = &resolvedV;
            } else if (v.kind == JsonVal::Kind::Array && prevResults) {
                resolvedV.kind = JsonVal::Kind::Array;
                resolvedV.aVal.reserve(v.aVal.size());
                for (const auto& el : v.aVal) {
                    JsonVal rel{};
                    if (resolveRefVal(el, rel)) resolvedV.aVal.push_back(std::move(rel));
                    else                        resolvedV.aVal.push_back(el);
                }
                useV = &resolvedV;
            }
            CommandArg converted{};
            if (!coerceJsonToArg(*useV, expected, scene, converted)) {
                return {false, "Invalid JSON argument type for '" + k + "' in tool '" + toolName + "'"};
            }
            cargs[k] = std::move(converted);
        }
    }
    return bus.dispatch(toolName, cargs);
}

std::string serializeResult(const CommandResult& r, const SceneStore& scene) {
    std::ostringstream oss;
    oss << "{\"ok\":" << (r.ok ? "true" : "false")
        << ",\"message\":" << jsonEscape(r.message);
    if (r.affectedEntity.isValid()) {
        oss << ",\"entity\":" << r.affectedEntity.raw;
        if (scene.isAlive(r.affectedEntity)) {
            oss << ",\"guid\":" << jsonEscape(scene.guids()[scene.toDense(r.affectedEntity)].toHex());
        }
    }
    oss << "}";
    return oss.str();
}

} // namespace

std::string executeFrameAiJson(std::string_view requestJson, CommandBus& bus, SceneStore& scene) {
    JsonParser parser(requestJson);
    JsonVal root{};
    if (!parser.parse(root) || root.kind != JsonVal::Kind::Object) {
        return "{\"ok\":false,\"message\":\"Invalid JSON request object\"}";
    }
    const JsonVal* opV = root.find("op");
    if (!opV || opV->kind != JsonVal::Kind::String) {
        return "{\"ok\":false,\"message\":\"Missing string field 'op'\"}";
    }
    const std::string& op = opV->sVal;

    if (op == "listTools") {
        std::ostringstream oss;
        oss << "{\"ok\":true,\"tools\":[";
        const auto list = bus.schemas();
        for (size_t i = 0; i < list.size(); ++i) {
            if (i > 0) oss << ",";
            const CommandSchema* s = list[i];
            oss << "{\"name\":" << jsonEscape(s->name)
                << ",\"description\":" << jsonEscape(s->description)
                << ",\"params\":[";
            for (size_t pi = 0; pi < s->params.size(); ++pi) {
                if (pi > 0) oss << ",";
                const auto& p = s->params[pi];
                oss << "{\"name\":" << jsonEscape(p.name)
                    << ",\"type\":" << jsonEscape(argTypeName(p.type))
                    << ",\"required\":" << (p.required ? "true" : "false") << "}";
            }
            oss << "]}";
        }
        oss << "]}";
        return oss.str();
    }

    if (op == "getSchema") {
        const JsonVal* tV = root.find("tool");
        if (!tV || tV->kind != JsonVal::Kind::String) return "{\"ok\":false,\"message\":\"Missing string field 'tool'\"}";
        for (const CommandSchema* s : bus.schemas()) {
            if (s->name == tV->sVal) {
                std::ostringstream oss;
                oss << "{\"ok\":true,\"name\":" << jsonEscape(s->name)
                    << ",\"description\":" << jsonEscape(s->description) << ",\"params\":[";
                for (size_t pi = 0; pi < s->params.size(); ++pi) {
                    if (pi > 0) oss << ",";
                    oss << "{\"name\":" << jsonEscape(s->params[pi].name)
                        << ",\"type\":" << jsonEscape(argTypeName(s->params[pi].type))
                        << ",\"required\":" << (s->params[pi].required ? "true" : "false") << "}";
                }
                oss << "]}";
                return oss.str();
            }
        }
        return "{\"ok\":false,\"message\":\"Unknown tool\"}";
    }

    if (op == "sceneSnapshot") {
        std::ostringstream oss;
        oss << "{\"ok\":true,\"count\":" << scene.count()
            << ",\"isolated\":" << (scene.isIsolated() ? "true" : "false")
            << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
            << ",\"materials\":" << scene.materials().size()
            << ",\"animTracks\":" << scene.animation().tracks().size()
            << ",\"fields\":" << scene.fields().all().size()
            << ",\"programs\":" << scene.programs().all().size()
            << ",\"docRev\":" << scene.documentation().revision()
            << ",\"doc\":" << jsonEscape(scene.documentation().text())
            << ",\"entities\":[";
        const u32 lim = std::min<u32>(scene.count(), 1024u);
        for (u32 i = 0; i < lim; ++i) {
            if (i > 0) oss << ",";
            const Vec3d wp = scene.worldTransforms()[i].translationVec();
            oss << "{\"id\":" << scene.entityIds()[i].raw
                << ",\"guid\":" << jsonEscape(scene.guids()[i].toHex())
                << ",\"name\":" << jsonEscape(scene.names()[i])
                << ",\"kind\":" << jsonEscape(entityKindBadge(scene.kinds()[i]))
                << ",\"visible\":" << ((scene.flags()[i] & kEntityVisible) ? "true" : "false")
                << ",\"enabled\":" << ((scene.flags()[i] & kEntityEnabled) ? "true" : "false")
                << ",\"selected\":" << ((scene.flags()[i] & kEntitySelected) ? "true" : "false")
                << ",\"pos\":[" << wp.x << "," << wp.y << "," << wp.z << "]}";
        }
        oss << "]}";
        return oss.str();
    }

    if (op == "call") {
        if (const JsonVal* tV = root.find("tool"); tV && tV->kind == JsonVal::Kind::String && tV->sVal == "api.batch") {
            if (const JsonVal* aV = root.find("args"); aV && aV->kind == JsonVal::Kind::Object) {
                if (const JsonVal* callsV = aV->find("calls"); callsV && callsV->kind == JsonVal::Kind::Array) {
                    const JsonVal* stopV = aV->find("stopOnError");
                    const bool stopOnError = (!stopV || stopV->kind != JsonVal::Kind::Bool) ? true : stopV->bVal;
                    bool allOk = true;
                    std::vector<CommandResult> prevResults;
                    prevResults.reserve(callsV->aVal.size());
                    std::ostringstream oss;
                    oss << "{\"results\":[";
                    for (size_t i = 0; i < callsV->aVal.size(); ++i) {
                        if (i > 0) oss << ",";
                        const auto& c = callsV->aVal[i];
                        CommandResult r = (c.kind == JsonVal::Kind::Object)
                                              ? invokeToolFromJson(c, bus, scene, &prevResults)
                                              : CommandResult{false, "Batch item must be JSON object"};
                        if (!r.ok) allOk = false;
                        oss << serializeResult(r, scene);
                        prevResults.push_back(std::move(r));
                        if (!prevResults.back().ok && stopOnError) break;
                    }
                    oss << "],\"ok\":" << (allOk ? "true" : "false") << "}";
                    return oss.str();
                }
            }
        }
        return serializeResult(invokeToolFromJson(root, bus, scene, nullptr), scene);
    }

    if (op == "batch" || op == "api.batch") {
        const JsonVal* callsV = root.find("calls");
        if (!callsV || callsV->kind != JsonVal::Kind::Array) {
            return "{\"ok\":false,\"message\":\"Missing array field 'calls'\"}";
        }
        const JsonVal* stopV = root.find("stopOnError");
        const bool stopOnError = (!stopV || stopV->kind != JsonVal::Kind::Bool) ? true : stopV->bVal;

        bool allOk = true;
        std::vector<CommandResult> prevResults;
        prevResults.reserve(callsV->aVal.size());
        std::ostringstream oss;
        oss << "{\"results\":[";
        for (size_t i = 0; i < callsV->aVal.size(); ++i) {
            if (i > 0) oss << ",";
            const auto& c = callsV->aVal[i];
            CommandResult r = (c.kind == JsonVal::Kind::Object)
                                  ? invokeToolFromJson(c, bus, scene, &prevResults)
                                  : CommandResult{false, "Batch item must be JSON object"};
            if (!r.ok) allOk = false;
            oss << serializeResult(r, scene);
            prevResults.push_back(std::move(r));
            if (!prevResults.back().ok && stopOnError) break;
        }
        oss << "],\"ok\":" << (allOk ? "true" : "false") << "}";
        return oss.str();
    }

    return "{\"ok\":false,\"message\":\"Unsupported op: " + op + "\"}";
}

} // namespace frame::editor
