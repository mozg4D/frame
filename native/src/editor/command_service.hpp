#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>

namespace frame::editor {

// An entry is a contiguous range in authored order. A dense desktop
// journal already owns that range. Separate host journals supply an
// index of the transaction without moving their snapshots or GPU leases.
struct HistoryKey { double sequence, group; };
struct ReplayOrder {
    size_t first, count;
    bool undo;
    size_t index(size_t step) const { return first + (undo ? count - 1 - step : step); }
};
ReplayOrder replayOrder(size_t size, bool undo, std::span<const HistoryKey> keys = {},
                        std::span<uint32_t> index = {}, size_t ui = 0, size_t metadata = 0);

// A host counts storage records. The protected suffix spans the complete
// inverse of a transfer, even when one transaction occupies several slots.
struct HistoryBranch { size_t count, keep; };
enum class HistoryAction : uint8_t { Keep, RetireUndo, RetireRedo, Blocked };
struct HistoryCut {
    HistoryAction action;
    size_t count = 0, available = 0;
};
HistoryCut historyCut(HistoryBranch undo, HistoryBranch redo, size_t steps,
                      uint64_t bytes, uint64_t limit);

// Numeric values are part of the versioned WASM ABI.
enum class Operation : uint32_t {
    Ungroup = 1, Batch = 2, Group = 3, Create = 4, Update = 5,
    Select = 6, Transform = 7, History = 8, Inspect = 9, Connect = 10, Convert = 11, Duplicate = 12
};
// Admission is shared even where a descriptor still covers other kinds of
// objects, component edits or host-specific history queries.
struct EntryPoint { Operation op; std::string_view name; };
inline constexpr EntryPoint entryPoints[] = {
    {Operation::Ungroup, "scene.ungroup"}, {Operation::Batch, "api.batch"},
    {Operation::Group, "scene.group"}, {Operation::Create, "scene.create"},
    {Operation::Update, "scene.update"}, {Operation::Select, "scene.select"},
    {Operation::Transform, "transform.set"}, {Operation::History, "edit.history"},
    {Operation::Inspect, "scene.inspect"}, {Operation::Connect, "scene.connect"},
    {Operation::Convert, "scene.convert"}, {Operation::Duplicate, "scene.duplicate"}
};
constexpr std::optional<Operation> operationFor(std::string_view name) {
    for (const auto& entry : entryPoints) if (entry.name == name) return entry.op;
    return {};
}
enum class HistoryPolicy { Reversible, Transient, Container, ReadOnly, Journal };
enum class ResultType { PromotedObjects, BranchObject, Selection, BatchReceipt, SceneDescription, History };
struct CommandSpec {
    Operation operation;
    HistoryPolicy history;
    ResultType result;
    std::string_view name, description, schema;
};

// Coordination bypasses the editor FIFO. Its public schema is shared
// without allocating an operation number or opening a second ticket.
struct CoordinationSpec { std::string_view name, description, schema; };
inline constexpr CoordinationSpec coordinationRegistry[] = {
    {"collab.join", "Join this Frame page as a chat/agent. Presence, notes and messages are ephemeral and advisory; no objects are locked. Keep the returned participant ID for later calls.",
     R"json({"type":"object","properties":{"name":{"type":"string","maxLength":256},"task":{"type":"string","maxLength":4096},"ttlSeconds":{"type":"integer","minimum":1,"maximum":86400}},"additionalProperties":false,"required":["name"]})json"},
    {"collab.update", "Heartbeat or update participant/task. Attributed requests also renew presence. Default idle expiry is 30 minutes; active requests do not expire.",
     R"json({"type":"object","properties":{"session":{"type":"string","maxLength":64},"name":{"type":"string","maxLength":256},"task":{"type":"string","maxLength":4096},"ttlSeconds":{"type":"integer","minimum":1,"maximum":86400}},"additionalProperties":false,"required":["session"]})json"},
    {"collab.leave", "Leave and remove this participant's advisory notes. Queued requests recheck presence; already admitted effects are not rolled back. Safe to repeat.",
     R"json({"type":"object","properties":{"session":{"type":"string","maxLength":64}},"additionalProperties":false,"required":["session"]})json"},
    {"collab.participants", "List active chats/tasks, current document token and coordination policy without waiting for native GPU/editor work.",
     R"json({"type":"object","properties":{"offset":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":1000}},"additionalProperties":false})json"},
    {"collab.claims", "List advisory work notes. Optional ids filter overlapping hierarchy scopes; shared materials/Instance sources outside the hierarchy require separate notes.",
     R"json({"type":"object","properties":{"offset":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":1000},"session":{"type":"string","maxLength":64},"ids":{"type":"array","items":{"type":"string","maxLength":4096},"maxItems":1000,"minItems":1},"descendants":{"type":"boolean"}},"additionalProperties":false})json"},
    {"collab.claim", "Mark native objects/groups (or scene) as your working scope. Descendants are included by default. Overlaps are returned as information and always allowed; claims never block native/UI edits.",
     R"json({"type":"object","properties":{"session":{"type":"string","maxLength":64},"ids":{"type":"array","items":{"type":"string","maxLength":4096},"maxItems":1000,"minItems":1},"task":{"type":"string","maxLength":4096},"descendants":{"type":"boolean"}},"additionalProperties":false,"required":["session","ids"]})json"},
    {"collab.release", "Release one of your work notes, or all when claim is omitted. No scene/history changes.",
     R"json({"type":"object","properties":{"session":{"type":"string","maxLength":64},"claim":{"type":"string","maxLength":64}},"additionalProperties":false,"required":["session"]})json"},
    {"collab.message", "Publish a coordination message, optionally addressed to another participant. Messages are public within this page; read them through collab.events.",
     R"json({"type":"object","properties":{"session":{"type":"string","maxLength":64},"to":{"type":"string","maxLength":64},"text":{"type":"string","maxLength":4096}},"additionalProperties":false,"required":["session","text"]})json"},
    {"collab.events", "Poll bounded command/presence/message history using stream and after cursor. nextCursor advances over addressed messages too. truncated/reset requires a fresh participants/claims/scene read.",
     R"json({"type":"object","properties":{"session":{"type":"string","maxLength":64},"stream":{"type":"string","maxLength":64},"after":{"type":"integer","minimum":0},"limit":{"type":"integer","minimum":1,"maximum":1000}},"additionalProperties":false})json"},
    {"collab.run", "Run one native command or api.batch with participant attribution and a unique request ID. Repeating identical arguments returns its receipt without executing again. Optional document/expected pins reject stale work. Result retention is bounded; expired result payloads never cause re-execution. Check state and batch partial results.",
     R"json({"type":"object","properties":{"session":{"type":"string","maxLength":64},"requestId":{"type":"string","maxLength":128},"name":{"type":"string","maxLength":4096},"args":{"type":"object","properties":{},"additionalProperties":true},"document":{"type":"string","maxLength":64},"expected":{"type":"object","properties":{"epoch":{"type":"string","maxLength":4096},"revision":{"type":"integer","minimum":0}},"additionalProperties":false,"required":["epoch","revision"]}},"additionalProperties":false,"required":["session","requestId","name"]})json"},
    {"collab.request", "Inspect a request, including pending state, without waiting for the native FIFO. Request IDs remain reserved for the participant lifetime; large/old payloads may have resultAvailable:false.",
     R"json({"type":"object","properties":{"session":{"type":"string","maxLength":64},"requestId":{"type":"string","maxLength":128},"includeResult":{"type":"boolean"}},"additionalProperties":false,"required":["session","requestId"]})json"},
};

