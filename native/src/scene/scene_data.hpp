#pragma once

#include "core/types.hpp"

#include <cstdlib>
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

// =============================================================================
// FrameFields CAS Store (content-addressed typed scene/entity fields, HASH persisted!)
// =============================================================================

struct FrameFieldEntry {
    std::string name;
    std::string kind = "string"; // "number" | "string" | "bool" | "json"
    f64         numVal  = 0.0;
    bool        boolVal = false;
    std::string strVal;
    u64         revision = 1;
};

class FrameFieldsStore {
public:
    void clear() {
        buckets_.clear();
        ++globalRev_;
    }

    std::vector<FrameFieldEntry> list(Guid128 owner = {}) const {
        std::vector<FrameFieldEntry> out;
        auto it = buckets_.find(owner);
        if (it == buckets_.end()) return out;
        out.reserve(it->second.size());
        for (const auto& [k, v] : it->second) out.push_back(v);
        return out;
    }

    const FrameFieldEntry* read(Guid128 owner, const std::string& name) const {
        auto it = buckets_.find(owner);
        if (it == buckets_.end()) return nullptr;
        auto fit = it->second.find(name);
        return (fit != it->second.end()) ? &fit->second : nullptr;
    }

    bool write(Guid128 owner, FrameFieldEntry entry, u64 expectedRevision = 0, std::string* outError = nullptr) {
        if (entry.name.empty() || entry.name.size() > 128) {
            if (outError) *outError = "Invalid FrameField name";
            return false;
        }
        auto& map = buckets_[owner];
        auto it = map.find(entry.name);
        const u64 curRev = (it != map.end()) ? it->second.revision : 0ull;
        if (expectedRevision != 0 && curRev != expectedRevision) {
            if (outError) *outError = "FrameField CAS revision mismatch";
            return false;
        }
        entry.revision = curRev + 1ull;
        map[entry.name] = std::move(entry);
        ++globalRev_;
        return true;
    }

    bool remove(Guid128 owner, const std::string& name) {
        auto it = buckets_.find(owner);
        if (it == buckets_.end()) return false;
        if (it->second.erase(name) == 0) return false;
        ++globalRev_;
        return true;
    }

    u64 revision() const { return globalRev_; }
    const std::unordered_map<Guid128, std::unordered_map<std::string, FrameFieldEntry>, Guid128Hash>& all() const {
        return buckets_;
    }

private:
    std::unordered_map<Guid128, std::unordered_map<std::string, FrameFieldEntry>, Guid128Hash> buckets_;
    u64 globalRev_ = 1;
};

// =============================================================================
// Declarative Scene Control Program Runtime (`frame.scene-control`, 100% WASM-clean!)
// =============================================================================

struct SceneControlWidget {
    std::string id;
    std::string label;
    std::string kind = "slider"; // "slider" | "toggle" | "button"
    f64         minVal  = 0.0;
    f64         maxVal  = 100.0;
    f64         step    = 1.0;
    f64         value   = 0.0;
    bool        boolVal = false;
    std::string targetEntity; // Entity name or GUID hex (empty = selected entity)
    std::string propertyPath; // e.g. "pos.y", "rot.y", "scl.x", "morph.0", "plant.growth", "extrude.depth", "camera.fov", "light.intensity", "physics.enabled"
    std::string command;      // Optional CommandBus command name for buttons
};

struct SceneControlProgram {
    std::string                     id;
    std::string                     title;
    std::string                     source;
    bool                            enabled  = true;
    u64                             revision = 1;
    std::vector<SceneControlWidget> widgets;
};

class SceneControlProgramStore {
public:
    void clear() {
        programs_.clear();
        ++revision_;
    }

