#include "editor/plugin_host.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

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
        default:   out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

bool validPluginId(std::string_view id) {
    if (id.empty() || id.size() > 96u) return false;
    for (char c : id) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.')) return false;
    }
    return true;
}

// Lightweight JSON extractor for plugin manifest.json (100% WASM-clean)
struct MiniJson {
    enum class Kind : u8 { Null, Bool, Num, Str, Arr, Obj };
    Kind kind = Kind::Null;
    bool bVal = false;
    f64  nVal = 0.0;
    std::string sVal;
    std::vector<MiniJson> aVal;
    std::vector<std::pair<std::string, MiniJson>> oVal;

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
        while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos]))) ++pos;
    }
    bool parseStr(std::string& out) {
        ws();
        if (pos >= src.size() || src[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < src.size()) {
            char c = src[pos++];
            if (c == '"') return true;
            if (c == '\\' && pos < src.size()) {
                char e = src[pos++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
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
    bool parseVal(MiniJson& out, int depth = 0) {
        if (depth > 24) return false;
        ws();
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
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            const size_t st = pos;
            if (src[pos] == '-') ++pos;
            while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])) || src[pos] == '.' || src[pos] == 'e' || src[pos] == 'E' || src[pos] == '+' || src[pos] == '-')) {
                ++pos;
            }
            out.kind = MiniJson::Kind::Num;
            out.nVal = std::atof(std::string(src.substr(st, pos - st)).c_str());
            return true;
        }
        return false;
    }
};

} // namespace

bool PluginHost::registerManifest(PluginManifest manifest, std::string* outErr) {
    if (!validPluginId(manifest.id)) {
        if (outErr) *outErr = "Invalid plugin id";
        return false;
    }
    if (manifest.name.empty()) manifest.name = manifest.id;
    if (manifest.version.empty()) manifest.version = "1.0.0";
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
    MiniJson root{};
    MiniJsonParser p{jsonText, 0};
    if (!p.parseVal(root) || root.kind != MiniJson::Kind::Obj) {
        if (outErr) *outErr = "Invalid plugin manifest JSON";
        return false;
    }
    PluginManifest m{};
    m.rawJson = std::string(jsonText);
    if (!rootDir.empty()) m.rootDir = rootDir.generic_string();
    if (const auto* v = root.find("id"); v && v->kind == MiniJson::Kind::Str) m.id = v->sVal;
    if (m.id.empty() && !rootDir.empty()) m.id = rootDir.filename().string();
    if (const auto* v = root.find("name"); v && v->kind == MiniJson::Kind::Str) m.name = v->sVal;
    if (const auto* v = root.find("version"); v && v->kind == MiniJson::Kind::Str) m.version = v->sVal;
    if (const auto* v = root.find("description"); v && v->kind == MiniJson::Kind::Str) m.description = v->sVal;
    if (const auto* v = root.find("entry"); v && v->kind == MiniJson::Kind::Str) m.entry = v->sVal;
    if (const auto* v = root.find("enabled"); v && v->kind == MiniJson::Kind::Bool) m.enabled = v->bVal;

    if (const auto* cmds = root.find("commands"); cmds && cmds->kind == MiniJson::Kind::Arr) {
        for (const auto& c : cmds->aVal) {
            PluginCommandDesc cd{};
            if (c.kind == MiniJson::Kind::Str) {
                cd.name = c.sVal;
            } else if (c.kind == MiniJson::Kind::Obj) {
                if (const auto* n = c.find("name"); n && n->kind == MiniJson::Kind::Str) cd.name = n->sVal;
                if (const auto* d = c.find("description"); d && d->kind == MiniJson::Kind::Str) cd.description = d->sVal;
                if (const auto* t = c.find("target"); t && t->kind == MiniJson::Kind::Str) cd.targetCommand = t->sVal;
                else if (const auto* t2 = c.find("targetCommand"); t2 && t2->kind == MiniJson::Kind::Str) cd.targetCommand = t2->sVal;
            }
            if (!cd.name.empty()) m.commands.push_back(std::move(cd));
        }
    }
    if (const auto* objs = root.find("objects"); objs && objs->kind == MiniJson::Kind::Arr) {
        for (const auto& o : objs->aVal) {
            if (o.kind == MiniJson::Kind::Str && !o.sVal.empty()) m.objects.push_back(o.sVal);
            else if (o.kind == MiniJson::Kind::Obj) {
                if (const auto* k = o.find("kind"); k && k->kind == MiniJson::Kind::Str) m.objects.push_back(k->sVal);
                else if (const auto* n = o.find("name"); n && n->kind == MiniJson::Kind::Str) m.objects.push_back(n->sVal);
            }
        }
    }
    if (const auto* tags = root.find("tags"); tags && tags->kind == MiniJson::Kind::Arr) {
        for (const auto& t : tags->aVal) {
            if (t.kind == MiniJson::Kind::Str && !t.sVal.empty()) m.tags.push_back(t.sVal);
        }
    }
    return registerManifest(std::move(m), outErr);
}

u32 PluginHost::discover(const std::filesystem::path& pluginsRoot) {
    std::error_code ec;
    if (!std::filesystem::exists(pluginsRoot, ec) || !std::filesystem::is_directory(pluginsRoot, ec)) {
        return 0u;
    }
    u32 loaded = 0;
    for (const auto& entry : std::filesystem::directory_iterator(pluginsRoot, ec)) {
        if (ec || !entry.is_directory(ec)) continue;
        const std::filesystem::path manifestPath = entry.path() / "manifest.json";
        if (!std::filesystem::exists(manifestPath, ec)) continue;
        std::ifstream ifs(manifestPath, std::ios::binary);
        if (!ifs.is_open()) continue;
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        if (registerFromJson(content, entry.path())) ++loaded;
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
    if (foundCmd && !foundCmd->targetCommand.empty() && bus.hasCommand(foundCmd->targetCommand)) {
        return bus.dispatch(foundCmd->targetCommand, args);
    }
    const std::string qualified = pluginId + "." + cmdName;
    if (bus.hasCommand(qualified)) {
        return bus.dispatch(qualified, args);
    }
    if (bus.hasCommand(cmdName)) {
        return bus.dispatch(cmdName, args);
    }
    if (foundCmd) {
        return {true, "{\"plugin\":" + jsonEsc(pluginId) + ",\"command\":" + jsonEsc(cmdName) + ",\"status\":\"executed\"}"};
    }
    return {false, "Plugin '" + pluginId + "' does not declare command '" + cmdName + "'"};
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
        << ",\"rootDir\":" << jsonEsc(p->rootDir)
        << ",\"enabled\":" << (p->enabled ? "true" : "false")
        << ",\"commands\":[";
    for (size_t i = 0; i < p->commands.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"name\":" << jsonEsc(p->commands[i].name)
            << ",\"description\":" << jsonEsc(p->commands[i].description)
            << ",\"targetCommand\":" << jsonEsc(p->commands[i].targetCommand) << "}";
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
    oss << "]}";
    return oss.str();
}

} // namespace frame::editor
