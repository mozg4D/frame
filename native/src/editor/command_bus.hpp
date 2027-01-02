#pragma once

#include "core/math.hpp"
#include "editor/command_reply.hpp"
#include "editor/command_service.hpp"
#include "core/types.hpp"
#include "scene/material.hpp"
#include "scene/scene_store.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace frame {
class ViewportCamera;
namespace hash { struct HashImportResult; struct LoadedStockAsset; }
namespace io { class FileInstanceManager; struct FileUpdate; }
} // namespace frame

namespace frame::editor {

enum class ArgType : u8 {
    Any = 0,
    Bool,
    Int,
    Double,
    String,
    Vec3d,
    EntityId,
    EntityList,
};

struct CommandResult {
    bool        ok = false;
    std::string message;
    EntityId    affectedEntity = EntityId::invalid();
    const char* code = nullptr;
    std::optional<ResultType> projection = {};

    // Structured command output may outlive its producer until the last
    // synchronous batch reference.
    std::shared_ptr<reply::Data> value = {};

    static CommandResult data(hash::FrameValue result, EntityId entity = EntityId::invalid()) {
        CommandResult reply{true, {}, entity};
        reply.value = std::make_shared<reply::Data>(std::move(result));
        return reply;
    }
    template<size_t N>
    static CommandResult fields(reply::Member (&&members)[N], EntityId entity = EntityId::invalid()) {
        return data(reply::record(std::move(members)), entity);
    }
    static CommandResult suspendForHostEffects() {
        return {false, {}, EntityId::invalid(), "__HOST_EFFECTS__"};
    }
};

// Synchronous declared command input. Only the protocol adapter knows the
// original representation. A target receives its own validated CommandArgs.
struct DeclaredArguments {
    bool empty;
    std::function<CommandResult(const std::string&)> invoke;
    const hash::FrameValue* raw = nullptr;
};

// A command handler borrows the request tree for the synchronous dispatch.
using CommandValue = std::reference_wrapper<hash::FrameValue>;
using CommandArg = std::variant<
    std::monostate,
    bool,
    i64,
    f64,
    u32,
    std::string,
    Vec3d,
    EntityId,
    std::vector<EntityId>,
    std::vector<f64>,
    CommandValue,
    DeclaredArguments>;

using CommandArgs = std::unordered_map<std::string, CommandArg>;

struct CommandParamSchema {
    std::string name;
    ArgType     type     = ArgType::Any;
    bool        required = true;
};

struct CommandSchema {
    std::string                     name;
    std::string                     description;
    std::vector<CommandParamSchema> params;
};

inline CommandResult duplicateStatus(size_t roots, EntityId primary) {
    return {true, "Duplicated " + std::to_string(roots) + " root(s)", primary};
}

// Typed, schema-validated Engine CommandBus shared by UI, hotkeys, Gizmo, plugins, and AI bridges (frameAI / Gemini).
// Strictly platform-agnostic (zero Win32/DX12 headers -> WASM-ready).
class CommandBus {
public:
    using Handler = std::function<CommandResult(const CommandArgs&)>;

    void registerCommand(Operation op, Handler handler);
    void registerCommand(CommandSchema schema, Handler handler);
    bool hasCommand(std::string_view name) const;
    const CommandSchema* schema(const std::string& name) const;

    bool validate(std::string_view name, const CommandArgs& args, std::string& outError) const;
    enum class Reply { Status, Api };
    CommandResult dispatch(std::string_view name, const CommandArgs& args = {}, uint32_t batchTicket = 0,
                           Reply reply = Reply::Status);
    // An effect belongs to the innermost handler, including within collab.run and batch steps.
    const CommandSpec* activeCommand() const noexcept { return activeCommand_; }
    // Only synchronous forwarding handlers may lend their current ticket.
    // Ordinary dispatch (including reentrant UI) always requests admission.
    CommandResult forward(std::string_view name, const CommandArgs& args, Reply reply = Reply::Status) {
        return dispatch(name, args, handlerTicket_, reply);
    }
    // API adapters may project committed objects while this ticket still owns
    // the scene. Menu commands and the log keep only the handler's status.
    std::function<void(Operation, CommandResult&)> projectReply;
    // API-only activity observer. A null result marks entry. Target hints
    // borrow up to 32 strings from the resolved public arguments.
    std::function<void(std::string_view, std::span<const std::string_view>, const CommandResult*)> observeApiCommand;
    CommandService service;
    std::function<bool()> gestureActive;
    std::function<void(const std::string&)> beforeSave;
    struct FieldChangeNotice {
        std::string owner;
        std::string name;
        u64 revision = 0;
        hash::FrameValue value;
    };
    std::function<void(std::span<const FieldChangeNotice>)> onFieldsWritten;
    bool busy() const { return gestureActive && gestureActive(); }

