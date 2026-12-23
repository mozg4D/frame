#include "editor/frame_ai_bridge.hpp"

#include "core/job_system.hpp"
#include "core/atomic_commands.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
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
        // JSON admits exactly these four whitespace bytes, not locale-dependent C whitespace.
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) ++pos_;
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
                case 'u': {
                    auto hexUnit = [&](u32& value) {
                        if (src_.size() - pos_ < 4) return false;
                        value = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = src_[pos_++];
                            int digit = -1;
                            if (h >= '0' && h <= '9') digit = h - '0';
                            else if (h >= 'a' && h <= 'f') digit = h - 'a' + 10;
                            else if (h >= 'A' && h <= 'F') digit = h - 'A' + 10;
                            if (digit < 0) return false;
                            value = value * 16u + static_cast<u32>(digit);
                        }
                        return true;
                    };
                    u32 cp = 0;
                    if (!hexUnit(cp)) return false;
                    if (cp >= 0xd800u && cp <= 0xdbffu) {
                        if (src_.size() - pos_ < 2 || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') return false;
                        pos_ += 2;
                        u32 low = 0;
                        if (!hexUnit(low) || low < 0xdc00u || low > 0xdfffu) return false;
                        cp = 0x10000u + ((cp - 0xd800u) << 10) + low - 0xdc00u;
                    } else if (cp >= 0xdc00u && cp <= 0xdfffu) return false;
                    if (cp < 0x80u) out.push_back(static_cast<char>(cp));
                    else if (cp < 0x800u) {
                        out.push_back(static_cast<char>(0xc0u | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
                    } else if (cp < 0x10000u) {
                        out.push_back(static_cast<char>(0xe0u | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
                    } else {
                        out.push_back(static_cast<char>(0xf0u | (cp >> 18)));
                        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3fu)));
                        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
                    }
                    break;
                }
                default: return false;
                }
            } else {
                const u8 lead = static_cast<u8>(c);
                if (lead < 0x20u) return false;
                if (lead < 0x80u) out.push_back(c);
                else {
                    // Reject malformed UTF-8 rather than admitting corrupt authoring strings.
                    const size_t start = pos_ - 1;
                    unsigned extra = 0;
                    u32 cp = 0, minimum = 0;
                    if (lead >= 0xc2u && lead <= 0xdfu) { extra = 1; cp = lead & 0x1fu; minimum = 0x80u; }
                    else if (lead >= 0xe0u && lead <= 0xefu) { extra = 2; cp = lead & 0x0fu; minimum = 0x800u; }
                    else if (lead >= 0xf0u && lead <= 0xf4u) { extra = 3; cp = lead & 0x07u; minimum = 0x10000u; }
                    else return false;
                    if (src_.size() - pos_ < extra) return false;
                    for (unsigned i = 0; i < extra; ++i) {
                        const u8 next = static_cast<u8>(src_[pos_++]);
                        if ((next & 0xc0u) != 0x80u) return false;
                        cp = (cp << 6) | (next & 0x3fu);
                    }
                    if (cp < minimum || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) return false;
                    out.append(src_.substr(start, extra + 1));
                }
            }
        }
        return false;
    }

    bool parseNumber(JsonVal& out) {
        const size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        auto digit = [](char c) { return c >= '0' && c <= '9'; };
        if (pos_ >= src_.size()) return false;
        if (src_[pos_] == '0') {
            ++pos_;
            if (pos_ < src_.size() && digit(src_[pos_])) return false;
        } else {
            if (src_[pos_] < '1' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && digit(src_[pos_])) ++pos_;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !digit(src_[pos_])) return false;
            while (pos_ < src_.size() && digit(src_[pos_])) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !digit(src_[pos_])) return false;
            while (pos_ < src_.size() && digit(src_[pos_])) ++pos_;
        }
        const std::string sub(src_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        const f64 v = std::strtod(sub.c_str(), &endPtr);
        if (!endPtr || endPtr != sub.c_str() + sub.size() || !std::isfinite(v)) return false;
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
        std::unordered_set<std::string> keys;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            if (!keys.insert(key).second) return false;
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
        oss.precision(std::numeric_limits<f64>::max_digits10);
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

bool isReadOnlyToolName(std::string_view name) {
    if (name.starts_with("diagnostics.") || name.starts_with("measure.")) return true;
    return name == "app.describe" || name == "scene.catalogue" || name == "scene.inspect" ||
           name == "scene.file" || name == "scene.file.changes" || name == "scene.file.wait" ||
           name == "scene.export.read" || name == "scene.share" || name == "mesh.inspect" ||
           name == "spline.inspect" || name == "material.list" || name == "material.inspect" ||
           name == "uv.inspect" || name == "animation.inspect" || name == "animation.sampleTransforms" ||
           name == "view.pick" || name == "view.project" || name == "view.windows" ||
           name == "render.inspect" || name == "render.pixels" || name == "docs.get" ||
           name == "docs.inspect" || name == "docs.search" || name == "plugins.list" ||
           name == "plugins.describe" || name == "authorData.list" || name == "authorData.get" ||
           name == "authorData.inspect" || name == "programs.describe" || name == "programs.status" ||
           name == "programs.job" || name == "fields.list" || name == "fields.read" ||
           name == "instance.files" || name == "stock.audit" || name == "collab.describe" || name == "collab.events" ||
           name == "collab.session.inspect" || name == "collab.request.status" || name == "collab.claim.list";
}

bool coerceJsonToArg(const JsonVal& jv, ArgType expected, const SceneStore& scene, CommandArg& out) {
    auto resolveEntity = [&](const JsonVal& v, EntityId& outId) -> bool {
        if (v.kind == JsonVal::Kind::Null) {
            outId = EntityId::invalid();
            return true;
        }
        if (v.kind == JsonVal::Kind::Number) {
            if (!std::isfinite(v.nVal) || v.nVal < 0.0 || v.nVal > 4294967295.0 || std::trunc(v.nVal) != v.nVal) return false;
            outId = EntityId{static_cast<u32>(v.nVal)};
            return true;
        }
        if (v.kind == JsonVal::Kind::String) {
            if (v.sVal.empty()) {
                outId = EntityId::invalid();
                return true;
            }
            if (auto g = Guid128::fromHex(v.sVal)) {
                outId = scene.findByGuid(*g);
                return outId.isValid();
            }
            {
                // Decimal handle strings must not wrap or accept signs/whitespace.
                u64 raw = 0;
                bool decimal = true;
                for (char digit : v.sVal) {
                    if (digit < '0' || digit > '9' || raw > (4294967295ull - static_cast<u64>(digit - '0')) / 10ull) {
                        decimal = false; break;
                    }
                    raw = raw * 10u + static_cast<u64>(digit - '0');
                }
                if (decimal) {
                    EntityId cand{static_cast<u32>(raw)};
                    if (scene.isAlive(cand)) { outId = cand; return true; }
                }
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
        if (jv.kind != JsonVal::Kind::Number || !std::isfinite(jv.nVal) || std::trunc(jv.nVal) != jv.nVal ||
            jv.nVal < -9223372036854775808.0 || jv.nVal >= 9223372036854775808.0) return false;
        out = static_cast<i64>(jv.nVal);
        return true;
    case ArgType::Double:
        if (jv.kind != JsonVal::Kind::Number || !std::isfinite(jv.nVal)) return false;
        out = jv.nVal;
        return true;
    case ArgType::UInt32:
        if (jv.kind != JsonVal::Kind::Number || !std::isfinite(jv.nVal) || jv.nVal < 0.0 ||
            jv.nVal > 4294967295.0 || std::trunc(jv.nVal) != jv.nVal) return false;
        out = static_cast<u32>(jv.nVal);
        return true;
    case ArgType::String:
        if (jv.kind == JsonVal::Kind::String) { out = jv.sVal; return true; }
        return false;
    case ArgType::Vec3d:
        if (jv.kind != JsonVal::Kind::Array || jv.aVal.size() != 3) return false;
        if (jv.aVal[0].kind != JsonVal::Kind::Number || jv.aVal[1].kind != JsonVal::Kind::Number || jv.aVal[2].kind != JsonVal::Kind::Number) return false;
        if (!std::isfinite(jv.aVal[0].nVal) || !std::isfinite(jv.aVal[1].nVal) || !std::isfinite(jv.aVal[2].nVal)) return false;
        out = Vec3d{jv.aVal[0].nVal, jv.aVal[1].nVal, jv.aVal[2].nVal};
        return true;
    case ArgType::Mat4d: {
        if (jv.kind != JsonVal::Kind::Array || jv.aVal.size() != 16) return false;
        Mat4d m{};
        for (int i = 0; i < 16; ++i) {
            if (jv.aVal[i].kind != JsonVal::Kind::Number || !std::isfinite(jv.aVal[i].nVal)) return false;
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
            if (!resolveEntity(el, id) || !id.isValid()) return false;
            list.push_back(id);
        }
        out = std::move(list);
        return true;
    }
    case ArgType::Material: {
        if (jv.kind != JsonVal::Kind::Object) return false;
        MaterialRecord m{};
        auto readNum = [](const JsonVal& v, f64& dst) -> bool {
            if (v.kind != JsonVal::Kind::Number || !std::isfinite(v.nVal)) return false;
            dst = v.nVal;
            return true;
        };
        for (const auto& [k, v] : jv.oVal) {
            f64 num = 0.0;
            if (k == "name") {
                if (v.kind != JsonVal::Kind::String) return false;
                m.name = v.sVal;
            } else if (k == "uid") {
                if (v.kind != JsonVal::Kind::String) return false;
                if (auto g = Guid128::fromHex(v.sVal)) m.uid = *g;
                else return false;
            } else if (k == "h" || k == "hue") {
                if (!readNum(v, num) || num < -360000.0 || num > 360000.0) return false;
                m.h = num;
            } else if (k == "s" || k == "saturation") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.s = num;
            } else if (k == "l" || k == "lightness") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.l = num;
            } else if (k == "emm" || k == "emission") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.emm = num;
            } else if (k == "rough" || k == "roughness") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.rough = num;
            } else if (k == "metal" || k == "metallic") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.metal = num;
            } else if (k == "opac" || k == "opacity") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.opac = num;
            } else if (k == "bump") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.bump = num;
            } else if (k == "heightBump") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.heightBump = num;
            } else if (k == "sss") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.sss = num;
            } else if (k == "sssRadius") {
                if (!readNum(v, num) || num < 0.0 || num > 100000.0) return false;
                m.sssRadius = num;
            } else if (k == "ior") {
                if (!readNum(v, num) || num < 1.0 || num > 4.0) return false;
                m.ior = num;
            } else if (k == "aoStrength") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.aoStrength = num;
            } else if (k == "alphaCutoff") {
                if (!readNum(v, num) || num < 0.0 || num > 100.0) return false;
                m.alphaCutoff = num;
            } else if (k == "alphaMode") {
                if (!readNum(v, num) || std::trunc(num) != num || num < 0.0 || num > 2.0) return false;
                m.alphaMode = static_cast<u32>(num);
            } else if (k == "normalY") {
                if (!readNum(v, num) || (num != 1.0 && num != -1.0)) return false;
                m.normalY = num;
            } else if (k == "opacityChannel" || k == "roughChannel" || k == "metalChannel" || k == "aoChannel") {
                if (!readNum(v, num) || std::trunc(num) != num || num < 0.0 || num > 4.0) return false;
                if (k == "opacityChannel") m.opacityChannel = static_cast<u32>(num);
                else if (k == "roughChannel") m.roughChannel = static_cast<u32>(num);
                else if (k == "metalChannel") m.metalChannel = static_cast<u32>(num);
                else m.aoChannel = static_cast<u32>(num);
            } else {
                return false;
            }
        }
        out = std::move(m);
        return true;
    }
    default:
        if (jv.kind == JsonVal::Kind::Null)   { out = std::monostate{}; return true; }
        if (jv.kind == JsonVal::Kind::Bool)   { out = jv.bVal; return true; }
        if (jv.kind == JsonVal::Kind::Number) { if (!std::isfinite(jv.nVal)) return false; out = jv.nVal; return true; }
        if (jv.kind == JsonVal::Kind::String) { out = jv.sVal; return true; }
        if (jv.kind == JsonVal::Kind::Array || jv.kind == JsonVal::Kind::Object) { out = jsonSerialize(jv); return true; }
        return false;
    }
}