inline constexpr const CoordinationSpec* coordinationSpec(std::string_view name) {
    if (name.starts_with("collab."))
        for (const auto& spec : coordinationRegistry) if (spec.name == name) return &spec;
    return nullptr;
}

// The deploy step also emits these descriptors into the synchronous JS registry.
inline constexpr CommandSpec commandRegistry[] = {
    {Operation::Ungroup, HistoryPolicy::Reversible, ResultType::PromotedObjects,
     "scene.ungroup", "Ungroup selected Group roots, preserving child world transforms in one Undo.",
     R"json({"type":"object","properties":{"ids":{"type":"array","items":{"type":"string","maxLength":4096},"maxItems":100000}},"additionalProperties":false})json"},
    {Operation::Duplicate, HistoryPolicy::Reversible, ResultType::PromotedObjects,
     "scene.duplicate", "Copy the requested branches in one Undo and return the copied roots in document order.",
     R"json({"type":"object","properties":{"ids":{"type":"array","items":{"type":"string","maxLength":4096},"maxItems":10000,"minItems":1}},"additionalProperties":false,"required":["ids"]})json"},
    {Operation::Group, HistoryPolicy::Reversible, ResultType::BranchObject,
     "scene.group", "Group selected roots at the first Browser row, preserving hierarchy and world transforms.",
     R"json({"type":"object","properties":{"ids":{"type":"array","items":{"type":"string","maxLength":4096},"maxItems":100000,"minItems":1}},"required":["ids"],"additionalProperties":false})json"},
    {Operation::Select, HistoryPolicy::Transient, ResultType::Selection,
     "scene.select", "Select objects or Vertex/Polygon components on one editable mesh or spline. Spline keys can include segment and handle IDs in Edge/Vertex. Object selection returns objects and ids in authored order, count and primary (the first requested hash or null).",
     R"json({"type":"object","properties":{"ids":{"type":"array","items":{"type":"string","maxLength":4096}},"mode":{"type":"string","enum":["object","vertex","edge","polygon"]},"components":{"type":"array","items":{"type":["integer","string"]},"maxItems":100000}},"additionalProperties":false,"required":["ids"]})json"},
    {Operation::Inspect, HistoryPolicy::ReadOnly, ResultType::SceneDescription,
     "scene.inspect", "Read scene, selection, camera and performance state. Groups and Targets report direct inputs in authored order and world bounds in mm. Empty branches use a 12 pixel helper radius in the active view. No geometry readback.",
     R"json({"type":"object","properties":{},"additionalProperties":false})json"},
    {Operation::History, HistoryPolicy::Journal, ResultType::History,
     "edit.history", "Undo or redo one transaction. Return the current selection and changed (false on an empty stack). Status and inspect report both depths, memory and host labels. Clear discards both stacks and returns status. Excluded from atomic batches.",
     R"json({"type":"object","properties":{"action":{"type":"string","enum":["undo","redo","status","inspect","clear"]}},"additionalProperties":false,"required":["action"]})json"},
    {Operation::Batch, HistoryPolicy::Container, ResultType::BatchReceipt,
     "api.batch", "Run commands in one FIFO slot. Use as and $ref for earlier results. Ordinary errors retain completed edits. Atomic commands share one Undo or roll back.",
     R"json({"type":"object","properties":{"commands":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string","maxLength":4096},"args":{"type":"object","properties":{},"additionalProperties":true},"as":{"type":"string","maxLength":4096}},"additionalProperties":false,"required":["name"]},"maxItems":1000,"minItems":1},"continueOnError":{"type":"boolean"},"atomic":{"type":"boolean"}},"additionalProperties":false,"required":["commands"]})json"}
};
constexpr const CommandSpec* commandSpec(std::string_view name) {
    for (const auto& spec : commandRegistry) if (spec.name == name) return &spec;
    return nullptr;
}

