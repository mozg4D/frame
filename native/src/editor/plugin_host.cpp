#include "editor/plugin_host.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace frame::editor {

namespace {

std::string jsonEsc(std::string_view s) {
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
                constexpr char hex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(hex[static_cast<unsigned char>(c) >> 4u]);
                out.push_back(hex[static_cast<unsigned char>(c) & 15u]);
            } else out.push_back(c);
            break;
        }
    }
    out.push_back('"');
    return out;
}

bool validPluginId(std::string_view id) {
    const auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    return !id.empty() && id.size() <= 128u && alnum(id.front()) &&
           std::all_of(id.begin(), id.end(), [&](char c) { return alnum(c) || c == '-'; });
}

bool validType(std::string_view type, bool tag = false) {
    return !type.empty() && type.size() <= 128u && type.front() >= 'a' && type.front() <= 'z' &&
           std::all_of(type.begin(), type.end(), [&](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || (tag && c == '-');
           });
}

bool validCommandName(std::string_view name) {
    return !name.empty() && name.size() <= 128u &&
           std::all_of(name.begin(), name.end(), [](unsigned char c) { return c > 0x20u && c < 0x7fu; });
}

bool localAssetPath(std::string_view path) {
    if (path.empty() || path.front() == '/' || path.find_first_of("\\:?#") != std::string_view::npos) return false;
    size_t start = 0;
    while (start < path.size()) {
        const size_t end = path.find('/', start);
        const auto part = path.substr(start, end == std::string_view::npos ? path.size() - start : end - start);
        if (part.empty() || part == ".." ||
            std::any_of(part.begin(), part.end(), [](unsigned char c) { return c < 0x20u || c == 0x7fu; })) return false;
        if (end == std::string_view::npos) return true;
        start = end + 1u;
    }
    return false;
}

// Small strict JSON reader for static package metadata. It shares no scene state
// and never treats JavaScript module text as an executable operation catalogue.
struct MiniJson {
    enum class Kind : u8 { Null, Bool, Num, Str, Arr, Obj };
    Kind kind = Kind::Null;
    bool bVal = false;
    f64  nVal = 0.0;
    std::string sVal;
    std::vector<MiniJson> aVal;
    std::vector<std::pair<std::string, MiniJson>> oVal;
    size_t begin = 0;
    size_t end = 0;

    const MiniJson* find(std::string_view k) const {
        if (kind != Kind::Obj) return nullptr;
        for (const auto& [key, val] : oVal) {
            if (key == k) return &val;
        }
        return nullptr;
    }
};

struct MiniJsonParser {
    std::string_view src;
    size_t pos = 0;