bool extractRefSpec(const JsonVal& v, std::string_view& outSpec) {
    if (v.kind == JsonVal::Kind::String && v.sVal.starts_with("$ref:")) {
        outSpec = std::string_view(v.sVal).substr(5);
        return true;
    }
    if (v.kind == JsonVal::Kind::Object && v.oVal.size() == 1u &&
        v.oVal[0].first == "$ref" && v.oVal[0].second.kind == JsonVal::Kind::String) {
        outSpec = v.oVal[0].second.sVal;
        if (outSpec.starts_with("$ref:")) outSpec.remove_prefix(5);
        return true;
    }
    return false;
}

bool resolveRefTargetIndex(std::string_view target,
                           size_t currentIndex,
                           const std::unordered_map<std::string, size_t>* aliases,
                           size_t& outIdx) {
    if (target.empty()) return false;
    if (aliases) {
        if (auto it = aliases->find(std::string(target)); it != aliases->end() && it->second < currentIndex) {
            outIdx = it->second;
            return true;
        }
    }
    size_t index = 0;
    const auto result = std::from_chars(target.data(), target.data() + target.size(), index);
    if (result.ec == std::errc{} && result.ptr == target.data() + target.size() && index < currentIndex) {
        outIdx = index;
        return true;
    }
    return false;
}

