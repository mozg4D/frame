#include "editor/command_service.hpp"

#include <charconv>

namespace frame::editor {
namespace {

// Pending migrations can only opt in if their effects are already journaled.
// Moved commands derive eligibility exclusively from the typed registry.
bool reversible(std::string_view name) {
    if (const auto* spec = commandSpec(name))
        return spec->history == HistoryPolicy::Reversible || spec->history == HistoryPolicy::ReadOnly;
    constexpr std::string_view pending =
        " app.describe scene.catalogue scene.create scene.update scene.duplicate scene.delete "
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

const char* BatchSymbols::validate(Token type, std::string_view text, uint32_t index, bool atomic) {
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
    return resolve(key, index) ? nullptr : badRef;
}

std::optional<uint32_t> BatchSymbols::resolve(std::string_view key, uint32_t index) const {
    if (auto it = aliases.find(key); it != aliases.end() && it->second < index) return it->second;
    if (key.empty() || (key.size() > 1 && key.front() == '0')) return {};
    uint32_t n = 0;
    const auto end = key.data() + key.size();
    const auto parsed = std::from_chars(key.data(), end, n);
    if (parsed.ec != std::errc{} || parsed.ptr != end || n >= index) return {};
    return n;
}

uint32_t CommandService::open(Operation op, uint32_t count, bool atomic, bool keepGoing, bool busy) {
    // Reads may observe a live gesture, but cannot steal another command or batch ticket.
    if (owner_ || (busy && op != Operation::Inspect) || !count || count > 1000 || (atomic && keepGoing)) return 0;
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
