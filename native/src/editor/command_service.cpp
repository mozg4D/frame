#include "editor/command_service.hpp"

#include <charconv>
#include <cmath>

namespace frame::editor {

HistoryCut historyCut(HistoryBranch undo, HistoryBranch redo, size_t steps,
                      uint64_t bytes, uint64_t limit) {
    using enum HistoryAction;
    if (undo.keep > undo.count || redo.keep > redo.count ||
        undo.keep > steps || redo.keep > steps) return {Blocked};
    // Step limits belong to each branch. Byte pressure spans both.
    if (undo.count > steps) return {RetireUndo, undo.count - steps, undo.count - steps};
    if (redo.count > steps) return {RetireRedo, redo.count - steps, redo.count - steps};
    if (bytes <= limit) return {Keep};
    if (undo.count > undo.keep) return {RetireUndo, 1, undo.count - undo.keep};
    if (redo.count > redo.keep) return {RetireRedo, 1, redo.count - redo.keep};
    return {Blocked};
}

namespace {
bool indexHistory(std::span<const HistoryKey> keys, size_t ui, size_t metadata,
                  bool undo, std::span<uint32_t> index) {
    if (ui > keys.size() || metadata > keys.size() - ui ||
        keys.size() > UINT32_MAX || index.size() != keys.size()) return false;
    // Input runs start at the stack top, most recent on Undo and oldest
    // on Redo. Merge by sequence in linear time. Never narrow JS serials.
    size_t offset[] = {0, ui, ui + metadata};
    size_t remaining[] = {ui, metadata, keys.size() - ui - metadata};
    const auto valid = [](double v) {
        return v >= 0. && v <= 9007199254740991. && v == std::trunc(v);
    };
    double last = 0;
    for (size_t n = 0; n < keys.size(); ++n) {
        size_t lane = 0, selected = keys.size();
        for (size_t j = 0; j < 3; ++j) if (remaining[j]) {
            const size_t slot = undo ? offset[j] + remaining[j] - 1 : offset[j];
            if (selected == keys.size() || keys[slot].sequence < keys[selected].sequence) {
                selected = slot;
                lane = j;
            }
        }
        const auto& key = keys[selected];
        if (!valid(key.sequence) || key.sequence <= last || !valid(key.group)) return false;
        last = key.sequence;
        index[n] = static_cast<uint32_t>(selected);
        --remaining[lane];
        if (!undo) ++offset[lane];
    }
    return true;
}
}

ReplayOrder replayOrder(size_t size, bool undo, std::span<const HistoryKey> keys,
                        std::span<uint32_t> index, size_t ui, size_t metadata) {
    ReplayOrder entry{0, size, undo};
    if (keys.empty() && index.empty() && !ui && !metadata) return entry;
    if (!size || keys.size() != size || !indexHistory(keys, ui, metadata, undo, index)) return {};
    const auto group = keys[index[entry.index(0)]].group;
    size_t count = 1;
    if (group) {
        while (count < size && keys[index[entry.index(count)]].group == group) ++count;
        // A split group would transfer only part of a transaction.
        for (size_t i = count; i < size; ++i)
            if (keys[index[entry.index(i)]].group == group) return {};
    }
    return {undo ? size - count : 0, count, undo};
}

namespace {

// Pending migrations can only opt in if their effects are already journaled.
// Moved commands derive eligibility exclusively from the typed registry.
bool reversible(std::string_view name) {
    if (const auto* spec = commandSpec(name))
        return spec->history == HistoryPolicy::Reversible || spec->history == HistoryPolicy::ReadOnly;
    constexpr std::string_view pending =
        " app.describe scene.catalogue scene.create scene.update scene.delete "
        "scene.connect scene.convert transform.set transform.apply "
        "mesh.inspect mesh.create mesh.replace mesh.edit mesh.toSplinePatch geometry.bevel "
        "spline.inspect spline.replace spline.rebuild spline.delete spline.border spline.tangents "
        "spline.outline spline.lineCut material.create material.rename material.assign material.remove "
        "material.surfaces uv.inspect uv.set uv.transform uv.unwrap "
        "animation.inspect animation.key animation.tangent animation.sampleTransforms physics.inspect "
        "curves.inspect docs.get docs.search docs.inspect view.project view.pick view.windows "
        "measure.gap belt.route stock.audit render.inspect "
        "diagnostics.frame diagnostics.appearance diagnostics.mesh diagnostics.materials "
        "diagnostics.normals diagnostics.replicas diagnostics.softSelection ";
    if (name.empty() || name.find(' ') != name.npos) return false;
    for (auto p = pending.find(name); p != pending.npos; p = pending.find(name, p + 1))
        if (p && pending[p - 1] == ' ' && p + name.size() < pending.size() && pending[p + name.size()] == ' ') return true;
    return false;
}
} // namespace

const char* BatchSymbols::validate(Token type, std::string_view text, uint32_t index, bool atomic, BatchBinding* binding) {
    if (type == Token::Command) {
        if (text.empty()) return "Missing batch command name";
        if (text == "api.batch" || text.starts_with("collab.") || text == "scene.file.wait")
            return "Nested or coordination command inside api.batch";
        if (atomic && !reversible(text)) return "Command is not allowed inside an atomic batch";
        return nullptr;
    }
    if (type == Token::Alias) {
        constexpr auto invalid = "Invalid or duplicate batch result name";
        if (text.empty() || text.size() > 4096) return invalid;
        for (size_t i = 0; i < text.size(); ++i) {
            const char c = text[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (i && ((c >= '0' && c <= '9') || c == '_'))) continue;
            return invalid;
        }
        return aliases.emplace(text, index).second ? nullptr : invalid;
    }
    constexpr auto badRef = "Invalid or forward batch reference";
    if (type != Token::Reference || text.empty() || text.back() == '.' || text.find("..") != text.npos) return badRef;
    const auto key = text.substr(0, text.find('.'));
    if (key.empty() || key.size() > UINT16_MAX) return badRef;
    uint32_t source = 0;
    if (key.front() >= '0' && key.front() <= '9') {
        if (key.size() > 1 && key.front() == '0') return badRef;
        const auto end = key.data() + key.size();
        const auto parsed = std::from_chars(key.data(), end, source);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return badRef;
    } else {
        const auto it = aliases.find(key);
        if (it == aliases.end()) return badRef;
        source = it->second;
    }
    if (source >= index || source > UINT16_MAX) return badRef;
    if (binding) *binding = {static_cast<uint16_t>(source), static_cast<uint16_t>(key.size())};
    return nullptr;
}

uint32_t CommandService::open(Operation op, uint32_t count, bool atomic, bool keepGoing, bool busy) {
    // Reads may observe a live gesture, but cannot steal another command or batch ticket.
    if (blocked(op, busy) || !count || count > 1000 || (atomic && keepGoing)) return 0;
    if (op != Operation::Batch) {
        if (count != 1 || atomic || keepGoing) return 0;
        bool known = false;
        for (const auto& entry : entryPoints) if (entry.op == op) known = true;
        if (!known) return 0;
    }
    atomic_ = atomic;
    keepGoing_ = keepGoing;
    count_ = count;
    next_ = completed_ = 0;
    failed_ = -1;
    decision_ = Decision::Next;
    if (!++serial_) ++serial_;
    return owner_ = serial_;
}

Decision CommandService::step(uint32_t ticket, bool success) {
    if (!owns(ticket) || next_ >= count_) return Decision::Invalid;
    if (success) ++completed_;
    else if (failed_ < 0) failed_ = static_cast<int>(next_);
    if (++next_ < count_ && (success || keepGoing_)) return Decision::Next;
    next_ = count_;
    decision_ = !atomic_ ? Decision::Return : failed_ < 0 ? Decision::Commit : Decision::Rollback;
    return decision_;
}

Decision CommandService::commitFailed(uint32_t ticket) {
    if (!owns(ticket) || decision_ != Decision::Commit) return Decision::Invalid;
    failed_ = static_cast<int>(next_) - 1;
    return decision_ = Decision::Rollback;
}

Receipt CommandService::receipt(uint32_t ticket, bool restored) const {
    if (!owns(ticket) || decision_ == Decision::Next) return {0, 0};
    return {restored && decision_ == Decision::Rollback ? 0 : completed_, failed_};
}

bool CommandService::close(uint32_t ticket) {
    if (!owns(ticket)) return false;
    owner_ = 0;
    return true;
}
} // namespace frame::editor
