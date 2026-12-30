#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace frame::editor {

// Stored document mode, HASH ordinal and renderer pass are distinct domains.
uint8_t shadingHashIndex(uint8_t saved);
uint8_t shadingSavedCode(uint8_t ordinal);
std::string_view shadingName(uint8_t saved);

// Undo consumes a transaction from its end. Recovery exchanges only the
// prefix that actually ran and visits it in the opposite direction.
struct ReplayOrder {
    size_t first, count;
    bool undo;
    size_t index(size_t step) const { return first + (undo ? count - 1 - step : step); }
};
ReplayOrder replayOrder(size_t size, bool undo, size_t recover = 0);

// A host counts storage records. The protected suffix spans the complete
// inverse of a transfer, even when one transaction occupies several slots.
struct HistoryBranch { size_t count, keep; };
enum class HistoryAction : uint8_t { Keep, RetireUndo, RetireRedo, Blocked };
struct HistoryCut {
    HistoryAction action;
    size_t count = 0, available = 0;
};
HistoryCut historyCut(HistoryBranch undo, HistoryBranch redo,
                      uint64_t bytes, uint64_t limit);

// Published operation numbers are stable ABI values. The catalogue also
// supplies the synchronous web projection emitted by deploy_wasm.py.
enum class Operation : uint32_t {
    Ungroup = 1,
    Batch = 2,
    Group = 3,
    Create = 4,
    Update = 5,
    Select = 6,
    Transform = 7,
    History = 8,
    Inspect = 9,
    Connect = 10,
    Convert = 11,
    Duplicate = 12,
    TagList = 13,
    TagSet = 14,
    TagRead = 15,
    PluginsList = 16,
    PluginsDescribe = 17,
    PluginsCommand = 18,
    PluginsCreate = 19,
    CurvesInspect = 20,
    CurvesView = 21,
    SceneCatalogue = 22,
    ProgramsDescribe = 23,
    ProgramsStatus = 24,
    ProgramsPanel = 25,
    ProgramsSurfaces = 26,
    ProgramsStart = 27,
    ProgramsStop = 28,
    ProgramsRestart = 29,
    ProgramsInvoke = 30,
    ProgramsJob = 31,
    ProgramsTerminateContext = 32,
    AuthorDataGet = 33,
    AuthorDataInspect = 34,
    AuthorDataReplace = 35,
    FieldsList = 36,
    FieldsRead = 37,
    FieldsReadBatch = 38,
    FieldsWrite = 39,
    AppDescribe = 40,
    ViewSolo = 41,
    DiagnosticsImport = 42,
    DiagnosticsSoftSelection = 43,
    MorphEdit = 44,
    MorphImportSkeleton = 45,
    PhysicsInspect = 46,
    PhysicsConfigure = 47,
    PhysicsSetMasses = 48,
    PhysicsStep = 49,
    PhysicsReset = 50,
    AnimationKey = 51,
    AnimationSeek = 52,
    AnimationTrajectory = 53,
    AnimationTangent = 54,
    AnimationCapture = 55,
    AnimationLoop = 56,
    AnimationPlay = 57,
    AnimationPause = 58,
    AnimationSampleTransforms = 59,
    AnimationInspect = 60,
    EditCopy = 61,
    EditPaste = 62,
    DocsGet = 63,
    DocsCreate = 64,
    DocsUpdate = 65,
    DocsDelete = 66,
    DocsReplace = 67,
    DocsSearch = 68,
    DocsInspect = 69,
    InstanceFiles = 70,
    SceneNew = 71,
    SceneDelete = 72,
    SelectionInvert = 73,
    SelectionRectangle = 74,
    SelectionPick = 75,
    MaterialRename = 76,
    MaterialCreate = 77,
    MaterialTexture = 78,
    MaterialAssign = 79,
    MaterialSurfaces = 80,
    DiagnosticsMaterials = 81,
    MaterialRemove = 82,
    UvInspect = 83,
    UvSet = 84,
    UvUnwrap = 85,
    UvTransform = 86,
    UvRenderTemplate = 87,
    UvWindow = 88,
    SplineOutline = 89,
    SplineLineCut = 90,
    MeshInspect = 91,
    MeshReplace = 92,
    MeshEdit = 93,
    SelectionLoop = 94,
    SelectionSoft = 95,
    GeometryBevel = 96,
    MeshToSplinePatch = 97,
    RenderStart = 98,
    RenderExport = 99,
    RenderStop = 100,
    RenderPixels = 101,
    RenderInspect = 102,
    SplineInspect = 103,
    SplineReplace = 104,
    SplineRebuild = 105,
    SplineDelete = 106,
    SplineBorder = 107,
    SplineTangents = 108,
    TransformApply = 109,
    TransformSetLiveBatch = 110,
    MeasureGap = 111,
    BeltRoute = 112,
    StockAudit = 113,
    ViewWindows = 114,
    ViewWindow = 115,
    ViewSet = 116,
    ViewProject = 117,
    ViewPick = 118,
    SceneMerge = 119,
    SceneOpen = 120,
    SceneShare = 121,
    DiagnosticsPixels = 122,
    SceneFile = 123,
    SceneFileSync = 124,
    SceneFileReload = 125,
    SceneFileChanges = 126,
    SceneFileRequest = 127,
    SceneFileCancel = 128,
    SceneHostConnect = 129,
    SceneHostDisconnect = 130,
    SceneSave = 131,
    SceneSaveAs = 132,
    SceneExport = 133,
    SceneExportRead = 134,
    SceneExportRelease = 135,
    DiagnosticsReplicas = 136,
    DiagnosticsAppearance = 137,
    DiagnosticsMesh = 138,
    DiagnosticsNormals = 139,
    MeshCreate = 140,
    DiagnosticsFrame = 141,
    SceneFileWait = 142,
    CollabJoin = 143,
    CollabUpdate = 144,
    CollabLeave = 145,
    CollabParticipants = 146,
    CollabClaims = 147,
    CollabClaim = 148,
    CollabRelease = 149,
    CollabMessage = 150,
    CollabEvents = 151,
    CollabRun = 152,
    CollabRequest = 153,
};

