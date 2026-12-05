#pragma once

#include "core/types.hpp"
#include "editor/command_bus.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace frame::editor {

struct PluginCommandDesc {
    std::string name;
    std::string description;
    std::string targetCommand; // Optional underlying CommandBus command name
    std::string inputSchemaJson; // Manifest/API JSON; never scene authoring
    bool        readOnly = false;
    bool        nativeHostDiagnostic = false;
};

struct PluginManifest {
    std::string                    id;
    std::string                    name;
    std::string                    version     = "1.0.0";
    std::string                    description;
    std::string                    entry;
    std::string                    rootDir;
    std::string                    icon;
    std::string                    color;
    bool                           enabled     = true;
    bool                           builtin     = false;
    std::vector<PluginCommandDesc> commands;
    std::vector<std::string>       objects;
    std::vector<std::string>       tags;
    std::string                    objectDefinitionsJson = "[]";
    std::string                    tagDefinitionsJson = "[]";
    std::string                    rawJson;
};

// WASM-clean Core Plugin Host: discovers canonical `plugins/*/plugin.json` packages
// (and existing native manifest.json packages), preserves declarations and invokes
// explicitly declared native CommandBus handlers. Discovery does not execute JS.
class PluginHost {
public:
    u32 discover(const std::filesystem::path& pluginsRoot);
    bool registerManifest(PluginManifest manifest, std::string* outErr = nullptr);
    bool registerFromJson(std::string_view jsonText, const std::filesystem::path& rootDir = {}, std::string* outErr = nullptr);
    bool setEnabled(const std::string& id, bool enabled);
    bool unregister(const std::string& id);
    void clear() { plugins_.clear(); }

    const PluginManifest* find(const std::string& id) const;
    PluginManifest*       findMut(const std::string& id);
    const std::vector<PluginManifest>& all() const { return plugins_; }

    CommandResult invokeCommand(const std::string& pluginId,
                                const std::string& cmdName,
                                const CommandArgs& args,
                                CommandBus& bus) const;

    std::string serializeListJson(bool enabledOnly = false) const;
    std::string serializeDescribeJson(const std::string& id) const;

private:
    std::vector<PluginManifest> plugins_;
};

} // namespace frame::editor