// Canonical command arguments. Public batches validate these before any
// effect and again after binding. The native bus also has separate low-level
// forms, so inclusion here does not change its history or reply policies.
inline constexpr std::string_view commandInputs = R"inputs({
  "authorData.get": {"type":"object","properties":{"owner":{"type":"string","maxLength":32}},"additionalProperties":false,"required":["owner"]},
  "authorData.inspect": {"type":"object","properties":{"owner":{"type":"string","maxLength":32}},"additionalProperties":false,"required":["owner"]},
  "authorData.replace": {"type":"object","properties":{"owner":{"type":"string","maxLength":32},"expected":{"type":"object","properties":{"epoch":{"type":"string","maxLength":4096},"revision":{"type":"integer","minimum":0,"maximum":9007199254740990}},"additionalProperties":false,"required":["epoch","revision"]},"records":{"type":"array","items":{},"maxItems":512}},"additionalProperties":false,"required":["owner","expected","records"]},
  "fields.list": {"type":"object","properties":{"owner":{"type":"string","maxLength":32}},"additionalProperties":false,"required":["owner"]},
  "fields.read": {"type":"object","properties":{"owner":{"type":"string","maxLength":32},"field":{"type":"string","maxLength":128}},"additionalProperties":false,"required":["owner","field"]},
  "fields.readBatch": {"type":"object","properties":{"reads":{"type":"array","items":{"type":"object","properties":{"owner":{"type":"string","maxLength":32},"field":{"type":"string","maxLength":128}},"additionalProperties":false,"required":["owner","field"]},"maxItems":128,"minItems":1},"epoch":{"type":"string","maxLength":4096}},"additionalProperties":false,"required":["reads"]},
  "fields.write": {"type":"object","properties":{"writes":{"type":"array","items":{"type":"object","properties":{"owner":{"type":"string","maxLength":32},"field":{"type":"string","maxLength":4096},"value":{},"epoch":{"type":"string","maxLength":4096},"revision":{"type":"integer","minimum":0,"maximum":9007199254740990}},"additionalProperties":false,"required":["owner","field","value","epoch","revision"]},"maxItems":128,"minItems":1}},"additionalProperties":false,"required":["writes"]},
  "scene.create": {"type":"object","properties":{"type":{"type":"string","maxLength":4096},"name":{"type":"string","maxLength":4096},"parent":{"type":"string","maxLength":4096},"inputs":{"type":"array","items":{"type":"string","maxLength":4096},"maxItems":128},"params":{"type":"object","properties":{},"additionalProperties":true}},"additionalProperties":false,"required":["type"]},
  "scene.update": {"type":"object","properties":{"id":{"type":"string","maxLength":4096},"name":{"type":"string","maxLength":4096},"parent":{"type":"string","maxLength":4096},"visible":{"type":"boolean"},"enabled":{"type":"boolean"},"params":{"type":"object","properties":{},"additionalProperties":true}},"additionalProperties":false,"required":["id"]}
})inputs";