    // Parses simple declarative lines when widgets are omitted:
    //   slider <id> <min> <max> <val> <target> <property> [label...]
    //   toggle <id> <0|1> <target> <property> [label...]
    //   button <id> <command> [label...]
    static std::vector<SceneControlWidget> parseDeclarativeSource(const std::string& source) {
        std::vector<SceneControlWidget> out;
        size_t pos = 0;
        while (pos < source.size()) {
            size_t end = source.find('\n', pos);
            if (end == std::string::npos) end = source.size();
            std::string line = source.substr(pos, end - pos);
            pos = end + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            // Tokenize whitespace
            std::vector<std::string> tok;
            size_t i = 0;
            while (i < line.size()) {
                while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
                if (i >= line.size() || line[i] == '#') break;
                size_t j = i;
                while (j < line.size() && line[j] != ' ' && line[j] != '\t') ++j;
                tok.push_back(line.substr(i, j - i));
                i = j;
            }
            if (tok.empty()) continue;
            if (tok[0] == "slider" && tok.size() >= 7) {
                SceneControlWidget w{};
                w.kind         = "slider";
                w.id           = tok[1];
                w.minVal       = std::atof(tok[2].c_str());
                w.maxVal       = std::atof(tok[3].c_str());
                w.value        = std::atof(tok[4].c_str());
                w.targetEntity = (tok[5] == "*") ? std::string{} : tok[5];
                w.propertyPath = tok[6];
                w.label        = tok.size() >= 8 ? tok[7] : tok[1];
                for (size_t k = 8; k < tok.size(); ++k) w.label += " " + tok[k];
                out.push_back(std::move(w));
            } else if (tok[0] == "toggle" && tok.size() >= 5) {
                SceneControlWidget w{};
                w.kind         = "toggle";
                w.id           = tok[1];
                w.boolVal      = (tok[2] == "1" || tok[2] == "true" || tok[2] == "on");
                w.targetEntity = (tok[3] == "*") ? std::string{} : tok[3];
                w.propertyPath = tok[4];
                w.label        = tok.size() >= 6 ? tok[5] : tok[1];
                for (size_t k = 6; k < tok.size(); ++k) w.label += " " + tok[k];
                out.push_back(std::move(w));
            } else if (tok[0] == "button" && tok.size() >= 3) {
                SceneControlWidget w{};
                w.kind    = "button";
                w.id      = tok[1];
                w.command = tok[2];
                w.label   = tok.size() >= 4 ? tok[3] : tok[1];
                for (size_t k = 4; k < tok.size(); ++k) w.label += " " + tok[k];
                out.push_back(std::move(w));
            }
        }
        return out;
    }

    bool set(SceneControlProgram prog) {
        if (prog.id.empty() || prog.id.size() > 128) return false;
        if (prog.title.empty()) prog.title = prog.id;
        if (prog.widgets.empty() && !prog.source.empty()) {
            prog.widgets = parseDeclarativeSource(prog.source);
        }
        for (auto& p : programs_) {
            if (p.id == prog.id) {
                prog.revision = p.revision + 1;
                p = std::move(prog);
                ++revision_;
                return true;
            }
        }
        prog.revision = 1;
        programs_.push_back(std::move(prog));
        ++revision_;
        return true;
    }

    SceneControlProgram* get(const std::string& id) {
        for (auto& p : programs_) if (p.id == id) return &p;
        return nullptr;
    }
    const SceneControlProgram* get(const std::string& id) const {
        for (const auto& p : programs_) if (p.id == id) return &p;
        return nullptr;
    }

    bool remove(const std::string& id) {
        for (auto it = programs_.begin(); it != programs_.end(); ++it) {
            if (it->id == id) {
                programs_.erase(it);
                ++revision_;
                return true;
            }
        }
        return false;
    }

    const std::vector<SceneControlProgram>& all() const { return programs_; }
    std::vector<SceneControlProgram>&       allMut() { ++revision_; return programs_; }
    u64                                     revision() const { return revision_; }

private:
    std::vector<SceneControlProgram> programs_;
    u64                              revision_ = 1;
};

// Lossless preservation of unknown HASH v1 records across Load -> Save round-trip!
struct UnknownHashRecord {
    Guid128         id{};
    u16             type     = 0;
    u16             encoding = 0;
    std::vector<u8> rawPayload; // Exact stored bytes as read from file (preserved verbatim!)
};

} // namespace frame