    // Only the UI that owns the gesture may finish it. Reentrant commands
    // and API calls still need their own ticket and cannot bypass busy().
    template<class Apply>
    bool finishGesture(Operation op, Apply apply) {
        const auto ticket = service.open(op, 1, false, false, false);
        if (!ticket) return false;
        struct Release {
            CommandService& service;
            uint32_t ticket;
            ~Release() { service.close(ticket); }
        } release{service, ticket};
        const bool ok = apply();
        service.step(ticket, ok);
        return ok;
    }

    std::vector<const CommandSchema*> schemas() const;
    // Helpers to read typed arguments cleanly inside handlers
    template <typename T>
    static const T* getArg(const CommandArgs& args, const std::string& key) {
        auto it = args.find(key);
        if (it == args.end()) return nullptr;
        return std::get_if<T>(&it->second);
    }

private:
    struct Entry {
        CommandSchema schema;
        Handler       handler;
    };

    static bool matchesType(const CommandArg& arg, ArgType expected);

    std::unordered_map<std::string, Entry> registry_;
    uint32_t                               handlerTicket_ = 0;
    const CommandSpec*                     activeCommand_ = nullptr;
};

class PluginHost;

struct HostProgramRuntime {
    std::function<bool()> isPlayerInline;
    std::function<bool()> isStarted;
    std::function<bool()> isWindowVisible;
    std::function<u32()>  mountedPanelCount;
    std::function<bool()> isFullscreen;
    std::function<void(bool)> setFullscreen;
    std::function<bool()> openDefaultWindow;
    std::function<void()> closeDefaultWindow;
    std::function<bool()> ensureLiveRuntime;
    std::function<CommandResult()> idleStatus;
    std::function<CommandResult(std::string_view op, const CommandArgs& args, u32 timeoutMs)> requestCommand;
};

struct HostViewRecord {
    u32 index = 0, kind = 0, window = 0, placement = 0;
    bool single = true, active = false, visible = false;
    u8 shading = 0;
    std::array<f64, 12> camera{};
};

struct HostViewRuntime {
    std::function<bool(u32 source, u32& root)> openWindow;
    std::function<bool(u32 index)> closeWindow;
    std::function<bool(u32 index)> focusWindow;
    std::function<std::vector<HostViewRecord>()> viewRows;
    std::function<bool(u32)> isDetachedOpen;
    std::function<u32()>  activeViewIndex;
    std::function<bool()> isSingleView;
    std::function<u8()>   activeSavedShading;
    std::function<bool()> isSnapEnabled;
    std::function<bool()> isQuantizeEnabled;
    std::function<bool()> isPivotEdit;
    std::function<bool()> isUvProjection;
    std::function<ViewportCamera*(u32 idx)> perspectiveForCameraApply;
    std::function<void(bool appliedToMain)> onCameraApplied;
    std::function<void(u32 idx)> setActiveViewIndex;
    std::function<void(bool single)> setSingleView;
    std::function<void(u8 savedCode)> setActiveSavedShading;
    std::function<void(bool objectSpace)> setCoordinates;
    std::function<void(bool snap, bool quantize, bool pivot)> setTransformFlags;
    std::function<void(bool uv)> setUvProjection;
    std::function<ViewportCamera*()> activeTargetCamera;
    std::function<void()> frameSelectionOrScene;
    std::function<void(u32& outW, u32& outH)> activeViewportSize;
    std::function<void(std::array<f64, 27>&)> activeDetachedCameraRecord;
};

struct HostRenderOutput {
    bool        ok           = false;
    std::string error;
    bool        running      = false;
    bool        visible      = false;
    bool        hasImage     = false;
    bool        sharedDevice = true;
    u32         samples      = 0u;
    u32         width        = 0u;
    u32         height       = 0u;
    bool        dxr          = false;
};

struct HostRenderExportResult {
    bool        ok      = false;
    std::string error;
    u32         width   = 0u;
    u32         height  = 0u;
    u32         samples = 0u;
    bool        dxr     = false;
    std::vector<u8> pngBytes;
};

struct HostPixelSampleResult {
    bool        ok        = false;
    std::string error;
    const char* errorCode = nullptr;
    u32         width     = 0u;
    u32         height    = 0u;
    u32         samples   = 0u;
    std::vector<u32> xs;
    std::vector<u32> ys;
    std::vector<std::array<f64, 4>> rgba;
};

struct HostFrameTiming {
    u64 id        = 0u;
    f64 cpuMs     = 0.0;
    f64 gpuMs     = 0.0;
    f64 prepareMs = 0.0;
};

struct HostWorklistStats {
    u32 pages            = 0u;
    u32 visMeshlets      = 0u;
    u32 drawOverflow     = 0u;
    u32 largeOverflow    = 0u;
    u32 occludedOverflow = 0u;
};

struct HostRenderRuntime {
    std::function<HostRenderOutput()> start;
    std::function<void()> stop;
    std::function<HostRenderOutput()> inspect;
    std::function<HostRenderExportResult(std::string_view kind)> exportImage;
    std::function<HostPixelSampleResult(std::span<const std::array<f64, 2>> pts, bool linear)> readRenderPixels;
    std::function<HostPixelSampleResult(std::span<const std::array<f64, 2>> pts)> readViewportPixels;
    std::function<bool(size_t count, std::vector<HostFrameTiming>& outFrames,
                       HostWorklistStats& outWorklist, u32& outW, u32& outH)> measureFrames;
};

struct HostUvWindowRuntime {
    std::function<bool()> openOrFocus;
    std::function<void()> close;
    std::function<bool()> isOpen;
};

struct HostFilePart {
    Guid128     guid{};
    std::string name;
    std::string file;
    u64         revision = 0;
    std::string version;
};

struct HostFileRefreshResult {
    std::vector<HostFilePart> parts;
    std::string               message;
};

struct HostFileRuntime {
    virtual ~HostFileRuntime() = default;
    virtual void clear() = 0;
    virtual std::string rootScenePathUtf8() const = 0;
    virtual std::string rootBaseDirUtf8() const = 0;
    virtual void setRootScenePathUtf8(std::string_view pathUtf8) = 0;
    virtual void noteRootDocumentEvent(std::string_view pathUtf8, const char* eventKind, const SceneStore& scene) = 0;
    virtual bool makeInstancesEditable(SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                                       std::span<const EntityId> ids, std::string& outErr) = 0;
    virtual void syncExternalInstances(SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                                       std::string_view baseDirUtf8) = 0;
    virtual HostFileRefreshResult refreshLinkedParts(SceneStore& scene, std::vector<CanonicalMesh>* meshes, bool verify) = 0;
    virtual hash::FrameValue projectChanges(const SceneStore& scene, size_t offset, size_t limit,
                                            std::optional<u64> cursor) = 0;
    virtual hash::FrameValue waitForProjectChange(const SceneStore& scene, u64 afterCursor, u64 timeoutMs) = 0;
    virtual void pollProjectChanges(const SceneStore& scene) = 0;
    virtual bool isLocalDirty(const SceneStore& scene) const = 0;
    virtual bool isRootExternalDirty() const = 0;
    virtual std::string rootBaseSignature() const = 0;
    virtual std::string rootDiskSignature() const = 0;
    virtual u64 latestWatchCursor() const = 0;
    virtual void clearModifiedPartsAfterSync(const SceneStore& scene) = 0;
    virtual void refreshLocalSavedRev(const SceneStore& scene) = 0;
    virtual bool readFileBytes(std::string_view pathUtf8, std::vector<u8>& outBytes, std::string& outErr) = 0;
    virtual bool writeFileBytes(std::string_view pathUtf8, std::span<const u8> bytes, bool createOnly, std::string& outErr) = 0;
    virtual bool fileExists(std::string_view pathUtf8) const = 0;
    virtual bool loadHashFile(std::string_view pathUtf8, SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                              bool merge, hash::HashImportResult& outResult, std::string& outErr) = 0;
    virtual bool loadExtraFile(std::string_view pathUtf8, SceneStore& scene, std::vector<CanonicalMesh>& meshes,
                               bool merge, std::span<const u8> memBytes, std::string& outErr) = 0;
    virtual bool exportHtmlPlayer(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                  std::vector<u8>& outBytes, const std::string& title,
                                  const ViewportCamera* cam, std::string& outErr) = 0;
    virtual bool exportExePlayer(const SceneStore& scene, std::span<const CanonicalMesh> meshes,
                                 std::vector<u8>& outBytes, const std::string& title,
                                 const ViewportCamera* cam, std::string& outErr) = 0;
    virtual bool loadStockAsset(const StockAssetParams& sap, SceneStore& targetScene,
                                hash::LoadedStockAsset& outAsset, std::string& outErr,
                                f64 mmToSceneScale = 0.001) = 0;
};

struct HostViewportAccessor {
    std::function<bool(ViewportCamera& outCam, u32& outW, u32& outH)> getActive;
    std::function<void(const ViewportCamera& cam)>                    setActive;
    std::function<bool()>                                             isPivotEdit;
    std::function<bool()>                                             isObjectCoords;
    std::function<void(bool open, const std::string& mode, const std::vector<u32>& axes, bool fit)> setCurvesView;
    std::function<bool(bool& outOpen, std::string& outMode, std::vector<u32>& outAxes, u32& outChannels, u32& outSamples, u32& outTriangles)> getCurvesState;
    std::function<std::string()>                                      getEditMode;
    std::function<void(const std::string&)>                           setEditMode;
    std::function<void(EntityId owner, std::string_view mode, std::span<const std::string> components)> syncComponentSelection{};
    std::function<bool(EntityId owner, std::string_view mode, std::vector<std::string>& outComponents)> readComponentSelection{};
    std::function<void(bool enabled, f64 radiusMm)>                   setSoftSelection{};
    std::function<bool(bool& outEnabled, f64& outRadiusMm)>           getSoftSelection{};
    std::vector<std::filesystem::path> stockSearchRoots{};
    std::function<u32(CanonicalMesh&&)> addStockMesh{};
    // Borrowed for synchronous reads. The main pane outlives the command bus.
    const ViewportCamera* mainPerspective = nullptr;
    // Optional host hierarchy evaluator reusing the desktop JobSystem without per-call thread allocation.
    std::function<void()> evaluateHierarchy{};
    std::function<bool()> surfaceShaded{};
    std::shared_ptr<io::FileInstanceManager> projectFiles;
    std::function<io::FileUpdate(bool)> refreshLinkedParts;
    std::function<void(const std::filesystem::path&)> onSaved;
    std::function<CommandResult()> onNewScene{};
    std::function<CommandResult(const std::filesystem::path& path, bool merge, std::span<const u8> memBytes, const std::string& displayName)> onLoadSceneFile{};
    std::function<CommandResult(std::string_view shareUrl)> onOpenShareUrl{};
    std::function<bool(const TextureAssetRecord&, std::vector<u8>&, u32&, u32&)> decodeImage{};
    std::function<bool(const Guid128&)> textureHasAlpha{};
    std::shared_ptr<HostProgramRuntime> programs;
    std::shared_ptr<HostViewRuntime>    view;
    std::shared_ptr<HostRenderRuntime>  render;
    std::shared_ptr<HostUvWindowRuntime> uvWindow;
    std::shared_ptr<HostFileRuntime>    fileRuntime;
};

// Provided by FRAME_HOST_IO_SOURCES on Desktop/CPU and by wasm_document_api.cpp on WASM.
std::shared_ptr<HostFileRuntime> createDefaultHostFileRuntime(
    SceneStore& scene,
    std::vector<CanonicalMesh>* meshes,
    HostViewportAccessor& viewport);

void commitCreationWithSelection(SceneStore& scene,
                                 HistoryEntry&& history,
                                 EntityId created,
                                 HistorySelection beforeSelection);
EntityId createSelectedEntityWithUndo(SceneStore& scene,
                                     const EntityCreateDesc& desc,
                                     const std::string& label);

CommandResult sceneDiagnostics(const SceneStore& scene);

namespace ai_detail { struct FrameAiSessionState; }

// Hosts replace GPU and window implementations under the same canonical names.
void registerCoreSceneCommands(CommandBus& bus,
                               SceneStore& scene,
                               SceneClipboard* clipboard = nullptr,
                               std::vector<CanonicalMesh>* meshes = nullptr,
                               PluginHost* plugins = nullptr,
                               HostViewportAccessor viewport = {},
                               std::shared_ptr<ai_detail::FrameAiSessionState> sharedState = nullptr);

void registerCanonicalFrameAiCommands(CommandBus& bus,
                                      SceneStore& scene,
                                      std::vector<CanonicalMesh>* meshes = nullptr,
                                      PluginHost* plugins = nullptr,
                                      HostViewportAccessor viewport = {},
                                      std::shared_ptr<ai_detail::FrameAiSessionState> sharedState = nullptr);

} // namespace frame::editor