bool validateRefsRecursive(const JsonVal& v,
                           size_t callIdx,
                           const std::unordered_map<std::string, size_t>& aliases,
                           bool& outFoundRef,
                           std::string& outErr) {
    std::string_view spec;
    if (extractRefSpec(v, spec)) {
        outFoundRef = true;
        const size_t dot = spec.find('.');
        const std::string_view target = (dot == std::string_view::npos) ? spec : spec.substr(0, dot);
        size_t idx = 0;
        if (!resolveRefTargetIndex(target, callIdx, &aliases, idx)) {
            outErr = "Batch item " + std::to_string(callIdx) + ": invalid $ref '" + std::string(spec) + "'";
            return false;
        }
        return true;
    }
    if (v.kind == JsonVal::Kind::Array) {
        for (const auto& el : v.aVal) {
            if (!validateRefsRecursive(el, callIdx, aliases, outFoundRef, outErr)) return false;
        }
    } else if (v.kind == JsonVal::Kind::Object) {
        for (const auto& [k, val] : v.oVal) {
            (void)k;
            if (!validateRefsRecursive(val, callIdx, aliases, outFoundRef, outErr)) return false;
        }
    }
    return true;
}

bool preflightArgumentShape(const JsonVal& value, ArgType type, const SceneStore& scene) {
    std::string_view ref;
    if (extractRefSpec(value, ref)) return true;
    const auto entityShape = [](const JsonVal& entity, bool allowNull) {
        if (entity.kind == JsonVal::Kind::String) return allowNull || !entity.sVal.empty();
        if (entity.kind == JsonVal::Kind::Null) return allowNull;
        return entity.kind == JsonVal::Kind::Number && std::isfinite(entity.nVal) &&
               entity.nVal >= 0 && entity.nVal <= 4294967295.0 && std::trunc(entity.nVal) == entity.nVal;
    };
    if (type == ArgType::EntityId) return entityShape(value, true);
    if (type == ArgType::EntityList || type == ArgType::Vec3d || type == ArgType::Mat4d) {
        if (value.kind != JsonVal::Kind::Array) return false;
        if (type == ArgType::Vec3d && value.aVal.size() != 3) return false;
        if (type == ArgType::Mat4d && value.aVal.size() != 16) return false;
        for (const auto& item : value.aVal) {
            if (extractRefSpec(item, ref)) continue;
            if (type == ArgType::EntityList) {
                if (!entityShape(item, false)) return false;
            } else if (item.kind != JsonVal::Kind::Number || !std::isfinite(item.nVal)) return false;
        }
        return true;
    }
    CommandArg converted{};
    return coerceJsonToArg(value, type, scene, converted);
}

