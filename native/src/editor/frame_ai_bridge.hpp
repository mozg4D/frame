#pragma once

#include "editor/command_bus.hpp"
#include "editor/command_reply.hpp"
#include "scene/scene_store.hpp"

#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::editor {

namespace ai_detail {
using hash::FrameValue;

void appendJsonNumber(std::string& out, f64 value, int precision = std::numeric_limits<f64>::max_digits10);
void appendJsonFrame(std::string& out, const Mat4d& frame, int rows);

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
    // Read mesh columns directly into their final scalar or UV pair layout.
    template<class T> std::vector<T> floats(bool& finite) const;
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
hash::FrameValue objectSelectionValue(const SceneStore& scene);
hash::FrameValue liveSelectionValue(const SceneStore& scene, std::string_view mode,
                                    std::string_view scope, std::span<const std::string> components,
                                    std::optional<bool> changed = {});

// Canonical Web entity description (mm/deg, sources, params, bounds, evaluation, mesh, spline, tags).
hash::FrameValue entityValue(const SceneStore& scene,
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
    std::shared_ptr<reply::Data>* capture = nullptr;
    uint32_t ticket = 0u;
};
namespace ai_detail {

class HostEffectContext;

// The host consumes these decisions once, before applying the first effect.
// A literal suffix has no dependency on any preceding result.
struct BatchProjection {
    bool namesOnly = false;
    bool groupPresentation = false;
    bool hasSolo = false;
    u32 literalSplineSuffix = 0;
};

struct BatchStepResult {
    enum class Kind : u8 {
        Rejected        = 0u,
        NeedRollback    = 2u,
        Done            = 3u,
        NeedHostEffects = 4u,
    };
    Kind               kind              = Kind::Rejected;
    u32                index             = 0u;
    std::string        name;
    bool               atomic            = false;
    bool               allOk             = false;
    const char*        errorCode         = "";
    std::string        errorMessage;
    bool               reservationFailed = false;
    TransferStepResult rollbackStep{};
    hash::FrameValue   receipt{};
    BatchProjection    projection{};
};

class BatchSession {
public:
    BatchSession();
    ~BatchSession();
    BatchSession(BatchSession&&) noexcept;
    BatchSession& operator=(BatchSession&&) noexcept;

    bool active() const noexcept;
    u32  ticket() const noexcept;
    BatchStepResult begin(hash::FrameValue commands, bool stopOnError, bool atomic,
                          CommandBus& bus, SceneStore& scene,
                          bool legacy = false, HostEffectContext* effects = nullptr);
    BatchStepResult resumeHostEffects(CommandResult continuation);
    BatchStepResult stepRollback(bool hostOk, std::string hostError = {});
    void            abort();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    BatchStepResult advance(const CommandResult& continuation);
    BatchStepResult finalizeBatch();
    BatchStepResult finishRollback(TransferStepResult rb);
    BatchStepResult finishReceipt(bool rolledBack);
};

std::string executeCommand(const std::string& tool, hash::FrameValue* input,
                           CommandBus& bus, SceneStore& scene, LocalCallStatus* local,
                           BatchProjection* projection = nullptr);
CommandResult executeBatchInput(hash::FrameValue& commands, bool stopOnError, bool atomic,
                                CommandBus& bus, SceneStore& scene);
}
std::string executeFrameAiRequest(hash::FrameValue& request, u32 isolated, CommandBus& bus,
                                  SceneStore& scene, LocalCallStatus* local = nullptr,
                                  ai_detail::BatchProjection* projection = nullptr);
std::string executeFrameAiJson(std::string_view requestJson, CommandBus& bus, SceneStore& scene,
                               LocalCallStatus* local = nullptr, bool* quitPipe = nullptr);

} // namespace frame::editor
