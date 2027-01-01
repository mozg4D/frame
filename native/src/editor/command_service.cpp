#include "editor/command_service.hpp"

#include <charconv>
#include <cmath>

namespace frame::editor {

HistoryCut historyCut(HistoryBranch undo, HistoryBranch redo,
                      uint64_t bytes, uint64_t limit) {
    using enum HistoryAction;
    if (undo.keep > undo.count || redo.keep > redo.count) return {Blocked};
    if (bytes <= limit) return {Keep};
    if (undo.count > undo.keep) return {RetireUndo, 1, undo.count - undo.keep};
    if (redo.count > redo.keep) return {RetireRedo, 1, redo.count - redo.keep};
    return {Blocked};
}

ReplayOrder replayOrder(size_t size, bool undo, size_t recover) {
    if (!recover) return {0, size, undo};
    if (recover > size) return {};
    return {undo ? size - recover : 0, recover, !undo};
}

const char* BatchSymbols::validate(Token type, std::string_view text, uint32_t index, bool atomic, BatchBinding* binding) {
    if (type == Token::Command) {
        if (text.empty()) return "Missing batch command name";
        const auto* spec = current = publicCommand(text);
        if (spec && (spec->operation == Operation::Batch || spec->has(command::Coordination)))
            return "Nested or coordination command inside api.batch";
        if (atomic && (!spec || !spec->has(command::Atomic))) return "Command is not allowed inside an atomic batch";
        if (atomic && !spec->has(command::ReadOnly)) ++writes;
        return nullptr;
    }
    if (type == Token::Alias) {
        constexpr auto invalid = "Invalid or duplicate batch result name";
        if (text.empty()) return invalid;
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
    if (key.empty() || key.size() > UINT32_MAX) return badRef;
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
    if (source >= index) return badRef;
    if (binding) *binding = {source, static_cast<uint32_t>(key.size())};
    return nullptr;
}

const char* BatchSymbols::compilePath(std::string_view fullRef, uint32_t index, BatchBinding* binding,
                                      std::vector<BatchPathSegment>& outSegments) {
    BatchBinding local{};
    if (const char* err = validate(Token::Reference, fullRef, index, false, &local)) return err;
    if (binding) *binding = local;
    size_t pos = static_cast<size_t>(local.keyLength);
    while (pos < fullRef.size()) {
        if (fullRef[pos] != '.') return "Invalid or forward batch reference";
        ++pos;
        const size_t dot = fullRef.find('.', pos);
        const size_t end = (dot == std::string_view::npos) ? fullRef.size() : dot;
        const std::string_view seg = fullRef.substr(pos, end - pos);
        if (seg.empty()) return "Invalid or forward batch reference";
        BatchPathSegment ps{};
        ps.offset = static_cast<uint32_t>(pos);
        ps.length = static_cast<uint32_t>(seg.size());
        if (seg == "length") {
            ps.flags |= kBatchSegReservedLength;
        } else if (seg.front() >= '0' && seg.front() <= '9' && !(seg.size() > 1 && seg.front() == '0')) {
            uint32_t idxVal = 0u;
            const auto parsed = std::from_chars(seg.data(), seg.data() + seg.size(), idxVal);
            if (parsed.ec == std::errc{} && parsed.ptr == seg.data() + seg.size()) {
                ps.arrayIndex = idxVal;
                ps.flags |= kBatchSegValidArrayIndex;
            }
        }
        outSegments.push_back(ps);
        pos = end;
    }
    return nullptr;
}

uint32_t commandAdmission(const CommandSpec& entry, bool closingView, bool replacesInBatch) {
    uint32_t flags = static_cast<uint32_t>(Admission::Accepted);
    const auto add = [&](Admission flag) { flags |= static_cast<uint32_t>(flag); };
    const bool closing = closingView && entry.has(command::CloseView);
    const bool batch = entry.operation == Operation::Batch;
    if (entry.canRunDuringGesture(closing)) add(Admission::DuringGesture);
    if (entry.has(command::IOStatus)) add(Admission::IoStatus);
    if (entry.has(command::ReplaceDocument) || (batch && replacesInBatch)) add(Admission::Replace);
    else if (entry.has(command::SaveDocument) || batch) add(Admission::Save);
    if (entry.has(command::ResetDocument)) add(Admission::Reset);
    if (entry.has(command::ResetDocument) || entry.has(command::SaveDocument) || entry.has(command::MergeDocument))
        add(Admission::WaitDocument);
    if (entry.has(command::DetachedReply)) add(Admission::Detached);
    if (closing) add(Admission::Closing);
    if (batch) add(Admission::Batch);
    if (entry.has(command::CommitReceipt)) add(Admission::ReportsCommit);
    if (!entry.has(command::NoEntities)) add(Admission::Entities);
    if (entry.has(command::NeedsView)) add(Admission::View);
    if (entry.has(command::NeedsTimeline)) add(Admission::Timeline);
    return flags;
}

bool CommandService::blocked(Operation op, bool gesture, bool closingView) const {
    const auto* spec = publicCommand(op);
    if (!spec || spec->has(command::Coordination) || (closingView && !spec->has(command::CloseView))) return true;
    return blocked(gesture && !spec->canRunDuringGesture(closingView));
}

uint32_t CommandService::open(Operation op, uint32_t count, bool atomic, bool keepGoing, bool busy, bool closingView) {
    if (blocked(op, busy, closingView) || !count || (atomic && keepGoing)) return 0;
    if (op != Operation::Batch && (count != 1 || atomic || keepGoing)) return 0;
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
    else if (failed_ < 0) failed_ = next_;
    if (++next_ < count_ && (success || keepGoing_)) return Decision::Next;
    next_ = count_;
    decision_ = !atomic_ ? Decision::Return : failed_ < 0 ? Decision::Commit : Decision::Rollback;
    return decision_;
}

Decision CommandService::commitFailed(uint32_t ticket) {
    if (!owns(ticket) || decision_ != Decision::Commit) return Decision::Invalid;
    failed_ = next_ - 1;
    return decision_ = Decision::Rollback;
}

Receipt CommandService::receipt(uint32_t ticket, bool restored) const {
    if (!owns(ticket) || decision_ == Decision::Next) return {0, 0};
    return {restored && decision_ == Decision::Rollback ? 0 : completed_, failed_};
}

BatchReceiptSummary CommandService::batchReceipt(uint32_t ticket, bool restored, bool commitFailedFlag) const {
    const Receipt r = receipt(ticket, restored);
    const bool ok = r.ok();
    const char* msg = (!ok && atomic_ && !restored) ? "Atomic rollback incomplete"
                    : commitFailedFlag ? "Cannot reserve atomic history for commit"
                    : nullptr;
    return {ok, r.completed, r.failedIndex, atomic_, atomic_ && restored && !ok, msg};
}

bool CommandService::close(uint32_t ticket) {
    if (!owns(ticket)) return false;
    owner_ = 0;
    return true;
}
} // namespace frame::editor
