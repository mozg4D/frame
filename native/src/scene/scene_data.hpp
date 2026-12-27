#pragma once

#include "core/pure_math.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace frame {

// =============================================================================
// Scene Documentation Store (FrameDocumentation contract: compact diff undo,
// 1s word-grouped typing coalescing, flush/seal barriers, 4M UTF-16 cap, HASH persistence)
// =============================================================================

class SceneDocStore {
public:
    static constexpr size_t kMaxUtf16CodeUnits = 1048576u;           // 1 Mi UTF-16 code units (index.html FrameDocumentation.limit)
    static constexpr size_t kMaxHistoryChars   = 4u * 1024u * 1024u; // 4 Mi character budget across local Undo/Redo history

    static bool isWhitespaceOnly(std::string_view s) {
        size_t i = 0u;
        while (i < s.size()) {
            const u8 b0 = static_cast<u8>(s[i]);
            if (b0 < 0x80u) {
                if (b0 != ' ' && b0 != '\t' && b0 != '\r' && b0 != '\n' && b0 != '\f' && b0 != '\v') return false;
                ++i;
            } else if ((b0 & 0xE0u) == 0xC0u && i + 1u < s.size()) {
                const u32 cp = ((b0 & 0x1Fu) << 6u) | (static_cast<u8>(s[i + 1u]) & 0x3Fu);
                if (cp != 0x00A0u) return false;
                i += 2u;
            } else if ((b0 & 0xF0u) == 0xE0u && i + 2u < s.size()) {
                const u32 cp = ((b0 & 0x0Fu) << 12u) |
                               ((static_cast<u8>(s[i + 1u]) & 0x3Fu) << 6u) |
                               (static_cast<u8>(s[i + 2u]) & 0x3Fu);
                const bool isWs = (cp == 0x1680u) || (cp >= 0x2000u && cp <= 0x200Au) ||
                                  (cp == 0x2028u) || (cp == 0x2029u) || (cp == 0x202Fu) ||
                                  (cp == 0x205Fu) || (cp == 0x3000u) || (cp == 0xFEFFu);
                if (!isWs) return false;
                i += 3u;
            } else {
                return false;
            }
        }
        return true;
    }

    static std::string normalizeForPersistence(std::string_view s) {
        if (isWhitespaceOnly(s)) return {};
        return std::string(s);
    }

    void reset() {
        const bool hadState = (revision_ > 0u || !text_.empty() || !undoStack_.empty() || !redoStack_.empty());
        text_.clear();
        undoStack_.clear();
        redoStack_.clear();
        lastEditSec_  = -1e30;
        groupSealed_  = true;
        ++epoch_;
        if (hadState) {
            revision_ = std::max(revision_ + 1u, (epoch_ > 1u ? (epoch_ - 1u) * 1000000u : 1u));
        }
    }

    void loadFromHash(std::string text) {
        if (isWhitespaceOnly(text)) text.clear();
        clampToUtf16Cap(text);
        const bool hadState = (revision_ > 0u || !text_.empty() || !text.empty() || !undoStack_.empty() || !redoStack_.empty());
        text_ = std::move(text);
        undoStack_.clear();
        redoStack_.clear();
        lastEditSec_  = -1e30;
        groupSealed_  = true;
        ++epoch_;
        if (hadState) {
            revision_ = std::max(revision_ + 1u, (epoch_ > 1u ? (epoch_ - 1u) * 1000000u : 1u));
        }
    }

