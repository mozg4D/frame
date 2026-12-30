#include "editor/plugin_host.hpp"
#include "editor/plugin_contract.hpp"
#include "core/utf8_path.hpp"
#include "core/protocol_json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_set>

namespace frame::editor {

bool PluginHost::registerManifest(PluginManifest manifest, std::string* outErr) {
    const auto fail = [&](std::string message) {
        if (outErr) *outErr = std::move(message);
        return false;
    };
    if (!plugin::isValidPluginId(manifest.id)) {
        return fail("Invalid plugin id");
    }
    if ((!manifest.entry.empty() && !plugin::isSafeLocalAssetPath(manifest.entry)) ||
        (!manifest.icon.empty() && !plugin::isSafeLocalAssetPath(manifest.icon))) return fail("Invalid plugin asset path");
    if (manifest.name.empty()) manifest.name = manifest.id;
    if (manifest.version.empty()) manifest.version = "1.0.0";
    std::unordered_set<std::string> objectTypes, tagKinds, commandNames;
    for (const auto& type : manifest.objects) {
        if (!plugin::isValidObjectType(type) || !objectTypes.insert(type).second) return fail("Invalid or duplicate plugin object type");
    }
    for (const auto& kind : manifest.tags) {
        if (!plugin::isValidTagKind(kind) || !tagKinds.insert(kind).second) return fail("Invalid or duplicate plugin tag kind");
    }
    for (const auto& command : manifest.commands) {
        if (!plugin::isValidCommandName(command.name) || !commandNames.insert(command.name).second ||
            (!command.targetCommand.empty() && !plugin::isValidCommandName(command.targetCommand))) {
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

bool PluginHost::registerFromJson(std::string_view jsonText, const std::filesystem::path& rootDir, std::string* outErr, bool requireCanonical) {
    const auto fail = [&](std::string message) {
        if (outErr) *outErr = std::move(message);
        return false;
    };
    PluginManifest m{};
    auto& root = m.metadata;
    if (!protocol::JsonParser(jsonText).parse(root) || !root.isObject()) return fail("Invalid plugin manifest JSON");
    if (!rootDir.empty()) m.rootDir = pathToUtf8(rootDir);
    const std::string expectedDirId = rootDir.empty() ? std::string{} : pathToUtf8(rootDir.filename());
    std::string reqId;
    if (const auto* idv = root.findKey("id"); idv && idv->kind == reply::Kind::String) reqId = idv->strVal;
    std::vector<std::string_view> existingObjectTypes, existingTagKinds;
    for (const auto& ex : plugins_) {
        if (ex.id == reqId) continue;
        for (const auto& t : ex.objects) existingObjectTypes.push_back(t);
        for (const auto& k : ex.tags) existingTagKinds.push_back(k);
    }
    std::string contractErr;
    if (plugin::validateManifest(root, expectedDirId, existingObjectTypes, existingTagKinds, contractErr, requireCanonical) !=
        plugin::PluginStatus::Ok) {
        return fail(contractErr.empty() ? "Invalid plugin manifest" : contractErr);
    }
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
    if (const auto* module = root.findKey("module")) m.entry = module->strVal;
    if (const auto* v = root.findKey("enabled")) m.enabled = v->boolVal;
    if (const auto* cmds = root.findKey("commands")) {
        for (const auto& c : cmds->arrayVal) {
            PluginCommandDesc cd{};
            if (c.kind == reply::Kind::String) {
                cd.name = c.strVal;
            } else {
                readString(c, "name", cd.name);
                readString(c, "description", cd.description);
                readString(c, "targetCommand", cd.targetCommand);
                if (const auto* target = c.findKey("target"); target && target->kind == reply::Kind::String)
                    cd.targetCommand = target->strVal;
                if (const auto* readOnly = c.findKey("readOnly"); readOnly && readOnly->kind == reply::Kind::Bool)
                    cd.readOnly = readOnly->boolVal;
            }
            m.commands.push_back(std::move(cd));
        }
    }
    if (const auto* objs = root.findKey("objects")) {
        for (const auto& o : objs->arrayVal) {
            if (o.kind == reply::Kind::String) m.objects.push_back(o.strVal);
            else {
                const auto* type = o.findKey("type");
                if (!type) type = o.findKey("kind");
                m.objects.push_back(type->strVal);
            }
        }
    }
    if (const auto* tags = root.findKey("tags")) {
        for (const auto& t : tags->arrayVal) {
            if (t.kind == reply::Kind::String) m.tags.push_back(t.strVal);
            else m.tags.push_back(t.findKey("kind")->strVal);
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
        bool isCanonical = true;
        if (!std::filesystem::exists(manifestPath, ec) && !ec) {
            manifestPath = directory / "manifest.json";
            isCanonical = false;
        }
        if (ec) continue;
        std::ifstream ifs(manifestPath, std::ios::binary);
        if (!ifs.is_open()) continue;
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        if (!ifs.bad() && registerFromJson(content, directory, nullptr, isCanonical)) ++loaded;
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
