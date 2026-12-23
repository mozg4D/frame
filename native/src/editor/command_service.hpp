#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace frame::editor {

// Numeric values are part of the versioned WASM ABI.
enum class Operation : uint32_t { Ungroup = 1, Batch = 2 };
enum class HistoryPolicy { Reversible, Container };
enum class ResultType { PromotedObjects, BatchReceipt };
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
    {Operation::Batch, HistoryPolicy::Container, ResultType::BatchReceipt,
     "api.batch", "Run commands in one FIFO slot. Use as and $ref for earlier results. Ordinary errors retain completed edits. Atomic commands share one Undo or roll back.",
     R"json({"type":"object","properties":{"commands":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string","maxLength":4096},"args":{"type":"object","properties":{},"additionalProperties":true},"as":{"type":"string","maxLength":4096}},"additionalProperties":false,"required":["name"]},"maxItems":1000,"minItems":1},"continueOnError":{"type":"boolean"},"atomic":{"type":"boolean"}},"additionalProperties":false,"required":["commands"]})json"}
};
constexpr const CommandSpec* commandSpec(std::string_view name) {
    for (const auto& spec : commandRegistry) if (spec.name == name) return &spec;
    return nullptr;
}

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