    void ws() {
        while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n')) ++pos;
    }
    bool hex4(u32& out) {
        if (src.size() - pos < 4u) return false;
        out = 0;
        for (u32 i = 0; i < 4u; ++i) {
            const char c = src[pos++];
            const int v = c >= '0' && c <= '9' ? c - '0' :
                          c >= 'a' && c <= 'f' ? c - 'a' + 10 :
                          c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (v < 0) return false;
            out = (out << 4u) | static_cast<u32>(v);
        }
        return true;
    }
    static void appendCodePoint(std::string& out, u32 cp) {
        if (cp < 0x80u) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800u) {
            out.push_back(static_cast<char>(0xc0u | (cp >> 6u)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
        } else if (cp < 0x10000u) {
            out.push_back(static_cast<char>(0xe0u | (cp >> 12u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
        } else {
            out.push_back(static_cast<char>(0xf0u | (cp >> 18u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
        }
    }
    bool rawUtf8(std::string& out, unsigned char first) {
        const size_t begin = pos - 1u;
        const u32 count = first >= 0xc2u && first <= 0xdfu ? 1u :
                          first >= 0xe0u && first <= 0xefu ? 2u :
                          first >= 0xf0u && first <= 0xf4u ? 3u : 0u;
        if (!count || src.size() - pos < count) return false;
        u32 cp = first & (0x7fu >> (count + 1u));
        for (u32 i = 0; i < count; ++i) {
            const auto next = static_cast<unsigned char>(src[pos++]);
            if ((next & 0xc0u) != 0x80u) return false;
            cp = (cp << 6u) | (next & 0x3fu);
        }
        const u32 minimum = count == 1u ? 0x80u : count == 2u ? 0x800u : 0x10000u;
        if (cp < minimum || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) return false;
        out.append(src.substr(begin, count + 1u));
        return true;
    }
    bool parseStr(std::string& out) {
        ws();
        if (pos >= src.size() || src[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < src.size()) {
            char c = src[pos++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20u) return false;
            if (c == '\\') {
                if (pos == src.size()) return false;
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
                    u32 cp;
                    if (!hex4(cp)) return false;
                    if (cp >= 0xd800u && cp <= 0xdbffu) {
                        if (src.substr(pos, 2u) != "\\u") return false;
                        pos += 2u;
                        u32 low;
                        if (!hex4(low) || low < 0xdc00u || low > 0xdfffu) return false;
                        cp = 0x10000u + ((cp - 0xd800u) << 10u) + low - 0xdc00u;
                    } else if (cp >= 0xdc00u && cp <= 0xdfffu) return false;
                    appendCodePoint(out, cp);
                    break;
                }
                default: return false;
                }
            } else if (static_cast<unsigned char>(c) >= 0x80u) {
                if (!rawUtf8(out, static_cast<unsigned char>(c))) return false;
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool parseVal(MiniJson& out, int depth = 0) {
        if (depth > 24) return false;
        ws();
        out.begin = pos;
        if (!parseValue(out, depth)) return false;
        out.end = pos;
        return true;
    }
    bool parseValue(MiniJson& out, int depth) {
        if (pos >= src.size()) return false;
        const char c = src[pos];
        if (c == '"') { out.kind = MiniJson::Kind::Str; return parseStr(out.sVal); }
        if (c == '{') {
            ++pos;
            out.kind = MiniJson::Kind::Obj;
            ws();
            if (pos < src.size() && src[pos] == '}') { ++pos; return true; }
            while (pos < src.size()) {
                std::string k;
                if (!parseStr(k)) return false;
                if (out.find(k)) return false;
                ws();
                if (pos >= src.size() || src[pos] != ':') return false;
                ++pos;
                MiniJson v{};
                if (!parseVal(v, depth + 1)) return false;
                out.oVal.emplace_back(std::move(k), std::move(v));
                ws();
                if (pos < src.size() && src[pos] == ',') { ++pos; continue; }
                if (pos < src.size() && src[pos] == '}') { ++pos; return true; }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos;
            out.kind = MiniJson::Kind::Arr;
            ws();
            if (pos < src.size() && src[pos] == ']') { ++pos; return true; }
            while (pos < src.size()) {
                MiniJson v{};
                if (!parseVal(v, depth + 1)) return false;
                out.aVal.push_back(std::move(v));
                ws();
                if (pos < src.size() && src[pos] == ',') { ++pos; continue; }
                if (pos < src.size() && src[pos] == ']') { ++pos; return true; }
                return false;
            }
            return false;
        }
        if (src.substr(pos, 4) == "true")  { pos += 4; out.kind = MiniJson::Kind::Bool; out.bVal = true; return true; }
        if (src.substr(pos, 5) == "false") { pos += 5; out.kind = MiniJson::Kind::Bool; out.bVal = false; return true; }
        if (src.substr(pos, 4) == "null")  { pos += 4; out.kind = MiniJson::Kind::Null; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t st = pos;
            if (src[pos] == '-') ++pos;
            if (pos == src.size()) return false;
            if (src[pos] == '0') ++pos;
            else if (src[pos] >= '1' && src[pos] <= '9') {
                do { ++pos; } while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9');
            } else return false;
            if (pos < src.size() && src[pos] == '.') {
                const size_t first = ++pos;
                while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') ++pos;
                if (pos == first) return false;
            }
            if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                ++pos;
                if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                const size_t first = pos;
                while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') ++pos;
                if (pos == first) return false;
            }
            out.kind = MiniJson::Kind::Num;
            const auto parsed = std::from_chars(src.data() + st, src.data() + pos, out.nVal);
            return parsed.ec == std::errc{} && parsed.ptr == src.data() + pos && std::isfinite(out.nVal);
        }
        return false;
    }
    bool parse(MiniJson& out) {
        if (!parseVal(out)) return false;
        ws();
        return pos == src.size();
    }
};

} // namespace

bool PluginHost::registerManifest(PluginManifest manifest, std::string* outErr) {
    const auto fail = [&](std::string message) {
        if (outErr) *outErr = std::move(message);
        return false;
    };
    if (!validPluginId(manifest.id)) {
        return fail("Invalid plugin id");
    }
    if ((!manifest.entry.empty() && !localAssetPath(manifest.entry)) ||
        (!manifest.icon.empty() && !localAssetPath(manifest.icon))) return fail("Invalid plugin asset path");
    if (manifest.name.empty()) manifest.name = manifest.id;
    if (manifest.version.empty()) manifest.version = "1.0.0";
    std::unordered_set<std::string> objectTypes, tagKinds, commandNames;
    for (const auto& type : manifest.objects) {
        if (!validType(type) || !objectTypes.insert(type).second) return fail("Invalid or duplicate plugin object type");
    }
    for (const auto& kind : manifest.tags) {
        if (!validType(kind, true) || !tagKinds.insert(kind).second) return fail("Invalid or duplicate plugin tag kind");
    }
    for (const auto& command : manifest.commands) {
        if (!validCommandName(command.name) || !commandNames.insert(command.name).second ||
            (!command.targetCommand.empty() && !validCommandName(command.targetCommand))) {
            return fail("Invalid or duplicate plugin command");
        }
    }
    for (const auto& existing : plugins_) {
        if (existing.id == manifest.id) continue;
        for (const auto& type : existing.objects) {
            if (objectTypes.contains(type)) return fail("Plugin object type is already registered: " + type);
        }
        for (const auto& kind : existing.tags) {
            if (tagKinds.contains(kind)) return fail("Plugin tag kind is already registered: " + kind);
        }
    }
    // This is a real host diagnostic, not execution of the JS plugin's status or
    // solver. Modules register their own operations only in a compatible runtime.
    if (!manifest.entry.empty() && !commandNames.contains("status")) {
        manifest.commands.push_back({"status", "Native authoring and runtime availability (no simulation)", "",
                                     R"({"type":"object","properties":{},"additionalProperties":false})", true, true});
    }
    for (auto& existing : plugins_) {
        if (existing.id == manifest.id) {
            existing = std::move(manifest);
            return true;
        }
    }
    plugins_.push_back(std::move(manifest));
    return true;
}

bool PluginHost::registerFromJson(std::string_view jsonText, const std::filesystem::path& rootDir, std::string* outErr) {
    const auto fail = [&](std::string message) {
        if (outErr) *outErr = std::move(message);
        return false;
    };
    MiniJson root{};
    MiniJsonParser p{jsonText, 0};
    if (!p.parse(root) || root.kind != MiniJson::Kind::Obj) return fail("Invalid plugin manifest JSON");
    PluginManifest m{};
    m.rawJson = std::string(jsonText);
    if (!rootDir.empty()) m.rootDir = pathToUtf8(rootDir);
    const auto readString = [](const MiniJson& object, std::string_view key, std::string& value) {
        const auto* v = object.find(key);
        if (!v) return true;
        if (v->kind != MiniJson::Kind::Str) return false;
        value = v->sVal;
        return true;
    };
    if (!readString(root, "id", m.id) || !readString(root, "name", m.name) ||
        !readString(root, "version", m.version) || !readString(root, "description", m.description) ||
        !readString(root, "entry", m.entry) || !readString(root, "icon", m.icon) || !readString(root, "color", m.color)) {
        return fail("Invalid plugin manifest string property");
    }
    if (m.id.empty() || (!rootDir.empty() && m.id != pathToUtf8(rootDir.filename()))) {
        return fail("Plugin id must match its directory");
    }
    if (const auto* module = root.find("module")) {
        if (module->kind != MiniJson::Kind::Str || module->sVal.empty() ||
            (!m.entry.empty() && m.entry != module->sVal)) return fail("Invalid plugin module");
        m.entry = module->sVal;
        const auto* objects = root.find("objects");
        if (m.name.empty() || !objects || objects->kind != MiniJson::Kind::Arr) return fail("Invalid plugin object declarations");
    }
    if (const auto* v = root.find("enabled")) {
        if (v->kind != MiniJson::Kind::Bool) return fail("Invalid plugin enabled flag");
        m.enabled = v->bVal;
    }
    if (const auto* assets = root.find("assets")) {
        if (assets->kind != MiniJson::Kind::Arr || assets->aVal.size() > 64u) return fail("Invalid plugin assets");
        for (const auto& asset : assets->aVal) {
            if (asset.kind != MiniJson::Kind::Str || !localAssetPath(asset.sVal)) return fail("Invalid plugin asset path");
        }
    }
    if (const auto* types = root.find("recordTypes")) {
        if (types->kind != MiniJson::Kind::Obj || types->oVal.size() > 64u) return fail("Invalid plugin record types");
        for (const auto& [key, type] : types->oVal) {
            const bool validKey = key.size() == 32u && std::all_of(key.begin(), key.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
            if (!validKey || type.kind != MiniJson::Kind::Num ||
                !(type.nVal == 0.0 || (type.nVal >= 3.0 && type.nVal <= 7.0 && std::floor(type.nVal) == type.nVal))) {
                return fail("Invalid plugin record type");
            }
        }
    }
    if (const auto* cmds = root.find("commands")) {
        if (cmds->kind != MiniJson::Kind::Arr) return fail("Invalid plugin commands");
        for (const auto& c : cmds->aVal) {
            PluginCommandDesc cd{};
            if (c.kind == MiniJson::Kind::Str) {
                cd.name = c.sVal;
            } else if (c.kind == MiniJson::Kind::Obj) {
                if (!readString(c, "name", cd.name) || !readString(c, "description", cd.description) ||
                    !readString(c, "targetCommand", cd.targetCommand)) return fail("Invalid plugin command property");
                if (const auto* target = c.find("target")) {
                    if (target->kind != MiniJson::Kind::Str || (!cd.targetCommand.empty() && cd.targetCommand != target->sVal)) {
                        return fail("Invalid plugin command target");
                    }
                    cd.targetCommand = target->sVal;
                }
                if (const auto* schema = c.find("inputSchema")) {
                    if (schema->kind != MiniJson::Kind::Obj) return fail("Invalid plugin command schema");
                    cd.inputSchemaJson = std::string(jsonText.substr(schema->begin, schema->end - schema->begin));
                }
                if (const auto* readOnly = c.find("readOnly")) {
                    if (readOnly->kind != MiniJson::Kind::Bool) return fail("Invalid plugin command readOnly flag");
                    cd.readOnly = readOnly->bVal;
                }
            } else return fail("Invalid plugin command declaration");
            m.commands.push_back(std::move(cd));
        }
    }
    if (const auto* objs = root.find("objects")) {
        if (objs->kind != MiniJson::Kind::Arr) return fail("Invalid plugin object declarations");
        m.objectDefinitionsJson = std::string(jsonText.substr(objs->begin, objs->end - objs->begin));
        for (const auto& o : objs->aVal) {
            if (o.kind == MiniJson::Kind::Str) m.objects.push_back(o.sVal);
            else if (o.kind == MiniJson::Kind::Obj) {
                const auto* type = o.find("type");
                if (!type) type = o.find("kind");
                if (!type || type->kind != MiniJson::Kind::Str) return fail("Invalid plugin object type");
                if (root.find("module")) {
                    const auto* name = o.find("name");
                    const auto* fields = o.find("fields");
                    if (!name || name->kind != MiniJson::Kind::Str || name->sVal.empty() ||
                        !fields || fields->kind != MiniJson::Kind::Obj) return fail("Invalid plugin object definition");
                }
                m.objects.push_back(type->sVal);
            } else return fail("Invalid plugin object declaration");
        }
    }
    if (const auto* tags = root.find("tags")) {
        if (tags->kind != MiniJson::Kind::Arr) return fail("Invalid plugin tag declarations");
        m.tagDefinitionsJson = std::string(jsonText.substr(tags->begin, tags->end - tags->begin));
        for (const auto& t : tags->aVal) {
            if (t.kind == MiniJson::Kind::Str) m.tags.push_back(t.sVal);
            else if (t.kind == MiniJson::Kind::Obj) {
                const auto* kind = t.find("kind");
                if (!kind || kind->kind != MiniJson::Kind::Str) return fail("Invalid plugin tag kind");
                m.tags.push_back(kind->sVal);
            } else return fail("Invalid plugin tag declaration");
        }
    }
    return registerManifest(std::move(m), outErr);
}

u32 PluginHost::discover(const std::filesystem::path& pluginsRoot) {
    std::error_code ec;
    if (!std::filesystem::exists(pluginsRoot, ec) || !std::filesystem::is_directory(pluginsRoot, ec)) {
        return 0u;
    }
    std::vector<std::filesystem::path> directories;
    for (std::filesystem::directory_iterator it(pluginsRoot, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entryError;
        if (it->is_directory(entryError) && !entryError) directories.push_back(it->path());
    }
    std::sort(directories.begin(), directories.end());
    u32 loaded = 0;
    for (const auto& directory : directories) {
        std::filesystem::path manifestPath = directory / "plugin.json";
        ec.clear();
        // Existing native packages can still declare explicit CommandBus targets.
        // A malformed canonical manifest never falls back to another declaration.
        if (!std::filesystem::exists(manifestPath, ec) && !ec) manifestPath = directory / "manifest.json";
        if (ec) continue;
        std::ifstream ifs(manifestPath, std::ios::binary);
        if (!ifs.is_open()) continue;
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        if (!ifs.bad() && registerFromJson(content, directory)) ++loaded;
    }
    return loaded;
}

bool PluginHost::setEnabled(const std::string& id, bool enabled) {
    if (auto* p = findMut(id)) {
        p->enabled = enabled;
        return true;
    }
    return false;
}

bool PluginHost::unregister(const std::string& id) {
    for (auto it = plugins_.begin(); it != plugins_.end(); ++it) {
        if (it->id == id) {
            plugins_.erase(it);
            return true;
        }
    }
    return false;
}

const PluginManifest* PluginHost::find(const std::string& id) const {
    for (const auto& p : plugins_) if (p.id == id) return &p;
    return nullptr;
}

PluginManifest* PluginHost::findMut(const std::string& id) {
    for (auto& p : plugins_) if (p.id == id) return &p;
    return nullptr;
}

CommandResult PluginHost::invokeCommand(const std::string& pluginId,
                                        const std::string& cmdName,
                                        const CommandArgs& args,
                                        CommandBus& bus) const {
    const PluginManifest* p = find(pluginId);
    if (!p) return {false, "Plugin not found: " + pluginId};
    if (!p->enabled) return {false, "Plugin is disabled: " + pluginId};

    const PluginCommandDesc* foundCmd = nullptr;
    for (const auto& c : p->commands) {
        if (c.name == cmdName) { foundCmd = &c; break; }
    }
    if (!foundCmd) return {false, "Plugin '" + pluginId + "' does not declare command '" + cmdName + "'"};
    const std::string target = foundCmd->targetCommand.empty() ? pluginId + "." + cmdName : foundCmd->targetCommand;
    if (bus.hasCommand(target)) return bus.dispatch(target, args);
    if (foundCmd->nativeHostDiagnostic) {
        if (!args.empty()) {
            const auto* nested = CommandBus::getArg<std::string>(args, "args");
            MiniJson parsed;
            if (args.size() != 1u || !nested || !MiniJsonParser{*nested}.parse(parsed) ||
                parsed.kind != MiniJson::Kind::Obj || !parsed.oVal.empty()) return {false, "Invalid plugin status arguments"};
        }
        return {true, "{\"plugin\":" + jsonEsc(pluginId) +
                      ",\"runtime\":\"unavailable\",\"available\":false,"
                      "\"reason\":\"JavaScript plugin activation is not available in the native host\"}"};
    }
    return {false, "Plugin command is unavailable: '" + pluginId + "." + cmdName + "' has no registered native handler"};
}

std::string PluginHost::serializeListJson(bool enabledOnly) const {
    std::ostringstream oss;
    oss << "[";
    bool first = true;
    for (const auto& p : plugins_) {
        if (enabledOnly && !p.enabled) continue;
        if (!first) oss << ",";
        first = false;
        oss << "{\"id\":" << jsonEsc(p.id)
            << ",\"name\":" << jsonEsc(p.name)
            << ",\"version\":" << jsonEsc(p.version)
            << ",\"description\":" << jsonEsc(p.description)
            << ",\"module\":" << jsonEsc(p.entry)
            << ",\"icon\":" << jsonEsc(p.icon)
            << ",\"color\":" << jsonEsc(p.color)
            << ",\"enabled\":" << (p.enabled ? "true" : "false")
            << ",\"commands\":" << p.commands.size()
            << ",\"objects\":" << p.objects.size() << "}";
    }
    oss << "]";
    return oss.str();
}

std::string PluginHost::serializeDescribeJson(const std::string& id) const {
    const PluginManifest* p = find(id);
    if (!p) return "{}";
    std::ostringstream oss;
    oss << "{\"id\":" << jsonEsc(p->id)
        << ",\"name\":" << jsonEsc(p->name)
        << ",\"version\":" << jsonEsc(p->version)
        << ",\"description\":" << jsonEsc(p->description)
        << ",\"entry\":" << jsonEsc(p->entry)
        << ",\"module\":" << jsonEsc(p->entry)
        << ",\"icon\":" << jsonEsc(p->icon)
        << ",\"color\":" << jsonEsc(p->color)
        << ",\"rootDir\":" << jsonEsc(p->rootDir)
        << ",\"enabled\":" << (p->enabled ? "true" : "false")
        << ",\"commands\":[";
    for (size_t i = 0; i < p->commands.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"name\":" << jsonEsc(p->commands[i].name)
            << ",\"description\":" << jsonEsc(p->commands[i].description)
            << ",\"targetCommand\":" << jsonEsc(p->commands[i].targetCommand)
            << ",\"readOnly\":" << (p->commands[i].readOnly ? "true" : "false")
            << ",\"nativeHostDiagnostic\":" << (p->commands[i].nativeHostDiagnostic ? "true" : "false");
        if (!p->commands[i].inputSchemaJson.empty()) oss << ",\"inputSchema\":" << p->commands[i].inputSchemaJson;
        oss << "}";
    }
    oss << "],\"objects\":[";
    for (size_t i = 0; i < p->objects.size(); ++i) {
        if (i > 0) oss << ",";
        oss << jsonEsc(p->objects[i]);
    }
    oss << "],\"tags\":[";
    for (size_t i = 0; i < p->tags.size(); ++i) {
        if (i > 0) oss << ",";
        oss << jsonEsc(p->tags[i]);
    }
    oss << "],\"objectDefinitions\":" << p->objectDefinitionsJson
        << ",\"tagDefinitions\":" << p->tagDefinitionsJson
        << ",\"manifest\":" << (p->rawJson.empty() ? "null" : p->rawJson) << "}";
    return oss.str();
}

} // namespace frame::editor