    // Remap "Object: <32-hex-guid>" lines and append imported documentation during HASH Merge.
    bool mergeDocumentation(std::string_view incoming,
                            const std::unordered_map<std::string, std::string>& hexGuidRemap) {
        if (isWhitespaceOnly(incoming)) return false;
        std::string remapped;
        remapped.reserve(incoming.size());
        size_t pos = 0;
        while (pos < incoming.size()) {
            size_t nl = incoming.find('\n', pos);
            const bool hasNl = (nl != std::string_view::npos);
            std::string_view line = hasNl ? incoming.substr(pos, nl - pos) : incoming.substr(pos);
            std::string_view trimmed = line;
            size_t lead = 0;
            while (lead < trimmed.size() && (trimmed[lead] == ' ' || trimmed[lead] == '\t')) ++lead;
            std::string_view rest = trimmed.substr(lead);
            auto isObjectPrefix = [](std::string_view sv) -> bool {
                if (sv.size() < 7u || sv[6] != ':') return false;
                static constexpr char kObj[6] = {'o', 'b', 'j', 'e', 'c', 't'};
                for (size_t k = 0; k < 6u; ++k) {
                    char c = sv[k];
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                    if (c != kObj[k]) return false;
                }
                return true;
            };
            if (isObjectPrefix(rest)) {
                size_t p = 7u;
                while (p < rest.size() && (rest[p] == ' ' || rest[p] == '\t')) ++p;
                size_t hEnd = p;
                while (hEnd < rest.size() &&
                       ((rest[hEnd] >= '0' && rest[hEnd] <= '9') ||
                        (rest[hEnd] >= 'a' && rest[hEnd] <= 'f') ||
                        (rest[hEnd] >= 'A' && rest[hEnd] <= 'F'))) ++hEnd;
                if (hEnd - p == 32u) {
                    std::string lowerHex(rest.substr(p, 32u));
                    for (char& c : lowerHex) if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
                    auto it = hexGuidRemap.find(lowerHex);
                    if (it != hexGuidRemap.end()) {
                        remapped.append(line.substr(0, lead + p));
                        remapped.append(it->second);
                        remapped.append(rest.substr(hEnd));
                        if (hasNl) remapped.push_back('\n');
                        pos = hasNl ? nl + 1u : incoming.size();
                        continue;
                    }
                }
            }
            remapped.append(line);
            if (hasNl) remapped.push_back('\n');
            pos = hasNl ? nl + 1u : incoming.size();
        }
        std::string combined;
        if (isWhitespaceOnly(text_)) {
            combined = std::move(remapped);
        } else {
            combined = text_;
            combined += "\n\n--- Imported scene documentation ---\n";
            combined += remapped;
        }
        if (utf16CodeUnitCount(combined) > kMaxUtf16CodeUnits) return false;
        sealUndoBarrier();
        return setText(std::move(combined), true, -1.0);
    }

    // Explicit flush/seal barrier so subsequent typing starts a fresh Undo group (e.g. on blur/paste/save)
    void flushUndoGroup() { groupSealed_ = true; }
    void sealUndoBarrier() { groupSealed_ = true; }

    bool setText(std::string newText, bool recordUndo = true, f64 nowSec = -1.0) {
        clampToUtf16Cap(newText);
        if (newText == text_) return false;
        if (recordUndo) {
            DocPatch patch = computeDiff(text_, newText);
            const bool isWordBoundary = (patch.inserted.find(' ') != std::string::npos ||
                                         patch.inserted.find('\n') != std::string::npos ||
                                         patch.removed.find(' ') != std::string::npos ||
                                         patch.removed.find('\n') != std::string::npos);
            const bool withinTime = (nowSec >= 0.0 && lastEditSec_ >= 0.0 && (nowSec - lastEditSec_) <= 1.0);
            bool coalesced = false;
            if (!groupSealed_ && !undoStack_.empty() && withinTime && !isWordBoundary) {
                DocPatch& prev = undoStack_.back();
                // Coalesce contiguous single-word append typing (prev inserted right before patch.offset)
                if (patch.removed.empty() && prev.removed.empty() &&
                    patch.offset == prev.offset + prev.inserted.size() &&
                    patch.inserted.size() <= 4u) {
                    prev.inserted += patch.inserted;
                    coalesced = true;
                }
                // Coalesce contiguous backspace deletion
                else if (patch.inserted.empty() && prev.inserted.empty() &&
                         patch.offset + patch.removed.size() == prev.offset &&
                         patch.removed.size() <= 4u) {
                    prev.removed.insert(0, patch.removed);
                    prev.offset = patch.offset;
                    coalesced = true;
                }
                // Coalesce contiguous forward-delete (VK_DELETE)
                else if (patch.inserted.empty() && prev.inserted.empty() &&
                         patch.offset == prev.offset &&
                         patch.removed.size() <= 4u) {
                    prev.removed += patch.removed;
                    coalesced = true;
                }
            }
            if (!coalesced) {
                if (undoStack_.size() >= kMaxUndoSteps) undoStack_.erase(undoStack_.begin());
                undoStack_.push_back(std::move(patch));
            }
            redoStack_.clear();
            enforceHistoryCharBudget();
            groupSealed_ = isWordBoundary;
            if (nowSec >= 0.0) lastEditSec_ = nowSec;
        }
        text_ = std::move(newText);
        ++revision_;
        return true;
    }

