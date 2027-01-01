#pragma once

#include "editor/command_service.hpp"

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

namespace frame::editor {

// One journal per document. An entry owns a range of operations in authoring
// order. Native operations carry their inverses directly. Device and DOM
// payloads stay in the host, identified by the serials in their operations.
// A branch only changes after a complete inverse or edit has been admitted.
template<class Entry>
class HistoryJournal {
    using Stack = std::vector<Entry>;
    Stack undo_, redo_, pending_;
    uint64_t next_, reserved_ = 0;
    bool direction_ = false;
    bool recording_ = false;

public:
    explicit HistoryJournal(uint64_t next = 1) : next_(next) {}
    uint64_t limit = 0;
    bool failed = false;

    bool recording() const noexcept { return recording_; }
    uint64_t mark() const noexcept { return next_; }
    const Stack& branch(bool back) const noexcept { return back ? undo_ : redo_; }
    Stack& branch(bool back) noexcept { return back ? undo_ : redo_; }
    Stack& pending() noexcept { return pending_; }
    const Stack& pending() const noexcept { return pending_; }
    Stack& writable() noexcept { return recording_ ? pending_ : undo_; }
    auto depth(bool back) const noexcept { return branch(back).size(); }
    HistoryCut cut(uint64_t bytes, uint64_t budget, const Stack* protect = nullptr) const {
        return historyCut({undo_.size(), protect == &undo_ ? 1u : 0u},
                          {redo_.size(), protect == &redo_ ? 1u : 0u}, bytes, budget);
    }
    const Entry* head(bool back) const noexcept {
        const auto& stack = branch(back);
        return stack.empty() ? nullptr : &stack.back();
    }
    size_t unused() const noexcept {
        return undo_.capacity() - undo_.size() + redo_.capacity() - redo_.size()
             + pending_.capacity() - pending_.size();
    }

    // Preserve the old Redo branch for an empty batch, a rejected edit and
    // every rollback. Keep serials monotone across cancellation and clear.
    bool begin(size_t calls, uint64_t budget, uint64_t used) {
        if (recording_ || used > budget || calls > (budget - used) / sizeof(Entry)) return false;
        pending_.reserve(calls);
        reserved_ = 0;
        recording_ = true;
        limit = budget;
        failed = false;
        return true;
    }
    void close() {
        Stack{}.swap(pending_);
        reserved_ = 0;
        recording_ = failed = false;
        limit = 0;
    }
    void clear() {
        Stack{}.swap(undo_);
        Stack{}.swap(redo_);
        close();
    }
    void forgetRedo() { Stack{}.swap(redo_); }

    template<class Release>
    uint64_t append(Entry&& entry, Release release, bool keepRedo = false) {
        if (entry.ops.empty()) return 0;
        reserved_ = 0;
        auto& stack = writable();
        if (!entry.seq) entry.seq = next_++;
        stack.push_back(std::move(entry));
        if (!recording_ && !keepRedo && !redo_.empty()) {
            release(redo_);
            forgetRedo();
        }
        return stack.back().seq;
    }

    // Reserve both the destination and the inverse before displacing any
    // staged ownership. Resource-specific charges are supplied by the store.
    bool prepareCommit(uint64_t used, uint64_t scratch) {
        if (!recording_ || failed || used > limit || scratch > limit - used) return false;
        if (!pending_.empty() && undo_.size() == undo_.capacity()) {
            const auto extra = std::max<size_t>(1, undo_.size() / 2);
            if (extra > (limit - used - scratch) / sizeof(Entry)) return false;
            undo_.reserve(undo_.size() + extra);
        }
        return true;
    }
    void combine(Entry& combined) {
        combined.seq = pending_.front().seq;
        if (pending_.size() == 1) combined.ops = std::move(pending_.front().ops);
        else for (auto& row : pending_) {
            combined.ops.insert(combined.ops.end(), std::make_move_iterator(row.ops.begin()),
                                std::make_move_iterator(row.ops.end()));
        }
        close();
    }

    size_t since(uint64_t mark) const {
        if (recording_ || !mark) return undo_.size();
        return static_cast<size_t>(std::lower_bound(undo_.begin(), undo_.end(), mark,
            [](const Entry& e, uint64_t value) { return e.seq < value; }) - undo_.begin());
    }
    ReplayOrder rollback() const { return replayOrder(pending_.size(), true); }

    // The original branch and all leases remain live during asynchronous
    // preparation. A failed prefix is replayed in reverse without publishing.
    ReplayOrder plan(bool back, size_t recover = 0) const {
        const auto* top = head(back);
        if (recording_ || !top) return {};
        return replayOrder(top->ops.size(), back, recover);
    }
    void reserveInverse(bool back) {
        if (recording_ || !head(back)) return;
        auto& to = branch(!back);
        if (to.size() == to.capacity())
            to.reserve(to.size() + std::max<size_t>(1, to.size() / 2));
        reserved_ = head(back)->seq;
        direction_ = back;
    }
    bool complete(bool back, uint64_t serial) {
        auto& from = branch(back);
        auto& to = branch(!back);
        if (recording_ || reserved_ != serial || back != direction_ || from.empty() ||
            from.back().seq != serial || to.size() == to.capacity()) return false;
        reserved_ = 0;
        to.push_back(std::move(from.back()));
        from.pop_back();
        if (from.empty()) Stack{}.swap(from);
        return true;
    }
    void retire(bool back, size_t count) {
        auto& stack = branch(back);
        // An in-flight inverse can evict every old destination record.
        // Retain its reserved slot until the exchange is committed.
        if (count == stack.size() && (!reserved_ || back == direction_)) Stack{}.swap(stack);
        else stack.erase(stack.begin(), stack.begin() + static_cast<ptrdiff_t>(count));
    }
};

} // namespace frame::editor
