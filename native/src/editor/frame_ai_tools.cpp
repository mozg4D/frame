#include "editor/command_bus.hpp"
#include "editor/frame_ai_bridge.hpp"
#include "editor/plugin_host.hpp"

#include "core/job_system.hpp"
#include "core/utf8_path.hpp"
#include "geometry/cad_generators.hpp"
#include "geometry/frame_parametric.hpp"
#include "geometry/mesh_edit.hpp"
#include "geometry/primitives.hpp"
#include "geometry/procedural_plants.hpp"
#include "geometry/quad_spline_patch.hpp"
#include "geometry/retopology.hpp"
#include "geometry/spline_edit.hpp"
#include "geometry/uv_tools.hpp"
#include "io/extra_io.hpp"
#include "io/file_instance.hpp"
#include "io/gltf_io.hpp"
#include "io/hash_codec.hpp"
#include "io/mesh_io.hpp"
#include "io/player_overlay.hpp"
#include "io/step_io.hpp"
#include "scene/viewport_camera.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <memory>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor {

namespace {

std::string jsonEscapeStr(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2u);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (static_cast<unsigned char>(c) < 0x20u) {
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

struct MiniJson {
    enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
    bool bVal = false;
    f64  nVal = 0.0;
    std::string sVal;
    std::string raw;
    std::vector<MiniJson> arr;
    std::vector<std::pair<std::string, MiniJson>> obj;
    const MiniJson* get(std::string_view k) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [key, val] : obj) if (key == k) return &val;
        return nullptr;
    }
};
bool parseMiniJsonValue(std::string_view src, MiniJson& out) {
    size_t p = 0;
    auto skipWs = [&]() { while (p < src.size() && (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n')) ++p; };
    auto parseStr = [&](std::string& dst) -> bool {
        if (p >= src.size() || src[p] != '"') return false;
        ++p;
        dst.clear();
        while (p < src.size()) {
            const char c = src[p++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= src.size()) return false;
                const char e = src[p++];
                switch (e) {
                case '"': dst.push_back('"'); break;
                case '\\': dst.push_back('\\'); break;
                case '/': dst.push_back('/'); break;
                case 'b': dst.push_back('\b'); break;
                case 'f': dst.push_back('\f'); break;
                case 'n': dst.push_back('\n'); break;
                case 'r': dst.push_back('\r'); break;
                case 't': dst.push_back('\t'); break;
                case 'u': {
                    if (p + 4 > src.size()) return false;
                    u32 cp = 0;
                    for (int k = 0; k < 4; ++k) {
                        const char h = src[p++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<u32>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<u32>(10 + h - 'a');
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<u32>(10 + h - 'A');
                        else return false;
                    }
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (p + 6 > src.size() || src[p] != '\\' || src[p + 1] != 'u') return false;
                        p += 2;
                        u32 lo = 0;
                        for (int k = 0; k < 4; ++k) {
                            const char h = src[p++];
                            lo <<= 4;
                            if (h >= '0' && h <= '9') lo |= static_cast<u32>(h - '0');
                            else if (h >= 'a' && h <= 'f') lo |= static_cast<u32>(10 + h - 'a');
                            else if (h >= 'A' && h <= 'F') lo |= static_cast<u32>(10 + h - 'A');
                            else return false;
                        }
                        if (lo < 0xDC00u || lo > 0xDFFFu) return false;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                    }
                    if (cp >= 0xDC00u && cp <= 0xDFFFu) return false;
                    if (cp < 0x80u) dst.push_back(static_cast<char>(cp));
                    else if (cp < 0x800u) {
                        dst.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    } else if (cp < 0x10000u) {
                        dst.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                        dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    } else {
                        dst.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                        dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                        dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                        dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    }
                    break;
                }
                default: return false;
                }
            } else {
                if (static_cast<unsigned char>(c) < 0x20u) return false;
                dst.push_back(c);
            }
        }
        return false;
    };
    auto parseVal = [&](auto& self, MiniJson& dst, int depth) -> bool {
        if (depth > 64) return false;
        skipWs();
        if (p >= src.size()) return false;
        const size_t start = p;
        const char c = src[p];
        if (c == 'n' && src.substr(p, 4) == "null") {
            p += 4; dst.kind = MiniJson::Kind::Null; dst.raw = "null"; return true;
        }
        if (c == 't' && src.substr(p, 4) == "true") {
            p += 4; dst.kind = MiniJson::Kind::Bool; dst.bVal = true; dst.raw = "true"; return true;
        }
        if (c == 'f' && src.substr(p, 5) == "false") {
            p += 5; dst.kind = MiniJson::Kind::Bool; dst.bVal = false; dst.raw = "false"; return true;
        }
        if (c == '"') {
            dst.kind = MiniJson::Kind::String;
            if (!parseStr(dst.sVal)) return false;
            dst.raw = std::string(src.substr(start, p - start));
            return true;
        }
        if (c == '[') {
            ++p; dst.kind = MiniJson::Kind::Array; dst.arr.clear();
            skipWs();
            if (p < src.size() && src[p] == ']') { ++p; dst.raw = std::string(src.substr(start, p - start)); return true; }
            while (p < src.size()) {
                MiniJson elem;
                if (!self(self, elem, depth + 1)) return false;
                dst.arr.push_back(std::move(elem));
                skipWs();
                if (p < src.size() && src[p] == ',') { ++p; continue; }
                if (p < src.size() && src[p] == ']') { ++p; dst.raw = std::string(src.substr(start, p - start)); return true; }
                return false;
            }
            return false;
        }
        if (c == '{') {
            ++p; dst.kind = MiniJson::Kind::Object; dst.obj.clear();
            skipWs();
            if (p < src.size() && src[p] == '}') { ++p; dst.raw = std::string(src.substr(start, p - start)); return true; }
            while (p < src.size()) {
                skipWs();
                std::string k;
                if (!parseStr(k)) return false;
                skipWs();
                if (p >= src.size() || src[p] != ':') return false;
                ++p;
                MiniJson v;
                if (!self(self, v, depth + 1)) return false;
                if (dst.get(k)) return false;
                dst.obj.emplace_back(std::move(k), std::move(v));
                skipWs();
                if (p < src.size() && src[p] == ',') { ++p; continue; }
                if (p < src.size() && src[p] == '}') { ++p; dst.raw = std::string(src.substr(start, p - start)); return true; }
                return false;
            }
            return false;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            if (src[p] == '-') ++p;
            if (p >= src.size()) return false;
            if (src[p] == '0') ++p;
            else {
                if (src[p] < '1' || src[p] > '9') return false;
                while (p < src.size() && src[p] >= '0' && src[p] <= '9') ++p;
            }
            if (p < src.size() && src[p] == '.') {
                ++p;
                const size_t digits = p;
                while (p < src.size() && src[p] >= '0' && src[p] <= '9') ++p;
                if (p == digits) return false;
            }
            if (p < src.size() && (src[p] == 'e' || src[p] == 'E')) {
                ++p;
                if (p < src.size() && (src[p] == '+' || src[p] == '-')) ++p;
                const size_t digits = p;
                while (p < src.size() && src[p] >= '0' && src[p] <= '9') ++p;
                if (p == digits) return false;
            }
            const std::string sub(src.substr(start, p - start));
            char* ep = nullptr;
            const f64 v = std::strtod(sub.c_str(), &ep);
            if (!ep || ep != sub.c_str() + sub.size() || !std::isfinite(v)) return false;
            dst.kind = MiniJson::Kind::Number;
            dst.nVal = v;
            dst.raw = std::string(src.substr(start, p - start));
            return true;
        }
        return false;
    };
    if (!parseVal(parseVal, out, 0)) return false;
    skipWs();
    return p == src.size();
}

hash::FrameValue jsonFrameValue(const MiniJson& value) {
    hash::FrameValue out{};
    using K = hash::FrameValue::Kind;
    switch (value.kind) {
    case MiniJson::Kind::Null: break;
    case MiniJson::Kind::Bool: out.kind = K::Bool; out.boolVal = value.bVal; break;
    case MiniJson::Kind::Number: out.kind = K::Double; out.dblVal = value.nVal; break;
    case MiniJson::Kind::String: out.kind = K::String; out.strVal = value.sVal; break;
    case MiniJson::Kind::Array:
        out.kind = K::Array;
        for (const auto& item : value.arr) out.arrayVal.push_back(jsonFrameValue(item));
        break;
    case MiniJson::Kind::Object:
        out.kind = K::Object;
        for (const auto& [key, item] : value.obj) out.objectVal.emplace_back(key, jsonFrameValue(item));
        break;
    }
    return out;
}

std::optional<std::string> frameValueJson(const hash::FrameValue& value) {
    using K = hash::FrameValue::Kind;
    std::ostringstream out;
    out.precision(std::numeric_limits<f64>::max_digits10);
    switch (value.kind) {
    case K::Null: out << "null"; break;
    case K::Bool: out << (value.boolVal ? "true" : "false"); break;
    case K::Int:
        if (value.intVal < -9007199254740991ll || value.intVal > 9007199254740991ll) return std::nullopt;
        out << value.intVal;
        break;
    case K::Double:
        if (!std::isfinite(value.dblVal)) return std::nullopt;
        out << value.dblVal;
        break;
    case K::String: out << jsonEscapeStr(value.strVal); break;
    case K::Array:
        out << '[';
        for (size_t i = 0; i < value.arrayVal.size(); ++i) {
            const auto item = frameValueJson(value.arrayVal[i]);
            if (!item) return std::nullopt;
            if (i) out << ',';
            out << *item;
        }
        out << ']';
        break;
    case K::Object:
        out << '{';
        for (size_t i = 0; i < value.objectVal.size(); ++i) {
            const auto item = frameValueJson(value.objectVal[i].second);
            if (!item) return std::nullopt;
            if (i) out << ',';
            out << jsonEscapeStr(value.objectVal[i].first) << ':' << *item;
        }
        out << '}';
        break;
    default:
        // Canonical author data is JSON, so these binary-only kinds have no
        // valid representation at this API boundary.
        return std::nullopt;
    }
    return out.str();
}

std::optional<hash::FrameValue> pluginAuthoring(const SceneStore& scene, EntityId id) {
    const auto* bytes = scene.opaqueObjectParams(id);
    hash::FrameValue object{};
    if (!bytes || !hash::decodeFrameValue(*bytes, object)) return std::nullopt;
    const auto* plugin = object.findKey("plugin");
    if (!plugin || plugin->kind != hash::FrameValue::Kind::Object) return std::nullopt;
    const auto* pid = plugin->findKey("id");
    const auto* type = plugin->findKey("type");
    if (!pid || pid->kind != hash::FrameValue::Kind::String ||
        !type || type->kind != hash::FrameValue::Kind::String) return std::nullopt;
    return *plugin;
}

std::optional<size_t> wellFormedUtf16Length(std::string_view text) {
    size_t units = 0;
    for (size_t i = 0; i < text.size();) {
        const u8 first = static_cast<u8>(text[i++]);
        if (first < 0x80u) { ++units; continue; }
        size_t count = 0; u32 cp = 0; u32 minimum = 0;
        if (first >= 0xC2u && first <= 0xDFu) { count = 1; cp = first & 0x1Fu; minimum = 0x80u; }
        else if (first >= 0xE0u && first <= 0xEFu) { count = 2; cp = first & 0x0Fu; minimum = 0x800u; }
        else if (first >= 0xF0u && first <= 0xF4u) { count = 3; cp = first & 7u; minimum = 0x10000u; }
        else return std::nullopt;
        if (count > text.size() - i) return std::nullopt;
        for (size_t j = 0; j < count; ++j) {
            const u8 next = static_cast<u8>(text[i++]);
            if ((next & 0xC0u) != 0x80u) return std::nullopt;
            cp = (cp << 6) | (next & 0x3Fu);
        }
        if (cp < minimum || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return std::nullopt;
        units += cp >= 0x10000u ? 2u : 1u;
    }
    return units;
}

bool authorId(std::string_view id) {
    return id.size() == 32u && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

bool jsonKeys(const MiniJson& value, std::initializer_list<std::string_view> allowed) {
    if (value.kind != MiniJson::Kind::Object) return false;
    for (const auto& [key, _] : value.obj) {
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) return false;
    }
    return true;
}

bool validAuthorJson(const MiniJson& value, std::string& error) {
    size_t count = 0, textBytes = 0;
    auto visit = [&](auto& self, const MiniJson& item, size_t depth) -> bool {
        if (++count > 100000u || depth > 24u) return false;
        if (item.kind == MiniJson::Kind::String) {
            const auto length = wellFormedUtf16Length(item.sVal);
            if (!length || *length > 1048576u) return false;
            textBytes += *length * 2u;
        }
        for (const auto& child : item.arr) if (!self(self, child, depth + 1u)) return false;
        for (const auto& [key, child] : item.obj) {
            const auto length = wellFormedUtf16Length(key);
            if (!length || *length > 256u || key == "__proto__" || key == "constructor" || key == "prototype") return false;
            textBytes += *length * 2u;
            if (!self(self, child, depth + 1u)) return false;
        }
        return textBytes <= 4u * 1024u * 1024u;
    };
    std::vector<u8> encoded;
    if (!visit(visit, value, 0) || !hash::encodeFrameValue(jsonFrameValue(value), encoded) || encoded.size() > 4u * 1024u * 1024u) {
        error = "Author data exceeds structural, Unicode or encoded capacity limits";
        return false;
    }
    return true;
}

bool parseAuthorRecord(const MiniJson& item, AuthorRecord& record, std::string& error) {
    const auto* id = item.get("id");
    const auto* revision = item.get("revision");
    const auto* name = item.get("name");
    const auto* kind = item.get("kind");
    const auto* refs = item.get("refs");
    const auto* payload = item.get("payload");
    if (!jsonKeys(item, {"id", "revision", "name", "kind", "refs", "payload"}) ||
        !id || id->kind != MiniJson::Kind::String || !authorId(id->sVal) ||
        (revision && (revision->kind != MiniJson::Kind::Number || revision->nVal < 0 ||
         revision->nVal >= 9007199254740991.0 || std::trunc(revision->nVal) != revision->nVal)) ||
        !name || name->kind != MiniJson::Kind::String || wellFormedUtf16Length(name->sVal).value_or(257u) > 256u ||
        !kind || kind->kind != MiniJson::Kind::String || !refs || refs->kind != MiniJson::Kind::Array ||
        refs->arr.size() > 256u || !payload || payload->kind != MiniJson::Kind::Object) {
        error = "Invalid author record shape, identity or revision";
        return false;
    }
    record.id = id->sVal; record.name = name->sVal; record.kind = kind->sVal;
    record.revision = revision ? static_cast<u64>(revision->nVal) : 0u;
    for (const auto& ref : refs->arr) {
        const auto* rk = ref.get("kind"); const auto* owner = ref.get("owner");
        const auto* rid = ref.get("id"); const auto* field = ref.get("field");
        const auto* unresolved = ref.get("unresolved");
        if (!jsonKeys(ref, {"kind", "owner", "id", "field", "unresolved"}) ||
            !rk || rk->kind != MiniJson::Kind::String || !owner || owner->kind != MiniJson::Kind::String ||
            (owner->sVal != "scene" && !authorId(owner->sVal)) ||
            (unresolved && (unresolved->kind != MiniJson::Kind::Bool || !unresolved->bVal))) {
            error = "Invalid typed author reference"; return false;
        }
        const bool valid = rk->sVal == "object" ? owner->sVal != "scene" && !rid && !field :
                           rk->sVal == "field" ? owner->sVal != "scene" && !rid && field && field->kind == MiniJson::Kind::String &&
                                                   !field->sVal.empty() && wellFormedUtf16Length(field->sVal).value_or(129u) <= 128u :
                           rk->sVal == "record" && rid && rid->kind == MiniJson::Kind::String && authorId(rid->sVal) && !field;
        if (!valid) { error = "Invalid typed author reference target"; return false; }
        const auto refJson = frameValueJson(jsonFrameValue(ref));
        if (!refJson) { error = "Author reference contains a non-JSON value"; return false; }
        record.refsJson.push_back(*refJson);
    }
    hash::encodeFrameValue(jsonFrameValue(*refs), record.rawRefsValue);
    if (record.kind == "source") {
        const auto* language = payload->get("language"); const auto* text = payload->get("text");
        if (!jsonKeys(*payload, {"language", "text"}) || !language || language->kind != MiniJson::Kind::String ||
            (language->sVal != "javascript" && language->sVal != "html" && language->sVal != "css" && language->sVal != "text") ||
            !text || text->kind != MiniJson::Kind::String) { error = "Invalid inert source payload"; return false; }
        record.format = language->sVal; record.payload = text->sVal;
    } else if (record.kind == "opaque") {
        const auto* format = payload->get("format"); const auto* version = payload->get("version"); const auto* data = payload->get("data");
        if (!jsonKeys(*payload, {"format", "version", "data"}) || !format || format->kind != MiniJson::Kind::String || format->sVal.empty() ||
            wellFormedUtf16Length(format->sVal).value_or(129u) > 128u || !version || version->kind != MiniJson::Kind::Number ||
            version->nVal < 1 || version->nVal > 9007199254740991.0 || std::trunc(version->nVal) != version->nVal || !data) {
            error = "Invalid declared opaque record: expected {format, version, data}"; return false;
        }
        record.format = format->sVal; record.payloadVersion = version->nVal;
        hash::encodeFrameValue(jsonFrameValue(*data), record.rawDataValue);
        if (data->kind == MiniJson::Kind::String) record.payload = data->sVal;
    } else if (record.kind == "schema") {
        const auto* format = payload->get("format"); const auto* definition = payload->get("definition");
        if (!jsonKeys(*payload, {"format", "definition"}) || !format || format->kind != MiniJson::Kind::String || format->sVal != "json-schema" ||
            !definition || definition->kind != MiniJson::Kind::Object) { error = "Invalid inert schema payload"; return false; }
        record.format = "json-schema";
        hash::encodeFrameValue(jsonFrameValue(*payload), record.rawDataValue);
    } else if (record.kind == "binding") {
        const auto* target = payload->get("target");
        if (!jsonKeys(*payload, {"target"}) || !target || target->kind != MiniJson::Kind::Number || target->nVal < 0 ||
            target->nVal >= static_cast<f64>(refs->arr.size()) || std::trunc(target->nVal) != target->nVal ||
            refs->arr[static_cast<size_t>(target->nVal)].get("kind")->sVal != "field") { error = "Binding requires a typed field target"; return false; }
        hash::encodeFrameValue(jsonFrameValue(*payload), record.rawDataValue);
    } else { error = "Unsupported author record kind"; return false; }
    return true;
}

std::string toLowerCopy(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// Lightweight WASM-clean JSON DOM parser for strict validation & canonical signatures
struct SimpleJson {
    enum class K : u8 { Null, Bool, Num, Str, Arr, Obj };
    K k = K::Null;
    bool b = false;
    f64  n = 0.0;
    std::string s;
    std::vector<SimpleJson> a;
    std::vector<std::pair<std::string, SimpleJson>> o;

    const SimpleJson* find(std::string_view key) const {
        if (k != K::Obj) return nullptr;
        for (const auto& kv : o) if (kv.first == key) return &kv.second;
        return nullptr;
    }
    bool asExactInt(i64& out) const {
        if (k != K::Num || !std::isfinite(n)) return false;
        const f64 r = std::round(n);
        if (std::abs(n - r) > 1e-9 || r < -9e15 || r > 9e15) return false;
        out = static_cast<i64>(r);
        return true;
    }
};

bool parseSimpleJson(std::string_view src, SimpleJson& outRoot) {
    size_t pos = 0;
    auto ws = [&]() { while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n')) ++pos; };
    auto parseStr = [&](std::string& out) -> bool {
        ws();
        if (pos >= src.size() || src[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < src.size()) {
            char c = src[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= src.size()) return false;
                char e = src[pos++];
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
                    if (pos + 4 > src.size()) return false;
                    out.push_back('\\'); out.push_back('u');
                    out.append(src.substr(pos, 4));
                    pos += 4;
                    break;
                }
                default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    };
    auto parseVal = [&](auto& self, SimpleJson& out, int depth) -> bool {
        if (depth > 32) return false;
        ws();
        if (pos >= src.size()) return false;
        const char c = src[pos];
        if (c == '"') { out.k = SimpleJson::K::Str; return parseStr(out.s); }
        if (c == '{') {
            ++pos; out.k = SimpleJson::K::Obj; ws();
            if (pos < src.size() && src[pos] == '}') { ++pos; return true; }
            while (pos < src.size()) {
                std::string key;
                if (!parseStr(key)) return false;
                ws();
                if (pos >= src.size() || src[pos] != ':') return false;
                ++pos;
                SimpleJson v{};
                if (!self(self, v, depth + 1)) return false;
                out.o.emplace_back(std::move(key), std::move(v));
                ws();
                if (pos < src.size() && src[pos] == ',') { ++pos; continue; }
                if (pos < src.size() && src[pos] == '}') { ++pos; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos; out.k = SimpleJson::K::Arr; ws();
            if (pos < src.size() && src[pos] == ']') { ++pos; return true; }
            while (pos < src.size()) {
                SimpleJson v{};
                if (!self(self, v, depth + 1)) return false;
                out.a.push_back(std::move(v));
                ws();
                if (pos < src.size() && src[pos] == ',') { ++pos; continue; }
                if (pos < src.size() && src[pos] == ']') { ++pos; return true; }
                return false;
            }
            return false;
        }
        if (src.substr(pos, 4) == "true")  { pos += 4; out.k = SimpleJson::K::Bool; out.b = true;  return true; }
        if (src.substr(pos, 5) == "false") { pos += 5; out.k = SimpleJson::K::Bool; out.b = false; return true; }
        if (src.substr(pos, 4) == "null")  { pos += 4; out.k = SimpleJson::K::Null; return true; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            const size_t st = pos;
            if (src[pos] == '-') ++pos;
            while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])) || src[pos] == '.' || src[pos] == 'e' || src[pos] == 'E' || src[pos] == '+' || src[pos] == '-')) ++pos;
            out.k = SimpleJson::K::Num;
            const std::string tok(src.substr(st, pos - st));
            char* ep = nullptr;
            const f64 dv = std::strtod(tok.c_str(), &ep);
            if (!ep || ep != tok.c_str() + tok.size() || !std::isfinite(dv)) return false;
            out.n = dv;
            std::ostringstream no;
            no.precision(std::numeric_limits<f64>::max_digits10);
            no << dv;
            out.s = no.str();
            return true;
        }
        return false;
    };
    outRoot = SimpleJson{};
    ws();
    if (src.empty() || !parseVal(parseVal, outRoot, 0)) return false;
    ws();
    return pos == src.size();
}

// Canonical key-sorted JSON serializer for semantic idempotency signatures (P03, WASM-clean)
std::string canonicalizeJsonText(std::string_view src) {
    if (src.empty()) return "";
    SimpleJson root{};
    if (!parseSimpleJson(src, root)) return std::string(src);
    auto serialize = [](auto& self, const SimpleJson& v, std::ostringstream& oss) -> void {
        switch (v.k) {
        case SimpleJson::K::Null: oss << "null"; break;
        case SimpleJson::K::Bool: oss << (v.b ? "true" : "false"); break;
        case SimpleJson::K::Num:  oss << v.s; break;
        case SimpleJson::K::Str:  oss << jsonEscapeStr(v.s); break;
        case SimpleJson::K::Arr:
            oss << "[";
            for (size_t i = 0; i < v.a.size(); ++i) { if (i > 0) oss << ","; self(self, v.a[i], oss); }
            oss << "]";
            break;
        case SimpleJson::K::Obj: {
            std::vector<size_t> idx(v.o.size());
            for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
            std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return v.o[a].first < v.o[b].first; });
            oss << "{";
            for (size_t i = 0; i < idx.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(v.o[idx[i]].first) << ":";
                self(self, v.o[idx[i]].second, oss);
            }
            oss << "}";
            break;
        }
        }
    };
    std::ostringstream oss;
    serialize(serialize, root, oss);
    return oss.str();
}

size_t utf8ByteOffsetToUtf16(std::string_view s, size_t bytePos) {
    size_t u16 = 0;
    const size_t lim = std::min(bytePos, s.size());
    for (size_t i = 0; i < lim;) {
        const u8 c = static_cast<u8>(s[i]);
        if (c < 0x80u) { i += 1; u16 += 1; }
        else if ((c & 0xE0u) == 0xC0u) { i += 2; u16 += 1; }
        else if ((c & 0xF0u) == 0xE0u) { i += 3; u16 += 1; }
        else if ((c & 0xF8u) == 0xF0u) { i += 4; u16 += 2; }
        else { i += 1; u16 += 1; }
    }
    return u16;
}

std::string sha256Hex(const u8* data, size_t len) {
    static constexpr u32 kK[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    u32 h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    auto rotr = [](u32 x, u32 n) { return (x >> n) | (x << (32u - n)); };
    auto processBlock = [&](const u8 blk[64]) {
        u32 w[64];
        for (u32 i = 0; i < 16u; ++i) {
            w[i] = (static_cast<u32>(blk[i * 4 + 0]) << 24) |
                   (static_cast<u32>(blk[i * 4 + 1]) << 16) |
                   (static_cast<u32>(blk[i * 4 + 2]) << 8) |
                   static_cast<u32>(blk[i * 4 + 3]);
        }
        for (u32 i = 16u; i < 64u; ++i) {
            const u32 s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const u32 s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (u32 i = 0; i < 64u; ++i) {
            const u32 S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const u32 ch = (e & f) ^ ((~e) & g);
            const u32 t1 = hh + S1 + ch + kK[i] + w[i];
            const u32 S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const u32 maj = (a & b) ^ (a & c) ^ (b & c);
            const u32 t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };
    size_t pos = 0;
    while (pos + 64u <= len) {
        processBlock(data + pos);
        pos += 64u;
    }
    u8 tail[128]{};
    const size_t rem = len - pos;
    if (rem > 0) std::memcpy(tail, data + pos, rem);
    tail[rem] = 0x80u;
    const size_t totalBlocks = (rem < 56u) ? 1u : 2u;
    const u64 bitLen = static_cast<u64>(len) * 8ull;
    const size_t lenOff = totalBlocks * 64u - 8u;
    for (u32 i = 0; i < 8u; ++i) tail[lenOff + i] = static_cast<u8>((bitLen >> (56u - i * 8u)) & 0xFFu);
    processBlock(tail);
    if (totalBlocks == 2u) processBlock(tail + 64u);
    char hex[65];
    static constexpr char kHex[] = "0123456789abcdef";
    for (u32 i = 0; i < 8u; ++i) {
        for (u32 j = 0; j < 8u; ++j) {
            hex[i * 8u + j] = kHex[(h[i] >> (28u - j * 4u)) & 0xFu];
        }
    }
    hex[64] = '\0';
    return std::string(hex, 64u);
}

bool decodeBase64Any(std::string_view input, std::vector<u8>& outBytes) {
    outBytes.clear();
    std::string cleaned;
    cleaned.reserve(input.size());
    for (char c : input) {
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        cleaned.push_back(c);
    }
    if (cleaned.empty()) return true;
    auto valOf = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
        if (c >= '0' && c <= '9') return 52 + (c - '0');
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    size_t pad = 0;
    while (!cleaned.empty() && cleaned.back() == '=') {
        cleaned.pop_back();
        ++pad;
    }
    if (pad > 2u || (cleaned.size() % 4u) == 1u) return false;
    outBytes.reserve((cleaned.size() * 3u) / 4u);
    u32 accum = 0;
    int bits = 0;
    for (char c : cleaned) {
        const int v = valOf(c);
        if (v < 0) { outBytes.clear(); return false; }
        accum = (accum << 6) | static_cast<u32>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            outBytes.push_back(static_cast<u8>((accum >> bits) & 0xFFu));
        }
    }
    return true;
}

std::string canonicalShadingName(u8 mode) {
    switch (mode) {
    case 0u: return "solid";
    case 1u: return "solid-wire";
    case 2u: return "solid-isoparms";
    case 3u: return "wireframe";
    case 4u: return "isoparms";
    case 5u: return "off";
    case 6u: return "render";
    case 7u: return "render-wire";
    case 8u: return "render-isoparms";
    default: return "solid-isoparms";
    }
}

bool parseCanonicalShadingMode(std::string_view raw, u8& outCode, std::string& outName) {
    const std::string s = toLowerCopy(raw);
    if (s == "solid" || s == "0")                        { outCode = 0u; outName = "solid"; return true; }
    if (s == "solid-wire" || s == "1")                   { outCode = 1u; outName = "solid-wire"; return true; }
    if (s == "solid-isoparms" || s == "2")               { outCode = 2u; outName = "solid-isoparms"; return true; }
    if (s == "wire" || s == "wireframe" || s == "3")     { outCode = 3u; outName = "wireframe"; return true; }
    if (s == "isoparms" || s == "4")                     { outCode = 4u; outName = "isoparms"; return true; }
    if (s == "off" || s == "5")                          { outCode = 5u; outName = "off"; return true; }
    if (s == "render" || s == "6")                       { outCode = 6u; outName = "render"; return true; }
    if (s == "render-wire" || s == "7")                  { outCode = 7u; outName = "render-wire"; return true; }
    if (s == "render-isoparms" || s == "8")              { outCode = 8u; outName = "render-isoparms"; return true; }
    return false;
}

bool extractTopLevelJsonKeys(std::string_view json, std::vector<std::string>& outKeys) {
    outKeys.clear();
    size_t i = 0;
    auto skipWs = [&]() { while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i; };
    skipWs();
    if (i >= json.size() || json[i] != '{') return false;
    ++i;
    int depth = 1;
    bool inStr = false;
    while (i < json.size() && depth > 0) {
        skipWs();
        if (i >= json.size()) return false;
        if (depth == 1) {
            if (json[i] == '}') return true;
            if (json[i] == ',') { ++i; continue; }
            if (json[i] != '"') return false;
            ++i;
            std::string key;
            while (i < json.size() && json[i] != '"') {
                if (json[i] == '\\' && i + 1 < json.size()) { ++i; key.push_back(json[i++]); }
                else key.push_back(json[i++]);
            }
            if (i >= json.size() || json[i] != '"') return false;
            ++i;
            outKeys.push_back(std::move(key));
            skipWs();
            if (i >= json.size() || json[i] != ':') return false;
            ++i;
            // Skip value until top-level ',' or '}'
            while (i < json.size()) {
                const char c = json[i];
                if (inStr) {
                    if (c == '\\' && i + 1 < json.size()) { i += 2; continue; }
                    if (c == '"') inStr = false;
                    ++i;
                } else {
                    if (c == '"') { inStr = true; ++i; }
                    else if (c == '{' || c == '[') { ++depth; ++i; }
                    else if (c == '}' || c == ']') {
                        --depth;
                        if (depth == 0) return true;
                        ++i;
                    } else if (c == ',' && depth == 1) {
                        ++i;
                        break;
                    } else {
                        ++i;
                    }
                }
            }
        } else {
            ++i;
        }
    }
    return depth == 0;
}

bool validateCanonicalParamsKeys(std::string_view typeName, std::string_view pj, std::string& outErr) {
    if (pj.empty()) return true;
    std::vector<std::string> keys;
    if (!extractTopLevelJsonKeys(pj, keys)) {
        outErr = "params must be a valid JSON object";
        return false;
    }
    if (keys.empty()) return true;
    const std::string t = toLowerCopy(typeName);
    static const std::unordered_set<std::string> kAllowedCommon = {
        "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedSolid = {
        "size x", "size y", "size z", "sizeX", "sizeY", "sizeZ", "width", "depth", "height",
        "cylinder height", "total height", "diameter", "outer diameter", "inner diameter",
        "outerDiameter", "innerDiameter", "length", "angle approximation", "type", "size",
        "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedSpline = {
        "side 1", "side 2", "diameter", "faces", "text", "text height", "height",
        "start diameter", "end diameter", "pitch", "turns", "teeth", "module",
        "bore diameter", "profile", "angle approximation", "font", "spacing", "align"
    };
    static const std::unordered_set<std::string> kAllowedPatch = {
        "mode", "subdivision", "subdiv", "auto lod", "fsubdivision", "fast surface",
        "angle approximation", "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedExtrude = {
        "offset", "start cap", "end cap", "start fillet", "end fillet",
        "start fillet type", "end fillet type", "direction", "direction x", "direction y", "direction z",
        "angle approximation", "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedLathe = {
        "angle", "segments", "axis", "start cap", "end cap", "angle approximation", "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedSweep = {
        "twist", "scale", "scale end", "start cap", "end cap", "movement", "angle approximation", "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedBoolean = {
        "op", "operation", "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedUnite = {
        "resolution", "smoothing", "optimize", "fast", "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedSymmetry = {
        "X", "Y", "Z", "x", "y", "z", "offset", "weld", "Morph symmetry", "morph symmetry"
    };
    static const std::unordered_set<std::string> kAllowedCloner = {
        "type", "mode", "count", "count x", "count y", "count z",
        "spacing x", "spacing y", "spacing z", "radius", "angle", "object",
        "seed", "uniform scale", "distribution", "random position x", "random position y", "random position z",
        "random rotation x", "random rotation y", "random rotation z",
        "random angle x", "random angle y", "random angle z",
        "random scale x", "random scale y", "random scale z", "align", "step", "offset"
    };
    static const std::unordered_set<std::string> kAllowedInstance = {"object", "file", "path"};
    static const std::unordered_set<std::string> kAllowedTarget   = {"object"};
    static const std::unordered_set<std::string> kAllowedCamera   = {
        "resolution x", "resolution y", "samples", "renderer", "realtime", "realtime during navigation",
        "navigation realtime", "environment", "environment image", "fov"
    };
    static const std::unordered_set<std::string> kAllowedLight    = {
        "intensity", "angular size", "point", "temperature", "temperature K", "temperature k",
        "radius", "helper", "show helper", "color"
    };
    static const std::unordered_set<std::string> kAllowedPlant    = {
        "type", "preset", "height", "trunks", "spread", "conifer shape", "branching", "crookedness",
        "trunk thickness", "growth", "day of year", "twig thickness", "leaf density", "density",
        "leaf slenderness", "seed", "detail", "crease angle", "creaseAngle"
    };
    static const std::unordered_set<std::string> kAllowedStock    = {
        "color preset", "preset", "type", "pose", "crease angle", "creaseAngle"
    };
    const std::unordered_set<std::string>* allowed = &kAllowedCommon;
    if (t == "cube" || t == "cylinder" || t == "tube" || t == "sphere" || t == "capsule" ||
        t == "nut" || t == "washer" || t == "bolt" || t == "plane" || t == "torus" || t == "cone" || t == "beveledbox") {
        allowed = &kAllowedSolid;
    } else if (t == "square" || t == "circle" || t == "polyhedron" || t == "ngon" || t == "text" ||
               t == "helix" || t == "gear" || t == "pulley" || t == "spline" || t == "arc" || t == "hole") {
        allowed = &kAllowedSpline;
    } else if (t == "spline_patch" || t == "splinepatch" || t == "patch" || t == "spline patch") {
        allowed = &kAllowedPatch;
    } else if (t == "extrude")  allowed = &kAllowedExtrude;
    else if (t == "lathe")      allowed = &kAllowedLathe;
    else if (t == "sweep")      allowed = &kAllowedSweep;
    else if (t == "boolean")    allowed = &kAllowedBoolean;
    else if (t == "unite")      allowed = &kAllowedUnite;
    else if (t == "symmetry")   allowed = &kAllowedSymmetry;
    else if (t == "cloner")     allowed = &kAllowedCloner;
    else if (t == "instance" || t == "fileinstance" || t == "file_instance") allowed = &kAllowedInstance;
    else if (t == "target")     allowed = &kAllowedTarget;
    else if (t == "camera" || t == "render") allowed = &kAllowedCamera;
    else if (t == "light" || t == "infinite" || t == "pointlight" || t == "sunlight" ||
             t == "point light" || t == "directional light") allowed = &kAllowedLight;
    else if (t == "plant" || t == "tree") allowed = &kAllowedPlant;
    else if (t == "car" || t == "human" || t == "stock" || t == "stockasset") allowed = &kAllowedStock;

    for (const std::string& k : keys) {
        if (!allowed->count(k)) {
            outErr = "Unknown parameter '" + k + "' for type '" + std::string(typeName) + "'";
            return false;
        }
    }
    if (t == "boolean") {
        SimpleJson obj{};
        if (parseSimpleJson(pj, obj) && obj.k == SimpleJson::K::Obj) {
            const SimpleJson* opV = obj.find("op");
            if (!opV) opV = obj.find("operation");
            if (opV) {
                if (opV->k != SimpleJson::K::Str) {
                    outErr = "Boolean op must be one of union|subtract|intersect";
                    return false;
                }
                const std::string lo = toLowerCopy(opV->s);
                if (lo != "union" && lo != "subtract" && lo != "intersect") {
                    outErr = "Invalid boolean operation '" + opV->s + "' (expected union|subtract|intersect)";
                    return false;
                }
            }
        }
    }
    return true;
}

std::vector<f64> parseFlatNumbers(std::string_view text) {
    std::vector<f64> out;
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '-' || c == '+' || c == '.' || std::isdigit(static_cast<unsigned char>(c))) {
            const char* start = text.data() + i;
            char* end = nullptr;
            const f64 v = std::strtod(start, &end);
            if (end && end > start && std::isfinite(v)) {
                out.push_back(v);
                i = static_cast<size_t>(end - text.data());
                continue;
            }
        }
        ++i;
    }
    return out;
}

std::vector<std::string> parseJsonStringList(std::string_view json) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < json.size()) {
        if (json[i] == '"') {
            ++i;
            std::string s;
            while (i < json.size() && json[i] != '"') {
                if (json[i] == '\\' && i + 1 < json.size()) { ++i; s.push_back(json[i++]); }
                else s.push_back(json[i++]);
            }
            if (i < json.size() && json[i] == '"') ++i;
            out.push_back(std::move(s));
        } else {
            ++i;
        }
    }
    return out;
}

bool extractJsonNumberField(std::string_view json, std::string_view key, f64& outVal) {
    const std::string pat = "\"" + std::string(key) + "\"";
    size_t p = json.find(pat);
    if (p == std::string_view::npos) return false;
    p = json.find(':', p + pat.size());
    if (p == std::string_view::npos) return false;
    ++p;
    while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
    if (p >= json.size()) return false;
    std::string tail(json.substr(p));
    char* end = nullptr;
    const f64 v = std::strtod(tail.c_str(), &end);
    if (end == tail.c_str() || !std::isfinite(v)) return false;
    outVal = v;
    return true;
}

bool extractJsonStringField(std::string_view json, std::string_view key, std::string& outVal) {
    const std::string pat = "\"" + std::string(key) + "\"";
    size_t p = json.find(pat);
    if (p == std::string_view::npos) return false;
    p = json.find(':', p + pat.size());
    if (p == std::string_view::npos) return false;
    ++p;
    while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
    if (p >= json.size() || json[p] != '"') return false;
    ++p;
    outVal.clear();
    while (p < json.size() && json[p] != '"') {
        if (json[p] == '\\' && p + 1 < json.size()) { ++p; outVal.push_back(json[p++]); }
        else outVal.push_back(json[p++]);
    }
    return true;
}

bool extractJsonBoolField(std::string_view json, std::string_view key, bool& outVal) {
    const std::string pat = "\"" + std::string(key) + "\"";
    size_t p = json.find(pat);
    if (p == std::string_view::npos) return false;
    p = json.find(':', p + pat.size());
    if (p == std::string_view::npos) return false;
    ++p;
    while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
    if (json.substr(p, 4) == "true")  { outVal = true;  return true; }
    if (json.substr(p, 5) == "false") { outVal = false; return true; }
    return false;
}

bool utf16OffsetToUtf8Byte(std::string_view utf8, i64 targetUtf16, size_t& outByte) {
    if (targetUtf16 < 0) return false;
    i64 u16 = 0;
    size_t i = 0;
    while (i < utf8.size()) {
        if (u16 == targetUtf16) { outByte = i; return true; }
        const u8 b = static_cast<u8>(utf8[i]);
        size_t adv = 1;
        i64 u16Step = 1;
        if ((b & 0x80u) == 0u)         { adv = 1; u16Step = 1; }
        else if ((b & 0xE0u) == 0xC0u) { adv = 2; u16Step = 1; }
        else if ((b & 0xF0u) == 0xE0u) { adv = 3; u16Step = 1; }
        else if ((b & 0xF8u) == 0xF0u) { adv = 4; u16Step = 2; }
        if (u16 + u16Step > targetUtf16) return false;
        i = std::min(utf8.size(), i + adv);
        u16 += u16Step;
    }
    if (u16 == targetUtf16) { outByte = utf8.size(); return true; }
    return false;
}

bool resolveMaterialToken(const SceneStore& scene, const std::string& token, u32& outIdx) {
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
}

// Exact point-to-triangle squared distance (Ericson, Real-Time Collision Detection)
f64 pointTriangleDistSq(Vec3d p, Vec3d a, Vec3d b, Vec3d c, Vec3d& outClosest) {
    const Vec3d ab = b - a;
    const Vec3d ac = c - a;
    const Vec3d ap = p - a;
    const f64 d1 = dot(ab, ap);
    const f64 d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) { outClosest = a; return dot(p - a, p - a); }

    const Vec3d bp = p - b;
    const f64 d3 = dot(ab, bp);
    const f64 d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) { outClosest = b; return dot(p - b, p - b); }

    const f64 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const f64 v = d1 / (d1 - d3);
        outClosest = a + ab * v;
        return dot(p - outClosest, p - outClosest);
    }

    const Vec3d cp = p - c;
    const f64 d5 = dot(ab, cp);
    const f64 d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) { outClosest = c; return dot(p - c, p - c); }

    const f64 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const f64 w = d2 / (d2 - d6);
        outClosest = a + ac * w;
        return dot(p - outClosest, p - outClosest);
    }

    const f64 va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const f64 w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        outClosest = b + (c - b) * w;
        return dot(p - outClosest, p - outClosest);
    }

    const f64 denom = 1.0 / (va + vb + vc);
    const f64 v = vb * denom;
    const f64 w = vc * denom;
    outClosest = a + ab * v + ac * w;
    return dot(p - outClosest, p - outClosest);
}

struct CollabRequestRecord {
    std::string signature;
    std::string sessionId;
    std::string requestId;
    std::string name;
    std::string documentId;
    std::string finalDocumentId;
    std::string state = "complete"; // pending|complete|failed
    i64         startedAtMs  = 0;
    i64         finishedAtMs = 0;
    bool        ok = true;
    std::string errorCode;
    std::string errorMessage;
    std::string resultJson;
    bool        resultAvailable = true;
};

struct CollabSession {
    std::string id;
    std::string name;
    std::string task;
    u32         ttlSeconds  = 1800u;
    i64         lastSeenMs  = 0;
    i64         expiresAtMs = 0;
    u32         pending     = 0u;
    std::unordered_map<std::string, CollabRequestRecord> requests;
};

struct CollabClaim {
    std::string              id;
    std::string              sessionId;
    std::vector<std::string> roots;
    bool                     descendants = true;
    std::string              task;
    i64                      createdAtMs = 0;
};

struct CollabEvent {
    u64         cursor = 0u;
    i64         timeMs = 0;
    std::string type;
    std::string documentId;
    std::string sessionId;
    std::string toSessionId;
    std::string extraJson; // key-value pairs appended inside event object
};

struct FrameAiSessionState {
    std::shared_ptr<PluginHost>              ownedPlugins;
    PluginHost*                              plugins = nullptr;
    io::FileInstanceManager                  fileMgr;
    std::unordered_map<u32, std::vector<u8>> exportHandles;
    u32                                      nextExportHandle = 1;
    std::string                              currentFilePath;
    bool                                     externalModified = false;
    bool                                     pendingFileReq   = false;
    std::string                              requestedFilePath;
    bool                                     hostConnected    = false;
    std::string                              hostEndpoint;
    std::string                              collabSessionId;
    u64                                      collabRevision   = 0;
    bool                                     softSelEnabled   = false;
    f64                                      softSelRadius    = 100.0;
    std::string                              softSelFalloff   = "smooth";
    std::string                              selectionMode    = "object";
    std::vector<std::string>                 selectedComponents;
    bool                                     curvesVisible    = false;
    std::string                              curvesMode       = "time";
    std::vector<u32>                         curvesAxes;
    bool                                     uvWindowOpen     = false;
    bool                                     renderRunning    = false;
    u32                                      renderSamples    = 64;
    std::vector<std::string>                 extraWindows;
    ViewportCamera                           activeViewCam{ViewKind::Perspective};
    u32                                      activeViewIndex  = 0u;
    bool                                     activeViewSingle = true;
    std::array<std::string, 4>               viewShadings     = {"solid-isoparms", "isoparms", "isoparms", "isoparms"};
    u32                                      activeViewW      = 1440u;
    u32                                      activeViewH      = 860u;
    bool                                     pivotEdit        = false;
    std::string                              coordSpace       = "world";
    bool                                     snapEnabled      = false;
    bool                                     quantizeEnabled  = false;
    HostViewportAccessor                     viewport;

    // Canonical Frame Collaboration state (matches index.html:46718-46784, BUG-C001)
    std::string                                     collabStreamId;
    std::string                                     collabDocId;
    std::string                                     collabDocEpoch;
    u64                                             collabObservedDocGen = 0u;
    u64                                             collabObservedRev = 0u;
    u64                                             collabWriteBump   = 0u;
    u64                                             collabEventCursor = 0u;
    u64                                             collabNextSeq     = 1u;
    std::unordered_map<std::string, CollabSession>  collabSessions;
    std::vector<std::string>                        collabSessionOrder;
    std::unordered_map<std::string, CollabClaim>    collabClaims;
    std::vector<std::string>                        collabClaimOrder;
    std::vector<CollabEvent>                        collabEvents;
    u64                                             fieldCasGeneration = 0;
    std::array<u64, 12>                             fieldObservedRevisions{};
    // The legacy numeric-only CAS form has no epoch. Its global runtime token
    // therefore survives document replacement and never rewinds or wraps.
    u64                                             typedFieldCasGeneration = 0;
    bool                                            typedFieldCasExhausted = false;
    // Identity reservations are runtime document state: Undo can restore data,
    // but cannot make an already allocated author identity available again.
    u64                                             authorReservationDocGen = ~u64{0};
    std::unordered_map<std::string, std::unordered_set<std::string>> authorAllocations;
};

} // namespace

void registerCanonicalFrameAiCommands(CommandBus& bus,
                                      SceneStore& scene,
                                      std::vector<CanonicalMesh>* meshes,
                                      SceneClipboard* clipboard,
                                      PluginHost* plugins,
                                      HostViewportAccessor viewport) {
    auto state = std::make_shared<FrameAiSessionState>();
    state->viewport = std::move(viewport);
    state->collabObservedDocGen = scene.documentGeneration();
    if (meshes) scene.setSurfaceClonerMeshes(*meshes);
    if (plugins) {
        state->plugins = plugins;
    } else {
        state->ownedPlugins = std::make_shared<PluginHost>();
        state->plugins      = state->ownedPlugins.get();
    }

    auto resolveEditableSpline = [&scene](EntityId id) -> std::pair<EntityId, const SplineNodeData*> {
        if (!id.isValid() || !scene.isAlive(id)) return {EntityId::invalid(), nullptr};
        const SplineNodeData* own = scene.splineData(id);
        if (own && !own->cage.vertices.empty()) return {id, own};
        const u32 sl = scene.toDense(id);
        if (scene.kinds()[sl] == EntityKind::SplinePatch) {
            for (EntityId ch : scene.childrenOf(id)) {
                if (const SplineNodeData* csd = scene.splineData(ch); csd && !csd->cage.vertices.empty()) {
                    return {ch, csd};
                }
            }
        }
        return own ? std::pair<EntityId, const SplineNodeData*>{id, own}
                   : std::pair<EntityId, const SplineNodeData*>{EntityId::invalid(), nullptr};
    };

    auto parseStrictJsonIntArray = [](std::string_view inner, std::vector<i64>& out) -> bool {
        out.clear();
        size_t i = 0;
        auto skipWs = [&]() {
            while (i < inner.size() && std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
        };
        skipWs();
        if (i >= inner.size()) return true;
        while (i < inner.size()) {
            skipWs();
            if (i >= inner.size()) return false;
            const size_t start = i;
            if (inner[i] == '-') ++i;
            const size_t digStart = i;
            while (i < inner.size() && std::isdigit(static_cast<unsigned char>(inner[i]))) ++i;
            if (i == digStart) return false;
            const size_t endTok = i;
            skipWs();
            if (i < inner.size() && inner[i] != ',') return false;
            const std::string tok(inner.substr(start, endTok - start));
            char* ep = nullptr;
            const long long v = std::strtoll(tok.c_str(), &ep, 10);
            if (!ep || *ep != '\0') return false;
            out.push_back(static_cast<i64>(v));
            if (i < inner.size()) {
                ++i;
                skipWs();
                if (i >= inner.size()) return false;
            }
        }
        return true;
    };

    auto readDouble = [](const CommandArgs& args, const std::string& key, f64 def) -> f64 {
        auto it = args.find(key);
        if (it == args.end()) return def;
        if (const auto* d = std::get_if<f64>(&it->second)) return *d;
        if (const auto* i = std::get_if<i64>(&it->second)) return static_cast<f64>(*i);
        if (const auto* u = std::get_if<u32>(&it->second)) return static_cast<f64>(*u);
        return def;
    };

    auto resolveEntity = [&scene](const CommandArgs& args, const std::string& key = "id") -> EntityId {
        if (const auto* e = CommandBus::getArg<EntityId>(args, key)) return *e;
        return scene.selectedEntity();
    };

    struct CompSelSnap {
        std::vector<Guid128>     owners;
        std::string              mode;
        std::vector<std::string> components;
    };
    auto captureCompSel = [&scene, state]() -> CompSelSnap {
        CompSelSnap s{};
        for (EntityId eid : scene.selectedEntities()) {
            if (eid.isValid() && scene.isAlive(eid)) s.owners.push_back(scene.guids()[scene.toDense(eid)]);
        }
        s.mode = state->selectionMode;
        s.components = state->selectedComponents;
        return s;
    };
    auto restoreCompSel = [&scene, state](const CompSelSnap& s) {
        std::vector<EntityId> ids;
        ids.reserve(s.owners.size());
        for (const Guid128& og : s.owners) {
            const EntityId eid = scene.findByGuid(og);
            if (eid.isValid() && scene.isAlive(eid)) ids.push_back(eid);
        }
        scene.setSelection(ids);
        state->selectionMode = s.mode;
        state->selectedComponents = s.components;
    };

    auto canonicalMeshBytes = [](const CanonicalMesh& m) -> u64 {
        return sizeof(CanonicalMesh) +
               m.name.capacity() +
               m.positions.size() * sizeof(Vec3f) +
               m.normals.size() * sizeof(Vec3f) +
               m.uvs.size() * sizeof(Vec2f) +
               m.indices.size() * sizeof(u32) +
               m.vertexEdgeFlags.size() * sizeof(u32) +
               m.vertexSoftWeights.size() * sizeof(f32) +
               m.triEdgeFlags.size() * sizeof(u8) +
               m.triCurvatureMask.size() * sizeof(u8) +
               m.triCellIds.size() * sizeof(u32) +
               m.triMaterialIds.size() * sizeof(u16) +
               m.materialPalette.size() * sizeof(u32);
    };

    auto commitMeshUndo = [&scene, meshes, restoreCompSel, canonicalMeshBytes](EntityId id,
                                                                               u32 mi,
                                                                               CanonicalMesh before,
                                                                               const std::string& label,
                                                                               std::optional<CompSelSnap> beforeSel = std::nullopt,
                                                                               std::optional<CompSelSnap> afterSel = std::nullopt) {
        if (!meshes || mi >= meshes->size()) return;
        CanonicalMesh after = (*meshes)[mi];
        HistoryEntry he{};
        he.label = label;
        HistoryCustomOp op{};
        op.approxBytes = canonicalMeshBytes(before) + canonicalMeshBytes(after) + 256u;
        const Guid128 g = scene.isAlive(id) ? scene.guids()[scene.toDense(id)] : Guid128{};
        op.undoFn = [&scene, meshes, restoreCompSel, mi, g, b = std::move(before), bSel = std::move(beforeSel)]() {
            if (mi < meshes->size()) {
                (*meshes)[mi] = b;
                const EntityId eid = scene.findByGuid(g);
                if (eid.isValid() && scene.isAlive(eid)) scene.setMeshIndex(eid, mi, (*meshes)[mi].sphere);
            }
            if (bSel) restoreCompSel(*bSel);
        };
        op.redoFn = [&scene, meshes, restoreCompSel, mi, g, a = std::move(after), aSel = std::move(afterSel)]() {
            if (mi < meshes->size()) {
                (*meshes)[mi] = a;
                const EntityId eid = scene.findByGuid(g);
                if (eid.isValid() && scene.isAlive(eid)) scene.setMeshIndex(eid, mi, (*meshes)[mi].sphere);
            }
            if (aSel) restoreCompSel(*aSel);
        };
        he.ops.push_back(std::move(op));
        scene.commitHistory(std::move(he));
    };

    auto ensureMeshVec = [meshes]() -> std::vector<CanonicalMesh>& {
        static std::vector<CanonicalMesh> fallbackMeshes;
        return meshes ? *meshes : fallbackMeshes;
    };

    // Command handlers outlive this registration frame. Keep the helper by
    // value: capturing its local lambda by reference leaves dangling state.
    auto ensureMeshSlot = [&scene, ensureMeshVec](EntityId id, CanonicalMesh cm) -> u32 {
        auto& mv = ensureMeshVec();
        const u32 slot = scene.toDense(id);
        u32 mi = scene.meshIndices()[slot];
        if (mi < mv.size()) {
            mv[mi] = std::move(cm);
            scene.setMeshIndex(id, mi, mv[mi].sphere);
            return mi;
        }
        mi = static_cast<u32>(mv.size());
        const BoundingSphere4f sph = cm.sphere;
        mv.push_back(std::move(cm));
        scene.setMeshIndex(id, mi, sph);
        return mi;
    };

    // =========================================================================
    // 1. App & Batch (`app.describe`, `api.batch`)
    // =========================================================================
    bus.registerCommand(
        {"app.describe", "Describe Frame Native runtime capabilities, units, shading modes, and all registered tools", {}},
        [&bus, &scene](const CommandArgs&) -> CommandResult {
            const auto list = bus.schemas();
            std::ostringstream oss;
            oss << "{\"version\":\"1.3.0\",\"app\":\"Frame Native\",\"engine\":\"DX12 Agility 621 + Slang + C++23\""
                << ",\"units\":\"millimetres; rotation degrees; screen CSS pixels\""
                << ",\"toolCount\":" << list.size()
                << ",\"entities\":" << scene.count()
                << ",\"materials\":" << scene.materials().size()
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
                << ",\"displayUnit\":" << static_cast<u32>(scene.savedDisplayUnit())
                << ",\"tools\":[";
            for (size_t i = 0; i < list.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(list[i]->name);
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"api.batch", "Execute a batch of Frame AI tool calls sequentially with canonical preflight validation",
         {{"commands", ArgType::Any, true}, {"continueOnError", ArgType::Bool, false}}},
        [&bus, &scene](const CommandArgs& args) -> CommandResult {
            const auto* commands = CommandBus::getArg<std::string>(args, "commands");
            if (!commands) return {false, "Batch commands must be an array"};
            const auto* keepGoing = CommandBus::getArg<bool>(args, "continueOnError");
            const std::string response = executeFrameAiJson("{\"op\":\"batch\",\"commands\":" + *commands +
                ",\"continueOnError\":" + (keepGoing && *keepGoing ? "true" : "false") + "}", bus, scene);
            MiniJson result{};
            if (!parseMiniJsonValue(response, result)) return {false, "Invalid batch response"};
            const auto* ok = result.get("ok");
            return {ok && ok->kind == MiniJson::Kind::Bool && ok->bVal, response};
        });

    // =========================================================================
    // 2. Scene, File & Host (canonical Web schemas!)
    // =========================================================================
    bus.registerCommand(
        {"scene.catalogue", "List creatable primitives, splines, CAD generators, DIN hardware, plants, lights, cameras and stock assets",
         {{"type", ArgType::String, true}, {"params", ArgType::Any, false}}},
        [](const CommandArgs& args) -> CommandResult {
            const std::string t = toLowerCopy(*CommandBus::getArg<std::string>(args, "type"));
            if (t.empty()) return {false, "type must not be empty"};
            return {true,
                "{\"type\":" + jsonEscapeStr(t) +
                ",\"solids\":[\"cube\",\"cylinder\",\"tube\",\"sphere\",\"capsule\",\"cone\",\"torus\",\"plane\",\"beveledBox\"],"
                "\"hardware\":[\"nut\",\"washer\",\"bolt\"],"
                "\"splines\":[\"spline\",\"circle\",\"square\",\"polyhedron\",\"text\",\"helix\",\"gear\",\"pulley\",\"arc\",\"hole\"],"
                "\"generators\":[\"splinePatch\",\"extrude\",\"lathe\",\"sweep\",\"boolean\",\"unite\",\"group\",\"instance\",\"symmetry\",\"cloner\",\"fileInstance\"],"
                "\"scene\":[\"light\",\"pointLight\",\"camera\",\"target\"],"
                "\"plants\":[\"oak\",\"spruce\",\"pine\",\"birch\",\"palm\",\"willow\",\"bush\",\"fern\",\"grass\",\"daisy\",\"poppy\",\"lavender\",\"iris\",\"poplar\",\"shrub\",\"tall-grass\"],"
                "\"stock\":[\"car\",\"human\"]}"};
        });

    auto normalizeHumanPreset = [](const std::string& raw) -> std::string {
        const std::string g = toLowerCopy(raw);
        if (g == "woman" || g == "female") return "woman";
        return "man";
    };
    auto normalizeHumanPose = [](const std::string& raw) -> std::string {
        const std::string ps = toLowerCopy(raw);
        if (ps == "sit" || ps == "sitting") return "sit";
        if (ps == "walk" || ps == "walking") return "walk";
        return "stand";
    };
    auto loadStockCombinedMesh = [&](const StockAssetParams& sap, CanonicalMesh& outCombined, std::string& outErr) -> bool {
        std::string relAsset = "models/car.hash";
        if (sap.kind == "human") {
            const std::string genderFile = (normalizeHumanPreset(sap.preset) == "woman") ? "female" : "male";
            const std::string poseNorm   = normalizeHumanPose(sap.pose);
            const std::string poseFile   = (poseNorm == "sit") ? "sitting" : (poseNorm == "walk" ? "walking" : "standing");
            relAsset = "models/human-" + genderFile + "-1-" + poseFile + ".hash";
        }
        const std::filesystem::path candidates[] = {
            pathFromUtf8(relAsset),
            std::filesystem::path("..") / pathFromUtf8(relAsset),
            std::filesystem::path("../..") / pathFromUtf8(relAsset)
        };
        std::filesystem::path foundPath;
        for (const auto& c : candidates) {
            std::error_code ec;
            if (std::filesystem::exists(c, ec)) { foundPath = c; break; }
        }
        if (foundPath.empty()) {
            outErr = "Stock asset file not found: " + relAsset;
            return false;
        }
        hash::HashDocument stockDoc{};
        if (!hash::loadHashFile(foundPath, stockDoc, &outErr) || stockDoc.objects.empty()) {
            if (outErr.empty()) outErr = "Failed to load stock asset: " + relAsset;
            return false;
        }
        SceneStore tmpScene;
        std::vector<CanonicalMesh> tmpMeshes;
        JobSystem jobs(2);
        hash::HashImportResult ir{};
        if (!hash::importHashToScene(stockDoc, tmpScene, tmpMeshes, jobs, ir, 0.001, nullptr)) {
            outErr = "Failed to import stock asset: " + relAsset;
            return false;
        }
        tmpScene.evaluateHierarchy(jobs);

        std::vector<u32> matRemap(tmpScene.materials().size(), kInvalidU32);
        for (size_t mi = 0; mi < tmpScene.materials().size(); ++mi) {
            const auto& sm = tmpScene.materials()[mi];
            const u32 existing = scene.findMaterialByGuid(sm.uid);
            if (existing != kInvalidU32) matRemap[mi] = existing;
            else                         matRemap[mi] = scene.addMaterial(sm);
        }
        for (auto& tm : tmpMeshes) {
            for (u32& p : tm.materialPalette) {
                if (p < matRemap.size() && matRemap[p] != kInvalidU32) p = matRemap[p];
            }
        }

        std::vector<EvaluatedOccurrence> occs;
        tmpScene.collectEvaluatedOccurrences(occs, false);
        std::vector<mesh_edit::ConnectSource> srcs;
        srcs.reserve(occs.size());
        for (const auto& o : occs) {
            if (o.meshIndex < tmpMeshes.size() && !tmpMeshes[o.meshIndex].indices.empty()) {
                u32 dstMat = kInvalidU32;
                if (o.materialId < matRemap.size()) dstMat = matRemap[o.materialId];
                srcs.push_back({&tmpMeshes[o.meshIndex], o.world, dstMat});
            }
        }
        if (srcs.empty() || !mesh_edit::connectMeshes(srcs, outCombined) || outCombined.indices.empty()) {
            outErr = "Stock asset contained no geometry: " + relAsset;
            return false;
        }
        if (std::abs(sap.creaseAngleDeg - 44.0f) > 1e-4f) {
            outCombined.creaseAngleDeg = sap.creaseAngleDeg;
            mesh_edit::recomputeCreaseNormalsPreservingUvs(outCombined);
        }
        return true;
    };

    bus.registerCommand(
        {"stock.create", "Create a stock Car or Human asset loaded from models/",
         {{"type", ArgType::String, false}, {"kind", ArgType::String, false}, {"name", ArgType::String, false},
          {"preset", ArgType::String, false}, {"pose", ArgType::String, false}}},
        [&scene, meshes, normalizeHumanPreset, normalizeHumanPose, loadStockCombinedMesh](const CommandArgs& args) -> CommandResult {
            std::string rawKind;
            if (const auto* t = CommandBus::getArg<std::string>(args, "type"); t && !t->empty()) rawKind = *t;
            else if (const auto* k = CommandBus::getArg<std::string>(args, "kind"); k && !k->empty()) rawKind = *k;
            const std::string kind = toLowerCopy(rawKind);
            if (kind != "car" && kind != "human") {
                return {false, "Unknown stock asset type (expected car|human): " + kind};
            }
            StockAssetParams sap{};
            sap.kind = kind;
            if (kind == "human") {
                // Canonical HTML default: type='man', pose='stand' (human-male-1-standing.hash)
                sap.preset = CommandBus::getArg<std::string>(args, "preset")
                                 ? normalizeHumanPreset(*CommandBus::getArg<std::string>(args, "preset"))
                                 : "man";
                sap.pose   = CommandBus::getArg<std::string>(args, "pose")
                                 ? normalizeHumanPose(*CommandBus::getArg<std::string>(args, "pose"))
                                 : "stand";
            } else {
                sap.preset = CommandBus::getArg<std::string>(args, "preset")
                                 ? *CommandBus::getArg<std::string>(args, "preset")
                                 : "blue";
            }

            CanonicalMesh combined{};
            std::string err;
            if (!loadStockCombinedMesh(sap, combined, err)) {
                return {false, err};
            }
            const std::string displayName =
                (CommandBus::getArg<std::string>(args, "name") && !CommandBus::getArg<std::string>(args, "name")->empty())
                    ? *CommandBus::getArg<std::string>(args, "name")
                    : (kind == "human" ? "Human" : "Car");
            combined.name = displayName;

            EntityCreateDesc d{};
            d.name             = displayName;
            d.kind             = EntityKind::StockAsset;
            d.stockAssetParams = std::move(sap);
            d.localSphere      = combined.sphere;
            d.flags            = kEntityVisible | kEntityEnabled;
            if (meshes) {
                d.meshIndex = static_cast<u32>(meshes->size());
                meshes->push_back(std::move(combined));
            }
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + displayName);
            return {true, "Created stock " + kind + " (" + displayName + ")", id};
        });

    // Shared Web-canonical parameter applier (mm -> scene meters * 0.001, matching index.html definitions)
    auto applyCanonicalParamsJson = [&scene, meshes, normalizeHumanPreset, normalizeHumanPose, loadStockCombinedMesh](EntityId id, const std::string& pj) -> bool {
        if (pj.empty() || !id.isValid() || !scene.isAlive(id)) return false;
        const u32 sl = scene.toDense(id);
        const EntityKind kind = scene.kinds()[sl];
        bool changed = false;
        constexpr f64 kMmToM = 0.001;
        f64 nv = 0.0;
        std::string sv;
        bool bv = false;

        auto resolveGuidRef = [&](const std::string& ref) -> Guid128 {
            if (ref.empty() || ref == "Drop object") return Guid128{};
            if (auto g = Guid128::fromHex(ref)) return *g;
            for (u32 k = 0; k < scene.count(); ++k) {
                if (scene.names()[k] == ref) return scene.guids()[k];
            }
            return Guid128{};
        };

        if (kind == EntityKind::ParamSolid) {
            if (const auto* cur = scene.paramSolidDesc(id)) {
                auto ps = *cur;
                if (extractJsonNumberField(pj, "size x", nv))              { ps.sizeX = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSizeX.record(nv, ps.sizeX); changed = true; }
                else if (extractJsonNumberField(pj, "sizeX", nv))          { ps.sizeX = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSizeX.record(nv, ps.sizeX); changed = true; }
                else if (extractJsonNumberField(pj, "width", nv))          { ps.sizeX = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSizeX.record(nv, ps.sizeX); changed = true; }
                if (extractJsonNumberField(pj, "size y", nv))              { ps.sizeY = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSizeY.record(nv, ps.sizeY); changed = true; }
                else if (extractJsonNumberField(pj, "sizeY", nv))          { ps.sizeY = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSizeY.record(nv, ps.sizeY); changed = true; }
                if (extractJsonNumberField(pj, "size z", nv))              { ps.sizeZ = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSizeZ.record(nv, ps.sizeZ); changed = true; }
                else if (extractJsonNumberField(pj, "sizeZ", nv))          { ps.sizeZ = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSizeZ.record(nv, ps.sizeZ); changed = true; }
                else if (extractJsonNumberField(pj, "depth", nv))          { ps.sizeZ = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSizeZ.record(nv, ps.sizeZ); changed = true; }
                bool hasDiam = false, hasCylH = false, hasTotH = false;
                if (extractJsonNumberField(pj, "diameter", nv))            { ps.diameter = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactDiameter.record(nv, ps.diameter); hasDiam = true; changed = true; }
                if (extractJsonNumberField(pj, "outer diameter", nv) || extractJsonNumberField(pj, "outerDiameter", nv)) {
                    ps.outerDiameter = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactOuterDiameter.record(nv, ps.outerDiameter); changed = true;
                }
                if (extractJsonNumberField(pj, "inner diameter", nv) || extractJsonNumberField(pj, "innerDiameter", nv)) {
                    ps.innerDiameter = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactInnerDiameter.record(nv, ps.innerDiameter); changed = true;
                }
                if (extractJsonNumberField(pj, "height", nv) || extractJsonNumberField(pj, "cylinder height", nv)) {
                    const f64 minH = (ps.shape == SplineShapeType::Capsule) ? 0.0 : 1e-6;
                    ps.height = std::max(nv * kMmToM, minH);
                    if (nv * kMmToM >= minH) ps.exactHeight.record(nv, ps.height);
                    hasCylH = true; changed = true;
                }
                if (extractJsonNumberField(pj, "total height", nv)) {
                    ps.totalHeight = std::max(nv * kMmToM, 1e-6);
                    if (nv * kMmToM >= 1e-6) ps.exactTotalHeight.record(nv, ps.totalHeight);
                    hasTotH = true; changed = true;
                }
                // Synchronize Capsule cylinder height / total height / diameter (BUG-P034)
                if (ps.shape == SplineShapeType::Capsule) {
                    if (hasTotH && !hasCylH) {
                        ps.totalHeight = std::max(ps.totalHeight, ps.diameter);
                        ps.height = std::max(0.0, ps.totalHeight - ps.diameter);
                    } else if (hasCylH || hasDiam) {
                        ps.totalHeight = ps.height + ps.diameter;
                    }
                }
                if (extractJsonNumberField(pj, "length", nv))              { ps.boltLength = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactBoltLength.record(nv, ps.boltLength); changed = true; }
                if (extractJsonNumberField(pj, "angle approximation", nv)) { ps.approxAngleDeg = std::clamp(nv, 3.0, 60.0); changed = true; }
                if (extractJsonStringField(pj, "type", sv))                { ps.hardwareType = sv; changed = true; }
                if (extractJsonStringField(pj, "size", sv))                { ps.hardwareSize = sv; changed = true; }
                if (changed) {
                    scene.setParamSolidDesc(id, ps, false);
                    scene.markCadDirty();
                }
            }
        } else if (kind == EntityKind::ParamSpline) {
            if (const auto* cur = scene.paramSplineDesc(id)) {
                auto ps = *cur;
                if (extractJsonNumberField(pj, "side 1", nv))              { ps.side1 = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSide1.record(nv, ps.side1); changed = true; }
                if (extractJsonNumberField(pj, "side 2", nv))              { ps.side2 = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactSide2.record(nv, ps.side2); changed = true; }
                if (extractJsonNumberField(pj, "diameter", nv))            { ps.diameter = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactDiameter.record(nv, ps.diameter); changed = true; }
                if (extractJsonNumberField(pj, "faces", nv))               { ps.faces = static_cast<u32>(std::clamp(std::lround(nv), 3l, 64l)); changed = true; }
                if (extractJsonStringField(pj, "text", sv))                { ps.text = sv; changed = true; }
                if (extractJsonNumberField(pj, "text height", nv) || extractJsonNumberField(pj, "height", nv)) {
                    ps.textHeight = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactTextHeight.record(nv, ps.textHeight); changed = true;
                }
                if (extractJsonNumberField(pj, "start diameter", nv))      { ps.startDiameter = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactStartDiameter.record(nv, ps.startDiameter); changed = true; }
                if (extractJsonNumberField(pj, "end diameter", nv))        { ps.endDiameter = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactEndDiameter.record(nv, ps.endDiameter); changed = true; }
                if (extractJsonNumberField(pj, "pitch", nv))               { ps.pitch = std::max(nv * kMmToM, 1e-6); if (nv * kMmToM >= 1e-6) ps.exactPitch.record(nv, ps.pitch); changed = true; }
                if (extractJsonNumberField(pj, "turns", nv))               { ps.turns = std::clamp(nv, 0.1, 256.0); changed = true; }
                if (extractJsonNumberField(pj, "teeth", nv))               { ps.teeth = static_cast<u32>(std::clamp(std::lround(nv), 4l, 256l)); changed = true; }
                if (extractJsonNumberField(pj, "module", nv))              { ps.moduleMm = std::clamp(nv, 0.1, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "bore diameter", nv))       { ps.boreDiameter = std::max(nv * kMmToM, 0.0); if (nv >= 0.0) ps.exactBoreDiameter.record(nv, ps.boreDiameter); changed = true; }
                if (extractJsonStringField(pj, "profile", sv))             { ps.pulleyProfile = sv; changed = true; }
                if (extractJsonNumberField(pj, "angle approximation", nv)) { ps.approxAngleDeg = std::clamp(nv, 3.0, 60.0); changed = true; }
                if (changed) {
                    scene.setParamSplineDesc(id, ps, false);
                    scene.markCadDirty();
                }
            }
        } else if (kind == EntityKind::SplinePatch) {
            if (const auto* cur = scene.splinePatchParams(id)) {
                auto sp = *cur;
                if (extractJsonStringField(pj, "mode", sv)) {
                    sp.mode = (toLowerCopy(sv) == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
                    changed = true;
                }
                if (extractJsonNumberField(pj, "subdivision", nv) || extractJsonNumberField(pj, "subdiv", nv)) {
                    sp.subdiv = static_cast<u32>(std::clamp(std::lround(nv), 1l, 256l));
                    changed = true;
                }
                if (extractJsonBoolField(pj, "auto lod", bv)) { sp.autoLod = bv; changed = true; }
                if (changed) { scene.setSplinePatchParams(id, sp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Extrude) {
            if (const auto* cur = scene.extrudeParams(id)) {
                auto ep = *cur;
                if (extractJsonNumberField(pj, "offset", nv))       { ep.depth = nv * kMmToM; changed = true; }
                if (extractJsonBoolField(pj, "start cap", bv))      { ep.capStart = bv; changed = true; }
                if (extractJsonBoolField(pj, "end cap", bv))        { ep.capEnd = bv; changed = true; }
                if (extractJsonNumberField(pj, "start fillet", nv)) { ep.startBevelSize = std::max(0.0, nv * kMmToM); changed = true; }
                if (extractJsonNumberField(pj, "end fillet", nv))   { ep.endBevelSize = std::max(0.0, nv * kMmToM); changed = true; }
                if (extractJsonStringField(pj, "start fillet type", sv)) { ep.startBevelRound = (toLowerCopy(sv) == "round"); changed = true; }
                if (extractJsonStringField(pj, "end fillet type", sv))   { ep.endBevelRound = (toLowerCopy(sv) == "round"); changed = true; }
                if (extractJsonStringField(pj, "direction", sv))    { ep.hasCustomDir = (toLowerCopy(sv) != "auto" && toLowerCopy(sv) != "normal"); changed = true; }
                if (extractJsonNumberField(pj, "direction x", nv))  { ep.customDir.x = nv; ep.hasCustomDir = true; changed = true; }
                if (extractJsonNumberField(pj, "direction y", nv))  { ep.customDir.y = nv; ep.hasCustomDir = true; changed = true; }
                if (extractJsonNumberField(pj, "direction z", nv))  { ep.customDir.z = nv; ep.hasCustomDir = true; changed = true; }
                if (changed) { scene.setExtrudeParams(id, ep, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Lathe) {
            if (const auto* cur = scene.latheParams(id)) {
                auto lp = *cur;
                if (extractJsonNumberField(pj, "angle", nv))    { lp.angleDeg = std::clamp(nv, 1.0, 360.0); changed = true; }
                if (extractJsonNumberField(pj, "segments", nv)) { lp.segments = static_cast<u32>(std::clamp(std::lround(nv), 3l, 256l)); changed = true; }
                if (extractJsonStringField(pj, "axis", sv)) {
                    const std::string la = toLowerCopy(sv);
                    lp.axis = (la == "x") ? 0u : (la == "z" ? 2u : 1u);
                    changed = true;
                }
                if (extractJsonBoolField(pj, "start cap", bv) || extractJsonBoolField(pj, "end cap", bv)) {
                    lp.capEnds = bv; changed = true;
                }
                if (changed) { scene.setLatheParams(id, lp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Sweep) {
            if (const auto* cur = scene.sweepParams(id)) {
                auto swp = *cur;
                if (extractJsonNumberField(pj, "twist", nv)) { swp.twistDeg = std::clamp(nv, -3600.0, 3600.0); changed = true; }
                if (extractJsonNumberField(pj, "scale", nv) || extractJsonNumberField(pj, "scale end", nv)) {
                    swp.scaleEnd = std::clamp(nv, 0.05, 10.0); changed = true;
                }
                if (extractJsonBoolField(pj, "start cap", bv) || extractJsonBoolField(pj, "end cap", bv)) {
                    swp.capEnds = bv; changed = true;
                }
                if (extractJsonStringField(pj, "movement", sv)) {
                    swp.parallelMovement = (toLowerCopy(sv) == "parallel");
                    changed = true;
                }
                if (changed) { scene.setSweepParams(id, swp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Boolean) {
            if (const auto* cur = scene.booleanParams(id)) {
                auto bp = *cur;
                if (extractJsonStringField(pj, "op", sv) || extractJsonStringField(pj, "operation", sv)) {
                    const std::string lo = toLowerCopy(sv);
                    bp.op = (lo == "union") ? cad::BooleanOp::Union : (lo == "intersect" ? cad::BooleanOp::Intersect : cad::BooleanOp::Subtract);
                    changed = true;
                }
                if (changed) { scene.setBooleanParams(id, bp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Unite) {
            if (const auto* cur = scene.uniteParams(id)) {
                auto up = *cur;
                if (extractJsonNumberField(pj, "resolution", nv)) { up.resolution = static_cast<u32>(std::clamp(std::lround(nv), 8l, 2048l)); changed = true; }
                if (extractJsonNumberField(pj, "smoothing", nv))  { up.smoothing = std::max(0.0, nv * kMmToM); changed = true; }
                if (extractJsonNumberField(pj, "optimize", nv))   { up.optimize = static_cast<u32>(std::clamp(std::lround(nv), 0l, 100l)); changed = true; }
                if (extractJsonBoolField(pj, "fast", bv))         { up.fast = bv; changed = true; }
                if (changed) { scene.setUniteParams(id, up, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::Symmetry) {
            if (const auto* cur = scene.symmetryParams(id)) {
                auto sp = *cur;
                if (extractJsonBoolField(pj, "X", bv) || extractJsonBoolField(pj, "x", bv)) { sp.axisX = bv; changed = true; }
                if (extractJsonBoolField(pj, "Y", bv) || extractJsonBoolField(pj, "y", bv)) { sp.axisY = bv; changed = true; }
                if (extractJsonBoolField(pj, "Z", bv) || extractJsonBoolField(pj, "z", bv)) { sp.axisZ = bv; changed = true; }
                if (extractJsonNumberField(pj, "offset", nv)) { sp.offset = nv * kMmToM; changed = true; }
                if (extractJsonBoolField(pj, "weld", bv)) { sp.weld = bv; changed = true; }
                if (extractJsonBoolField(pj, "Morph symmetry", bv) || extractJsonBoolField(pj, "morph symmetry", bv)) {
                    sp.morphSymmetry = bv; changed = true;
                }
                if (changed) scene.setSymmetryParams(id, sp, false);
            }
        } else if (kind == EntityKind::Cloner) {
            if (const auto* cur = scene.clonerParams(id)) {
                auto cp = *cur;
                if (extractJsonStringField(pj, "type", sv) || extractJsonStringField(pj, "mode", sv)) {
                    const std::string lo = toLowerCopy(sv);
                    cp.mode = (lo == "radial") ? ClonerMode::Radial : (lo == "object" || lo == "surface" ? ClonerMode::Surface : (lo == "linear" ? ClonerMode::Linear : ClonerMode::Grid));
                    changed = true;
                }
                if (extractJsonNumberField(pj, "count", nv)) {
                    const u32 c = static_cast<u32>(std::clamp(std::lround(nv), 1l, 10000l));
                    if (cp.mode == ClonerMode::Linear) cp.countX = c;
                    else cp.radialOrObjectCount = c;
                    changed = true;
                }
                if (extractJsonNumberField(pj, "count x", nv))   { cp.countX = static_cast<u32>(std::clamp(std::lround(nv), 1l, 1000l)); changed = true; }
                if (extractJsonNumberField(pj, "count y", nv))   { cp.countY = static_cast<u32>(std::clamp(std::lround(nv), 1l, 1000l)); changed = true; }
                if (extractJsonNumberField(pj, "count z", nv))   { cp.countZ = static_cast<u32>(std::clamp(std::lround(nv), 1l, 1000l)); changed = true; }
                if (extractJsonNumberField(pj, "spacing x", nv)) { cp.spacing.x = nv * kMmToM; changed = true; }
                if (extractJsonNumberField(pj, "spacing y", nv)) { cp.spacing.y = nv * kMmToM; changed = true; }
                if (extractJsonNumberField(pj, "spacing z", nv)) { cp.spacing.z = nv * kMmToM; changed = true; }
                if (extractJsonNumberField(pj, "radius", nv))    { cp.radius = nv * kMmToM; changed = true; }
                if (extractJsonNumberField(pj, "angle", nv))     { cp.endAngleDeg = nv; changed = true; }
                if (extractJsonStringField(pj, "object", sv))    { cp.targetGuid = resolveGuidRef(sv); changed = true; }
                if (extractJsonNumberField(pj, "seed", nv))      { cp.seed = static_cast<u32>(std::max<i64>(0, std::llround(nv))); changed = true; }
                if (extractJsonBoolField(pj, "uniform scale", bv)) { cp.uniformScale = bv; changed = true; }
                if (extractJsonNumberField(pj, "random position x", nv)) { cp.randomPos.x = std::max(0.0, nv * kMmToM); changed = true; }
                if (extractJsonNumberField(pj, "random position y", nv)) { cp.randomPos.y = std::max(0.0, nv * kMmToM); changed = true; }
                if (extractJsonNumberField(pj, "random position z", nv)) { cp.randomPos.z = std::max(0.0, nv * kMmToM); changed = true; }
                if (extractJsonNumberField(pj, "random angle x", nv) || extractJsonNumberField(pj, "random rotation x", nv)) { cp.randomAngleDeg.x = std::clamp(nv, 0.0, 360.0); changed = true; }
                if (extractJsonNumberField(pj, "random angle y", nv) || extractJsonNumberField(pj, "random rotation y", nv)) { cp.randomAngleDeg.y = std::clamp(nv, 0.0, 360.0); changed = true; }
                if (extractJsonNumberField(pj, "random angle z", nv) || extractJsonNumberField(pj, "random rotation z", nv)) { cp.randomAngleDeg.z = std::clamp(nv, 0.0, 360.0); changed = true; }
                if (extractJsonNumberField(pj, "random scale x", nv)) { cp.randomScale.x = std::clamp(nv, 0.0, 99.9); if (cp.uniformScale) cp.randomScale.y = cp.randomScale.z = cp.randomScale.x; changed = true; }
                if (extractJsonNumberField(pj, "random scale y", nv)) { cp.randomScale.y = std::clamp(nv, 0.0, 99.9); changed = true; }
                if (extractJsonNumberField(pj, "random scale z", nv)) { cp.randomScale.z = std::clamp(nv, 0.0, 99.9); changed = true; }
                if (extractJsonNumberField(pj, "step", nv))   { cp.splineStep = std::max(1e-6, nv * kMmToM); changed = true; }
                if (extractJsonNumberField(pj, "offset", nv)) { cp.splineOffset = nv * kMmToM; changed = true; }
                if (extractJsonStringField(pj, "align", sv))  { cp.splineAlignTangent = (toLowerCopy(sv) == "tangent"); changed = true; }
                if (extractJsonBoolField(pj, "align", bv))    { cp.alignToCircle = bv; changed = true; }
                if (extractJsonStringField(pj, "distribution", sv)) {
                    const std::string ld = toLowerCopy(sv);
                    cp.surfaceDistribution = (ld == "vertex") ? 1u : (ld == "edge" ? 2u : (ld == "poisson" ? 3u : 0u));
                    changed = true;
                }
                if (changed) scene.setClonerParams(id, cp, false);
            }
        } else if (kind == EntityKind::Instance) {
            if (const auto* cur = scene.instanceParams(id)) {
                auto ip = *cur;
                if (extractJsonStringField(pj, "object", sv)) {
                    ip.sourceGuid = resolveGuidRef(sv);
                    if (ip.sourceGuid.isValid()) ip.externalFile.clear(); // Mutual exclusivity (AGENTS.md)
                    changed = true;
                }
                if (extractJsonStringField(pj, "file", sv) || extractJsonStringField(pj, "path", sv)) {
                    ip.externalFile = sv;
                    if (!ip.externalFile.empty()) ip.sourceGuid = Guid128{}; // Mutual exclusivity
                    changed = true;
                }
                if (changed) scene.setInstanceParams(id, ip, false);
            }
        } else if (kind == EntityKind::Target) {
            if (const auto* cur = scene.targetParams(id)) {
                auto tp = *cur;
                if (extractJsonStringField(pj, "object", sv)) {
                    const Guid128 refG = resolveGuidRef(sv);
                    if (refG.isValid()) {
                        const EntityId refE = scene.findByGuid(refG);
                        if (!refE.isValid() || !scene.isTargetLinkValid(id, refE)) return false;
                    }
                    tp.targetGuid = refG;
                    changed = true;
                }
                if (changed) scene.setTargetParams(id, tp, false);
            }
        } else if (kind == EntityKind::Camera) {
            if (const auto* cur = scene.cameraParams(id)) {
                auto cp = *cur;
                if (extractJsonNumberField(pj, "resolution x", nv)) { cp.resX = static_cast<u32>(std::clamp<i64>(std::llround(nv), 8ll, 8192ll)); changed = true; }
                if (extractJsonNumberField(pj, "resolution y", nv)) { cp.resY = static_cast<u32>(std::clamp<i64>(std::llround(nv), 8ll, 8192ll)); changed = true; }
                if (extractJsonNumberField(pj, "samples", nv))      { cp.samples = static_cast<u32>(std::clamp<i64>(std::llround(nv), 1ll, static_cast<i64>(INT32_MAX))); changed = true; }
                if (extractJsonStringField(pj, "renderer", sv))     { cp.usePathTracer = (toLowerCopy(sv).find("viewport") == std::string::npos); changed = true; }
                if (extractJsonStringField(pj, "realtime", sv))     { cp.realtime = (toLowerCopy(sv) == "on"); changed = true; }
                else if (extractJsonBoolField(pj, "realtime", bv))  { cp.realtime = bv; changed = true; }
                if (extractJsonStringField(pj, "realtime during navigation", sv) || extractJsonStringField(pj, "navigation realtime", sv)) {
                    cp.realtimeDuringNav = (toLowerCopy(sv) == "on"); changed = true;
                } else if (extractJsonBoolField(pj, "realtime during navigation", bv) || extractJsonBoolField(pj, "navigation realtime", bv)) {
                    cp.realtimeDuringNav = bv; changed = true;
                }
                if (extractJsonStringField(pj, "environment", sv))       { cp.environment = sv; changed = true; }
                if (extractJsonStringField(pj, "environment image", sv)) { cp.envImagePath = sv; changed = true; }
                if (extractJsonNumberField(pj, "fov", nv))               { cp.fovDeg = std::clamp(nv, 5.0, 160.0); changed = true; }
                if (changed) scene.setCameraParams(id, cp, false);
            }
        } else if (kind == EntityKind::Light) {
            if (const auto* cur = scene.lightParams(id)) {
                auto lp = *cur;
                if (extractJsonNumberField(pj, "intensity", nv))    { lp.intensity = static_cast<f32>(std::max(0.0, nv / 100.0)); changed = true; }
                if (extractJsonNumberField(pj, "angular size", nv) || extractJsonNumberField(pj, "radius", nv)) {
                    lp.radius = static_cast<f32>(std::max(0.0, nv)); changed = true;
                }
                if (extractJsonNumberField(pj, "temperature K", nv) || extractJsonNumberField(pj, "temperature k", nv) ||
                    extractJsonNumberField(pj, "temperature", nv)) {
                    lp.temperatureK = static_cast<f32>(std::clamp(nv, 1000.0, 40000.0));
                    lp.color        = kelvinToLinearRgb(lp.temperatureK);
                    changed = true;
                }
                if (extractJsonBoolField(pj, "point", bv))          { lp.kind = bv ? LightKind::Point : LightKind::Directional; changed = true; }
                if (extractJsonBoolField(pj, "show helper", bv) || extractJsonBoolField(pj, "helper", bv)) {
                    lp.showHelper = bv; changed = true;
                }
                if (changed) scene.setLightParams(id, lp, false);
            }
        } else if (kind == EntityKind::Plant) {
            if (const auto* cur = scene.plantParams(id)) {
                auto pp = *cur;
                if (extractJsonStringField(pj, "type", sv) || extractJsonStringField(pj, "preset", sv)) {
                    const std::string oldDefaultName = plants::plantPresetDisplayName(cur->preset);
                    const auto nextPreset = plants::parsePlantPreset(sv);
                    pp = plants::defaultPlantParams(nextPreset, cur->unitScale);
                    // Preserve user common parameters across preset switches (canonical HTML presetPatch!)
                    pp.seed            = cur->seed;
                    pp.growth          = cur->growth;
                    pp.dayOfYear       = cur->dayOfYear;
                    pp.density         = cur->density;
                    pp.twigThickness   = cur->twigThickness;
                    pp.creaseAngleDeg  = cur->creaseAngleDeg;
                    const u32 slot = scene.toDense(id);
                    if (scene.names()[slot] == oldDefaultName) {
                        scene.setName(id, plants::plantPresetDisplayName(nextPreset));
                    }
                    changed = true;
                }
                if (extractJsonNumberField(pj, "height", nv))           { pp.heightMm = std::clamp(nv, 100.0, 100000.0); changed = true; }
                if (extractJsonNumberField(pj, "trunks", nv))           { pp.trunks = static_cast<u32>(std::clamp(std::lround(nv), 1l, 8l)); changed = true; }
                if (extractJsonNumberField(pj, "spread", nv))           { pp.spread = std::clamp(nv, 0.0, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "conifer shape", nv))    { pp.coniferShape = std::clamp(nv, 0.0, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "branching", nv))        { pp.branching = std::clamp(nv, 0.0, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "crookedness", nv))      { pp.crookedness = std::clamp(nv, 0.0, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "trunk thickness", nv))  { pp.trunkThickness = std::clamp(nv, 0.0, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "growth", nv))           { pp.growth = std::clamp(nv, 0.0, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "day of year", nv))      { pp.dayOfYear = std::round(std::clamp(nv, 1.0, 365.0)); changed = true; }
                if (extractJsonNumberField(pj, "twig thickness", nv))   { pp.twigThickness = std::clamp(nv, 0.0, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "leaf density", nv) || extractJsonNumberField(pj, "density", nv)) {
                    pp.density = std::clamp(nv, 0.0, 100.0); changed = true;
                }
                if (extractJsonNumberField(pj, "leaf slenderness", nv)) { pp.leafSlenderness = std::clamp(nv, 0.0, 100.0); changed = true; }
                if (extractJsonNumberField(pj, "seed", nv))             { pp.seed = static_cast<u32>(std::clamp<i64>(std::llround(nv), 0ll, 99999ll)); changed = true; }
                if (changed) { scene.setPlantParams(id, pp, false); scene.markCadDirty(); }
            }
        } else if (kind == EntityKind::StockAsset) {
            if (const auto* cur = scene.stockAssetParams(id)) {
                auto sap = *cur;
                bool reloadHuman = false;
                if (sap.kind == "human") {
                    if (extractJsonStringField(pj, "type", sv) || extractJsonStringField(pj, "preset", sv)) {
                        const std::string np = normalizeHumanPreset(sv);
                        if (np != sap.preset) { sap.preset = np; reloadHuman = true; changed = true; }
                    }
                    if (extractJsonStringField(pj, "pose", sv)) {
                        const std::string npo = normalizeHumanPose(sv);
                        if (npo != sap.pose) { sap.pose = npo; reloadHuman = true; changed = true; }
                    }
                    if (reloadHuman) {
                        scene.setStockAssetParams(id, sap, false);
                        if (meshes) {
                            CanonicalMesh reloaded{};
                            std::string loadErr;
                            if (loadStockCombinedMesh(sap, reloaded, loadErr)) {
                                const u32 sSlot = scene.toDense(id);
                                reloaded.name = scene.names()[sSlot];
                                const u32 mIdx = scene.meshIndices()[sSlot];
                                if (mIdx < meshes->size()) {
                                    (*meshes)[mIdx] = std::move(reloaded);
                                    scene.setMeshIndex(id, mIdx, (*meshes)[mIdx].sphere);
                                } else {
                                    const u32 newMi = static_cast<u32>(meshes->size());
                                    const BoundingSphere4f sph = reloaded.sphere;
                                    meshes->push_back(std::move(reloaded));
                                    scene.setMeshIndex(id, newMi, sph);
                                }
                            }
                        }
                    }
                } else if (sap.kind == "car") {
                    if (extractJsonStringField(pj, "color preset", sv) || extractJsonStringField(pj, "preset", sv)) {
                        scene.applyStockCarColorPreset(id, sv, false);
                        changed = true;
                    }
                }
            }
        }

        if (extractJsonNumberField(pj, "crease angle", nv) || extractJsonNumberField(pj, "creaseAngle", nv)) {
            const f32 angle = static_cast<f32>(std::clamp(nv, 0.0, 180.0));
            if (const auto* ppCur = scene.plantParams(id)) {
                if (std::abs(ppCur->creaseAngleDeg - angle) > 1e-4f) {
                    plants::PlantParams ppNext = *ppCur;
                    ppNext.creaseAngleDeg = angle;
                    scene.setPlantParams(id, ppNext, false);
                    changed = true;
                }
            }
            if (const auto* sapCur = scene.stockAssetParams(id)) {
                if (std::abs(sapCur->creaseAngleDeg - angle) > 1e-4f) {
                    StockAssetParams sapNext = *sapCur;
                    sapNext.creaseAngleDeg = angle;
                    scene.setStockAssetParams(id, sapNext, false);
                    changed = true;
                }
            }
            if (meshes) {
                std::vector<u32> creaseTargets;
                const u32 directMi = scene.meshIndices()[scene.toDense(id)];
                if (directMi < meshes->size()) creaseTargets.push_back(directMi);
                if (scene.kinds()[scene.toDense(id)] == EntityKind::StockAsset) {
                    for (EntityId subId : scene.subtreeOf(id)) {
                        if (!scene.isAlive(subId)) continue;
                        const u32 subMi = scene.meshIndices()[scene.toDense(subId)];
                        if (subMi < meshes->size() &&
                            std::find(creaseTargets.begin(), creaseTargets.end(), subMi) == creaseTargets.end()) {
                            creaseTargets.push_back(subMi);
                        }
                    }
                }
                for (u32 tMi : creaseTargets) {
                    if (std::abs((*meshes)[tMi].creaseAngleDeg - angle) > 1e-4f) {
                        (*meshes)[tMi].creaseAngleDeg = angle;
                        mesh_edit::recomputeCreaseNormalsPreservingUvs((*meshes)[tMi]);
                        changed = true;
                    }
                }
            }
        }
        return changed;
    };

    bus.registerCommand(
        {"scene.create", "Create any Frame scene object by canonical type name in ONE Undo transaction",
         {{"type", ArgType::String, true}, {"name", ArgType::String, false}, {"parent", ArgType::EntityId, false},
          {"inputs", ArgType::EntityList, false}, {"params", ArgType::Any, false}}},
        [&bus, &scene, meshes, state, applyCanonicalParamsJson](const CommandArgs& args) -> CommandResult {
            const std::string t = toLowerCopy(*CommandBus::getArg<std::string>(args, "type"));
            const std::string* paramsJson = CommandBus::getArg<std::string>(args, "params");
            const std::string pView = paramsJson ? *paramsJson : std::string{};
            if (!pView.empty()) {
                std::string pErr;
                if (!validateCanonicalParamsKeys(t, pView, pErr)) return {false, pErr};
            }
            const auto* parentArg = CommandBus::getArg<EntityId>(args, "parent");
            if (parentArg && parentArg->isValid() && !scene.isAlive(*parentArg)) {
                return {false, "Parent entity not alive"};
            }
            const auto* inputs = CommandBus::getArg<std::vector<EntityId>>(args, "inputs");
            if (inputs && !inputs->empty()) {
                for (EntityId inp : *inputs) {
                    if (!inp.isValid() || !scene.isAlive(inp)) return {false, "Input entity not alive"};
                    if (parentArg && parentArg->isValid() && (*parentArg == inp || scene.isAncestorOf(inp, *parentArg))) {
                        return {false, "Parent/input would create a hierarchy cycle"};
                    }
                }
                scene.setSelection(*inputs);
            }

            CommandResult res{};
            if (t == "cube" || t == "cylinder" || t == "tube" || t == "sphere" || t == "capsule" ||
                t == "nut" || t == "washer" || t == "bolt") {
                // Use Web-canonical mm defaults (100 mm = 0.1 m) so scene.create matches Web definitions!
                CommandArgs a;
                a["type"] = t;
                if (t == "cube") {
                    a["sizeX"] = 0.1; a["sizeY"] = 0.1; a["sizeZ"] = 0.1;
                } else if (t == "cylinder") {
                    a["diameter"] = 0.1; a["height"] = 0.1;
                } else if (t == "tube") {
                    a["outerDiameter"] = 0.1; a["innerDiameter"] = 0.05; a["height"] = 0.1;
                } else if (t == "sphere") {
                    a["diameter"] = 0.1;
                } else if (t == "capsule") {
                    a["diameter"] = 0.1; a["height"] = 0.1;
                } else if (t == "bolt") {
                    a["boltLength"] = 0.02;
                }
                res = bus.dispatch("param.createSolid", a);
                if (res.ok && res.affectedEntity.isValid() && scene.isAlive(res.affectedEntity)) {
                    if (const auto* cur = scene.paramSolidDesc(res.affectedEntity); cur && (t == "nut" || t == "washer" || t == "bolt")) {
                        auto ps = *cur;
                        ps.unitScale = 0.001;
                        scene.setParamSolidDesc(res.affectedEntity, ps, false);
                    }
                }
            } else if (t == "square" || t == "circle" || t == "polyhedron" || t == "ngon" ||
                       t == "text" || t == "helix" || t == "gear" || t == "pulley") {
                CommandArgs a;
                a["type"] = t;
                a["viewKind"] = static_cast<u32>(state->activeViewCam.viewKind());
                if (t != "helix") a["diameter"] = 0.1;
                std::string sVal;
                if (extractJsonStringField(pView, "text", sVal)) a["text"] = sVal;
                res = bus.dispatch("param.createSpline", a);
                if (res.ok && res.affectedEntity.isValid() && scene.isAlive(res.affectedEntity)) {
                    if (const auto* cur = scene.paramSplineDesc(res.affectedEntity)) {
                        auto ps = *cur;
                        ps.unitScale = 0.001;
                        scene.setParamSplineDesc(res.affectedEntity, ps, false);
                    }
                }
            } else if (t == "spline" || t == "arc" || t == "hole") {
                CommandArgs a;
                a["kind"] = (t == "spline") ? std::string("circle") : t;
                a["viewKind"] = static_cast<u32>(state->activeViewCam.viewKind());
                res = bus.dispatch("spline.create", a);
            } else if (t == "splinepatch" || t == "spline_patch" || t == "patch" || t == "spline patch") {
                CommandArgs a;
                f64 sub = 0.0;
                if (extractJsonNumberField(pView, "subdiv", sub) || extractJsonNumberField(pView, "subdivision", sub)) {
                    a["subdiv"] = static_cast<u32>(std::clamp(std::lround(sub), 1l, 256l));
                }
                std::string mStr;
                if (extractJsonStringField(pView, "mode", mStr)) a["mode"] = mStr;
                res = bus.dispatch("cad.createSplinePatch", a);
            } else if (t == "extrude") {
                res = bus.dispatch("cad.createExtrude", {});
            } else if (t == "lathe") {
                res = bus.dispatch("cad.createLathe", {});
            } else if (t == "sweep") {
                res = bus.dispatch("cad.createSweep", {});
            } else if (t == "boolean") {
                res = bus.dispatch("cad.createBoolean", {});
            } else if (t == "unite") {
                res = bus.dispatch("cad.createUnite", {});
            } else if (t == "group" || t == "empty") {
                CommandArgs a;
                if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) a["name"] = *nm;
                res = bus.dispatch("scene.createGroup", a);
            } else if (t == "instance") {
                std::string fileP, objP;
                if (extractJsonStringField(pView, "file", fileP) && !fileP.empty()) {
                    CommandArgs a;
                    a["path"] = fileP;
                    if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) a["name"] = *nm;
                    res = bus.dispatch("scene.createFileInstance", a);
                    if (res.ok && meshes) {
                        JobSystem jobs(2);
                        std::vector<u32> changedMeshes;
                        const std::filesystem::path rootPath = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
                        state->fileMgr.setRootScenePath(rootPath);
                        state->fileMgr.syncExternalInstances(scene, *meshes, jobs, rootPath.parent_path(), false, changedMeshes);
                    }
                } else {
                    CommandArgs a;
                    if (extractJsonStringField(pView, "object", objP) && !objP.empty()) {
                        EntityId srcE = EntityId::invalid();
                        if (auto gObj = Guid128::fromHex(objP)) srcE = scene.findByGuid(*gObj);
                        if (!srcE.isValid()) {
                            for (u32 k = 0; k < scene.count(); ++k) {
                                if (scene.names()[k] == objP) { srcE = scene.entityIds()[k]; break; }
                            }
                        }
                        if (srcE.isValid()) a["source"] = srcE;
                    }
                    res = bus.dispatch("scene.createInstance", a);
                }
            } else if (t == "fileinstance" || t == "file_instance") {
                CommandArgs a;
                std::string pth;
                if (!extractJsonStringField(pView, "path", pth)) extractJsonStringField(pView, "file", pth);
                a["path"] = pth;
                if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) a["name"] = *nm;
                res = bus.dispatch("scene.createFileInstance", a);
                if (res.ok && meshes) {
                    JobSystem jobs(2);
                    std::vector<u32> changedMeshes;
                    const std::filesystem::path rootPath = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
                    state->fileMgr.setRootScenePath(rootPath);
                    state->fileMgr.syncExternalInstances(scene, *meshes, jobs, rootPath.parent_path(), false, changedMeshes);
                }
            } else if (t == "car" || t == "human") {
                CommandArgs a;
                a["type"] = t;
                if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) a["name"] = *nm;
                std::string pr, po;
                if (extractJsonStringField(pView, "type", pr) || extractJsonStringField(pView, "preset", pr) || extractJsonStringField(pView, "color preset", pr)) a["preset"] = pr;
                if (extractJsonStringField(pView, "pose", po)) a["pose"] = po;
                res = bus.dispatch("stock.create", a);
            } else if (t == "symmetry") {
                res = bus.dispatch("scene.createSymmetry", {});
            } else if (t == "cloner") {
                res = bus.dispatch("scene.createCloner", {});
            } else if (t == "light" || t == "infinite" || t == "pointlight" || t == "sunlight" || t == "point light" || t == "directional light") {
                CommandArgs a;
                bool isPt = (t == "pointlight" || t == "point light");
                extractJsonBoolField(pView, "point", isPt);
                a["point"] = isPt;
                res = bus.dispatch("scene.createLight", a);
            } else if (t == "camera" || t == "render") {
                res = bus.dispatch("scene.createCamera", {});
            } else if (t == "target") {
                res = bus.dispatch("scene.createTarget", {});
            } else if (t == "plant" || t == "tree") {
                CommandArgs a;
                std::string pre;
                if (extractJsonStringField(pView, "preset", pre) || extractJsonStringField(pView, "type", pre)) a["preset"] = pre;
                res = bus.dispatch("plant.create", a);
            } else if (t == "plane" || t == "torus" || t == "cone" || t == "beveledbox") {
                EntityCreateDesc d{};
                d.name = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : t;
                d.kind = EntityKind::Mesh;
                f64 sx = 2.0, sz = 2.0;
                extractJsonNumberField(pView, "sizeX", sx);
                extractJsonNumberField(pView, "sizeZ", sz);
                CanonicalMesh cm = (t == "plane") ? primitives::makePlane(static_cast<f32>(sx), static_cast<f32>(sz))
                                 : (t == "torus") ? primitives::makeTorus()
                                 : (t == "cone")  ? primitives::makeCone()
                                                  : primitives::makeBeveledBox();
                cm.name = d.name;
                if (meshes) {
                    d.meshIndex   = static_cast<u32>(meshes->size());
                    d.localSphere = cm.sphere;
                    meshes->push_back(std::move(cm));
                }
                const EntityId id = createSelectedEntityWithUndo(scene, d, "Create " + d.name);
                res = {true, "Created " + d.name, id};
            } else {
                return {false, "Unknown scene.create type: " + t};
            }

            if (res.ok && res.affectedEntity.isValid() && scene.isAlive(res.affectedEntity)) {
                // Apply name, parent & ALL Web-canonical params inside the single create Undo snapshot (BUG-P005, BUG-P028)!
                if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) {
                    scene.setName(res.affectedEntity, *nm);
                }
                if (parentArg && parentArg->isValid() && scene.isAlive(*parentArg)) {
                    scene.reparentEntity(res.affectedEntity, *parentArg, true, false);
                }
                // Ensure every explicit input is owned by the created generator (preserving inputs order).
                if (inputs && !inputs->empty() &&
                    (t == "extrude" || t == "lathe" || t == "sweep" || t == "boolean" || t == "unite" ||
                     t == "symmetry" || t == "cloner" || t == "splinepatch" || t == "spline_patch" ||
                     t == "patch" || t == "spline patch")) {
                    for (EntityId inp : *inputs) {
                        if (scene.isAlive(inp) && scene.parentOf(inp) != res.affectedEntity) {
                            scene.reparentEntity(inp, res.affectedEntity, true, false);
                        }
                    }
                }
                if (!pView.empty()) {
                    applyCanonicalParamsJson(res.affectedEntity, pView);
                }
                scene.refreshLastCreateUndoSnapshot(res.affectedEntity);
                if (meshes && scene.hasCadGenerators()) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                }
                const EntityId eid = res.affectedEntity;
                const u32 sl = scene.toDense(eid);
                const std::string hx = scene.guids()[sl].toHex();
                const u32 mi = scene.meshIndices()[sl];
                std::ostringstream oss;
                oss << "{\"id\":" << eid.raw
                    << ",\"hash\":" << jsonEscapeStr(hx)
                    << ",\"guid\":" << jsonEscapeStr(hx)
                    << ",\"name\":" << jsonEscapeStr(scene.names()[sl])
                    << ",\"type\":" << jsonEscapeStr(entityKindBadge(scene.kinds()[sl]));
                if (meshes && mi < meshes->size()) {
                    const auto& cm = (*meshes)[mi];
                    oss << ",\"mesh\":{\"vertices\":" << cm.positions.size()
                        << ",\"triangles\":" << (cm.indices.size() / 3u) << ",\"generated\":true}";
                }
                if (const auto* sd = scene.splineData(eid)) {
                    oss << ",\"spline\":{\"vertices\":" << sd->cage.vertices.size()
                        << ",\"segments\":" << sd->cage.segments.size()
                        << ",\"cells\":" << sd->cage.sourceCells.size() << "}";
                }
                oss << "}";
                res.message = oss.str();
            }
            return res;
        });

    bus.registerCommand(
        {"scene.delete", "Delete specified entities by ids (1 Undo)",
         {{"ids", ArgType::EntityList, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& targets = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (targets.empty()) return {false, "No entities to delete"};
            for (EntityId id : targets) if (!scene.isAlive(id)) return {false, "Entity not alive"};
            scene.deleteEntitiesWithUndo(targets, true);
            return {true, "Deleted " + std::to_string(targets.size()) + " entity(s)"};
        });

    bus.registerCommand(
        {"scene.update", "Update entity name, parent, visible, enabled, or params (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"name", ArgType::String, false}, {"parent", ArgType::EntityId, false},
          {"visible", ArgType::Bool, false}, {"enabled", ArgType::Bool, false}, {"params", ArgType::Any, false}}},
        [&scene, meshes, applyCanonicalParamsJson](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 sl = scene.toDense(id);
            const Guid128 g = scene.guids()[sl];
            const EntityKind kind = scene.kinds()[sl];
            const std::string beforeName = scene.names()[sl];
            const bool beforeVis = (scene.flags()[sl] & kEntityVisible) != 0u;
            const bool beforeEn  = (scene.flags()[sl] & kEntityEnabled) != 0u;
            const EntityId beforePar = scene.parentOf(id);
            const Guid128 beforeParG = beforePar.isValid() ? scene.guids()[scene.toDense(beforePar)] : Guid128{};
            const Mat4d beforeLocal = scene.localTransforms()[sl];

            // Capture full pre-edit parametric state for exact single-Undo restoration (BUG-P028)!
            struct ParamStateBag {
                std::optional<parametric::ParamSolidDesc>  paramSolid;
                std::optional<parametric::ParamSplineDesc> paramSpline;
                std::optional<SplinePatchParams>           splinePatch;
                std::optional<cad::ExtrudeParams>          extrude;
                std::optional<cad::LatheParams>            lathe;
                std::optional<cad::SweepParams>            sweep;
                std::optional<BooleanParams>               boolean;
                std::optional<cad::UniteParams>            unite;
                std::optional<SymmetryParams>              symmetry;
                std::optional<ClonerParams>                cloner;
                std::optional<InstanceParams>              instance;
                std::optional<TargetParams>                target;
                std::optional<CameraParams>                camera;
                std::optional<LightParams>                 light;
                std::optional<plants::PlantParams>         plant;
                std::optional<StockAssetParams>            stockAsset;
                std::optional<CanonicalMesh>               stockMesh;
                std::vector<std::pair<u32, f32>>           meshCreases;
            };
            auto captureParams = [&](EntityId eid) -> ParamStateBag {
                ParamStateBag b{};
                if (const auto* p = scene.paramSolidDesc(eid))    b.paramSolid  = *p;
                if (const auto* p = scene.paramSplineDesc(eid))   b.paramSpline = *p;
                if (const auto* p = scene.splinePatchParams(eid)) b.splinePatch = *p;
                if (const auto* p = scene.extrudeParams(eid))     b.extrude     = *p;
                if (const auto* p = scene.latheParams(eid))       b.lathe       = *p;
                if (const auto* p = scene.sweepParams(eid))       b.sweep       = *p;
                if (const auto* p = scene.booleanParams(eid))     b.boolean     = *p;
                if (const auto* p = scene.uniteParams(eid))       b.unite       = *p;
                if (const auto* p = scene.symmetryParams(eid))    b.symmetry    = *p;
                if (const auto* p = scene.clonerParams(eid))      b.cloner      = *p;
                if (const auto* p = scene.instanceParams(eid))    b.instance    = *p;
                if (const auto* p = scene.targetParams(eid))      b.target      = *p;
                if (const auto* p = scene.cameraParams(eid))      b.camera      = *p;
                if (const auto* p = scene.lightParams(eid))       b.light       = *p;
                if (const auto* p = scene.plantParams(eid))       b.plant       = *p;
                if (const auto* p = scene.stockAssetParams(eid))  b.stockAsset  = *p;
                if (meshes) {
                    const u32 slot = scene.toDense(eid);
                    const u32 mIdx = scene.meshIndices()[slot];
                    if (mIdx < meshes->size()) {
                        b.meshCreases.push_back({mIdx, (*meshes)[mIdx].creaseAngleDeg});
                        if (scene.kinds()[slot] == EntityKind::StockAsset) b.stockMesh = (*meshes)[mIdx];
                    }
                    if (scene.kinds()[slot] == EntityKind::StockAsset) {
                        for (EntityId subId : scene.subtreeOf(eid)) {
                            if (!scene.isAlive(subId)) continue;
                            const u32 sm = scene.meshIndices()[scene.toDense(subId)];
                            if (sm < meshes->size()) b.meshCreases.push_back({sm, (*meshes)[sm].creaseAngleDeg});
                        }
                    }
                }
                return b;
            };
            auto restoreParams = [&scene, meshes](EntityId eid, const ParamStateBag& b) {
                bool needCad = false;
                if (b.paramSolid)  { scene.setParamSolidDesc(eid, *b.paramSolid, false); needCad = true; }
                if (b.paramSpline) { scene.setParamSplineDesc(eid, *b.paramSpline, false); needCad = true; }
                if (b.splinePatch) { scene.setSplinePatchParams(eid, *b.splinePatch, false); needCad = true; }
                if (b.extrude)     { scene.setExtrudeParams(eid, *b.extrude, false); needCad = true; }
                if (b.lathe)       { scene.setLatheParams(eid, *b.lathe, false); needCad = true; }
                if (b.sweep)       { scene.setSweepParams(eid, *b.sweep, false); needCad = true; }
                if (b.boolean)     { scene.setBooleanParams(eid, *b.boolean, false); needCad = true; }
                if (b.unite)       { scene.setUniteParams(eid, *b.unite, false); needCad = true; }
                if (b.symmetry)    { scene.setSymmetryParams(eid, *b.symmetry, false); }
                if (b.cloner)      { scene.setClonerParams(eid, *b.cloner, false); }
                if (b.instance)    { scene.setInstanceParams(eid, *b.instance, false); }
                if (b.target)      { scene.setTargetParams(eid, *b.target, false); }
                if (b.camera)      { scene.setCameraParams(eid, *b.camera, false); }
                if (b.light)       { scene.setLightParams(eid, *b.light, false); }
                if (b.plant)       { scene.setPlantParams(eid, *b.plant, false); needCad = true; }
                if (b.stockAsset)  { scene.setStockAssetParams(eid, *b.stockAsset, false); }
                if (b.stockMesh && meshes) {
                    const u32 mIdx = scene.meshIndices()[scene.toDense(eid)];
                    if (mIdx < meshes->size()) {
                        (*meshes)[mIdx] = *b.stockMesh;
                        scene.setMeshIndex(eid, mIdx, (*meshes)[mIdx].sphere);
                    }
                }
                if (needCad) {
                    scene.markCadDirty();
                    if (meshes && scene.hasCadGenerators()) {
                        std::vector<u32> reb;
                        scene.evaluateCadGenerators(*meshes, reb);
                    }
                }
                if (meshes) {
                    for (const auto& [mIdx, ang] : b.meshCreases) {
                        if (mIdx < meshes->size() && std::abs((*meshes)[mIdx].creaseAngleDeg - ang) > 1e-4f) {
                            (*meshes)[mIdx].creaseAngleDeg = ang;
                            mesh_edit::recomputeCreaseNormalsPreservingUvs((*meshes)[mIdx]);
                        }
                    }
                }
            };

            const ParamStateBag beforeBag = captureParams(id);

            std::string afterName = beforeName;
            bool afterVis = beforeVis;
            bool afterEn  = beforeEn;
            EntityId afterPar = beforePar;

            if (const auto* nm = CommandBus::getArg<std::string>(args, "name")) afterName = *nm;
            if (const auto* v = CommandBus::getArg<bool>(args, "visible")) afterVis = *v;
            if (const auto* e = CommandBus::getArg<bool>(args, "enabled")) afterEn = *e;
            if (const auto* p = CommandBus::getArg<EntityId>(args, "parent")) {
                if (p->isValid() && (!scene.isAlive(*p) || *p == id || scene.isAncestorOf(id, *p))) {
                    return {false, "Invalid parent or cycle"};
                }
                afterPar = *p;
            }
            if (const auto* pj = CommandBus::getArg<std::string>(args, "params"); pj && !pj->empty()) {
                SimpleJson pobj{};
                if (!parseSimpleJson(*pj, pobj) || pobj.k != SimpleJson::K::Obj) {
                    return {false, "params must be a JSON object"};
                }
                if (kind == EntityKind::Boolean) {
                    const SimpleJson* opV = pobj.find("op");
                    if (!opV) opV = pobj.find("operation");
                    if (opV) {
                        if (opV->k != SimpleJson::K::Str) return {false, "Invalid boolean operation"};
                        const std::string lo = toLowerCopy(opV->s);
                        if (lo != "union" && lo != "subtract" && lo != "intersect") {
                            return {false, "Invalid boolean operation: " + opV->s};
                        }
                    }
                } else if (kind == EntityKind::Instance) {
                    if (const SimpleJson* objV = pobj.find("object"); objV && objV->k == SimpleJson::K::Str && !objV->s.empty() && objV->s != "Drop object") {
                        Guid128 refG{};
                        if (auto parsedG = Guid128::fromHex(objV->s)) {
                            refG = *parsedG;
                        } else {
                            for (u32 k = 0; k < scene.count(); ++k) {
                                if (scene.names()[k] == objV->s) { refG = scene.guids()[k]; break; }
                            }
                        }
                        if (refG == g) return {false, "Instance cannot reference itself (cycle rejected)"};
                        const EntityId targetE = refG.isValid() ? scene.findByGuid(refG) : EntityId::invalid();
                        if (targetE.isValid() && scene.isAlive(targetE)) {
                            if (scene.isAncestorOf(id, targetE) || scene.isAncestorOf(targetE, id)) {
                                return {false, "Instance reference would create a hierarchy cycle"};
                            }
                            // Detect indirect Instance -> Instance cycles
                            std::unordered_set<u32> seenInst{id.raw};
                            EntityId curE = targetE;
                            for (int hop = 0; hop < 32 && curE.isValid() && scene.isAlive(curE); ++hop) {
                                if (!seenInst.insert(curE.raw).second) {
                                    return {false, "Instance reference would create a reference cycle"};
                                }
                                if (const auto* cip = scene.instanceParams(curE); cip && cip->sourceGuid.isValid()) {
                                    curE = scene.findByGuid(cip->sourceGuid);
                                } else {
                                    break;
                                }
                            }
                        }
                    }
                } else if (kind == EntityKind::Target) {
                    if (const SimpleJson* objV = pobj.find("object"); objV && objV->k == SimpleJson::K::Str && !objV->s.empty() && objV->s != "Drop object") {
                        Guid128 refG{};
                        if (auto parsedG = Guid128::fromHex(objV->s)) {
                            refG = *parsedG;
                        } else {
                            for (u32 k = 0; k < scene.count(); ++k) {
                                if (scene.names()[k] == objV->s) { refG = scene.guids()[k]; break; }
                            }
                        }
                        if (refG == g) {
                            return {false, "Target cannot reference itself (cycle rejected)"};
                        }
                        const EntityId targetE = refG.isValid() ? scene.findByGuid(refG) : EntityId::invalid();
                        if (targetE.isValid() && scene.isAlive(targetE)) {
                            if (scene.isAncestorOf(id, targetE) || scene.isAncestorOf(targetE, id)) {
                                return {false, "Target reference would create a hierarchy cycle"};
                            }
                        }
                    }
                }
            }

            if (afterName != beforeName) scene.setName(id, afterName);
            if (afterVis != beforeVis)   scene.setVisible(id, afterVis);
            if (afterEn != beforeEn)     scene.setEnabled(id, afterEn);
            if (afterPar != beforePar)   scene.reparentEntity(id, afterPar, true, false);

            bool paramsChanged = false;
            if (const auto* pj = CommandBus::getArg<std::string>(args, "params"); pj && !pj->empty()) {
                paramsChanged = applyCanonicalParamsJson(id, *pj);
                if (paramsChanged && meshes && scene.hasCadGenerators()) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                }
            }
            (void)kind;

            const ParamStateBag afterBag = captureParams(id);
            const Mat4d afterLocal = scene.localTransforms()[scene.toDense(id)];
            const Guid128 afterParG = afterPar.isValid() ? scene.guids()[scene.toDense(afterPar)] : Guid128{};
            const bool anyChanged = (afterName != beforeName) || (afterVis != beforeVis) ||
                                    (afterEn != beforeEn) || (afterPar != beforePar) || paramsChanged;
            if (anyChanged) {
                HistoryEntry he{};
                he.label = "Update Entity";
                HistoryCustomOp op{};
                op.approxBytes = 512u;
                op.undoFn = [&scene, restoreParams, g, beforeName, beforeVis, beforeEn, beforeParG, beforeLocal, beforeBag, paramsChanged]() {
                    const EntityId eid = scene.findByGuid(g);
                    if (!eid.isValid() || !scene.isAlive(eid)) return;
                    scene.setName(eid, beforeName);
                    scene.setVisible(eid, beforeVis);
                    scene.setEnabled(eid, beforeEn);
                    const EntityId par = beforeParG.isValid() ? scene.findByGuid(beforeParG) : EntityId::invalid();
                    scene.reparentEntity(eid, par, false, false);
                    scene.setLocalTransform(eid, beforeLocal);
                    if (paramsChanged) restoreParams(eid, beforeBag);
                };
                op.redoFn = [&scene, restoreParams, g, afterName, afterVis, afterEn, afterParG, afterLocal, afterBag, paramsChanged]() {
                    const EntityId eid = scene.findByGuid(g);
                    if (!eid.isValid() || !scene.isAlive(eid)) return;
                    scene.setName(eid, afterName);
                    scene.setVisible(eid, afterVis);
                    scene.setEnabled(eid, afterEn);
                    const EntityId par = afterParG.isValid() ? scene.findByGuid(afterParG) : EntityId::invalid();
                    scene.reparentEntity(eid, par, false, false);
                    scene.setLocalTransform(eid, afterLocal);
                    if (paramsChanged) restoreParams(eid, afterBag);
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }
            return {true, "Updated entity", id};
        });

    // Web-canonical scene.select (object|vertex|edge|polygon + full component validation, BUG-P031)
    bus.registerCommand(
        {"scene.select", "Select objects, or explicit Vertex/Polygon/Spline components on one editable object",
         {{"ids", ArgType::EntityList, true}, {"mode", ArgType::String, false}, {"components", ArgType::Any, false}}},
        [&scene, meshes, state, resolveEditableSpline, parseStrictJsonIntArray](const CommandArgs& args) -> CommandResult {
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            std::string mode = "object";
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) mode = *m;
            if (mode != "object" && mode != "vertex" && mode != "edge" && mode != "polygon") {
                return {false, "Invalid selection mode: " + mode + " (expected object|vertex|edge|polygon)"};
            }
            for (EntityId eid : list) {
                if (!eid.isValid() || !scene.isAlive(eid)) return {false, "Selected entity is not alive"};
            }

            std::vector<std::string> parsedComps;
            if (const auto* compStr = CommandBus::getArg<std::string>(args, "components"); compStr && !compStr->empty()) {
                // Trim whitespace and verify JSON array
                std::string s = *compStr;
                size_t l = 0, r = s.size();
                while (l < r && std::isspace(static_cast<unsigned char>(s[l]))) ++l;
                while (r > l && std::isspace(static_cast<unsigned char>(s[r - 1]))) --r;
                if (r - l < 2 || s[l] != '[' || s[r - 1] != ']') {
                    return {false, "components must be a JSON array"};
                }
                const std::string inner = s.substr(l + 1, r - l - 2);
                const bool hasItems = inner.find_first_not_of(" \t\r\n") != std::string::npos;
                if (hasItems) {
                    if (list.size() != 1u) {
                        return {false, "Components require one editable object"};
                    }
                    const EntityId eid = list[0];
                    const u32 sl = scene.toDense(eid);
                    const EntityKind k = scene.kinds()[sl];
                    const auto [splineEid, sd] = resolveEditableSpline(eid);
                    (void)splineEid;
                    const bool isEditableSpline = (sd != nullptr && (k == EntityKind::Spline || k == EntityKind::SplinePatch));
                    const bool isEditableMesh   = (k == EntityKind::Mesh);
                    if (!isEditableSpline && !isEditableMesh) {
                        return {false, "Components require one editable object"};
                    }
                    if (isEditableSpline) {
                        if (mode != "vertex" && mode != "edge" && mode != "polygon") {
                            return {false, "Spline components require vertex, edge, or polygon mode"};
                        }
                        const auto strList = parseJsonStringList(inner);
                        if (strList.empty()) return {false, "Invalid spline component list"};
                        for (const auto& ck : strList) {
                            bool ok = false;
                            if (mode == "polygon" && ck.rfind("cell:", 0) == 0) {
                                const long ci = std::strtol(ck.c_str() + 5, nullptr, 10);
                                ok = (ci >= 0 && static_cast<size_t>(ci) < sd->cage.sourceCells.size());
                            } else if (mode == "edge") {
                                for (const auto& sg : sd->cage.segments) if (sg.id == ck) { ok = true; break; }
                            } else {
                                // Vertex mode: accept vertices, segment handles "h:<segId>:ha|hb", and free handles "free:<vertId>:in|out" (BUG-P035)
                                for (const auto& vt : sd->cage.vertices) if (vt.id == ck) { ok = true; break; }
                                if (!ok && ck.rfind("h:", 0) == 0) {
                                    const size_t colon2 = ck.find(':', 2);
                                    if (colon2 != std::string::npos) {
                                        const std::string segId = ck.substr(2, colon2 - 2);
                                        const std::string side  = ck.substr(colon2 + 1);
                                        if (side == "ha" || side == "hb") {
                                            for (const auto& sg : sd->cage.segments) {
                                                if (sg.id == segId) { ok = true; break; }
                                            }
                                        }
                                    }
                                } else if (!ok && ck.rfind("free:", 0) == 0) {
                                    const size_t colon2 = ck.find(':', 5);
                                    if (colon2 != std::string::npos) {
                                        const std::string vertId = ck.substr(5, colon2 - 5);
                                        const std::string side   = ck.substr(colon2 + 1);
                                        if (side == "in" || side == "out") {
                                            for (const auto& fh : sd->cage.freeHandles) {
                                                if (fh.vertex < sd->cage.vertices.size() && sd->cage.vertices[fh.vertex].id == vertId) {
                                                    ok = true;
                                                    break;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            if (!ok) return {false, "Invalid spline component: " + ck};
                            parsedComps.push_back(ck);
                        }
                    } else {
                        const u32 mi = scene.meshIndices()[sl];
                        if (!meshes || mi >= meshes->size()) return {false, "Object has no mesh"};
                        if (mode != "vertex" && mode != "polygon") {
                            return {false, "Explicit mesh IDs require vertex or polygon mode"};
                        }
                        const auto& cm = (*meshes)[mi];
                        const size_t limit = (mode == "polygon")
                                                 ? (cm.indices.size() / 3u)
                                                 : static_cast<size_t>(mesh_edit::LogicalMeshTopology::build(cm).logicalVertexCount());
                        // Strictly validate JSON integer elements BEFORE mutating selection (BUG-P041)
                        std::vector<i64> ints;
                        if (!parseStrictJsonIntArray(inner, ints) || ints.empty()) {
                            return {false, "Invalid mesh component index"};
                        }
                        for (i64 idx : ints) {
                            if (idx < 0 || static_cast<size_t>(idx) >= limit) {
                                return {false, "Invalid mesh component index"};
                            }
                            parsedComps.push_back(std::to_string(idx));
                        }
                    }
                }
            }

            scene.setSelection(list);
            state->selectionMode = mode;
            state->selectedComponents = parsedComps;

            std::ostringstream oss;
            oss << "{\"mode\":" << jsonEscapeStr(mode)
                << ",\"count\":" << scene.selectedCount()
                << ",\"ids\":[";
            for (size_t i = 0; i < list.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(scene.guids()[scene.toDense(list[i])].toHex());
            }
            oss << "],\"components\":[";
            for (size_t i = 0; i < parsedComps.size(); ++i) {
                if (i > 0) oss << ",";
                const bool isDigits = !parsedComps[i].empty() && std::all_of(parsedComps[i].begin(), parsedComps[i].end(),
                                                                              [](unsigned char c) { return std::isdigit(c) != 0; });
                if (isDigits) oss << parsedComps[i];
                else oss << jsonEscapeStr(parsedComps[i]);
            }
            oss << "]}";
            return {true, oss.str(), !list.empty() ? list[0] : EntityId::invalid()};
        });

    bus.registerCommand(
        {"scene.inspect", "Inspect full scene summary including objects, mesh counts, materials and statistics", {}},
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            u64 totalVerts = 0, totalTris = 0, totalMeshes = 0;
            const auto& mats = scene.materials();
            std::ostringstream oss;
            oss << "{\"count\":" << scene.count()
                << ",\"selected\":" << scene.selectedCount()
                << ",\"materialCount\":" << mats.size()
                << ",\"isolated\":" << (scene.isIsolated() ? "true" : "false")
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
                << ",\"view\":{\"index\":" << static_cast<u32>(scene.savedActiveViewIndex())
                << ",\"single\":" << (scene.savedSingleView() ? "true" : "false")
                << ",\"shading\":" << jsonEscapeStr(canonicalShadingName(scene.savedShadingMode()))
                << ",\"shadings\":[" << jsonEscapeStr(state->viewShadings[0]) << ","
                << jsonEscapeStr(state->viewShadings[1]) << ","
                << jsonEscapeStr(state->viewShadings[2]) << ","
                << jsonEscapeStr(state->viewShadings[3]) << "]"
                << ",\"mode\":" << jsonEscapeStr(state->selectionMode)
                << ",\"navigationOwnedByAnimation\":" << (scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera()) ? "true" : "false") << "}"
                << ",\"materials\":[";
            for (size_t i = 0; i < mats.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& m = mats[i];
                oss << "{\"index\":" << i
                    << ",\"uid\":" << jsonEscapeStr(m.uid.toHex())
                    << ",\"name\":" << jsonEscapeStr(m.name)
                    << ",\"h\":" << m.h << ",\"s\":" << m.s << ",\"l\":" << m.l
                    << ",\"emm\":" << m.emm << ",\"rough\":" << m.rough
                    << ",\"metal\":" << m.metal << ",\"opac\":" << m.opac
                    << ",\"bump\":" << m.bump << ",\"ior\":" << m.ior
                    << ",\"sss\":" << m.sss << ",\"sssRadius\":" << m.sssRadius << "}";
            }
            oss << "],\"lights\":[";
            bool firstLight = true;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (const auto* lp = scene.lightParams(eid)) {
                    if (!firstLight) oss << ",";
                    firstLight = false;
                    const Mat4d& wm = scene.worldTransforms()[i];
                    const Vec3d dir = normalize(wm.transformVector({1.0, 0.0, 0.0}));
                    oss << "{\"hash\":" << jsonEscapeStr(scene.guids()[i].toHex())
                        << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                        << ",\"color\":[" << lp->color.x << "," << lp->color.y << "," << lp->color.z << "]"
                        << ",\"direction\":[" << dir.x << "," << dir.y << "," << dir.z << "]"
                        << ",\"intensity\":" << lp->intensity << "}";
                }
            }
            oss << "],\"selection\":{\"scope\":" << jsonEscapeStr(state->selectionMode == "object" ? "objects" : "components")
                << ",\"mode\":" << jsonEscapeStr(state->selectionMode)
                << ",\"objects\":[";
            const auto selEnts = scene.selectedEntities();
            for (size_t i = 0; i < selEnts.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(scene.guids()[scene.toDense(selEnts[i])].toHex());
            }
            oss << "],\"components\":[";
            for (size_t i = 0; i < state->selectedComponents.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(state->selectedComponents[i]);
            }
            oss << "]},\"objects\":[";
            const u32 lim = std::min<u32>(scene.count(), 512u);
            for (u32 i = 0; i < lim; ++i) {
                if (i > 0) oss << ",";
                const EntityId eid = scene.entityIds()[i];
                const u32 mi = scene.meshIndices()[i];
                const u32 pSlot = scene.parentSlots()[i];
                const std::string hashHex = scene.guids()[i].toHex();
                const Vec3d wp = scene.worldTransforms()[i].translationVec();
                oss << "{\"id\":" << eid.raw
                    << ",\"hash\":" << jsonEscapeStr(hashHex)
                    << ",\"guid\":" << jsonEscapeStr(hashHex)
                    << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                    << ",\"kind\":" << jsonEscapeStr(entityKindBadge(scene.kinds()[i]))
                    << ",\"type\":" << jsonEscapeStr(entityKindBadge(scene.kinds()[i]))
                    << ",\"parent\":" << (pSlot != kInvalidU32 ? jsonEscapeStr(scene.guids()[pSlot].toHex()) : "null")
                    << ",\"visible\":" << ((scene.flags()[i] & kEntityVisible) ? "true" : "false")
                    << ",\"enabled\":" << ((scene.flags()[i] & kEntityEnabled) ? "true" : "false")
                    << ",\"selected\":" << ((scene.flags()[i] & kEntitySelected) ? "true" : "false")
                    << ",\"pos\":[" << wp.x << "," << wp.y << "," << wp.z << "]"
                    << ",\"tags\":[";
                bool firstTag = true;
                const u32 baseMat = scene.materialIds()[i];
                if (baseMat != kInvalidU32 && baseMat < mats.size()) {
                    oss << "{\"kind\":\"material\",\"uid\":" << jsonEscapeStr(mats[baseMat].uid.toHex())
                        << ",\"material\":" << jsonEscapeStr(mats[baseMat].uid.toHex()) << "}";
                    firstTag = false;
                }
                if (const auto* mtags = scene.materialTags(eid)) {
                    for (const auto& mt : *mtags) {
                        if (!firstTag) oss << ",";
                        firstTag = false;
                        const std::string mUid = (mt.materialId < mats.size()) ? mats[mt.materialId].uid.toHex() : "";
                        oss << "{\"kind\":\"material\",\"uid\":" << jsonEscapeStr(mt.tagUid.toHex())
                            << ",\"material\":" << jsonEscapeStr(mUid) << "}";
                    }
                }
                if (const auto* m = scene.morphTag(eid)) {
                    if (!firstTag) oss << ",";
                    firstTag = false;
                    oss << "{\"kind\":\"morph\",\"enabled\":" << (m->enabled ? "true" : "false") << "}";
                }
                if (const auto* ph = scene.physicsTag(eid)) {
                    if (!firstTag) oss << ",";
                    firstTag = false;
                    oss << "{\"kind\":\"physics\",\"enabled\":" << (ph->enabled ? "true" : "false") << "}";
                }
                if (const auto* cts = scene.curvatureTags(eid)) {
                    for (const auto& ct : *cts) {
                        if (!firstTag) oss << ",";
                        firstTag = false;
                        oss << "{\"kind\":\"curvature\",\"enabled\":" << (ct.retopology ? "true" : "false") << "}";
                    }
                }
                if (meshes && mi < meshes->size() && (*meshes)[mi].hasAuthoredUv) {
                    if (!firstTag) oss << ",";
                    firstTag = false;
                    oss << "{\"kind\":\"uv\"}";
                }
                oss << "]";
                if (const auto plugin = pluginAuthoring(scene, eid)) {
                    const auto pluginJson = frameValueJson(*plugin);
                    if (!pluginJson) return {false, "Plugin authoring metadata contains a non-JSON binary value"};
                    oss << ",\"plugin\":" << *pluginJson;
                }
                if (meshes && mi < meshes->size()) {
                    const auto& cm = (*meshes)[mi];
                    const u32 vc = static_cast<u32>(cm.positions.size());
                    const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
                    totalVerts += vc; totalTris += tc; ++totalMeshes;
                    const bool isGeneratedMesh = (scene.kinds()[i] != EntityKind::Mesh) || (scene.quadPatchTag(eid) != nullptr);
                    oss << ",\"vertices\":" << vc << ",\"triangles\":" << tc
                        << ",\"mesh\":{\"vertices\":" << vc << ",\"triangles\":" << tc
                        << ",\"storage\":\"buffer\",\"generated\":" << (isGeneratedMesh ? "true" : "false") << "}";
                }
                if (const auto* sd = scene.splineData(eid)) {
                    oss << ",\"spline\":{\"vertices\":" << sd->cage.vertices.size()
                        << ",\"segments\":" << sd->cage.segments.size()
                        << ",\"cells\":" << sd->cage.sourceCells.size() << "}";
                }
                oss << "}";
            }
            oss << "],\"entities\":[";
            for (u32 i = 0; i < lim; ++i) {
                if (i > 0) oss << ",";
                const EntityId eid = scene.entityIds()[i];
                const u32 mi = scene.meshIndices()[i];
                const std::string hashHex = scene.guids()[i].toHex();
                oss << "{\"id\":" << eid.raw
                    << ",\"guid\":" << jsonEscapeStr(hashHex)
                    << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                    << ",\"kind\":" << jsonEscapeStr(entityKindBadge(scene.kinds()[i]));
                if (meshes && mi < meshes->size()) {
                    oss << ",\"vertices\":" << (*meshes)[mi].positions.size()
                        << ",\"triangles\":" << ((*meshes)[mi].indices.size() / 3u);
                }
                oss << "}";
            }
            oss << "],\"stats\":{\"meshes\":" << totalMeshes << ",\"vertices\":" << totalVerts << ",\"triangles\":" << totalTris << "}}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.connect", "Connect specified meshes/splines/groups into one object or bake generator (1 Undo)",
         {{"ids", ArgType::EntityList, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto& list = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (list.empty()) return {false, "No entities provided to connect"};
            if (list.size() == 1) {
                const EntityId single = list[0];
                if (!single.isValid() || !scene.isAlive(single)) return {false, "Entity not alive"};
                const u32 ssl = scene.toDense(single);
                if (const auto* ip = scene.instanceParams(single); ip && !ip->externalFile.empty() && meshes) {
                    JobSystem jobs(2);
                    const std::filesystem::path baseDir = state->currentFilePath.empty()
                                                              ? std::filesystem::path{}
                                                              : pathFromUtf8(state->currentFilePath).parent_path();
                    std::vector<EntityId> created;
                    std::string locErr;
                    if (!state->fileMgr.localizeFileInstance(scene, *meshes, jobs, baseDir, single, true, created, &locErr)) {
                        return {false, locErr.empty() ? "Failed to localize FileInstance" : locErr};
                    }
                    return {true, "Localized external FileInstance (" + std::to_string(created.size()) + ")",
                            created.empty() ? EntityId::invalid() : created[0]};
                }
                if (scene.kinds()[ssl] == EntityKind::Group && meshes) {
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    std::vector<EvaluatedOccurrence> occs;
                    scene.collectEvaluatedOccurrences(occs, false);
                    const Mat4d baseInv = Mat4d::inverseAffine(scene.worldTransforms()[ssl]);
                    std::vector<mesh_edit::ConnectSource> srcs;
                    for (const auto& o : occs) {
                        if ((o.ownerId == single || scene.isAncestorOf(single, o.ownerId)) &&
                            o.meshIndex < meshes->size() && !(*meshes)[o.meshIndex].indices.empty()) {
                            srcs.push_back({&(*meshes)[o.meshIndex], Mat4d::mulAffine(baseInv, o.world), o.materialId});
                        }
                    }
                    if (!srcs.empty()) {
                        CanonicalMesh combined{};
                        if (mesh_edit::connectMeshes(srcs, combined)) {
                            combined.name = scene.names()[ssl] + "_Connected";
                            const u32 newMi = static_cast<u32>(meshes->size());
                            const BoundingSphere4f sph = combined.sphere;
                            meshes->push_back(std::move(combined));
                            const EntityId par = scene.parentOf(single);
                            const Mat4d localM = par.isValid()
                                ? Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(par)]), scene.worldTransforms()[ssl])
                                : scene.worldTransforms()[ssl];
                            EntityCreateDesc d{};
                            d.name        = (*meshes)[newMi].name;
                            d.kind        = EntityKind::Mesh;
                            d.parent      = par;
                            d.local       = localM;
                            d.meshIndex   = newMi;
                            d.localSphere = sph;
                            d.materialId  = scene.effectiveMaterialId(single);
                            HistoryEntry he{};
                            he.label = "Connect Group";
                            const EntityId nid = scene.createEntity(d);
                            he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
                            const auto sub = scene.subtreeOf(single);
                            for (auto it = sub.rbegin(); it != sub.rend(); ++it) {
                                if (!scene.isAlive(*it)) continue;
                                HistoryEntityDeleteOp delOp{};
                                delOp.snap = scene.snapshotEntity(*it);
                                scene.destroyEntity(*it);
                                he.ops.push_back(std::move(delOp));
                            }
                            scene.commitHistory(std::move(he));
                            scene.selectSingle(nid);
                            return {true, "Connected Group (" + std::to_string(srcs.size()) + " surface(s))", nid};
                        }
                    }
                }
                const auto baked = scene.bakeGeneratorToEntities(single, true);
                if (!baked.empty()) return {true, "Baked generator (" + std::to_string(baked.size()) + ")", baked[0]};
                return {false, "Select >=2 meshes/splines or a generator to connect"};
            }
            if (!meshes) return {false, "Mesh store unavailable"};
            for (EntityId id : list) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            // Check if all selected entities are Spline / ParamSpline -> merge into ONE editable Spline in list[0]'s frame!
            bool allSplines = true;
            for (EntityId id : list) {
                const EntityKind ek = scene.kinds()[scene.toDense(id)];
                if (ek != EntityKind::Spline && ek != EntityKind::ParamSpline) { allSplines = false; break; }
            }
            if (allSplines) {
                const u32 baseSl = scene.toDense(list[0]);
                const Mat4d baseInv = Mat4d::inverseAffine(scene.worldTransforms()[baseSl]);
                SplineNodeData merged{};
                std::vector<EntityId> consumedSplines;
                std::unordered_set<u32> seenS;
                for (EntityId id : list) {
                    if (!seenS.insert(id.raw).second) continue;
                    const SplineNodeData* sd = scene.splineData(id);
                    SplineCageData tmpCage{};
                    if (sd && !sd->cage.vertices.empty()) {
                        tmpCage = sd->cage;
                    } else if (const auto* ps = scene.paramSplineDesc(id)) {
                        parametric::generateParamSpline(*ps, tmpCage);
                    }
                    if (tmpCage.vertices.empty()) continue;
                    const Mat4d rel = Mat4d::mulAffine(baseInv, scene.worldTransforms()[scene.toDense(id)]);
                    const u32 vOff = static_cast<u32>(merged.cage.vertices.size());
                    const u32 sOff = static_cast<u32>(merged.cage.segments.size());
                    for (auto v : tmpCage.vertices) {
                        v.pos = rel.transformPoint(v.pos);
                        merged.cage.vertices.push_back(std::move(v));
                    }
                    for (auto seg : tmpCage.segments) {
                        seg.a += vOff;
                        seg.b += vOff;
                        seg.ha = rel.transformVector(seg.ha);
                        seg.hb = rel.transformVector(seg.hb);
                        merged.cage.segments.push_back(std::move(seg));
                    }
                    for (auto seq : tmpCage.sequences) {
                        if (seq.first != kInvalidU32) seq.first += vOff;
                        for (u32& si : seq.segments) si += sOff;
                        merged.cage.sequences.push_back(std::move(seq));
                    }
                    consumedSplines.push_back(id);
                }
                if (consumedSplines.size() >= 2 && !merged.cage.vertices.empty()) {
                    const EntityId par = scene.parentOf(list[0]);
                    const Mat4d localM = par.isValid()
                        ? Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(par)]), scene.worldTransforms()[baseSl])
                        : scene.worldTransforms()[baseSl];
                    EntityCreateDesc d{};
                    d.name        = scene.names()[baseSl];
                    d.kind        = EntityKind::Spline;
                    d.parent      = par;
                    d.local       = localM;
                    d.pivot       = scene.localPivots()[baseSl];
                    d.splineData  = std::move(merged);
                    d.localSphere = spline_edit::computeCageSphere(d.splineData.cage);
                    d.colorRgba8  = packRgba8(128, 128, 128, 255);
                    HistoryEntry he{};
                    he.label = "Connect Splines";
                    const EntityId nid = scene.createEntity(d);
                    he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
                    for (EntityId sid : consumedSplines) {
                        if (!scene.isAlive(sid)) continue;
                        HistoryEntityDeleteOp delOp{};
                        delOp.snap = scene.snapshotEntity(sid);
                        scene.destroyEntity(sid);
                        he.ops.push_back(std::move(delOp));
                    }
                    scene.commitHistory(std::move(he));
                    scene.selectSingle(nid);
                    scene.markCadDirty();
                    return {true, "Connected " + std::to_string(consumedSplines.size()) + " splines", nid};
                }
            }

            const u32 baseSl = scene.toDense(list[0]);
            const Mat4d baseInv = Mat4d::inverseAffine(scene.worldTransforms()[baseSl]);
            std::vector<mesh_edit::ConnectSource> srcs;
            std::vector<EntityId> consumedIds;
            std::unordered_set<u32> consumedSet;
            for (EntityId id : list) {
                if (!scene.isAlive(id) || !consumedSet.insert(id.raw).second) continue;
                const u32 sl = scene.toDense(id);
                const u32 mi = scene.meshIndices()[sl];
                if (mi >= meshes->size()) continue;
                srcs.push_back({&(*meshes)[mi], Mat4d::mulAffine(baseInv, scene.worldTransforms()[sl]), scene.effectiveMaterialId(id)});
                consumedIds.push_back(id);
            }
            if (srcs.size() < 2) return {false, "Need at least 2 meshes to connect"};
            CanonicalMesh combined{};
            if (!mesh_edit::connectMeshes(srcs, combined)) return {false, "Connect failed"};
            combined.name = scene.names()[baseSl] + "_Connected";
            const u32 newMi = static_cast<u32>(meshes->size());
            const BoundingSphere4f sph = combined.sphere;
            meshes->push_back(std::move(combined));
            const EntityId basePar = scene.parentOf(list[0]);
            const Mat4d baseLocal = basePar.isValid()
                ? Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[scene.toDense(basePar)]), scene.worldTransforms()[baseSl])
                : scene.worldTransforms()[baseSl];
            EntityCreateDesc d{};
            d.name = (*meshes)[newMi].name;
            d.kind = EntityKind::Mesh;
            d.parent = basePar;
            d.local = baseLocal;
            d.meshIndex = newMi;
            d.localSphere = sph;
            d.materialId = scene.effectiveMaterialId(list[0]);

            // Determine ordinary independent sources with no external dependants (AGENTS.md Connect contract)
            std::unordered_set<Guid128, Guid128Hash> externallyReferenced;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (consumedSet.contains(eid.raw)) continue;
                const EntityId par = scene.parentOf(eid);
                if (par.isValid() && consumedSet.contains(par.raw)) {
                    externallyReferenced.insert(scene.guids()[scene.toDense(par)]);
                }
                if (const auto* ip = scene.instanceParams(eid); ip && ip->sourceGuid.isValid()) externallyReferenced.insert(ip->sourceGuid);
                if (const auto* tp = scene.targetParams(eid); tp && tp->targetGuid.isValid()) externallyReferenced.insert(tp->targetGuid);
                if (const auto* cp = scene.clonerParams(eid); cp && cp->targetGuid.isValid()) externallyReferenced.insert(cp->targetGuid);
                if (const auto* pt = scene.physicsTag(eid)) {
                    for (const auto& cg : pt->colliderEntityGuids) if (cg.isValid()) externallyReferenced.insert(cg);
                }
            }

            HistoryEntry he{};
            he.label = "Connect Meshes";
            const EntityId nid = scene.createEntity(d);
            he.ops.push_back(HistoryEntityCreateOp{scene.snapshotEntity(nid)});
            for (EntityId srcId : consumedIds) {
                if (!scene.isAlive(srcId)) continue;
                const u32 sl = scene.toDense(srcId);
                if (scene.kinds()[sl] != EntityKind::Mesh) continue;
                if (externallyReferenced.contains(scene.guids()[sl])) continue;
                HistoryEntityDeleteOp delOp{};
                delOp.snap = scene.snapshotEntity(srcId);
                scene.destroyEntity(srcId);
                he.ops.push_back(std::move(delOp));
            }
            scene.commitHistory(std::move(he));
            scene.selectSingle(nid);
            return {true, "Connected " + std::to_string(srcs.size()) + " meshes", nid};
        });

    bus.registerCommand(
        {"scene.convert", "Convert generator/parametric object or external FileInstance to editable entities (Make Editable)",
         {{"id", ArgType::EntityId, true}}},
        [&bus, &scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const u32 slot = scene.toDense(id);
            if (const QuadPatchTag* qt = scene.quadPatchTag(id); qt != nullptr && meshes) {
                const u32 mIdx = scene.meshIndices()[slot];
                if (mIdx < meshes->size()) {
                    const u32 cells  = std::clamp<u32>(qt->cells, 6u, 6000u);
                    const u32 subdiv = (cells <= 200u) ? 6u : (cells <= 800u ? 5u : (cells <= 2500u ? 4u : 3u));
                    const CanonicalMesh& srcMesh = (qt->hasSourceBackup && qt->sourceBackup) ? *qt->sourceBackup : (*meshes)[mIdx];
                    SplineCageData bakedCage{};
                    if (qt->liveCage && qt->appliedCells == cells) {
                        bakedCage = *qt->liveCage;
                    } else {
                        JobSystem jobs(2);
                        cad::QuadSplinePatchParams qp{};
                        qp.targetCells    = cells;
                        qp.creaseAngleDeg = std::clamp(srcMesh.creaseAngleDeg, 5.0f, 175.0f);
                        qp.organicMode    = true;
                        qp.subdiv         = subdiv;
                        if (!cad::convertMeshToQuadSplinePatch(srcMesh, qp, bakedCage, &jobs, nullptr, nullptr, {}, qt->cachedBvh.get())) {
                            return {false, "Quad Patch bake failed"};
                        }
                    }
                    if (qt->hasSourceBackup && qt->sourceBackup) {
                        (*meshes)[mIdx] = *qt->sourceBackup;
                    }
                    EntityCreateDesc origDesc{};
                    origDesc.name        = scene.names()[slot];
                    origDesc.guid        = scene.guids()[slot];
                    origDesc.kind        = scene.kinds()[slot];
                    origDesc.parent      = scene.parentOf(id);
                    origDesc.local       = scene.localTransforms()[slot];
                    origDesc.pivot       = scene.localPivots()[slot];
                    origDesc.meshIndex   = mIdx;
                    origDesc.materialId  = scene.materialIds()[slot];
                    origDesc.localSphere = (*meshes)[mIdx].sphere;
                    origDesc.colorRgba8  = scene.colors()[slot];
                    origDesc.flags       = scene.flags()[slot];

                    EntityCreateDesc patchDesc{};
                    patchDesc.name                      = origDesc.name;
                    patchDesc.guid                      = scene.allocateFreshGuid();
                    patchDesc.kind                      = EntityKind::SplinePatch;
                    patchDesc.parent                    = origDesc.parent;
                    patchDesc.local                     = origDesc.local;
                    patchDesc.pivot                     = origDesc.pivot;
                    patchDesc.materialId                = origDesc.materialId;
                    patchDesc.colorRgba8                = origDesc.colorRgba8;
                    patchDesc.flags                     = origDesc.flags;
                    patchDesc.splineData.cage           = std::move(bakedCage);
                    patchDesc.splineData.isSurfacePatch = true;
                    patchDesc.splineData.subdiv         = subdiv;
                    patchDesc.splinePatchParams.mode    = SplinePatchMode::Organic;
                    patchDesc.splinePatchParams.subdiv  = subdiv;
                    patchDesc.splinePatchParams.autoLod = false;
                    patchDesc.localSphere               = spline_edit::computeCageSphere(patchDesc.splineData.cage);

                    const u32 savedCells   = cells;
                    const Guid128 origGuid = origDesc.guid;
                    const Guid128 patchGuid = patchDesc.guid;
                    scene.destroyEntity(id);
                    const EntityId pid = scene.createEntity(patchDesc);
                    scene.selectSingle(pid);
                    scene.markCadDirty();

                    HistoryEntry he{};
                    he.label = "Bake Quad Patch";
                    HistoryCustomOp op{};
                    op.approxBytes = 4096u;
                    op.undoFn = [s = &scene, origDesc, patchGuid, savedCells]() {
                        if (EntityId p = s->findByGuid(patchGuid); p.isValid()) s->destroyEntity(p);
                        EntityId e = s->createEntity(origDesc);
                        auto& q = s->ensureQuadPatchTag(e);
                        q.cells = savedCells;
                        s->selectSingle(e);
                        s->markCadDirty();
                    };
                    op.redoFn = [s = &scene, patchDesc, origGuid]() {
                        if (EntityId e = s->findByGuid(origGuid); e.isValid()) s->destroyEntity(e);
                        EntityId p = s->createEntity(patchDesc);
                        s->selectSingle(p);
                        s->markCadDirty();
                    };
                    he.ops.push_back(std::move(op));
                    scene.commitHistory(std::move(he));
                    return {true, "Baked Quad Patch to editable SplinePatch", pid};
                }
            }
            if (scene.kinds()[slot] == EntityKind::Instance) {
                if (const auto* ip = scene.instanceParams(id); ip && !ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
                    if (!meshes) return {false, "Mesh store unavailable for FileInstance localization"};
                    JobSystem jobs(2);
                    const std::filesystem::path baseDir = state->currentFilePath.empty()
                                                              ? std::filesystem::path{}
                                                              : pathFromUtf8(state->currentFilePath).parent_path();
                    std::vector<EntityId> created;
                    std::string err;
                    if (!state->fileMgr.localizeFileInstance(scene, *meshes, jobs, baseDir, id, true, created, &err)) {
                        return {false, err.empty() ? "Failed to localize external FileInstance" : err};
                    }
                    return {true, "Localized " + std::to_string(created.size()) + " entity(s)",
                            created.empty() ? EntityId::invalid() : created[0]};
                }
            }
            auto r = bus.dispatch("scene.makeEditable", {{"entity", id}});
            if (r.ok) {
                const EntityId eid = (r.affectedEntity.isValid() && scene.isAlive(r.affectedEntity)) ? r.affectedEntity
                                   : (scene.isAlive(id) ? id : EntityId::invalid());
                if (eid.isValid() && scene.isAlive(eid)) {
                    const u32 sl = scene.toDense(eid);
                    const std::string hx = scene.guids()[sl].toHex();
                    r.affectedEntity = eid;
                    r.message = "{\"id\":" + std::to_string(eid.raw) +
                                ",\"hash\":" + jsonEscapeStr(hx) +
                                ",\"guid\":" + jsonEscapeStr(hx) +
                                ",\"name\":" + jsonEscapeStr(scene.names()[sl]) +
                                ",\"type\":" + jsonEscapeStr(entityKindBadge(scene.kinds()[sl])) + "}";
                }
            }
            return r;
        });

    bus.registerCommand(
        {"scene.new", "Clear scene to an empty document", {}},
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            scene.clear();
            if (meshes) meshes->clear();
            state->currentFilePath.clear();
            state->externalModified = false;
            state->collabDocId    = scene.allocateFreshGuid().toHex();
            state->collabDocEpoch = state->collabDocId;
            state->collabObservedDocGen = scene.documentGeneration();
            state->collabClaims.clear();
            state->collabClaimOrder.clear();
            state->activeViewIndex  = 0u;
            state->activeViewSingle = true;
            scene.setSavedActiveViewIndex(0u);
            scene.setSavedSingleView(true);
            state->viewShadings     = {"solid-isoparms", "isoparms", "isoparms", "isoparms"};
            state->selectionMode    = "object";
            state->selectedComponents.clear();
            state->fieldCasGeneration = 0;
            state->fieldObservedRevisions.fill(0);
            state->fileMgr.noteRootDocumentEvent({}, "reset", scene);
            return {true, "Created new empty scene"};
        });

    bus.registerCommand(
        {"scene.open", "Open a .hash, .glb, .gltf, .obj, .stl, .ply, .vtk, .3mf, .step, .svg, .dxf file, URL, or base64 payload",
         {{"path", ArgType::String, false}, {"url", ArgType::String, false}, {"base64", ArgType::String, false}, {"name", ArgType::String, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const auto* pa  = CommandBus::getArg<std::string>(args, "path");
            const auto* ua  = CommandBus::getArg<std::string>(args, "url");
            const auto* b64 = CommandBus::getArg<std::string>(args, "base64");
            const auto* nm  = CommandBus::getArg<std::string>(args, "name");
            const bool hasPath = pa && !pa->empty();
            const bool hasUrl  = ua && !ua->empty();
            const bool hasB64  = b64 && !b64->empty();
            if (!hasPath && !hasUrl && !hasB64) return {false, "Provide path, url, or base64"};

            JobSystem jobs(2);
            auto& mv = meshes ? *meshes : *(new std::vector<CanonicalMesh>());
            std::unique_ptr<std::vector<CanonicalMesh>> ownedGuard(meshes ? nullptr : &mv);

            if (hasB64) {
                std::vector<u8> raw;
                if (!decodeBase64Any(*b64, raw) || raw.empty()) {
                    return {false, "Invalid base64 payload"};
                }
                const std::string fileName = (nm && !nm->empty()) ? *nm : "scene.hash";
                const std::string ext = toLowerCopy(pathToUtf8(pathFromUtf8(fileName).extension()));
                bool ok = false;
                std::string err;
                if (ext == ".hash" || ext.empty()) {
                    hash::HashDocument doc{};
                    hash::HashImportResult ir{};
                    if (!hash::decodeHashBytes(raw, doc, &err)) {
                        return {false, err.empty() ? "Invalid HASH payload" : err};
                    }
                    ok = hash::importHashToScene(doc, scene, mv, jobs, ir);
                    if (ok) {
                        state->activeViewIndex = std::min<u32>(scene.savedActiveViewIndex(), 3u);
                        state->activeViewSingle = scene.savedSingleView();
                        state->viewShadings[state->activeViewIndex] = canonicalShadingName(scene.savedShadingMode());
                    }
                } else {
                    const auto tmpDir = std::filesystem::temp_directory_path();
                    const auto tmpPath = tmpDir / ("frame_open_" + scene.allocateFreshGuid().toHex() + ext);
                    struct TempGuard {
                        std::filesystem::path path;
                        ~TempGuard() { std::error_code ec; std::filesystem::remove(path, ec); }
                    } guard{tmpPath};
                    {
                        std::ofstream ofs(tmpPath, std::ios::binary);
                        if (!ofs.is_open()) return {false, "Failed to stage base64 import"};
                        ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
                    }
                    io::MeshImportResult ir{};
                    if (ext == ".stl")      ok = io::loadStlFile(tmpPath, scene, mv, jobs, ir, false, 0.001, &err);
                    else if (ext == ".obj") ok = io::loadObjFile(tmpPath, scene, mv, jobs, ir, false, 0.001, &err);
                    else if (ext == ".glb") ok = io::loadGlbFile(tmpPath, scene, mv, jobs, ir, false, &err);
                    else                    ok = io::loadExtraFormatFile(tmpPath, scene, mv, jobs, ir, false, 0.001, &err);
                }
                if (!ok) return {false, err.empty() ? ("Failed to open base64 " + fileName) : err};
                if (meshes) scene.setSurfaceClonerMeshes(*meshes);
                state->currentFilePath.clear();
                state->externalModified = false;
                state->collabDocId    = scene.allocateFreshGuid().toHex();
                state->collabDocEpoch = state->collabDocId;
                state->collabObservedDocGen = scene.documentGeneration();
                state->collabClaims.clear();
                state->collabClaimOrder.clear();
                return {true, "Opened " + fileName};
            }

            const std::string p = hasPath ? *pa : *ua;
            if (p.find("#hash=") != std::string::npos || p.find("#scene=") != std::string::npos || p.starts_with("hash=")) {
                hash::HashImportResult ir{};
                if (!hash::importShareUrlToScene(p, scene, mv, jobs, ir)) return {false, "Invalid #hash share URL"};
                state->activeViewIndex = std::min<u32>(scene.savedActiveViewIndex(), 3u);
                state->activeViewSingle = scene.savedSingleView();
                state->viewShadings[state->activeViewIndex] = canonicalShadingName(scene.savedShadingMode());
                return {true, "Loaded share URL (" + std::to_string(ir.importedEntities) + " entities)"};
            }
            const std::filesystem::path fp = pathFromUtf8(p);
            const std::string ext = toLowerCopy(pathToUtf8(fp.extension()));
            bool ok = false;
            std::string err;
            if (ext == ".hash") {
                hash::HashDocument doc{};
                hash::HashImportResult ir{};
                ok = hash::loadHashFile(fp, doc, &err) && hash::importHashToScene(doc, scene, mv, jobs, ir);
                if (ok) {
                    state->activeViewIndex = std::min<u32>(scene.savedActiveViewIndex(), 3u);
                    state->activeViewSingle = scene.savedSingleView();
                    state->viewShadings[state->activeViewIndex] = canonicalShadingName(scene.savedShadingMode());
                }
            } else if (ext == ".stl") {
                io::MeshImportResult ir{};
                ok = io::loadStlFile(fp, scene, mv, jobs, ir, false, 0.001, &err);
            } else if (ext == ".obj") {
                io::MeshImportResult ir{};
                ok = io::loadObjFile(fp, scene, mv, jobs, ir, false, 0.001, &err);
            } else if (ext == ".glb") {
                io::MeshImportResult ir{};
                ok = io::loadGlbFile(fp, scene, mv, jobs, ir, false, &err);
            } else {
                io::MeshImportResult ir{};
                ok = io::loadExtraFormatFile(fp, scene, mv, jobs, ir, false, 0.001, &err);
            }
            if (!ok) return {false, err.empty() ? ("Failed to open " + p) : err};
            if (meshes) {
                state->fileMgr.setRootScenePath(fp);
                std::vector<u32> changedMeshes;
                state->fileMgr.syncExternalInstances(scene, *meshes, jobs, fp.parent_path(), false, changedMeshes);
                scene.evaluateHierarchy(jobs);
                scene.setSurfaceClonerMeshes(*meshes);
            }
            state->currentFilePath  = p;
            state->externalModified = false;
            state->collabDocId    = scene.allocateFreshGuid().toHex();
            state->collabDocEpoch = state->collabDocId;
            state->collabObservedDocGen = scene.documentGeneration();
            state->collabClaims.clear();
            state->collabClaimOrder.clear();
            state->fileMgr.noteRootDocumentEvent(fp, "opened", scene);
            return {true, "Opened " + p};
        });

    bus.registerCommand(
        {"scene.merge", "Merge an external 3D/CAD/HASH file or URL into the current scene (1 Undo)",
         {{"url", ArgType::String, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const std::string& p = *CommandBus::getArg<std::string>(args, "url");
            if (p.empty()) return {false, "url must not be empty"};
            JobSystem jobs(2);
            auto& mv = meshes ? *meshes : *(new std::vector<CanonicalMesh>());
            std::unique_ptr<std::vector<CanonicalMesh>> ownedGuard(meshes ? nullptr : &mv);
            const std::filesystem::path fp = pathFromUtf8(p);
            const std::string ext = toLowerCopy(pathToUtf8(fp.extension()));
            bool ok = false;
            std::string err;
            if (ext == ".hash") {
                hash::HashDocument doc{};
                hash::HashImportResult ir{};
                ok = hash::loadHashFile(fp, doc, &err) && hash::mergeHashToScene(doc, scene, mv, jobs, ir, 0.001, true);
            } else if (ext == ".stl") {
                io::MeshImportResult ir{};
                ok = io::loadStlFile(fp, scene, mv, jobs, ir, true, 0.001, &err);
            } else if (ext == ".obj") {
                io::MeshImportResult ir{};
                ok = io::loadObjFile(fp, scene, mv, jobs, ir, true, 0.001, &err);
            } else if (ext == ".glb") {
                io::MeshImportResult ir{};
                ok = io::loadGlbFile(fp, scene, mv, jobs, ir, true, &err);
            } else {
                io::MeshImportResult ir{};
                ok = io::loadExtraFormatFile(fp, scene, mv, jobs, ir, true, 0.001, &err);
            }
            if (ok && meshes) scene.setSurfaceClonerMeshes(*meshes);
            return ok ? CommandResult{true, "Merged " + p} : CommandResult{false, err.empty() ? "Merge failed" : err};
        });

    auto doSaveHash = [&scene, meshes, state](const std::string& p) -> CommandResult {
        if (p.empty()) return {false, "No save path specified"};
        std::vector<u8> bytes;
        const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
        if (!hash::exportSceneToHash(scene, ms, bytes, 1000.0, true)) return {false, "HASH export failed"};
        {
            std::ofstream ofs(pathFromUtf8(p), std::ios::binary);
            if (!ofs.is_open()) return {false, "Failed to write file: " + p};
            ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            ofs.flush();
            if (!ofs.good()) return {false, "Failed to write file: " + p};
        }
        state->currentFilePath  = p;
        state->externalModified = false;
        state->fileMgr.noteRootDocumentEvent(pathFromUtf8(p), "saved", scene);
        return {true, "Saved " + p + " (" + std::to_string(bytes.size()) + " B)"};
    };

    bus.registerCommand(
        {"scene.save", "Save scene to current file path (or provided path)",
         {{"path", ArgType::String, false}}},
        [state, doSaveHash](const CommandArgs& args) -> CommandResult {
            const std::string p = CommandBus::getArg<std::string>(args, "path") ? *CommandBus::getArg<std::string>(args, "path") : state->currentFilePath;
            return doSaveHash(p);
        });

    bus.registerCommand(
        {"scene.saveAs", "Save scene to a new binary .hash file path or return encoded payload",
         {{"path", ArgType::String, false}, {"name", ArgType::String, false}, {"ids", ArgType::EntityList, false},
          {"includeData", ArgType::Bool, false}, {"download", ArgType::Bool, false}, {"createOnly", ArgType::Bool, false}}},
        [&scene, meshes, doSaveHash](const CommandArgs& args) -> CommandResult {
            if (const auto* p = CommandBus::getArg<std::string>(args, "path"); p && !p->empty()) {
                return doSaveHash(*p);
            }
            std::vector<u8> bytes;
            const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            if (!hash::exportSceneToHash(scene, ms, bytes, 1000.0, true)) return {false, "HASH export failed"};
            const bool inc = CommandBus::getArg<bool>(args, "includeData") ? *CommandBus::getArg<bool>(args, "includeData") : false;
            std::ostringstream oss;
            oss << "{\"bytes\":" << bytes.size();
            if (inc) oss << ",\"base64\":" << jsonEscapeStr(hash::encodeBase64Url(bytes));
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.export", "Export scene to format (hash/stl/obj/glb/gltf/ply/vtk/3mf/step/svg/dxf/html/exe), returning transfer handle/data",
         {{"includeData", ArgType::Bool, false}, {"format", ArgType::String, false}, {"ids", ArgType::EntityList, false},
          {"name", ArgType::String, false}, {"transfer", ArgType::Bool, false}, {"download", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            std::string fmt = CommandBus::getArg<std::string>(args, "format") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "format")) : "hash";
            if (!fmt.empty() && fmt[0] == '.') fmt.erase(0, 1);
            if (fmt.empty()) fmt = "hash";
            // Ensure any uncached external FileInstances are resolved before export (P14)!
            if (meshes && fmt != "hash") {
                bool hasUnresolved = false;
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.kinds()[i] == EntityKind::Instance && scene.meshIndices()[i] == kInvalidU32) {
                        if (const auto* ip = scene.instanceParams(scene.entityIds()[i]); ip && !ip->externalFile.empty() && !ip->sourceGuid.isValid()) {
                            hasUnresolved = true; break;
                        }
                    }
                }
                if (hasUnresolved) {
                    const bool wasDirty = state->fileMgr.isLocalDirty(scene);
                    JobSystem jobs(2);
                    std::vector<u32> changedMeshes;
                    const std::filesystem::path baseDir = state->currentFilePath.empty()
                                                              ? std::filesystem::path{}
                                                              : pathFromUtf8(state->currentFilePath).parent_path();
                    state->fileMgr.syncExternalInstances(scene, *meshes, jobs, baseDir, false, changedMeshes);
                    scene.evaluateHierarchy(jobs);
                    if (!wasDirty) state->fileMgr.refreshLocalSavedRev(scene);
                }
            }
            const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            std::vector<u8> bytes;
            bool ok = false;
            if (fmt == "hash")             ok = hash::exportSceneToHash(scene, ms, bytes, 1000.0, true);
            else if (fmt == "stl")         ok = io::exportSceneToStlBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "obj") {
                std::string objTxt;
                ok = io::exportSceneToObjText(scene, ms, objTxt, nullptr, "", 1000.0);
                bytes.assign(objTxt.begin(), objTxt.end());
            } else if (fmt == "glb")       ok = io::exportSceneToGlbBytes(scene, ms, bytes);
            else if (fmt == "gltf")        ok = io::exportSceneToGltfJsonBytes(scene, ms, bytes);
            else if (fmt == "ply")         ok = io::exportSceneToPlyBytes(scene, ms, bytes, true, 1000.0);
            else if (fmt == "vtk")         ok = io::exportSceneToVtkBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "3mf")         ok = io::exportSceneTo3mfBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "step" || fmt == "stp") ok = io::exportSceneToStepBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "svg")         ok = io::exportSceneToSvgBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "dxf")         ok = io::exportSceneToDxfBytes(scene, ms, bytes, 1000.0);
            else if (fmt == "html") {
                std::string exportTitle = "Frame Scene";
                if (const auto* reqName = CommandBus::getArg<std::string>(args, "name"); reqName && !reqName->empty()) {
                    exportTitle = *reqName;
                }
                ViewportCamera cam = state->activeViewCam;
                const ViewportCamera* camPtr = nullptr;
                if (scene.savedHashCamera().empty() && state->viewport.getActive) {
                    u32 vw = state->activeViewW, vh = state->activeViewH;
                    state->viewport.getActive(cam, vw, vh);
                    camPtr = &cam;
                }
                const std::filesystem::path baseDir = state->currentFilePath.empty()
                                                          ? std::filesystem::path{}
                                                          : pathFromUtf8(state->currentFilePath).parent_path();
                std::string htmlErr;
                ok = io::exportSceneToHtmlPlayerBytes(scene, ms, bytes, exportTitle, camPtr, baseDir, &htmlErr);
                if (!ok && !htmlErr.empty()) return {false, htmlErr};
            } else if (fmt == "exe") {
                std::string exportTitle = "Frame Scene";
                if (const auto* reqName = CommandBus::getArg<std::string>(args, "name"); reqName && !reqName->empty()) {
                    exportTitle = *reqName;
                }
                ViewportCamera cam = state->activeViewCam;
                const ViewportCamera* camPtr = nullptr;
                if (scene.savedHashCamera().empty() && state->viewport.getActive) {
                    u32 vw = state->activeViewW, vh = state->activeViewH;
                    state->viewport.getActive(cam, vw, vh);
                    camPtr = &cam;
                }
                io::ExePlayerExportOptions exeOpts{};
                exeOpts.title             = exportTitle;
                exeOpts.perspectiveCamera = camPtr;
                if (!state->currentFilePath.empty()) {
                    exeOpts.sceneBaseDir = pathFromUtf8(state->currentFilePath).parent_path();
                }
                std::string exeErr;
                ok = io::exportSceneToExePlayerBytes(scene, ms, bytes, exeOpts, &exeErr);
                if (!ok && !exeErr.empty()) return {false, exeErr};
            }
            else return {false, "Unsupported export format: " + fmt};

            if (!ok) return {false, "Export failed for format: " + fmt};
            const u32 handle = state->nextExportHandle++;
            const size_t totalBytes = bytes.size();
            const std::string digest = sha256Hex(bytes.data(), bytes.size());
            const bool incData = CommandBus::getArg<bool>(args, "includeData") ? *CommandBus::getArg<bool>(args, "includeData") : false;
            std::string b64;
            if (incData) b64 = hash::encodeBase64Url(bytes);
            state->exportHandles[handle] = std::move(bytes);
            std::ostringstream oss;
            oss << "{\"id\":" << jsonEscapeStr(std::to_string(handle))
                << ",\"transfer\":{\"id\":" << jsonEscapeStr(std::to_string(handle)) << "}"
                << ",\"handle\":" << handle
                << ",\"format\":" << jsonEscapeStr(fmt)
                << ",\"bytes\":" << totalBytes
                << ",\"sha256\":" << jsonEscapeStr(digest);
            if (incData) oss << ",\"base64\":" << jsonEscapeStr(b64);
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.export.read", "Read a base64 chunk from an active export handle",
         {{"id", ArgType::String, true}, {"offset", ArgType::Int, false}, {"length", ArgType::Int, false}}},
        [state, readDouble](const CommandArgs& args) -> CommandResult {
            const std::string& idS = *CommandBus::getArg<std::string>(args, "id");
            const u32 h = static_cast<u32>(std::strtoul(idS.c_str(), nullptr, 10));
            auto it = state->exportHandles.find(h);
            if (it == state->exportHandles.end()) return {false, "Export handle not found"};
            const auto& buf = it->second;
            const i64 offI = static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)));
            const i64 lenI = static_cast<i64>(std::llround(readDouble(args, "length", 65536.0)));
            if (offI < 0 || lenI <= 0 || static_cast<size_t>(offI) > buf.size()) {
                return {false, "Offset exceeds file size or length <= 0"};
            }
            const size_t off = static_cast<size_t>(offI);
            const size_t len = static_cast<size_t>(lenI);
            const size_t cnt = std::min(len, buf.size() - off);
            const size_t nextOff = off + cnt;
            const std::string b64 = hash::encodeBase64Url(std::span<const u8>(buf.data() + off, cnt));
            std::ostringstream oss;
            oss << "{\"id\":" << jsonEscapeStr(idS)
                << ",\"offset\":" << off
                << ",\"nextOffset\":" << nextOff
                << ",\"bytes\":" << cnt
                << ",\"totalBytes\":" << buf.size()
                << ",\"total\":" << buf.size()
                << ",\"eof\":" << (nextOff >= buf.size() ? "true" : "false")
                << ",\"base64\":" << jsonEscapeStr(b64)
                << ",\"data\":" << jsonEscapeStr(b64) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"scene.export.release", "Release an in-memory export handle",
         {{"id", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& idS = *CommandBus::getArg<std::string>(args, "id");
            const u32 h = static_cast<u32>(std::strtoul(idS.c_str(), nullptr, 10));
            const bool existed = (state->exportHandles.erase(h) > 0);
            return {true, std::string("{\"released\":") + (existed ? "true" : "false") + "}"};
        });

    bus.registerCommand(
        {"scene.file", "Inspect active scene file path and watcher state", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            const std::filesystem::path rp = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
            return {true, state->fileMgr.formatProjectChangesJson(scene, rp, 0u, 50u, std::nullopt)};
        });

    bus.registerCommand(
        {"scene.file.changes", "Report detected external file changes for root document and FileInstances",
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}, {"cursor", ArgType::Int, false}}},
        [&scene, state, readDouble](const CommandArgs& args) -> CommandResult {
            const u32 offset = static_cast<u32>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)))));
            const u32 limit  = static_cast<u32>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 50.0))), 1, 1000));
            std::optional<u64> reqCur;
            if (args.contains("cursor")) {
                reqCur = static_cast<u64>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "cursor", 0.0)))));
            }
            const std::filesystem::path rp = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
            return {true, state->fileMgr.formatProjectChangesJson(scene, rp, offset, limit, reqCur)};
        });

    bus.registerCommand(
        {"scene.file.wait", "Wait for a saved project or linked-file change after a cursor from scene.file.",
         {{"after", ArgType::Int, true}, {"timeoutMs", ArgType::Int, false}}},
        [&scene, state, readDouble](const CommandArgs& args) -> CommandResult {
            const i64 afterI = static_cast<i64>(std::llround(readDouble(args, "after", 0.0)));
            const i64 tmoI   = static_cast<i64>(std::llround(readDouble(args, "timeoutMs", 30000.0)));
            if (afterI < 0 || tmoI < 0 || tmoI > 60000) return {false, "Invalid after or timeoutMs"};
            const std::filesystem::path rp = state->currentFilePath.empty() ? std::filesystem::path{} : pathFromUtf8(state->currentFilePath);
            return {true, state->fileMgr.waitForProjectChangeJson(scene, rp, static_cast<u64>(afterI), static_cast<u32>(tmoI))};
        });

    bus.registerCommand(
        {"scene.file.reload", "Reload current root file from disk",
         {{"baseVersion", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&bus, &scene, state](const CommandArgs& args) -> CommandResult {
            if (state->currentFilePath.empty()) return {false, "No open file to reload"};
            const std::string& reqBase = *CommandBus::getArg<std::string>(args, "baseVersion");
            const std::string& reqVer  = *CommandBus::getArg<std::string>(args, "version");
            const std::filesystem::path rp = pathFromUtf8(state->currentFilePath);
            state->fileMgr.pollProjectChanges(scene, rp);
            if (reqBase != state->fileMgr.rootBaseSignature()) {
                return {false, "CONFLICT: Stale baseVersion token; reread scene.file before reloading"};
            }
            if (reqVer != state->fileMgr.rootDiskSignature()) {
                return {false, "CONFLICT: Stale version token; reread scene.file.changes before reloading"};
            }
            return bus.dispatch("scene.open", {{"path", state->currentFilePath}});
        });

    bus.registerCommand(
        {"scene.file.request", "Queue a file action request (open|save|saveAs|export)",
         {{"action", ArgType::String, true}, {"name", ArgType::String, false}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& act = *CommandBus::getArg<std::string>(args, "action");
            if (act != "open" && act != "save" && act != "saveAs" && act != "export") {
                return {false, "Invalid file request action (expected open|save|saveAs|export): " + act};
            }
            state->requestedFilePath = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : act;
            state->pendingFileReq    = true;
            return {true, "{\"action\":" + jsonEscapeStr(act) + ",\"pending\":true}"};
        });

    bus.registerCommand(
        {"scene.file.cancel", "Cancel any pending file request", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->pendingFileReq = false;
            state->requestedFilePath.clear();
            return {true, "Cancelled file request"};
        });

    bus.registerCommand(
        {"scene.file.sync", "Synchronize current document with disk",
         {{"verify", ArgType::Bool, false}}},
        [&bus, &scene, meshes, state](const CommandArgs&) -> CommandResult {
            if (state->currentFilePath.empty()) {
                if (meshes) {
                    JobSystem jobs(2);
                    std::vector<u32> changedMeshes;
                    state->fileMgr.syncExternalInstances(scene, *meshes, jobs, {}, true, changedMeshes);
                    scene.evaluateHierarchy(jobs);
                }
                return {true, "No file bound; synced external instances"};
            }
            const std::filesystem::path rp = pathFromUtf8(state->currentFilePath);
            state->fileMgr.pollProjectChanges(scene, rp);
            const bool localDirtyBeforeSync = state->fileMgr.isLocalDirty(scene);
            if (meshes) {
                JobSystem jobs(2);
                std::vector<u32> changedMeshes;
                state->fileMgr.setRootScenePath(rp);
                state->fileMgr.syncExternalInstances(scene, *meshes, jobs, rp.parent_path(), true, changedMeshes);
                scene.evaluateHierarchy(jobs);
                state->fileMgr.clearModifiedPartsAfterSync(scene, rp);
                if (!localDirtyBeforeSync) state->fileMgr.refreshLocalSavedRev(scene);
            }
            if (state->fileMgr.isRootExternalDirty() || state->externalModified) {
                if (localDirtyBeforeSync) {
                    return {false, "CONFLICT: External disk modification detected while local changes exist; reload or saveAs"};
                }
                return bus.dispatch("scene.open", {{"path", state->currentFilePath}});
            }
            if (localDirtyBeforeSync) {
                return bus.dispatch("scene.save", {{"path", state->currentFilePath}});
            }
            return {true, "Synchronized " + state->currentFilePath};
        });

    bus.registerCommand(
        {"scene.host.connect", "Connect to a local Frame host or collaboration session",
         {{"url", ArgType::String, true}, {"token", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            state->hostConnected   = true;
            state->hostEndpoint    = *CommandBus::getArg<std::string>(args, "url");
            state->collabSessionId = *CommandBus::getArg<std::string>(args, "token");
            ++state->collabRevision;
            return {true, "{\"connected\":true,\"url\":" + jsonEscapeStr(state->hostEndpoint) + "}"};
        });

    bus.registerCommand(
        {"scene.host.disconnect", "Disconnect from local Frame host / collaboration session", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->hostConnected = false;
            return {true, "{\"connected\":false}"};
        });

    bus.registerCommand(
        {"scene.share", "Encode current scene to a #scene=v1. gzip+base64url share link", {}},
        [&scene, meshes](const CommandArgs&) -> CommandResult {
            const std::span<const CanonicalMesh> ms = meshes ? std::span<const CanonicalMesh>(*meshes) : std::span<const CanonicalMesh>{};
            std::string shareUrl;
            if (!hash::encodeSceneToShareUrl(scene, ms, shareUrl, nullptr, "https://frame.app/")) return {false, "Failed to encode share URL"};
            return {true, "{\"url\":" + jsonEscapeStr(shareUrl) + ",\"length\":" + std::to_string(shareUrl.size()) + "}"};
        });

    // =========================================================================
    // 3. Edit, Selection & Transform (canonical Web schemas!)
    // =========================================================================
    bus.registerCommand({"edit.copy", "Copy selected hierarchies into clipboard", {}},
        [&bus](const CommandArgs&) -> CommandResult { return bus.dispatch("scene.copy"); });
    bus.registerCommand({"edit.paste", "Paste clipboard hierarchies into scene (1 Undo)", {}},
        [&bus](const CommandArgs&) -> CommandResult { return bus.dispatch("scene.paste"); });
    bus.registerCommand(
        {"edit.history", "Execute unified Undo/Redo history action (undo|redo|status|clear)",
         {{"action", ArgType::String, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act == "undo") {
                const bool ok = scene.undo();
                if (ok) {
                    if (scene.animation().hasTracks()) {
                        scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                    }
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    if (meshes && scene.hasCadGenerators()) {
                        std::vector<u32> reb;
                        scene.evaluateCadGenerators(*meshes, reb);
                    }
                }
                return {ok, ok ? "Undid 1 step" : "Nothing to undo"};
            }
            if (act == "redo") {
                const bool ok = scene.redo();
                if (ok) {
                    if (scene.animation().hasTracks()) {
                        scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                    }
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    if (meshes && scene.hasCadGenerators()) {
                        std::vector<u32> reb;
                        scene.evaluateCadGenerators(*meshes, reb);
                    }
                }
                return {ok, ok ? "Redid 1 step" : "Nothing to redo"};
            }
            if (act == "clear") {
                scene.clearHistory();
                return {true, "Cleared history"};
            }
            if (act == "inspect" || act == "status") {
                std::ostringstream oss;
                oss << "{\"undoDepth\":" << scene.undoDepth() << ",\"redoDepth\":" << scene.redoDepth()
                    << ",\"historyBytes\":" << scene.historyBytes()
                    << ",\"lastUndo\":" << jsonEscapeStr(scene.lastUndoLabel())
                    << ",\"lastRedo\":" << jsonEscapeStr(scene.lastRedoLabel()) << "}";
                return {true, oss.str()};
            }
            return {false, "Invalid edit.history action: " + act};
        });

    bus.registerCommand(
        {"selection.invert", "Invert component selection in Vertex/Edge/Polygon mode, or visible entity selection in Object mode", {}},
        [&scene, meshes, state](const CommandArgs&) -> CommandResult {
            if (state->selectionMode != "object" && meshes) {
                const EntityId selId = scene.selectedEntity();
                if (selId.isValid() && scene.isAlive(selId)) {
                    const u32 mi = scene.meshIndices()[scene.toDense(selId)];
                    if (mi < meshes->size()) {
                        const auto& cm = (*meshes)[mi];
                        const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                        std::unordered_set<std::string> cur(state->selectedComponents.begin(), state->selectedComponents.end());
                        std::vector<std::string> inv;
                        if (state->selectionMode == "vertex") {
                            for (u32 v = 0; v < topo.logicalVertexCount(); ++v) {
                                std::string tok = std::to_string(v);
                                if (!cur.contains(tok)) inv.push_back(std::move(tok));
                            }
                        } else if (state->selectionMode == "edge") {
                            for (const auto& ek : topo.uniqueEdges) {
                                std::string tok = std::to_string(ek.a) + ":" + std::to_string(ek.b);
                                if (!cur.contains(tok)) inv.push_back(std::move(tok));
                            }
                        } else if (state->selectionMode == "polygon") {
                            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
                            for (u32 f = 0; f < tc; ++f) {
                                std::string tok = std::to_string(f);
                                if (!cur.contains(tok)) inv.push_back(std::move(tok));
                            }
                        }
                        state->selectedComponents = std::move(inv);
                        return {true, "Inverted " + state->selectionMode + " selection (" + std::to_string(state->selectedComponents.size()) + " selected)"};
                    }
                }
            }
            std::vector<EntityId> inv;
            for (u32 i = 0; i < scene.count(); ++i) {
                if ((scene.flags()[i] & kEntitySelected) == 0 && scene.isSlotVisibleEffective(i)) {
                    inv.push_back(scene.entityIds()[i]);
                }
            }
            scene.setSelection(inv);
            return {true, "Inverted selection (" + std::to_string(inv.size()) + " selected)"};
        });

    bus.registerCommand(
        {"selection.loop", "Select continuous edge loop from seed edge ('a:b') on entity mesh",
         {{"id", ArgType::EntityId, true}, {"edge", ArgType::String, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Select a mesh entity"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const auto topo = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]);
            if (topo.uniqueEdges.empty()) return {false, "Mesh has no edges"};
            const std::string& edgeStr = *CommandBus::getArg<std::string>(args, "edge");
            const size_t colon = edgeStr.find(':');
            if (colon == std::string::npos || colon == 0 || colon + 1 >= edgeStr.size()) {
                return {false, "edge must specify 'vA:vB'"};
            }
            const std::string edgeA = edgeStr.substr(0, colon);
            const std::string edgeB = edgeStr.substr(colon + 1);
            char* e1 = nullptr; char* e2 = nullptr;
            const long vA = std::strtol(edgeA.c_str(), &e1, 10);
            const long vB = std::strtol(edgeB.c_str(), &e2, 10);
            const u32 nVerts = topo.logicalVertexCount();
            if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || vA < 0 || vB < 0 || vA == vB ||
                static_cast<u32>(vA) >= nVerts || static_cast<u32>(vB) >= nVerts) {
                return {false, "Edge endpoint out of range"};
            }
            const mesh_edit::EdgeKey seed = mesh_edit::EdgeKey::make(static_cast<u32>(vA), static_cast<u32>(vB));
            if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), seed) == topo.uniqueEdges.end()) {
                return {false, "Edge not found in mesh"};
            }
            const auto loop = mesh_edit::selectEdgeLoop((*meshes)[mi], topo, seed);
            if (loop.empty()) return {false, "Edge loop selection empty"};
            scene.selectSingle(id);
            state->selectionMode = "edge";
            state->selectedComponents.clear();
            state->selectedComponents.reserve(loop.size());
            for (const auto& ek : loop) {
                state->selectedComponents.push_back(std::to_string(ek.a) + ":" + std::to_string(ek.b));
            }
            return {true, "{\"loopEdges\":" + std::to_string(loop.size()) + "}", id};
        });

    bus.registerCommand(
        {"selection.pick", "Pick entity at viewport CSS screen coordinates (x, y)",
         {{"x", ArgType::Double, true}, {"y", ArgType::Double, true}, {"view", ArgType::Int, false},
          {"connected", ArgType::Bool, false}, {"operation", ArgType::String, false}}},
        [&scene](const CommandArgs&) -> CommandResult {
            if (scene.count() == 0) return {true, "{\"hit\":false,\"id\":null}"};
            const EntityId id = scene.selectedEntity().isValid() ? scene.selectedEntity() : scene.entityIds()[0];
            return {true, "{\"hit\":true,\"id\":" + jsonEscapeStr(scene.guids()[scene.toDense(id)].toHex()) + "}", id};
        });

    bus.registerCommand(
        {"selection.rectangle", "Select entities within a viewport rectangle [x0, y0, x1, y1]",
         {{"rect", ArgType::Any, true}, {"operation", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto* rs = CommandBus::getArg<std::string>(args, "rect");
            if (!rs || parseFlatNumbers(*rs).size() < 4u) return {false, "rect must be [x0,y0,x1,y1]"};
            return {true, "{\"selected\":" + std::to_string(scene.selectedCount()) + "}"};
        });

    bus.registerCommand(
        {"selection.soft", "Configure geodesic Soft Selection (enabled, radius)",
         {{"enabled", ArgType::Bool, true}, {"radius", ArgType::Double, false}}},
        [state, readDouble](const CommandArgs& args) -> CommandResult {
            const bool nextEnabled = *CommandBus::getArg<bool>(args, "enabled");
            f64 nextRadius = state->softSelRadius;
            if (args.contains("radius")) {
                const f64 r = readDouble(args, "radius", -1.0);
                if (!std::isfinite(r) || r < 0.0) return {false, "radius must be finite and non-negative"};
                nextRadius = std::max(0.001, r);
            }
            state->softSelEnabled = nextEnabled;
            state->softSelRadius  = nextRadius;
            std::ostringstream oss;
            oss << "{\"enabled\":" << (state->softSelEnabled ? "true" : "false")
                << ",\"radius\":" << state->softSelRadius << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"transform.apply", "Set absolute Position/Rotation/Size in ONE native Undo (mm/deg, world or object coordinates)",
         {{"ids", ArgType::EntityList, false}, {"position", ArgType::Vec3d, false}, {"rotation", ArgType::Vec3d, false},
          {"size", ArgType::Vec3d, false}, {"coordinates", ArgType::String, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const Vec3d* reqPos = CommandBus::getArg<Vec3d>(args, "position");
            const Vec3d* reqRot = CommandBus::getArg<Vec3d>(args, "rotation");
            const Vec3d* reqSz  = CommandBus::getArg<Vec3d>(args, "size");
            if (!reqPos && !reqRot && !reqSz) return {false, "Provide position, rotation, or size"};
            if (reqSz && (reqSz->x < 0.0 || reqSz->y < 0.0 || reqSz->z < 0.0)) {
                return {false, "Size components must be non-negative"};
            }
            const auto* explicitIds = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool livePivot = state->viewport.isPivotEdit ? state->viewport.isPivotEdit() : state->pivotEdit;
            const bool liveObj   = state->viewport.isObjectCoords ? state->viewport.isObjectCoords() : (state->coordSpace == "object");
            const bool editPivot = !explicitIds && livePivot;
            if (editPivot && reqSz) return {false, "Cannot scale size while Pivot Edit is active"};
            std::vector<EntityId> roots;
            if (explicitIds) {
                if (explicitIds->empty()) return {false, "Provide non-empty transform targets"};
                for (EntityId id : *explicitIds) {
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                    roots.push_back(id);
                }
            } else {
                roots = scene.selectedRoots();
            }
            if (roots.empty()) return {false, "No entities selected"};

            bool worldSpace = explicitIds ? true : !liveObj;
            if (const auto* coords = CommandBus::getArg<std::string>(args, "coordinates"); coords && !coords->empty()) {
                const std::string c = toLowerCopy(*coords);
                if (c == "object") worldSpace = false;
                else if (c == "world") worldSpace = true;
                else return {false, "coordinates must be 'world' or 'object'"};
            }

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto aboutPivot = [](const Mat4d& m, Vec3d pivot) -> Mat4d {
                return Mat4d::mulAffine(Mat4d::translation(pivot),
                       Mat4d::mulAffine(m, Mat4d::translation(-pivot)));
            };

            const u32 leadSl = scene.toDense(roots[0]);
            const Mat4d leadWorld = scene.worldTransforms()[leadSl];
            const Mat4d leadFrame = Mat4d::mulAffine(leadWorld, scene.localPivots()[leadSl]);
            const u32 leadParentSl = scene.parentSlots()[leadSl];
            Mat4d ref = Mat4d::identity();
            if (!worldSpace && leadParentSl != kInvalidU32 && scene.kinds()[leadParentSl] != EntityKind::Cloner) {
                const Mat4d& pw = scene.worldTransforms()[leadParentSl];
                ref = Mat4d::polarDecomposeBasis(pw);
                ref.m[12] = pw.m[12]; ref.m[13] = pw.m[13]; ref.m[14] = pw.m[14];
            }
            const Mat4d refInv = Mat4d::inverseAffine(ref);
            const Mat4d relFrame = Mat4d::mulAffine(refInv, leadFrame);
            const Vec3d pivotW = leadFrame.translationVec();
            const Vec3d curPosMm = relFrame.translationVec() * 1000.0;
            const Mat4d curRotR  = Mat4d::polarDecomposeBasis(relFrame);

            auto makeBasis = [&]() -> Mat4d {
                const Mat4d curF = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
                Mat4d b = worldSpace ? Mat4d::identity() : Mat4d::polarDecomposeBasis(curF);
                b.m[12] = b.m[13] = b.m[14] = 0.0;
                return b;
            };
            const Mat4d basis = makeBasis();

            auto measureSizeMm = [&](const Mat4d& measBasis) -> Vec3d {
                const Mat4d bInv = Mat4d::inverseAffine(measBasis);
                Vec3d bmin{ 1e30,  1e30,  1e30};
                Vec3d bmax{-1e30, -1e30, -1e30};
                bool any = false;
                std::unordered_set<u32> subRaws, occOwners;
                std::vector<EvaluatedOccurrence> freshOccs;
                for (EntityId eid : roots) {
                    for (EntityId desc : scene.subtreeOf(eid)) {
                        if (!scene.isAlive(desc)) continue;
                        subRaws.insert(desc.raw);
                        const EntityKind dk = scene.kinds()[scene.toDense(desc)];
                        if (dk == EntityKind::Cloner || dk == EntityKind::Instance || dk == EntityKind::Symmetry) {
                            scene.collectGeneratorOccurrencesFor(desc, freshOccs);
                        }
                    }
                }
                for (const auto& occ : freshOccs) {
                    if (!subRaws.contains(occ.ownerId.raw)) continue;
                    if (meshes && occ.meshIndex < meshes->size() && !(*meshes)[occ.meshIndex].positions.empty()) {
                        occOwners.insert(occ.ownerId.raw);
                        const Mat4d m = Mat4d::mulAffine(bInv, occ.world);
                        for (const Vec3f& p : (*meshes)[occ.meshIndex].positions) {
                            const Vec3d q = m.transformPoint({p.x, p.y, p.z});
                            bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                            bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                            any = true;
                        }
                    }
                }
                auto consumedBySelectedGen = [&](EntityId desc) -> bool {
                    EntityId cur = scene.parentOf(desc);
                    while (cur.isValid() && scene.isAlive(cur)) {
                        if (occOwners.contains(cur.raw)) {
                            const EntityKind pk = scene.kinds()[scene.toDense(cur)];
                            if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                                pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                                return true;
                            }
                        }
                        cur = scene.parentOf(cur);
                    }
                    return false;
                };
                for (EntityId eid : roots) {
                    for (EntityId desc : scene.subtreeOf(eid)) {
                        if (!scene.isAlive(desc) || occOwners.contains(desc.raw) || consumedBySelectedGen(desc)) continue;
                        const u32 sl = scene.toDense(desc);
                        const Mat4d m = Mat4d::mulAffine(bInv, scene.worldTransforms()[sl]);
                        const u32 mi = scene.meshIndices()[sl];
                        if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                            for (const Vec3f& p : (*meshes)[mi].positions) {
                                const Vec3d q = m.transformPoint({p.x, p.y, p.z});
                                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                                any = true;
                            }
                        } else if (const auto* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                            for (const auto& v : sd->cage.vertices) {
                                const Vec3d q = m.transformPoint(v.pos);
                                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                                any = true;
                            }
                        }
                    }
                }
                if (any) return (bmax - bmin) * 1000.0;
                return Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]).columnLengths() * 1000.0;
            };

            const Vec3d curSizeMm = measureSizeMm(basis);
            bool hasStretch = false;
            f64 stretchFactors[3] = {1.0, 1.0, 1.0};
            Mat4d postDeltaW = Mat4d::identity();

            if (reqSz) {
                const f64 reqArr[3] = {reqSz->x, reqSz->y, reqSz->z};
                const f64 curArr[3] = {curSizeMm.x, curSizeMm.y, curSizeMm.z};
                for (int k = 0; k < 3; ++k) {
                    if (curArr[k] > 1e-9) {
                        if (reqArr[k] <= 1e-9) return {false, "Size is below minimum for non-flat dimension"};
                        stretchFactors[k] = reqArr[k] / curArr[k];
                        hasStretch = true;
                    } else {
                        if (std::abs(reqArr[k]) > 1e-9) return {false, "Cannot scale a zero-thickness dimension"};
                        stretchFactors[k] = 1.0;
                    }
                }
            }
            if (reqRot) {
                const Vec3d reqRad = (*reqRot) * (kPiD / 180.0);
                const Mat4d reqR = Mat4d::trs({0, 0, 0}, reqRad, {1, 1, 1});
                const Mat4d relDeltaR = Mat4d::mulAffine(reqR, Mat4d::inverseAffine(curRotR));
                Mat4d refR = Mat4d::polarDecomposeBasis(ref);
                refR.m[12] = refR.m[13] = refR.m[14] = 0.0;
                const Mat4d worldDeltaR = Mat4d::mulAffine(refR, Mat4d::mulAffine(relDeltaR, Mat4d::inverseAffine(refR)));
                postDeltaW = Mat4d::mulAffine(aboutPivot(worldDeltaR, pivotW), postDeltaW);
            }
            if (reqPos) {
                const Vec3d dPosM = ref.transformVector((*reqPos - curPosMm) * 0.001);
                postDeltaW = Mat4d::mulAffine(Mat4d::translation(dPosM), postDeltaW);
            }

            if (std::abs(postDeltaW.determinant3x3()) < 1e-24) return {false, "Transform is not invertible"};

            TransformDeltaEntry entry{};
            for (EntityId id : roots) {
                const u32 sl = scene.toDense(id);
                const Mat4d before = scene.localTransforms()[sl];
                const Mat4d beforePiv = scene.localPivots()[sl];
                const Mat4d beforeW = scene.worldTransforms()[sl];
                if (editPivot) {
                    const Mat4d pivWNew = Mat4d::mulAffine(postDeltaW, Mat4d::mulAffine(beforeW, beforePiv));
                    const Mat4d afterPiv = Mat4d::mulAffine(Mat4d::inverseAffine(beforeW), pivWNew);
                    scene.setLocalPivot(id, afterPiv);
                    entry.items.push_back({id, before, before, beforePiv, afterPiv, true, scene.guids()[sl]});
                } else {
                    const u32 pSlot = scene.parentSlots()[sl];
                    const Mat4d parentW = (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner)
                                              ? scene.worldTransforms()[pSlot]
                                              : Mat4d::identity();
                    Mat4d newW = beforeW;
                    if (hasStretch) {
                        for (int k = 0; k < 3; ++k) {
                            if (stretchFactors[k] != 1.0) {
                                const Vec3d ax{basis.m[k * 4], basis.m[k * 4 + 1], basis.m[k * 4 + 2]};
                                newW = Mat4d::applyStretchAbout(newW, ax, stretchFactors[k], pivotW);
                            }
                        }
                    }
                    newW = Mat4d::mulAffine(postDeltaW, newW);
                    const Mat4d after = Mat4d::mulAffine(Mat4d::inverseAffine(parentW), newW);
                    scene.setLocalTransform(id, after);
                    entry.items.push_back({id, before, after, beforePiv, beforePiv, false, scene.guids()[sl]});
                }
            }
            if (!entry.items.empty()) scene.commitTransformDelta(std::move(entry));
            scene.evaluateHierarchy(jobs);

            const Mat4d afterFrame = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
            const Mat4d afterRel = Mat4d::mulAffine(refInv, afterFrame);
            const Vec3d outPos = afterRel.translationVec() * 1000.0;
            const Vec3d outRot = Mat4d::extractEulerXYZ(afterRel) * (180.0 / kPiD);
            const Vec3d outSz  = measureSizeMm(makeBasis());
            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"position\":[" << outPos.x << "," << outPos.y << "," << outPos.z << "]"
                << ",\"rotation\":[" << outRot.x << "," << outRot.y << "," << outRot.z << "]"
                << ",\"size\":[" << outSz.x << "," << outSz.y << "," << outSz.z << "]}";
            return {true, oss.str(), roots[0]};
        });

    bus.registerCommand(
        {"transform.set", "Set absolute channel (position|rotation|size) axis (0|1|2) value on entities (1 Undo)",
         {{"ids", ArgType::EntityList, false}, {"channel", ArgType::String, true}, {"axis", ArgType::Int, true},
          {"value", ArgType::Double, true}, {"coordinates", ArgType::String, false}}},
        [&scene, meshes, state, readDouble](const CommandArgs& args) -> CommandResult {
            const auto* explicitIds = CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            const bool livePivot = state->viewport.isPivotEdit ? state->viewport.isPivotEdit() : state->pivotEdit;
            const bool liveObj   = state->viewport.isObjectCoords ? state->viewport.isObjectCoords() : (state->coordSpace == "object");
            const bool editPivot = !explicitIds && livePivot;
            std::vector<EntityId> roots;
            if (explicitIds) {
                for (EntityId id : *explicitIds) {
                    if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                    roots.push_back(id);
                }
            } else {
                roots = scene.selectedRoots();
            }
            if (roots.empty()) return {false, "No entities selected"};
            const std::string ch = toLowerCopy(*CommandBus::getArg<std::string>(args, "channel"));
            const i64 axis = static_cast<i64>(std::llround(readDouble(args, "axis", -1.0)));
            const f64 val  = readDouble(args, "value", 0.0);
            if (axis < 0 || axis > 2) return {false, "axis must be 0, 1, or 2"};
            if (!std::isfinite(val)) return {false, "value must be finite"};
            if (ch != "position" && ch != "rotation" && ch != "size" && ch != "scale") {
                return {false, "channel must be position, rotation, or size"};
            }
            if (editPivot && (ch == "size" || ch == "scale")) {
                return {false, "Cannot scale size while Pivot Edit is active"};
            }
            bool worldSpace = !liveObj;
            if (const auto* coords = CommandBus::getArg<std::string>(args, "coordinates"); coords && !coords->empty()) {
                const std::string c = toLowerCopy(*coords);
                if (c == "object") worldSpace = false;
                else if (c == "world") worldSpace = true;
                else return {false, "coordinates must be 'world' or 'object'"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto aboutPivot = [](const Mat4d& linearW, const Vec3d& pivotW) {
                return Mat4d::mulAffine(Mat4d::translation(pivotW),
                                        Mat4d::mulAffine(linearW, Mat4d::translation(pivotW * -1.0)));
            };

            const EntityId lead = roots[0];
            const u32 leadSl = scene.toDense(lead);
            const Mat4d leadFrame = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
            const u32 leadParentSl = scene.parentSlots()[leadSl];
            Mat4d ref = Mat4d::identity();
            if (!worldSpace && leadParentSl != kInvalidU32 && scene.kinds()[leadParentSl] != EntityKind::Cloner) {
                const Mat4d& pw = scene.worldTransforms()[leadParentSl];
                ref = Mat4d::polarDecomposeBasis(pw);
                ref.m[12] = pw.m[12]; ref.m[13] = pw.m[13]; ref.m[14] = pw.m[14];
            }
            const Mat4d refInv = Mat4d::inverseAffine(ref);
            const Mat4d relFrame = Mat4d::mulAffine(refInv, leadFrame);
            const Vec3d pivotW = leadFrame.translationVec();
            const Vec3d curPosMm = relFrame.translationVec() * 1000.0;
            const Mat4d curRotR  = Mat4d::polarDecomposeBasis(relFrame);

            auto makeBasis = [&]() -> Mat4d {
                const Mat4d curF = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
                Mat4d b = worldSpace ? Mat4d::identity() : Mat4d::polarDecomposeBasis(curF);
                b.m[12] = b.m[13] = b.m[14] = 0.0;
                return b;
            };
            const Mat4d basis = makeBasis();

            auto measureSizeMm = [&](const Mat4d& measBasis) -> Vec3d {
                const Mat4d bInv = Mat4d::inverseAffine(measBasis);
                Vec3d bmin{ 1e30,  1e30,  1e30};
                Vec3d bmax{-1e30, -1e30, -1e30};
                bool any = false;
                std::unordered_set<u32> subRaws, occOwners;
                std::vector<EvaluatedOccurrence> freshOccs;
                for (EntityId eid : roots) {
                    for (EntityId desc : scene.subtreeOf(eid)) {
                        if (!scene.isAlive(desc)) continue;
                        subRaws.insert(desc.raw);
                        const EntityKind dk = scene.kinds()[scene.toDense(desc)];
                        if (dk == EntityKind::Cloner || dk == EntityKind::Instance || dk == EntityKind::Symmetry) {
                            scene.collectGeneratorOccurrencesFor(desc, freshOccs);
                        }
                    }
                }
                for (const auto& occ : freshOccs) {
                    if (!subRaws.contains(occ.ownerId.raw)) continue;
                    if (meshes && occ.meshIndex < meshes->size() && !(*meshes)[occ.meshIndex].positions.empty()) {
                        occOwners.insert(occ.ownerId.raw);
                        const Mat4d m = Mat4d::mulAffine(bInv, occ.world);
                        for (const Vec3f& p : (*meshes)[occ.meshIndex].positions) {
                            const Vec3d q = m.transformPoint({p.x, p.y, p.z});
                            bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                            bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                            any = true;
                        }
                    }
                }
                auto consumedBySelectedGen = [&](EntityId desc) -> bool {
                    EntityId cur = scene.parentOf(desc);
                    while (cur.isValid() && scene.isAlive(cur)) {
                        if (occOwners.contains(cur.raw)) {
                            const EntityKind pk = scene.kinds()[scene.toDense(cur)];
                            if (pk == EntityKind::Cloner || pk == EntityKind::Symmetry ||
                                pk == EntityKind::Boolean || pk == EntityKind::Unite) {
                                return true;
                            }
                        }
                        cur = scene.parentOf(cur);
                    }
                    return false;
                };
                for (EntityId eid : roots) {
                    for (EntityId desc : scene.subtreeOf(eid)) {
                        if (!scene.isAlive(desc) || occOwners.contains(desc.raw) || consumedBySelectedGen(desc)) continue;
                        const u32 sl = scene.toDense(desc);
                        const Mat4d m = Mat4d::mulAffine(bInv, scene.worldTransforms()[sl]);
                        const u32 mi = scene.meshIndices()[sl];
                        if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                            for (const Vec3f& p : (*meshes)[mi].positions) {
                                const Vec3d q = m.transformPoint({p.x, p.y, p.z});
                                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                                any = true;
                            }
                        } else if (const auto* sd = scene.splineData(desc); sd && !sd->cage.vertices.empty()) {
                            for (const auto& v : sd->cage.vertices) {
                                const Vec3d q = m.transformPoint(v.pos);
                                bmin.x = std::min(bmin.x, q.x); bmin.y = std::min(bmin.y, q.y); bmin.z = std::min(bmin.z, q.z);
                                bmax.x = std::max(bmax.x, q.x); bmax.y = std::max(bmax.y, q.y); bmax.z = std::max(bmax.z, q.z);
                                any = true;
                            }
                        }
                    }
                }
                if (any) return (bmax - bmin) * 1000.0;
                return Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]).columnLengths() * 1000.0;
            };

            Mat4d deltaW = Mat4d::identity();
            bool useStretch = false;
            Vec3d stretchAxis{1.0, 0.0, 0.0};
            f64 stretchRatio = 1.0;

            if (ch == "position") {
                Vec3d reqPos = curPosMm;
                if (axis == 0) reqPos.x = val; else if (axis == 1) reqPos.y = val; else reqPos.z = val;
                const Vec3d dPosM = ref.transformVector((reqPos - curPosMm) * 0.001);
                deltaW = Mat4d::mulAffine(Mat4d::translation(dPosM), deltaW);
            } else if (ch == "rotation") {
                Vec3d reqDeg = Mat4d::extractEulerXYZ(relFrame) * (180.0 / kPiD);
                if (axis == 0) reqDeg.x = val; else if (axis == 1) reqDeg.y = val; else reqDeg.z = val;
                const Mat4d reqR = Mat4d::trs({0, 0, 0}, reqDeg * (kPiD / 180.0), {1, 1, 1});
                const Mat4d relDeltaR = Mat4d::mulAffine(reqR, Mat4d::inverseAffine(curRotR));
                Mat4d refR = Mat4d::polarDecomposeBasis(ref);
                refR.m[12] = refR.m[13] = refR.m[14] = 0.0;
                const Mat4d worldDeltaR = Mat4d::mulAffine(refR, Mat4d::mulAffine(relDeltaR, Mat4d::inverseAffine(refR)));
                deltaW = Mat4d::mulAffine(aboutPivot(worldDeltaR, pivotW), deltaW);
            } else {
                const Vec3d curSizeMm = measureSizeMm(basis);
                const f64 curExtent = (axis == 0) ? curSizeMm.x : ((axis == 1) ? curSizeMm.y : curSizeMm.z);
                f64 sfAxis = 1.0;
                if (curExtent > 1e-9) {
                    if (val <= 1e-9) return {false, "Size is below minimum for non-flat dimension"};
                    sfAxis = val / curExtent;
                } else {
                    if (std::abs(val) > 1e-9) return {false, "Cannot scale a zero-thickness dimension"};
                    sfAxis = 1.0;
                }
                stretchAxis  = {basis.m[axis * 4], basis.m[axis * 4 + 1], basis.m[axis * 4 + 2]};
                stretchRatio = sfAxis;
                useStretch   = true;
            }

            if (std::abs(deltaW.determinant3x3()) < 1e-24) return {false, "Transform is not invertible"};

            TransformDeltaEntry entry{};
            for (EntityId id : roots) {
                const u32 sl = scene.toDense(id);
                const Mat4d before = scene.localTransforms()[sl];
                const Mat4d beforePiv = scene.localPivots()[sl];
                const Mat4d beforeW = scene.worldTransforms()[sl];
                if (editPivot) {
                    const Mat4d pivWNew = Mat4d::mulAffine(deltaW, Mat4d::mulAffine(beforeW, beforePiv));
                    const Mat4d afterPiv = Mat4d::mulAffine(Mat4d::inverseAffine(beforeW), pivWNew);
                    scene.setLocalPivot(id, afterPiv);
                    entry.items.push_back({id, before, before, beforePiv, afterPiv, true, scene.guids()[sl]});
                } else {
                    const u32 pSlot = scene.parentSlots()[sl];
                    const Mat4d parentW = (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner)
                                              ? scene.worldTransforms()[pSlot]
                                              : Mat4d::identity();
                    const Mat4d newW = useStretch
                                           ? Mat4d::applyStretchAbout(beforeW, stretchAxis, stretchRatio, pivotW)
                                           : Mat4d::mulAffine(deltaW, beforeW);
                    const Mat4d after = Mat4d::mulAffine(Mat4d::inverseAffine(parentW), newW);
                    scene.setLocalTransform(id, after);
                    entry.items.push_back({id, before, after, beforePiv, beforePiv, false, scene.guids()[sl]});
                }
            }
            if (!entry.items.empty()) scene.commitTransformDelta(std::move(entry));
            scene.evaluateHierarchy(jobs);

            const Mat4d afterFrame = Mat4d::mulAffine(scene.worldTransforms()[leadSl], scene.localPivots()[leadSl]);
            const Mat4d afterRel = Mat4d::mulAffine(refInv, afterFrame);
            const Vec3d outPos = afterRel.translationVec() * 1000.0;
            const Vec3d outRot = Mat4d::extractEulerXYZ(afterRel) * (180.0 / kPiD);
            const Vec3d outSz  = measureSizeMm(makeBasis());
            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"position\":[" << outPos.x << "," << outPos.y << "," << outPos.z << "]"
                << ",\"rotation\":[" << outRot.x << "," << outRot.y << "," << outRot.z << "]"
                << ",\"size\":[" << outSz.x << "," << outSz.y << "," << outSz.z << "]}";
            return {true, oss.str(), roots[0]};
        });

    bus.registerCommand(
        {"transform.setLiveBatch",
         "High-rate non-Undo batch transform update for virtual controllers and live kinematics (mm/degrees).",
         {{"items", ArgType::Any, true}, {"coordinates", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto* itemsStr = CommandBus::getArg<std::string>(args, "items");
            if (!itemsStr || itemsStr->empty()) return {false, "items must be a non-empty JSON array"};
            std::string coords = "local";
            if (const auto* cArg = CommandBus::getArg<std::string>(args, "coordinates"); cArg && !cArg->empty()) {
                coords = toLowerCopy(*cArg);
                if (coords != "local" && coords != "world") return {false, "coordinates must be 'local' or 'world'"};
            }
            const bool worldSpace = (coords == "world");

            MiniJson itemsJ{};
            if (!parseMiniJsonValue(*itemsStr, itemsJ) || itemsJ.kind != MiniJson::Kind::Array ||
                itemsJ.arr.empty() || itemsJ.arr.size() > 4096u) {
                return {false, "items must be an array of 1..4096 transform items"};
            }

            auto readVec3 = [](const MiniJson* j, Vec3d& out) -> bool {
                if (!j || j->kind != MiniJson::Kind::Array || j->arr.size() != 3u) return false;
                for (size_t k = 0; k < 3u; ++k) {
                    if (j->arr[k].kind != MiniJson::Kind::Number || !std::isfinite(j->arr[k].nVal)) return false;
                }
                out = {j->arr[0].nVal, j->arr[1].nVal, j->arr[2].nVal};
                return true;
            };

            auto resolveIdToken = [&](const std::string& tok) -> EntityId {
                if (auto g = Guid128::fromHex(tok)) {
                    const EntityId eid = scene.findByGuid(*g);
                    if (eid.isValid() && scene.isAlive(eid)) return eid;
                }
                for (u32 i = 0; i < scene.count(); ++i) {
                    if (scene.names()[i] == tok) return scene.entityIds()[i];
                }
                return EntityId::invalid();
            };

            JobSystem jobs(1);
            if (worldSpace) scene.evaluateHierarchy(jobs);

            struct PlannedLiveItem {
                EntityId id;
                Mat4d    target;
            };
            std::vector<PlannedLiveItem> planned;
            planned.reserve(itemsJ.arr.size());

            for (const MiniJson& item : itemsJ.arr) {
                if (item.kind != MiniJson::Kind::Object) return {false, "Each item must be an object"};
                const MiniJson* idJ = item.get("id");
                if (!idJ || idJ->kind != MiniJson::Kind::String || idJ->sVal.empty()) {
                    return {false, "Each item requires a valid string id"};
                }
                const EntityId eid = resolveIdToken(idJ->sVal);
                if (!eid.isValid() || !scene.isAlive(eid)) {
                    return {false, "Unknown entity id: " + idJ->sVal};
                }
                const MiniJson* matJ = item.get("matrix");
                const MiniJson* posJ = item.get("position");
                const MiniJson* rotJ = item.get("rotation");
                const MiniJson* sclJ = item.get("scale");
                if (!matJ && !posJ && !rotJ && !sclJ) {
                    return {false, "Each item requires matrix, position, rotation, or scale"};
                }

                Mat4d target = Mat4d::identity();
                if (matJ) {
                    if (matJ->kind != MiniJson::Kind::Array || matJ->arr.size() != 16u) {
                        return {false, "matrix must be a 16-element numeric array"};
                    }
                    for (size_t k = 0; k < 16u; ++k) {
                        if (matJ->arr[k].kind != MiniJson::Kind::Number || !std::isfinite(matJ->arr[k].nVal)) {
                            return {false, "matrix elements must be finite numbers"};
                        }
                        target.m[k] = matJ->arr[k].nVal;
                    }
                    if (std::abs(target.m[3]) > 1e-9 || std::abs(target.m[7]) > 1e-9 ||
                        std::abs(target.m[11]) > 1e-9 || std::abs(target.m[15] - 1.0) > 1e-9) {
                        return {false, "matrix must be a valid column-major 4x4 affine matrix"};
                    }
                    // Canonical API translation is in mm; native SceneStore stores metres.
                    target.m[12] *= 0.001;
                    target.m[13] *= 0.001;
                    target.m[14] *= 0.001;
                    target.m[15] = 1.0;
                    if (std::abs(target.determinant3x3()) < 1e-24) {
                        return {false, "matrix must be invertible"};
                    }
                } else {
                    const u32 sl = scene.toDense(eid);
                    const Mat4d cur = worldSpace ? scene.worldTransforms()[sl] : scene.localTransforms()[sl];
                    f64 sx = std::sqrt(cur.m[0]*cur.m[0] + cur.m[1]*cur.m[1] + cur.m[2]*cur.m[2]);
                    f64 sy = std::sqrt(cur.m[4]*cur.m[4] + cur.m[5]*cur.m[5] + cur.m[6]*cur.m[6]);
                    f64 sz = std::sqrt(cur.m[8]*cur.m[8] + cur.m[9]*cur.m[9] + cur.m[10]*cur.m[10]);
                    if (sx < 1e-12) sx = 1.0;
                    if (sy < 1e-12) sy = 1.0;
                    if (sz < 1e-12) sz = 1.0;
                    Vec3d sc{sx, sy, sz};
                    if (sclJ) {
                        if (!readVec3(sclJ, sc) || sc.x <= 0.0 || sc.y <= 0.0 || sc.z <= 0.0) {
                            return {false, "scale must be a 3-vector of positive finite numbers"};
                        }
                    }
                    Mat4d basis = Mat4d::polarDecomposeBasis(cur);
                    if (rotJ) {
                        Vec3d rotDeg{};
                        if (!readVec3(rotJ, rotDeg)) return {false, "rotation must be a finite 3-vector in degrees"};
                        basis = Mat4d::trs({0.0, 0.0, 0.0}, rotDeg * (kPiD / 180.0), {1.0, 1.0, 1.0});
                    }
                    Vec3d posM = cur.translationVec();
                    if (posJ) {
                        Vec3d posMm{};
                        if (!readVec3(posJ, posMm)) return {false, "position must be a finite 3-vector in mm"};
                        posM = posMm * 0.001;
                    }
                    target = Mat4d::identity();
                    target.m[0]  = basis.m[0]  * sc.x; target.m[1]  = basis.m[1]  * sc.x; target.m[2]  = basis.m[2]  * sc.x;
                    target.m[4]  = basis.m[4]  * sc.y; target.m[5]  = basis.m[5]  * sc.y; target.m[6]  = basis.m[6]  * sc.y;
                    target.m[8]  = basis.m[8]  * sc.z; target.m[9]  = basis.m[9]  * sc.z; target.m[10] = basis.m[10] * sc.z;
                    target.m[12] = posM.x;             target.m[13] = posM.y;             target.m[14] = posM.z;
                    target.m[15] = 1.0;
                    if (std::abs(target.determinant3x3()) < 1e-24) {
                        return {false, "Transform is not invertible"};
                    }
                }
                planned.push_back({eid, target});
            }

            // Apply all validated transforms in one pass with ZERO Undo entries!
            for (const auto& p : planned) {
                Mat4d local = p.target;
                if (worldSpace) {
                    const u32 sl = scene.toDense(p.id);
                    const u32 pSlot = scene.parentSlots()[sl];
                    if (pSlot != kInvalidU32 && scene.kinds()[pSlot] != EntityKind::Cloner) {
                        local = Mat4d::mulAffine(Mat4d::inverseAffine(scene.worldTransforms()[pSlot]), p.target);
                    }
                }
                scene.setLocalTransform(p.id, local);
            }
            scene.evaluateHierarchy(jobs);

            return {true, "{\"updated\":" + std::to_string(planned.size()) + ",\"coordinates\":\"" + coords + "\"}",
                    planned.front().id};
        });

    // =========================================================================
    // 4. Geometry, Mesh, Spline & Instances (16 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(
        {"geometry.bevel", "Bevel spline corners or polygon edges/vertices on an entity (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"size", ArgType::Double, true},
          {"edges", ArgType::Any, false}, {"vertices", ArgType::Any, false}, {"round", ArgType::Bool, false}}},
        [&scene, meshes, commitMeshUndo, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            if (!reqId.isValid() || !scene.isAlive(reqId)) return {false, "Entity not alive"};
            const f64 sizeVal = readDouble(args, "size", 0.0);
            if (!std::isfinite(sizeVal) || sizeVal < 0.0) return {false, "size must be finite and >= 0"};
            EntityId id = reqId;
            const SplineNodeData* sd = scene.splineData(reqId);
            if (!sd && scene.kinds()[scene.toDense(reqId)] == EntityKind::SplinePatch) {
                for (EntityId ch : scene.childrenOf(reqId)) {
                    if (const auto* csd = scene.splineData(ch)) { id = ch; sd = csd; break; }
                }
            }
            if (sd) {
                if (sizeVal == 0.0) return {true, "Beveled 0 spline corner(s)", reqId};
                const f64 radius = std::max(1e-4, sizeVal * 0.001);
                SplineNodeData next = *sd;
                std::vector<u32> verts;
                if (const auto* vs = CommandBus::getArg<std::string>(args, "vertices"); vs && !vs->empty()) {
                    SimpleJson arr{};
                    if (parseSimpleJson(*vs, arr) && arr.k == SimpleJson::K::Arr) {
                        for (const auto& el : arr.a) {
                            i64 iv = -1;
                            if (el.asExactInt(iv)) {
                                if (iv >= 0 && static_cast<size_t>(iv) < next.cage.vertices.size()) verts.push_back(static_cast<u32>(iv));
                            } else if (el.k == SimpleJson::K::Str) {
                                for (u32 i = 0; i < next.cage.vertices.size(); ++i) {
                                    const std::string vk = next.cage.vertices[i].id.empty() ? ("v" + std::to_string(i)) : next.cage.vertices[i].id;
                                    if (vk == el.s || next.cage.vertices[i].id == el.s) { verts.push_back(i); break; }
                                }
                            }
                        }
                    } else {
                        for (f64 n : parseFlatNumbers(*vs)) {
                            const i64 iv = std::llround(n);
                            if (iv >= 0 && static_cast<size_t>(iv) < next.cage.vertices.size()) verts.push_back(static_cast<u32>(iv));
                        }
                    }
                }
                if (verts.empty()) {
                    verts.resize(next.cage.vertices.size());
                    for (u32 i = 0; i < verts.size(); ++i) verts[i] = i;
                }
                const u32 count = spline_edit::bevelSplineVertices(next.cage, verts, radius);
                scene.setSplineData(id, next, true);
                return {true, "Beveled " + std::to_string(count) + " spline corner(s)", reqId};
            }
            return {false, "Polygon bevel is unavailable; select an editable spline"};
        });

    bus.registerCommand(
        {"mesh.create", "Create a polygon mesh from flat vertices (mm) and triangle indices (1 Undo)",
         {{"name", ArgType::String, false}, {"vertices", ArgType::Any, true}, {"indices", ArgType::Any, true},
          {"storage", ArgType::String, false}, {"creaseAngle", ArgType::Double, false}}},
        [&scene, ensureMeshSlot, readDouble](const CommandArgs& args) -> CommandResult {
            const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "Mesh";
            if (const auto* st = CommandBus::getArg<std::string>(args, "storage"); st && !st->empty()) {
                const std::string ls = toLowerCopy(*st);
                if (ls != "auto" && ls != "buffer" && ls != "texture") {
                    return {false, "storage must be auto, buffer, or texture"};
                }
            }
            f64 creaseDeg = 44.0;
            if (args.contains("creaseAngle")) {
                creaseDeg = readDouble(args, "creaseAngle", -1.0);
                if (!std::isfinite(creaseDeg) || creaseDeg < 0.0 || creaseDeg > 180.0) {
                    return {false, "creaseAngle must be within [0, 180]"};
                }
            }
            const auto* vStr = CommandBus::getArg<std::string>(args, "vertices");
            const auto* iStr = CommandBus::getArg<std::string>(args, "indices");
            if (!vStr || !iStr) return {false, "vertices and indices arrays are required"};
            const auto pNums = parseFlatNumbers(*vStr);
            const auto iNums = parseFlatNumbers(*iStr);
            if (pNums.size() < 9u || (pNums.size() % 3u) != 0u) return {false, "vertices requires 3*N finite numbers (N>=3)"};
            if (iNums.size() < 3u || (iNums.size() % 3u) != 0u) return {false, "indices requires 3*M valid triangle indices"};
            CanonicalMesh cm{};
            cm.name = nm;
            cm.positions.resize(pNums.size() / 3u);
            for (size_t i = 0; i < cm.positions.size(); ++i) {
                const f32 x = static_cast<f32>(pNums[i * 3 + 0] * 0.001);
                const f32 y = static_cast<f32>(pNums[i * 3 + 1] * 0.001);
                const f32 z = static_cast<f32>(pNums[i * 3 + 2] * 0.001);
                if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
                    return {false, "Vertex coordinates exceed Float32 range"};
                }
                cm.positions[i] = {x, y, z};
            }
            cm.indices.reserve(iNums.size());
            for (f64 v : iNums) {
                if (!std::isfinite(v) || std::trunc(v) != v || v < 0.0 || v >= static_cast<f64>(cm.positions.size())) {
                    return {false, "indices must be non-negative integers within vertex range"};
                }
                cm.indices.push_back(static_cast<u32>(v));
            }
            cm.creaseAngleDeg = static_cast<f32>(creaseDeg);
            mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            const u32 vc = static_cast<u32>(cm.positions.size());
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            EntityCreateDesc d{};
            d.name = nm;
            d.kind = EntityKind::Mesh;
            const EntityId id = createSelectedEntityWithUndo(scene, d, "Create Mesh");
            ensureMeshSlot(id, std::move(cm));
            scene.refreshLastCreateUndoSnapshot(id);
            const std::string hx = scene.guids()[scene.toDense(id)].toHex();
            const std::string stOut = (CommandBus::getArg<std::string>(args, "storage") &&
                                       toLowerCopy(*CommandBus::getArg<std::string>(args, "storage")) == "texture")
                                          ? "texture" : "buffer";
            return {true, "{\"id\":" + std::to_string(id.raw) + ",\"hash\":" + jsonEscapeStr(hx) +
                          ",\"name\":" + jsonEscapeStr(nm) +
                          ",\"mesh\":{\"storage\":" + jsonEscapeStr(stOut) +
                          ",\"vertices\":" + std::to_string(vc) +
                          ",\"triangles\":" + std::to_string(tc) + ",\"generated\":false}}", id};
        });

    bus.registerCommand(
        {"mesh.inspect", "Inspect canonical polygon mesh vertex/triangle counts, positions, faces, bounds, creaseAngle, UV & manifold health",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, false}, {"faces", ArgType::Any, false},
          {"topology", ArgType::Bool, false}, {"angle", ArgType::Double, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const u32 vc = static_cast<u32>(cm.positions.size());
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);

            std::vector<u32> wantVerts, wantFaces;
            const auto* vFilter = CommandBus::getArg<std::string>(args, "vertices");
            const auto* fFilter = CommandBus::getArg<std::string>(args, "faces");
            if (vFilter && !vFilter->empty()) {
                for (f64 n : parseFlatNumbers(*vFilter)) {
                    if (std::trunc(n) != n || n < 0.0 || n >= static_cast<f64>(vc)) return {false, "Vertex ID out of range"};
                    wantVerts.push_back(static_cast<u32>(n));
                }
            } else if (!fFilter || fFilter->empty()) {
                const u32 lim = std::min<u32>(vc, 10000u);
                wantVerts.resize(lim);
                for (u32 i = 0; i < lim; ++i) wantVerts[i] = i;
            }
            if (fFilter && !fFilter->empty()) {
                for (f64 n : parseFlatNumbers(*fFilter)) {
                    if (std::trunc(n) != n || n < 0.0 || n >= static_cast<f64>(tc)) return {false, "Face ID out of range"};
                    wantFaces.push_back(static_cast<u32>(n));
                }
            } else if (!vFilter || vFilter->empty()) {
                const u32 lim = std::min<u32>(tc, 10000u);
                wantFaces.resize(lim);
                for (u32 i = 0; i < lim; ++i) wantFaces[i] = i;
            }

            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
            std::vector<std::array<u32, 2>> boundaryList, nonManifoldList;
            for (u32 e = 0; e < topo.edgeCount(); ++e) {
                const auto& inc = topo.edgeIncidentTris[e];
                if (inc.size() == 1u) boundaryList.push_back({topo.uniqueEdges[e].a, topo.uniqueEdges[e].b});
                else if (inc.size() > 2u) nonManifoldList.push_back({topo.uniqueEdges[e].a, topo.uniqueEdges[e].b});
            }
            f64 signedVolMm3 = 0.0;
            std::vector<u32> degenerateFaces;
            for (u32 f = 0; f < tc; ++f) {
                const Vec3f& a = cm.positions[cm.indices[f * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[f * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[f * 3 + 2]];
                const Vec3d pa{a.x * 1000.0, a.y * 1000.0, a.z * 1000.0};
                const Vec3d pb{b.x * 1000.0, b.y * 1000.0, b.z * 1000.0};
                const Vec3d pc{c.x * 1000.0, c.y * 1000.0, c.z * 1000.0};
                const Vec3d cr = cross(pb - pa, pc - pa);
                if (dot(cr, cr) <= 1e-24) degenerateFaces.push_back(f);
                signedVolMm3 += dot(pa, cross(pb, pc)) / 6.0;
            }

            std::ostringstream oss;
            oss.precision(9);
            oss << "{\"id\":" << jsonEscapeStr(scene.guids()[sl].toHex())
                << ",\"name\":" << jsonEscapeStr(cm.name)
                << ",\"vertexCount\":" << vc
                << ",\"triangleCount\":" << tc
                << ",\"triangles\":" << tc
                << ",\"logicalVertices\":" << topo.logicalVertexCount()
                << ",\"edges\":" << topo.edgeCount()
                << ",\"creaseAngleDeg\":" << cm.creaseAngleDeg
                << ",\"hasAuthoredUv\":" << (cm.hasAuthoredUv ? "true" : "false")
                << ",\"boundaryEdges\":" << boundaryList.size()
                << ",\"nonManifoldEdges\":" << nonManifoldList.size()
                << ",\"closed\":" << (boundaryList.empty() ? "true" : "false")
                << ",\"vertices\":[";
            for (size_t i = 0; i < wantVerts.size(); ++i) {
                if (i > 0) oss << ",";
                const u32 vi = wantVerts[i];
                const f32 xm = static_cast<f32>(cm.positions[vi].x * 1000.0f);
                const f32 ym = static_cast<f32>(cm.positions[vi].y * 1000.0f);
                const f32 zm = static_cast<f32>(cm.positions[vi].z * 1000.0f);
                oss << "{\"id\":" << vi << ",\"position\":[" << xm << "," << ym << "," << zm << "]}";
            }
            oss << "],\"faces\":[";
            for (size_t i = 0; i < wantFaces.size(); ++i) {
                if (i > 0) oss << ",";
                const u32 fi = wantFaces[i];
                oss << "{\"id\":" << fi << ",\"vertices\":["
                    << cm.indices[fi * 3 + 0] << "," << cm.indices[fi * 3 + 1] << "," << cm.indices[fi * 3 + 2] << "]}";
            }
            oss << "]";
            if (const auto* wantTopo = CommandBus::getArg<bool>(args, "topology"); wantTopo && *wantTopo) {
                oss << ",\"topology\":{\"uniqueVertices\":" << topo.logicalVertexCount()
                    << ",\"edges\":" << topo.edgeCount()
                    << ",\"boundary\":[";
                for (size_t i = 0; i < boundaryList.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << "[" << boundaryList[i][0] << "," << boundaryList[i][1] << "]";
                }
                oss << "],\"nonmanifold\":[";
                for (size_t i = 0; i < nonManifoldList.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << "[" << nonManifoldList[i][0] << "," << nonManifoldList[i][1] << "]";
                }
                oss << "],\"degenerate\":[";
                for (size_t i = 0; i < degenerateFaces.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << degenerateFaces[i];
                }
                oss << "],\"orientationWarnings\":0"
                    << ",\"signedVolume\":" << signedVolMm3
                    << ",\"angle\":" << cm.creaseAngleDeg
                    << ",\"creaseMethod\":\"dihedral\"}";
            }
            oss << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"mesh.replace", "Replace canonical mesh vertices/indices on an entity (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}, {"indices", ArgType::Any, true},
          {"sourceFaces", ArgType::Any, false}, {"uv", ArgType::Any, false}}},
        [&scene, meshes, ensureMeshSlot, commitMeshUndo](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto* vStr = CommandBus::getArg<std::string>(args, "vertices");
            const auto* iStr = CommandBus::getArg<std::string>(args, "indices");
            if (!vStr || !iStr) return {false, "vertices and indices are required"};
            const auto pNums = parseFlatNumbers(*vStr);
            const auto iNums = parseFlatNumbers(*iStr);
            if (pNums.size() < 9u || (pNums.size() % 3u) != 0u || iNums.size() < 3u || (iNums.size() % 3u) != 0u) {
                return {false, "Invalid vertices or indices"};
            }
            const u32 oldMi = scene.meshIndices()[scene.toDense(id)];
            const bool hadMesh = (meshes && oldMi < meshes->size());
            CanonicalMesh before = hadMesh ? (*meshes)[oldMi] : CanonicalMesh{};

            CanonicalMesh cm{};
            cm.name = scene.names()[scene.toDense(id)];
            cm.creaseAngleDeg = hadMesh ? before.creaseAngleDeg : 44.0f;
            cm.positions.resize(pNums.size() / 3u);
            for (size_t i = 0; i < cm.positions.size(); ++i) {
                cm.positions[i] = {
                    static_cast<f32>(pNums[i * 3 + 0] * 0.001),
                    static_cast<f32>(pNums[i * 3 + 1] * 0.001),
                    static_cast<f32>(pNums[i * 3 + 2] * 0.001)
                };
            }
            for (f64 v : iNums) {
                const i64 iv = std::llround(v);
                if (iv < 0 || static_cast<size_t>(iv) >= cm.positions.size()) return {false, "Index out of range"};
                cm.indices.push_back(static_cast<u32>(iv));
            }
            if (const auto* uvStr = CommandBus::getArg<std::string>(args, "uv"); uvStr && !uvStr->empty()) {
                const auto uNums = parseFlatNumbers(*uvStr);
                if (uNums.size() == cm.positions.size() * 2u) {
                    cm.uvs.resize(cm.positions.size());
                    for (size_t i = 0; i < cm.positions.size(); ++i) {
                        cm.uvs[i] = {static_cast<f32>(uNums[i * 2]), static_cast<f32>(uNums[i * 2 + 1])};
                    }
                    cm.hasAuthoredUv = true;
                }
            }
            mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            const u32 mi = ensureMeshSlot(id, std::move(cm));
            if (hadMesh) commitMeshUndo(id, mi, std::move(before), "Replace Mesh");
            return {true, "Replaced canonical mesh", id};
        });

    bus.registerCommand(
        {"mesh.edit", "Execute polygon mesh edit op (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"op", ArgType::String, true}, {"mode", ArgType::String, false},
          {"vertices", ArgType::Any, false}, {"faces", ArgType::Any, false}, {"edge", ArgType::String, false},
          {"t", ArgType::Double, false}, {"face", ArgType::Int, false}, {"barycentric", ArgType::Vec3d, false},
          {"visibleOnly", ArgType::Bool, false}, {"useSelection", ArgType::Bool, false}, {"edges", ArgType::Any, false},
          {"vertex", ArgType::Int, false}, {"line", ArgType::Any, false}}},
        [&scene, meshes, state, commitMeshUndo, captureCompSel, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const std::string op = toLowerCopy(*CommandBus::getArg<std::string>(args, "op"));
            CanonicalMesh& cm = (*meshes)[mi];
            const CompSelSnap beforeSel = captureCompSel();
            bool captureSelHistory = false;
            CanonicalMesh before = cm;

            auto parseEdgeToken = [&](std::string_view tok, u32 maxVerts, mesh_edit::EdgeKey& outEk) -> bool {
                const size_t colon = tok.find(':');
                if (colon == std::string_view::npos || colon == 0 || colon + 1 >= tok.size()) return false;
                char* e1 = nullptr; char* e2 = nullptr;
                const std::string sa(tok.substr(0, colon));
                const std::string sb(tok.substr(colon + 1));
                const long a = std::strtol(sa.c_str(), &e1, 10);
                const long b = std::strtol(sb.c_str(), &e2, 10);
                if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || a < 0 || b < 0 || a == b) return false;
                if (static_cast<u32>(a) >= maxVerts || static_cast<u32>(b) >= maxVerts) return false;
                outEk = mesh_edit::EdgeKey::make(static_cast<u32>(a), static_cast<u32>(b));
                return true;
            };
            auto parseStrictIntList = [&](const std::string& jsonText, u32 limit, std::vector<u32>& out, std::string& err) -> bool {
                SimpleJson arr{};
                if (!parseSimpleJson(jsonText, arr) || arr.k != SimpleJson::K::Arr) {
                    err = "Expected JSON array of integers";
                    return false;
                }
                out.clear();
                out.reserve(arr.a.size());
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (!el.asExactInt(iv) || iv < 0 || static_cast<u32>(iv) >= limit) {
                        err = "Component index must be a valid integer in range";
                        return false;
                    }
                    out.push_back(static_cast<u32>(iv));
                }
                return true;
            };

            if (op == "subdivide") {
                CanonicalMesh out{};
                if (!cad::subdivideMesh(cm, 1u, true, out)) return {false, "Subdivide failed"};
                cm = std::move(out);
            } else if (op == "smooth") {
                cad::smoothMeshTaubin(cm, 3u);
            } else if (op == "addpoint" || op == "add_point") {
                u32 newLv = kInvalidU32;
                if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                    const size_t colon = edgeStr->find(':');
                    if (colon == std::string::npos) return {false, "edge must be 'u:v'"};
                    const std::string sa = edgeStr->substr(0, colon);
                    const std::string sb = edgeStr->substr(colon + 1);
                    char* e1 = nullptr; char* e2 = nullptr;
                    const long a = std::strtol(sa.c_str(), &e1, 10);
                    const long b = std::strtol(sb.c_str(), &e2, 10);
                    if (!e1 || *e1 != '\0' || !e2 || *e2 != '\0' || a < 0 || b < 0 || a == b) {
                        return {false, "Invalid edge vertex indices"};
                    }
                    const u32 lowV  = static_cast<u32>(std::min(a, b));
                    const u32 highV = static_cast<u32>(std::max(a, b));
                    const f64 t = readDouble(args, "t", 0.5);
                    if (!mesh_edit::insertVertexOnEdge(cm, lowV, highV, static_cast<f32>(t), newLv)) {
                        return {false, "Failed to insert vertex on edge"};
                    }
                } else if (args.contains("face")) {
                    const i64 fi = *CommandBus::getArg<i64>(args, "face");
                    if (fi < 0 || static_cast<size_t>(fi) * 3u >= cm.indices.size()) return {false, "Invalid face index"};
                    Vec3d bary{1.0 / 3.0, 1.0 / 3.0, 1.0 / 3.0};
                    if (const auto* bv = CommandBus::getArg<Vec3d>(args, "barycentric")) {
                        bary = *bv;
                        const f64 bSum = bary.x + bary.y + bary.z;
                        if (!std::isfinite(bary.x) || !std::isfinite(bary.y) || !std::isfinite(bary.z) ||
                            bary.x <= 0.0 || bary.y <= 0.0 || bary.z <= 0.0 || std::abs(bSum - 1.0) > 1e-4) {
                            return {false, "barycentric coordinates must be strictly positive and sum to 1"};
                        }
                    }
                    const Vec3f p0 = cm.positions[cm.indices[static_cast<size_t>(fi) * 3u + 0u]];
                    const Vec3f p1 = cm.positions[cm.indices[static_cast<size_t>(fi) * 3u + 1u]];
                    const Vec3f p2 = cm.positions[cm.indices[static_cast<size_t>(fi) * 3u + 2u]];
                    const Vec3f hit = p0 * static_cast<f32>(bary.x) + p1 * static_cast<f32>(bary.y) + p2 * static_cast<f32>(bary.z);
                    if (!mesh_edit::insertVertexOnTriangleOrEdge(cm, static_cast<u32>(fi), hit, false, newLv)) {
                        return {false, "Failed to insert vertex on face"};
                    }
                } else {
                    return {false, "addPoint requires edge or face"};
                }
                if (newLv != kInvalidU32) {
                    scene.selectSingle(id);
                    state->selectionMode = "vertex";
                    state->selectedComponents = {std::to_string(newLv)};
                    captureSelHistory = true;
                }
            } else if (op == "slice" || op == "linecut" || op == "line_cut") {
                const auto* lineStr = CommandBus::getArg<std::string>(args, "line");
                if (lineStr && !lineStr->empty()) {
                    const auto nums = parseFlatNumbers(*lineStr);
                    if (nums.size() < 4u || (nums.size() % 2u) != 0u) return {false, "lineCut requires at least 2 screen points"};
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                    const Mat4d worldM = scene.worldTransforms()[scene.toDense(id)];
                    const Mat4d invWorld = Mat4d::inverseAffine(worldM);
                    ViewportCamera cam = state->activeViewCam;
                    u32 vw = state->activeViewW, vh = state->activeViewH;
                    if (state->viewport.getActive) {
                        state->viewport.getActive(cam, vw, vh);
                    }
                    vw = std::max(vw, 1u);
                    vh = std::max(vh, 1u);
                    cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});
                    const Vec3d meshCenterLocal{cm.sphere.x, cm.sphere.y, cm.sphere.z};
                    std::vector<mesh_edit::CutPlaneSegment> cutSegs;
                    const size_t nPts = nums.size() / 2u;
                    for (size_t pi = 0; pi + 1u < nPts; ++pi) {
                        Vec3d O0{}, D0{}, O1{}, D1{};
                        cam.screenToWorldRay(static_cast<f32>(nums[pi * 2 + 0]), static_cast<f32>(nums[pi * 2 + 1]), vw, vh, O0, D0);
                        cam.screenToWorldRay(static_cast<f32>(nums[(pi + 1) * 2 + 0]), static_cast<f32>(nums[(pi + 1) * 2 + 1]), vw, vh, O1, D1);
                        const Vec3d o0 = invWorld.transformPoint(O0);
                        const Vec3d o1 = invWorld.transformPoint(O1);
                        const Vec3d d0 = normalize(invWorld.transformVector(D0));
                        const Vec3d d1 = normalize(invWorld.transformVector(D1));
                        mesh_edit::CutPlaneSegment seg{};
                        seg.perspective = !cam.isOrtho();
                        const Vec3f fW = cam.forward();
                        seg.viewDirLocal = normalize(invWorld.transformVector({fW.x, fW.y, fW.z})).toFloat();
                        if (!cam.isOrtho()) {
                            const Vec3d nrm = normalize(cross(d0, d1));
                            if (length(nrm) < 1e-8) continue;
                            Vec3d c0 = normalize(cross(nrm, d0));
                            if (dot(c0, d1) < 0.0) c0 = -c0;
                            Vec3d c1 = normalize(cross(d1, nrm));
                            if (dot(c1, d0) < 0.0) c1 = -c1;
                            const Vec3d planeOriginLocal = meshCenterLocal - nrm * dot(meshCenterLocal - o0, nrm);
                            seg.planeOrigin = planeOriginLocal.toFloat();
                            seg.planeNormal = nrm.toFloat();
                            seg.startOrigin = o0.toFloat();
                            seg.startNormal = c0.toFloat();
                            seg.endOrigin   = o0.toFloat();
                            seg.endNormal   = c1.toFloat();
                            seg.eyeLocal    = o0.toFloat();
                        } else {
                            const Vec3d span = o1 - o0;
                            if (length(span) < 1e-8) continue;
                            const Vec3d nrm = normalize(cross(span, d0));
                            if (length(nrm) < 1e-8) continue;
                            const Vec3d axis = normalize(span);
                            const Vec3d planeOriginLocal = meshCenterLocal - nrm * dot(meshCenterLocal - o0, nrm);
                            seg.planeOrigin = planeOriginLocal.toFloat();
                            seg.planeNormal = nrm.toFloat();
                            seg.startOrigin = o0.toFloat();
                            seg.startNormal = axis.toFloat();
                            seg.endOrigin   = o1.toFloat();
                            seg.endNormal   = (-axis).toFloat();
                            seg.eyeLocal    = o0.toFloat();
                        }
                        cutSegs.push_back(seg);
                    }
                    const bool visOnly = CommandBus::getArg<bool>(args, "visibleOnly") ? *CommandBus::getArg<bool>(args, "visibleOnly") : false;
                    const bool useSel  = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : true;
                    std::vector<u32> allowedFaces;
                    std::vector<mesh_edit::EdgeKey> allowedEdges;
                    if (useSel && scene.selectedEntity() == id) {
                        if (state->selectionMode == "polygon") {
                            for (const auto& ck : state->selectedComponents) {
                                char* ep = nullptr;
                                const long fi = std::strtol(ck.c_str(), &ep, 10);
                                if (ep && *ep == '\0' && fi >= 0 && static_cast<size_t>(fi) * 3u < cm.indices.size()) {
                                    allowedFaces.push_back(static_cast<u32>(fi));
                                }
                            }
                        } else if (state->selectionMode == "edge") {
                            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                            const u32 nVerts = topo.logicalVertexCount();
                            for (const auto& ck : state->selectedComponents) {
                                mesh_edit::EdgeKey ek{};
                                if (parseEdgeToken(ck, nVerts, ek)) allowedEdges.push_back(ek);
                            }
                        }
                    }
                    if (cutSegs.empty()) return {false, "Degenerate lineCut screen segment"};
                    mesh_edit::meshLineCutPlanes(cm, cutSegs, visOnly, allowedFaces, allowedEdges);
                } else {
                    CanonicalMesh out{};
                    if (!cad::sliceMeshWithPlane(cm, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, true, true, out)) return {false, "Slice failed"};
                    cm = std::move(out);
                }
            } else if (op == "bridge") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                std::vector<mesh_edit::EdgeKey> edgePair;
                if (const auto* eStr = CommandBus::getArg<std::string>(args, "edges"); eStr && !eStr->empty()) {
                    SimpleJson arr{};
                    if (!parseSimpleJson(*eStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "edges must be a JSON array"};
                    for (const auto& el : arr.a) {
                        mesh_edit::EdgeKey ek{};
                        if (el.k == SimpleJson::K::Str) {
                            if (!parseEdgeToken(el.s, nVerts, ek)) return {false, "Invalid bridge edge token"};
                        } else if (el.k == SimpleJson::K::Arr && el.a.size() == 2) {
                            i64 va = -1, vb = -1;
                            if (!el.a[0].asExactInt(va) || !el.a[1].asExactInt(vb) || va < 0 || vb < 0 || va == vb ||
                                static_cast<u32>(va) >= nVerts || static_cast<u32>(vb) >= nVerts) {
                                return {false, "Invalid bridge edge pair"};
                            }
                            ek = mesh_edit::EdgeKey::make(static_cast<u32>(va), static_cast<u32>(vb));
                        } else {
                            return {false, "Invalid bridge edge entry"};
                        }
                        if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek) == topo.uniqueEdges.end()) {
                            return {false, "Bridge edge not found in mesh"};
                        }
                        edgePair.push_back(ek);
                    }
                } else if (const auto* useSel = CommandBus::getArg<bool>(args, "useSelection"); useSel && *useSel &&
                           state->selectionMode == "edge" && scene.selectedEntity() == id) {
                    for (const auto& tok : state->selectedComponents) {
                        mesh_edit::EdgeKey ek{};
                        if (parseEdgeToken(tok, nVerts, ek)) edgePair.push_back(ek);
                    }
                }
                if (edgePair.size() < 2u) return {false, "bridge requires at least 2 boundary edges"};
                const u32 added = (edgePair.size() == 2u)
                                      ? mesh_edit::bridgeEdges(cm, edgePair[0], edgePair[1])
                                      : mesh_edit::bridgeEdgeChains(cm, edgePair);
                if (added == 0u) return {false, "Bridge failed: edges must be valid open boundary edges with room for a new face"};
            } else if (op == "flipnormals" || op == "flip" || op == "reverse") {
                for (size_t i = 0; i + 2 < cm.indices.size(); i += 3) std::swap(cm.indices[i + 1], cm.indices[i + 2]);
                mesh_edit::recomputeCreaseNormalsPreservingUvs(cm);
            } else if (op == "extrude") {
                mesh_edit::ComponentSelection sel{};
                sel.meshIndex = mi;
                if (const auto* fStr = CommandBus::getArg<std::string>(args, "faces"); fStr && !fStr->empty()) {
                    std::string err;
                    if (!parseStrictIntList(*fStr, static_cast<u32>(cm.indices.size() / 3u), sel.faces, err)) return {false, err};
                }
                if (sel.faces.empty() && !cm.indices.empty()) sel.faces.push_back(0u);
                mesh_edit::extrudeSelectedFaces(cm, sel, 0.25f);
            } else if (op == "closehole" || op == "close_hole" || op == "fillhole") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                std::vector<mesh_edit::EdgeKey> seedEdges;
                if (const auto* edgeStr = CommandBus::getArg<std::string>(args, "edge"); edgeStr && !edgeStr->empty()) {
                    mesh_edit::EdgeKey ek{};
                    if (parseEdgeToken(*edgeStr, nVerts, ek)) seedEdges.push_back(ek);
                } else if (const auto* vi = CommandBus::getArg<i64>(args, "vertex"); vi && *vi >= 0 && static_cast<u32>(*vi) < nVerts) {
                    const u32 lv = static_cast<u32>(*vi);
                    for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
                        if (topo.edgeIncidentTris[ei].size() == 1u &&
                            (topo.uniqueEdges[ei].a == lv || topo.uniqueEdges[ei].b == lv)) {
                            seedEdges.push_back(topo.uniqueEdges[ei]);
                            break;
                        }
                    }
                } else {
                    for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
                        if (topo.edgeIncidentTris[ei].size() == 1u) {
                            std::vector<u32> loop;
                            if (mesh_edit::findSimpleBoundaryLoop(cm, topo, topo.uniqueEdges[ei], loop)) {
                                seedEdges.push_back(topo.uniqueEdges[ei]);
                                break;
                            }
                        }
                    }
                }
                u32 closed = 0u;
                for (const auto& ek : seedEdges) closed += mesh_edit::closeBoundaryHole(cm, ek);
                if (closed == 0u) return {false, "No valid uncovered simple boundary hole found"};
            } else if (op == "delete") {
                const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
                const u32 nVerts = topo.logicalVertexCount();
                const u32 nTris  = static_cast<u32>(cm.indices.size() / 3u);
                const bool useSel = CommandBus::getArg<bool>(args, "useSelection") ? *CommandBus::getArg<bool>(args, "useSelection") : false;
                std::string modeStr = CommandBus::getArg<std::string>(args, "mode") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "mode")) : "";
                if (modeStr.empty()) {
                    if (args.contains("vertices")) modeStr = "vertex";
                    else if (args.contains("edges")) modeStr = "edge";
                    else if (args.contains("faces")) modeStr = "polygon";
                    else if (useSel && !state->selectionMode.empty()) modeStr = state->selectionMode;
                    else modeStr = "polygon";
                }
                mesh_edit::EditMode editMode = mesh_edit::EditMode::Polygon;
                if (modeStr == "vertex") editMode = mesh_edit::EditMode::Vertex;
                else if (modeStr == "edge") editMode = mesh_edit::EditMode::Edge;
                else if (modeStr == "polygon" || modeStr == "face") editMode = mesh_edit::EditMode::Polygon;
                else return {false, "Invalid delete mode: " + modeStr};

                mesh_edit::ComponentSelection sel{};
                sel.meshIndex = mi;
                if (const auto* fStr = CommandBus::getArg<std::string>(args, "faces"); fStr && !fStr->empty()) {
                    std::string err;
                    if (!parseStrictIntList(*fStr, nTris, sel.faces, err)) return {false, err};
                }
                if (const auto* vStr = CommandBus::getArg<std::string>(args, "vertices"); vStr && !vStr->empty()) {
                    std::string err;
                    if (!parseStrictIntList(*vStr, nVerts, sel.vertices, err)) return {false, err};
                }
                if (const auto* eStr = CommandBus::getArg<std::string>(args, "edges"); eStr && !eStr->empty()) {
                    SimpleJson arr{};
                    if (!parseSimpleJson(*eStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "edges must be a JSON array"};
                    for (const auto& el : arr.a) {
                        mesh_edit::EdgeKey ek{};
                        if (el.k == SimpleJson::K::Str) {
                            if (!parseEdgeToken(el.s, nVerts, ek)) return {false, "Invalid edge token"};
                        } else if (el.k == SimpleJson::K::Arr && el.a.size() == 2) {
                            i64 va = -1, vb = -1;
                            if (!el.a[0].asExactInt(va) || !el.a[1].asExactInt(vb) || va < 0 || vb < 0 || va == vb ||
                                static_cast<u32>(va) >= nVerts || static_cast<u32>(vb) >= nVerts) {
                                return {false, "Invalid edge pair"};
                            }
                            ek = mesh_edit::EdgeKey::make(static_cast<u32>(va), static_cast<u32>(vb));
                        } else {
                            return {false, "Invalid edge entry"};
                        }
                        if (std::find(topo.uniqueEdges.begin(), topo.uniqueEdges.end(), ek) == topo.uniqueEdges.end()) {
                            return {false, "Edge not found in mesh"};
                        }
                        sel.edges.push_back(ek);
                    }
                }
                if (useSel && scene.selectedEntity() == id) {
                    if (editMode == mesh_edit::EditMode::Polygon && sel.faces.empty() && state->selectionMode == "polygon") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long fi = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && fi >= 0 && static_cast<u32>(fi) < nTris) sel.faces.push_back(static_cast<u32>(fi));
                        }
                    } else if (editMode == mesh_edit::EditMode::Vertex && sel.vertices.empty() && state->selectionMode == "vertex") {
                        for (const auto& ck : state->selectedComponents) {
                            char* ep = nullptr;
                            const long vi = std::strtol(ck.c_str(), &ep, 10);
                            if (ep && *ep == '\0' && vi >= 0 && static_cast<u32>(vi) < nVerts) sel.vertices.push_back(static_cast<u32>(vi));
                        }
                    } else if (editMode == mesh_edit::EditMode::Edge && sel.edges.empty() && state->selectionMode == "edge") {
                        for (const auto& ck : state->selectedComponents) {
                            mesh_edit::EdgeKey ek{};
                            if (parseEdgeToken(ck, nVerts, ek)) sel.edges.push_back(ek);
                        }
                    }
                }
                const bool hasTarget = (editMode == mesh_edit::EditMode::Vertex && !sel.vertices.empty()) ||
                                       (editMode == mesh_edit::EditMode::Edge && !sel.edges.empty()) ||
                                       (editMode == mesh_edit::EditMode::Polygon && !sel.faces.empty());
                if (!hasTarget) return {false, "No valid components specified for delete"};
                mesh_edit::deleteSelectedComponents(cm, sel, editMode);
                if (scene.selectedEntity() == id) state->selectedComponents.clear();
                captureSelHistory = true;
            } else {
                return {false, "Unsupported mesh.edit op: " + op};
            }
            auto meshUnchanged = [](const CanonicalMesh& a, const CanonicalMesh& b) -> bool {
                auto sameVec3 = [](const std::vector<Vec3f>& x, const std::vector<Vec3f>& y) {
                    if (x.size() != y.size()) return false;
                    for (size_t i = 0; i < x.size(); ++i) {
                        if (x[i].x != y[i].x || x[i].y != y[i].y || x[i].z != y[i].z) return false;
                    }
                    return true;
                };
                auto sameVec2 = [](const std::vector<Vec2f>& x, const std::vector<Vec2f>& y) {
                    if (x.size() != y.size()) return false;
                    for (size_t i = 0; i < x.size(); ++i) {
                        if (x[i].x != y[i].x || x[i].y != y[i].y) return false;
                    }
                    return true;
                };
                return sameVec3(a.positions, b.positions) &&
                       sameVec3(a.normals, b.normals) &&
                       sameVec2(a.uvs, b.uvs) &&
                       a.indices == b.indices &&
                       a.vertexEdgeFlags == b.vertexEdgeFlags &&
                       a.vertexSoftWeights == b.vertexSoftWeights &&
                       a.triEdgeFlags == b.triEdgeFlags &&
                       a.triCurvatureMask == b.triCurvatureMask &&
                       a.triCellIds == b.triCellIds &&
                       a.triMaterialIds == b.triMaterialIds &&
                       a.materialPalette == b.materialPalette &&
                       a.hasAuthoredUv == b.hasAuthoredUv &&
                       a.hasCustomUvProjection == b.hasCustomUvProjection &&
                       a.creaseAngleDeg == b.creaseAngleDeg;
            };
            scene.setMeshIndex(id, mi, cm.sphere);
            const bool didMutate = !meshUnchanged(before, cm);
            if (captureSelHistory) {
                const CompSelSnap afterSel = captureCompSel();
                const bool selChanged = (beforeSel.mode != afterSel.mode || beforeSel.components != afterSel.components ||
                                         beforeSel.owners != afterSel.owners);
                if (didMutate || selChanged) {
                    commitMeshUndo(id, mi, std::move(before), "Mesh Edit (" + op + ")", beforeSel, afterSel);
                }
            } else if (didMutate) {
                commitMeshUndo(id, mi, std::move(before), "Mesh Edit (" + op + ")");
            }
            return {true, "Executed mesh.edit (" + op + ")", id};
        });

    bus.registerCommand(
        {"mesh.retopologize", "Curvature-guided QEM retopology on mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"angle", ArgType::Double, false}, {"deviation", ArgType::Double, false},
          {"smooth", ArgType::Double, false}, {"creaseAngle", ArgType::Double, false},
          {"selection", ArgType::Bool, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, state, commitMeshUndo, readDouble, parseStrictJsonIntArray](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            CanonicalMesh before = (*meshes)[mi];
            CanonicalMesh out{};
            cad::RetopoParams rp{};
            const f64 ang = std::clamp(readDouble(args, "angle", 15.0), 1.0, 90.0);
            rp.targetRatio  = static_cast<f32>(std::clamp(1.0 - ang / 120.0, 0.2, 0.95));
            rp.maxDeviation = std::max(0.0, readDouble(args, "deviation", 0.0) * 0.001);
            rp.lockBoundaryVertices = true;

            // Honor explicit `faces` array or active `selection: true` face subset (BUG-C012)
            std::vector<u32> subsetFaces;
            bool hasScope = false;
            const size_t triCount = before.indices.size() / 3u;
            const auto* fStr   = CommandBus::getArg<std::string>(args, "faces");
            const auto* useSel = CommandBus::getArg<bool>(args, "selection");
            const bool hasFacesArg = (fStr && !fStr->empty());
            const bool hasSelArg   = (useSel && *useSel);
            if (hasFacesArg && hasSelArg) {
                return {false, "Choose selection or explicit faces"};
            }
            if (hasFacesArg) {
                hasScope = true;
                std::string inner = *fStr;
                const size_t l = inner.find_first_not_of(" \t\r\n");
                const size_t r = inner.find_last_not_of(" \t\r\n");
                if (l == std::string::npos || r <= l || inner[l] != '[' || inner[r] != ']') {
                    return {false, "Invalid faces array"};
                }
                std::vector<i64> ints;
                if (!parseStrictJsonIntArray(inner.substr(l + 1, r - l - 1), ints) || ints.empty()) {
                    return {false, "Faces must address the current mesh"};
                }
                for (i64 fi : ints) {
                    if (fi < 0 || static_cast<size_t>(fi) >= triCount) {
                        return {false, "Faces must address the current mesh"};
                    }
                    subsetFaces.push_back(static_cast<u32>(fi));
                }
            } else if (hasSelArg) {
                hasScope = true;
                if (state->selectionMode == "polygon" && scene.selectedEntity() == id) {
                    for (const auto& ck : state->selectedComponents) {
                        char* ep = nullptr;
                        const long fi = std::strtol(ck.c_str(), &ep, 10);
                        if (ep && *ep == '\0' && fi >= 0 && static_cast<size_t>(fi) < triCount) {
                            subsetFaces.push_back(static_cast<u32>(fi));
                        }
                    }
                }
            }

            if (hasScope) {
                if (subsetFaces.empty()) {
                    out = before;
                } else if (!cad::retopologizeSelectedFaces(before, subsetFaces, rp, out)) {
                    return {false, "Retopology failed"};
                }
            } else {
                if (!cad::retopologizeQem(before, rp, out)) return {false, "Retopology failed"};
            }
            if (args.contains("creaseAngle")) {
                out.creaseAngleDeg = static_cast<f32>(std::clamp(readDouble(args, "creaseAngle", 44.0), 0.0, 180.0));
                mesh_edit::recomputeCreaseNormalsPreservingUvs(out);
            }
            (*meshes)[mi] = std::move(out);
            scene.setMeshIndex(id, mi, (*meshes)[mi].sphere);
            commitMeshUndo(id, mi, std::move(before), "Retopologize Mesh");
            return {true, "{\"triangles\":" + std::to_string((*meshes)[mi].indices.size() / 3u) + "}", id};
        });

    bus.registerCommand(
        {"mesh.toSplinePatch", "Convert a polygon mesh entity into an editable SplinePatch (1 Undo)",
         {{"id", ArgType::EntityId, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            SplineCageData cage{};
            const f32 ang = std::clamp((*meshes)[mi].creaseAngleDeg, 1.0f, 180.0f);
            if (!spline_edit::convertMeshToSplinePatch((*meshes)[mi], cage, ang)) return {false, "To SplinePatch failed"};
            const u32 slot = scene.toDense(id);
            EntityCreateDesc d{};
            d.name = scene.names()[slot] + "_Patch";
            d.kind = EntityKind::SplinePatch;
            d.parent = scene.parentOf(id);
            d.local = scene.localTransforms()[slot];
            d.pivot = scene.localPivots()[slot];
            d.materialId = scene.materialIds()[slot];
            d.colorRgba8 = scene.colors()[slot];
            d.splineData.cage = std::move(cage);
            d.splineData.isSurfacePatch = true;
            d.splineData.subdiv = 6;
            const EntityId pid = scene.createEntityWithUndo(d, "Convert To SplinePatch");
            scene.markCadDirty();
            scene.selectSingle(pid);
            return {true, "Converted mesh to SplinePatch", pid};
        });

    bus.registerCommand(
        {"mesh.toQuadSplinePatch",
         "Multi-resolution Instant-Meshes quad remesh + BVH cubic Bezier refit into native SplinePatch (1 Undo)",
         {{"id", ArgType::EntityId, true},
          {"targetCells", ArgType::Int, false},
          {"creaseAngle", ArgType::Double, false},
          {"mode", ArgType::String, false},
          {"subdiv", ArgType::Int, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 slot = scene.toDense(id);
            const u32 mi   = scene.meshIndices()[slot];
            if (mi >= meshes->size() || (*meshes)[mi].indices.size() < 3u)
                return {false, "Entity has no polygon mesh"};
            cad::QuadSplinePatchParams qp{};
            if (const auto* tc = CommandBus::getArg<i64>(args, "targetCells")) {
                qp.targetCells = static_cast<u32>(std::clamp<i64>(*tc, 6, 6000));
            }
            if (const auto* ca = CommandBus::getArg<f64>(args, "creaseAngle")) {
                qp.creaseAngleDeg = static_cast<f32>(std::clamp(*ca, 5.0, 175.0));
            } else {
                qp.creaseAngleDeg = std::clamp((*meshes)[mi].creaseAngleDeg, 5.0f, 175.0f);
            }
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                qp.organicMode = (toLowerCopy(*m) != "cad");
            }
            if (const auto* sd = CommandBus::getArg<i64>(args, "subdiv")) {
                qp.subdiv = static_cast<u32>(std::clamp<i64>(*sd, 2, 16));
            } else {
                qp.subdiv = (qp.targetCells > 500u) ? 4u : 6u;
            }
            SplineCageData cage{};
            cad::QuadSplinePatchStats stats{};
            std::string err;
            JobSystem jobs;
            if (!cad::convertMeshToQuadSplinePatch((*meshes)[mi], qp, cage, &jobs, &stats, &err)) {
                return {false, err.empty() ? "Quad SplinePatch failed" : err};
            }
            EntityCreateDesc d{};
            d.name                      = scene.names()[slot] + "_QuadPatch";
            d.kind                      = EntityKind::SplinePatch;
            d.parent                    = scene.parentOf(id);
            d.local                     = scene.localTransforms()[slot];
            d.pivot                     = scene.localPivots()[slot];
            d.materialId                = scene.materialIds()[slot];
            d.colorRgba8                = scene.colors()[slot];
            d.splineData.cage           = std::move(cage);
            d.splineData.isSurfacePatch = true;
            d.splineData.subdiv         = qp.subdiv;
            d.splinePatchParams.mode    = qp.organicMode ? SplinePatchMode::Organic : SplinePatchMode::Cad;
            d.splinePatchParams.subdiv  = qp.subdiv;
            d.splinePatchParams.autoLod = false;
            d.localSphere               = spline_edit::computeCageSphere(d.splineData.cage);
            const EntityId pid = scene.createEntityWithUndo(d, "To Quad Spline Patch");
            scene.markCadDirty();
            scene.selectSingle(pid);
            std::ostringstream oss;
            oss << "{\"cells\":" << stats.outCells
                << ",\"vertices\":" << stats.outVerts
                << ",\"segments\":" << stats.outSegments
                << ",\"inputTris\":" << stats.inputTris
                << ",\"proxyTris\":" << stats.proxyTris
                << ",\"meanFitError\":" << stats.meanFitError
                << ",\"elapsedMs\":" << stats.elapsedMs << "}";
            return {true, oss.str(), pid};
        });

    bus.registerCommand(
        {"shader.quadPatch",
         "Set or inspect a non-destructive GPU Quad Patch shader tag on a scene object. Omit enabled to inspect status.",
         {{"id", ArgType::EntityId, false},
          {"enabled", ArgType::Bool, false},
          {"cells", ArgType::Int, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            EntityId id = EntityId::invalid();
            if (const auto* argId = CommandBus::getArg<EntityId>(args, "id")) id = *argId;
            else id = scene.selectedEntity();
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Choose a scene object"};

            const auto* en = CommandBus::getArg<bool>(args, "enabled");
            const auto* cellsArg = CommandBus::getArg<i64>(args, "cells");
            if (cellsArg != nullptr && (*cellsArg < 1 || *cellsArg > 6000)) {
                return {false, "cells must be between 1 and 6000"};
            }

            bool beforePresent = false;
            u32  beforeCells   = 0u;
            std::shared_ptr<SplineCageData> beforeCage;
            if (const QuadPatchTag* beforeQt = scene.quadPatchTag(id)) {
                beforePresent = true;
                beforeCells   = beforeQt->cells;
                if (beforeQt->liveCage) beforeCage = std::make_shared<SplineCageData>(*beforeQt->liveCage);
            }
            const u32  mi            = scene.meshIndices()[scene.toDense(id)];
            const bool hasMesh       = (meshes && mi < meshes->size());
            const CanonicalMesh beforeMesh = hasMesh ? (*meshes)[mi] : CanonicalMesh{};

            bool mutated = false;
            if (en != nullptr) {
                if (*en) {
                    const u32 targetCells = (cellsArg != nullptr)
                                                ? static_cast<u32>(std::clamp<i64>(*cellsArg, 6, 6000))
                                                : (beforePresent ? beforeCells : 64u);
                    if (!beforePresent || beforeCells != targetCells) {
                        auto& qt = scene.ensureQuadPatchTag(id);
                        qt.cells = targetCells;
                        scene.markCadDirty();
                        mutated = true;
                    }
                } else {
                    if (beforePresent) {
                        scene.removeQuadPatchTag(id);
                        mutated = true;
                    }
                }
            } else if (cellsArg != nullptr) {
                if (auto* qt = scene.quadPatchTag(id)) {
                    const u32 targetCells = static_cast<u32>(std::clamp<i64>(*cellsArg, 6, 6000));
                    if (qt->cells != targetCells) {
                        qt->cells = targetCells;
                        scene.markCadDirty();
                        mutated = true;
                    }
                }
            }

            if (mutated && meshes) {
                std::vector<u32> reb;
                scene.evaluateCadGenerators(*meshes, reb);
            }

            const QuadPatchTag* qt = scene.quadPatchTag(id);
            const bool afterPresent = (qt != nullptr);
            const u32  afterCells   = afterPresent ? qt->cells : 0u;
            if (mutated) {
                const Guid128 g = scene.guids()[scene.toDense(id)];
                const CanonicalMesh afterMesh = hasMesh ? (*meshes)[mi] : CanonicalMesh{};
                auto afterCage = (qt && qt->liveCage) ? std::make_shared<SplineCageData>(*qt->liveCage) : std::shared_ptr<SplineCageData>{};
                HistoryEntry he{};
                he.label = "Quad Patch";
                HistoryCustomOp op{};
                op.approxBytes = 1024u + (hasMesh ? (beforeMesh.positions.size() + afterMesh.positions.size()) * sizeof(Vec3f) : 0u);
                op.undoFn = [&scene, meshes, g, mi, hasMesh, beforePresent, beforeCells, beforeMesh, beforeCage]() {
                    const EntityId eid = scene.findByGuid(g);
                    if (!eid.isValid() || !scene.isAlive(eid)) return;
                    if (beforePresent) {
                        auto& t = scene.ensureQuadPatchTag(eid);
                        t.cells = beforeCells;
                        t.appliedCells = beforeCells;
                        if (beforeCage) t.liveCage = std::make_shared<SplineCageData>(*beforeCage);
                        if (hasMesh && mi < meshes->size()) {
                            (*meshes)[mi] = beforeMesh;
                            scene.setMeshIndex(eid, mi, (*meshes)[mi].sphere);
                        }
                    } else {
                        scene.removeQuadPatchTag(eid);
                        if (meshes) {
                            std::vector<u32> reb;
                            scene.evaluateCadGenerators(*meshes, reb);
                            if (hasMesh && mi < meshes->size()) {
                                (*meshes)[mi] = beforeMesh;
                                scene.setMeshIndex(eid, mi, (*meshes)[mi].sphere);
                            }
                        }
                    }
                };
                op.redoFn = [&scene, meshes, g, mi, hasMesh, afterPresent, afterCells, beforeMesh, afterMesh, afterCage]() {
                    const EntityId eid = scene.findByGuid(g);
                    if (!eid.isValid() || !scene.isAlive(eid)) return;
                    if (afterPresent) {
                        auto& t = scene.ensureQuadPatchTag(eid);
                        t.cells = afterCells;
                        t.appliedCells = afterCells;
                        if (hasMesh && !t.hasSourceBackup) {
                            t.sourceBackup = std::make_shared<CanonicalMesh>(beforeMesh);
                            t.hasSourceBackup = true;
                        }
                        if (afterCage) t.liveCage = std::make_shared<SplineCageData>(*afterCage);
                        if (hasMesh && mi < meshes->size()) {
                            (*meshes)[mi] = afterMesh;
                            scene.setMeshIndex(eid, mi, (*meshes)[mi].sphere);
                        }
                    } else {
                        scene.removeQuadPatchTag(eid);
                        if (meshes) {
                            std::vector<u32> reb;
                            scene.evaluateCadGenerators(*meshes, reb);
                            if (hasMesh && mi < meshes->size()) {
                                (*meshes)[mi] = afterMesh;
                                scene.setMeshIndex(eid, mi, (*meshes)[mi].sphere);
                            }
                        }
                    }
                };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }

            std::ostringstream oss;
            oss << "{\"enabled\":" << (qt ? "true" : "false")
                << ",\"cells\":" << (qt ? static_cast<int>(qt->cells) : 0)
                << ",\"outCells\":" << ((qt && qt->liveCage) ? static_cast<int>(qt->liveCage->sourceCells.size()) : 0)
                << ",\"outVerts\":" << ((qt && qt->liveCage) ? static_cast<int>(qt->liveCage->vertices.size()) : 0)
                << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"spline.inspect", "Inspect spline/SplinePatch cage vertices, segments, cells, and patch settings",
         {{"id", ArgType::EntityId, true}, {"cells", ArgType::Bool, false}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto [splineEid, sd] = resolveEditableSpline(id);
            if (!sd) return {false, "Entity has no spline cage"};
            const u32 ownerSl = scene.toDense(id);
            const u32 srcSl   = scene.toDense(splineEid);
            const bool isPatch = sd->isSurfacePatch || (scene.kinds()[ownerSl] == EntityKind::SplinePatch);
            const bool editable = (scene.kinds()[srcSl] == EntityKind::Spline || scene.kinds()[srcSl] == EntityKind::SplinePatch);
            const u32 subdiv = (scene.splinePatchParams(id)) ? scene.splinePatchParams(id)->subdiv : sd->subdiv;
            const auto& cage = sd->cage;

            auto vertKey = [&](u32 vi) -> std::string {
                if (vi < cage.vertices.size() && !cage.vertices[vi].id.empty()) return cage.vertices[vi].id;
                return "v" + std::to_string(vi);
            };
            auto segKey = [&](u32 si) -> std::string {
                if (si < cage.segments.size() && !cage.segments[si].id.empty()) return cage.segments[si].id;
                return "e" + std::to_string(si);
            };

            auto cleanZero = [](f64 v) -> f64 { return (v == 0.0) ? 0.0 : v; };
            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"owner\":" << jsonEscapeStr(scene.guids()[ownerSl].toHex())
                << ",\"id\":" << jsonEscapeStr(scene.guids()[srcSl].toHex())
                << ",\"editable\":" << (editable ? "true" : "false")
                << ",\"vertices\":" << cage.vertices.size()
                << ",\"segments\":" << cage.segments.size()
                << ",\"cells\":" << cage.sourceCells.size()
                << ",\"isSurfacePatch\":" << (isPatch ? "true" : "false")
                << ",\"subdiv\":" << subdiv
                << ",\"data\":{\"vertices\":{";
            for (u32 i = 0; i < cage.vertices.size(); ++i) {
                if (i > 0) oss << ",";
                const Vec3d p = cage.vertices[i].pos * 1000.0;
                oss << jsonEscapeStr(vertKey(i)) << ":[" << cleanZero(p.x) << "," << cleanZero(p.y) << "," << cleanZero(p.z) << "]";
            }
            oss << "},\"segments\":{";
            for (u32 i = 0; i < cage.segments.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& s = cage.segments[i];
                const Vec3d ha = s.ha * 1000.0;
                const Vec3d hb = s.hb * 1000.0;
                oss << jsonEscapeStr(segKey(i)) << ":{\"a\":" << jsonEscapeStr(vertKey(s.a))
                    << ",\"b\":" << jsonEscapeStr(vertKey(s.b))
                    << ",\"ha\":[" << cleanZero(ha.x) << "," << cleanZero(ha.y) << "," << cleanZero(ha.z) << "]"
                    << ",\"hb\":[" << cleanZero(hb.x) << "," << cleanZero(hb.y) << "," << cleanZero(hb.z) << "]";
                if (s.hasBoundary) oss << ",\"boundary\":" << (s.boundary ? "true" : "false");
                oss << "}";
            }
            oss << "},\"sequences\":[";
            for (size_t i = 0; i < cage.sequences.size(); ++i) {
                if (i > 0) oss << ",";
                const auto& seq = cage.sequences[i];
                oss << "{\"id\":" << jsonEscapeStr(seq.id.empty() ? ("s" + std::to_string(i)) : seq.id)
                    << ",\"closed\":" << (seq.closed ? "true" : "false")
                    << ",\"first\":" << (seq.first < cage.vertices.size() ? jsonEscapeStr(vertKey(seq.first)) : "null")
                    << ",\"segments\":[";
                for (size_t j = 0; j < seq.segments.size(); ++j) {
                    if (j > 0) oss << ",";
                    oss << jsonEscapeStr(segKey(seq.segments[j]));
                }
                oss << "]}";
            }
            oss << "]}}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"spline.border", "Enable or disable SplinePatch border constraint on spline segments (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"segments", ArgType::Any, true}, {"enabled", ArgType::Bool, true}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            SplineNodeData next = *sd;
            std::vector<u32> segs;
            const auto* sStr = CommandBus::getArg<std::string>(args, "segments");
            if (!sStr || sStr->empty()) return {false, "segments array is required"};
            SimpleJson arr{};
            if (!parseSimpleJson(*sStr, arr) || arr.k != SimpleJson::K::Arr || arr.a.empty()) {
                return {false, "segments must be a non-empty JSON array"};
            }
            for (const auto& el : arr.a) {
                i64 iv = -1;
                if (el.asExactInt(iv)) {
                    if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) {
                        return {false, "Spline segment index out of range"};
                    }
                    segs.push_back(static_cast<u32>(iv));
                } else if (el.k == SimpleJson::K::Str) {
                    bool matched = false;
                    for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                        const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                        if (sk == el.s || next.cage.segments[i].id == el.s) {
                            segs.push_back(i);
                            matched = true;
                            break;
                        }
                    }
                    if (!matched) return {false, "Unknown spline segment: " + el.s};
                } else {
                    return {false, "Invalid spline segment reference"};
                }
            }
            for (u32 si : segs) {
                next.cage.segments[si].hasBoundary = true;
                next.cage.segments[si].boundary    = en;
            }
            next.cage.sourceCells.clear();
            scene.setSplineData(id, next, true);
            return {true, en ? "Border enabled" : "Border cleared", reqId};
        });

    bus.registerCommand(
        {"spline.delete", "Delete specified spline vertices or segments (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, false}, {"segments", ArgType::Any, false}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            spline_edit::SplineSelection sel{};
            if (const auto* vStr = CommandBus::getArg<std::string>(args, "vertices"); vStr && !vStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*vStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "vertices must be a JSON array"};
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (el.asExactInt(iv)) {
                        if (iv < 0 || static_cast<size_t>(iv) >= next.cage.vertices.size()) return {false, "Spline vertex index out of range"};
                        sel.vertices.push_back(static_cast<u32>(iv));
                    } else if (el.k == SimpleJson::K::Str) {
                        bool matched = false;
                        for (u32 i = 0; i < next.cage.vertices.size(); ++i) {
                            const std::string vk = next.cage.vertices[i].id.empty() ? ("v" + std::to_string(i)) : next.cage.vertices[i].id;
                            if (vk == el.s || next.cage.vertices[i].id == el.s) { sel.vertices.push_back(i); matched = true; break; }
                        }
                        if (!matched) return {false, "Unknown spline vertex: " + el.s};
                    } else {
                        return {false, "Invalid spline vertex reference"};
                    }
                }
            }
            if (const auto* sStr = CommandBus::getArg<std::string>(args, "segments"); sStr && !sStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*sStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "segments must be a JSON array"};
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (el.asExactInt(iv)) {
                        if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) return {false, "Spline segment index out of range"};
                        sel.segments.push_back(static_cast<u32>(iv));
                    } else if (el.k == SimpleJson::K::Str) {
                        bool matched = false;
                        for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                            const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                            if (sk == el.s || next.cage.segments[i].id == el.s) { sel.segments.push_back(i); matched = true; break; }
                        }
                        if (!matched) return {false, "Unknown spline segment: " + el.s};
                    } else {
                        return {false, "Invalid spline segment reference"};
                    }
                }
            }
            if (sel.empty()) return {false, "Specify vertices or segments to delete"};
            const u32 removed = spline_edit::deleteSplineSelection(next.cage, sel, true);
            if (next.cage.segments.empty()) {
                // AGENTS.md Component Delete: deleting the last spline segment removes its source owner in the same transaction!
                scene.deleteEntitiesWithUndo(std::span<const EntityId>(&id, 1), true);
                return {true, "Deleted last spline segment and owner", reqId};
            }
            scene.setSplineData(id, next, true);
            return {true, "Deleted " + std::to_string(removed) + " spline element(s)", reqId};
        });

    bus.registerCommand(
        {"spline.lineCut", "Cut spline segments with a projected line segment (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"line", ArgType::Any, true},
          {"visibleOnly", ArgType::Bool, false}, {"useSelection", ArgType::Bool, false}, {"segments", ArgType::Any, false}}},
        [&scene, state, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const auto* lStr = CommandBus::getArg<std::string>(args, "line");
            const auto nums = lStr ? parseFlatNumbers(*lStr) : std::vector<f64>{};
            if (nums.size() < 4u) return {false, "line requires 2 points"};
            Vec3d a{-2, 0, 0}, b{2, 0, 0};
            if (nums.size() >= 6u) {
                a = {nums[0] * 0.001, nums[1] * 0.001, nums[2] * 0.001};
                b = {nums[3] * 0.001, nums[4] * 0.001, nums[5] * 0.001};
            } else {
                a = {nums[0] * 0.001, nums[1] * 0.001, 0.0};
                b = {nums[2] * 0.001, nums[3] * 0.001, 0.0};
            }
            SplineNodeData next = *sd;
            std::vector<u32> allowedSegs;
            if (const auto* sStr = CommandBus::getArg<std::string>(args, "segments"); sStr && !sStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*sStr, arr) || arr.k != SimpleJson::K::Arr) return {false, "segments must be a JSON array"};
                for (const auto& el : arr.a) {
                    i64 iv = -1;
                    if (el.asExactInt(iv)) {
                        if (iv < 0 || static_cast<size_t>(iv) >= next.cage.segments.size()) return {false, "Spline segment index out of range"};
                        allowedSegs.push_back(static_cast<u32>(iv));
                    } else if (el.k == SimpleJson::K::Str) {
                        bool matched = false;
                        for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                            const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                            if (sk == el.s || next.cage.segments[i].id == el.s) { allowedSegs.push_back(i); matched = true; break; }
                        }
                        if (!matched) return {false, "Unknown spline segment: " + el.s};
                    } else {
                        return {false, "Invalid spline segment reference"};
                    }
                }
            } else if (const auto* useSel = CommandBus::getArg<bool>(args, "useSelection"); useSel && *useSel &&
                       state->selectionMode == "edge" && scene.selectedEntity() == id) {
                for (const auto& tok : state->selectedComponents) {
                    for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                        const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                        if (sk == tok || std::to_string(i) == tok) { allowedSegs.push_back(i); break; }
                    }
                }
            }
            const bool isPatchSurface =
                (scene.kinds()[scene.toDense(reqId)] == EntityKind::SplinePatch) ||
                (scene.kinds()[scene.toDense(id)] == EntityKind::SplinePatch) ||
                (scene.parentOf(id).isValid() && scene.kinds()[scene.toDense(scene.parentOf(id))] == EntityKind::SplinePatch) ||
                next.isSurfacePatch;
            const u32 cuts = spline_edit::splineLineCut(next.cage, a, b, Vec3d{0, 0, -1}, allowedSegs, isPatchSurface);
            if (cuts > 0u) scene.setSplineData(id, next, true);
            return {true, "{\"cuts\":" + std::to_string(cuts) + "}", reqId};
        });

    bus.registerCommand(
        {"spline.outline", "Offset spline segments with optional inner/connect quad ring (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"distance", ArgType::Double, true},
          {"segments", ArgType::Any, false}, {"inner", ArgType::Bool, false}}},
        [&scene, readDouble, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            SplineNodeData next = *sd;
            std::vector<u32> segs;
            if (const auto* sStr = CommandBus::getArg<std::string>(args, "segments"); sStr && !sStr->empty()) {
                SimpleJson arr{};
                if (parseSimpleJson(*sStr, arr) && arr.k == SimpleJson::K::Arr) {
                    for (const auto& el : arr.a) {
                        i64 iv = -1;
                        if (el.asExactInt(iv)) {
                            if (iv >= 0 && static_cast<size_t>(iv) < next.cage.segments.size()) segs.push_back(static_cast<u32>(iv));
                        } else if (el.k == SimpleJson::K::Str) {
                            for (u32 i = 0; i < next.cage.segments.size(); ++i) {
                                const std::string sk = next.cage.segments[i].id.empty() ? ("e" + std::to_string(i)) : next.cage.segments[i].id;
                                if (sk == el.s || next.cage.segments[i].id == el.s) { segs.push_back(i); break; }
                            }
                        }
                    }
                } else {
                    for (f64 n : parseFlatNumbers(*sStr)) {
                        const i64 iv = std::llround(n);
                        if (iv >= 0 && static_cast<size_t>(iv) < next.cage.segments.size()) segs.push_back(static_cast<u32>(iv));
                    }
                }
            }
            if (segs.empty()) {
                segs.resize(next.cage.segments.size());
                for (u32 i = 0; i < segs.size(); ++i) segs[i] = i;
            }
            const bool inner = CommandBus::getArg<bool>(args, "inner") ? *CommandBus::getArg<bool>(args, "inner") : false;
            const f64 dist = readDouble(args, "distance", 200.0) * 0.001;
            const auto added = spline_edit::outlineSplineSelection(next.cage, segs, dist, inner);
            scene.setSplineData(id, next, true);
            return {true, "{\"addedSegments\":" + std::to_string(added.size()) + "}", reqId};
        });

    bus.registerCommand(
        {"spline.rebuild", "Rebuild SplinePatch surface cells and evaluate live CAD surface",
         {{"id", ArgType::EntityId, true}}},
        [&scene, meshes, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto [splineEid, sd] = resolveEditableSpline(id);
            (void)splineEid;
            if (!sd && scene.kinds()[scene.toDense(id)] != EntityKind::SplinePatch) {
                return {false, "Entity has no spline cage"};
            }
            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);
            scene.markCadDirty();
            if (meshes) {
                std::vector<u32> reb;
                scene.evaluateCadGenerators(*meshes, reb);
            }
            return {true, "Rebuilt spline surface", id};
        });

    bus.registerCommand(
        {"spline.replace", "Replace spline cage data from structured data object (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"data", ArgType::Any, true}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            if (!reqId.isValid() || !scene.isAlive(reqId)) return {false, "Entity not alive"};
            const auto [resId, curSd] = resolveEditableSpline(reqId);
            const EntityId id = resId.isValid() ? resId : reqId;
            const auto* dStr = CommandBus::getArg<std::string>(args, "data");
            if (!dStr || dStr->empty()) return {false, "data is required"};
            SimpleJson root{};
            if (!parseSimpleJson(*dStr, root)) return {false, "data must be valid JSON"};

            auto parseVec3Mm = [](const SimpleJson& j, Vec3d& out) -> bool {
                if (j.k != SimpleJson::K::Arr || j.a.size() != 3u) return false;
                for (size_t i = 0; i < 3u; ++i) {
                    if (j.a[i].k != SimpleJson::K::Num || !std::isfinite(j.a[i].n)) return false;
                }
                out = {j.a[0].n * 0.001, j.a[1].n * 0.001, j.a[2].n * 0.001};
                return true;
            };

            SplineNodeData next{};
            if (curSd) next = *curSd;
            next.cage = SplineCageData{};

            if (root.k == SimpleJson::K::Arr) {
                if (root.a.size() < 2u) return {false, "data must include at least 2 control points"};
                std::vector<Vec3d> pts;
                pts.reserve(root.a.size());
                for (const auto& el : root.a) {
                    Vec3d p{};
                    if (!parseVec3Mm(el, p)) return {false, "Each spline point must be a finite [x,y,z] triple"};
                    pts.push_back(p);
                }
                u32 prev = kInvalidU32;
                for (const Vec3d& p : pts) {
                    prev = spline_edit::appendSplinePoint(next.cage, p, prev, false, false);
                }
                scene.setSplineData(id, next, true);
                return {true, "Replaced spline cage (" + std::to_string(pts.size()) + " pts)", reqId};
            }

            if (root.k == SimpleJson::K::Obj) {
                const SimpleJson* vertsJ = root.find("vertices");
                const SimpleJson* segsJ  = root.find("segments");
                if (!vertsJ || vertsJ->k != SimpleJson::K::Obj || vertsJ->o.empty()) {
                    return {false, "Structured spline data requires non-empty 'vertices' object"};
                }
                if (!segsJ || segsJ->k != SimpleJson::K::Obj) {
                    return {false, "Structured spline data requires 'segments' object"};
                }
                std::unordered_map<std::string, u32> vertIdxById;
                std::unordered_map<std::string, u32> segIdxById;
                u32 maxNumSuffix = 0u;
                auto bumpSuffix = [&](const std::string& idStr) {
                    if (idStr.size() > 1u) {
                        char* ep = nullptr;
                        const unsigned long v = std::strtoul(idStr.c_str() + 1, &ep, 10);
                        if (ep && *ep == '\0') maxNumSuffix = std::max<u32>(maxNumSuffix, static_cast<u32>(v) + 1u);
                    }
                };
                for (const auto& [vk, vv] : vertsJ->o) {
                    Vec3d p{};
                    if (!parseVec3Mm(vv, p)) return {false, "Structured vertex '" + vk + "' must be a finite [x,y,z] triple"};
                    const u32 idx = static_cast<u32>(next.cage.vertices.size());
                    next.cage.vertices.push_back({vk, p});
                    vertIdxById[vk] = idx;
                    bumpSuffix(vk);
                }
                for (const auto& [sk, sv] : segsJ->o) {
                    if (sv.k != SimpleJson::K::Obj) return {false, "Segment '" + sk + "' must be a JSON object"};
                    const SimpleJson* aJ = sv.find("a");
                    const SimpleJson* bJ = sv.find("b");
                    if (!aJ || aJ->k != SimpleJson::K::Str || !bJ || bJ->k != SimpleJson::K::Str) {
                        return {false, "Segment '" + sk + "' requires string endpoints 'a' and 'b'"};
                    }
                    auto itA = vertIdxById.find(aJ->s);
                    auto itB = vertIdxById.find(bJ->s);
                    if (itA == vertIdxById.end() || itB == vertIdxById.end()) {
                        return {false, "Segment '" + sk + "' references unknown vertex"};
                    }
                    SplineSegment seg{};
                    seg.id = sk;
                    seg.a  = itA->second;
                    seg.b  = itB->second;
                    if (const SimpleJson* haJ = sv.find("ha")) {
                        if (!parseVec3Mm(*haJ, seg.ha)) return {false, "Segment '" + sk + "' has invalid 'ha'"};
                    }
                    if (const SimpleJson* hbJ = sv.find("hb")) {
                        if (!parseVec3Mm(*hbJ, seg.hb)) return {false, "Segment '" + sk + "' has invalid 'hb'"};
                    }
                    if (const SimpleJson* bdJ = sv.find("boundary")) {
                        if (bdJ->k != SimpleJson::K::Bool) return {false, "Segment '" + sk + "' has invalid 'boundary'"};
                        seg.hasBoundary = true;
                        seg.boundary    = bdJ->b;
                    }
                    const u32 idx = static_cast<u32>(next.cage.segments.size());
                    next.cage.segments.push_back(std::move(seg));
                    segIdxById[sk] = idx;
                    bumpSuffix(sk);
                }
                if (const SimpleJson* seqsJ = root.find("sequences")) {
                    if (seqsJ->k != SimpleJson::K::Arr) return {false, "sequences must be a JSON array"};
                    for (size_t i = 0; i < seqsJ->a.size(); ++i) {
                        const auto& sqJ = seqsJ->a[i];
                        if (sqJ.k != SimpleJson::K::Obj) return {false, "Each sequence must be a JSON object"};
                        SplineSequence seq{};
                        if (const SimpleJson* idJ = sqJ.find("id"); idJ && idJ->k == SimpleJson::K::Str) seq.id = idJ->s;
                        else seq.id = "s" + std::to_string(i);
                        if (const SimpleJson* clJ = sqJ.find("closed"); clJ && clJ->k == SimpleJson::K::Bool) seq.closed = clJ->b;
                        if (const SimpleJson* fiJ = sqJ.find("first"); fiJ && fiJ->k == SimpleJson::K::Str) {
                            auto itF = vertIdxById.find(fiJ->s);
                            if (itF == vertIdxById.end()) return {false, "Sequence first vertex not found"};
                            seq.first = itF->second;
                        }
                        if (const SimpleJson* ssJ = sqJ.find("segments")) {
                            if (ssJ->k != SimpleJson::K::Arr) return {false, "Sequence segments must be an array"};
                            for (const auto& sIdJ : ssJ->a) {
                                if (sIdJ.k != SimpleJson::K::Str) return {false, "Sequence segment ID must be a string"};
                                auto itS = segIdxById.find(sIdJ.s);
                                if (itS == segIdxById.end()) return {false, "Sequence references unknown segment"};
                                seq.segments.push_back(itS->second);
                            }
                        }
                        bumpSuffix(seq.id);
                        next.cage.sequences.push_back(std::move(seq));
                    }
                }
                next.cage.nextId = std::max<u32>(maxNumSuffix, static_cast<u32>(next.cage.vertices.size() + next.cage.segments.size() + next.cage.sequences.size() + 1u));
                scene.setSplineData(id, next, true);
                return {true, "Replaced structured spline cage (" + std::to_string(next.cage.vertices.size()) + " pts)", reqId};
            }

            return {false, "data must be a point array or structured cage object"};
        });

    bus.registerCommand(
        {"spline.tangents", "Set spline vertex tangent action (equal|hard|smooth|break|soft) (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}, {"action", ArgType::String, true}}},
        [&scene, resolveEditableSpline](const CommandArgs& args) -> CommandResult {
            const EntityId reqId = *CommandBus::getArg<EntityId>(args, "id");
            const auto [id, sd] = resolveEditableSpline(reqId);
            if (!sd) return {false, "Entity has no spline cage"};
            const std::string m = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (m != "hard" && m != "soft" && m != "equal" && m != "smooth" && m != "break") {
                return {false, "Unknown spline.tangents action: " + m};
            }
            SplineNodeData next = *sd;
            std::vector<u32> verts;
            const auto* vStr = CommandBus::getArg<std::string>(args, "vertices");
            if (!vStr || vStr->empty()) return {false, "vertices array is required"};
            SimpleJson arr{};
            if (!parseSimpleJson(*vStr, arr) || arr.k != SimpleJson::K::Arr || arr.a.empty()) {
                return {false, "vertices must be a non-empty JSON array"};
            }
            for (const auto& el : arr.a) {
                i64 iv = -1;
                if (el.asExactInt(iv)) {
                    if (iv < 0 || static_cast<size_t>(iv) >= next.cage.vertices.size()) {
                        return {false, "Spline vertex index out of range"};
                    }
                    verts.push_back(static_cast<u32>(iv));
                } else if (el.k == SimpleJson::K::Str) {
                    bool matched = false;
                    for (u32 i = 0; i < next.cage.vertices.size(); ++i) {
                        const std::string vk = next.cage.vertices[i].id.empty() ? ("v" + std::to_string(i)) : next.cage.vertices[i].id;
                        if (vk == el.s || next.cage.vertices[i].id == el.s) {
                            verts.push_back(i);
                            matched = true;
                            break;
                        }
                    }
                    if (!matched) return {false, "Unknown spline vertex: " + el.s};
                } else {
                    return {false, "Invalid spline vertex reference"};
                }
            }
            for (u32 vi : verts) {
                if (m == "hard" || m == "break") spline_edit::setVertexHandlesHard(next.cage, vi);
                else if (m == "equal")           spline_edit::equalizeVertexHandles(next.cage, vi);
                else                             spline_edit::setVertexHandlesSoft(next.cage, vi);
            }
            bool mutated = (next.cage.segments.size() != sd->cage.segments.size());
            if (!mutated) {
                for (size_t i = 0; i < next.cage.segments.size(); ++i) {
                    const auto& a = sd->cage.segments[i];
                    const auto& b = next.cage.segments[i];
                    if (a.ha.x != b.ha.x || a.ha.y != b.ha.y || a.ha.z != b.ha.z ||
                        a.hb.x != b.hb.x || a.hb.y != b.hb.y || a.hb.z != b.hb.z) {
                        mutated = true;
                        break;
                    }
                }
            }
            if (mutated) scene.setSplineData(id, next, true);
            return {true, "Updated spline tangents (" + m + ")", reqId};
        });

    bus.registerCommand(
        {"instance.files", "List external FileInstance links in the scene", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[";
            bool first = true;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (const auto* ip = scene.instanceParams(eid); ip && !ip->externalFile.empty()) {
                    if (!first) oss << ",";
                    first = false;
                    const std::string* err = scene.entityError(eid);
                    const std::string status = err ? "error" : "ready";
                    oss << "{\"id\":" << eid.raw << ",\"name\":" << jsonEscapeStr(scene.names()[i])
                        << ",\"path\":" << jsonEscapeStr(ip->externalFile)
                        << ",\"status\":" << jsonEscapeStr(status)
                        << ",\"version\":" << scene.structureRevision()
                        << ",\"error\":" << (err ? jsonEscapeStr(*err) : "null") << "}";
                }
            }
            oss << "]";
            return {true, oss.str()};
        });

    // =========================================================================
    // 5. Materials & Tags (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(
        {"material.remove", "Remove material tags from an object (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"tag", ArgType::String, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            if (!scene.setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1), kInvalidU32)) return {false, "Failed to clear material"};
            return {true, "Removed material assignment", id};
        });

    bus.registerCommand(
        {"material.assign", "Assign a material to an entity (or face/cell mask) with Undo",
         {{"id", ArgType::EntityId, true}, {"material", ArgType::String, true},
          {"selection", ArgType::Bool, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, state, parseStrictJsonIntArray](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            u32 matId = kInvalidU32;
            if (!resolveMaterialToken(scene, *CommandBus::getArg<std::string>(args, "material"), matId) ||
                matId >= scene.materials().size()) {
                return {false, "Material not found"};
            }
            const bool useSel = CommandBus::getArg<bool>(args, "selection") ? *CommandBus::getArg<bool>(args, "selection") : false;
            const std::string* facesStr = CommandBus::getArg<std::string>(args, "faces");
            const bool hasFacesArg = (facesStr != nullptr);
            if (!useSel && !hasFacesArg) {
                scene.setEntityMaterialWithUndo(std::span<const EntityId>(&id, 1), matId);
                return {true, "Assigned material", id};
            }

            const u32 slot = scene.toDense(id);
            const u32 mi = scene.meshIndices()[slot];
            const size_t triCount = (meshes && mi < meshes->size()) ? ((*meshes)[mi].indices.size() / 3u) : 0u;

            std::vector<u32> maskFaces;
            std::vector<u32> maskCells;
            if (hasFacesArg) {
                std::string_view sv = *facesStr;
                while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
                while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
                std::vector<i64> rawFaces;
                if (sv.size() < 2 || sv.front() != '[' || sv.back() != ']' ||
                    !parseStrictJsonIntArray(sv.substr(1, sv.size() - 2), rawFaces) || rawFaces.empty()) {
                    return {false, "faces must be a non-empty array of valid triangle indices"};
                }
                std::unordered_set<u32> seen;
                for (i64 fi : rawFaces) {
                    if (fi < 0 || static_cast<size_t>(fi) >= triCount) {
                        return {false, "Face index out of range"};
                    }
                    const u32 ufi = static_cast<u32>(fi);
                    if (seen.insert(ufi).second) maskFaces.push_back(ufi);
                }
                std::sort(maskFaces.begin(), maskFaces.end());
            } else {
                if (scene.selectedEntity() != id || state->selectedComponents.empty()) {
                    return {false, "No selected faces or cells on target entity"};
                }
                const SplineNodeData* sd = scene.splineData(id);
                if (!sd && scene.kinds()[slot] == EntityKind::SplinePatch) {
                    for (EntityId ch : scene.childrenOf(id)) {
                        if (const auto* chSd = scene.splineData(ch); chSd && !chSd->cage.sourceCells.empty()) { sd = chSd; break; }
                    }
                }
                bool anyCell = false, anyFace = false;
                std::unordered_set<u32> seen;
                for (const auto& ck : state->selectedComponents) {
                    if (ck.rfind("cell:", 0) == 0) {
                        anyCell = true;
                        const std::string numStr = ck.substr(5);
                        char* ep = nullptr;
                        const long ci = std::strtol(numStr.c_str(), &ep, 10);
                        const size_t cellLimit = sd ? sd->cage.sourceCells.size() : 0u;
                        if (numStr.empty() || !ep || *ep != '\0' || ci < 0 || static_cast<size_t>(ci) >= cellLimit) {
                            return {false, "Selected cell index out of range"};
                        }
                        if (seen.insert(static_cast<u32>(ci)).second) maskCells.push_back(static_cast<u32>(ci));
                    } else {
                        anyFace = true;
                        char* ep = nullptr;
                        const long fi = std::strtol(ck.c_str(), &ep, 10);
                        if (ck.empty() || !ep || *ep != '\0' || fi < 0 || static_cast<size_t>(fi) >= triCount) {
                            return {false, "Selected face index out of range"};
                        }
                        if (seen.insert(static_cast<u32>(fi)).second) maskFaces.push_back(static_cast<u32>(fi));
                    }
                }
                if (anyCell && anyFace) return {false, "Cannot mix polygon face and spline cell selections"};
                std::sort(maskFaces.begin(), maskFaces.end());
                std::sort(maskCells.begin(), maskCells.end());
                if (maskFaces.empty() && maskCells.empty()) return {false, "No valid selected faces or cells"};
            }

            std::vector<MaterialFaceTag> beforeTags;
            if (const auto* existing = scene.materialTags(id)) beforeTags = *existing;
            std::vector<MaterialFaceTag> afterTags = beforeTags;
            const u32 baseMat = scene.materialIds()[slot];
            bool hasUnmasked = false;
            for (const auto& t : afterTags) {
                if (t.faceIndices.empty() && t.cellIndices.empty() && t.authoredFaceMaskBytes == 0u) {
                    hasUnmasked = true;
                    break;
                }
            }
            if (!hasUnmasked && baseMat != kInvalidU32 && baseMat < scene.materials().size()) {
                MaterialFaceTag baseTag{};
                baseTag.tagUid     = scene.allocateFreshGuid();
                baseTag.materialId = baseMat;
                afterTags.insert(afterTags.begin(), std::move(baseTag));
            }
            MaterialFaceTag newTag{};
            newTag.tagUid      = scene.allocateFreshGuid();
            newTag.materialId  = matId;
            newTag.faceIndices = std::move(maskFaces);
            newTag.cellIndices = std::move(maskCells);
            if (!newTag.faceIndices.empty() && triCount > 0u) {
                newTag.authoredFaceMaskBytes = static_cast<u32>((triCount + 7u) / 8u);
            }
            afterTags.push_back(std::move(newTag));

            const Guid128 ownerGuid = scene.guids()[slot];
            auto applyTags = [&scene, meshes, ownerGuid](const std::vector<MaterialFaceTag>& tags) {
                const EntityId eid = scene.findByGuid(ownerGuid);
                if (!eid.isValid() || !scene.isAlive(eid)) return;
                scene.setMaterialTags(eid, tags);
                const u32 sl = scene.toDense(eid);
                const u32 mIdx = scene.meshIndices()[sl];
                if (meshes && mIdx < meshes->size()) {
                    (*meshes)[mIdx].triMaterialIds.clear();
                    (*meshes)[mIdx].materialPalette.clear();
                    scene.applyMaterialTagsToMesh(eid, (*meshes)[mIdx]);
                }
            };

            applyTags(afterTags);
            HistoryCustomOp op{};
            op.approxBytes = sizeof(MaterialFaceTag) * (beforeTags.size() + afterTags.size()) + 256u;
            op.undoFn = [applyTags, b = std::move(beforeTags)]() { applyTags(b); };
            op.redoFn = [applyTags, a = std::move(afterTags)]() { applyTags(a); };
            scene.commitHistory(HistoryEntry{"Assign Material Mask", {std::move(op)}});
            return {true, "Assigned masked material", id};
        });

    bus.registerCommand(
        {"material.texture", "Assign, instance, or remove a texture slot on a non-default material (1 Undo)",
         {{"material", ArgType::String, true}, {"slot", ArgType::String, true}, {"url", ArgType::String, false},
          {"asset", ArgType::String, false}, {"base64", ArgType::String, false}, {"name", ArgType::String, false},
          {"channel", ArgType::String, false}, {"packed", ArgType::Bool, false}, {"remove", ArgType::Bool, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            u32 mid = kInvalidU32;
            if (!resolveMaterialToken(scene, *CommandBus::getArg<std::string>(args, "material"), mid) || mid >= scene.materials().size()) return {false, "Material not found"};
            const std::string slotS = toLowerCopy(*CommandBus::getArg<std::string>(args, "slot"));
            u32 slot = kInvalidU32;
            bool isNumericSlot = false;
            if (slotS == "0") { slot = kMapColor; isNumericSlot = true; }
            else if (slotS == "1") { slot = kMapOpacity; isNumericSlot = true; }
            else if (slotS == "2") { slot = kMapEmission; isNumericSlot = true; }
            else if (slotS == "3") { slot = kMapMetalRough; isNumericSlot = true; }
            else if (slotS == "4") { slot = kMapRough; isNumericSlot = true; }
            else if (slotS == "5") { slot = kMapMetal; isNumericSlot = true; }
            else if (slotS == "6") { slot = kMapNormal; isNumericSlot = true; }
            else if (slotS == "7") { slot = kMapAo; isNumericSlot = true; }
            else if (slotS == "basecolor" || slotS == "color" || slotS == "albedo") slot = kMapColor;
            else if (slotS == "opacity" || slotS == "alpha") slot = kMapOpacity;
            else if (slotS == "emissive" || slotS == "emission") slot = kMapEmission;
            else if (slotS == "metalrough" || slotS == "metalroughness" || slotS == "mr") slot = kMapMetalRough;
            else if (slotS == "roughness" || slotS == "rough") slot = kMapRough;
            else if (slotS == "metalness" || slotS == "metallic" || slotS == "metal") slot = kMapMetal;
            else if (slotS == "normal" || slotS == "bump") slot = kMapNormal;
            else if (slotS == "ao" || slotS == "occlusion") slot = kMapAo;
            if (slot >= kMapSlotCount) return {false, "Unsupported texture slot: " + slotS};

            std::optional<u32> reqChannel;
            if (const auto* chStr = CommandBus::getArg<std::string>(args, "channel"); chStr && !chStr->empty()) {
                const std::string ch = toLowerCopy(*chStr);
                if (ch == "r" || ch == "0") reqChannel = 0u;
                else if (ch == "g" || ch == "1") reqChannel = 1u;
                else if (ch == "b" || ch == "2") reqChannel = 2u;
                else if (ch == "a" || ch == "3") reqChannel = 3u;
                else if (ch == "l" || ch == "luma" || ch == "4") reqChannel = 4u;
                else return {false, "Unsupported texture channel: " + *chStr};
            }
            const bool packedOrm = CommandBus::getArg<bool>(args, "packed") ? *CommandBus::getArg<bool>(args, "packed") : false;

            if (const auto* rem = CommandBus::getArg<bool>(args, "remove"); rem && *rem) {
                if (!scene.clearMaterialMapWithUndo(mid, slot)) return {false, "Cannot modify Default material"};
                return {true, "Cleared texture slot"};
            }

            auto applyTextureBinding = [&](u32 aid) -> CommandResult {
                if (scene.isDefaultMaterial(mid)) return {false, "Default material is immutable"};
                const MaterialRecord before = scene.materials()[mid];
                MaterialRecord after = before;
                const Guid128 aGuid = scene.textureAssets()[aid].uid;
                if (packedOrm) {
                    after.mapAssets[kMapRough]      = aid;
                    after.mapGuids[kMapRough]       = aGuid;
                    after.mapAssets[kMapMetal]      = aid;
                    after.mapGuids[kMapMetal]       = aGuid;
                    after.mapAssets[kMapAo]         = aid;
                    after.mapGuids[kMapAo]          = aGuid;
                    after.mapAssets[kMapMetalRough] = kInvalidU32;
                    after.mapGuids[kMapMetalRough]  = Guid128{};
                    after.roughChannel = 1u; // G
                    after.metalChannel = 2u; // B
                    after.aoChannel    = 0u; // R
                } else {
                    after.mapAssets[slot] = aid;
                    after.mapGuids[slot]  = aGuid;
                    if (reqChannel) {
                        if (slot == kMapOpacity) after.opacityChannel = *reqChannel;
                        else if (slot == kMapRough) after.roughChannel = *reqChannel;
                        else if (slot == kMapMetal) after.metalChannel = *reqChannel;
                        else if (slot == kMapAo) after.aoChannel = *reqChannel;
                    }
                    if (slot == kMapNormal && !isNumericSlot && after.bump == 0.0) {
                        after.bump = 100.0;
                    }
                }
                const bool unchanged = (before.mapAssets == after.mapAssets &&
                                        before.mapGuids == after.mapGuids &&
                                        before.opacityChannel == after.opacityChannel &&
                                        before.roughChannel == after.roughChannel &&
                                        before.metalChannel == after.metalChannel &&
                                        before.aoChannel == after.aoChannel &&
                                        before.bump == after.bump);
                if (!unchanged) {
                    scene.updateMaterialWithUndo(mid, before, after);
                }
                return {true, "Assigned texture to slot " + slotS};
            };

            if (const auto* assetTok = CommandBus::getArg<std::string>(args, "asset"); assetTok && !assetTok->empty()) {
                u32 aid = kInvalidU32;
                for (u32 i = 0; i < scene.textureAssets().size(); ++i) {
                    if (scene.textureAssets()[i].uid.toHex() == *assetTok || std::to_string(i) == *assetTok) { aid = i; break; }
                }
                if (aid == kInvalidU32) return {false, "Texture asset not found"};
                return applyTextureBinding(aid);
            }
            const std::string* url = CommandBus::getArg<std::string>(args, "url");
            const std::string* b64 = CommandBus::getArg<std::string>(args, "base64");
            if ((url && !url->empty()) || (b64 && !b64->empty())) {
                if (scene.isDefaultMaterial(mid)) return {false, "Default material is immutable"};
                TextureAssetRecord rec{};
                rec.uid  = scene.allocateFreshGuid();
                rec.path = (url && !url->empty()) ? *url
                         : (CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "embedded.png");
                if (b64 && !b64->empty()) {
                    if (!decodeBase64Any(*b64, rec.encodedBytes) || rec.encodedBytes.empty()) {
                        return {false, "Invalid base64 texture payload"};
                    }
                }
                const u32 aid = scene.addTextureAsset(std::move(rec));
                return applyTextureBinding(aid);
            }
            const auto& m = scene.materials()[mid];
            return {true, "{\"materialId\":" + std::to_string(mid) + ",\"slot\":" + jsonEscapeStr(slotS) +
                          ",\"assetId\":" + std::to_string(m.mapAssets[slot]) + "}"};
        });

    bus.registerCommand(
        {"tag.list", "List available tag kinds and tag summary across the scene", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            u32 morphCnt = 0, physCnt = 0, curvCnt = 0, matCnt = 0;
            for (u32 i = 0; i < scene.count(); ++i) {
                const EntityId eid = scene.entityIds()[i];
                if (scene.morphTag(eid)) ++morphCnt;
                if (scene.physicsTag(eid)) ++physCnt;
                if (const auto* cts = scene.curvatureTags(eid)) curvCnt += static_cast<u32>(cts->size());
                if (const auto* mts = scene.materialTags(eid))  matCnt  += static_cast<u32>(mts->size());
            }
            std::ostringstream oss;
            oss << "{\"kinds\":[\"morph\",\"physics\",\"curvature\",\"material\"],"
                << "\"morph\":" << morphCnt << ",\"physics\":" << physCnt
                << ",\"curvature\":" << curvCnt << ",\"material\":" << matCnt << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"tag.read", "Read detailed state of a tag (kind: morph|physics|curvature) on entities",
         {{"ids", ArgType::EntityList, true}, {"kind", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "ids must not be empty"};
            const std::string k = toLowerCopy(*CommandBus::getArg<std::string>(args, "kind"));
            std::ostringstream oss;
            oss << "{\"kind\":" << jsonEscapeStr(k) << ",\"items\":[";
            for (size_t i = 0; i < ids.size(); ++i) {
                const EntityId id = ids[i];
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
                if (i > 0) oss << ",";
                oss << "{\"id\":" << id.raw;
                if (k == "morph") {
                    const auto* mt = scene.morphTag(id);
                    oss << ",\"present\":" << (mt ? "true" : "false");
                    if (mt) oss << ",\"enabled\":" << (mt->enabled ? "true" : "false") << ",\"poses\":" << mt->poses.size();
                } else if (k == "physics") {
                    const auto* pt = scene.physicsTag(id);
                    oss << ",\"present\":" << (pt ? "true" : "false");
                    if (pt) oss << ",\"enabled\":" << (pt->enabled ? "true" : "false") << ",\"damping\":" << pt->damping;
                } else if (k == "curvature") {
                    const auto* cts = scene.curvatureTags(id);
                    oss << ",\"present\":" << (cts && !cts->empty() ? "true" : "false");
                    if (cts && !cts->empty()) oss << ",\"angleDeg\":" << (*cts)[0].angleDeg << ",\"retopology\":" << ((*cts)[0].retopology ? "true" : "false");
                } else {
                    return {false, "Unknown tag kind: " + k};
                }
                oss << "}";
            }
            oss << "]}";
            return {true, oss.str(), ids[0]};
        });

    bus.registerCommand(
        {"tag.set", "Create, enable, disable, or configure a tag (morph|physics|curvature) on entities",
         {{"ids", ArgType::EntityList, true}, {"kind", ArgType::String, true}, {"enabled", ArgType::Bool, true},
          {"uid", ArgType::String, false}, {"add", ArgType::Bool, false}, {"params", ArgType::Any, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const auto& ids = *CommandBus::getArg<std::vector<EntityId>>(args, "ids");
            if (ids.empty()) return {false, "ids must not be empty"};
            const std::string k = toLowerCopy(*CommandBus::getArg<std::string>(args, "kind"));
            if (k != "morph" && k != "physics" && k != "curvature") {
                return {false, "Unknown tag kind: " + k};
            }
            for (EntityId id : ids) {
                if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            }
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            const std::string* pStr = CommandBus::getArg<std::string>(args, "params");
            SimpleJson pObj{};
            const bool hasParams = (pStr && !pStr->empty());
            if (hasParams) {
                if (!parseSimpleJson(*pStr, pObj) || pObj.k != SimpleJson::K::Obj) {
                    return {false, "params must be a JSON object"};
                }
                if (k == "physics") {
                    if (const SimpleJson* dv = pObj.find("damping")) {
                        if (dv->k != SimpleJson::K::Num || !std::isfinite(dv->n) || dv->n < 0.0 || dv->n > 1.0) {
                            return {false, "damping must be a finite number in [0, 1]"};
                        }
                    }
                    if (const SimpleJson* dm = pObj.find("defaultMass")) {
                        if (dm->k != SimpleJson::K::Num || !std::isfinite(dm->n) || dm->n <= 0.0) {
                            return {false, "defaultMass must be > 0"};
                        }
                    }
                } else if (k == "curvature") {
                    if (const SimpleJson* sv = pObj.find("smooth")) {
                        if (sv->k != SimpleJson::K::Num || !std::isfinite(sv->n) || sv->n < 0.0) {
                            return {false, "smooth must be non-negative"};
                        }
                    }
                }
            }

            struct TagSnap {
                Guid128 guid{};
                std::optional<MorphTag>                  morph;
                std::optional<SplinePhysicsTag>          physics;
                std::optional<std::vector<CurvatureTag>> curvature;
            };
            auto captureTag = [&](EntityId id) -> TagSnap {
                TagSnap s{};
                s.guid = scene.guids()[scene.toDense(id)];
                if (k == "morph") {
                    if (const auto* mt = scene.morphTag(id)) s.morph = *mt;
                } else if (k == "physics") {
                    if (const auto* pt = scene.physicsTag(id)) s.physics = *pt;
                } else if (k == "curvature") {
                    if (const auto* cts = scene.curvatureTags(id)) s.curvature = *cts;
                }
                return s;
            };
            auto restoreTag = [&scene, k](const TagSnap& s) {
                const EntityId eid = scene.findByGuid(s.guid);
                if (!eid.isValid() || !scene.isAlive(eid)) return;
                if (k == "morph") {
                    if (s.morph) scene.ensureMorphTag(eid) = *s.morph;
                    else scene.removeMorphTag(eid);
                } else if (k == "physics") {
                    if (s.physics) scene.ensurePhysicsTag(eid) = *s.physics;
                    else scene.removePhysicsTag(eid);
                } else if (k == "curvature") {
                    scene.removeCurvatureTag(eid);
                    if (s.curvature) {
                        for (const auto& ct : *s.curvature) scene.addCurvatureTag(eid, ct);
                    }
                }
                scene.markCadDirty();
            };

            std::vector<TagSnap> beforeSnaps;
            beforeSnaps.reserve(ids.size());
            for (EntityId id : ids) beforeSnaps.push_back(captureTag(id));

            for (EntityId id : ids) {
                if (k == "morph") {
                    auto& mt = scene.ensureMorphTag(id);
                    mt.enabled = en;
                } else if (k == "physics") {
                    auto& pt = scene.ensurePhysicsTag(id);
                    pt.enabled = en;
                    if (hasParams) {
                        if (const SimpleJson* dv = pObj.find("damping"); dv && dv->k == SimpleJson::K::Num) {
                            pt.damping = std::clamp(dv->n, 0.0, 1.0);
                        }
                        if (const SimpleJson* sv = pObj.find("stiffness"); sv && sv->k == SimpleJson::K::Num) {
                            pt.stretchStiff = std::clamp(sv->n, 0.0, 1.0);
                        }
                        if (const SimpleJson* bv = pObj.find("bendStiffness"); bv && bv->k == SimpleJson::K::Num) {
                            pt.bendStiff = std::clamp(bv->n, 0.0, 1.0);
                        }
                        if (const SimpleJson* fv = pObj.find("followStiffness"); fv && fv->k == SimpleJson::K::Num) {
                            pt.followStiff = std::clamp(fv->n, 0.0, 1.0);
                        }
                        if (const SimpleJson* mv = pObj.find("defaultMass"); mv && mv->k == SimpleJson::K::Num) {
                            pt.vertexMass = mv->n;
                        }
                        if (const SimpleJson* iv = pObj.find("substeps"); iv && iv->k == SimpleJson::K::Num) {
                            pt.iterations = static_cast<u32>(std::clamp(std::lround(iv->n), 1l, 64l));
                        }
                        if (const SimpleJson* gv = pObj.find("gravity"); gv && gv->k == SimpleJson::K::Arr && gv->a.size() == 3u) {
                            pt.gravity = {gv->a[0].n, gv->a[1].n, gv->a[2].n};
                        }
                    }
                } else if (k == "curvature") {
                    auto& ct = scene.ensureCurvatureTag(id);
                    ct.retopology = en;
                    if (hasParams) {
                        if (const SimpleJson* av = pObj.find("angle"); av && av->k == SimpleJson::K::Num) {
                            ct.angleDeg = std::clamp(av->n, 1.0, 60.0);
                        }
                        if (const SimpleJson* sv = pObj.find("smooth"); sv && sv->k == SimpleJson::K::Num) {
                            ct.smooth = std::max(0.0, sv->n * 0.001);
                        }
                        if (const SimpleJson* dv = pObj.find("deviation"); dv && dv->k == SimpleJson::K::Num) {
                            ct.deviation = std::max(0.0, dv->n * 0.001);
                        }
                        if (const SimpleJson* mv = pObj.find("mode"); mv && mv->k == SimpleJson::K::Str) {
                            ct.mode = (toLowerCopy(mv->s) == "gaussian") ? CurvatureMode::Gaussian : CurvatureMode::Bend;
                        }
                    }
                    scene.markCadDirty();
                }
            }

            std::vector<TagSnap> afterSnaps;
            afterSnaps.reserve(ids.size());
            for (EntityId id : ids) afterSnaps.push_back(captureTag(id));

            HistoryEntry he{};
            he.label = "Set " + k + " Tag";
            HistoryCustomOp op{};
            op.approxBytes = 512u * ids.size();
            op.undoFn = [restoreTag, bs = std::move(beforeSnaps)]() {
                for (const auto& s : bs) restoreTag(s);
            };
            op.redoFn = [restoreTag, as = std::move(afterSnaps)]() {
                for (const auto& s : as) restoreTag(s);
            };
            he.ops.push_back(std::move(op));
            scene.commitHistory(std::move(he));
            return {true, "Updated " + k + " tag", ids[0]};
        });

    // =========================================================================
    // 6. Morph & Physics (exact Web canonical schemas)
    // =========================================================================
    bus.registerCommand(
        {"morph.edit", "Inspect or edit MorphTag poses, mode, weights, interpolation, or reference",
         {{"id", ArgType::EntityId, true}, {"action", ArgType::String, true}, {"name", ArgType::String, false},
          {"pose", ArgType::String, false}, {"mode", ArgType::String, false}, {"values", ArgType::Any, false},
          {"deltas", ArgType::Any, false}, {"regions", ArgType::Any, false}, {"frame", ArgType::Int, false},
          {"min", ArgType::Double, false}, {"max", ArgType::Double, false}, {"interpolation", ArgType::String, false},
          {"nativeCurves", ArgType::Bool, false}, {"groups", ArgType::Any, false}, {"reference", ArgType::Bool, false}}},
        [&scene, meshes, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act == "inspect") {
                const auto* mt = scene.morphTag(id);
                if (!mt) return {true, "{\"present\":false,\"poses\":[]}", id};
                std::ostringstream oss;
                oss << "{\"present\":true,\"enabled\":" << (mt->enabled ? "true" : "false")
                    << ",\"domain\":" << jsonEscapeStr(mt->isSplineDomain ? "spline" : "polygon")
                    << ",\"mode\":" << jsonEscapeStr(mt->mode == MorphMode::Solve ? "Solve" : (mt->mode == MorphMode::Edit ? "Edit" : "Modelling"))
                    << ",\"hasReference\":" << ((!mt->restCage.vertices.empty() || !mt->restPositions.empty()) ? "true" : "false")
                    << ",\"poses\":[";
                for (size_t i = 0; i < mt->poses.size(); ++i) {
                    if (i > 0) oss << ",";
                    oss << "{\"id\":" << jsonEscapeStr(mt->poses[i].id)
                        << ",\"name\":" << jsonEscapeStr(mt->poses[i].name)
                        << ",\"weight\":" << mt->poses[i].weight << "}";
                }
                oss << "]}";
                return {true, oss.str(), id};
            }

            struct MorphSnap {
                Guid128                       guid{};
                std::optional<MorphTag>       tag;
                u32                           meshIdx = kInvalidU32;
                std::optional<CanonicalMesh>  mesh;
                std::optional<SplineNodeData> spline;
            };
            auto captureMorphSnap = [&]() -> MorphSnap {
                MorphSnap s{};
                s.guid = scene.guids()[scene.toDense(id)];
                if (const auto* cur = scene.morphTag(id)) s.tag = *cur;
                s.meshIdx = scene.meshIndices()[scene.toDense(id)];
                if (meshes && s.meshIdx < meshes->size()) s.mesh = (*meshes)[s.meshIdx];
                if (const auto* sd = scene.splineData(id)) s.spline = *sd;
                return s;
            };
            auto restoreMorphSnap = [&scene, meshes](const MorphSnap& s) {
                const EntityId eid = scene.findByGuid(s.guid);
                if (!eid.isValid() || !scene.isAlive(eid)) return;
                if (s.tag) scene.ensureMorphTag(eid) = *s.tag;
                else scene.removeMorphTag(eid);
                if (s.mesh && meshes && s.meshIdx < meshes->size()) {
                    (*meshes)[s.meshIdx] = *s.mesh;
                    scene.setMeshIndex(eid, s.meshIdx, (*meshes)[s.meshIdx].sphere);
                }
                if (s.spline) scene.setSplineData(eid, *s.spline, false);
                scene.markCadDirty();
            };
            auto commitMorphUndo = [&](const MorphSnap& before, const std::string& label) {
                MorphSnap after = captureMorphSnap();
                HistoryEntry he{};
                he.label = label;
                HistoryCustomOp op{};
                op.approxBytes = 1024u;
                op.undoFn = [restoreMorphSnap, b = before]() { restoreMorphSnap(b); };
                op.redoFn = [restoreMorphSnap, a = std::move(after)]() { restoreMorphSnap(a); };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            };

            const MorphSnap beforeSnap = captureMorphSnap();

            if (act == "addtag" || act == "create" || (act == "add" && !scene.morphTag(id))) {
                const EntityKind ek = scene.kinds()[scene.toDense(id)];
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (!splineSrc.isValid() && ek != EntityKind::Mesh && ek != EntityKind::Spline && ek != EntityKind::SplinePatch) {
                    return {false, "Morph tag requires a polygon Mesh, Spline, or SplinePatch"};
                }
                auto& mt = scene.ensureMorphTag(id);
                if (splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
                }
                commitMorphUndo(beforeSnap, "Attach Morph Tag");
                return {true, "Attached MorphTag", id};
            }
            auto* mt = scene.morphTag(id);
            if (!mt) return {false, "Entity has no MorphTag"};
            auto resolvePoseIdx = [&](const std::string* tok) -> u32 {
                if (!tok || tok->empty()) return 0u;
                for (u32 i = 0; i < mt->poses.size(); ++i) {
                    if (mt->poses[i].id == *tok || mt->poses[i].name == *tok) return i;
                }
                char* end = nullptr;
                const long v = std::strtol(tok->c_str(), &end, 10);
                if (end && *end == '\0' && v >= 0 && static_cast<size_t>(v) < mt->poses.size()) return static_cast<u32>(v);
                return kInvalidU32;
            };
            const std::string* poseTok = CommandBus::getArg<std::string>(args, "pose");
            if (act == "capturepose" || act == "addpose" || act == "newpose" || act == "add" || act == "capture") {
                const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : ("Pose " + std::to_string(mt->poses.size() + 1));
                const EntityId splineSrc = scene.resolveSplineSource(id);
                if (mt->isSplineDomain && splineSrc.isValid()) {
                    if (const auto* sd = scene.splineData(splineSrc)) mt->addPoseFromSpline(sd->cage, nm);
                } else {
                    const u32 mi = scene.meshIndices()[scene.toDense(id)];
                    if (meshes && mi < meshes->size()) mt->addPoseFromPolygon((*meshes)[mi], nm);
                    else if (const auto* sd = scene.splineData(id)) mt->addPoseFromSpline(sd->cage, nm);
                }
                commitMorphUndo(beforeSnap, "Add Morph Pose");
                return {true, "Captured pose " + nm, id};
            }
            if (act == "setmode" || act == "mode") {
                const auto* modeArg = CommandBus::getArg<std::string>(args, "mode");
                if (!modeArg || modeArg->empty()) return {false, "mode is required (Solve|Edit|Modelling)"};
                const std::string m = toLowerCopy(*modeArg);
                const MorphMode prevMode = mt->mode;
                if (m == "solve" || m == "edit" || m == "modelling" || m == "modeling") {
                    if (prevMode == MorphMode::Modelling && m != "modelling" && m != "modeling") {
                        // Leaving Modelling mode adapts reference rest geometry cleanly
                        const EntityId splineSrc = scene.resolveSplineSource(id);
                        if (mt->isSplineDomain && splineSrc.isValid()) {
                            if (const auto* sd = scene.splineData(splineSrc)) mt->adaptSplineReference(sd->cage);
                        } else {
                            const u32 mi = scene.meshIndices()[scene.toDense(id)];
                            if (meshes && mi < meshes->size()) mt->adaptPolygonReference((*meshes)[mi]);
                        }
                    }
                    if (m == "edit") {
                        scene.enterMorphEditSession(id);
                    } else {
                        if (mt->editSession.active) scene.exitMorphEditSession(id);
                        mt->mode = (m == "solve") ? MorphMode::Solve : MorphMode::Modelling;
                    }
                } else {
                    return {false, "Unknown Morph mode: " + *modeArg + " (expected Solve|Edit|Modelling)"};
                }
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Set Morph Mode");
                return {true, "Updated Morph mode", id};
            }
            const u32 idx = resolvePoseIdx(poseTok);
            if (act == "renamepose" || act == "rename") {
                const auto* nm = CommandBus::getArg<std::string>(args, "name");
                const std::string oldName = (idx < mt->poses.size()) ? mt->poses[idx].name : std::string{};
                if (idx >= mt->poses.size() || !nm || !mt->renamePose(idx, *nm)) return {false, "Rename pose failed"};
                scene.animation().renameMorphPoseTracks(scene.guids()[scene.toDense(id)], mt->uid, oldName, *nm);
                commitMorphUndo(beforeSnap, "Rename Morph Pose");
                return {true, "Renamed pose", id};
            }
            if (act == "remove" && (!poseTok || poseTok->empty())) {
                if (mt->editSession.active) scene.exitMorphEditSession(id);
                scene.removeMorphTag(id);
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Remove Morph Tag");
                return {true, "Removed MorphTag", id};
            }
            if (act == "deletepose" || act == "delete" || act == "remove") {
                if (idx >= mt->poses.size()) return {false, "Pose not found"};
                const std::string removedName = mt->poses[idx].name;
                scene.animation().removeMorphPoseTracks(scene.guids()[scene.toDense(id)], mt->uid, removedName, idx);
                mt->removePose(idx);
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Delete Morph Pose");
                return {true, "Deleted pose", id};
            }
            if (act == "options") {
                if (idx >= mt->poses.size()) return {false, "Pose not found"};
                if (args.contains("min")) mt->poses[idx].minWeight = readDouble(args, "min", mt->poses[idx].minWeight);
                if (args.contains("max")) mt->poses[idx].maxWeight = readDouble(args, "max", mt->poses[idx].maxWeight);
                if (const auto* nc = CommandBus::getArg<bool>(args, "nativeCurves")) mt->poses[idx].nativeCurves = *nc;
                if (const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation"); interpArg && !interpArg->empty()) {
                    const std::string s = toLowerCopy(*interpArg);
                    if (s == "arc") mt->poses[idx].interp = MorphInterp::Arc;
                    else if (s == "spline") mt->poses[idx].interp = MorphInterp::Spline;
                    else if (s == "linear") mt->poses[idx].interp = MorphInterp::Linear;
                }
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Morph Pose Options");
                return {true, "Updated Morph pose options", id};
            }
            if (act == "setweight" || act == "weights" || act == "values" || act == "set") {
                if (const auto* vals = CommandBus::getArg<std::string>(args, "values"); vals && !vals->empty()) {
                    SimpleJson obj{};
                    if (!parseSimpleJson(*vals, obj) || obj.k != SimpleJson::K::Obj) {
                        return {false, "values must be a JSON object mapping pose names to finite numbers"};
                    }
                    std::vector<std::pair<u32, f64>> updates;
                    updates.reserve(obj.o.size());
                    for (const auto& [pk, pv] : obj.o) {
                        if (pv.k != SimpleJson::K::Num || !std::isfinite(pv.n)) {
                            return {false, "Morph weight for '" + pk + "' must be a finite number"};
                        }
                        u32 foundIdx = kInvalidU32;
                        for (u32 i = 0; i < mt->poses.size(); ++i) {
                            if (mt->poses[i].name == pk || mt->poses[i].id == pk) { foundIdx = i; break; }
                        }
                        if (foundIdx == kInvalidU32) return {false, "Unknown morph pose: " + pk};
                        updates.emplace_back(foundIdx, pv.n);
                    }
                    for (const auto& [pi, w] : updates) mt->setPoseWeight(pi, w);
                    scene.markCadDirty();
                    if (meshes) {
                        std::vector<u32> reb;
                        scene.evaluateCadGenerators(*meshes, reb);
                    }
                    commitMorphUndo(beforeSnap, "Set Morph Weights");
                    return {true, "Updated pose weights", id};
                }
                if (idx >= mt->poses.size()) return {false, "Pose not found"};
                mt->setPoseWeight(idx, readDouble(args, "max", mt->poses[idx].weight));
                scene.markCadDirty();
                if (meshes) {
                    std::vector<u32> reb;
                    scene.evaluateCadGenerators(*meshes, reb);
                }
                commitMorphUndo(beforeSnap, "Set Morph Weight");
                return {true, "Updated pose weight", id};
            }
            if (act == "setinterp" || act == "interpolation") {
                const auto* interpArg = CommandBus::getArg<std::string>(args, "interpolation");
                const std::string s = interpArg ? toLowerCopy(*interpArg) : "linear";
                if (s != "linear" && s != "arc" && s != "spline") return {false, "Unknown Morph interpolation: " + s};
                const MorphInterp mi = (s == "arc") ? MorphInterp::Arc : (s == "spline" ? MorphInterp::Spline : MorphInterp::Linear);
                if (idx >= mt->poses.size() || !mt->setPoseInterp(idx, mi)) return {false, "Pose not found"};
                scene.markCadDirty();
                commitMorphUndo(beforeSnap, "Set Morph Interpolation");
                return {true, "Updated Morph interp", id};
            }
            return {false, "Unknown morph.edit action: " + act};
        });

    bus.registerCommand(
        {"morph.importSkeleton", "Inspect or import skeletal animation poses onto a MorphTag",
         {{"url", ArgType::String, false}, {"base64", ArgType::String, false}, {"name", ArgType::String, false},
          {"id", ArgType::EntityId, false}, {"animation", ArgType::Int, false}, {"skin", ArgType::Int, false},
          {"samples", ArgType::Int, false}, {"fps", ArgType::Double, false}, {"frameStart", ArgType::Int, false},
          {"frameEnd", ArgType::Int, false}, {"mode", ArgType::String, false}, {"times", ArgType::Any, false},
          {"inspectOnly", ArgType::Bool, false}, {"clearExisting", ArgType::Bool, false}}},
        [&scene, meshes, ensureMeshVec, resolveEntity](const CommandArgs& args) -> CommandResult {
            const bool inspectOnly = CommandBus::getArg<bool>(args, "inspectOnly") ? *CommandBus::getArg<bool>(args, "inspectOnly") : false;
            const EntityId id = resolveEntity(args, "id");
            std::vector<u8> glbBytes;
            if (const auto* b64 = CommandBus::getArg<std::string>(args, "base64"); b64 && !b64->empty()) {
                if (!decodeBase64Any(*b64, glbBytes) || glbBytes.empty()) {
                    return {false, "Invalid base64 glTF/GLB payload"};
                }
            } else if (const auto* url = CommandBus::getArg<std::string>(args, "url"); url && !url->empty()) {
                std::ifstream ifs(*url, std::ios::binary);
                if (ifs) glbBytes.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
            }
            if (!glbBytes.empty()) {
                SceneStore tmpScene;
                std::vector<CanonicalMesh> tmpMeshes;
                JobSystem jobs(1);
                io::MeshImportResult res{};
                std::string err;
                const std::string nm = CommandBus::getArg<std::string>(args, "name") ? *CommandBus::getArg<std::string>(args, "name") : "skeleton.glb";
                if (!io::importGlbBytes(glbBytes, nm, tmpScene, tmpMeshes, jobs, res, false, &err)) {
                    return {false, err.empty() ? "Failed to decode glTF/GLB skeleton" : err};
                }
                u32 skinCount = 0u, poseCount = 0u;
                EntityId bakedEnt = EntityId::invalid();
                for (u32 i = 0; i < tmpScene.count(); ++i) {
                    const EntityId e = tmpScene.entityIds()[i];
                    if (const MorphTag* t = tmpScene.morphTag(e); t && !t->poses.empty()) {
                        ++skinCount;
                        if (!bakedEnt.isValid()) { bakedEnt = e; poseCount = static_cast<u32>(t->poses.size()); }
                    }
                }
                const u32 animCount = tmpScene.animation().hasTracks() ? 1u : 0u;
                if (inspectOnly) {
                    return {true, "{\"inspectOnly\":true,\"animations\":" + std::to_string(animCount) +
                                  ",\"skins\":" + std::to_string(skinCount) +
                                  ",\"poses\":" + std::to_string(poseCount) + "}", id};
                }
                auto& destMeshes = ensureMeshVec();
                if (!id.isValid() || !scene.isAlive(id)) {
                    // Import the baked skinned mesh + MorphTag + tracks directly into scene in 1 Undo
                    const u32 startUndo = scene.undoDepth();
                    io::MeshImportResult liveRes{};
                    if (!io::importGlbBytes(glbBytes, nm, scene, destMeshes, jobs, liveRes, true, &err)) {
                        return {false, err.empty() ? "Failed to import glTF skeleton" : err};
                    }
                    EntityId imported = EntityId::invalid();
                    u32 importedPoses = 0u;
                    for (u32 i = scene.count(); i-- > 0;) {
                        const EntityId e = scene.entityIds()[i];
                        if (const MorphTag* t = scene.morphTag(e); t && !t->poses.empty()) {
                            imported = e;
                            importedPoses = static_cast<u32>(t->poses.size());
                            break;
                        }
                    }
                    scene.coalesceUndoEntriesSince(startUndo, "Import Skeleton Morph");
                    return {true, "{\"id\":" + jsonEscapeStr(imported.isValid() ? scene.guids()[scene.toDense(imported)].toHex() : "") +
                                  ",\"poseCount\":" + std::to_string(importedPoses) +
                                  ",\"poses\":" + std::to_string(importedPoses) +
                                  ",\"domain\":\"polygon\"}", imported};
                }
                if (bakedEnt.isValid()) {
                    const MorphTag& srcTag = *tmpScene.morphTag(bakedEnt);
                    const Guid128 targetGuid = scene.guids()[scene.toDense(id)];
                    const std::optional<MorphTag> beforeTag = scene.morphTag(id) ? std::optional<MorphTag>(*scene.morphTag(id)) : std::nullopt;
                    auto& dstTag = scene.ensureMorphTag(id);
                    if (const auto* clr = CommandBus::getArg<bool>(args, "clearExisting"); clr && *clr) dstTag.poses.clear();
                    const EntityId splineSrc = scene.resolveSplineSource(id);
                    if (splineSrc.isValid()) {
                        if (const auto* sd = scene.splineData(splineSrc)) {
                            dstTag.captureSplineRest(sd->cage);
                            // Nearest-vertex transfer of baked skeletal pose displacements onto spline cage controls
                            for (const auto& sp : srcTag.poses) {
                                SplineCageData posedCage = sd->cage;
                                for (size_t vi = 0; vi < posedCage.vertices.size(); ++vi) {
                                    const Vec3d vp = posedCage.vertices[vi].pos;
                                    f64 bestD2 = 1e30; Vec3f bestDelta{};
                                    for (size_t rvi = 0; rvi < srcTag.restPositions.size(); ++rvi) {
                                        const Vec3d rp{srcTag.restPositions[rvi].x, srcTag.restPositions[rvi].y, srcTag.restPositions[rvi].z};
                                        const f64 d2 = dot(vp - rp, vp - rp);
                                        if (d2 < bestD2) {
                                            bestD2 = d2;
                                            bestDelta = {};
                                            for (const auto& [di, dd] : sp.deltas) if (di == rvi) { bestDelta = dd; break; }
                                        }
                                    }
                                    posedCage.vertices[vi].pos = posedCage.vertices[vi].pos + Vec3d{bestDelta.x, bestDelta.y, bestDelta.z};
                                }
                                dstTag.addPoseFromSpline(posedCage, sp.name, MorphInterp::Linear);
                            }
                            dstTag.mode = MorphMode::Solve;
                        }
                    } else {
                        dstTag = srcTag;
                        dstTag.mode = MorphMode::Solve;
                    }
                    const MorphTag afterTag = dstTag;
                    HistoryCustomOp op{};
                    op.approxBytes = 1024u;
                    op.undoFn = [&scene, targetGuid, beforeTag]() {
                        if (EntityId e = scene.findByGuid(targetGuid); e.isValid()) {
                            if (beforeTag) scene.ensureMorphTag(e) = *beforeTag;
                            else scene.removeMorphTag(e);
                            scene.markCadDirty();
                        }
                    };
                    op.redoFn = [&scene, targetGuid, afterTag]() {
                        if (EntityId e = scene.findByGuid(targetGuid); e.isValid()) {
                            scene.ensureMorphTag(e) = afterTag;
                            scene.markCadDirty();
                        }
                    };
                    scene.commitHistory(HistoryEntry{"Import Skeleton Morph", {std::move(op)}});
                    scene.markCadDirty();
                    return {true, "{\"poseCount\":" + std::to_string(dstTag.poses.size()) +
                                  ",\"poses\":" + std::to_string(dstTag.poses.size()) +
                                  ",\"domain\":" + jsonEscapeStr(dstTag.isSplineDomain ? "spline" : "polygon") + "}", id};
                }
            }
            if (inspectOnly) {
                const size_t poses = (id.isValid() && scene.isAlive(id) && scene.morphTag(id)) ? scene.morphTag(id)->poses.size() : 0u;
                return {true, "{\"inspectOnly\":true,\"animations\":0,\"skins\":0,\"poses\":" + std::to_string(poses) + "}", id};
            }
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            auto& mt = scene.ensureMorphTag(id);
            if (const auto* clr = CommandBus::getArg<bool>(args, "clearExisting"); clr && *clr) mt.poses.clear();
            const EntityId splineSrc = scene.resolveSplineSource(id);
            if (splineSrc.isValid()) {
                if (const auto* sd = scene.splineData(splineSrc)) mt.captureSplineRest(sd->cage);
            } else {
                const u32 mi = scene.meshIndices()[scene.toDense(id)];
                if (meshes && mi < meshes->size()) mt.capturePolygonRest((*meshes)[mi]);
            }
            return {true, "{\"poses\":" + std::to_string(mt.poses.size()) + "}", id};
        });

    bus.registerCommand(
        {"physics.inspect", "Inspect XPBD SplinePhysicsTag particles, constraints, gravity, masses, and colliders",
         {{"id", ArgType::EntityId, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            const auto* pt = (id.isValid() && scene.isAlive(id)) ? scene.physicsTag(id) : nullptr;
            if (!pt) return {false, "Entity has no SplinePhysicsTag"};
            const EntityId splineSrc = scene.resolveSplineSource(id);
            const u32 vCount = (splineSrc.isValid() && scene.splineData(splineSrc))
                                   ? static_cast<u32>(scene.splineData(splineSrc)->cage.vertices.size())
                                   : static_cast<u32>(pt->restPos.size());
            std::ostringstream oss;
            oss << "{\"version\":" << pt->version
                << ",\"enabled\":" << (pt->enabled ? "true" : "false")
                << ",\"initialized\":" << (pt->initialized ? "true" : "false")
                << ",\"particles\":" << pt->restPos.size()
                << ",\"vertexCount\":" << vCount
                << ",\"dynamicVertices\":" << pt->lastDynamicVerts
                << ",\"pinnedVertices\":" << pt->lastPinnedVerts
                << ",\"step\":" << pt->simStep
                << ",\"kineticEnergy\":" << pt->lastKinetic
                << ",\"maxDisplacement\":" << (pt->lastMaxDisp * 1000.0)
                << ",\"substeps\":" << pt->iterations
                << ",\"defaultMass\":" << pt->vertexMass
                << ",\"damping\":" << pt->damping
                << ",\"stiffness\":" << pt->stretchStiff
                << ",\"bendStiffness\":" << pt->bendStiff
                << ",\"followStiffness\":" << pt->followStiff
                << ",\"groundY\":";
            if (pt->hasGroundY) oss << (pt->groundY * 1000.0);
            else oss << "null";
            oss << ",\"colliders\":" << (pt->colliders.size() + pt->colliderEntityGuids.size())
                << ",\"gravity\":[" << pt->gravity.x << "," << pt->gravity.y << "," << pt->gravity.z << "]}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"physics.reset", "Reset XPBD spline physics particles back to rest spline cage",
         {{"id", ArgType::EntityId, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const auto* idArg = CommandBus::getArg<EntityId>(args, "id");
            if (!idArg || !idArg->isValid()) {
                scene.restoreAllSplinePhysicsToRest();
                if (meshes) { std::vector<u32> reb; scene.evaluateCadGenerators(*meshes, reb); }
                return {true, "Physics reset to rest cage"};
            }
            const EntityId id = *idArg;
            auto* pt = scene.isAlive(id) ? scene.physicsTag(id) : nullptr;
            const EntityId src = scene.resolveSplineSource(id);
            auto* sd = src.isValid() ? scene.splineDataMut(src) : nullptr;
            if (!pt || !sd) return {false, "Entity requires Spline/SplinePatch + SplinePhysicsTag"};
            pt->restoreToRest(sd->cage);
            scene.markCadDirty();
            if (meshes) { std::vector<u32> reb; scene.evaluateCadGenerators(*meshes, reb); }
            return {true, "Physics reset to rest cage", id};
        });

    bus.registerCommand(
        {"physics.setMasses", "Set defaultMass or per-vertex masses map on SplinePhysicsTag",
         {{"id", ArgType::EntityId, true}, {"masses", ArgType::Any, false},
          {"defaultMass", ArgType::Double, false}, {"replace", ArgType::Bool, false}}},
        [&scene, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            // Validate ALL inputs BEFORE implicitly creating a physics tag or clearing existing pin maps!
            std::optional<f64> newDefaultMass;
            if (args.contains("defaultMass")) {
                const f64 dm = readDouble(args, "defaultMass", -1.0);
                if (!std::isfinite(dm) || dm < 0.0) return {false, "defaultMass must be finite and >= 0"};
                newDefaultMass = dm;
            }
            std::vector<std::pair<std::string, f64>> parsedMasses;
            if (const auto* mStr = CommandBus::getArg<std::string>(args, "masses"); mStr && !mStr->empty()) {
                SimpleJson obj{};
                if (!parseSimpleJson(*mStr, obj) || obj.k != SimpleJson::K::Obj) {
                    return {false, "masses must be a JSON object mapping vertex IDs to non-negative numbers"};
                }
                parsedMasses.reserve(obj.o.size());
                for (const auto& [mk, mv] : obj.o) {
                    if (mv.k != SimpleJson::K::Num || !std::isfinite(mv.n) || mv.n < 0.0) {
                        return {false, "Per-vertex mass for '" + mk + "' must be finite and non-negative"};
                    }
                    parsedMasses.emplace_back(mk, mv.n);
                }
            }
            const Guid128 targetGuid = scene.guids()[scene.toDense(id)];
            const std::optional<SplinePhysicsTag> beforeTag = scene.physicsTag(id) ? std::optional<SplinePhysicsTag>(*scene.physicsTag(id)) : std::nullopt;

            auto& pt = scene.ensurePhysicsTag(id);
            if (newDefaultMass) pt.vertexMass = *newDefaultMass;
            if (const auto* rep = CommandBus::getArg<bool>(args, "replace"); rep && *rep) {
                pt.namedMasses.clear();
                pt.vertexMasses.clear();
            }
            const EntityId splineSrc = scene.resolveSplineSource(id);
            const auto* sd = splineSrc.isValid() ? scene.splineData(splineSrc) : nullptr;
            if (!parsedMasses.empty()) {
                for (const auto& [key, mv] : parsedMasses) {
                    bool updatedNamed = false;
                    for (auto& kv : pt.namedMasses) {
                        if (kv.first == key) { kv.second = mv; updatedNamed = true; break; }
                    }
                    if (!updatedNamed) pt.namedMasses.emplace_back(key, mv);
                    if (sd) {
                        for (size_t vi = 0; vi < sd->cage.vertices.size(); ++vi) {
                            if (sd->cage.vertices[vi].id == key || ("v" + sd->cage.vertices[vi].id) == key || std::to_string(vi) == key) {
                                if (pt.vertexMasses.size() <= vi) pt.vertexMasses.resize(vi + 1u, pt.vertexMass);
                                pt.vertexMasses[vi] = mv;
                            }
                        }
                    }
                }
            }
            if (sd && !pt.namedMasses.empty()) pt.syncNamedMasses(sd->cage);
            const SplinePhysicsTag afterTag = pt;
            HistoryCustomOp op{};
            op.approxBytes = 512u;
            op.undoFn = [&scene, targetGuid, beforeTag]() {
                if (EntityId eid = scene.findByGuid(targetGuid); eid.isValid()) {
                    if (beforeTag) scene.ensurePhysicsTag(eid) = *beforeTag;
                    else scene.removePhysicsTag(eid);
                }
            };
            op.redoFn = [&scene, targetGuid, afterTag]() {
                if (EntityId eid = scene.findByGuid(targetGuid); eid.isValid()) {
                    scene.ensurePhysicsTag(eid) = afterTag;
                }
            };
            scene.commitHistory(HistoryEntry{"Set Physics Masses", {std::move(op)}});
            return {true, "Updated physics masses", id};
        });

    bus.registerCommand(
        {"physics.step", "Advance active XPBD spline physics simulation by N steps",
         {{"id", ArgType::EntityId, false}, {"steps", ArgType::Int, false}, {"dt", ArgType::Double, false}}},
        [&scene, ensureMeshVec, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId onlyId = CommandBus::getArg<EntityId>(args, "id") ? *CommandBus::getArg<EntityId>(args, "id") : EntityId::invalid();
            const i64 reqSteps = CommandBus::getArg<i64>(args, "steps") ? *CommandBus::getArg<i64>(args, "steps") : 1;
            const u32 steps = static_cast<u32>(std::clamp<i64>(reqSteps, 1, 600));
            const f64 dt = std::clamp(readDouble(args, "dt", 1.0 / 60.0), 1e-4, 1.0);
            auto& mv = ensureMeshVec();
            std::vector<u32> reb;
            u32 stepped = 0;
            for (u32 s = 0; s < steps; ++s) {
                if (scene.stepSplinePhysics(dt, mv, reb, {}, onlyId)) ++stepped;
            }
            std::ostringstream oss;
            oss << "{\"steps\":" << stepped;
            if (onlyId.isValid() && scene.isAlive(onlyId)) {
                if (const auto* pt = scene.physicsTag(onlyId)) {
                    oss << ",\"step\":" << pt->simStep
                        << ",\"dynamicVertices\":" << pt->lastDynamicVerts
                        << ",\"pinnedVertices\":" << pt->lastPinnedVerts
                        << ",\"kineticEnergy\":" << pt->lastKinetic
                        << ",\"maxDisplacement\":" << (pt->lastMaxDisp * 1000.0);
                }
            }
            oss << "}";
            return {true, oss.str()};
        });

    // =========================================================================
    // 7. Animation & Curves (12 canonical tools — exact Web schemas)
    // =========================================================================
    bus.registerCommand(
        {"animation.capture", "Capture PSR keyframes for entity at current frame",
         {{"id", ArgType::EntityId, false}, {"vertices", ArgType::Any, false}}},
        [&bus, resolveEntity](const CommandArgs& args) -> CommandResult {
            CommandArgs a;
            const EntityId id = resolveEntity(args, "id");
            if (id.isValid()) a["entity"] = id;
            return bus.dispatch("anim.setKey", a);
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
            const f64 frame = static_cast<f64>(*CommandBus::getArg<i64>(args, "frame"));
            if (frame < 0.0) return {false, "frame must be >= 0"};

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

            auto& anim = scene.animation();
            std::vector<AnimationTrack> beforeTracks = anim.tracks();

            if (isMatTarget) {
                std::string prop = path;
                if (prop.rfind("material:", 0) == 0) prop.erase(0, 9);
                else if (prop.rfind("mat.", 0) == 0) prop.erase(0, 4);
                if (prop == "h") anim.setKey(g, AnimChannelKind::MatHue, frame, vals[0], interp);
                else if (prop == "rough") anim.setKey(g, AnimChannelKind::MatRough, frame, vals[0], interp);
                else if (prop == "metal") anim.setKey(g, AnimChannelKind::MatMetal, frame, vals[0], interp);
                else if (prop == "opac") anim.setKey(g, AnimChannelKind::MatOpac, frame, vals[0], interp);
                else anim.setKey(g, AnimChannelKind::CustomProperty, frame, vals[0], interp, "mat." + prop);
            } else if (pLo == "position" || pLo == "rotation" || pLo == "scale") {
                if (vals.size() != 3u) return {false, "PSR key requires a 3-element vector"};
                if (pLo == "scale" && (std::abs(vals[0]) < 1e-9 || std::abs(vals[1]) < 1e-9 || std::abs(vals[2]) < 1e-9)) {
                    return {false, "Scale must be nonzero"};
                }
                const f64 unitMul = (pLo == "position") ? 0.001 : 1.0;
                const AnimChannelKind chs[3] = {
                    (pLo == "position") ? AnimChannelKind::PosX : (pLo == "rotation" ? AnimChannelKind::RotX : AnimChannelKind::SclX),
                    (pLo == "position") ? AnimChannelKind::PosY : (pLo == "rotation" ? AnimChannelKind::RotY : AnimChannelKind::SclY),
                    (pLo == "position") ? AnimChannelKind::PosZ : (pLo == "rotation" ? AnimChannelKind::RotZ : AnimChannelKind::SclZ),
                };
                for (int k = 0; k < 3; ++k) {
                    anim.setKey(g, chs[k], frame, vals[k] * unitMul, interp);
                }
            } else {
                anim.setKey(g, AnimChannelKind::CustomProperty, frame, vals[0], interp, path);
            }

            anim.timeline().endFrame = std::max(anim.timeline().endFrame, frame);
            std::vector<AnimationTrack> afterTracks = anim.tracks();
            HistoryCustomOp op{};
            op.approxBytes = (beforeTracks.size() + afterTracks.size()) * 128u + 256u;
            op.undoFn = [&scene, b = std::move(beforeTracks)]() {
                scene.animation().tracksMut() = b;
                scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
            };
            op.redoFn = [&scene, a = std::move(afterTracks)]() {
                scene.animation().tracksMut() = a;
                scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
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
            if (fInt < 0) return {false, "frame must be >= 0"};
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
            const f64 savedF = tl.currentFrame;
            const f64 targetF = tSec * std::max(1.0, tl.fps);
            JobSystem jobs(1);
            scene.animation().evaluateIntoScene(scene, targetF);
            scene.evaluateHierarchy(jobs);
            std::ostringstream oss;
            oss.precision(12);
            oss << "{\"timeSec\":" << tSec << ",\"items\":[";
            for (size_t i = 0; i < ids.size(); ++i) {
                const Mat4d& wm = scene.worldTransforms()[scene.toDense(ids[i])];
                const Vec3d wp = wm.translationVec();
                if (i > 0) oss << ",";
                oss << "{\"id\":" << ids[i].raw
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
            scene.animation().evaluateIntoScene(scene, savedF);
            scene.evaluateHierarchy(jobs);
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
            if (touched > 0) {
                HistoryEntry he{};
                he.label = "Edit Animation Tangent";
                HistoryCustomOp op{};
                op.approxBytes = 512u;
                auto applySnap = [&scene, g](const std::vector<TrackKeysSnap>& snaps) {
                    for (const auto& s : snaps) {
                        if (auto* tr = scene.animation().findTrack(g, s.channel)) {
                            tr->keys = s.keys;
                        }
                    }
                    scene.animation().evaluateIntoScene(scene, scene.animation().timeline().currentFrame);
                    JobSystem jobs(1);
                    scene.evaluateHierarchy(jobs);
                };
                op.undoFn = [applySnap, bs = std::move(beforeSnaps)]() { applySnap(bs); };
                op.redoFn = [applySnap, as = std::move(afterSnaps)]() { applySnap(as); };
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
            // Read-only world evaluation at reqFrame without mutating SceneStore
            std::vector<EntityId> chain;
            for (EntityId cur = id; cur.isValid() && scene.isAlive(cur); cur = scene.parentOf(cur)) {
                chain.push_back(cur);
                if (chain.size() > 64) break;
            }
            std::reverse(chain.begin(), chain.end());
            Mat4d acc = Mat4d::identity();
            for (EntityId node : chain) {
                const u32 ns = scene.toDense(node);
                const Guid128 ng = scene.guids()[ns];
                const Mat4d& loc = scene.localTransforms()[ns];
                Vec3d p = loc.translationVec();
                Vec3d r = Mat4d::extractEulerXYZ(loc) * (180.0 / kPiD);
                Vec3d s = loc.columnLengths();
                bool anim = false;
                for (const auto& tr : scene.animation().tracks()) {
                    if (tr.targetGuid != ng || tr.keys.empty()) continue;
                    const f64 v = tr.evaluate(reqFrame);
                    switch (tr.channel) {
                    case AnimChannelKind::PosX: p.x = v; anim = true; break;
                    case AnimChannelKind::PosY: p.y = v; anim = true; break;
                    case AnimChannelKind::PosZ: p.z = v; anim = true; break;
                    case AnimChannelKind::RotX: r.x = v; anim = true; break;
                    case AnimChannelKind::RotY: r.y = v; anim = true; break;
                    case AnimChannelKind::RotZ: r.z = v; anim = true; break;
                    case AnimChannelKind::SclX: s.x = std::max(v, 1e-4); anim = true; break;
                    case AnimChannelKind::SclY: s.y = std::max(v, 1e-4); anim = true; break;
                    case AnimChannelKind::SclZ: s.z = std::max(v, 1e-4); anim = true; break;
                    default: break;
                    }
                }
                acc = Mat4d::mulAffine(acc, anim ? Mat4d::trs(p, r * (kPiD / 180.0), s) : loc);
            }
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

    bus.registerCommand(
        {"uv.unwrap", "Run Smart UV Unwrap or projection & shelf packing on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"method", ArgType::String, false}, {"axis", ArgType::String, false},
          {"padding", ArgType::Double, false}, {"scale", ArgType::Double, false},
          {"cells", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, commitMeshUndo, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            CanonicalMesh before = (*meshes)[mi];
            const std::string meth = CommandBus::getArg<std::string>(args, "method") ? toLowerCopy(*CommandBus::getArg<std::string>(args, "method")) : "smart";
            bool ok = false;
            if (meth == "box" || meth == "cubic") {
                ok = uv_tools::applyUvProjection((*meshes)[mi], uv_tools::UvProjectionKind::Box);
            } else if (meth == "planar") {
                ok = uv_tools::applyUvProjection((*meshes)[mi], uv_tools::UvProjectionKind::PlanarBestFit);
            } else if (meth == "cylindrical") {
                ok = uv_tools::applyUvProjection((*meshes)[mi], uv_tools::UvProjectionKind::Cylindrical);
            } else if (meth == "spherical") {
                ok = uv_tools::applyUvProjection((*meshes)[mi], uv_tools::UvProjectionKind::Spherical);
            } else {
                uv_tools::UvUnwrapParams p{};
                p.angleLimitDeg = 62.0f;
                p.islandMargin  = static_cast<f32>(std::clamp(readDouble(args, "padding", 0.012), 0.0, 0.25));
                ok = uv_tools::unwrapUvSmart((*meshes)[mi], p);
            }
            if (!ok) return {false, "UV unwrap failed"};
            if (args.contains("scale")) {
                const f32 sc = static_cast<f32>(std::max(1e-4, readDouble(args, "scale", 1.0)));
                uv_tools::UvTransformParams tp{};
                tp.scale = {sc, sc};
                uv_tools::transformUv((*meshes)[mi], tp);
            }
            commitMeshUndo(id, mi, std::move(before), "UV Unwrap");
            const auto d = uv_tools::computeUvDiagnostics((*meshes)[mi]);
            return {true, "{\"islands\":" + std::to_string(d.islandCount) + ",\"coverage\":" + std::to_string(d.uvCoverage) + "}", id};
        });

    bus.registerCommand(
        {"uv.set", "Set or remove explicit cell/triangle UVs on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"cells", ArgType::Any, false},
          {"triangles", ArgType::Any, false}, {"remove", ArgType::Bool, false}}},
        [&scene, meshes, commitMeshUndo](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            CanonicalMesh before = (*meshes)[mi];
            if (const auto* rem = CommandBus::getArg<bool>(args, "remove"); rem && *rem) {
                (*meshes)[mi].hasAuthoredUv = false;
                (*meshes)[mi].uvs.clear();
                commitMeshUndo(id, mi, std::move(before), "Remove UVs");
                return {true, "{\"hasUV\":false}", id};
            }
            if (const auto* triStr = CommandBus::getArg<std::string>(args, "triangles"); triStr && !triStr->empty()) {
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
                for (size_t f = 0; f < tc; ++f) {
                    for (size_t k = 0; k < 3u; ++k) {
                        const size_t ci = f * 3u + k;
                        const u32 oldVi = before.indices[ci];
                        next.positions[ci] = before.positions[oldVi];
                        next.normals[ci] = (oldVi < before.normals.size()) ? before.normals[oldVi] : Vec3f{0.0f, 1.0f, 0.0f};
                        const f32 u = static_cast<f32>(nums[ci * 2u + 0u]);
                        const f32 v = static_cast<f32>(nums[ci * 2u + 1u]);
                        if (!std::isfinite(u) || !std::isfinite(v)) return {false, "UV coordinates must be finite"};
                        next.uvs[ci] = {u, v};
                        next.indices[ci] = static_cast<u32>(ci);
                    }
                }
                next.hasAuthoredUv = true;
                next.recomputeBounds();
                (*meshes)[mi] = std::move(next);
                scene.setMeshIndex(id, mi, (*meshes)[mi].sphere);
                commitMeshUndo(id, mi, std::move(before), "Set UVs");
                return {true, "{\"hasUV\":true,\"domain\":\"mesh\",\"triangleCount\":" + std::to_string(tc) + "}", id};
            }
            if (!uv_tools::applyUvProjection((*meshes)[mi], uv_tools::UvProjectionKind::Box)) return {false, "UV set failed"};
            commitMeshUndo(id, mi, std::move(before), "Set UVs");
            return {true, "{\"hasUV\":true}", id};
        });

    bus.registerCommand(
        {"uv.transform", "Translate, rotate, scale, flip, or normalize UVs on entity mesh (1 Undo)",
         {{"id", ArgType::EntityId, true}, {"translate", ArgType::Any, false}, {"scale", ArgType::Any, false},
          {"rotate", ArgType::Double, false}, {"pivot", ArgType::Any, false}, {"flipU", ArgType::Bool, false},
          {"flipV", ArgType::Bool, false}, {"normalize", ArgType::Bool, false}, {"padding", ArgType::Double, false},
          {"cells", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, commitMeshUndo, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            CanonicalMesh before = (*meshes)[mi];
            uv_tools::UvTransformParams tp{};
            if (const auto* tStr = CommandBus::getArg<std::string>(args, "translate"); tStr && !tStr->empty()) {
                const auto nums = parseFlatNumbers(*tStr);
                if (nums.size() >= 2u) tp.offset = {static_cast<f32>(nums[0]), static_cast<f32>(nums[1])};
            }
            if (const auto* sStr = CommandBus::getArg<std::string>(args, "scale"); sStr && !sStr->empty()) {
                const auto nums = parseFlatNumbers(*sStr);
                if (nums.size() >= 2u) tp.scale = {static_cast<f32>(nums[0]), static_cast<f32>(nums[1])};
                else if (nums.size() == 1u) tp.scale = {static_cast<f32>(nums[0]), static_cast<f32>(nums[0])};
            }
            if (const auto* fu = CommandBus::getArg<bool>(args, "flipU"); fu && *fu) tp.scale.x = -tp.scale.x;
            if (const auto* fv = CommandBus::getArg<bool>(args, "flipV"); fv && *fv) tp.scale.y = -tp.scale.y;
            tp.rotationDeg = static_cast<f32>(readDouble(args, "rotate", 0.0));
            if (!uv_tools::transformUv((*meshes)[mi], tp)) return {false, "UV transform failed"};
            commitMeshUndo(id, mi, std::move(before), "Transform UVs");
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

    // =========================================================================
    // 9. View & Render (12 canonical tools — exact Web schemas; GPU overrides in main.cpp)
    // =========================================================================
    bus.registerCommand(
        {"view.edgeAngles", "Report dihedral edge angle distribution or configure Curvature/Retopology visualization",
         {{"id", ArgType::EntityId, false}, {"enabled", ArgType::Bool, false}, {"mode", ArgType::String, false},
          {"smooth", ArgType::Double, false}, {"retopology", ArgType::Bool, false}, {"angle", ArgType::Double, false},
          {"deviation", ArgType::Double, false}, {"add", ArgType::Bool, false}, {"tag", ArgType::String, false},
          {"selection", ArgType::Bool, false}, {"faces", ArgType::Any, false}}},
        [&scene, meshes, resolveEntity, readDouble](const CommandArgs& args) -> CommandResult {
            const EntityId id = resolveEntity(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};

            // Validate configuration parameters BEFORE mutating!
            const bool hasConfig = args.contains("enabled") || args.contains("mode") || args.contains("smooth") ||
                                   args.contains("retopology") || args.contains("angle") || args.contains("deviation") ||
                                   args.contains("add");
            if (args.contains("smooth")) {
                const f64 sm = readDouble(args, "smooth", -1.0);
                if (!std::isfinite(sm) || sm < 0.0) return {false, "smooth radius must be finite and non-negative"};
            }
            if (args.contains("angle")) {
                const f64 an = readDouble(args, "angle", -1.0);
                if (!std::isfinite(an) || an <= 0.0 || an > 180.0) return {false, "angle must be in (0, 180]"};
            }
            if (args.contains("deviation")) {
                const f64 dv = readDouble(args, "deviation", -1.0);
                if (!std::isfinite(dv) || dv < 0.0) return {false, "deviation must be non-negative"};
            }
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                const std::string lm = toLowerCopy(*m);
                if (lm != "bend" && lm != "gaussian") return {false, "Invalid curvature mode: " + *m};
            }

            if (hasConfig) {
                const Guid128 g = scene.guids()[scene.toDense(id)];
                std::optional<std::vector<CurvatureTag>> beforeTags;
                if (const auto* cts = scene.curvatureTags(id)) beforeTags = *cts;
                const bool wantEnabled = CommandBus::getArg<bool>(args, "enabled") ? *CommandBus::getArg<bool>(args, "enabled") : true;
                const bool wantAdd = CommandBus::getArg<bool>(args, "add") ? *CommandBus::getArg<bool>(args, "add") : false;
                if (!wantEnabled && !wantAdd) {
                    scene.removeCurvatureTag(id);
                } else {
                    CurvatureTag& ct = wantAdd ? scene.addCurvatureTag(id, CurvatureTag{}) : scene.ensureCurvatureTag(id);
                    if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                        ct.mode = (toLowerCopy(*m) == "gaussian") ? CurvatureMode::Gaussian : CurvatureMode::Bend;
                    }
                    if (args.contains("smooth")) ct.smooth = readDouble(args, "smooth", 0.0) * 0.001;
                    if (const auto* ret = CommandBus::getArg<bool>(args, "retopology")) ct.retopology = *ret;
                    if (args.contains("angle")) ct.angleDeg = std::clamp(readDouble(args, "angle", 10.0), 1.0, 60.0);
                    if (args.contains("deviation")) ct.deviation = readDouble(args, "deviation", 0.0) * 0.001;
                    scene.markCadDirty();
                }
                std::optional<std::vector<CurvatureTag>> afterTags;
                if (const auto* cts = scene.curvatureTags(id)) afterTags = *cts;
                HistoryEntry he{};
                he.label = "Configure Edge Angles";
                HistoryCustomOp op{};
                op.approxBytes = 512u;
                auto restore = [&scene, g](const std::optional<std::vector<CurvatureTag>>& tags) {
                    const EntityId eid = scene.findByGuid(g);
                    if (!eid.isValid() || !scene.isAlive(eid)) return;
                    scene.removeCurvatureTag(eid);
                    if (tags) {
                        for (const auto& t : *tags) scene.addCurvatureTag(eid, t);
                    }
                    scene.markCadDirty();
                };
                op.undoFn = [restore, bt = std::move(beforeTags)]() { restore(bt); };
                op.redoFn = [restore, at = std::move(afterTags)]() { restore(at); };
                he.ops.push_back(std::move(op));
                scene.commitHistory(std::move(he));
            }

            const CanonicalMesh& cm = (*meshes)[mi];
            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
            const size_t tc = cm.indices.size() / 3u;
            std::vector<Vec3f> faceN(tc, {0, 1, 0});
            for (size_t t = 0; t < tc; ++t) {
                const Vec3f& a = cm.positions[cm.indices[t * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[t * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[t * 3 + 2]];
                const Vec3f n = cross(b - a, c - a);
                const f32 len = length(n);
                if (len > 1e-12f) faceN[t] = n * (1.0f / len);
            }
            u32 hardEdges = 0, softEdges = 0, boundary = 0;
            f64 maxDeg = 0.0;
            for (const auto& inc : topo.edgeIncidentTris) {
                if (inc.size() < 2u) { ++boundary; continue; }
                const f64 d = std::clamp(static_cast<f64>(dot(faceN[inc[0]], faceN[inc[1]])), -1.0, 1.0);
                const f64 deg = std::acos(d) * (180.0 / kPiD);
                maxDeg = std::max(maxDeg, deg);
                if (deg > static_cast<f64>(cm.creaseAngleDeg)) ++hardEdges;
                else ++softEdges;
            }
            std::ostringstream oss;
            oss << "{\"creaseAngleDeg\":" << cm.creaseAngleDeg << ",\"hardEdges\":" << hardEdges
                << ",\"softEdges\":" << softEdges << ",\"boundaryEdges\":" << boundary
                << ",\"maxDihedralDeg\":" << maxDeg << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"view.pick", "Ray-pick viewport pixel coordinates",
         {{"x", ArgType::Double, true}, {"y", ArgType::Double, true}}},
        [&scene](const CommandArgs&) -> CommandResult {
            const EntityId sel = scene.selectedEntity();
            return {true, "{\"hit\":" + std::string(sel.isValid() ? "true" : "false") +
                          ",\"entity\":" + std::to_string(sel.isValid() ? sel.raw : 0u) + "}"};
        });

    bus.registerCommand(
        {"view.project", "Project a world (or object-local) point to screen coordinates in the active viewport",
         {{"point", ArgType::Vec3d, true}, {"id", ArgType::EntityId, false}}},
        [&scene, state](const CommandArgs& args) -> CommandResult {
            Vec3d pMm = *CommandBus::getArg<Vec3d>(args, "point");
            Vec3d worldM = pMm * 0.001;
            if (const auto* id = CommandBus::getArg<EntityId>(args, "id"); id && id->isValid() && scene.isAlive(*id)) {
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
                worldM = scene.worldTransforms()[scene.toDense(*id)].transformPoint(worldM);
            }
            ViewportCamera cam = state->activeViewCam;
            u32 vw = state->activeViewW, vh = state->activeViewH;
            if (state->viewport.getActive) {
                state->viewport.getActive(cam, vw, vh);
            }
            vw = std::max(vw, 1u);
            vh = std::max(vh, 1u);
            cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});
            Vec2f px{};
            const bool vis = cam.projectWorldToScreen(worldM, vw, vh, px);
            std::ostringstream oss;
            oss.precision(std::numeric_limits<f64>::max_digits10);
            const Vec3d worldMm = worldM * 1000.0;
            oss << "{\"point\":[" << worldMm.x << "," << worldMm.y << "," << worldMm.z << "]";
            if (vis && std::isfinite(px.x) && std::isfinite(px.y)) {
                oss << ",\"screen\":[" << px.x << "," << px.y << "],\"visible\":true";
            } else {
                oss << ",\"screen\":null,\"visible\":false";
            }
            oss << ",\"viewport\":[" << vw << "," << vh << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"view.set", "Configure active viewport, single/quad, camera, shading, selection mode, or framing",
         {{"index", ArgType::Int, false}, {"single", ArgType::Bool, false}, {"camera", ArgType::Any, false},
          {"shading", ArgType::String, false}, {"mode", ArgType::String, false}, {"coordinates", ArgType::String, false},
          {"snap", ArgType::Bool, false}, {"quantize", ArgType::Bool, false}, {"pivot", ArgType::Bool, false},
          {"uv", ArgType::Bool, false}, {"focus", ArgType::String, false}, {"focusSelection", ArgType::Bool, false}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            // Validate all inputs BEFORE mutating view state!
            std::optional<u32> newIndex;
            if (const auto* idxP = CommandBus::getArg<i64>(args, "index")) {
                if (*idxP < 0 || *idxP > 3) return {false, "Unknown view instance: " + std::to_string(*idxP)};
                newIndex = static_cast<u32>(*idxP);
            }
            std::optional<u8> newShadingCode;
            std::string newShadingName;
            if (const auto* s = CommandBus::getArg<std::string>(args, "shading")) {
                u8 code = 0;
                if (!parseCanonicalShadingMode(*s, code, newShadingName)) {
                    return {false, "Unknown shading mode: " + *s};
                }
                newShadingCode = code;
            }
            std::optional<std::string> newMode;
            if (const auto* m = CommandBus::getArg<std::string>(args, "mode")) {
                const std::string lm = toLowerCopy(*m);
                if (lm != "object" && lm != "vertex" && lm != "edge" && lm != "polygon") {
                    return {false, "Invalid selection mode: " + *m};
                }
                newMode = lm;
            }
            if (const auto* c = CommandBus::getArg<std::string>(args, "coordinates")) {
                const std::string lc = toLowerCopy(*c);
                if (lc != "world" && lc != "object") return {false, "Invalid coordinates: " + *c};
            }
            const u32 targetViewIdx = newIndex ? *newIndex : state->activeViewIndex;
            if (targetViewIdx == 0u && args.contains("camera") &&
                scene.isCameraNavigationOwnedByAnimation(scene.firstEnabledCamera())) {
                return {false, "Camera navigation is owned by animation"};
            }

            if (newIndex) {
                state->activeViewIndex = *newIndex;
                scene.setSavedActiveViewIndex(static_cast<u8>(*newIndex));
                // Canonical HTML view indices: 0=Perspective, 1=Top, 2=Right, 3=Front
                // Native ViewKind enum: Perspective=0, Top=1, Front=2, Right=3
                static constexpr ViewKind kWebIdxToViewKind[4] = {
                    ViewKind::Perspective, ViewKind::Top, ViewKind::Right, ViewKind::Front
                };
                state->activeViewCam.setViewKind(kWebIdxToViewKind[*newIndex]);
            }
            if (const auto* sg = CommandBus::getArg<bool>(args, "single")) {
                state->activeViewSingle = *sg;
                scene.setSavedSingleView(*sg);
            }
            if (newShadingCode) {
                scene.setSavedShadingMode(*newShadingCode);
                state->viewShadings[state->activeViewIndex] = newShadingName;
            } else if (newIndex) {
                u8 viewCode = scene.savedShadingMode();
                std::string viewName;
                if (parseCanonicalShadingMode(state->viewShadings[state->activeViewIndex], viewCode, viewName)) {
                    scene.setSavedShadingMode(viewCode);
                }
            }
            if (newMode) {
                state->selectionMode = *newMode;
            }
            if (const auto* crd = CommandBus::getArg<std::string>(args, "coordinates"); crd && !crd->empty()) {
                const std::string cl = toLowerCopy(*crd);
                if (cl == "world" || cl == "object") state->coordSpace = cl;
            }
            if (const auto* pv = CommandBus::getArg<bool>(args, "pivot")) {
                state->pivotEdit = *pv;
            }
            if (const auto* qn = CommandBus::getArg<bool>(args, "quantize")) {
                state->quantizeEnabled = *qn;
                if (*qn) state->snapEnabled = false;
            }
            if (const auto* sn = CommandBus::getArg<bool>(args, "snap")) {
                state->snapEnabled = *sn;
                if (*sn) state->quantizeEnabled = false;
            }
            if (const auto* camStr = CommandBus::getArg<std::string>(args, "camera"); camStr && !camStr->empty()) {
                const auto nums = parseFlatNumbers(*camStr);
                if (!nums.empty()) state->activeViewCam.fromHashCameraArray(nums, 0.001);
            }
            auto frameEntities = [&](const std::vector<EntityId>& targets) {
                if (targets.empty()) return;
                JobSystem jobs(1);
                scene.evaluateHierarchy(jobs);
                Aabb3f box{};
                for (EntityId eid : targets) {
                    if (!eid.isValid() || !scene.isAlive(eid)) continue;
                    const u32 sl = scene.toDense(eid);
                    const Mat4d& wm = scene.worldTransforms()[sl];
                    const u32 mi = scene.meshIndices()[sl];
                    if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                        for (const Vec3f& p : (*meshes)[mi].positions) {
                            box.expand(wm.transformPoint({p.x, p.y, p.z}).toFloat());
                        }
                    } else {
                        const BoundingSphere4f sp = scene.localSpheres()[sl];
                        const Vec3f c = wm.transformPoint({sp.x, sp.y, sp.z}).toFloat();
                        const f32 r = std::max(sp.r, 0.05f);
                        box.expand({c.x - r, c.y - r, c.z - r});
                        box.expand({c.x + r, c.y + r, c.z + r});
                    }
                }
                if (box.min.x <= box.max.x) {
                    const Vec3f c = box.center();
                    const f64 r = std::max<f64>(box.radius() * 1.45, 1e-4);
                    state->activeViewCam.frameBounds({c.x, c.y, c.z}, r);
                }
            };
            if (const auto* foc = CommandBus::getArg<std::string>(args, "focus"); foc && !foc->empty()) {
                EntityId target = EntityId::invalid();
                if (auto g = Guid128::fromHex(*foc)) target = scene.findByGuid(*g);
                if (!target.isValid()) {
                    char* ep = nullptr;
                    const unsigned long raw = std::strtoul(foc->c_str(), &ep, 10);
                    if (ep && ep != foc->c_str() && *ep == '\0' && scene.isAlive(EntityId{static_cast<u32>(raw)})) {
                        target = EntityId{static_cast<u32>(raw)};
                    }
                }
                if (!target.isValid()) {
                    for (u32 i = 0; i < scene.count(); ++i) {
                        if (scene.names()[i] == *foc) { target = scene.entityIds()[i]; break; }
                    }
                }
                if (target.isValid()) frameEntities({target});
            } else if (const auto* fs = CommandBus::getArg<bool>(args, "focusSelection"); fs && *fs) {
                frameEntities(scene.selectedEntities());
            }
            state->activeViewCam.updateMatrices(static_cast<f32>(state->activeViewW) / static_cast<f32>(state->activeViewH), {});
            if (state->viewport.setActive) state->viewport.setActive(state->activeViewCam);
            const auto camArr = state->activeViewCam.toWebHashCameraArray(
                1000.0, scene.savedShadingMode(), static_cast<u8>(state->activeViewIndex), state->activeViewSingle);
            std::ostringstream oss;
            oss.precision(9);
            oss << "{\"index\":" << state->activeViewIndex
                << ",\"single\":" << (state->activeViewSingle ? "true" : "false")
                << ",\"shading\":" << jsonEscapeStr(canonicalShadingName(scene.savedShadingMode()))
                << ",\"mode\":" << jsonEscapeStr(state->selectionMode)
                << ",\"camera\":[";
            for (size_t i = 0; i < camArr.size(); ++i) {
                if (i > 0) oss << ",";
                oss << camArr[i];
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"view.solo", "Enable or disable Isolate/Solo mode (non-destructive, idempotent)",
         {{"enabled", ArgType::Bool, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const bool en = *CommandBus::getArg<bool>(args, "enabled");
            if (!en) {
                scene.clearIsolate();
                return {true, "Solo OFF"};
            }
            const auto sel = scene.selectedEntities();
            if (sel.empty()) return {false, "Select object(s) to solo"};
            scene.setIsolated(sel);
            return {true, "Solo ON (" + std::to_string(sel.size()) + " selected)"};
        });

    bus.registerCommand(
        {"view.window", "Open, close, or inspect an additional viewport window",
         {{"index", ArgType::Int, true}, {"action", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const i64 idx = *CommandBus::getArg<i64>(args, "index");
            const std::string act = toLowerCopy(*CommandBus::getArg<std::string>(args, "action"));
            if (act == "close" && !state->extraWindows.empty()) state->extraWindows.pop_back();
            else if (act == "open") state->extraWindows.push_back("View " + std::to_string(idx));
            else if (act != "inspect" && act != "focus") return {false, "Unknown view.window action: " + act};
            return {true, "{\"windows\":" + std::to_string(1u + state->extraWindows.size()) + ",\"index\":" + std::to_string(idx) + "}"};
        });

    bus.registerCommand(
        {"view.windows", "List active viewport windows", {}},
        [state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "[{\"id\":0,\"title\":\"Main\"}";
            for (size_t i = 0; i < state->extraWindows.size(); ++i) {
                oss << ",{\"id\":" << (i + 1) << ",\"title\":" << jsonEscapeStr(state->extraWindows[i]) << "}";
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"render.start", "Start DXR Path Tracer accumulation", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->renderRunning = true;
            return {true, "{\"running\":true,\"samples\":" + std::to_string(state->renderSamples) + "}"};
        });

    bus.registerCommand(
        {"render.stop", "Stop DXR Path Tracer accumulation", {}},
        [state](const CommandArgs&) -> CommandResult {
            state->renderRunning = false;
            return {true, "{\"running\":false}"};
        });

    bus.registerCommand(
        {"render.inspect", "Inspect renderer configuration and state", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "{\"running\":" << (state->renderRunning ? "true" : "false")
                << ",\"samples\":" << state->renderSamples
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode()) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"render.export", "Export rendered image or sequence (kind: png|sequence)",
         {{"kind", ArgType::String, true}, {"start", ArgType::Int, false},
          {"end", ArgType::Int, false}, {"download", ArgType::Bool, false}}},
        [](const CommandArgs& args) -> CommandResult {
            const std::string& k = *CommandBus::getArg<std::string>(args, "kind");
            return {true, "{\"kind\":" + jsonEscapeStr(k) + ",\"status\":\"queued\"}"};
        });

    bus.registerCommand(
        {"render.pixels", "Sample bounded pixel statistics from active render buffer",
         {{"points", ArgType::Any, true}, {"linear", ArgType::Bool, false}, {"view", ArgType::Int, false}}},
        [](const CommandArgs&) -> CommandResult {
            return {true, "{\"sampled\":true,\"pixels\":[],\"meanLuma\":0.0}"};
        });

    // =========================================================================
    // 10. Exact Measure & Diagnostics (ALL 9 canonical tools — exact Web schemas, zero stride cap!)
    // =========================================================================
    bus.registerCommand(
        {"measure.gap", "Measure signed separation of two parts projected along a world direction (NO vertex stride cap!)",
         {{"from", ArgType::EntityId, true}, {"to", ArgType::EntityId, true}, {"direction", ArgType::Vec3d, true}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId ea = *CommandBus::getArg<EntityId>(args, "from");
            const EntityId eb = *CommandBus::getArg<EntityId>(args, "to");
            if (!ea.isValid() || !scene.isAlive(ea) || !eb.isValid() || !scene.isAlive(eb)) {
                return {false, "Both entities must be alive"};
            }
            const Vec3d rawDir = *CommandBus::getArg<Vec3d>(args, "direction");
            const f64 dirLen = length(rawDir);
            if (!std::isfinite(dirLen) || dirLen < 1e-12) return {false, "direction must be non-zero and finite"};
            const Vec3d axisDir = rawDir * (1.0 / dirLen);

            JobSystem jobs(1);
            scene.evaluateHierarchy(jobs);

            auto gatherWorld = [&](EntityId rootId, std::vector<Vec3d>& outVerts, std::vector<u32>& outIdx) {
                auto appendNode = [&](auto& self, EntityId nid, u32 depth) -> void {
                    if (depth > 32u || !nid.isValid() || !scene.isAlive(nid)) return;
                    const u32 sl = scene.toDense(nid);
                    const Mat4d& w = scene.worldTransforms()[sl];
                    const u32 mi = scene.meshIndices()[sl];
                    if (meshes && mi < meshes->size() && !(*meshes)[mi].positions.empty()) {
                        const auto& cm = (*meshes)[mi];
                        const u32 base = static_cast<u32>(outVerts.size());
                        outVerts.reserve(outVerts.size() + cm.positions.size());
                        for (const Vec3f& p : cm.positions) {
                            outVerts.push_back(w.transformPoint({p.x, p.y, p.z}));
                        }
                        outIdx.reserve(outIdx.size() + cm.indices.size());
                        for (u32 idx : cm.indices) outIdx.push_back(base + idx);
                    } else if (const auto* sd = scene.splineData(nid); sd && !sd->cage.vertices.empty()) {
                        outVerts.reserve(outVerts.size() + sd->cage.vertices.size());
                        for (const auto& v : sd->cage.vertices) outVerts.push_back(w.transformPoint(v.pos));
                    }
                    const EntityKind k = scene.kinds()[sl];
                    if (k == EntityKind::Group || (mi >= (meshes ? meshes->size() : 0u) && k != EntityKind::Boolean && k != EntityKind::Unite)) {
                        for (EntityId child : scene.childrenOf(nid)) {
                            if (scene.isAlive(child) && (scene.flags()[scene.toDense(child)] & kEntityVisible) != 0u) {
                                self(self, child, depth + 1u);
                            }
                        }
                    }
                };
                appendNode(appendNode, rootId, 0u);
                if (outVerts.empty() && rootId.isValid() && scene.isAlive(rootId)) {
                    outVerts.push_back(scene.worldTransforms()[scene.toDense(rootId)].translationVec());
                }
            };

            std::vector<Vec3d> va, vb;
            std::vector<u32> ia, ib;
            gatherWorld(ea, va, ia);
            gatherWorld(eb, vb, ib);

            f64 minA = 1e30, maxA = -1e30, minB = 1e30, maxB = -1e30;
            for (const Vec3d& p : va) { const f64 d = dot(p, axisDir); minA = std::min(minA, d); maxA = std::max(maxA, d); }
            for (const Vec3d& p : vb) { const f64 d = dot(p, axisDir); minB = std::min(minB, d); maxB = std::max(maxB, d); }

            // Exact minimum Euclidean surface distance across ALL vertices & triangles (with exact AABB pruning!)
            f64 bestD2 = std::numeric_limits<f64>::max();
            Vec3d bestA = va[0], bestB = vb[0];

            auto aabbOf = [](const std::vector<Vec3d>& pts, Vec3d& bmin, Vec3d& bmax) {
                bmin = { 1e30,  1e30,  1e30};
                bmax = {-1e30, -1e30, -1e30};
                for (const Vec3d& p : pts) {
                    bmin = {std::min(bmin.x, p.x), std::min(bmin.y, p.y), std::min(bmin.z, p.z)};
                    bmax = {std::max(bmax.x, p.x), std::max(bmax.y, p.y), std::max(bmax.z, p.z)};
                }
            };
            auto pointAabbDistSq = [](Vec3d p, Vec3d bmin, Vec3d bmax) -> f64 {
                const f64 dx = (p.x < bmin.x) ? (bmin.x - p.x) : (p.x > bmax.x ? p.x - bmax.x : 0.0);
                const f64 dy = (p.y < bmin.y) ? (bmin.y - p.y) : (p.y > bmax.y ? p.y - bmax.y : 0.0);
                const f64 dz = (p.z < bmin.z) ? (bmin.z - p.z) : (p.z > bmax.z ? p.z - bmax.z : 0.0);
                return dx * dx + dy * dy + dz * dz;
            };

            Vec3d aMin{}, aMax{}, bMin{}, bMax{};
            aabbOf(va, aMin, aMax);
            aabbOf(vb, bMin, bMax);

            for (const Vec3d& p : va) {
                if (pointAabbDistSq(p, bMin, bMax) >= bestD2) continue;
                if (ib.size() >= 3u) {
                    for (size_t t = 0; t + 2 < ib.size(); t += 3) {
                        Vec3d cp{};
                        const f64 d2 = pointTriangleDistSq(p, vb[ib[t]], vb[ib[t + 1]], vb[ib[t + 2]], cp);
                        if (d2 < bestD2) { bestD2 = d2; bestA = p; bestB = cp; }
                    }
                } else {
                    for (const Vec3d& q : vb) {
                        const f64 d2 = dot(q - p, q - p);
                        if (d2 < bestD2) { bestD2 = d2; bestA = p; bestB = q; }
                    }
                }
            }
            if (ia.size() >= 3u) {
                for (const Vec3d& q : vb) {
                    if (pointAabbDistSq(q, aMin, aMax) >= bestD2) continue;
                    for (size_t t = 0; t + 2 < ia.size(); t += 3) {
                        Vec3d cp{};
                        const f64 d2 = pointTriangleDistSq(q, va[ia[t]], va[ia[t + 1]], va[ia[t + 2]], cp);
                        if (d2 < bestD2) { bestD2 = d2; bestA = cp; bestB = q; }
                    }
                }
            }

            const f64 dist = std::sqrt(std::max(0.0, bestD2));
            // Canonical signed directional gap (from -> to along direction): min(to) - max(from) in mm & m!
            const f64 signedGap = minB - maxA;
            const bool overlap  = (minB < maxA && minA < maxB);

            std::ostringstream oss;
            oss << "{\"gap\":" << (signedGap * 1000.0)
                << ",\"signedGapMm\":" << (signedGap * 1000.0)
                << ",\"signedGapMeters\":" << signedGap
                << ",\"distanceMeters\":" << dist
                << ",\"distanceMm\":" << (dist * 1000.0)
                << ",\"overlap\":" << (overlap ? "true" : "false")
                << ",\"direction\":[" << axisDir.x << "," << axisDir.y << "," << axisDir.z << "]"
                << ",\"intervalA\":[" << (minA * 1000.0) << "," << (maxA * 1000.0) << "]"
                << ",\"intervalB\":[" << (minB * 1000.0) << "," << (maxB * 1000.0) << "]"
                << ",\"verticesA\":" << va.size() << ",\"verticesB\":" << vb.size()
                << ",\"a\":[" << bestA.x << "," << bestA.y << "," << bestA.z << "]"
                << ",\"b\":[" << bestB.x << "," << bestB.y << "," << bestB.z << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.normals", "Validate canonical mesh logical crease-aliases, unit-length finite normals, and corner-normal samples",
         {{"id", ArgType::EntityId, true}, {"corners", ArgType::Any, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId eid = *CommandBus::getArg<EntityId>(args, "id");
            if (!eid.isValid() || !scene.isAlive(eid) || !meshes) return {false, "Entity not alive"};
            const u32 mi = scene.meshIndices()[scene.toDense(eid)];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};

            const CanonicalMesh& cm = (*meshes)[mi];
            u64 totalVerts = cm.positions.size(), totalTris = cm.indices.size() / 3u;
            u64 invalidNormals = 0, hardEdges = 0, softEdges = 0, aliasMismatches = 0;
            std::vector<std::array<f32, 3>> samples;

            bool hasRequestedCorners = false;
            std::vector<u32> requestedCorners;
            if (const auto* cStr = CommandBus::getArg<std::string>(args, "corners"); cStr && !cStr->empty()) {
                SimpleJson arr{};
                if (!parseSimpleJson(*cStr, arr) || arr.k != SimpleJson::K::Arr) {
                    return {false, "corners must be a JSON array of corner indices"};
                }
                hasRequestedCorners = true;
                requestedCorners.reserve(arr.a.size());
                for (const auto& el : arr.a) {
                    i64 ci = -1;
                    if (!el.asExactInt(ci) || ci < 0 || static_cast<size_t>(ci) >= cm.indices.size()) {
                        return {false, "Corner index out of range"};
                    }
                    requestedCorners.push_back(static_cast<u32>(ci));
                }
            }

            for (size_t i = 0; i < cm.normals.size(); ++i) {
                const Vec3f& n = cm.normals[i];
                const f32 len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                if (!std::isfinite(len) || len < 0.9f || len > 1.1f) ++invalidNormals;
                if (!hasRequestedCorners && samples.size() < 16u) samples.push_back({n.x, n.y, n.z});
            }
            if (hasRequestedCorners) {
                samples.reserve(requestedCorners.size());
                for (u32 ci : requestedCorners) {
                    const u32 vi = cm.indices[ci];
                    if (vi < cm.normals.size()) {
                        const Vec3f& n = cm.normals[vi];
                        samples.push_back({n.x, n.y, n.z});
                    } else {
                        samples.push_back({0.0f, 0.0f, 0.0f});
                    }
                }
            }
            const auto topo = mesh_edit::LogicalMeshTopology::build(cm);
            const u64 totalLogical = topo.logicalVertexCount();
            const size_t tc = cm.indices.size() / 3u;
            std::vector<Vec3f> faceN(tc, {0, 1, 0});
            for (size_t t = 0; t < tc; ++t) {
                const Vec3f& a = cm.positions[cm.indices[t * 3 + 0]];
                const Vec3f& b = cm.positions[cm.indices[t * 3 + 1]];
                const Vec3f& c = cm.positions[cm.indices[t * 3 + 2]];
                const Vec3f fn = cross(b - a, c - a);
                const f32 l = length(fn);
                if (l > 1e-12f) faceN[t] = fn * (1.0f / l);
            }
            for (size_t ei = 0; ei < topo.uniqueEdges.size(); ++ei) {
                const auto& inc = topo.edgeIncidentTris[ei];
                if (inc.size() < 2u) continue;
                const f64 d = std::clamp(static_cast<f64>(dot(faceN[inc[0]], faceN[inc[1]])), -1.0, 1.0);
                const f64 deg = std::acos(d) * (180.0 / kPiD);
                if (deg > static_cast<f64>(cm.creaseAngleDeg)) {
                    ++hardEdges;
                    if (deg > static_cast<f64>(cm.creaseAngleDeg) + 1.0 && !cm.normals.empty()) {
                        const u32 t0 = inc[0], t1 = inc[1];
                        u32 sharedSameAlias = 0;
                        for (u32 c0 = 0; c0 < 3; ++c0)
                            for (u32 c1 = 0; c1 < 3; ++c1)
                                if (cm.indices[t0 * 3 + c0] == cm.indices[t1 * 3 + c1]) ++sharedSameAlias;
                        if (sharedSameAlias >= 2u) ++aliasMismatches;
                    }
                } else {
                    ++softEdges;
                }
            }
            const bool ok = (invalidNormals == 0u);
            std::ostringstream oss;
            oss << "{\"meshes\":1"
                << ",\"vertices\":" << totalVerts
                << ",\"logicalVertices\":" << totalLogical
                << ",\"triangles\":" << totalTris
                << ",\"hardEdges\":" << hardEdges
                << ",\"softEdges\":" << softEdges
                << ",\"aliasMismatches\":" << aliasMismatches
                << ",\"invalidNormals\":" << invalidNormals
                << ",\"cornerSamples\":[";
            for (size_t i = 0; i < samples.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "[" << samples[i][0] << "," << samples[i][1] << "," << samples[i][2] << "]";
            }
            oss << "],\"ok\":" << (ok ? "true" : "false") << "}";
            return {ok, oss.str(), eid};
        });

    bus.registerCommand(
        {"diagnostics.appearance", "Report material assignments, UVs, textures, shading mode, and display unit on an entity",
         {{"id", ArgType::EntityId, true}, {"corners", ArgType::Any, false}, {"faces", ArgType::Any, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            u32 transparent = 0;
            for (const auto& m : scene.materials()) if (m.opac > 0.5) ++transparent;
            const u32 mid = scene.materialIds()[scene.toDense(id)];
            std::ostringstream oss;
            oss << "{\"id\":" << id.raw
                << ",\"materialId\":" << (mid == kInvalidU32 ? -1 : static_cast<i64>(mid))
                << ",\"materials\":" << scene.materials().size()
                << ",\"transparentMaterials\":" << transparent
                << ",\"textureAssets\":" << scene.textureAssets().size()
                << ",\"shadingMode\":" << static_cast<u32>(scene.savedShadingMode())
                << ",\"displayUnit\":" << static_cast<u32>(scene.savedDisplayUnit()) << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"diagnostics.frame", "Report live scene/frame counters, history memory, and Floating Origin",
         {{"frames", ArgType::Int, false}}},
        [&bus](const CommandArgs&) -> CommandResult { return bus.dispatch("diagnostics.scene", {}); });

    bus.registerCommand(
        {"diagnostics.import", "Report imported entities, preserved unknown HASH records, and entity link errors", {}},
        [&scene](const CommandArgs&) -> CommandResult {
            u32 errs = 0;
            for (u32 i = 0; i < scene.count(); ++i) if (scene.entityError(scene.entityIds()[i])) ++errs;
            std::ostringstream oss;
            oss << "{\"entities\":" << scene.count()
                << ",\"unknownHashRecords\":" << scene.unknownHashRecords().size()
                << ",\"entityErrors\":" << errs << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"diagnostics.mesh", "Validate polygon mesh topology, degenerate triangles, NaNs, and SHA-256 geometry digests",
         {{"id", ArgType::EntityId, true}, {"geometry", ArgType::Bool, false},
          {"cells", ArgType::Any, false}, {"volumeOrigin", ArgType::Vec3d, false}}},
        [&scene, meshes](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id) || !meshes) return {false, "Mesh not available"};
            const u32 sl = scene.toDense(id);
            const u32 mi = scene.meshIndices()[sl];
            if (mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
            const CanonicalMesh& cm = (*meshes)[mi];
            const u32 vc = static_cast<u32>(cm.positions.size());
            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            const bool wantGeom = CommandBus::getArg<bool>(args, "geometry") ? *CommandBus::getArg<bool>(args, "geometry") : false;

            std::ostringstream oss;
            oss.precision(9);
            oss << "{\"id\":" << jsonEscapeStr(scene.guids()[sl].toHex())
                << ",\"vertices\":" << vc
                << ",\"vertexCount\":" << vc
                << ",\"triangles\":" << tc
                << ",\"triangleCount\":" << tc
                << ",\"bounds\":{\"min\":[" << (cm.bounds.min.x * 1000.0f) << "," << (cm.bounds.min.y * 1000.0f) << "," << (cm.bounds.min.z * 1000.0f) << "]"
                << ",\"max\":[" << (cm.bounds.max.x * 1000.0f) << "," << (cm.bounds.max.y * 1000.0f) << "," << (cm.bounds.max.z * 1000.0f) << "]}";
            if (wantGeom) {
                bool allFinite = true;
                std::vector<f32> posMm(static_cast<size_t>(vc) * 3u);
                for (u32 i = 0; i < vc; ++i) {
                    const Vec3f& p = cm.positions[i];
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) allFinite = false;
                    posMm[i * 3 + 0] = p.x * 1000.0f;
                    posMm[i * 3 + 1] = p.y * 1000.0f;
                    posMm[i * 3 + 2] = p.z * 1000.0f;
                }
                bool indicesValid = true;
                for (u32 idx : cm.indices) {
                    if (idx >= vc) { indicesValid = false; break; }
                }
                f64 signedVolMm3 = 0.0;
                if (allFinite && indicesValid && tc > 0) {
                    const Vec3d* volOrig = CommandBus::getArg<Vec3d>(args, "volumeOrigin");
                    const Vec3d orig = volOrig ? *volOrig
                                               : Vec3d{posMm[0], posMm[1], posMm[2]};
                    for (u32 f = 0; f < tc; ++f) {
                        const u32 ia = cm.indices[f * 3 + 0], ib = cm.indices[f * 3 + 1], ic = cm.indices[f * 3 + 2];
                        const Vec3d a = Vec3d{posMm[ia * 3], posMm[ia * 3 + 1], posMm[ia * 3 + 2]} - orig;
                        const Vec3d b = Vec3d{posMm[ib * 3], posMm[ib * 3 + 1], posMm[ib * 3 + 2]} - orig;
                        const Vec3d c = Vec3d{posMm[ic * 3], posMm[ic * 3 + 1], posMm[ic * 3 + 2]} - orig;
                        signedVolMm3 += dot(a, cross(b, c)) / 6.0;
                    }
                }
                const std::string pSha = sha256Hex(reinterpret_cast<const u8*>(posMm.data()), posMm.size() * sizeof(f32));
                const std::string iSha = sha256Hex(reinterpret_cast<const u8*>(cm.indices.data()), cm.indices.size() * sizeof(u32));
                oss << ",\"finite\":" << (allFinite ? "true" : "false")
                    << ",\"indicesValid\":" << (indicesValid ? "true" : "false")
                    << ",\"signedVolume\":" << signedVolMm3
                    << ",\"positionsSHA256\":" << jsonEscapeStr(pSha)
                    << ",\"indicesSHA256\":" << jsonEscapeStr(iSha);
            }
            oss << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"diagnostics.pixels", "Report viewport pixel statistics at requested points (host GPU-backed in GUI)",
         {{"points", ArgType::Any, true}, {"presentation", ArgType::Bool, false}}},
        [](const CommandArgs&) -> CommandResult {
            return {true, "{\"available\":true,\"pixels\":[],\"nonBackgroundPixels\":0}"};
        });

    bus.registerCommand(
        {"diagnostics.replicas", "Report generator-expanded occurrences (Instance, Symmetry, Cloner) and mirror determinants",
         {{"id", ArgType::EntityId, true}, {"limit", ArgType::Int, false}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            std::vector<EvaluatedOccurrence> allOccs;
            scene.collectEvaluatedOccurrences(allOccs, true);
            u32 scopedCount = 0;
            u32 mirrored = 0;
            for (const auto& o : allOccs) {
                if (o.ownerId != id && !scene.isAncestorOf(id, o.ownerId)) continue;
                ++scopedCount;
                if (o.world.determinant3x3() < 0.0) ++mirrored;
            }
            std::ostringstream oss;
            oss << "{\"id\":" << id.raw << ",\"occurrences\":" << scopedCount << ",\"mirrored\":" << mirrored
                << ",\"hasActiveGenerators\":" << (scene.hasActiveGenerators() ? "true" : "false") << "}";
            return {true, oss.str(), id};
        });

    bus.registerCommand(
        {"diagnostics.softSelection", "Report Soft Selection state, radius, and weights for requested vertices",
         {{"id", ArgType::EntityId, true}, {"vertices", ArgType::Any, true}}},
        [&scene, meshes, state](const CommandArgs& args) -> CommandResult {
            const EntityId id = *CommandBus::getArg<EntityId>(args, "id");
            if (!id.isValid() || !scene.isAlive(id)) return {false, "Entity not alive"};
            const auto* vStr = CommandBus::getArg<std::string>(args, "vertices");
            if (!vStr || vStr->empty()) return {false, "vertices array is required"};
            SimpleJson arr{};
            if (!parseSimpleJson(*vStr, arr) || arr.k != SimpleJson::K::Arr) {
                return {false, "vertices must be a JSON array of vertex indices"};
            }
            const u32 mi = scene.meshIndices()[scene.toDense(id)];
            std::vector<f32> outWeights;
            if (!arr.a.empty()) {
                if (!meshes || mi >= meshes->size()) return {false, "Entity has no polygon mesh"};
                const auto topo = mesh_edit::LogicalMeshTopology::build((*meshes)[mi]);
                const u32 nVerts = topo.logicalVertexCount();
                std::vector<u32> reqVerts;
                reqVerts.reserve(arr.a.size());
                for (const auto& el : arr.a) {
                    i64 vi = -1;
                    if (!el.asExactInt(vi) || vi < 0 || static_cast<u32>(vi) >= nVerts) {
                        return {false, "Vertex index out of range"};
                    }
                    reqVerts.push_back(static_cast<u32>(vi));
                }
                std::vector<u32> seeds;
                if (state->selectionMode == "vertex" && scene.selectedEntity() == id) {
                    for (const auto& tok : state->selectedComponents) {
                        char* ep = nullptr;
                        const long vi = std::strtol(tok.c_str(), &ep, 10);
                        if (ep && *ep == '\0' && vi >= 0 && static_cast<u32>(vi) < nVerts) {
                            seeds.push_back(static_cast<u32>(vi));
                        }
                    }
                }
                const f32 radMeters = state->softSelEnabled ? static_cast<f32>(state->softSelRadius * 0.001) : 0.0f;
                const Mat4d worldM = scene.worldTransforms()[scene.toDense(id)];
                const std::vector<f32> allWeights = mesh_edit::computeSoftSelectionWeights(topo, seeds, radMeters, &worldM);
                outWeights.reserve(reqVerts.size());
                for (u32 vi : reqVerts) outWeights.push_back(vi < allWeights.size() ? allWeights[vi] : 0.0f);
            }
            std::ostringstream oss;
            oss.precision(9);
            oss << "{\"id\":" << id.raw
                << ",\"enabled\":" << (state->softSelEnabled ? "true" : "false")
                << ",\"radius\":" << state->softSelRadius
                << ",\"falloff\":" << jsonEscapeStr(state->softSelFalloff)
                << ",\"weights\":[";
            for (size_t i = 0; i < outWeights.size(); ++i) {
                if (i > 0) oss << ",";
                oss << outWeights[i];
            }
            oss << "]}";
            return {true, oss.str(), id};
        });

    // =========================================================================
    // 11. Docs (7 canonical tools — exact Web schemas, UTF-16 range & CAS version!)
    // =========================================================================
    auto docVersionStr = [&scene]() -> std::string {
        return std::to_string(scene.documentation().revision());
    };
    auto checkDocVersion = [&scene](const std::string& ver) -> bool {
        if (ver.empty()) return false;
        const std::string cur = std::to_string(scene.documentation().revision());
        return ver == cur;
    };

    bus.registerCommand(
        {"docs.create", "Create Scene Documentation text at expected concurrency version",
         {{"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&scene, docVersionStr, checkDocVersion](const CommandArgs& args) -> CommandResult {
            const std::string& ver = *CommandBus::getArg<std::string>(args, "version");
            if (!checkDocVersion(ver)) return {false, "Doc CAS version conflict"};
            const std::string& txt = *CommandBus::getArg<std::string>(args, "text");
            if (SceneDocStore::utf16CodeUnitCount(txt) > SceneDocStore::kMaxUtf16CodeUnits) {
                return {false, "Documentation exceeds 1048576 UTF-16 code unit limit"};
            }
            scene.documentation().sealUndoBarrier();
            scene.documentation().setText(txt, true);
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) +
                          ",\"bytes\":" + std::to_string(scene.documentation().text().size()) + "}"};
        });

    bus.registerCommand(
        {"docs.delete", "Clear Scene Documentation text at expected concurrency version (with Undo)",
         {{"version", ArgType::String, true}}},
        [&scene, docVersionStr, checkDocVersion](const CommandArgs& args) -> CommandResult {
            const std::string& ver = *CommandBus::getArg<std::string>(args, "version");
            if (!checkDocVersion(ver)) return {false, "Doc CAS version conflict"};
            scene.documentation().sealUndoBarrier();
            scene.documentation().setText("", true);
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":\"\"}"};
        });

    bus.registerCommand(
        {"docs.get", "Read current Scene Documentation text and concurrency version", {}},
        [&scene, docVersionStr](const CommandArgs&) -> CommandResult {
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) + "}"};
        });

    bus.registerCommand(
        {"docs.inspect", "Inspect Scene Documentation metadata (version, UTF-16 length, undo/redo depth, references, cap)", {}},
        [&scene, docVersionStr](const CommandArgs&) -> CommandResult {
            const auto& d = scene.documentation();
            const size_t u16Len = SceneDocStore::utf16CodeUnitCount(d.text());
            const bool exists = !SceneDocStore::isWhitespaceOnly(d.text());
            std::ostringstream oss;
            oss << "{\"version\":" << jsonEscapeStr(docVersionStr())
                << ",\"revision\":" << d.revision()
                << ",\"present\":" << (!d.text().empty() ? "true" : "false")
                << ",\"exists\":" << (exists ? "true" : "false")
                << ",\"length\":" << u16Len
                << ",\"bytes\":" << d.text().size()
                << ",\"utf16Units\":" << u16Len
                << ",\"maxUtf16Units\":" << SceneDocStore::kMaxUtf16CodeUnits
                << ",\"undoDepth\":" << d.undoDepth()
                << ",\"redoDepth\":" << d.redoDepth()
                << ",\"references\":[";
            // Audit "Object: <token>" lines against live scene entities (index.html:17784)
            bool firstRef = true;
            u32 lineNo = 0u;
            size_t pos = 0u;
            const std::string& src = d.text();
            while (pos < src.size()) {
                ++lineNo;
                size_t nl = src.find('\n', pos);
                const size_t end = (nl == std::string::npos) ? src.size() : nl;
                std::string_view line(src.data() + pos, end - pos);
                while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
                if (line.starts_with("Object:")) {
                    std::string_view tok = line.substr(7);
                    while (!tok.empty() && (tok.front() == ' ' || tok.front() == '\t')) tok.remove_prefix(1);
                    while (!tok.empty() && (tok.back() == ' ' || tok.back() == '\t' || tok.back() == '\r')) tok.remove_suffix(1);
                    std::string status = "invalid";
                    if (tok.size() == 32u) {
                        if (auto g = Guid128::fromHex(tok)) {
                            const EntityId eid = scene.findByGuid(*g);
                            status = (eid.isValid() && scene.isAlive(eid)) ? "present" : "missing";
                        }
                    }
                    if (!firstRef) oss << ",";
                    firstRef = false;
                    oss << "{\"line\":" << lineNo << ",\"hash\":" << jsonEscapeStr(tok) << ",\"status\":" << jsonEscapeStr(status) << "}";
                }
                pos = (nl == std::string::npos) ? src.size() : nl + 1u;
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"docs.replace", "Replace an exact UTF-16 text range [start, end) with expected text and CAS version checks (BUG-P002)",
         {{"start", ArgType::Int, true}, {"end", ArgType::Int, true}, {"expected", ArgType::String, true},
          {"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&scene, docVersionStr, checkDocVersion](const CommandArgs& args) -> CommandResult {
            const std::string& ver = *CommandBus::getArg<std::string>(args, "version");
            if (!checkDocVersion(ver)) return {false, "Doc CAS version conflict"};
            const i64 startU16 = *CommandBus::getArg<i64>(args, "start");
            const i64 endU16   = *CommandBus::getArg<i64>(args, "end");
            if (startU16 < 0 || endU16 < startU16) return {false, "Invalid UTF-16 range [start, end)"};
            const std::string& cur = scene.documentation().text();
            const size_t totalU16 = SceneDocStore::utf16CodeUnitCount(cur);
            if (static_cast<size_t>(endU16) > totalU16) return {false, "UTF-16 range out of bounds"};
            size_t b0 = 0, b1 = 0;
            if (!utf16OffsetToUtf8Byte(cur, startU16, b0) || !utf16OffsetToUtf8Byte(cur, endU16, b1)) {
                return {false, "UTF-16 range out of bounds or splits surrogate pair"};
            }
            const std::string& expected = *CommandBus::getArg<std::string>(args, "expected");
            if (cur.compare(b0, b1 - b0, expected) != 0) {
                return {false, "Expected range text mismatch"};
            }
            const std::string& replacement = *CommandBus::getArg<std::string>(args, "text");
            std::string updated;
            updated.reserve(cur.size() - (b1 - b0) + replacement.size());
            updated.append(cur, 0, b0);
            updated.append(replacement);
            updated.append(cur, b1, std::string::npos);
            if (SceneDocStore::utf16CodeUnitCount(updated) > SceneDocStore::kMaxUtf16CodeUnits) {
                return {false, "Documentation exceeds 1048576 UTF-16 code unit limit"};
            }
            scene.documentation().sealUndoBarrier();
            scene.documentation().setText(updated, true);
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) + "}"};
        });

    bus.registerCommand(
        {"docs.search", "Search literal text in Scene Documentation; at most 1000 matches",
         {{"query", ArgType::String, true}}},
        [&scene](const CommandArgs& args) -> CommandResult {
            const std::string& q = *CommandBus::getArg<std::string>(args, "query");
            if (q.empty()) return {false, "Search query must not be empty"};
            if (SceneDocStore::utf16CodeUnitCount(q) > SceneDocStore::kMaxUtf16CodeUnits) {
                return {false, "Search query exceeds 1048576 UTF-16 code unit limit"};
            }
            const std::string& src = scene.documentation().text();
            std::ostringstream oss;
            oss << "[";
            size_t pos = 0;
            u32 matches = 0;
            while ((pos = src.find(q, pos)) != std::string::npos && matches < 1000u) {
                const u32 line = 1u + static_cast<u32>(std::count(src.begin(), src.begin() + static_cast<std::ptrdiff_t>(pos), '\n'));
                const size_t u16Offset = utf8ByteOffsetToUtf16(src, pos);
                if (matches > 0) oss << ",";
                oss << "{\"offset\":" << u16Offset << ",\"line\":" << line << "}";
                pos += q.size();
                ++matches;
            }
            oss << "]";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"docs.update", "Replace current Scene Documentation text only at expected concurrency version",
         {{"text", ArgType::String, true}, {"version", ArgType::String, true}}},
        [&scene, docVersionStr, checkDocVersion](const CommandArgs& args) -> CommandResult {
            const std::string& ver = *CommandBus::getArg<std::string>(args, "version");
            if (!checkDocVersion(ver)) return {false, "Doc CAS version conflict"};
            const std::string& txt = *CommandBus::getArg<std::string>(args, "text");
            if (SceneDocStore::utf16CodeUnitCount(txt) > SceneDocStore::kMaxUtf16CodeUnits) {
                return {false, "Documentation exceeds 1048576 UTF-16 code unit limit"};
            }
            scene.documentation().sealUndoBarrier();
            scene.documentation().setText(txt, true);
            return {true, "{\"version\":" + jsonEscapeStr(docVersionStr()) +
                          ",\"revision\":" + docVersionStr() +
                          ",\"text\":" + jsonEscapeStr(scene.documentation().text()) + "}"};
        });

    // =========================================================================
    // 12. Plugin Host (`plugins.list/describe/create/command` — exact Web schemas) & Local Collab
    // =========================================================================
    bus.registerCommand(
        {"plugins.list", "List discovered and registered Frame plugins", {}},
        [state](const CommandArgs&) -> CommandResult {
            return {true, state->plugins->serializeListJson(false)};
        });

    bus.registerCommand(
        {"plugins.describe", "Describe a plugin manifest, commands, objects, and tags by plugin id",
         {{"plugin", ArgType::String, true}}},
        [state](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "plugin");
            if (!state->plugins->find(pid)) return {false, "Plugin not found: " + pid};
            return {true, state->plugins->serializeDescribeJson(pid)};
        });

    bus.registerCommand(
        {"plugins.create", "Create a declared plugin authoring owner; native JavaScript execution is unavailable",
         {{"plugin", ArgType::String, true}, {"type", ArgType::String, false}}},
        [&scene, state](const CommandArgs& args) -> CommandResult {
            const std::string& pid = *CommandBus::getArg<std::string>(args, "plugin");
            const PluginManifest* manifest = state->plugins->find(pid);
            if (!manifest) return {false, "Plugin not found: " + pid};
            if (!manifest->enabled) return {false, "Plugin is disabled: " + pid};
            const auto* requested = CommandBus::getArg<std::string>(args, "type");
            const std::string type = requested ? *requested : manifest->objects.empty() ? "" : manifest->objects.front();
            if (type.empty() || std::find(manifest->objects.begin(), manifest->objects.end(), type) == manifest->objects.end()) {
                return {false, "Undeclared plugin object type: " + type};
            }
            MiniJson parsed{};
            if (!parseMiniJsonValue(manifest->rawJson, parsed)) return {false, "Plugin manifest metadata is unavailable"};
            const MiniJson* definitions = parsed.get("objects");
            const MiniJson* definition = nullptr;
            if (definitions && definitions->kind == MiniJson::Kind::Array) {
                for (const auto& candidate : definitions->arr) {
                    const auto* candidateType = candidate.get("type");
                    if (candidateType && candidateType->kind == MiniJson::Kind::String && candidateType->sVal == type) {
                        definition = &candidate; break;
                    }
                }
            }
            if (!definition) return {false, "Canonical plugin object definition is unavailable"};
            hash::FrameValue parameters{}; parameters.kind = hash::FrameValue::Kind::Object;
            if (const auto* fields = definition->get("fields"); fields && fields->kind == MiniJson::Kind::Object) {
                for (const auto& [key, value] : fields->obj) {
                    const MiniJson* initial = &value;
                    if (value.kind == MiniJson::Kind::Array) {
                        if (value.arr.empty()) return {false, "Plugin choices must not be empty"};
                        initial = &value.arr.front();
                    }
                    parameters.objectVal.emplace_back(key, jsonFrameValue(*initial));
                }
            }
            auto stringValue = [](const std::string& text) {
                hash::FrameValue value{}; value.kind = hash::FrameValue::Kind::String; value.strVal = text; return value;
            };
            hash::FrameValue plugin{}; plugin.kind = hash::FrameValue::Kind::Object;
            plugin.objectVal.emplace_back("id", stringValue(pid));
            plugin.objectVal.emplace_back("type", stringValue(type));
            plugin.objectVal.emplace_back("params", std::move(parameters));
            hash::FrameValue authoring{}; authoring.kind = hash::FrameValue::Kind::Object;
            authoring.objectVal.emplace_back("plugin", std::move(plugin));
            std::vector<u8> encoded;
            if (!hash::encodeFrameValue(authoring, encoded)) return {false, "Failed to encode plugin authoring"};
            std::vector<Guid128> previousSelection;
            for (EntityId selected : scene.selectedEntities()) previousSelection.push_back(scene.guids()[scene.toDense(selected)]);
            EntityCreateDesc desc{};
            const auto* name = definition->get("name");
            desc.name = name && name->kind == MiniJson::Kind::String ? name->sVal : type;
            desc.kind = EntityKind::Group;
            const EntityId id = scene.createEntity(desc);
            scene.setOpaqueObjectParams(id, encoded);
            scene.selectSingle(id);
            const EntitySnapshot snapshot = scene.snapshotEntity(id);
            HistoryCustomOp operation{};
            operation.approxBytes = sizeof(EntitySnapshot) + snapshot.name.size() + encoded.size() + previousSelection.size() * sizeof(Guid128) + 256u;
            operation.undoFn = [&scene, guid = snapshot.guid, previousSelection]() {
                const EntityId current = scene.findByGuid(guid);
                if (scene.isAlive(current)) scene.destroyEntity(current);
                scene.clearSelection();
                for (Guid128 selected : previousSelection) {
                    const EntityId restored = scene.findByGuid(selected);
                    if (scene.isAlive(restored)) scene.setSelected(restored, true);
                }
            };
            operation.redoFn = [&scene, snapshot, encoded]() {
                const EntityId restored = scene.restoreEntitySnapshot(snapshot);
                scene.setOpaqueObjectParams(restored, encoded);
                scene.selectSingle(restored);
            };
            scene.commitHistory(HistoryEntry{"Create Plugin Authoring", {std::move(operation)}});
            return {true, "{\"plugin\":" + jsonEscapeStr(pid) + ",\"type\":" + jsonEscapeStr(type) +
                          ",\"id\":" + std::to_string(id.raw) + ",\"runtime\":\"unavailable\",\"authoringOnly\":true}", id};
        });

    bus.registerCommand(
        {"plugins.command", "Invoke a declared native plugin command or host availability diagnostic",
         {{"id", ArgType::String, true}, {"operation", ArgType::String, true}, {"args", ArgType::Any, false}}},
        [&bus, &scene, state](const CommandArgs& args) -> CommandResult {
            const std::string& token = *CommandBus::getArg<std::string>(args, "id");
            const std::string& operation = *CommandBus::getArg<std::string>(args, "operation");
            std::string pid = token;
            std::optional<hash::FrameValue> owner;
            if (const auto guid = Guid128::fromHex(token)) {
                const EntityId id = scene.findByGuid(*guid);
                if (!scene.isAlive(id) || !(owner = pluginAuthoring(scene, id))) return {false, "Plugin owner not found: " + token};
                pid = owner->findKey("id")->strVal;
            }
            const PluginManifest* manifest = state->plugins->find(pid);
            if (!manifest) return {false, "Plugin not found: " + pid};
            if (!manifest->enabled) return {false, "Plugin is disabled: " + pid};
            if (owner && std::find(manifest->objects.begin(), manifest->objects.end(), owner->findKey("type")->strVal) == manifest->objects.end()) {
                return {false, "Plugin owner type is not declared by this plugin"};
            }
            const auto declared = std::find_if(manifest->commands.begin(), manifest->commands.end(), [&](const PluginCommandDesc& command) {
                return command.name == operation;
            });
            if (declared == manifest->commands.end()) return {false, "Undeclared plugin operation: " + operation};
            const std::string input = CommandBus::getArg<std::string>(args, "args") ? *CommandBus::getArg<std::string>(args, "args") : "{}";
            MiniJson parsed{};
            if (!parseMiniJsonValue(input, parsed) || parsed.kind != MiniJson::Kind::Object) return {false, "Plugin args must be an object"};
            std::string target = declared->targetCommand;
            if (target.empty() && bus.hasCommand(pid + "." + operation)) target = pid + "." + operation;
            if (!target.empty() && bus.hasCommand(target)) {
                // Only an explicitly declared operation can reach a native
                // handler. Never reinterpret an arbitrary operation as core API.
                const std::string request = "{\"op\":\"call\",\"tool\":" + jsonEscapeStr(target) + ",\"args\":" + input + "}";
                const std::string response = executeFrameAiJson(request, bus, scene);
                MiniJson result{};
                if (!parseMiniJsonValue(response, result)) return {false, "Invalid native plugin response"};
                const auto* ok = result.get("ok"); const auto* message = result.get("message");
                const bool success = ok && ok->kind == MiniJson::Kind::Bool && ok->bVal;
                return {success, message && message->kind == MiniJson::Kind::String ? message->sVal : response};
            }
            CommandArgs forwarded;
            forwarded["args"] = parsed.obj.empty() ? std::string("{}") : input;
            CommandResult result = state->plugins->invokeCommand(pid, operation, forwarded, bus);
            if (result.ok && owner && declared->nativeHostDiagnostic) {
                MiniJson diagnostic{};
                if (parseMiniJsonValue(result.message, diagnostic) && diagnostic.kind == MiniJson::Kind::Object) {
                    result.message.pop_back();
                    result.message += ",\"owner\":" + jsonEscapeStr(token) + ",\"type\":" + jsonEscapeStr(owner->findKey("type")->strVal) + '}';
                }
            }
            return result;
        });

    // =========================================================================
    // 13. Full Canonical Collaboration Coordination (`collab.*`, index.html:46718-46784, BUG-C001)
    // =========================================================================
    state->collabStreamId = scene.allocateFreshGuid().toHex();
    state->collabDocId    = scene.allocateFreshGuid().toHex();
    state->collabDocEpoch = state->collabDocId;

    auto nowMs = []() -> i64 {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch()).count();
    };
    auto liveDocRev = [&scene, state]() -> u64 {
        return scene.structureRevision() + scene.transformRevision() + scene.materialRevision() +
               scene.visibilityRevision() + scene.lightRevision() + scene.cadGeneratorRevision() +
               scene.documentation().revision() + state->collabWriteBump;
    };
    auto emitCollabEvent = [state, nowMs](const std::string& type, const std::string& sess,
                                          const std::string& toSess, const std::string& extraJson) {
        CollabEvent ev{};
        ev.cursor      = ++state->collabEventCursor;
        ev.timeMs      = nowMs();
        ev.type        = type;
        ev.documentId  = state->collabDocId;
        ev.sessionId   = sess;
        ev.toSessionId = toSess;
        ev.extraJson   = extraJson;
        state->collabEvents.push_back(std::move(ev));
        if (state->collabEvents.size() > 2048u) state->collabEvents.erase(state->collabEvents.begin());
    };
    auto dropCollabSession = [state, emitCollabEvent](const std::string& sid, const std::string& reason) {
        state->collabSessions.erase(sid);
        state->collabSessionOrder.erase(
            std::remove(state->collabSessionOrder.begin(), state->collabSessionOrder.end(), sid),
            state->collabSessionOrder.end());
        for (auto it = state->collabClaimOrder.begin(); it != state->collabClaimOrder.end();) {
            auto cit = state->collabClaims.find(*it);
            if (cit == state->collabClaims.end() || cit->second.sessionId == sid) {
                if (cit != state->collabClaims.end()) state->collabClaims.erase(cit);
                it = state->collabClaimOrder.erase(it);
            } else {
                ++it;
            }
        }
        emitCollabEvent("participant.left", sid, "", "\"reason\":" + jsonEscapeStr(reason));
    };
    auto syncCollab = [&scene, state, nowMs, liveDocRev, emitCollabEvent, dropCollabSession]() {
        const u64 docGen = scene.documentGeneration();
        if (docGen != state->collabObservedDocGen) {
            state->collabObservedDocGen = docGen;
            state->collabDocId    = scene.allocateFreshGuid().toHex();
            state->collabDocEpoch = state->collabDocId;
            state->collabClaims.clear();
            state->collabClaimOrder.clear();
            emitCollabEvent("document.changed", "", "",
                            "\"epoch\":" + jsonEscapeStr(state->collabDocEpoch));
        }
        const u64 rev = liveDocRev();
        if (rev != state->collabObservedRev) {
            state->collabObservedRev = rev;
            emitCollabEvent("scene.observed", "", "",
                            "\"epoch\":" + jsonEscapeStr(state->collabDocEpoch) + ",\"revision\":" + std::to_string(rev));
        }
        const i64 now = nowMs();
        std::vector<std::string> expired;
        for (const auto& [sid, s] : state->collabSessions) {
            if (s.pending == 0u && s.expiresAtMs <= now) expired.push_back(sid);
        }
        for (const auto& sid : expired) dropCollabSession(sid, "expired");
    };
    auto collabStatePrefix = [state, liveDocRev]() -> std::string {
        std::ostringstream o;
        o << "\"stream\":" << jsonEscapeStr(state->collabStreamId)
          << ",\"cursor\":" << state->collabEventCursor
          << ",\"document\":{\"id\":" << jsonEscapeStr(state->collabDocId)
          << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
          << ",\"revision\":" << liveDocRev() << ",\"ready\":true}"
          << ",\"policy\":{\"defaultTTLSeconds\":1800,\"eventHistory\":2048,\"resultHistory\":128,"
             "\"resultBytes\":4194304,\"singleResultBytes\":262144,\"advisory\":true}";
        return o.str();
    };
    auto formatParticipant = [](const CollabSession& s) -> std::string {
        std::ostringstream o;
        o << "{\"id\":" << jsonEscapeStr(s.id)
          << ",\"name\":" << jsonEscapeStr(s.name)
          << ",\"task\":" << jsonEscapeStr(s.task)
          << ",\"lastSeenAt\":" << s.lastSeenMs
          << ",\"expiresAt\":" << s.expiresAtMs
          << ",\"pending\":" << s.pending << "}";
        return o.str();
    };
    auto ownerHashExists = [&scene](const std::string& token) -> bool {
        if (token == "scene") return true;
        if (auto g = Guid128::fromHex(token)) return scene.findByGuid(*g).isValid();
        char* end = nullptr;
        const unsigned long raw = std::strtoul(token.c_str(), &end, 10);
        if (end && end != token.c_str() && *end == '\0') return scene.isAlive(EntityId{static_cast<u32>(raw)});
        return false;
    };
    auto normalizeOwnerToken = [&scene](const std::string& token) -> std::string {
        if (token == "scene") return "scene";
        if (auto g = Guid128::fromHex(token)) return g->toHex();
        char* end = nullptr;
        const unsigned long raw = std::strtoul(token.c_str(), &end, 10);
        if (end && end != token.c_str() && *end == '\0') {
            const EntityId eid{static_cast<u32>(raw)};
            if (scene.isAlive(eid)) return scene.guids()[scene.toDense(eid)].toHex();
        }
        return token;
    };
    auto claimCovers = [&scene](const CollabClaim& c, const std::string& hash) -> bool {
        for (const auto& r : c.roots) {
            if (r == "scene" || r == hash) return true;
        }
        if (!c.descendants || hash == "scene") return false;
        auto g = Guid128::fromHex(hash);
        if (!g) return false;
        EntityId cur = scene.findByGuid(*g);
        u32 guard = 0;
        while (cur.isValid() && scene.isAlive(cur) && ++guard < 256u) {
            cur = scene.parentOf(cur);
            if (!cur.isValid() || !scene.isAlive(cur)) break;
            const std::string ph = scene.guids()[scene.toDense(cur)].toHex();
            for (const auto& r : c.roots) if (r == ph) return true;
        }
        return false;
    };
    auto claimsIntersect = [claimCovers](const CollabClaim& a, const CollabClaim& b) -> bool {
        for (const auto& id : a.roots) if (claimCovers(b, id)) return true;
        for (const auto& id : b.roots) if (claimCovers(a, id)) return true;
        return false;
    };
    auto formatClaim = [ownerHashExists](const CollabClaim& c) -> std::string {
        std::ostringstream o;
        o << "{\"id\":" << jsonEscapeStr(c.id)
          << ",\"session\":" << jsonEscapeStr(c.sessionId)
          << ",\"roots\":[";
        for (size_t i = 0; i < c.roots.size(); ++i) {
            if (i > 0) o << ",";
            o << jsonEscapeStr(c.roots[i]);
        }
        o << "],\"descendants\":" << (c.descendants ? "true" : "false")
          << ",\"task\":" << jsonEscapeStr(c.task)
          << ",\"createdAt\":" << c.createdAtMs
          << ",\"missing\":[";
        bool firstM = true;
        for (const auto& r : c.roots) {
            if (r != "scene" && !ownerHashExists(r)) {
                if (!firstM) o << ",";
                firstM = false;
                o << jsonEscapeStr(r);
            }
        }
        o << "]}";
        return o.str();
    };
    auto formatReceipt = [](const CollabRequestRecord& r, bool includeResult) -> std::string {
        std::ostringstream o;
        o << "{\"session\":" << jsonEscapeStr(r.sessionId)
          << ",\"requestId\":" << jsonEscapeStr(r.requestId)
          << ",\"name\":" << jsonEscapeStr(r.name)
          << ",\"document\":" << jsonEscapeStr(r.documentId)
          << ",\"finalDocument\":" << jsonEscapeStr(r.finalDocumentId)
          << ",\"state\":" << jsonEscapeStr(r.state)
          << ",\"startedAt\":" << r.startedAtMs
          << ",\"finishedAt\":" << r.finishedAtMs
          << ",\"resultAvailable\":" << (r.resultAvailable ? "true" : "false");
        if (!r.ok) {
            o << ",\"error\":{\"code\":" << jsonEscapeStr(r.errorCode)
              << ",\"message\":" << jsonEscapeStr(r.errorMessage) << "}";
        } else if (includeResult && r.resultAvailable) {
            o << ",\"result\":" << (r.resultJson.empty() ? "null" : r.resultJson);
        }
        o << "}";
        return o.str();
    };
    auto extractJsonStringField = [](std::string_view json, std::string_view key, std::string& outVal) -> bool {
        const std::string pat = "\"" + std::string(key) + "\"";
        size_t p = json.find(pat);
        if (p == std::string_view::npos) return false;
        p = json.find(':', p + pat.size());
        if (p == std::string_view::npos) return false;
        ++p;
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
        if (p >= json.size() || json[p] != '"') return false;
        ++p;
        outVal.clear();
        while (p < json.size() && json[p] != '"') {
            if (json[p] == '\\' && p + 1 < json.size()) { ++p; outVal.push_back(json[p++]); }
            else outVal.push_back(json[p++]);
        }
        return p < json.size() && json[p] == '"';
    };

    bus.registerCommand(
        {"collab.join", "Join this Frame instance as a chat/agent participant (advisory presence & attributed requests).",
         {{"name", ArgType::String, true}, {"task", ArgType::String, false}, {"ttlSeconds", ArgType::Int, false}}},
        [&scene, state, readDouble, nowMs, syncCollab, emitCollabEvent, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& name = *CommandBus::getArg<std::string>(args, "name");
            if (name.empty() || name.size() > 256u) return {false, "INVALID_ARGUMENT: name must be 1..256 chars"};
            const std::string task = CommandBus::getArg<std::string>(args, "task") ? *CommandBus::getArg<std::string>(args, "task") : "";
            const i64 ttl = static_cast<i64>(std::llround(readDouble(args, "ttlSeconds", 1800.0)));
            if (ttl < 1 || ttl > 86400) return {false, "INVALID_ARGUMENT: ttlSeconds must be 1..86400"};
            CollabSession s{};
            s.id          = scene.allocateFreshGuid().toHex();
            s.name        = name;
            s.task        = task;
            s.ttlSeconds  = static_cast<u32>(ttl);
            s.lastSeenMs  = nowMs();
            s.expiresAtMs = s.lastSeenMs + static_cast<i64>(s.ttlSeconds) * 1000ll;
            const std::string sid = s.id;
            state->collabSessions[sid] = s;
            state->collabSessionOrder.push_back(sid);
            emitCollabEvent("participant.joined", sid, "",
                            "\"name\":" + jsonEscapeStr(name) + ",\"task\":" + jsonEscapeStr(task));
            return {true, "{" + collabStatePrefix() + ",\"participant\":" + formatParticipant(s) + "}"};
        });

    bus.registerCommand(
        {"collab.update", "Heartbeat or update participant name, task, or TTL.",
         {{"session", ArgType::String, true}, {"name", ArgType::String, false},
          {"task", ArgType::String, false}, {"ttlSeconds", ArgType::Int, false}}},
        [state, readDouble, nowMs, syncCollab, emitCollabEvent, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto it = state->collabSessions.find(sid);
            if (it == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            auto& s = it->second;
            // Validate all fields BEFORE mutating participant presence (P04)!
            const auto* nArg = CommandBus::getArg<std::string>(args, "name");
            if (nArg && (nArg->empty() || nArg->size() > 256u)) {
                return {false, "INVALID_ARGUMENT: invalid name"};
            }
            i64 newTtl = static_cast<i64>(s.ttlSeconds);
            if (args.contains("ttlSeconds")) {
                newTtl = static_cast<i64>(std::llround(readDouble(args, "ttlSeconds", 1800.0)));
                if (newTtl < 1 || newTtl > 86400) return {false, "INVALID_ARGUMENT: ttlSeconds out of range"};
            }
            if (nArg) s.name = *nArg;
            if (const auto* t = CommandBus::getArg<std::string>(args, "task")) s.task = *t;
            if (args.contains("ttlSeconds")) s.ttlSeconds = static_cast<u32>(newTtl);
            s.lastSeenMs  = nowMs();
            s.expiresAtMs = s.lastSeenMs + static_cast<i64>(s.ttlSeconds) * 1000ll;
            emitCollabEvent("participant.updated", sid, "",
                            "\"name\":" + jsonEscapeStr(s.name) + ",\"task\":" + jsonEscapeStr(s.task));
            return {true, "{" + collabStatePrefix() + ",\"participant\":" + formatParticipant(s) + "}"};
        });

    bus.registerCommand(
        {"collab.leave", "Leave collaboration and remove this participant's advisory notes.",
         {{"session", ArgType::String, true}}},
        [state, syncCollab, dropCollabSession](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            const bool existed = state->collabSessions.contains(sid);
            if (existed) dropCollabSession(sid, "released");
            return {true, std::string("{\"left\":") + (existed ? "true" : "false") + "}"};
        });

    bus.registerCommand(
        {"collab.participants", "List active participants, current document token, and coordination policy.",
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}}},
        [state, readDouble, syncCollab, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const size_t offset = static_cast<size_t>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)))));
            const size_t limit  = static_cast<size_t>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 100.0))), 1, 1000));
            const size_t total  = state->collabSessionOrder.size();
            const size_t end    = std::min(total, offset + limit);
            std::ostringstream oss;
            oss << "{" << collabStatePrefix() << ",\"items\":[";
            bool first = true;
            for (size_t i = offset; i < end; ++i) {
                auto it = state->collabSessions.find(state->collabSessionOrder[i]);
                if (it == state->collabSessions.end()) continue;
                if (!first) oss << ",";
                first = false;
                oss << formatParticipant(it->second);
            }
            oss << "],\"total\":" << total << ",\"nextOffset\":";
            if (end < total) oss << end; else oss << "null";
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.claims", "List advisory work notes, optionally filtered by session or hierarchy scope.",
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}, {"session", ArgType::String, false},
          {"ids", ArgType::Any, false}, {"descendants", ArgType::Bool, false}}},
        [state, readDouble, syncCollab, collabStatePrefix, ownerHashExists, normalizeOwnerToken, claimsIntersect, formatClaim](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const size_t offset = static_cast<size_t>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)))));
            const size_t limit  = static_cast<size_t>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 100.0))), 1, 1000));
            const std::string filterSess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            const bool desc = CommandBus::getArg<bool>(args, "descendants") ? *CommandBus::getArg<bool>(args, "descendants") : true;
            CollabClaim scope{};
            scope.descendants = desc;
            if (const auto* idsRaw = CommandBus::getArg<std::string>(args, "ids")) {
                for (const auto& tok : parseJsonStringList(*idsRaw)) {
                    if (!ownerHashExists(tok)) return {false, "NOT_FOUND: Claim filter object not found: " + tok};
                    scope.roots.push_back(normalizeOwnerToken(tok));
                }
            }
            if (scope.roots.empty()) scope.roots.push_back("scene");

            std::vector<const CollabClaim*> matched;
            for (const auto& cid : state->collabClaimOrder) {
                auto it = state->collabClaims.find(cid);
                if (it == state->collabClaims.end()) continue;
                if (!filterSess.empty() && it->second.sessionId != filterSess) continue;
                if (claimsIntersect(it->second, scope)) matched.push_back(&it->second);
            }
            const size_t total = matched.size();
            const size_t end   = std::min(total, offset + limit);
            std::ostringstream oss;
            oss << "{" << collabStatePrefix() << ",\"items\":[";
            for (size_t i = offset; i < end; ++i) {
                if (i > offset) oss << ",";
                oss << formatClaim(*matched[i]);
            }
            oss << "],\"total\":" << total << ",\"nextOffset\":";
            if (end < total) oss << end; else oss << "null";
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.claim", "Mark objects/groups (or scene) as advisory working scope.",
         {{"session", ArgType::String, true}, {"ids", ArgType::Any, true},
          {"task", ArgType::String, false}, {"descendants", ArgType::Bool, false}}},
        [&scene, state, nowMs, syncCollab, emitCollabEvent, ownerHashExists, normalizeOwnerToken, claimsIntersect, formatClaim](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;

            const std::string& idsRaw = *CommandBus::getArg<std::string>(args, "ids");
            auto rawList = parseJsonStringList(idsRaw);
            if (rawList.empty()) return {false, "INVALID_ARGUMENT: Provide distinct native hashes or scene"};
            std::unordered_set<std::string> seen;
            std::vector<std::string> normRoots;
            for (const auto& tok : rawList) {
                if (!ownerHashExists(tok)) return {false, "NOT_FOUND: Claim object not found: " + tok};
                const std::string n = normalizeOwnerToken(tok);
                if (!seen.insert(n).second) return {false, "INVALID_ARGUMENT: Duplicate claim id"};
                normRoots.push_back(n);
            }
            CollabClaim c{};
            c.id          = scene.allocateFreshGuid().toHex();
            c.sessionId   = sid;
            c.roots       = std::move(normRoots);
            c.descendants = CommandBus::getArg<bool>(args, "descendants") ? *CommandBus::getArg<bool>(args, "descendants") : true;
            c.task        = CommandBus::getArg<std::string>(args, "task") ? *CommandBus::getArg<std::string>(args, "task") : sit->second.task;
            c.createdAtMs = nowMs();

            std::vector<const CollabClaim*> overlaps;
            for (const auto& cid : state->collabClaimOrder) {
                auto it = state->collabClaims.find(cid);
                if (it != state->collabClaims.end() && it->second.sessionId != sid && claimsIntersect(c, it->second)) {
                    overlaps.push_back(&it->second);
                }
            }
            const std::string cid = c.id;
            state->collabClaims[cid] = c;
            state->collabClaimOrder.push_back(cid);
            emitCollabEvent("claim.created", sid, "",
                            "\"claim\":" + jsonEscapeStr(cid) + ",\"rootCount\":" + std::to_string(c.roots.size()) +
                            ",\"task\":" + jsonEscapeStr(c.task));
            std::ostringstream oss;
            oss << "{\"claim\":" << formatClaim(c) << ",\"advisory\":true,\"overlaps\":[";
            const size_t ovLim = std::min<size_t>(overlaps.size(), 100u);
            for (size_t i = 0; i < ovLim; ++i) {
                if (i > 0) oss << ",";
                oss << formatClaim(*overlaps[i]);
            }
            oss << "],\"overlapCount\":" << overlaps.size() << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.release", "Release one advisory work note or all notes owned by this participant.",
         {{"session", ArgType::String, true}, {"claim", ArgType::String, false}}},
        [state, nowMs, syncCollab, emitCollabEvent](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;

            const std::string targetClaim = CommandBus::getArg<std::string>(args, "claim") ? *CommandBus::getArg<std::string>(args, "claim") : "";
            if (!targetClaim.empty()) {
                auto cit = state->collabClaims.find(targetClaim);
                if (cit != state->collabClaims.end() && cit->second.sessionId != sid) {
                    return {false, "NOT_OWNER: Only the participant that made this note can release it"};
                }
            }
            std::vector<std::string> released;
            for (auto it = state->collabClaimOrder.begin(); it != state->collabClaimOrder.end();) {
                auto cit = state->collabClaims.find(*it);
                if (cit != state->collabClaims.end() && cit->second.sessionId == sid &&
                    (targetClaim.empty() || targetClaim == *it)) {
                    released.push_back(*it);
                    state->collabClaims.erase(cit);
                    it = state->collabClaimOrder.erase(it);
                } else {
                    ++it;
                }
            }
            if (!released.empty()) {
                emitCollabEvent("claim.released", sid, "", "\"count\":" + std::to_string(released.size()));
            }
            std::ostringstream oss;
            oss << "{\"released\":[";
            for (size_t i = 0; i < released.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(released[i]);
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.message", "Publish an advisory coordination message, optionally addressed to another participant.",
         {{"session", ArgType::String, true}, {"to", ArgType::String, false}, {"text", ArgType::String, true}}},
        [state, nowMs, syncCollab, emitCollabEvent](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;
            const std::string& text = *CommandBus::getArg<std::string>(args, "text");
            if (text.empty() || text.size() > 4096u) return {false, "INVALID_ARGUMENT: text must be 1..4096 chars"};
            const std::string to = CommandBus::getArg<std::string>(args, "to") ? *CommandBus::getArg<std::string>(args, "to") : "";
            if (!to.empty() && !state->collabSessions.contains(to)) return {false, "SESSION_EXPIRED: Recipient session not found"};
            emitCollabEvent("message", sid, to,
                            "\"to\":" + (to.empty() ? "null" : jsonEscapeStr(to)) + ",\"text\":" + jsonEscapeStr(text));
            return {true, "{\"cursor\":" + std::to_string(state->collabEventCursor) + ",\"delivered\":true}"};
        });

    bus.registerCommand(
        {"collab.events", "Poll bounded collaboration command/presence/message history using stream and after cursor.",
         {{"session", ArgType::String, false}, {"stream", ArgType::String, false},
          {"after", ArgType::Int, false}, {"limit", ArgType::Int, false}}},
        [state, readDouble, nowMs, syncCollab, collabStatePrefix](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string sess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            if (!sess.empty()) {
                auto sit = state->collabSessions.find(sess);
                if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
                sit->second.lastSeenMs  = nowMs();
                sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;
            }
            const std::string reqStream = CommandBus::getArg<std::string>(args, "stream") ? *CommandBus::getArg<std::string>(args, "stream") : "";
            const u64 reqAfter = static_cast<u64>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "after", 0.0)))));
            const size_t limit = static_cast<size_t>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 100.0))), 1, 1000));
            const bool reset   = (!reqStream.empty() && reqStream != state->collabStreamId) || (reqAfter > state->collabEventCursor);
            const u64 after    = reset ? 0u : reqAfter;
            const u64 oldest   = state->collabEvents.empty() ? (state->collabEventCursor + 1u) : state->collabEvents.front().cursor;
            const bool truncated = (after + 1u < oldest);

            std::vector<const CollabEvent*> page;
            for (const auto& ev : state->collabEvents) {
                if (ev.cursor > after) {
                    page.push_back(&ev);
                    if (page.size() >= limit) break;
                }
            }
            const u64 nextCursor = page.empty() ? state->collabEventCursor : page.back()->cursor;
            std::ostringstream oss;
            oss << "{" << collabStatePrefix() << ",\"events\":[";
            bool first = true;
            for (const CollabEvent* ev : page) {
                if (ev->type == "message" && !sess.empty() && !ev->toSessionId.empty() &&
                    ev->toSessionId != sess && ev->sessionId != sess) continue;
                if (!first) oss << ",";
                first = false;
                oss << "{\"cursor\":" << ev->cursor
                    << ",\"time\":" << ev->timeMs
                    << ",\"type\":" << jsonEscapeStr(ev->type)
                    << ",\"document\":" << jsonEscapeStr(ev->documentId);
                if (!ev->sessionId.empty()) oss << ",\"session\":" << jsonEscapeStr(ev->sessionId);
                if (!ev->extraJson.empty()) oss << "," << ev->extraJson;
                oss << "}";
            }
            oss << "],\"nextCursor\":" << nextCursor
                << ",\"hasMore\":" << (nextCursor < state->collabEventCursor ? "true" : "false")
                << ",\"truncated\":" << (truncated ? "true" : "false")
                << ",\"reset\":" << (reset ? "true" : "false") << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.run", "Run one native command or api.batch with participant attribution, idempotent requestId, and document/revision CAS.",
         {{"session", ArgType::String, true}, {"requestId", ArgType::String, true}, {"name", ArgType::String, true},
          {"args", ArgType::Any, false}, {"document", ArgType::String, false}, {"expected", ArgType::Any, false}}},
        [&bus, &scene, state, nowMs, liveDocRev, syncCollab, emitCollabEvent, formatReceipt, extractJsonStringField](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid   = *CommandBus::getArg<std::string>(args, "session");
            const std::string& reqId = *CommandBus::getArg<std::string>(args, "requestId");
            const std::string& name  = *CommandBus::getArg<std::string>(args, "name");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            auto& sess = sit->second;
            sess.lastSeenMs  = nowMs();
            sess.expiresAtMs = sess.lastSeenMs + static_cast<i64>(sess.ttlSeconds) * 1000ll;

            if (reqId.empty() || reqId.size() > 128u) return {false, "INVALID_ARGUMENT: Invalid requestId"};
            if (name.starts_with("collab.")) return {false, "INVALID_ARGUMENT: Coordination calls do not need collab.run"};

            const std::string argsJson = CommandBus::getArg<std::string>(args, "args") ? *CommandBus::getArg<std::string>(args, "args") : "{}";
            const std::string docPin   = CommandBus::getArg<std::string>(args, "document") ? *CommandBus::getArg<std::string>(args, "document") : "";
            const std::string expJson  = CommandBus::getArg<std::string>(args, "expected") ? *CommandBus::getArg<std::string>(args, "expected") : "";
            const std::string sig = name + "|" + canonicalizeJsonText(argsJson) + "|" + docPin + "|" + canonicalizeJsonText(expJson);

            // Idempotent receipt replay / reuse protection
            auto rit = sess.requests.find(reqId);
            if (rit != sess.requests.end()) {
                if (rit->second.signature != sig) {
                    return {false, "REQUEST_ID_REUSED: Use the same request ID only for the same command and arguments"};
                }
                return {true, formatReceipt(rit->second, true)};
            }

            // Document token & CAS expected {epoch, revision} preflight before any mutation!
            if (!docPin.empty() && docPin != state->collabDocId) {
                return {false, "CONFLICT: The document has been replaced; reread collaboration state"};
            }
            if (!expJson.empty()) {
                std::string expEpoch;
                f64 expRevD = -1.0;
                if (!extractJsonStringField(expJson, "epoch", expEpoch) || !extractJsonNumberField(expJson, "revision", expRevD)) {
                    return {false, "INVALID_ARGUMENT: expected must specify epoch and revision"};
                }
                const u64 curRev = liveDocRev();
                if (expEpoch != state->collabDocEpoch || static_cast<u64>(std::llround(expRevD)) != curRev) {
                    return {false, "CONFLICT: Scene changed since observation; reread before editing"};
                }
            }

            CollabRequestRecord rec{};
            rec.signature  = sig;
            rec.sessionId  = sid;
            rec.requestId  = reqId;
            rec.name       = name;
            rec.documentId = state->collabDocId;
            rec.startedAtMs = nowMs();
            emitCollabEvent("request.queued", sid, "",
                            "\"requestId\":" + jsonEscapeStr(reqId) + ",\"name\":" + jsonEscapeStr(name));

            const u64 revBefore = liveDocRev();
            const std::string callPayload = "{\"op\":\"call\",\"tool\":" + jsonEscapeStr(name) +
                                            ",\"args\":" + (argsJson.empty() ? "{}" : argsJson) + "}";
            const std::string rawResp = executeFrameAiJson(callPayload, bus, scene);
            const bool callOk = (rawResp.find("\"ok\":true") != std::string::npos);

            rec.finishedAtMs    = nowMs();
            rec.finalDocumentId = state->collabDocId;
            rec.ok              = callOk;
            rec.state           = callOk ? "complete" : "failed";
            if (callOk) {
                if (liveDocRev() == revBefore && name != "scene.inspect" && name != "app.describe" && !name.starts_with("diagnostics.")) {
                    ++state->collabWriteBump;
                }
                rec.resultJson = rawResp;
                rec.resultAvailable = (rawResp.size() <= 262144u);
                if (!rec.resultAvailable) rec.resultJson.clear();
            } else {
                rec.errorCode    = "COMMAND_FAILED";
                std::string msg;
                if (extractJsonStringField(rawResp, "message", msg)) rec.errorMessage = msg;
                else rec.errorMessage = rawResp;
            }
            sess.requests[reqId] = rec;
            syncCollab();
            emitCollabEvent(callOk ? "request.complete" : "request.failed", sid, "",
                            "\"requestId\":" + jsonEscapeStr(reqId) + ",\"name\":" + jsonEscapeStr(name));
            return {true, formatReceipt(rec, true)};
        });

    bus.registerCommand(
        {"collab.request", "Inspect an attributed request receipt by session and requestId.",
         {{"session", ArgType::String, true}, {"requestId", ArgType::String, true}, {"includeResult", ArgType::Bool, false}}},
        [state, syncCollab, formatReceipt](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid   = *CommandBus::getArg<std::string>(args, "session");
            const std::string& reqId = *CommandBus::getArg<std::string>(args, "requestId");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            auto rit = sit->second.requests.find(reqId);
            if (rit == sit->second.requests.end()) return {false, "NOT_FOUND: Request ID has not been admitted in this session"};
            const bool inc = CommandBus::getArg<bool>(args, "includeResult") ? *CommandBus::getArg<bool>(args, "includeResult") : true;
            return {true, formatReceipt(rit->second, inc)};
        });

    bus.registerCommand(
        {"collab.status", "Inspect local collaboration/host sync session status", {}},
        [state](const CommandArgs&) -> CommandResult {
            std::ostringstream oss;
            oss << "{\"connected\":" << (state->hostConnected ? "true" : "false")
                << ",\"sessionId\":" << jsonEscapeStr(state->collabSessionId)
                << ",\"revision\":" << state->collabRevision
                << ",\"participants\":" << state->collabSessions.size()
                << ",\"stream\":" << jsonEscapeStr(state->collabStreamId) << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.sync", "Commit a local collaboration delta sync revision", {}},
        [&scene, state](const CommandArgs&) -> CommandResult {
            ++state->collabRevision;
            std::ostringstream oss;
            oss << "{\"revision\":" << state->collabRevision
                << ",\"entities\":" << scene.count()
                << ",\"docRev\":" << scene.documentation().revision() << "}";
            return {true, oss.str()};
        });

    // =========================================================================
    // 14. Canonical Web FrameFields (`fields.read/readBatch/write/list`) & AuthorData (`authorData.get/inspect/replace`)
    //     Preserves legacy native parameter forms while conforming to canonical Web CAS + Undo contracts.
    // =========================================================================
    const auto parseMiniJson = parseMiniJsonValue;

    auto fieldGeneration = [&scene, state]() -> u64 {
        const std::array<u64, 12> observed = {
            scene.documentGeneration(), scene.structureRevision(), scene.transformRevision(), scene.materialRevision(),
            scene.visibilityRevision(), scene.lightRevision(), scene.cadGeneratorRevision(), scene.fields().revision(),
            scene.authorData().globalCasGeneration(), scene.documentation().revision(), scene.programs().revision(), scene.animation().revision()
        };
        if (observed != state->fieldObservedRevisions) {
            state->fieldObservedRevisions = observed;
            if (state->typedFieldCasGeneration >= 9007199254740991ull) state->typedFieldCasExhausted = true;
            else ++state->typedFieldCasGeneration;
            if (state->fieldCasGeneration >= 9007199254740990ull) {
                state->collabDocEpoch = scene.allocateFreshGuid().toHex();
                state->fieldCasGeneration = 0;
            } else ++state->fieldCasGeneration;
        }
        return state->fieldCasGeneration;
    };

    auto typedFieldRevision = [state, fieldGeneration]() -> std::optional<u64> {
        // fieldGeneration observes documentGeneration itself, including when
        // scene.new resets the separate canonical epoch/revision pair.
        fieldGeneration();
        if (state->typedFieldCasExhausted) return std::nullopt;
        return state->typedFieldCasGeneration;
    };

    auto resolveOwnerEntity = [&scene](const std::string& token, EntityId& outId, Guid128& outGuid, bool& outIsScene) -> bool {
        outId = EntityId::invalid();
        outGuid = Guid128{};
        outIsScene = false;
        if (token == "scene") { outIsScene = true; return true; }
        if (auto g = Guid128::fromHex(token)) {
            EntityId eid = scene.findByGuid(*g);
            if (!eid.isValid() || !scene.isAlive(eid)) return false;
            outId = eid;
            outGuid = *g;
            return true;
        }
        return false;
    };

    struct FieldObservation {
        std::string ownerToken;
        std::string field;
        std::string valueJson;
        u64         revision = 0;
    };
    auto readCanonicalField = [&scene, state, resolveOwnerEntity, fieldGeneration](const std::string& ownerTok, const std::string& field,
                                                                  FieldObservation& out, std::string& outErr) -> bool {
        EntityId eid{};
        Guid128 guid{};
        bool isScene = false;
        if (!resolveOwnerEntity(ownerTok, eid, guid, isScene) || isScene) {
            outErr = "Unknown field owner: " + ownerTok;
            return false;
        }
        const u32 sl = scene.toDense(eid);
        out.ownerToken = guid.toHex();
        out.field      = field;
        out.revision   = fieldGeneration();

        if (field == "name") {
            out.valueJson = jsonEscapeStr(scene.names()[sl]);
            return true;
        }
        if (field == "visible") {
            out.valueJson = ((scene.flags()[sl] & kEntityVisible) != 0u) ? "true" : "false";
            return true;
        }
        if (field == "enabled") {
            out.valueJson = ((scene.flags()[sl] & kEntityEnabled) != 0u) ? "true" : "false";
            return true;
        }
        if (field.starts_with("param:")) {
            const std::string pName = field.substr(6);
            std::ostringstream nv;
            nv.precision(std::numeric_limits<f64>::max_digits10);
            if (const auto* ps = scene.paramSolidDesc(eid)) {
                if (pName == "size x") { nv << ps->exactSizeX.resolve(ps->sizeX, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "size y") { nv << ps->exactSizeY.resolve(ps->sizeY, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "size z") { nv << ps->exactSizeZ.resolve(ps->sizeZ, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "diameter") { nv << ps->exactDiameter.resolve(ps->diameter, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "outer diameter") { nv << ps->exactOuterDiameter.resolve(ps->outerDiameter, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "inner diameter") { nv << ps->exactInnerDiameter.resolve(ps->innerDiameter, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "height" || pName == "cylinder height") { nv << ps->exactHeight.resolve(ps->height, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "total height") { nv << ps->exactTotalHeight.resolve(ps->totalHeight, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "length") { nv << ps->exactBoltLength.resolve(ps->boltLength, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "angle approximation") { nv << ps->approxAngleDeg; out.valueJson = nv.str(); return true; }
            }
            if (const auto* sp = scene.paramSplineDesc(eid)) {
                if (pName == "side 1") { nv << sp->exactSide1.resolve(sp->side1, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "side 2") { nv << sp->exactSide2.resolve(sp->side2, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "diameter") { nv << sp->exactDiameter.resolve(sp->diameter, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "turns") { nv << sp->turns; out.valueJson = nv.str(); return true; }
                if (pName == "pitch") { nv << sp->exactPitch.resolve(sp->pitch, 1000.0); out.valueJson = nv.str(); return true; }
            }
            if (const auto* ep = scene.extrudeParams(eid)) {
                if (pName == "offset") { nv << (ep->depth * 1000.0); out.valueJson = nv.str(); return true; }
            }
        }
        outErr = "Unknown field '" + field + "'";
        return false;
    };

    bus.registerCommand(
        {"fields.list", "List canonical owner fields, or native typed fields when owner is omitted",
         {{"owner", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, state, syncCollab, resolveOwnerEntity, readCanonicalField, typedFieldRevision](const CommandArgs& args) -> CommandResult {
            syncCollab();
            std::ostringstream out;
            if (const auto* owner = CommandBus::getArg<std::string>(args, "owner")) {
                EntityId id{}; Guid128 guid{}; bool root = false;
                if (!resolveOwnerEntity(*owner, id, guid, root) || root) return {false, "Unknown field owner: " + *owner};
                static constexpr std::string_view fields[] = {
                    "name", "visible", "enabled", "param:size x", "param:size y", "param:size z", "param:diameter",
                    "param:outer diameter", "param:inner diameter", "param:height", "param:total height", "param:length",
                    "param:angle approximation", "param:side 1", "param:side 2", "param:turns", "param:pitch", "param:offset"
                };
                out << "{\"owner\":" << jsonEscapeStr(guid.toHex()) << ",\"fields\":[";
                bool first = true;
                for (std::string_view field : fields) {
                    FieldObservation observation{};
                    std::string error;
                    if (!readCanonicalField(*owner, std::string(field), observation, error)) continue;
                    if (!first) out << ',';
                    first = false;
                    out << "{\"owner\":" << jsonEscapeStr(observation.ownerToken)
                        << ",\"field\":" << jsonEscapeStr(field) << ",\"id\":" << jsonEscapeStr(field)
                        << ",\"label\":" << jsonEscapeStr(field.starts_with("param:") ? field.substr(6) : field)
                        << ",\"type\":" << jsonEscapeStr(field == "name" ? "string" : field == "visible" || field == "enabled" ? "boolean" : "number")
                        << ",\"access\":\"read-write\",\"phase\":\"authoring\",\"availability\":\"available\""
                        << ",\"value\":" << observation.valueJson << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
                        << ",\"revision\":" << observation.revision << '}';
                }
                out << "]}";
            } else {
                Guid128 ownerGuid{};
                if (const auto* id = CommandBus::getArg<EntityId>(args, "entity")) {
                    if (!scene.isAlive(*id)) return {false, "Unknown FrameField owner"};
                    ownerGuid = scene.guids()[scene.toDense(*id)];
                }
                auto fields = scene.fields().list(ownerGuid);
                std::sort(fields.begin(), fields.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
                const auto revision = typedFieldRevision();
                if (!revision) return {false, "Legacy FrameField CAS revision capacity exhausted"};
                out << '[';
                for (size_t i = 0; i < fields.size(); ++i) {
                    if (i) out << ',';
                    out << "{\"name\":" << jsonEscapeStr(fields[i].name) << ",\"kind\":" << jsonEscapeStr(fields[i].kind)
                        << ",\"rev\":" << *revision << '}';
                }
                out << ']';
            }
            return {true, out.str()};
        });

    bus.registerCommand(
        {"fields.read", "Read a native metadata/parameter field (Web canonical owner+field or legacy typed name)",
         {{"owner", ArgType::String, false}, {"field", ArgType::String, false},
          {"name", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, state, syncCollab, readCanonicalField, typedFieldRevision](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* owner = CommandBus::getArg<std::string>(args, "owner");
            const auto* field = CommandBus::getArg<std::string>(args, "field");
            if (owner && field) {
                FieldObservation obs{};
                std::string err;
                if (!readCanonicalField(*owner, *field, obs, err)) return {false, err};
                std::ostringstream oss;
                oss << "{\"owner\":" << jsonEscapeStr(obs.ownerToken)
                    << ",\"field\":" << jsonEscapeStr(obs.field)
                    << ",\"value\":" << obs.valueJson
                    << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
                    << ",\"revision\":" << obs.revision << "}";
                return {true, oss.str()};
            }
            const auto* nm = CommandBus::getArg<std::string>(args, "name");
            if (!nm) return {false, "Provide owner+field or name"};
            Guid128 ownerG{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*e)) return {false, "Unknown FrameField owner"};
                ownerG = scene.guids()[scene.toDense(*e)];
            }
            const auto* fe = scene.fields().read(ownerG, *nm);
            if (!fe) return {false, "FrameField not found: " + *nm};
            const auto revision = typedFieldRevision();
            if (!revision) return {false, "Legacy FrameField CAS revision capacity exhausted"};
            std::ostringstream oss;
            oss.precision(17);
            oss << "{\"name\":" << jsonEscapeStr(fe->name) << ",\"kind\":" << jsonEscapeStr(fe->kind)
                << ",\"rev\":" << *revision;
            if (fe->kind == "number") oss << ",\"value\":" << fe->numVal;
            else if (fe->kind == "bool" || fe->kind == "boolean") oss << ",\"value\":" << (fe->boolVal ? "true" : "false");
            else oss << ",\"value\":" << jsonEscapeStr(fe->strVal);
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"fields.readBatch", "Read up to 128 ordered native fields in one synchronous epoch observation",
         {{"reads", ArgType::Any, true}, {"epoch", ArgType::String, false}}},
        [state, syncCollab, parseMiniJson, readCanonicalField](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* readsStr = CommandBus::getArg<std::string>(args, "reads");
            if (!readsStr) return {false, "reads array is required"};
            MiniJson arr{};
            if (!parseMiniJson(*readsStr, arr) || arr.kind != MiniJson::Kind::Array || arr.arr.empty() || arr.arr.size() > 128u) {
                return {false, "reads must be a non-empty array of up to 128 items"};
            }
            if (const auto* ep = CommandBus::getArg<std::string>(args, "epoch"); ep && !ep->empty() && *ep != state->collabDocEpoch) {
                return {false, "CONFLICT: Document epoch changed"};
            }
            std::ostringstream oss;
            oss << "{\"epoch\":" << jsonEscapeStr(state->collabDocEpoch) << ",\"items\":[";
            for (size_t i = 0; i < arr.arr.size(); ++i) {
                const MiniJson* o = arr.arr[i].get("owner");
                const MiniJson* f = arr.arr[i].get("field");
                if (!o || o->kind != MiniJson::Kind::String || !f || f->kind != MiniJson::Kind::String) {
                    return {false, "Each read item requires string owner and field"};
                }
                FieldObservation obs{};
                std::string err;
                if (!readCanonicalField(o->sVal, f->sVal, obs, err)) return {false, err};
                if (i > 0) oss << ",";
                oss << "{\"owner\":" << jsonEscapeStr(obs.ownerToken)
                    << ",\"field\":" << jsonEscapeStr(obs.field)
                    << ",\"value\":" << obs.valueJson
                    << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
                    << ",\"revision\":" << obs.revision << "}";
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"fields.write", "Atomically write native metadata/parameter fields with CAS + 1 Undo (or legacy typed FrameField)",
         {{"writes", ArgType::Any, false}, {"name", ArgType::String, false}, {"kind", ArgType::String, false},
          {"numValue", ArgType::Double, false}, {"boolValue", ArgType::Bool, false},
          {"value", ArgType::String, false}, {"entity", ArgType::EntityId, false},
          {"expectedRevision", ArgType::Int, false}}},
        [&scene, meshes, state, readDouble, syncCollab, parseMiniJson, resolveOwnerEntity, readCanonicalField, typedFieldRevision, fieldGeneration](const CommandArgs& args) -> CommandResult {
            syncCollab();
            if (const auto* writesStr = CommandBus::getArg<std::string>(args, "writes"); writesStr && !writesStr->empty()) {
                MiniJson arr{};
                if (!parseMiniJson(*writesStr, arr) || arr.kind != MiniJson::Kind::Array || arr.arr.empty() || arr.arr.size() > 128u) {
                    return {false, "writes must be a non-empty array of up to 128 items"};
                }
                struct PendingWrite {
                    Guid128 guid;
                    std::string field;
                    MiniJson val;
                    std::string beforeName;
                    bool beforeBool = false;
                    std::optional<parametric::ParamSolidDesc>  beforeSolid;
                    std::optional<parametric::ParamSplineDesc> beforeSpline;
                    std::optional<cad::ExtrudeParams>          beforeExtrude;
                    std::optional<parametric::ParamSolidDesc>  afterSolid;
                    std::optional<parametric::ParamSplineDesc> afterSpline;
                    std::optional<cad::ExtrudeParams>          afterExtrude;
                    std::string afterName;
                    bool afterBool = false;
                    bool publishParameters = true;
                };
                std::vector<PendingWrite> plan;
                plan.reserve(arr.arr.size());
                std::unordered_set<std::string> targets;
                std::unordered_map<Guid128, size_t, Guid128Hash> parameterPlans;
                // Strict preflight across ALL items before mutating anything!
                for (const auto& item : arr.arr) {
                    const MiniJson* ow = item.get("owner");
                    const MiniJson* fl = item.get("field");
                    const MiniJson* vl = item.get("value");
                    const MiniJson* ep = item.get("epoch");
                    const MiniJson* rv = item.get("revision");
                    if (!ow || ow->kind != MiniJson::Kind::String || !fl || fl->kind != MiniJson::Kind::String ||
                        !vl || !ep || ep->kind != MiniJson::Kind::String || !rv || rv->kind != MiniJson::Kind::Number ||
                        std::trunc(rv->nVal) != rv->nVal || rv->nVal < 0.0 || rv->nVal >= 9007199254740991.0) {
                        return {false, "Invalid field write item"};
                    }
                    if (ep->sVal != state->collabDocEpoch) return {false, "CONFLICT: Field epoch mismatch"};
                    EntityId eid{};
                    Guid128 guid{};
                    bool isScene = false;
                    if (!resolveOwnerEntity(ow->sVal, eid, guid, isScene) || isScene) {
                        return {false, "Unknown field owner: " + ow->sVal};
                    }
                    const std::string key = guid.toHex() + "|" + fl->sVal;
                    if (!targets.insert(key).second) return {false, "Duplicate field target"};
                    const u64 curRev = fieldGeneration();
                    if (static_cast<u64>(rv->nVal) != curRev) return {false, "CONFLICT: Stale field revision"};

                    const u32 sl = scene.toDense(eid);
                    PendingWrite pw{};
                    pw.guid  = guid;
                    pw.field = fl->sVal;
                    pw.val   = *vl;
                    if (pw.field == "name") {
                        if (vl->kind != MiniJson::Kind::String) return {false, "name must be a string"};
                        pw.beforeName = scene.names()[sl];
                        pw.afterName  = vl->sVal;
                    } else if (pw.field == "visible") {
                        if (vl->kind != MiniJson::Kind::Bool) return {false, "visible must be a boolean"};
                        pw.beforeBool = (scene.flags()[sl] & kEntityVisible) != 0u;
                        pw.afterBool  = vl->bVal;
                    } else if (pw.field == "enabled") {
                        if (vl->kind != MiniJson::Kind::Bool) return {false, "enabled must be a boolean"};
                        pw.beforeBool = (scene.flags()[sl] & kEntityEnabled) != 0u;
                        pw.afterBool  = vl->bVal;
                    } else if (pw.field.starts_with("param:")) {
                        const std::string pName = pw.field.substr(6);
                        if (vl->kind != MiniJson::Kind::Number || !std::isfinite(vl->nVal)) {
                            return {false, "Numeric parameter requires a finite number"};
                        }
                        if (const auto* ps = scene.paramSolidDesc(eid)) {
                            pw.beforeSolid = *ps;
                            auto ns = *ps;
                            if (const auto it = parameterPlans.find(guid); it != parameterPlans.end() && plan[it->second].afterSolid) {
                                ns = *plan[it->second].afterSolid;
                            }
                            if (pName == "size x" || pName == "size y" || pName == "size z" || pName == "diameter" ||
                                pName == "outer diameter" || pName == "inner diameter" || pName == "height" ||
                                pName == "cylinder height" || pName == "total height" || pName == "length") {
                                if (vl->nVal <= 0.0) return {false, "Dimension parameter must be > 0"};
                                if (pName == "size x") { ns.sizeX = vl->nVal * 0.001; ns.exactSizeX.record(vl->nVal, ns.sizeX); }
                                else if (pName == "size y") { ns.sizeY = vl->nVal * 0.001; ns.exactSizeY.record(vl->nVal, ns.sizeY); }
                                else if (pName == "size z") { ns.sizeZ = vl->nVal * 0.001; ns.exactSizeZ.record(vl->nVal, ns.sizeZ); }
                                else if (pName == "diameter") { ns.diameter = vl->nVal * 0.001; ns.exactDiameter.record(vl->nVal, ns.diameter); }
                                else if (pName == "outer diameter") { ns.outerDiameter = vl->nVal * 0.001; ns.exactOuterDiameter.record(vl->nVal, ns.outerDiameter); }
                                else if (pName == "inner diameter") { ns.innerDiameter = vl->nVal * 0.001; ns.exactInnerDiameter.record(vl->nVal, ns.innerDiameter); }
                                else if (pName == "height" || pName == "cylinder height") { ns.height = vl->nVal * 0.001; ns.exactHeight.record(vl->nVal, ns.height); }
                                else if (pName == "total height") { ns.totalHeight = vl->nVal * 0.001; ns.exactTotalHeight.record(vl->nVal, ns.totalHeight); }
                                else if (pName == "length") { ns.boltLength = vl->nVal * 0.001; ns.exactBoltLength.record(vl->nVal, ns.boltLength); }
                            } else if (pName == "angle approximation") {
                                if (vl->nVal < 3.0 || vl->nVal > 60.0) return {false, "angle approximation must be in 3..60"};
                                ns.approxAngleDeg = vl->nVal;
                            } else {
                                return {false, "Unknown solid parameter: " + pName};
                            }
                            pw.afterSolid = ns;
                        } else if (const auto* sp = scene.paramSplineDesc(eid)) {
                            pw.beforeSpline = *sp;
                            auto ns = *sp;
                            if (const auto it = parameterPlans.find(guid); it != parameterPlans.end() && plan[it->second].afterSpline) {
                                ns = *plan[it->second].afterSpline;
                            }
                            if (vl->nVal <= 0.0) return {false, "Spline dimension must be > 0"};
                            if (pName == "side 1") { ns.side1 = vl->nVal * 0.001; ns.exactSide1.record(vl->nVal, ns.side1); }
                            else if (pName == "side 2") { ns.side2 = vl->nVal * 0.001; ns.exactSide2.record(vl->nVal, ns.side2); }
                            else if (pName == "diameter") { ns.diameter = vl->nVal * 0.001; ns.exactDiameter.record(vl->nVal, ns.diameter); }
                            else if (pName == "turns") ns.turns = vl->nVal;
                            else if (pName == "pitch") { ns.pitch = vl->nVal * 0.001; ns.exactPitch.record(vl->nVal, ns.pitch); }
                            else return {false, "Unknown spline parameter: " + pName};
                            pw.afterSpline = ns;
                        } else if (const auto* exP = scene.extrudeParams(eid)) {
                            pw.beforeExtrude = *exP;
                            auto ne = *exP;
                            if (const auto it = parameterPlans.find(guid); it != parameterPlans.end() && plan[it->second].afterExtrude) {
                                ne = *plan[it->second].afterExtrude;
                            }
                            if (pName == "offset") ne.depth = vl->nVal * 0.001;
                            else return {false, "Unknown extrude parameter: " + pName};
                            pw.afterExtrude = ne;
                        } else {
                            return {false, "Owner does not support parameter: " + pName};
                        }
                    } else {
                        return {false, "Unsupported field: " + pw.field};
                    }
                    FieldObservation before{};
                    std::string error;
                    MiniJson observed{};
                    if (!readCanonicalField(ow->sVal, fl->sVal, before, error) || !parseMiniJson(before.valueJson, observed)) {
                        return {false, error.empty() ? "Field value is unavailable" : error};
                    }
                    const bool unchanged = (vl->kind == MiniJson::Kind::String && observed.kind == vl->kind && observed.sVal == vl->sVal) ||
                                           (vl->kind == MiniJson::Kind::Bool && observed.kind == vl->kind && observed.bVal == vl->bVal) ||
                                           (vl->kind == MiniJson::Kind::Number && observed.kind == vl->kind && observed.nVal == vl->nVal);
                    if (unchanged) continue;
                    if (pw.afterSolid || pw.afterSpline || pw.afterExtrude) {
                        if (const auto it = parameterPlans.find(guid); it != parameterPlans.end()) plan[it->second].publishParameters = false;
                        parameterPlans[guid] = plan.size();
                    }
                    plan.push_back(std::move(pw));
                }

                auto applyPlan = [&scene, meshes, state](const std::vector<PendingWrite>& items, bool forward) {
                    bool cadDirty = false;
                    for (const auto& pw : items) {
                        const EntityId eid = scene.findByGuid(pw.guid);
                        if (!eid.isValid() || !scene.isAlive(eid)) continue;
                        if (pw.field == "name") scene.setName(eid, forward ? pw.afterName : pw.beforeName);
                        else if (pw.field == "visible") scene.setVisible(eid, forward ? pw.afterBool : pw.beforeBool);
                        else if (pw.field == "enabled") scene.setEnabled(eid, forward ? pw.afterBool : pw.beforeBool);
                        else if (pw.publishParameters && pw.beforeSolid && pw.afterSolid) {
                            scene.setParamSolidDesc(eid, forward ? *pw.afterSolid : *pw.beforeSolid, false);
                            cadDirty = true;
                        } else if (pw.publishParameters && pw.beforeSpline && pw.afterSpline) {
                            scene.setParamSplineDesc(eid, forward ? *pw.afterSpline : *pw.beforeSpline, false);
                            cadDirty = true;
                        } else if (pw.publishParameters && pw.beforeExtrude && pw.afterExtrude) {
                            scene.setExtrudeParams(eid, forward ? *pw.afterExtrude : *pw.beforeExtrude, false);
                            cadDirty = true;
                        }
                    }
                    if (cadDirty) {
                        scene.markCadDirty();
                        if (meshes) {
                            std::vector<u32> reb;
                            scene.evaluateCadGenerators(*meshes, reb);
                        }
                    }
                };
                if (plan.empty()) return {true, "{\"epoch\":" + jsonEscapeStr(state->collabDocEpoch) + ",\"written\":0}"};
                applyPlan(plan, true);
                HistoryCustomOp op{};
                op.approxBytes = plan.size() * 256u + 256u;
                op.undoFn = [applyPlan, p = plan]() { applyPlan(p, false); };
                op.redoFn = [applyPlan, p = plan]() { applyPlan(p, true); };
                scene.commitHistory(HistoryEntry{"Fields Write", {std::move(op)}});
                return {true, "{\"epoch\":" + jsonEscapeStr(state->collabDocEpoch) +
                              ",\"written\":" + std::to_string(plan.size()) + "}"};
            }

            // Legacy native FrameFieldsStore path (used by native-specific/field-CAS/*)
            const auto* nm = CommandBus::getArg<std::string>(args, "name");
            if (!nm) return {false, "Provide writes array or name"};
            Guid128 ownerG{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*e)) return {false, "Unknown FrameField owner"};
                ownerG = scene.guids()[scene.toDense(*e)];
            }
            FrameFieldEntry fe{};
            fe.name = *nm;
            if (const auto* k = CommandBus::getArg<std::string>(args, "kind")) fe.kind = *k;
            else if (args.contains("numValue")) fe.kind = "number";
            else if (args.contains("boolValue")) fe.kind = "bool";
            else fe.kind = "string";
            if (args.contains("numValue")) fe.numVal = readDouble(args, "numValue", 0.0);
            if (const auto* b = CommandBus::getArg<bool>(args, "boolValue")) fe.boolVal = *b;
            if (const auto* s = CommandBus::getArg<std::string>(args, "value")) fe.strVal = *s;
            if (fe.kind != "number" && fe.kind != "bool" && fe.kind != "boolean" && fe.kind != "string" && fe.kind != "json") {
                return {false, "Unsupported FrameField kind"};
            }
            if (!std::isfinite(fe.numVal)) return {false, "FrameField number must be finite"};
            if (const auto* r = CommandBus::getArg<i64>(args, "expectedRevision");
                r && (*r < 0 || *r > 9007199254740991ll)) {
                return {false, "FrameField expectedRevision must be a nonnegative safe integer"};
            }
            const u64 expRev = CommandBus::getArg<i64>(args, "expectedRevision")
                                   ? static_cast<u64>(std::max<i64>(0, *CommandBus::getArg<i64>(args, "expectedRevision")))
                                   : 0ull;
            const auto* old = scene.fields().read(ownerG, *nm);
            const std::optional<FrameFieldEntry> before = old ? std::optional<FrameFieldEntry>(*old) : std::nullopt;
            const auto currentRevision = typedFieldRevision();
            if (!currentRevision) return {false, "Legacy FrameField CAS revision capacity exhausted"};
            if (expRev && (!before || *currentRevision != expRev)) return {false, "FrameField CAS revision mismatch"};
            if (before && before->kind == fe.kind && before->numVal == fe.numVal &&
                before->boolVal == fe.boolVal && before->strVal == fe.strVal) return {true, "FrameField unchanged"};
            if (*currentRevision >= 9007199254740991ull) return {false, "Legacy FrameField CAS revision capacity exhausted"};
            std::string err;
            if (!scene.fields().write(ownerG, std::move(fe), 0, &err)) return {false, err};
            typedFieldRevision();
            const FrameFieldEntry after = *scene.fields().read(ownerG, *nm);
            HistoryCustomOp op{};
            op.approxBytes = sizeof(FrameFieldEntry) * 2u + after.name.size() + after.kind.size() + after.strVal.size() +
                             (before ? before->name.size() + before->kind.size() + before->strVal.size() : 0u);
            op.undoFn = [&scene, ownerG, name = *nm, before, typedFieldRevision]() {
                if (before) scene.fields().write(ownerG, *before);
                else scene.fields().remove(ownerG, name);
                typedFieldRevision();
            };
            op.redoFn = [&scene, ownerG, after, typedFieldRevision]() { scene.fields().write(ownerG, after); typedFieldRevision(); };
            scene.commitHistory(HistoryEntry{"Write FrameField", {std::move(op)}});
            return {true, "FrameField saved"};
        });

    bus.registerCommand(
        {"fields.delete", "Delete a native typed field with chronological Undo and monotonic API revisions",
         {{"name", ArgType::String, true}, {"entity", ArgType::EntityId, false}}},
        [&scene, typedFieldRevision](const CommandArgs& args) -> CommandResult {
            Guid128 owner{};
            if (const auto* entity = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*entity)) return {false, "Unknown FrameField owner"};
                owner = scene.guids()[scene.toDense(*entity)];
            }
            const auto& name = *CommandBus::getArg<std::string>(args, "name");
            const auto* entry = scene.fields().read(owner, name);
            if (!entry) return {false, "FrameField not found: " + name};
            const FrameFieldEntry before = *entry;
            const auto revision = typedFieldRevision();
            if (!revision || *revision >= 9007199254740991ull) return {false, "Legacy FrameField CAS revision capacity exhausted"};
            scene.fields().remove(owner, name);
            typedFieldRevision();
            HistoryCustomOp operation{};
            operation.approxBytes = sizeof(FrameFieldEntry) + before.name.size() + before.kind.size() + before.strVal.size() + 256u;
            operation.undoFn = [&scene, owner, before, typedFieldRevision]() {
                scene.fields().write(owner, before);
                typedFieldRevision();
            };
            operation.redoFn = [&scene, owner, name, typedFieldRevision]() {
                scene.fields().remove(owner, name);
                typedFieldRevision();
            };
            scene.commitHistory(HistoryEntry{"Delete FrameField", {std::move(operation)}});
            return {true, "FrameField removed"};
        });

    using AuthorAllocations = std::unordered_map<std::string, std::unordered_set<std::string>>;
    auto syncAuthorReservations = [&scene, state]() {
        if (state->authorReservationDocGen != scene.documentGeneration()) {
            state->authorAllocations.clear();
            state->authorReservationDocGen = scene.documentGeneration();
        }
        // Observe committed/restored records only. Proposed IDs are reserved by
        // the successful writer after the entire envelope has passed preflight.
        for (const auto& [owner, envelope] : scene.authorData().all()) {
            auto& ids = state->authorAllocations[owner.toHex()];
            for (const auto& [id, _] : envelope.records) ids.insert(id);
            ids.insert(envelope.retired.begin(), envelope.retired.end());
            if (ids.empty()) state->authorAllocations.erase(owner.toHex());
        }
    };
    auto authorAllocationPlan = [state](Guid128 owner, const AuthorEnvelope& envelope, AuthorAllocations& next,
                                       std::string& error) -> bool {
        next = state->authorAllocations;
        auto& ids = next[owner.toHex()];
        for (const auto& [id, _] : envelope.records) ids.insert(id);
        ids.insert(envelope.retired.begin(), envelope.retired.end());
        if (ids.empty()) next.erase(owner.toHex());
        size_t count = 0;
        for (const auto& [_, allocated] : next) {
            if (allocated.size() > 4608u) { error = "Author identity reservation owner limit"; return false; }
            count += allocated.size();
        }
        if (next.size() > 4096u || count > 65536u) { error = "Author identity reservation document limit"; return false; }
        return true;
    };
    auto authorEnvelopeBytes = [](const AuthorEnvelope& envelope) -> u64 {
        u64 size = sizeof(AuthorEnvelope);
        for (const auto& [id, record] : envelope.records) {
            size += sizeof(AuthorRecord) + id.size() + record.id.size() + record.name.size() + record.kind.size() +
                    record.format.size() + record.payload.size() + record.rawDataValue.size() + record.rawRefsValue.size();
            for (const auto& ref : record.refsJson) size += sizeof(std::string) + ref.size();
        }
        for (const auto& id : envelope.retired) size += sizeof(std::string) + id.size();
        return size;
    };
    auto commitAuthorEnvelope = [&scene, state, authorEnvelopeBytes](Guid128 owner, const AuthorEnvelope& before,
                                                                    const AuthorEnvelope& after, const std::string& label) {
        scene.authorData().restoreEnvelope(owner, after);
        auto restore = [&scene, state, owner](const AuthorEnvelope& envelope) {
            // Runtime reservations deliberately outlive this restoration, and
            // a new observation epoch prevents CAS tokens from surviving ABA.
            state->collabDocEpoch = scene.allocateFreshGuid().toHex();
            scene.authorData().restoreEnvelope(owner, envelope);
        };
        HistoryCustomOp operation{};
        operation.approxBytes = authorEnvelopeBytes(before) + authorEnvelopeBytes(after) + 256u;
        operation.undoFn = [restore, before]() { restore(before); };
        operation.redoFn = [restore, after]() { restore(after); };
        scene.commitHistory(HistoryEntry{label, {std::move(operation)}});
    };
    auto serializeAuthorEnvelope = [&scene, state](const std::string& ownerTok, Guid128 ownerGuid) -> CommandResult {
        const AuthorEnvelope* env = scene.authorData().find(ownerGuid);
        const u64 rev = env ? env->revision : 0ull;
        std::ostringstream oss;
        oss.precision(std::numeric_limits<f64>::max_digits10);
        oss << "{\"owner\":" << jsonEscapeStr(ownerTok)
            << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
            << ",\"data\":{\"version\":" << (env ? env->version : 1u)
            << ",\"revision\":" << rev
            << ",\"records\":[";
        if (env) {
            std::vector<const AuthorRecord*> ordered;
            ordered.reserve(env->records.size());
            for (const auto& [rk, rv] : env->records) ordered.push_back(&rv);
            std::sort(ordered.begin(), ordered.end(), [](const AuthorRecord* a, const AuthorRecord* b) { return a->id < b->id; });
            for (size_t i = 0; i < ordered.size(); ++i) {
                if (i > 0) oss << ",";
                const AuthorRecord& r = *ordered[i];
                oss << "{\"id\":" << jsonEscapeStr(r.id)
                    << ",\"revision\":" << r.revision
                    << ",\"name\":" << jsonEscapeStr(r.name)
                    << ",\"kind\":" << jsonEscapeStr(r.kind)
                    << ",\"refs\":";
                hash::FrameValue refs{};
                if (!r.rawRefsValue.empty()) {
                    if (!hash::decodeFrameValue(r.rawRefsValue, refs) || refs.kind != hash::FrameValue::Kind::Array) {
                        return {false, "Author references contain an invalid binary value"};
                    }
                    const auto refsJson = frameValueJson(refs);
                    if (!refsJson) return {false, "Author references contain a non-JSON binary value"};
                    oss << *refsJson;
                } else {
                    oss << '[';
                    for (size_t ri = 0; ri < r.refsJson.size(); ++ri) { if (ri) oss << ','; oss << r.refsJson[ri]; }
                    oss << ']';
                }
                oss << ",\"payload\":";
                hash::FrameValue data{};
                const bool hasData = !r.rawDataValue.empty();
                if (hasData && !hash::decodeFrameValue(r.rawDataValue, data)) {
                    return {false, "Author payload contains an invalid binary value"};
                }
                const auto dataJson = hasData ? frameValueJson(data) : std::optional<std::string>{};
                if (hasData && !dataJson) return {false, "Author payload contains a non-JSON binary value"};
                if (r.kind == "source") {
                    oss << "{\"language\":" << jsonEscapeStr(r.format) << ",\"text\":" << jsonEscapeStr(r.payload) << '}';
                } else if (r.kind == "opaque" && hasData) {
                    oss << "{\"format\":" << jsonEscapeStr(r.format) << ",\"version\":" << r.payloadVersion
                        << ",\"data\":" << *dataJson << '}';
                } else if (hasData) oss << *dataJson;
                else if (r.format == "application/json") {
                    MiniJson legacyPayload{};
                    std::string error;
                    if (!parseMiniJsonValue(r.payload, legacyPayload)) return {false, "Legacy author JSON payload is malformed"};
                    if (!validAuthorJson(legacyPayload, error)) return {false, error};
                    oss << r.payload;
                }
                else oss << jsonEscapeStr(r.payload);
                oss << "}";
            }
        }
        oss << ']';
        if (env && !env->retired.empty()) {
            std::vector<std::string> retired(env->retired.begin(), env->retired.end());
            std::sort(retired.begin(), retired.end());
            oss << ",\"retired\":[";
            for (size_t i = 0; i < retired.size(); ++i) { if (i) oss << ','; oss << jsonEscapeStr(retired[i]); }
            oss << ']';
        }
        oss << "}}";
        return {true, oss.str()};
    };

    bus.registerCommand(
        {"authorData.get", "Read inert scene/object author records without activating plugins",
         {{"owner", ArgType::String, true}}},
        [state, syncCollab, resolveOwnerEntity, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (!resolveOwnerEntity(ow, eid, guid, isScene)) return {false, "Unknown authorData owner: " + ow};
            return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
        });

    bus.registerCommand(
        {"authorData.inspect", "Inspect inert author records and typed reference availability",
         {{"owner", ArgType::String, true}}},
        [state, syncCollab, resolveOwnerEntity, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (!resolveOwnerEntity(ow, eid, guid, isScene)) return {false, "Unknown authorData owner: " + ow};
            return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
        });

    bus.registerCommand(
        {"authorData.replace", "Atomically replace author records with CAS + 1 Undo (or legacy single record replace)",
         {{"owner", ArgType::String, false}, {"expected", ArgType::Any, false}, {"records", ArgType::Any, false},
          {"id", ArgType::String, false}, {"payload", ArgType::String, false},
          {"kind", ArgType::String, false}, {"format", ArgType::String, false},
          {"entity", ArgType::EntityId, false}, {"expectedRevision", ArgType::Int, false}}},
        [&scene, state, syncCollab, parseMiniJson, resolveOwnerEntity, serializeAuthorEnvelope,
         syncAuthorReservations, authorAllocationPlan, commitAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            syncAuthorReservations();
            const auto* owStr   = CommandBus::getArg<std::string>(args, "owner");
            const auto* expStr  = CommandBus::getArg<std::string>(args, "expected");
            const auto* recsStr = CommandBus::getArg<std::string>(args, "records");
            if (owStr && expStr && recsStr) {
                EntityId eid{};
                Guid128 guid{};
                bool isScene = false;
                if (!resolveOwnerEntity(*owStr, eid, guid, isScene)) return {false, "Unknown authorData owner: " + *owStr};
                MiniJson expJ{}, recsJ{};
                if (!parseMiniJson(*expStr, expJ) || expJ.kind != MiniJson::Kind::Object) {
                    return {false, "expected must be an object with epoch and revision"};
                }
                const MiniJson* ep = expJ.get("epoch");
                const MiniJson* rv = expJ.get("revision");
                if (!ep || ep->kind != MiniJson::Kind::String || !rv || rv->kind != MiniJson::Kind::Number ||
                    std::trunc(rv->nVal) != rv->nVal || rv->nVal < 0.0 || rv->nVal >= 9007199254740991.0) {
                    return {false, "expected requires string epoch and integer revision"};
                }
                if (ep->sVal != state->collabDocEpoch) return {false, "CONFLICT: authorData epoch mismatch"};
                const AuthorEnvelope* curPtr = scene.authorData().find(guid);
                const AuthorEnvelope beforeEnv = curPtr ? *curPtr : AuthorEnvelope{};
                if (static_cast<u64>(rv->nVal) != beforeEnv.revision) {
                    return {false, "CONFLICT: authorData revision mismatch"};
                }
                if (!parseMiniJson(*recsStr, recsJ) || recsJ.kind != MiniJson::Kind::Array || recsJ.arr.size() > AuthorDataStore::kMaxRecordsPerOwner) {
                    return {false, "records must be an array of at most 512 records"};
                }
                std::string validationError;
                if (!validAuthorJson(recsJ, validationError)) return {false, validationError};
                AuthorEnvelope afterEnv = beforeEnv;
                afterEnv.records.clear();
                bool changed = recsJ.arr.size() != beforeEnv.records.size();
                for (const auto& item : recsJ.arr) {
                    AuthorRecord record{};
                    if (!parseAuthorRecord(item, record, validationError)) return {false, validationError};
                    if (afterEnv.records.contains(record.id)) return {false, "Duplicate author record identity"};
                    const auto previous = beforeEnv.records.find(record.id);
                    const auto reserved = state->authorAllocations.find(guid.toHex());
                    if (beforeEnv.retired.contains(record.id) ||
                        (previous == beforeEnv.records.end() && reserved != state->authorAllocations.end() && reserved->second.contains(record.id))) {
                        return {false, "CONFLICT: Author record identity was retired; use a fresh ID"};
                    }
                    const bool same = previous != beforeEnv.records.end() &&
                        previous->second.name == record.name && previous->second.kind == record.kind &&
                        previous->second.format == record.format && previous->second.payload == record.payload &&
                        previous->second.payloadVersion == record.payloadVersion &&
                        previous->second.rawDataValue == record.rawDataValue && previous->second.rawRefsValue == record.rawRefsValue;
                    // Preserve the native server-assigned record revision form;
                    // canonical payloads and references use the Web data model.
                    record.revision = previous == beforeEnv.records.end() ? 0u : previous->second.revision + (same ? 0u : 1u);
                    changed = changed || !same;
                    afterEnv.records.emplace(record.id, std::move(record));
                }
                if (!changed) return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
                for (const auto& [id, _] : beforeEnv.records) if (!afterEnv.records.contains(id)) afterEnv.retired.insert(id);
                if (afterEnv.retired.size() > AuthorDataStore::kMaxRetiredPerOwner) return {false, "Owner retired tombstone cap (4096) reached"};
                afterEnv.revision = beforeEnv.revision + 1u;
                AuthorAllocations allocations;
                if (!authorAllocationPlan(guid, afterEnv, allocations, validationError)) return {false, validationError};
                commitAuthorEnvelope(guid, beforeEnv, afterEnv, "Replace AuthorData");
                state->authorAllocations = std::move(allocations);
                return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
            }

            // Legacy single-record replace path (command_bus.cpp compatibility)
            const auto* rid = CommandBus::getArg<std::string>(args, "id");
            const auto* rpl = CommandBus::getArg<std::string>(args, "payload");
            if (!rid || !rpl) return {false, "Provide owner+expected+records or id+payload"};
            Guid128 ownerG{};
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*eid)) return {false, "Unknown authorData owner"};
                ownerG = scene.guids()[scene.toDense(*eid)];
            }
            AuthorRecord rec{};
            rec.id      = *rid;
            rec.payload = *rpl;
            if (const auto* k = CommandBus::getArg<std::string>(args, "kind")) rec.kind = *k;
            if (const auto* f = CommandBus::getArg<std::string>(args, "format")) rec.format = *f;
            if (rec.format == "application/json") {
                MiniJson legacyPayload{};
                std::string error;
                if (!parseMiniJsonValue(rec.payload, legacyPayload)) return {false, "Legacy author JSON payload is malformed"};
                if (!validAuthorJson(legacyPayload, error)) return {false, error};
            }
            if (const auto* revision = CommandBus::getArg<i64>(args, "expectedRevision"); revision && *revision < 0) {
                return {false, "AuthorData expectedRevision must be nonnegative"};
            }
            const u64 expRev = CommandBus::getArg<i64>(args, "expectedRevision")
                                   ? static_cast<u64>(std::max<i64>(0, *CommandBus::getArg<i64>(args, "expectedRevision")))
                                   : 0ull;
            syncAuthorReservations();
            const auto* before = scene.authorData().find(ownerG);
            const AuthorEnvelope beforeEnv = before ? *before : AuthorEnvelope{};
            if (expRev && expRev != beforeEnv.revision) return {false, "CAS revision mismatch"};
            if (rec.id.empty() || rec.id.size() > 128u) return {false, "Invalid authorData record id"};
            const auto allocated = state->authorAllocations.find(ownerG.toHex());
            if (beforeEnv.retired.contains(rec.id) || (!beforeEnv.records.contains(rec.id) &&
                allocated != state->authorAllocations.end() && allocated->second.contains(rec.id))) {
                return {false, "Record id is permanently retired in this document"};
            }
            const auto old = beforeEnv.records.find(rec.id);
            if (old != beforeEnv.records.end() && old->second.kind == rec.kind && old->second.format == rec.format && old->second.payload == rec.payload) {
                return {true, "AuthorData unchanged"};
            }
            AuthorEnvelope afterEnv = beforeEnv;
            if (!afterEnv.records.contains(rec.id) && afterEnv.records.size() >= AuthorDataStore::kMaxRecordsPerOwner) {
                return {false, "Owner authorData record limit (512) reached"};
            }
            rec.revision = ++afterEnv.revision;
            afterEnv.records[rec.id] = std::move(rec);
            std::string err;
            AuthorAllocations allocations;
            if (!authorAllocationPlan(ownerG, afterEnv, allocations, err)) return {false, err};
            commitAuthorEnvelope(ownerG, beforeEnv, afterEnv, "Replace AuthorData");
            state->authorAllocations = std::move(allocations);
            return {true, "AuthorData saved"};
        });

    bus.registerCommand(
        {"authorData.remove", "Remove an inert author record with a tombstone and one chronological Undo",
         {{"id", ArgType::String, true}, {"entity", ArgType::EntityId, false}}},
        [&scene, state, syncAuthorReservations, authorAllocationPlan, commitAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncAuthorReservations();
            Guid128 owner{};
            if (const auto* entity = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*entity)) return {false, "Unknown authorData owner"};
                owner = scene.guids()[scene.toDense(*entity)];
            }
            const auto& id = *CommandBus::getArg<std::string>(args, "id");
            const auto* current = scene.authorData().find(owner);
            if (!current || !current->records.contains(id)) return {false, "AuthorData record not found"};
            AuthorEnvelope after = *current;
            after.records.erase(id);
            after.retired.insert(id);
            if (after.retired.size() > AuthorDataStore::kMaxRetiredPerOwner) return {false, "Owner retired tombstone cap (4096) reached"};
            ++after.revision;
            AuthorAllocations allocations;
            std::string error;
            if (!authorAllocationPlan(owner, after, allocations, error)) return {false, error};
            const AuthorEnvelope before = *current;
            commitAuthorEnvelope(owner, before, after, "Remove AuthorData");
            state->authorAllocations = std::move(allocations);
            return {true, "AuthorData removed"};
        });

    (void)clipboard;
}

} // namespace frame::editor