    bool undo() {
        if (undoStack_.empty()) return false;
        const DocPatch& top = undoStack_.back();
        if (top.offset > text_.size() || top.inserted.size() > text_.size() - top.offset ||
            text_.compare(top.offset, top.inserted.size(), top.inserted) != 0) {
            return false;
        }
        groupSealed_ = true;
        DocPatch p = std::move(undoStack_.back());
        undoStack_.pop_back();
        text_.replace(p.offset, p.inserted.size(), p.removed);
        redoStack_.push_back(std::move(p));
        enforceHistoryCharBudget();
        ++revision_;
        return true;
    }

    bool redo() {
        if (redoStack_.empty()) return false;
        const DocPatch& top = redoStack_.back();
        if (top.offset > text_.size() || top.removed.size() > text_.size() - top.offset ||
            text_.compare(top.offset, top.removed.size(), top.removed) != 0) {
            return false;
        }
        groupSealed_ = true;
        DocPatch p = std::move(redoStack_.back());
        redoStack_.pop_back();
        text_.replace(p.offset, p.removed.size(), p.inserted);
        undoStack_.push_back(std::move(p));
        enforceHistoryCharBudget();
        ++revision_;
        return true;
    }

    const std::string& text() const { return text_; }
    u64 epoch() const { return epoch_; }
    u64 revision() const { return revision_; }
    bool canUndo() const { return !undoStack_.empty(); }
    bool canRedo() const { return !redoStack_.empty(); }
    size_t undoDepth() const { return undoStack_.size(); }
    size_t redoDepth() const { return redoStack_.size(); }
    static size_t utf16CodeUnitCount(std::string_view s) {
        size_t units = 0;
        for (size_t i = 0; i < s.size();) {
            const u8 c = static_cast<u8>(s[i]);
            if (c < 0x80u) { ++units; i += 1u; }
            else if ((c & 0xE0u) == 0xC0u) { ++units; i += 2u; }
            else if ((c & 0xF0u) == 0xE0u) { ++units; i += 3u; }
            else { units += 2u; i += 4u; }
        }
        return units;
    }

private:
    struct DocPatch {
        size_t      offset = 0;
        std::string removed;
        std::string inserted;
    };

    void enforceHistoryCharBudget() {
        auto totalChars = [&]() {
            size_t n = 0;
            for (const auto& p : undoStack_) n += p.removed.size() + p.inserted.size();
            for (const auto& p : redoStack_) n += p.removed.size() + p.inserted.size();
            return n;
        };
        while (totalChars() > kMaxHistoryChars && undoStack_.size() > 1u) {
            undoStack_.erase(undoStack_.begin());
        }
        while (totalChars() > kMaxHistoryChars && redoStack_.size() > 1u) {
            redoStack_.erase(redoStack_.begin());
        }
    }

    static DocPatch computeDiff(const std::string& before, const std::string& after) {
        size_t pref = 0;
        const size_t minLen = std::min(before.size(), after.size());
        while (pref < minLen && before[pref] == after[pref]) ++pref;
        size_t bEnd = before.size(), aEnd = after.size();
        while (bEnd > pref && aEnd > pref && before[bEnd - 1] == after[aEnd - 1]) {
            --bEnd; --aEnd;
        }
        return DocPatch{pref, before.substr(pref, bEnd - pref), after.substr(pref, aEnd - pref)};
    }

