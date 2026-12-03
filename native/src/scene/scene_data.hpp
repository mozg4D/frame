#pragma once

#include "core/types.hpp"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame {

// =============================================================================
// Scene Documentation Store (FrameDocumentation contract: bounded undo, epoch, HASH persistence)
// =============================================================================

class SceneDocStore {
public:
    void reset() {
        text_.clear();
        undoStack_.clear();
        redoStack_.clear();
        ++epoch_;
        revision_ = 0;
    }

    void loadFromHash(std::string text) {
        text_ = std::move(text);
        undoStack_.clear();
        redoStack_.clear();
        ++epoch_;
        ++revision_;
    }

    bool setText(std::string newText, bool recordUndo = true) {
        if (newText == text_) return false;
        if (recordUndo) {
            if (undoStack_.size() >= kMaxUndoSteps) undoStack_.erase(undoStack_.begin());
            undoStack_.push_back(text_);
            redoStack_.clear();
        }
        text_ = std::move(newText);
        ++revision_;
        return true;
    }

    bool undo() {
        if (undoStack_.empty()) return false;
        redoStack_.push_back(text_);
        text_ = std::move(undoStack_.back());
        undoStack_.pop_back();
        ++revision_;
        return true;
    }

    bool redo() {
        if (redoStack_.empty()) return false;
        undoStack_.push_back(text_);
        text_ = std::move(redoStack_.back());
        redoStack_.pop_back();
        ++revision_;
        return true;
    }

    const std::string& text() const { return text_; }
    u64 epoch() const { return epoch_; }
    u64 revision() const { return revision_; }
    bool canUndo() const { return !undoStack_.empty(); }
    bool canRedo() const { return !redoStack_.empty(); }

private:
    static constexpr size_t kMaxUndoSteps = 128;
    std::string              text_;
    std::vector<std::string> undoStack_;
    std::vector<std::string> redoStack_;
    u64                      epoch_    = 1;
    u64                      revision_ = 0;
};

// =============================================================================
// AuthorData Store (FrameAuthorData contract: 512 records/owner, 4096 retired tombstones, CAS revision)
// =============================================================================

struct AuthorRecord {
    std::string id;
    std::string kind = "data"; // "data" | "source" | "schema" | "binding" | "opaque"
    std::string format;        // e.g. "frame.scene-control"
    std::string payload;       // UTF-8 structured/opaque payload (inert by default!)
    u64         revision = 1;
};

struct AuthorEnvelope {
    u32                                           version  = 1;
    u64                                           revision = 0;
    std::unordered_map<std::string, AuthorRecord> records;
    std::unordered_set<std::string>               retired; // Tombstones (never reused within document!)
};

class AuthorDataStore {
public:
    static constexpr size_t kMaxRecordsPerOwner = 512;
    static constexpr size_t kMaxRetiredPerOwner = 4096;

    void clear() {
        envelopes_.clear();
        ++globalCasGeneration_;
    }

    const AuthorEnvelope* find(Guid128 ownerGuid) const {
        auto it = envelopes_.find(ownerGuid);
        return it != envelopes_.end() ? &it->second : nullptr;
    }

    const AuthorRecord* get(Guid128 ownerGuid, const std::string& id) const {
        const AuthorEnvelope* env = find(ownerGuid);
        if (!env) return nullptr;
        auto it = env->records.find(id);
        return it != env->records.end() ? &it->second : nullptr;
    }

    bool replace(Guid128 ownerGuid, AuthorRecord rec, u64 expectedRevision = 0, std::string* outError = nullptr) {
        if (rec.id.empty() || rec.id.size() > 128) {
            if (outError) *outError = "Invalid authorData record id";
            return false;
        }
        AuthorEnvelope& env = envelopes_[ownerGuid];
        if (expectedRevision != 0 && env.revision != expectedRevision) {
            if (outError) *outError = "CAS revision mismatch";
            return false;
        }
        if (env.retired.count(rec.id)) {
            if (outError) *outError = "Record id is permanently retired in this document";
            return false;
        }
        const bool isNew = (env.records.find(rec.id) == env.records.end());
        if (isNew && env.records.size() >= kMaxRecordsPerOwner) {
            if (outError) *outError = "Owner authorData record limit (512) reached";
            return false;
        }
        rec.revision = env.revision + 1;
        env.records[rec.id] = std::move(rec);
        ++env.revision;
        ++globalCasGeneration_;
        return true;
    }

    bool remove(Guid128 ownerGuid, const std::string& id, std::string* outError = nullptr) {
        auto it = envelopes_.find(ownerGuid);
        if (it == envelopes_.end()) return false;
        AuthorEnvelope& env = it->second;
        auto rit = env.records.find(id);
        if (rit == env.records.end()) return false;
        if (env.retired.size() >= kMaxRetiredPerOwner) {
            if (outError) *outError = "Owner retired tombstone cap (4096) reached";
            return false;
        }
        env.records.erase(rit);
        env.retired.insert(id);
        ++env.revision;
        ++globalCasGeneration_;
        return true;
    }

    u64 globalCasGeneration() const { return globalCasGeneration_; }
    const std::unordered_map<Guid128, AuthorEnvelope, Guid128Hash>& all() const { return envelopes_; }

private:
    std::unordered_map<Guid128, AuthorEnvelope, Guid128Hash> envelopes_;
    u64 globalCasGeneration_ = 1;
};

} // namespace frame