bool preflightBatchCall(const JsonVal& callObj,
                        size_t callIdx,
                        const CommandBus& bus,
                        const SceneStore& scene,
                        std::unordered_map<std::string, size_t>& aliases,
                        std::string& outErr) {
    if (callObj.kind != JsonVal::Kind::Object) {
        outErr = "Batch item " + std::to_string(callIdx) + " must be a JSON object";
        return false;
    }
    const JsonVal* toolV = callObj.find("tool");
    if (!toolV) toolV = callObj.find("name");
    if (!toolV || toolV->kind != JsonVal::Kind::String || toolV->sVal.empty()) {
        outErr = "Batch item " + std::to_string(callIdx) + " missing string field 'tool'/'name'";
        return false;
    }
    const std::string& toolName = toolV->sVal;
    if (toolName == "api.batch" || toolName.starts_with("collab.")) {
        outErr = "Batch item " + std::to_string(callIdx) + ": forbidden nested command '" + toolName + "' inside api.batch";
        return false;
    }
    const CommandSchema* foundSchema = nullptr;
    for (const CommandSchema* s : bus.schemas()) {
        if (s->name == toolName) { foundSchema = s; break; }
    }
    if (!foundSchema) {
        outErr = "Batch item " + std::to_string(callIdx) + ": unknown tool '" + toolName + "'";
        return false;
    }
    if (const JsonVal* asV = callObj.find("as")) {
        const auto letter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
        if (asV->kind != JsonVal::Kind::String || asV->sVal.empty() || !letter(asV->sVal.front()) ||
            !std::all_of(asV->sVal.begin(), asV->sVal.end(), [&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '_'; })) {
            outErr = "Batch item " + std::to_string(callIdx) + ": 'as' must match [A-Za-z][A-Za-z0-9_]*";
            return false;
        }
        if (aliases.contains(asV->sVal)) {
            outErr = "Batch item " + std::to_string(callIdx) + ": duplicate batch alias '" + asV->sVal + "'";
            return false;
        }
    }
    const JsonVal* argsV = callObj.find("args");
    if (argsV && argsV->kind != JsonVal::Kind::Object) {
        outErr = "Batch item " + std::to_string(callIdx) + ": 'args' must be a JSON object";
        return false;
    }
    // Verify all provided keys are declared and have valid types (skipping $ref placeholders whose runtime value isn't produced yet)
    if (argsV) {
        for (const auto& [k, v] : argsV->oVal) {
            const CommandParamSchema* param = nullptr;
            for (const auto& p : foundSchema->params) {
                if (p.name == k) { param = &p; break; }
            }
            if (!param) {
                outErr = "Batch item " + std::to_string(callIdx) + ": unknown parameter '" + k + "' for tool '" + toolName + "'";
                return false;
            }
            bool hasRef = false;
            if (!validateRefsRecursive(v, callIdx, aliases, hasRef, outErr)) return false;
            // Defer only unresolved values, never direct siblings/array shape.
            // Earlier steps may create referenced entities; their existence is
            // checked at dispatch, while direct scalar types are known now.
            if (!preflightArgumentShape(v, param->type, scene)) {
                outErr = "Batch item " + std::to_string(callIdx) + ": invalid JSON argument type for '" + k + "' in tool '" + toolName + "'";
                return false;
            }
        }
    }
    // Verify all required parameters are present
    for (const auto& p : foundSchema->params) {
        if (p.required && (!argsV || !argsV->find(p.name))) {
            outErr = "Batch item " + std::to_string(callIdx) + ": missing required parameter '" + p.name + "' for tool '" + toolName + "'";
            return false;
        }
    }
    if (const JsonVal* asV = callObj.find("as"); asV && asV->kind == JsonVal::Kind::String && !asV->sVal.empty()) {
        aliases[asV->sVal] = callIdx;
    }
    return true;
}

