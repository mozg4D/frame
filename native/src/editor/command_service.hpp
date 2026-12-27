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

// Numeric values are part of the versioned WASM ABI.
enum class Operation : uint32_t {
    Ungroup = 1, Batch = 2, Group = 3, Create = 4, Update = 5,
    Select = 6, Transform = 7, History = 8, Inspect = 9, Connect = 10, Convert = 11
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
    {Operation::Convert, "scene.convert"}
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

// The deploy step also emits these descriptors into the synchronous JS registry.
inline constexpr CommandSpec commandRegistry[] = {
    {Operation::Ungroup, HistoryPolicy::Reversible, ResultType::PromotedObjects,
     "scene.ungroup", "Ungroup selected Group roots, preserving child world transforms in one Undo.",
     R"json({"type":"object","properties":{"ids":{"type":"array","items":{"type":"string","maxLength":4096},"maxItems":100000}},"additionalProperties":false})json"},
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
struct BatchSymbols {
    std::unordered_map<std::string_view, uint32_t> aliases;
    std::optional<uint32_t> resolve(std::string_view key, uint32_t index) const;
    // Names borrow the parsed request or a single caller-owned WASM span.
    const char* validate(Token type, std::string_view text, uint32_t index, bool atomic);
};

enum class Decision : uint32_t { Invalid = 0, Next = 1, Return = 2, Commit = 3, Rollback = 4 };
struct Receipt {
    uint32_t completed;
    int failedIndex;
    bool ok() const { return failedIndex < 0; }
};
struct CommandService {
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