    static void clampToUtf16Cap(std::string& s) {
        size_t units = 0, i = 0;
        while (i < s.size()) {
            const u8 c = static_cast<u8>(s[i]);
            size_t step = 1;
            size_t addU = 1;
            if ((c & 0x80u) == 0u)      { step = 1; addU = 1; }
            else if ((c & 0xE0u) == 0xC0u) { step = 2; addU = 1; }
            else if ((c & 0xF0u) == 0xE0u) { step = 3; addU = 1; }
            else if ((c & 0xF8u) == 0xF0u) { step = 4; addU = 2; } // UTF-16 surrogate pair
            if (i + step > s.size() || units + addU > kMaxUtf16CodeUnits) {
                s.resize(i);
                return;
            }
            i += step;
            units += addU;
        }
    }

    static constexpr size_t kMaxUndoSteps = 256;
    std::string             text_;
    std::vector<DocPatch>   undoStack_;
    std::vector<DocPatch>   redoStack_;
    f64                     lastEditSec_ = -1e30;
    bool                    groupSealed_ = true;
    u64                     epoch_       = 1;
    u64                     revision_    = 0;
};

// =============================================================================
// AuthorData Store (FrameAuthorData contract: 512 records/owner, 4096 retired tombstones, CAS revision)
// =============================================================================

struct AuthorRecord {
    std::string              id;
    std::string              kind = "opaque"; // "source" | "schema" | "binding" | "opaque" | "data"
    std::string              format;          // e.g. "frame.scene-control" or language for "source"
    std::string              payload;         // UTF-8 structured/opaque payload (inert by default!)
    u64                      revision = 0;
    std::string              name;            // Human-readable name (web FrameAuthorData r.name)
    std::vector<std::string> refsJson;        // Preserved typed refs JSON entries for web round-trip
    std::vector<u8>          rawDataValue;    // Verbatim encoded FrameValue for payload.data (structured objects/arrays/primitives)
    std::vector<u8>          rawRefsValue;    // Verbatim encoded FrameValue for refs array
    f64                      payloadVersion = 1.0;
    // The records array already carries its order on the wire. Old object
    // maps have no array positions and use the ID tie-break instead.
    static constexpr u16 kUnordered = 0xffffu;
    u16 ordinal = kUnordered;
};

struct AuthorEnvelope {
    u32                                           version  = 1;
    u32                                           replayLimit = kInvalidU32; // Active Undo branch only, never serialized.
    u64                                           revision = 0;
    std::unordered_map<std::string, AuthorRecord> records;
    std::unordered_set<std::string>               retired; // Tombstones (never reused within document!)

    u16 ordinalForWrite(const std::string& id) const {
        if (const auto it = records.find(id); it != records.end()) return it->second.ordinal;
        // Individual deletes and subset copies can leave gaps.
        u16 next = 0;
        for (const auto& [_, row] : records) {
            if (row.ordinal == AuthorRecord::kUnordered) return AuthorRecord::kUnordered;
            if (row.ordinal >= next) next = static_cast<u16>(row.ordinal + 1u);
        }
        return next;
    }

    size_t identityCount() const { return records.size() + retired.size(); }
};

class AuthorDataStore {
public:
    static constexpr size_t kMaxRecordsPerOwner = author_rules::kMaxRecordsPerOwner;
    static constexpr size_t kMaxRetiredPerOwner = author_rules::kMaxRetiredPerOwner;
    static constexpr size_t kMaxReservedOwners = 4096;
    static constexpr size_t kMaxReservedIds = 65536;

    static constexpr bool withinLedgerLimits(size_t owners, size_t ids) {
        return owners <= kMaxReservedOwners && ids <= kMaxReservedIds;
    }

    void clear() {
        envelopes_.clear();
        absent_.clear();
        reservedOwners_ = reservedIds_ = 0;
        ++globalCasGeneration_;
    }

    bool empty() const { return envelopes_.empty(); }

    size_t reservedOwners() const { return reservedOwners_; }
    size_t reservedIds() const { return reservedIds_; }
    size_t reservedIds(Guid128 owner) const {
        if (!reservedOwners_) return 0;
        if (const auto* env = find(owner)) return env->identityCount();
        auto past = absent_.find(owner);
        return past == absent_.end() ? 0 : past->second.size();
    }
    bool hasReservations(Guid128 owner) const { return reservedIds(owner) != 0; }

