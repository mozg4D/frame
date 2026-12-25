#include "frame_ai_internal.hpp"
#include <bit>
#include <cstring>

namespace frame::editor::ai_detail {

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
    // Unwrap kOpaqueAuthoring wrapper written by HASH import when importLayout is present (C-63 / C29-05).
    const hash::FrameValue* root = &object;
    if (const auto* wrapped = object.findKey("__frameHashOpaqueAuthoring");
        wrapped && wrapped->kind == hash::FrameValue::Kind::Object) {
        root = wrapped;
    }
    const auto* plugin = root->findKey("plugin");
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
        "start fillet type", "end fillet type"
    };
    static const std::unordered_set<std::string> kAllowedLathe = {
        "angle"
    };
    static const std::unordered_set<std::string> kAllowedSweep = {
        "movement"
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
    if (t == "extrude" || t == "lathe" || t == "sweep") {
        SimpleJson obj{};
        if (!parseSimpleJson(pj, obj) || obj.k != SimpleJson::K::Obj) {
            outErr = "Generator params must be an object";
            return false;
        }
        for (const auto& [key, value] : obj.o) {
            bool ok = false;
            if (key == "movement") ok = value.k == SimpleJson::K::Str && (value.s == "tangent" || value.s == "parallel");
            else if (key == "start cap" || key == "end cap") ok = value.k == SimpleJson::K::Bool;
            else if (key == "start fillet type" || key == "end fillet type")
                ok = value.k == SimpleJson::K::Str && (value.s == "round" || value.s == "flat");
            else ok = value.k == SimpleJson::K::Num && std::isfinite(value.n);
            if (!ok) {
                outErr = "Invalid generator parameter '" + key + "'";
                return false;
            }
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
    size_t l = 0, r = text.size();
    while (l < r && std::isspace(static_cast<unsigned char>(text[l]))) ++l;
    while (r > l && std::isspace(static_cast<unsigned char>(text[r - 1]))) --r;
    if (l >= r) return {};
    const std::string_view trimmed = text.substr(l, r - l);
    std::vector<f64> out;
    if (trimmed[0] == '[') {
        SimpleJson root{};
        if (!parseSimpleJson(trimmed, root) || root.k != SimpleJson::K::Arr) return {};
        auto flatten = [&](auto& self, const SimpleJson& node, int depth) -> bool {
            if (depth > 16) return false;
            if (node.k == SimpleJson::K::Num) {
                if (!std::isfinite(node.n)) return false;
                out.push_back(node.n);
                return true;
            }
            if (node.k == SimpleJson::K::Arr) {
                for (const auto& el : node.a) {
                    if (!self(self, el, depth + 1)) return false;
                }
                return true;
            }
            return false;
        };
        if (!flatten(flatten, root, 0)) return {};
        return out;
    }
    // Strict plain finite decimal list (e.g. "42" or "0.2,0.3" or "10 20 30"):
    // reject any stray characters, hex floats, NaN/Inf, or empty/trailing commas.
    size_t i = 0;
    while (i < trimmed.size()) {
        const size_t start = i;
        if (trimmed[i] == '+' || trimmed[i] == '-') ++i;
        if (i >= trimmed.size()) return {};
        bool hasDigit = false;
        if (trimmed[i] == '0' && i + 1 < trimmed.size() && (trimmed[i + 1] == 'x' || trimmed[i + 1] == 'X')) {
            return {};
        }
        while (i < trimmed.size() && std::isdigit(static_cast<unsigned char>(trimmed[i]))) {
            hasDigit = true;
            ++i;
        }
        if (i < trimmed.size() && trimmed[i] == '.') {
            ++i;
            while (i < trimmed.size() && std::isdigit(static_cast<unsigned char>(trimmed[i]))) {
                hasDigit = true;
                ++i;
            }
        }
        if (!hasDigit) return {};
        if (i < trimmed.size() && (trimmed[i] == 'e' || trimmed[i] == 'E')) {
            ++i;
            if (i < trimmed.size() && (trimmed[i] == '+' || trimmed[i] == '-')) ++i;
            const size_t expDigits = i;
            while (i < trimmed.size() && std::isdigit(static_cast<unsigned char>(trimmed[i]))) ++i;
            if (i == expDigits) return {};
        }
        const std::string tok(trimmed.substr(start, i - start));
        char* ep = nullptr;
        const f64 v = std::strtod(tok.c_str(), &ep);
        if (!ep || ep != tok.c_str() + tok.size() || !std::isfinite(v)) return {};
        out.push_back(v);
        if (i >= trimmed.size()) break;
        const size_t sepStart = i;
        while (i < trimmed.size() && std::isspace(static_cast<unsigned char>(trimmed[i]))) ++i;
        bool sawComma = false;
        if (i < trimmed.size() && trimmed[i] == ',') {
            sawComma = true;
            ++i;
            while (i < trimmed.size() && std::isspace(static_cast<unsigned char>(trimmed[i]))) ++i;
        }
        if (sawComma && i >= trimmed.size()) return {}; // trailing comma
        if (!sawComma && i == sepStart) return {};       // trailing garbage attached to number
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
        if (json[p] == '\\' && p + 1 < json.size()) {
            ++p;
            const char esc = json[p++];
            switch (esc) {
                case 'n':  outVal.push_back('\n'); break;
                case 'r':  outVal.push_back('\r'); break;
                case 't':  outVal.push_back('\t'); break;
                case 'b':  outVal.push_back('\b'); break;
                case 'f':  outVal.push_back('\f'); break;
                case '"':  outVal.push_back('"');  break;
                case '\\': outVal.push_back('\\'); break;
                case '/':  outVal.push_back('/');  break;
                default:   outVal.push_back(esc);  break;
            }
        } else {
            outVal.push_back(json[p++]);
        }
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

ScreenPickResult pickSceneAtScreenPx(SceneStore& scene,
                                     const std::vector<CanonicalMesh>* meshes,
                                     const FrameAiSessionState& state,
                                     f64 xCss,
                                     f64 yCss,
                                     bool includeSplines) {
    ScreenPickResult out{};
    if (!std::isfinite(xCss) || !std::isfinite(yCss)) return out;

    JobSystem jobs(1);
    scene.evaluateHierarchy(jobs);

    ViewportCamera cam = state.activeViewCam;
    u32 vw = state.activeViewW, vh = state.activeViewH;
    if (state.viewport.getActive) state.viewport.getActive(cam, vw, vh);
    vw = std::max(vw, 1u);
    vh = std::max(vh, 1u);
    cam.updateMatrices(static_cast<f32>(vw) / static_cast<f32>(vh), {});

    Vec3d rayO{}, rayD{};
    cam.screenToWorldRay(static_cast<f32>(xCss), static_cast<f32>(yCss), vw, vh, rayO, rayD);
    const f64 rayDLen = length(rayD);
    if (rayDLen < 1e-12) return out;
    rayD = rayD * (1.0 / rayDLen);

    f64 bestT = std::numeric_limits<f64>::max();
    const f64 minT = cam.isOrtho() ? -1e9 : 1e-6;

    if (meshes && !meshes->empty()) {
        std::vector<EvaluatedOccurrence> occs;
        scene.collectEvaluatedOccurrences(occs, false);
        for (const auto& occ : occs) {
            if (!occ.ownerId.isValid() || !scene.isAlive(occ.ownerId)) continue;
            if (!scene.isSlotVisibleEffective(scene.toDense(occ.ownerId))) continue;
            if (occ.meshIndex >= meshes->size()) continue;
            const CanonicalMesh& cm = (*meshes)[occ.meshIndex];
            if (cm.indices.size() < 3u || cm.positions.empty()) continue;

            const Mat4d invW = Mat4d::inverseAffine(occ.world);
            const Vec3d lo = invW.transformPoint(rayO);
            const Vec3d ld = invW.transformVector(rayD);
            const f64 ld2 = dot(ld, ld);
            if (ld2 < 1e-24) continue;

            // Quick bounding-sphere reject in local space
            const Vec3d sc{cm.sphere.x, cm.sphere.y, cm.sphere.z};
            const Vec3d oc = lo - sc;
            const f64 b = dot(oc, ld);
            const f64 r = static_cast<f64>(cm.sphere.r) * 1.05 + 1e-4;
            const f64 c = dot(oc, oc) - r * r;
            if (b * b - ld2 * c < 0.0) continue;

            const u32 tc = static_cast<u32>(cm.indices.size() / 3u);
            for (u32 ti = 0; ti < tc; ++ti) {
                const Vec3f& fa = cm.positions[cm.indices[ti * 3u + 0u]];
                const Vec3f& fb = cm.positions[cm.indices[ti * 3u + 1u]];
                const Vec3f& fc = cm.positions[cm.indices[ti * 3u + 2u]];
                const Vec3d a{fa.x, fa.y, fa.z};
                const Vec3d bP{fb.x, fb.y, fb.z};
                const Vec3d cP{fc.x, fc.y, fc.z};
                const Vec3d e1 = bP - a;
                const Vec3d e2 = cP - a;
                const Vec3d h = cross(ld, e2);
                const f64 det = dot(e1, h);
                if (std::abs(det) < 1e-14) continue;
                const f64 invDet = 1.0 / det;
                const Vec3d s = lo - a;
                const f64 u = dot(s, h) * invDet;
                if (u < -1e-6 || u > 1.0 + 1e-6) continue;
                const Vec3d q = cross(s, e1);
                const f64 v = dot(ld, q) * invDet;
                if (v < -1e-6 || u + v > 1.0 + 1e-6) continue;
                const f64 t = dot(e2, q) * invDet;
                if (t > minT && t < bestT) {
                    bestT = t;
                    out.hit       = true;
                    out.isSpline  = false;
                    out.ownerId   = occ.ownerId;
                    out.sourceId  = occ.sourceId;
                    out.meshIndex = occ.meshIndex;
                    out.triIndex  = ti;
                    out.localPos  = lo + ld * t;
                    out.worldPos  = rayO + rayD * t;
                }
            }
        }
    }

    if (includeSplines && !out.hit) {
        f64 bestDistPx = 12.0;
        const Vec2d qPx{xCss, yCss};
        for (u32 i = 0; i < scene.count(); ++i) {
            if (!scene.isSlotVisibleEffective(i)) continue;
            const EntityId eid = scene.entityIds()[i];
            const SplineNodeData* sd = scene.splineData(eid);
            if (!sd || sd->cage.vertices.empty()) continue;
            const Mat4d& wm = scene.worldTransforms()[i];
            const auto& cage = sd->cage;
            for (u32 vi = 0; vi < static_cast<u32>(cage.vertices.size()); ++vi) {
                const Vec3d wp = wm.transformPoint(cage.vertices[vi].pos);
                Vec2f sp{};
                if (!cam.projectWorldToScreen(wp, vw, vh, sp)) continue;
                const f64 d = std::hypot(sp.x - qPx.x, sp.y - qPx.y);
                if (d < bestDistPx) {
                    bestDistPx     = d;
                    out.hit        = true;
                    out.isSpline   = true;
                    out.ownerId    = eid;
                    out.sourceId   = eid;
                    out.splineVert = vi;
                    out.splineSeg  = kInvalidU32;
                    out.localPos   = cage.vertices[vi].pos;
                    out.worldPos   = wp;
                }
            }
            for (u32 si = 0; si < static_cast<u32>(cage.segments.size()); ++si) {
                const auto& seg = cage.segments[si];
                if (seg.a >= cage.vertices.size() || seg.b >= cage.vertices.size()) continue;
                const Vec3d pa = cage.vertices[seg.a].pos;
                const Vec3d pb = cage.vertices[seg.b].pos;
                Vec2f prevSp{};
                Vec3d prevWp{};
                bool hasPrev = false;
                constexpr int kSteps = 16;
                for (int st = 0; st <= kSteps; ++st) {
                    const f64 t = static_cast<f64>(st) / static_cast<f64>(kSteps);
                    const Vec3d lp = spline_edit::evalCubic(pa, seg.ha, seg.hb, pb, t);
                    const Vec3d wp = wm.transformPoint(lp);
                    Vec2f sp{};
                    const bool vis = cam.projectWorldToScreen(wp, vw, vh, sp);
                    if (vis && hasPrev) {
                        const f64 dx = sp.x - prevSp.x, dy = sp.y - prevSp.y;
                        const f64 l2 = dx * dx + dy * dy;
                        const f64 frac = l2 > 1e-12 ? std::clamp(((qPx.x - prevSp.x) * dx + (qPx.y - prevSp.y) * dy) / l2, 0.0, 1.0) : 0.0;
                        const f64 px = prevSp.x + frac * dx, py = prevSp.y + frac * dy;
                        const f64 d = std::hypot(qPx.x - px, qPx.y - py);
                        if (d < bestDistPx) {
                            bestDistPx     = d;
                            out.hit        = true;
                            out.isSpline   = true;
                            out.ownerId    = eid;
                            out.sourceId   = eid;
                            out.splineVert = kInvalidU32;
                            out.splineSeg  = si;
                            out.localPos   = lp;
                            out.worldPos   = prevWp + (wp - prevWp) * frac;
                        }
                    }
                    prevSp = sp;
                    prevWp = wp;
                    hasPrev = vis;
                }
            }
        }
    }

    return out;
}

namespace {

struct ExactF32PosKey {
    u32 x, y, z;
    bool operator==(const ExactF32PosKey&) const = default;
};

struct ExactF32PosHash {
    size_t operator()(const ExactF32PosKey& k) const noexcept {
        u64 h = 14695981039346656037ull;
        auto mix = [&](u64 v) { h ^= v; h *= 1099511628211ull; };
        mix(static_cast<u64>(k.x));
        mix(static_cast<u64>(k.y));
        mix(static_cast<u64>(k.z));
        return static_cast<size_t>(h);
    }
};

inline u32 normF32PosBits(f32 c) noexcept {
    return std::bit_cast<u32>(c == 0.0f ? 0.0f : c);
}

} // namespace

u32 countCanonicalLogicalVertices(const CanonicalMesh& cm) {
    const size_t n = cm.positions.size();
    if (n == 0u) return 0u;
    std::unordered_set<ExactF32PosKey, ExactF32PosHash> seen;
    seen.reserve(n * 2u);
    u32 count = 0u;
    for (size_t i = 0; i < n; ++i) {
        const Vec3f& p = cm.positions[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            ++count;
            continue;
        }
        const ExactF32PosKey key{normF32PosBits(p.x), normF32PosBits(p.y), normF32PosBits(p.z)};
        if (seen.insert(key).second) ++count;
    }
    return count;
}

u32 extractCanonicalLogicalMesh(const CanonicalMesh& cm,
                                std::vector<f32>& outPosMm,
                                std::vector<u32>& outIndices,
                                bool& outAllFinite,
                                bool& outIndicesValid) {
    outPosMm.clear();
    outIndices.clear();
    outAllFinite    = true;
    outIndicesValid = true;
    const size_t n = cm.positions.size();
    if (n == 0u) return 0u;

    std::unordered_map<ExactF32PosKey, u32, ExactF32PosHash> map;
    map.reserve(n * 2u);
    std::vector<u32> vertToLogical(n, 0u);
    outPosMm.reserve(n * 3u);
    u32 logicalCount = 0u;

    for (size_t i = 0; i < n; ++i) {
        const Vec3f& p = cm.positions[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            outAllFinite = false;
            vertToLogical[i] = logicalCount++;
            outPosMm.push_back(p.x * 1000.0f);
            outPosMm.push_back(p.y * 1000.0f);
            outPosMm.push_back(p.z * 1000.0f);
            continue;
        }
        const ExactF32PosKey key{normF32PosBits(p.x), normF32PosBits(p.y), normF32PosBits(p.z)};
        auto [it, inserted] = map.emplace(key, logicalCount);
        if (inserted) {
            ++logicalCount;
            outPosMm.push_back(p.x * 1000.0f);
            outPosMm.push_back(p.y * 1000.0f);
            outPosMm.push_back(p.z * 1000.0f);
        }
        vertToLogical[i] = it->second;
    }

    outIndices.resize(cm.indices.size(), 0u);
    for (size_t k = 0; k < cm.indices.size(); ++k) {
        const u32 vi = cm.indices[k];
        if (vi >= n) {
            outIndicesValid = false;
            outIndices[k] = vi;
        } else {
            outIndices[k] = vertToLogical[vi];
        }
    }
    return logicalCount;
}

} // namespace frame::editor::ai_detail

namespace frame::editor {

std::string canonicalObjectType(const SceneStore& scene, EntityId id) {
    if (!scene.isAlive(id)) return "group";
    if (auto plugin = ai_detail::pluginAuthoring(scene, id)) {
        const auto& type = plugin->findKey("type")->strVal;
        if (!type.empty() && !plugin->findKey("id")->strVal.empty()) return type;
    }
    const u32 slot = scene.toDense(id);
    const auto k = scene.kinds()[slot];
    switch (k) {
    case EntityKind::Group:       return "group";
    case EntityKind::Mesh:        return "mesh";
    case EntityKind::Instance:    return "instance";
    case EntityKind::Symmetry:    return "symmetry";
    case EntityKind::Cloner:      return "cloner";
    case EntityKind::Light: {
        const auto* light = scene.lightParams(id);
        return light && light->kind == LightKind::Point ? "point" : "infinite";
    }
    case EntityKind::Camera:      return "render";
    case EntityKind::Target:      return "target";
    case EntityKind::Spline:      return "spline";
    case EntityKind::SplinePatch: return "spline_patch";
    case EntityKind::Extrude:     return "extrude";
    case EntityKind::Lathe:       return "lathe";
    case EntityKind::Sweep:       return "sweep";
    case EntityKind::Boolean:     return "boolean";
    case EntityKind::Unite:       return "unite";
    case EntityKind::ParamSolid:
        if (const auto* desc = scene.paramSolidDesc(id)) return splineShapeTypeName(desc->shape);
        return "cube";
    case EntityKind::ParamSpline:
        if (const auto* desc = scene.paramSplineDesc(id)) return splineShapeTypeName(desc->shape);
        return "circle";
    case EntityKind::Plant:       return "tree";
    case EntityKind::StockAsset:
        if (const auto* asset = scene.stockAssetParams(id); asset && !asset->kind.empty()) return asset->kind;
        return "car";
    }
    return "group";
}

} // namespace frame::editor
