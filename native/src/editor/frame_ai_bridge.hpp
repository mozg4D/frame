#pragma once

#include "editor/command_bus.hpp"
#include "editor/command_reply.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor {

namespace ai_detail {
using hash::FrameValue;

// A structured parameter borrows the external decoder's tree. The old
// direct bus also accepts a literal string, decoded once on that path.
class ValueArgument {
    FrameValue* borrowed_ = nullptr;
    std::unique_ptr<FrameValue> decoded_;
    const std::string* text_ = nullptr;
public:
    ValueArgument(const CommandArgs& args, const std::string& key);
    explicit ValueArgument(const CommandArg& arg);
    explicit operator bool() const { return borrowed_ || text_; }
    const std::string* literal() const { return text_; }
    bool emptyText() const { return text_ && text_->empty(); }
    const FrameValue& value() const &;
    // Batch binding, legacy morph and author number normalization can edit request storage.
    FrameValue* request() const { return borrowed_ ? borrowed_ : decoded_.get(); }
    const FrameValue& value() const && = delete;
    std::vector<f64> numbers() const;
};

std::string jsonEscapeStr(std::string_view s);
void projectCommandData(CommandResult& result);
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
