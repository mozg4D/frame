#pragma once

#include "editor/command_bus.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor {

namespace ai_detail {
std::string jsonEscapeStr(std::string_view s);
// Legacy direct bus callers may still supply their plugin input as external text.
CommandResult callDeclaredPluginText(CommandBus& bus, SceneStore& scene, const std::string& target,
                                     std::string_view input, bool diagnostic);
}

// PWA object type for Scene Control and frameAI. Native kind badges are separate.
std::string canonicalObjectType(const SceneStore& scene, EntityId id);

// Format only on the public boundary. A large selection stays out of the bus log.
std::string formatObjectSelectionJson(const SceneStore& scene);
std::string formatLiveSelectionJson(const SceneStore& scene, std::string_view mode,
                                    std::string_view scope, std::span<const std::string> components,
                                    std::optional<bool> changed = {});

// Canonical Web `window.frameAI` entity description JSON (mm/deg, sources, params, bounds, evaluation, mesh, spline, tags).
std::string formatCanonicalEntityJson(const SceneStore& scene,
                                      const std::vector<CanonicalMesh>* meshes,
                                      EntityId id,
                                      bool includeChildren = false,
                                      const std::string* storageHint = nullptr);

bool isReadOnlyToolName(std::string_view name);

// Shared subset scene builder and atomic file writer used by both core AI and Desktop shadowed handlers.
bool buildSubsetSceneForIds(const SceneStore& scene,
                            const std::vector<EntityId>& filterIds,
                            SceneStore& subset,
                            std::string& outErr);
bool writeBytesToFile(const std::filesystem::path& outPath,
                      std::span<const u8> bytes,
                      bool createOnly,
                      std::string& outErr);

// Platform-agnostic (WASM-clean) JSON Automation Bridge matching web `window.frameAI`:
// Supports:
//   {"op":"listTools"}
//   {"op":"sceneSnapshot"}
//   {"op":"call","tool":"<name>","args":{...}}
//   {"op":"batch","calls":[{"tool":"...","args":{...}}, ...],"stopOnError":true}
//
// Preflights direct schemas and earlier-result references before batch admission.
// Sequential batches retain partial results by default. With atomic:true,
// failures roll back and success produces one history entry.
// Local attributed commands consume the value without a second transport
// envelope. A completed batch may contain individual command failures.
struct LocalCallStatus {
    bool completed = false;
    bool ok = false;
    const char* errorCode = "COMMAND_FAILED";
    std::string errorMessage;
};
namespace ai_detail {
std::string executeCommand(const std::string& tool, hash::FrameValue* input,
                           CommandBus& bus, SceneStore& scene, LocalCallStatus* local);
CommandResult executeBatchInput(hash::FrameValue& commands, bool stopOnError, bool atomic,
                                CommandBus& bus, SceneStore& scene);
}
std::string executeFrameAiJson(std::string_view requestJson, CommandBus& bus, SceneStore& scene,
                               LocalCallStatus* local = nullptr);

} // namespace frame::editor