CommandResult invokeToolFromJson(const JsonVal& callObj,
                                 CommandBus& bus,
                                 SceneStore& scene,
                                 const std::vector<CommandResult>* prevResults = nullptr,
                                 const std::unordered_map<std::string, size_t>* aliases = nullptr) {
    const JsonVal* toolV = callObj.find("tool");
    if (!toolV) toolV = callObj.find("name");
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

    auto resolveSingleRef = [&](std::string_view spec, JsonVal& outResolved) -> bool {
        if (!prevResults) return false;
        const size_t dot = spec.find('.');
        const std::string_view target = (dot == std::string_view::npos) ? spec : spec.substr(0, dot);
        std::string_view field = (dot == std::string_view::npos) ? std::string_view{} : spec.substr(dot + 1);
        size_t idx = 0;
        if (!resolveRefTargetIndex(target, prevResults->size(), aliases, idx)) return false;
        const CommandResult& prev = (*prevResults)[idx];
        if (!prev.ok) return false;

        if (field.starts_with("value.")) field.remove_prefix(6);
        if (field == "message") {
            outResolved.kind = JsonVal::Kind::String;
            outResolved.sVal = prev.message;
            return true;
        }
        if (field == "guid" || field == "hash") {
            if (prev.affectedEntity.isValid() && scene.isAlive(prev.affectedEntity)) {
                outResolved.kind = JsonVal::Kind::String;
                outResolved.sVal = scene.guids()[scene.toDense(prev.affectedEntity)].toHex();
                return true;
            }
        }
        if (field.empty() || field == "entity" || field == "id") {
            if (prev.affectedEntity.isValid()) {
                outResolved.kind = JsonVal::Kind::Number;
                outResolved.nVal = static_cast<f64>(prev.affectedEntity.raw);
                return true;
            }
            if (field.empty()) {
                JsonParser jp(prev.message);
                JsonVal parsed{};
                if (jp.parse(parsed)) { outResolved = std::move(parsed); return true; }
                outResolved.kind = JsonVal::Kind::String;
                outResolved.sVal = prev.message;
                return true;
            }
        }
        // Fallback: parse prev.message JSON and traverse dotted field path (e.g. "hash", "material.uid", "objects.0.hash")
        JsonParser jp(prev.message);
        JsonVal cur{};
        if (!jp.parse(cur)) return false;
        const JsonVal* ptr = &cur;
        size_t pos = 0;
        while (pos < field.size() && ptr) {
            const size_t nextDot = field.find('.', pos);
            const std::string_view seg = (nextDot == std::string_view::npos) ? field.substr(pos) : field.substr(pos, nextDot - pos);
            if (ptr->kind == JsonVal::Kind::Object) {
                ptr = ptr->find(seg);
            } else if (ptr->kind == JsonVal::Kind::Array) {
                size_t index = 0;
                const auto parsed = std::from_chars(seg.data(), seg.data() + seg.size(), index);
                if (parsed.ec == std::errc{} && parsed.ptr == seg.data() + seg.size() && index < ptr->aVal.size()) ptr = &ptr->aVal[index];
                else ptr = nullptr;
            } else {
                ptr = nullptr;
            }
            if (nextDot == std::string_view::npos) break;
            pos = nextDot + 1;
        }
        if (ptr) {
            outResolved = *ptr;
            return true;
        }
        return false;
    };

    auto substituteRefsRecursive = [&](auto& self, const JsonVal& v, JsonVal& outV, std::string& errOut) -> bool {
        std::string_view spec;
        if (extractRefSpec(v, spec)) {
            if (!resolveSingleRef(spec, outV)) {
                errOut = "Failed to resolve $ref '" + std::string(spec) + "'";
                return false;
            }
            return true;
        }
        if (v.kind == JsonVal::Kind::Array) {
            outV.kind = JsonVal::Kind::Array;
            outV.aVal.clear();
            outV.aVal.reserve(v.aVal.size());
            for (const auto& el : v.aVal) {
                JsonVal sub{};
                if (!self(self, el, sub, errOut)) return false;
                outV.aVal.push_back(std::move(sub));
            }
            return true;
        }
        if (v.kind == JsonVal::Kind::Object) {
            outV.kind = JsonVal::Kind::Object;
            outV.oVal.clear();
            outV.oVal.reserve(v.oVal.size());
            for (const auto& [ok, ov] : v.oVal) {
                JsonVal sub{};
                if (!self(self, ov, sub, errOut)) return false;
                outV.oVal.emplace_back(ok, std::move(sub));
            }
            return true;
        }
        outV = v;
        return true;
    };

    CommandArgs cargs;
    if (const JsonVal* argsV = callObj.find("args")) {
        if (argsV->kind != JsonVal::Kind::Object) {
            return {false, "Field 'args' must be a JSON object"};
        }
        for (const auto& [k, v] : argsV->oVal) {
            const CommandParamSchema* param = nullptr;
            for (const auto& p : foundSchema->params) {
                if (p.name == k) { param = &p; break; }
            }
            if (!param) {
                return {false, "Unknown parameter '" + k + "' for tool '" + toolName + "'"};
            }
            JsonVal resolvedV{};
            const JsonVal* useV = &v;
            if (prevResults) {
                std::string refErr;
                if (!substituteRefsRecursive(substituteRefsRecursive, v, resolvedV, refErr)) {
                    return {false, refErr};
                }
                useV = &resolvedV;
            }
            CommandArg converted{};
            if (!coerceJsonToArg(*useV, param->type, scene, converted)) {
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
        oss << "{\"ok\":true,\"version\":\"1.3.0\",\"tools\":[";
        const auto list = bus.schemas();
        for (size_t i = 0; i < list.size(); ++i) {
            if (i > 0) oss << ",";
            const CommandSchema* s = list[i];
            oss << "{\"name\":" << jsonEscape(s->name)
                << ",\"description\":" << jsonEscape(s->description)
                << ",\"annotations\":{\"readOnlyHint\":" << (isReadOnlyToolName(s->name) ? "true" : "false") << "}"
                << ",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{";
            bool firstReq = true;
            std::ostringstream reqOss;
            for (size_t pi = 0; pi < s->params.size(); ++pi) {
                if (pi > 0) oss << ",";
                const auto& p = s->params[pi];
                oss << jsonEscape(p.name) << ":{";
                if (const char* jst = jsonSchemaTypeName(p.type)) {
                    oss << "\"type\":" << jsonEscape(jst);
                }
                oss << "}";
                if (p.required) {
                    if (!firstReq) reqOss << ",";
                    firstReq = false;
                    reqOss << jsonEscape(p.name);
                }
            }
            oss << "}";
            if (!firstReq) oss << ",\"required\":[" << reqOss.str() << "]";
            oss << "},\"params\":[";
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
        const u32 lim = scene.count();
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
                << ",\"pos\":[" << (wp.x * 1000.0) << "," << (wp.y * 1000.0) << "," << (wp.z * 1000.0) << "]}";
        }
        oss << "]}";
        return oss.str();
    }

    auto executeValidatedBatch = [&](const JsonVal& listArr, bool stopOnError, bool atomic) -> std::string {
        if (atomic && !stopOnError) {
            return "{\"ok\":false,\"message\":\"atomic:true cannot be combined with continueOnError:true\",\"results\":[]}";
        }
        std::unordered_map<std::string, size_t> aliases;
        for (size_t i = 0; i < listArr.aVal.size(); ++i) {
            std::string err;
            if (!preflightBatchCall(listArr.aVal[i], i, bus, scene, aliases, err)) {
                return "{\"ok\":false,\"message\":" + jsonEscape(err) + ",\"results\":[]}";
            }
            if (atomic) {
                const JsonVal* tn = listArr.aVal[i].find("tool");
                if (!tn) tn = listArr.aVal[i].find("name");
                if (tn && tn->kind == JsonVal::Kind::String) {
                    const std::string& nm = tn->sVal;
                    if (!allowsAtomicCommand(nm)) {
                        return "{\"ok\":false,\"message\":" + jsonEscape("Command is not allowed inside an atomic batch: " + nm) + ",\"results\":[]}";
                    }
                }
            }
        }
        bool allOk = true;
        int failedIndex = -1;
        std::vector<CommandResult> prevResults;
        prevResults.reserve(listArr.aVal.size());
        JobSystem batchJobs(1);
        std::ostringstream oss;
        if (atomic && !scene.beginAtomicBatch(listArr.aVal.size())) {
            return R"({"ok":false,"atomic":true,"rolledBack":false,"completed":0,"message":"Cannot reserve atomic history","results":[]})";
        }
        oss << "{\"results\":[";
        for (size_t i = 0; i < listArr.aVal.size(); ++i) {
            if (i > 0) oss << ",";
            const auto& c = listArr.aVal[i];
            CommandResult r = invokeToolFromJson(c, bus, scene, &prevResults, &aliases);
            scene.evaluateHierarchy(batchJobs);
            if (atomic && scene.atomicBatchFailed()) r = {false, "Atomic history budget exceeded"};
            if (!r.ok) {
                allOk = false;
                if (failedIndex < 0) failedIndex = static_cast<int>(i);
            }
            oss << serializeResult(r, scene);
            prevResults.push_back(std::move(r));
            if (!prevResults.back().ok && (atomic || stopOnError)) break;
        }
        u32 completedCount = 0u;
        for (const auto& r : prevResults) if (r.ok) ++completedCount;
        bool rolledBack = false;
        if (atomic) {
            if (allOk && !scene.commitAtomicBatch()) {
                allOk = false;
                failedIndex = static_cast<int>(prevResults.size()) - 1;
            }
            if (!allOk) {
                rolledBack = scene.rollbackAtomicBatch();
                scene.evaluateHierarchy(batchJobs);
                if (rolledBack) completedCount = 0u;
            }
        }
        oss << "],\"ok\":" << (allOk ? "true" : "false")
            << ",\"completed\":" << completedCount;
        if (atomic) {
            oss << ",\"atomic\":true,\"rolledBack\":" << (rolledBack ? "true" : "false");
            if (failedIndex >= 0) oss << ",\"failedIndex\":" << failedIndex;
            if (!allOk && !rolledBack) oss << R"(,"message":"Atomic rollback incomplete")";
            else if (!allOk && !prevResults.empty() && prevResults.back().ok)
                oss << R"(,"message":"Cannot reserve atomic history for commit")";
        }
        oss << "}";
        return oss.str();
    };

    if (op == "call") {
        const JsonVal* callTool = root.find("tool");
        if (!callTool) callTool = root.find("name");
        if (callTool && callTool->kind == JsonVal::Kind::String && callTool->sVal == "api.batch") {
            const JsonVal* aV = root.find("args");
            if (!aV || aV->kind != JsonVal::Kind::Object) {
                return "{\"ok\":false,\"message\":\"Missing required parameter 'commands' for tool 'api.batch'\"}";
            }
            for (const auto& [k, _] : aV->oVal) {
                if (k != "commands" && k != "continueOnError" && k != "atomic") {
                    return "{\"ok\":false,\"message\":" + jsonEscape("Unknown parameter '" + k + "' for tool 'api.batch'") + "}";
                }
            }
            const JsonVal* cmdsV = aV->find("commands");
            if (!cmdsV || cmdsV->kind != JsonVal::Kind::Array) {
                return "{\"ok\":false,\"message\":\"Missing array parameter 'commands' for tool 'api.batch'\"}";
            }
            const JsonVal* contV = aV->find("continueOnError");
            if (contV && contV->kind != JsonVal::Kind::Bool) {
                return "{\"ok\":false,\"message\":\"Parameter 'continueOnError' must be boolean\"}";
            }
            const JsonVal* atomV = aV->find("atomic");
            if (atomV && atomV->kind != JsonVal::Kind::Bool) {
                return "{\"ok\":false,\"message\":\"Parameter 'atomic' must be boolean\"}";
            }
            const bool stopOnError = (!contV || !contV->bVal);
            const bool atomic = (atomV && atomV->bVal);
            return executeValidatedBatch(*cmdsV, stopOnError, atomic);
        }
        return serializeResult(invokeToolFromJson(root, bus, scene, nullptr), scene);
    }

    if (op == "batch" || op == "api.batch") {
        const JsonVal* callsV = root.find("commands");
        if (!callsV) callsV = root.find("calls");
        if (!callsV || callsV->kind != JsonVal::Kind::Array) {
            return "{\"ok\":false,\"message\":\"Missing array field 'commands'/'calls'\"}";
        }
        bool stopOnError = true;
        const JsonVal* contV = root.find("continueOnError");
        const JsonVal* stopV = root.find("stopOnError");
        const JsonVal* atomV = root.find("atomic");
        if ((contV && contV->kind != JsonVal::Kind::Bool) ||
            (stopV && stopV->kind != JsonVal::Kind::Bool) ||
            (atomV && atomV->kind != JsonVal::Kind::Bool))
            return "{\"ok\":false,\"message\":\"Batch flags must be boolean\",\"results\":[]}";
        if (contV) {
            stopOnError = !contV->bVal;
        } else if (stopV) {
            stopOnError = stopV->bVal;
        }
        const bool atomic = (atomV && atomV->bVal);
        return executeValidatedBatch(*callsV, stopOnError, atomic);
    }

    return "{\"ok\":false,\"message\":" + jsonEscape("Unsupported op: " + op) + "}";
}

} // namespace frame::editor