    void clearReplayLimits() {
        for (auto& [_, env] : envelopes_) env.replayLimit = kInvalidU32;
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

    bool replace(Guid128 ownerGuid, AuthorRecord rec, std::optional<u64> expectedRevision = std::nullopt, std::string* outError = nullptr) {
        if (!author_rules::isValidAuthorRecordId(rec.id, false)) {
            if (outError) *outError = "Invalid authorData record id";
            return false;
        }
        const auto existingIt = envelopes_.find(ownerGuid);
        const u64 curRev = (existingIt != envelopes_.end()) ? existingIt->second.revision : 0ull;
        if (expectedRevision.has_value() && curRev != *expectedRevision) {
            if (outError) *outError = "CAS revision mismatch";
            return false;
        }
        const bool added = existingIt == envelopes_.end() || !existingIt->second.records.contains(rec.id);
        if (existingIt != envelopes_.end()) {
            const AuthorEnvelope& curEnv = existingIt->second;
            if (curEnv.retired.count(rec.id)) {
                if (outError) *outError = "Record id is permanently retired in this document";
                return false;
            }
            if (added && curEnv.records.size() >= kMaxRecordsPerOwner) {
                if (outError) *outError = "Owner authorData record limit (512) reached";
                return false;
            }
        }
        const auto prior = reservedIds(ownerGuid);
        if (added && !withinLedgerLimits(reservedOwners_ + (prior == 0), reservedIds_ + 1)) {
            if (outError) *outError = "Author identity reservation document limit";
            return false;
        }
        if (auto past = absent_.find(ownerGuid); past != absent_.end()) {
            if (prior > kMaxRetiredPerOwner || past->second.contains(rec.id)) {
                if (outError) *outError = "Cannot reuse a retired author identity";
                return false;
            }
            envelopes_[ownerGuid].retired = std::move(past->second);
            absent_.erase(past);
        }
        AuthorEnvelope& env = envelopes_[ownerGuid];
        rec.ordinal = env.ordinalForWrite(rec.id);
        rec.revision = ++env.revision;
        env.records[rec.id] = std::move(rec);
        if (added) updateCounts(prior, env.identityCount());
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

    // Live envelopes own their reservations. Only absent owners need a separate
    // set. Restoring an older snapshot must retain every later, inactive ID.
    void restoreEnvelope(Guid128 ownerGuid, AuthorEnvelope env) {
        exchangeEnvelope(ownerGuid, env);
    }

    // Exchange a fully admitted replacement with the live envelope. History
    // retains the displaced value and never needs a second copy for Redo.
    bool exchangeEnvelope(Guid128 ownerGuid, AuthorEnvelope& env) {
        const size_t prior = reservedIds(ownerGuid);
        if (auto past = absent_.find(ownerGuid); past != absent_.end()) {
            for (const auto& [id, _] : env.records) past->second.erase(id);
            env.retired.merge(past->second);
            absent_.erase(past);
        }
        auto [it, inserted] = envelopes_.try_emplace(ownerGuid);
        std::swap(it->second, env);
        updateCounts(prior, it->second.identityCount());
        ++globalCasGeneration_;
        return !inserted;
    }

    bool eraseOwner(Guid128 ownerGuid) {
        auto it = envelopes_.find(ownerGuid);
        if (it == envelopes_.end()) return false;
        auto& env = it->second;
        if (env.identityCount()) {
            auto& ids = absent_[ownerGuid];
            ids = std::move(env.retired);
            ids.reserve(ids.size() + env.records.size());
            for (const auto& [id, _] : env.records) ids.insert(id);
        }
        envelopes_.erase(it);
        ++globalCasGeneration_;
        return true;
    }

    // Only for an unpublished owner during cancellation or failed import.
    void discardOwner(Guid128 ownerGuid) {
        const size_t prior = reservedIds(ownerGuid);
        if (envelopes_.erase(ownerGuid) || absent_.erase(ownerGuid)) {
            updateCounts(prior, 0);
            ++globalCasGeneration_;
        }
    }

private:
    void updateCounts(size_t prior, size_t count) {
        reservedIds_ = reservedIds_ - prior + count;
        reservedOwners_ = reservedOwners_ - (prior != 0) + (count != 0);
    }

    std::unordered_map<Guid128, AuthorEnvelope, Guid128Hash> envelopes_;
    std::unordered_map<Guid128, std::unordered_set<std::string>, Guid128Hash> absent_;
    size_t reservedOwners_ = 0, reservedIds_ = 0;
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
        order_.clear();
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
        const bool isNew = (it == map.end());
        const u64 curRev = !isNew ? it->second.revision : 0ull;
        if (expectedRevision != 0 && curRev != expectedRevision) {
            if (outError) *outError = "FrameField CAS revision mismatch";
            return false;
        }
        entry.revision = curRev + 1ull;
        const std::string fieldName = entry.name;
        map[fieldName] = std::move(entry);
        if (isNew) order_.emplace_back(owner, fieldName);
        ++globalRev_;
        return true;
    }

    bool remove(Guid128 owner, const std::string& name) {
        auto it = buckets_.find(owner);
        if (it == buckets_.end()) return false;
        if (it->second.erase(name) == 0) return false;
        std::erase_if(order_, [&](const auto& p) { return p.first == owner && p.second == name; });
        ++globalRev_;
        return true;
    }

    bool eraseOwner(Guid128 owner) {
        if (buckets_.erase(owner) == 0u) return false;
        std::erase_if(order_, [&](const auto& p) { return p.first == owner; });
        ++globalRev_;
        return true;
    }

    void restoreOwnerFields(Guid128 owner, const std::vector<FrameFieldEntry>& entries) {
        eraseOwner(owner);
        if (entries.empty()) return;
        auto& map = buckets_[owner];
        for (const auto& e : entries) {
            if (e.name.empty()) continue;
            map[e.name] = e;
            order_.emplace_back(owner, e.name);
        }
        ++globalRev_;
    }

    u64 revision() const { return globalRev_; }
    const std::unordered_map<Guid128, std::unordered_map<std::string, FrameFieldEntry>, Guid128Hash>& all() const {
        return buckets_;
    }
    const std::vector<std::pair<Guid128, std::string>>& order() const { return order_; }

private:
    std::unordered_map<Guid128, std::unordered_map<std::string, FrameFieldEntry>, Guid128Hash> buckets_;
    std::vector<std::pair<Guid128, std::string>> order_;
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
    std::string propertyPath; // e.g. "pos.y", "rot.y", "scl.x", "morph.0", "plant.growth", "extrude.depth", "camera.fov", "light.intensity", "physics.enabled", "mat.rough", "field.foo"
    std::string command;      // Optional CommandBus command name for buttons
    std::string formula;      // Optional declarative formula expression (e.g. "radius * 2 + 0.5")
};

struct SceneControlFormula {
    std::string targetEntity;
    std::string propertyPath;
    std::string expression;
};

struct SceneControlProgram {
    std::string                      id;
    std::string                      title;
    std::string                      source;
    bool                             enabled  = true;
    u64                              revision = 1;
    std::vector<SceneControlWidget>  widgets;
    std::vector<SceneControlFormula> formulas;
};

class SceneControlProgramStore {
public:
    void clear() {
        programs_.clear();
        ++revision_;
    }