enum class ResultType { PromotedObjects, BranchObject, Selection, BatchReceipt, SceneDescription, History, Handler };
namespace command {
enum Flag : uint32_t {
    Write = 0, ReadOnly = 1, Atomic = 2, Coordination = 4, DataOnly = 8, Authoring = 16,
    IOStatus = 32, ReplaceDocument = 64, SaveDocument = 128, MergeDocument = 256,
    CloseView = 512, DetachedReply = 1024, ResetDocument = 2048, NativeFields = 4096, CommitReceipt = 8192
};
}
namespace argument { struct Rule; }
struct CommandSpec {
    Operation operation;
    std::string_view name;
    uint32_t flags;
    ResultType result;
    std::string_view description;
    const argument::Rule* input;
    constexpr bool has(command::Flag flag) const { return (flags & flag) != 0; }
    constexpr bool canRunDuringGesture(bool closingView = false) const {
        return (has(command::ReadOnly) && !has(command::SaveDocument) && !has(command::Authoring)) ||
               (closingView && has(command::CloseView));
    }
};
std::span<const CommandSpec> publicCommands();
const CommandSpec* publicCommand(Operation operation);
const CommandSpec* publicCommand(std::string_view name);
// Commands with a typed result also use the canonical owner binding and
// receipt protocol. Host-specific result writers are still being retired.
inline const CommandSpec* commandSpec(std::string_view name) {
    const auto* spec = publicCommand(name);
    return spec && spec->result != ResultType::Handler ? spec : nullptr;
}

// The preflight result tells a host which fences to enter. I/O and popup
// implementations supply the waits. Only the core chooses the applicable set.
enum class Admission : uint32_t {
    Accepted = 1, DuringGesture = 2, IoStatus = 4, Replace = 8, Save = 16,
    Reset = 32, WaitDocument = 64, Detached = 128, Closing = 256, Batch = 512, ReportsCommit = 1024
};
uint32_t commandAdmission(const CommandSpec& entry, bool closingView, bool replacesInBatch);

// JSON Schema owns every $ref inside its definition. This is the only
// author record variant with a definition field (validRecordPayload).
// The empty segment consumes one array index. Shared with the web registry.
inline constexpr std::string_view batchLiteralPath[] = {"authorData.replace","records","","payload","definition"};

enum class Token : uint32_t { Command = 0, Alias = 1, Reference = 2 };
// A result index and the ASCII root length fit in the consumed WASM token
// header. Compiled path segments validate array indices identically on both hosts.
struct BatchBinding { uint32_t source, keyLength; };
inline constexpr uint32_t kBatchSegValidArrayIndex = 1u;
inline constexpr uint32_t kBatchSegReservedLength  = 2u;
struct BatchPathSegment {
    uint32_t offset     = 0u;
    uint32_t length     = 0u;
    uint32_t arrayIndex = 0u;
    uint32_t flags      = 0u;
};
struct BatchSymbols {
    size_t writes = 0;
    const char* validate(Token type, std::string_view text, uint32_t index, bool atomic,
                         BatchBinding* binding = nullptr);
    const char* compilePath(std::string_view fullRef, uint32_t index, BatchBinding* binding,
                            std::vector<BatchPathSegment>& outSegments);
private:
    // Names borrow the request during preflight only.
    std::unordered_map<std::string_view, uint32_t> aliases;
};

enum class Decision : uint32_t { Invalid = 0, Next = 1, Return = 2, Commit = 3, Rollback = 4 };
struct Receipt {
    uint32_t completed;
    int64_t failedIndex;
    bool ok() const { return failedIndex < 0; }
};
struct BatchReceiptSummary {
    bool ok = false;
    uint32_t completed = 0u;
    int64_t failedIndex = -1;
    bool atomic = false;
    bool rolledBack = false;
    const char* message = nullptr;
};
struct CommandService {
    static constexpr const char* busyMessage = "Finish the active editor gesture first";
    bool blocked(bool gesture) const { return owner_ || gesture; }
    bool blocked(Operation op, bool gesture, bool closingView = false) const;
    // Hosts wake FIFO waiters (the JS promise queue or the single desktop
    // event loop). Only the active ticket can advance or release a transaction.
    uint32_t open(Operation op, uint32_t count, bool atomic, bool keepGoing, bool busy, bool closingView = false);
    Decision step(uint32_t ticket, bool success);
    bool close(uint32_t ticket);
    bool owns(uint32_t ticket) const { return ticket && ticket == owner_; }
    uint32_t activeTicket() const { return owner_; }
    // A failed journal commit still requires a rollback. Only acknowledge
    // rollback once the host has restored the document and previous Redo.
    Decision commitFailed(uint32_t ticket);
    Receipt receipt(uint32_t ticket, bool restored = false) const;
    BatchReceiptSummary batchReceipt(uint32_t ticket, bool restored, bool commitFailedFlag) const;
private:
    uint32_t serial_ = 0, owner_ = 0, count_ = 0, next_ = 0, completed_ = 0;
    int64_t failed_ = -1;
    Decision decision_ = Decision::Invalid;
    bool atomic_ = false, keepGoing_ = false;
};

} // namespace frame::editor
