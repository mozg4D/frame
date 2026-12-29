#include "editor/plugin_host.hpp"
#include "core/utf8_path.hpp"
#include "core/protocol_json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_set>

namespace frame::editor {

namespace {

bool validPluginId(std::string_view id) {
    const auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    return !id.empty() && alnum(id.front()) &&
           std::all_of(id.begin(), id.end(), [&](char c) { return alnum(c) || c == '-'; });
}

bool validType(std::string_view type, bool tag = false) {
    return !type.empty() && type.front() >= 'a' && type.front() <= 'z' &&
           std::all_of(type.begin(), type.end(), [&](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || (tag && c == '-');
           });
}

bool validCommandName(std::string_view name) {
    return !name.empty() &&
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
        manifest.commands.push_back({"status", "Native authoring and runtime availability (no simulation)", "", true, true});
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
    PluginManifest m{};
    auto& root = m.metadata;
    if (!protocol::JsonParser(jsonText).parse(root) || !root.isObject()) return fail("Invalid plugin manifest JSON");
    if (!rootDir.empty()) m.rootDir = pathToUtf8(rootDir);
    const auto readString = [](const hash::FrameValue& object, std::string_view key, std::string& value) {
        const auto* v = object.findKey(key);
        if (!v) return true;
        if (v->kind != reply::Kind::String) return false;
        value = v->strVal;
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
    if (const auto* module = root.findKey("module")) {
        if (module->kind != reply::Kind::String || module->strVal.empty() ||
            (!m.entry.empty() && m.entry != module->strVal)) return fail("Invalid plugin module");
        m.entry = module->strVal;
        const auto* objects = root.findKey("objects");
        if (m.name.empty() || !objects || objects->kind != reply::Kind::Array) return fail("Invalid plugin object declarations");
    }
    if (const auto* v = root.findKey("enabled")) {
        if (v->kind != reply::Kind::Bool) return fail("Invalid plugin enabled flag");
        m.enabled = v->boolVal;
    }
    if (const auto* assets = root.findKey("assets")) {
        if (assets->kind != reply::Kind::Array) return fail("Invalid plugin assets");
        for (const auto& asset : assets->arrayVal) {
            if (asset.kind != reply::Kind::String || !localAssetPath(asset.strVal)) return fail("Invalid plugin asset path");
        }
    }
    if (const auto* types = root.findKey("recordTypes")) {
        if (types->kind != reply::Kind::Object) return fail("Invalid plugin record types");
        for (const auto& [key, type] : types->objectVal) {
            const bool validKey = key.size() == 32u && std::all_of(key.begin(), key.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
            if (!validKey || type.kind != reply::Kind::Double ||
                !(type.dblVal == 0.0 || (type.dblVal >= 3.0 && type.dblVal <= 7.0 && std::floor(type.dblVal) == type.dblVal))) {
                return fail("Invalid plugin record type");
            }
        }
    }
    if (const auto* cmds = root.findKey("commands")) {
        if (cmds->kind != reply::Kind::Array) return fail("Invalid plugin commands");
        for (const auto& c : cmds->arrayVal) {
            PluginCommandDesc cd{};
            if (c.kind == reply::Kind::String) {
                cd.name = c.strVal;
            } else if (c.kind == reply::Kind::Object) {
                if (!readString(c, "name", cd.name) || !readString(c, "description", cd.description) ||
                    !readString(c, "targetCommand", cd.targetCommand)) return fail("Invalid plugin command property");
                if (const auto* target = c.findKey("target")) {
                    if (target->kind != reply::Kind::String || (!cd.targetCommand.empty() && cd.targetCommand != target->strVal)) {
                        return fail("Invalid plugin command target");
                    }
                    cd.targetCommand = target->strVal;
                }
                if (const auto* schema = c.findKey("inputSchema")) {
                    if (schema->kind != reply::Kind::Object) return fail("Invalid plugin command schema");
                }
                if (const auto* readOnly = c.findKey("readOnly")) {
                    if (readOnly->kind != reply::Kind::Bool) return fail("Invalid plugin command readOnly flag");
                    cd.readOnly = readOnly->boolVal;
                }
            } else return fail("Invalid plugin command declaration");
            m.commands.push_back(std::move(cd));
        }
    }
    if (const auto* objs = root.findKey("objects")) {
        if (objs->kind != reply::Kind::Array) return fail("Invalid plugin object declarations");
        for (const auto& o : objs->arrayVal) {
            if (o.kind == reply::Kind::String) m.objects.push_back(o.strVal);
            else if (o.kind == reply::Kind::Object) {
                const auto* type = o.findKey("type");
                if (!type) type = o.findKey("kind");
                if (!type || type->kind != reply::Kind::String) return fail("Invalid plugin object type");
                if (root.findKey("module")) {
                    const auto* name = o.findKey("name");
                    const auto* fields = o.findKey("fields");
                    if (!name || name->kind != reply::Kind::String || name->strVal.empty() ||
                        !fields || fields->kind != reply::Kind::Object) return fail("Invalid plugin object definition");
                }
                m.objects.push_back(type->strVal);
            } else return fail("Invalid plugin object declaration");
        }
    }
    if (const auto* tags = root.findKey("tags")) {
        if (tags->kind != reply::Kind::Array) return fail("Invalid plugin tag declarations");
        for (const auto& t : tags->arrayVal) {
            if (t.kind == reply::Kind::String) m.tags.push_back(t.strVal);
            else if (t.kind == reply::Kind::Object) {
                const auto* kind = t.findKey("kind");
                if (!kind || kind->kind != reply::Kind::String) return fail("Invalid plugin tag kind");
                m.tags.push_back(kind->strVal);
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

hash::FrameValue PluginHost::listValue(bool enabledOnly) const {
    auto out = reply::array(plugins_.size());
    for (const auto& p : plugins_) {
        if (enabledOnly && !p.enabled) continue;
        reply::item(out, reply::record({{"id", p.id}, {"name", p.name}, {"version", p.version},
            {"description", p.description}, {"module", p.entry}, {"icon", p.icon}, {"color", p.color},
            {"enabled", p.enabled}, {"commands", p.commands.size()}, {"objects", p.objects.size()}}));
    }
    return out;
}

hash::FrameValue PluginHost::describeValue(const std::string& id) const {
    const auto* p = find(id);
    if (!p) return reply::object();
    const auto* declared = p->metadata.findKey("commands");
    auto commands = reply::array(p->commands.size());
    for (size_t i = 0; i < p->commands.size(); ++i) {
        const auto& cmd = p->commands[i];
        auto& row = reply::item(commands, reply::record({{"name", cmd.name}, {"description", cmd.description},
            {"targetCommand", cmd.targetCommand}, {"readOnly", cmd.readOnly}, {"nativeHostDiagnostic", cmd.nativeHostDiagnostic}}));
        if (cmd.nativeHostDiagnostic) {
            reply::field(row, "inputSchema", reply::record({{"type", "object"}, {"properties", reply::object()},
                {"additionalProperties", false}}));
        } else if (declared && i < declared->arrayVal.size()) {
            if (const auto* schema = declared->arrayVal[i].findKey("inputSchema")) reply::field(row, "inputSchema", *schema);
        }
    }
    const auto definitions = [&](std::string_view key) {
        const auto* value = p->metadata.findKey(key);
        return value ? *value : reply::array();
    };
    return reply::record({{"id", p->id}, {"name", p->name}, {"version", p->version}, {"description", p->description},
        {"entry", p->entry}, {"module", p->entry}, {"icon", p->icon}, {"color", p->color}, {"rootDir", p->rootDir},
        {"enabled", p->enabled}, {"commands", std::move(commands)}, {"objects", reply::list(p->objects)},
        {"tags", reply::list(p->tags)}, {"objectDefinitions", definitions("objects")}, {"tagDefinitions", definitions("tags")},
        {"manifest", p->metadata}});
}

} // namespace frame::editor