    // Parses simple declarative lines when widgets/formulas are omitted:
    //   slider <id> <min> <max> <val> <target> <property> [label...]
    //   toggle <id> <0|1> <target> <property> [label...]
    //   button <id> <command> [label...]
    //   formula <target> <property> = <expr...>
    //   set <target>.<property> = <expr...>
    static void parseDeclarativeSource(const std::string& source,
                                       std::vector<SceneControlWidget>& outWidgets,
                                       std::vector<SceneControlFormula>& outFormulas) {
        outWidgets.clear();
        outFormulas.clear();
        size_t pos = 0;
        while (pos < source.size()) {
            size_t end = source.find('\n', pos);
            if (end == std::string::npos) end = source.size();
            std::string line = source.substr(pos, end - pos);
            pos = end + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            // Strip # comments
            if (const size_t hashPos = line.find('#'); hashPos != std::string::npos) {
                line.resize(hashPos);
            }
            // Check formula / set lines before tokenizing RHS
            size_t lead = 0;
            while (lead < line.size() && (line[lead] == ' ' || line[lead] == '\t')) ++lead;
            if (lead >= line.size()) continue;
            const std::string trimmed = line.substr(lead);
            if (trimmed.starts_with("formula ") || trimmed.starts_with("set ")) {
                const size_t eq = trimmed.find('=');
                if (eq != std::string::npos && eq + 1 < trimmed.size()) {
                    const std::string lhs = trimmed.substr(0, eq);
                    std::string rhs = trimmed.substr(eq + 1);
                    size_t r0 = 0;
                    while (r0 < rhs.size() && (rhs[r0] == ' ' || rhs[r0] == '\t')) ++r0;
                    rhs = rhs.substr(r0);
                    std::vector<std::string> ltok;
                    size_t li = 0;
                    while (li < lhs.size()) {
                        while (li < lhs.size() && (lhs[li] == ' ' || lhs[li] == '\t')) ++li;
                        if (li >= lhs.size()) break;
                        size_t lj = li;
                        while (lj < lhs.size() && lhs[lj] != ' ' && lhs[lj] != '\t') ++lj;
                        ltok.push_back(lhs.substr(li, lj - li));
                        li = lj;
                    }
                    SceneControlFormula fm{};
                    fm.expression = rhs;
                    if (ltok.size() >= 3) {
                        fm.targetEntity = (ltok[1] == "*") ? std::string{} : ltok[1];
                        fm.propertyPath = ltok[2];
                        outFormulas.push_back(std::move(fm));
                    } else if (ltok.size() == 2) {
                        const size_t dot = ltok[1].find('.');
                        if (dot != std::string::npos) {
                            fm.targetEntity = (ltok[1].substr(0, dot) == "*") ? std::string{} : ltok[1].substr(0, dot);
                            fm.propertyPath = ltok[1].substr(dot + 1);
                            outFormulas.push_back(std::move(fm));
                        }
                    }
                }
                continue;
            }
            // Tokenize whitespace
            std::vector<std::string> tok;
            size_t i = 0;
            while (i < trimmed.size()) {
                while (i < trimmed.size() && (trimmed[i] == ' ' || trimmed[i] == '\t')) ++i;
                if (i >= trimmed.size()) break;
                size_t j = i;
                while (j < trimmed.size() && trimmed[j] != ' ' && trimmed[j] != '\t') ++j;
                tok.push_back(trimmed.substr(i, j - i));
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
                outWidgets.push_back(std::move(w));
            } else if (tok[0] == "toggle" && tok.size() >= 5) {
                SceneControlWidget w{};
                w.kind         = "toggle";
                w.id           = tok[1];
                w.boolVal      = (tok[2] == "1" || tok[2] == "true" || tok[2] == "on");
                w.targetEntity = (tok[3] == "*") ? std::string{} : tok[3];
                w.propertyPath = tok[4];
                w.label        = tok.size() >= 6 ? tok[5] : tok[1];
                for (size_t k = 6; k < tok.size(); ++k) w.label += " " + tok[k];
                outWidgets.push_back(std::move(w));
            } else if (tok[0] == "button" && tok.size() >= 3) {
                SceneControlWidget w{};
                w.kind    = "button";
                w.id      = tok[1];
                w.command = tok[2];
                w.label   = tok.size() >= 4 ? tok[3] : tok[1];
                for (size_t k = 4; k < tok.size(); ++k) w.label += " " + tok[k];
                outWidgets.push_back(std::move(w));
            }
        }
    }

    static std::vector<SceneControlWidget> parseDeclarativeSource(const std::string& source) {
        std::vector<SceneControlWidget> w;
        std::vector<SceneControlFormula> f;
        parseDeclarativeSource(source, w, f);
        return w;
    }

    bool set(SceneControlProgram prog) {
        if (prog.id.empty() || prog.id.size() > 128) return false;
        if (prog.title.empty()) prog.title = prog.id;
        if ((prog.widgets.empty() || prog.formulas.empty()) && !prog.source.empty()) {
            std::vector<SceneControlWidget> parsedW;
            std::vector<SceneControlFormula> parsedF;
            parseDeclarativeSource(prog.source, parsedW, parsedF);
            if (prog.widgets.empty())  prog.widgets  = std::move(parsedW);
            if (prog.formulas.empty()) prog.formulas = std::move(parsedF);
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