// JSON Schema owns every $ref inside its definition. This is the only
// author record variant with a definition field (validRecordPayload).
// The empty segment consumes one array index. Shared with the web registry.
inline constexpr std::string_view batchLiteralPath[] = {"authorData.replace","records","","payload","definition"};

enum class Token : uint32_t { Command = 0, Alias = 1, Reference = 2 };
// A result index and the ASCII root length fit in the consumed WASM token
// header. The remaining path is resolved against each host's actual result.
struct BatchBinding { uint16_t source, keyLength; };
struct BatchSymbols {
    const char* validate(Token type, std::string_view text, uint32_t index, bool atomic,
                         BatchBinding* binding = nullptr);
private:
    // Names borrow the request during preflight only.
    std::unordered_map<std::string_view, uint32_t> aliases;
};

enum class Decision : uint32_t { Invalid = 0, Next = 1, Return = 2, Commit = 3, Rollback = 4 };
struct Receipt {
    uint32_t completed;
    int failedIndex;
    bool ok() const { return failedIndex < 0; }
};
struct CommandService {
    static constexpr const char* busyMessage = "Finish the active editor gesture first";
    bool blocked(bool gesture) const { return owner_ || gesture; }
    bool blocked(Operation op, bool gesture) const { return blocked(gesture && op != Operation::Inspect); }
    // Hosts wake FIFO waiters (the JS promise queue or the single desktop
    // event loop). Only the active ticket can advance or release a transaction.
    uint32_t open(Operation op, uint32_t count, bool atomic, bool keepGoing, bool busy);
    Decision step(uint32_t ticket, bool success);
    bool close(uint32_t ticket);
    bool owns(uint32_t ticket) const { return ticket && ticket == owner_; }
    // A failed journal commit still requires a rollback. Only acknowledge
    // rollback once the host has restored the document and previous Redo.
    Decision commitFailed(uint32_t ticket);
    Receipt receipt(uint32_t ticket, bool restored = false) const;
private:
    uint32_t serial_ = 0, owner_ = 0, count_ = 0, next_ = 0, completed_ = 0;
    int failed_ = -1;
    Decision decision_ = Decision::Invalid;
    bool atomic_ = false, keepGoing_ = false;
};

} // namespace frame::editor
