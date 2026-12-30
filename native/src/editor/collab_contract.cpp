#include "editor/collab_contract.hpp"

#include "core/text_encoding.hpp"
#include "editor/material_edit.hpp"
#include "scene/documentation.hpp"

#include <algorithm>
#include <unordered_set>

namespace frame::editor::collab {
namespace {

constexpr std::array<std::string_view, 11> kAppDescribeNotes{
    "Object hash is stable across HASH save/open; UI id is session-local.",
    "collab.join/claim/events/run coordinate chats with advisory notes, attributed requests and retry receipts; no object locks. Use explicit transform ids or api.batch for selection-dependent commands.",
    "Calls are serialized; ordinary commands settle GPU/editor work, while authorData and fields data-only reads observe current metadata without settlement.",
    "Use the same Undo/Redo as the UI. No arbitrary JavaScript tool.",
    "The diagnostics.mesh geometry digest uses an explicit GPU readback. Specify vertex and face IDs in mesh.inspect to read a subset.",
    "The Plugins tab discovers static manifests; JavaScript loads only for plugins used by the scene.",
    "glTF/GLB 2.0 uses native UV corners and per-primitive material masks; skinning/compressed extensions require baked or decompressed input.",
    "Boolean preserves inherited nonmanifold defects and reports orientation warnings; new seam gaps still reject.",
    "VTK uses legacy POLYDATA surfaces. 3MF supports ZIP/ZIP64, core assemblies, production part references, base materials and uniform colors; texture/gradient properties require baking.",
    "DXF reads ASCII/binary modelspace curves and polygon surfaces, expands blocks and converts physical units/OCS; diagnostics.import lists omitted entities and approximations. Text, ACIS solids and proprietary proxy geometry require outlining or tessellation.",
    "SVG imports native editable XZ contours in Top orientation in millimeters; text, raster images and clipping/filter effects require outlined or baked vectors.",
};

struct OwnerHierarchy {
    std::unordered_map<std::string_view, std::string_view> parentByHash;

    explicit OwnerHierarchy(std::span<const OwnerRow> owners) {
        parentByHash.reserve(owners.size() * 2u + 1u);
        for (const auto& o : owners) {
            if (!o.hash.empty()) {
                parentByHash.emplace(o.hash, o.parentHash);
            }
        }
    }

    bool exists(std::string_view hash) const noexcept {
        return hash == "scene" || parentByHash.contains(hash);
    }

    bool covers(const ClaimRecord& claim, std::string_view hash) const {
        for (const auto& r : claim.roots) {
            if (r == "scene" || r == hash) return true;
        }
        if (!claim.descendants || hash == "scene") return false;
        auto it = parentByHash.find(hash);
        if (it == parentByHash.end()) return false;
        std::unordered_set<std::string_view> seen;
        seen.insert(hash);
        std::string_view cur = it->second;
        size_t steps = parentByHash.size();
        while (!cur.empty() && steps-- > 0u) {
            for (const auto& r : claim.roots) {
                if (r == cur) return true;
            }
            if (!seen.insert(cur).second) break;
            auto pit = parentByHash.find(cur);
            if (pit == parentByHash.end()) break;
            cur = pit->second;
        }
        return false;
    }

    bool intersects(const ClaimRecord& a, const ClaimRecord& b) const {
        for (const auto& id : a.roots) if (covers(b, id)) return true;
        for (const auto& id : b.roots) if (covers(a, id)) return true;
        return false;
    }

    ClaimView buildView(const ClaimRecord& c) const {
        ClaimView v{c, {}};
        for (const auto& r : c.roots) {
            if (r != "scene" && !parentByHash.contains(r)) {
                v.missing.push_back(r);
            }
        }
        return v;
    }
};

} // namespace

AppDescribeMeta appDescribeMeta() noexcept {
    return {
        "1.3.0",
        "millimetres; rotation degrees; screen CSS pixels",
        kAppDescribeNotes,
    };
}

bool isWellFormedUtf8(std::string_view text) noexcept {
    const size_t n = text.size();
    for (size_t i = 0u; i < n;) {
        const u8 b0 = static_cast<u8>(text[i]);
        if (b0 < 0x80u) { ++i; continue; }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1u >= n || (static_cast<u8>(text[i + 1u]) & 0xC0u) != 0x80u) return false;
            i += 2u;
        } else if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 2u >= n) return false;
            const u8 b1 = static_cast<u8>(text[i + 1u]);
            const u8 b2 = static_cast<u8>(text[i + 2u]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u && b1 < 0xA0u) return false;
            if (b0 == 0xEDu && b1 >= 0xA0u) return false; // UTF-16 surrogates U+D800..U+DFFF
            i += 3u;
        } else if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 3u >= n) return false;
            const u8 b1 = static_cast<u8>(text[i + 1u]);
            const u8 b2 = static_cast<u8>(text[i + 2u]);
            const u8 b3 = static_cast<u8>(text[i + 3u]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xF0u && b1 < 0x90u) return false;
            if (b0 == 0xF4u && b1 > 0x8Fu) return false;
            i += 4u;
        } else {
            return false;
        }
    }
    return true;
}

bool isValidText(std::string_view value, bool allowBlank) noexcept {
    return isWellFormedUtf8(value) &&
           (allowBlank || !frame::doc::isWhitespaceOnlyUtf8(value));
}

static size_t utf16CodeUnits(std::string_view s) noexcept {
    size_t units = 0u;
    for (size_t i = 0u; i < s.size();) {
        const u8 b = static_cast<u8>(s[i]);
        if (b < 0x80u) { ++units; ++i; }
        else if ((b & 0xE0u) == 0xC0u) { ++units; i += 2u; }
        else if ((b & 0xF0u) == 0xE0u) { ++units; i += 3u; }
        else { units += 2u; i += 4u; }
    }
    return units;
}

size_t CollabStore::computeEventBytes(const EventRecord& ev) noexcept {
    // Match frameRetainedBytes UTF-16 string weight (24 + 2 * utf16Units) + record overhead.
    size_t n = 192u;
    const auto addStr = [&](std::string_view s) noexcept {
        if (!s.empty()) n += 24u + 2u * utf16CodeUnits(s);
    };
    const auto addVec = [&](const std::vector<std::string>& items) noexcept {
        n += 64u + 8u * items.size();
        for (const auto& s : items) addStr(s);
    };
    addStr(ev.sessionId);
    addStr(ev.toSessionId);
    addStr(ev.type);
    addStr(ev.documentId);
    std::visit([&](const auto& d) {
        if constexpr (requires { d.name; })    addStr(d.name);
        if constexpr (requires { d.id; })      addStr(d.id);
        if constexpr (requires { d.task; })    addStr(d.task);
        if constexpr (requires { d.text; })    addStr(d.text);
        if constexpr (requires { d.reason; })  addStr(d.reason);
        if constexpr (requires { d.epoch; })   addStr(d.epoch);
        if constexpr (requires { d.roots; })   addVec(d.roots);
        if constexpr (requires { d.claims; })  addVec(d.claims);
        if constexpr (requires { d.targets; }) { addStr(d.request); addStr(d.code); addVec(d.targets); }
        if constexpr (requires { d.error; }) {
            if (d.error) { n += 64u; addStr(d.error->code); addStr(d.error->message); }
        }
    }, ev.detail);
    return n;
}

void CollabStore::reset(std::string streamId, DocumentStamp initialDoc) {
    streamId_ = std::move(streamId);
    doc_      = std::move(initialDoc);
    cursor_   = 0u;
    sessions_.clear();
    sessionOrder_.clear();
    claims_.clear();
    claimOrder_.clear();
    events_.clear();
    eventBytes_ = 0u;
    resultQueue_.clear();
    resultBytes_ = 0u;
}

void CollabStore::emit(std::string type, std::string sessionId, std::string toSessionId,
                       i64 nowMs, EventRecord::Detail detail) {
    EventRecord ev{};
    ev.cursor      = ++cursor_;
    ev.timeMs      = nowMs;
    ev.type        = std::move(type);
    ev.documentId  = doc_.id;
    ev.sessionId   = std::move(sessionId);
    ev.toSessionId = std::move(toSessionId);
    ev.detail      = std::move(detail);
    ev.retainedBytes = computeEventBytes(ev);
    eventBytes_ += ev.retainedBytes;
    events_.push_back(std::move(ev));
    while (events_.size() > 1u && eventBytes_ > kHistoryBytes) {
        eventBytes_ -= events_.front().retainedBytes;
        events_.pop_front();
    }
}

void CollabStore::dropSession(const std::string& sid, std::string_view reason, i64 nowMs,
                              std::vector<RetainedKey>* outEvicted) {
    for (auto it = resultQueue_.begin(); it != resultQueue_.end();) {
        if (it->sessionId == sid) {
            resultBytes_ -= std::min(resultBytes_, it->bytes);
            if (outEvicted) outEvicted->push_back({it->sessionId, it->requestId});
            it = resultQueue_.erase(it);
        } else {
            ++it;
        }
    }
    sessions_.erase(sid);
    sessionOrder_.erase(std::remove(sessionOrder_.begin(), sessionOrder_.end(), sid), sessionOrder_.end());
    for (auto it = claimOrder_.begin(); it != claimOrder_.end();) {
        auto cit = claims_.find(*it);
        if (cit == claims_.end() || cit->second.sessionId == sid) {
            if (cit != claims_.end()) claims_.erase(cit);
            it = claimOrder_.erase(it);
        } else {
            ++it;
        }
    }
    emit("participant.left", sid, "", nowMs, EventRecord::Departure{std::string(reason)});
}

void CollabStore::sync(const DocumentStamp& nextDoc, i64 nowMs,
                       std::vector<RetainedKey>* outEvicted) {
    if (nextDoc.id != doc_.id) {
        const size_t released = claims_.size();
        claims_.clear();
        claimOrder_.clear();
        doc_ = nextDoc;
        emit("document.changed", "", "", nowMs, EventRecord::Replaced{released});
    } else if (nextDoc.epoch != doc_.epoch || nextDoc.revision != doc_.revision) {
        doc_ = nextDoc;
        emit("scene.observed", "", "", nowMs, EventRecord::Observed{doc_.epoch, doc_.revision});
    } else {
        doc_ = nextDoc;
    }

    std::vector<std::string> expired;
    for (const auto& sid : sessionOrder_) {
        auto it = sessions_.find(sid);
        if (it != sessions_.end() && it->second.pending == 0u && it->second.expiresAtMs <= nowMs) {
            expired.push_back(sid);
        }
    }
    for (const auto& sid : expired) {
        dropSession(sid, "expired", nowMs, outEvicted);
    }
}

Status CollabStore::join(const DocumentStamp& curDoc,
                         std::string sessionId,
                         std::string_view name,
                         std::string_view task,
                         i64 ttlSeconds,
                         i64 nowMs,
                         SessionRecord& outParticipant,
                         std::string& outError,
                         std::vector<RetainedKey>* outEvicted) {
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    if (!isValidText(name, false)) {
        outError = "Expected a nonblank Unicode name";
        return Status::InvalidArgument;
    }
    if (!isValidText(task, true)) {
        outError = "Invalid task";
        return Status::InvalidArgument;
    }
    if (ttlSeconds < 1) {
        outError = "Expected positive ttlSeconds";
        return Status::InvalidArgument;
    }
    if (sessionId.empty()) {
        outError = "Missing session id";
        return Status::InvalidArgument;
    }
    SessionRecord s{};
    s.id         = std::move(sessionId);
    s.name       = std::string(name);
    s.task       = std::string(task);
    s.ttlSeconds = ttlSeconds;
    s.renew(nowMs);
    const std::string sid = s.id;
    sessions_[sid] = s;
    sessionOrder_.push_back(sid);
    emit("participant.joined", sid, "", nowMs, EventRecord::Participant{s.name, s.task});
    outParticipant = s;
    return Status::Ok;
}

Status CollabStore::update(const DocumentStamp& curDoc,
                           std::string_view sessionId,
                           std::optional<std::string_view> name,
                           std::optional<std::string_view> task,
                           std::optional<i64> ttlSeconds,
                           i64 nowMs,
                           SessionRecord& outParticipant,
                           std::string& outError,
                           std::vector<RetainedKey>* outEvicted) {
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    auto it = sessions_.find(std::string(sessionId));
    if (it == sessions_.end()) {
        outError = "Join collaboration again; this participant has left or expired";
        return Status::SessionExpired;
    }
    // Validate ALL fields before mutating participant presence.
    if (name && !isValidText(*name, false)) {
        outError = "Invalid name";
        return Status::InvalidArgument;
    }
    if (task && !isValidText(*task, true)) {
        outError = "Invalid task";
        return Status::InvalidArgument;
    }
    if (ttlSeconds && *ttlSeconds < 1) {
        outError = "Expected positive ttlSeconds";
        return Status::InvalidArgument;
    }
    auto& s = it->second;
    if (name) s.name = std::string(*name);
    if (task) s.task = std::string(*task);
    if (ttlSeconds) s.ttlSeconds = *ttlSeconds;
    s.renew(nowMs);
    emit("participant.updated", s.id, "", nowMs, EventRecord::Participant{s.name, s.task});
    outParticipant = s;
    return Status::Ok;
}

bool CollabStore::leave(const DocumentStamp& curDoc,
                        std::string_view sessionId,
                        i64 nowMs,
                        std::vector<RetainedKey>* outEvicted) {
    sync(curDoc, nowMs, outEvicted);
    const std::string sid(sessionId);
    const bool existed = sessions_.contains(sid);
    if (existed) {
        dropSession(sid, "released", nowMs, outEvicted);
    }
    return existed;
}

ParticipantsPage CollabStore::participants(const DocumentStamp& curDoc,
                                           i64 offset,
                                           i64 limit,
                                           i64 nowMs,
                                           std::vector<RetainedKey>* outEvicted) {
    sync(curDoc, nowMs, outEvicted);
    ParticipantsPage out{};
    const size_t total = sessionOrder_.size();
    const size_t start = std::min(total, static_cast<size_t>(std::max<i64>(0, offset)));
    const size_t lim   = static_cast<size_t>(std::max<i64>(1, limit));
    const size_t end   = start + std::min(lim, total - start);
    out.total = total;
    out.items.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        out.items.push_back(sessions_.at(sessionOrder_[i]));
    }
    if (end < total) out.nextOffset = end;
    return out;
}

Status CollabStore::listClaims(const DocumentStamp& curDoc,
                               std::string_view filterSession,
                               bool hasIds,
                               std::span<const std::string> ids,
                               bool descendants,
                               std::span<const OwnerRow> owners,
                               i64 offset,
                               i64 limit,
                               i64 nowMs,
                               ClaimsPage& outPage,
                               std::string& outError,
                               std::vector<RetainedKey>* outEvicted) {
    outPage = ClaimsPage{};
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    const OwnerHierarchy h(owners);

    ClaimRecord scope{};
    scope.descendants = descendants;
    if (hasIds) {
        if (ids.empty()) {
            outError = "Provide one or more native hashes or scene";
            return Status::InvalidArgument;
        }
        for (const auto& id : ids) {
            if (!h.exists(id)) {
                outError = "Claim filter object not found: " + id;
                return Status::NotFound;
            }
        }
        scope.roots.assign(ids.begin(), ids.end());
    } else {
        scope.roots.push_back("scene");
    }

    std::vector<const ClaimRecord*> matched;
    for (const auto& cid : claimOrder_) {
        auto it = claims_.find(cid);
        if (it == claims_.end()) continue;
        if (!filterSession.empty() && it->second.sessionId != filterSession) continue;
        if (h.intersects(it->second, scope)) matched.push_back(&it->second);
    }

    const size_t total = matched.size();
    const size_t start = std::min(total, static_cast<size_t>(std::max<i64>(0, offset)));
    const size_t lim   = static_cast<size_t>(std::max<i64>(1, limit));
    const size_t end   = start + std::min(lim, total - start);
    outPage.total = total;
    outPage.items.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        outPage.items.push_back(h.buildView(*matched[i]));
    }
    if (end < total) outPage.nextOffset = end;
    return Status::Ok;
}

Status CollabStore::claim(const DocumentStamp& curDoc,
                          std::string_view sessionId,
                          std::string claimId,
                          std::span<const std::string> ids,
                          std::optional<std::string_view> task,
                          bool descendants,
                          std::span<const OwnerRow> owners,
                          i64 nowMs,
                          ClaimResult& outResult,
                          std::string& outError,
                          std::vector<RetainedKey>* outEvicted) {
    outResult = ClaimResult{};
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    auto sit = sessions_.find(std::string(sessionId));
    if (sit == sessions_.end()) {
        outError = "Join collaboration again; this participant has left or expired";
        return Status::SessionExpired;
    }
    sit->second.renew(nowMs);

    if (task && !isValidText(*task, true)) {
        outError = "Invalid task";
        return Status::InvalidArgument;
    }
    // Check non-empty and distinct IDs BEFORE owner existence (INVALID_ARGUMENT before NOT_FOUND).
    if (ids.empty()) {
        outError = "Provide distinct native hashes or scene";
        return Status::InvalidArgument;
    }
    std::unordered_set<std::string_view> seen;
    seen.reserve(ids.size() * 2u + 1u);
    for (const auto& id : ids) {
        if (!seen.insert(id).second) {
            outError = "Duplicate claim id";
            return Status::InvalidArgument;
        }
    }
    const OwnerHierarchy h(owners);
    for (const auto& id : ids) {
        if (!h.exists(id)) {
            outError = "Claim object not found: " + id;
            return Status::NotFound;
        }
    }

    ClaimRecord c{};
    c.id          = std::move(claimId);
    c.sessionId   = sit->second.id;
    c.roots.assign(ids.begin(), ids.end());
    c.descendants = descendants;
    c.task        = (task && !task->empty()) ? std::string(*task) : sit->second.task;
    c.createdAtMs = nowMs;

    for (const auto& cid : claimOrder_) {
        auto it = claims_.find(cid);
        if (it != claims_.end() && it->second.sessionId != c.sessionId && h.intersects(c, it->second)) {
            outResult.overlaps.push_back(h.buildView(it->second));
        }
    }
    const std::string cid = c.id;
    outResult.claim = h.buildView(c);
    emit("claim.created", c.sessionId, "", nowMs,
         EventRecord::Claimed{cid, c.task, c.roots.size(), c.roots});
    claims_[cid] = std::move(c);
    claimOrder_.push_back(cid);
    return Status::Ok;
}

Status CollabStore::release(const DocumentStamp& curDoc,
                            std::string_view sessionId,
                            std::string_view targetClaimId,
                            i64 nowMs,
                            std::vector<std::string>& outReleased,
                            std::string& outError,
                            std::vector<RetainedKey>* outEvicted) {
    outReleased.clear();
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    auto sit = sessions_.find(std::string(sessionId));
    if (sit == sessions_.end()) {
        outError = "Join collaboration again; this participant has left or expired";
        return Status::SessionExpired;
    }
    sit->second.renew(nowMs);

    if (!targetClaimId.empty()) {
        auto cit = claims_.find(std::string(targetClaimId));
        if (cit != claims_.end() && cit->second.sessionId != sit->second.id) {
            outError = "Only the participant that made this note can release it";
            return Status::NotOwner;
        }
    }
    for (auto it = claimOrder_.begin(); it != claimOrder_.end();) {
        auto cit = claims_.find(*it);
        if (cit != claims_.end() && cit->second.sessionId == sit->second.id &&
            (targetClaimId.empty() || targetClaimId == *it)) {
            outReleased.push_back(*it);
            claims_.erase(cit);
            it = claimOrder_.erase(it);
        } else {
            ++it;
        }
    }
    if (!outReleased.empty()) {
        emit("claim.released", sit->second.id, "", nowMs,
             EventRecord::Released{outReleased.size(), outReleased});
    }
    return Status::Ok;
}

Status CollabStore::message(const DocumentStamp& curDoc,
                            std::string_view sessionId,
                            std::string_view toSessionId,
                            std::string_view text,
                            i64 nowMs,
                            u64& outCursor,
                            std::string& outError,
                            std::vector<RetainedKey>* outEvicted) {
    outCursor = cursor_;
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    auto sit = sessions_.find(std::string(sessionId));
    if (sit == sessions_.end()) {
        outError = "Join collaboration again; this participant has left or expired";
        return Status::SessionExpired;
    }
    sit->second.renew(nowMs);
    if (!isValidText(text, false)) {
        outError = "Expected a nonblank Unicode message";
        return Status::InvalidArgument;
    }
    if (!toSessionId.empty() && !sessions_.contains(std::string(toSessionId))) {
        outError = "Recipient session not found";
        return Status::SessionExpired;
    }
    emit("message", sit->second.id, std::string(toSessionId), nowMs,
         EventRecord::Message{std::string(text)});
    outCursor = cursor_;
    return Status::Ok;
}

Status CollabStore::readEvents(const DocumentStamp& curDoc,
                               std::string_view sessionId,
                               std::string_view reqStream,
                               i64 after,
                               i64 limit,
                               i64 nowMs,
                               EventsPage& outPage,
                               std::string& outError,
                               std::vector<RetainedKey>* outEvicted) {
    outPage = EventsPage{};
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    if (!sessionId.empty()) {
        auto sit = sessions_.find(std::string(sessionId));
        if (sit == sessions_.end()) {
            outError = "Join collaboration again; this participant has left or expired";
            return Status::SessionExpired;
        }
        sit->second.renew(nowMs);
    }
    const u64 reqAfter = static_cast<u64>(std::max<i64>(0, after));
    const size_t lim   = static_cast<size_t>(std::max<i64>(1, limit));
    const bool reset   = (!reqStream.empty() && reqStream != streamId_) || (reqAfter > cursor_);
    const u64 effAfter = reset ? 0u : reqAfter;
    const u64 oldest   = events_.empty() ? (cursor_ + 1u) : events_.front().cursor;
    const bool trunc   = (effAfter + 1u < oldest);

    u64 nextCursor = cursor_;
    size_t visited = 0u;
    for (const auto& ev : events_) {
        if (ev.cursor <= effAfter) continue;
        nextCursor = ev.cursor;
        if (ev.type != "message" || ev.toSessionId.empty() ||
            (!sessionId.empty() && (ev.toSessionId == sessionId || ev.sessionId == sessionId))) {
            outPage.events.push_back(ev);
        }
        if (++visited >= lim) break;
    }
    outPage.nextCursor = nextCursor;
    outPage.hasMore    = nextCursor < cursor_;
    outPage.truncated  = trunc;
    outPage.reset      = reset;
    return Status::Ok;
}

Status CollabStore::beginRun(const DocumentStamp& curDoc,
                             std::string_view sessionId,
                             std::string_view requestId,
                             std::string_view commandName,
                             std::span<const u8> canonicalKeyBytes,
                             bool hasDocumentPin,
                             std::string_view documentPin,
                             bool hasExpected,
                             std::string_view expectedEpoch,
                             i64 expectedRevision,
                             i64 nowMs,
                             BeginRunResult& outResult,
                             std::string& outError,
                             std::vector<RetainedKey>* outEvicted) {
    outResult = BeginRunResult{};
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    auto sit = sessions_.find(std::string(sessionId));
    if (sit == sessions_.end()) {
        outError = "Join collaboration again; this participant has left or expired";
        return Status::SessionExpired;
    }
    sit->second.renew(nowMs);

    if (!isValidText(requestId, false)) {
        outError = "Expected a nonblank Unicode request ID";
        return Status::InvalidArgument;
    }
    if (commandName.starts_with("collab.")) {
        outError = "Coordination calls do not need collab.run";
        return Status::InvalidArgument;
    }
    if (hasExpected && (expectedRevision < 0 || expectedRevision > kMaxSafeInt)) {
        outError = "expected requires string epoch and non-negative safe integer revision";
        return Status::InvalidArgument;
    }
    if (canonicalKeyBytes.empty()) {
        outError = "Invalid attributed arguments";
        return Status::InvalidArgument;
    }

    const std::string sig = material::sha256Hex(canonicalKeyBytes.data(), canonicalKeyBytes.size());
    const std::string reqKey(requestId);
    if (auto rit = sit->second.requests.find(reqKey); rit != sit->second.requests.end()) {
        if (rit->second.signature != sig) {
            outError = "Use the same request ID only for the same command and arguments";
            return Status::RequestIdReused;
        }
        outResult.kind    = (rit->second.state == RequestState::Pending)
                                ? BeginRunKind::ReplayPending
                                : BeginRunKind::ReplayReceipt;
        outResult.receipt = rit->second;
        outResult.initialDocumentId = rit->second.documentId;
        return Status::Ok;
    }

    if (hasDocumentPin && !documentPin.empty() && documentPin != doc_.id) {
        outError = "The document has been replaced; reread collaboration state";
        return Status::Conflict;
    }

    const bool stale = hasExpected &&
                       (expectedEpoch != doc_.epoch ||
                        static_cast<u64>(expectedRevision) != doc_.revision);

    RequestRecord rec{};
    rec.signature       = sig;
    rec.name            = std::string(commandName);
    rec.documentId      = doc_.id;
    rec.startedAtMs     = nowMs;
    rec.state           = RequestState::Pending;
    rec.resultAvailable = false;

    sit->second.requests[reqKey] = rec;
    ++sit->second.pending;
    emit("request.queued", sit->second.id, "", nowMs,
         EventRecord::Request{reqKey, rec.name, std::nullopt});

    outResult.kind              = BeginRunKind::Admitted;
    outResult.initialDocumentId = doc_.id;
    outResult.stale             = stale;
    outResult.receipt           = std::move(rec);
    return Status::Ok;
}

Status CollabStore::checkQueuedRun(const DocumentStamp& curDoc,
                                   std::string_view sessionId,
                                   std::string_view initialDocumentId,
                                   bool hasExpected,
                                   std::string_view expectedEpoch,
                                   i64 expectedRevision,
                                   bool started,
                                   i64 nowMs,
                                   std::string& outError,
                                   std::vector<RetainedKey>* outEvicted) {
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    auto sit = sessions_.find(std::string(sessionId));
    if (sit == sessions_.end()) {
        outError = "Join collaboration again; this participant has left or expired";
        return Status::SessionExpired;
    }
    sit->second.renew(nowMs);
    if (doc_.id != initialDocumentId) {
        outError = "Queued command belongs to a replaced document";
        return Status::Conflict;
    }
    if (!started && hasExpected &&
        (doc_.epoch != expectedEpoch || static_cast<u64>(expectedRevision) != doc_.revision)) {
        outError = "Scene changed since observation; reread before editing";
        return Status::Conflict;
    }
    return Status::Ok;
}

RequestRecord CollabStore::finishRun(const DocumentStamp& curDoc,
                                     std::string_view sessionId,
                                     std::string_view requestId,
                                     bool ok,
                                     std::string_view errorCode,
                                     std::string_view errorMessage,
                                     bool errorCompleted,
                                     size_t payloadBytes,
                                     i64 nowMs,
                                     std::vector<RetainedKey>* outEvicted,
                                     bool* outRetained) {
    if (outRetained) *outRetained = false;
    const std::string sid(sessionId);
    const std::string reqKey(requestId);

    // Decrement pending & renew BEFORE sync so an active run cannot expire itself on completion.
    if (auto sit = sessions_.find(sid); sit != sessions_.end()) {
        if (sit->second.pending > 0u) --sit->second.pending;
        sit->second.renew(nowMs);
    }
    sync(curDoc, nowMs, outEvicted);

    std::optional<FailureInfo> fail;
    if (!ok) {
        fail = FailureInfo{
            errorCode.empty() ? std::string("COMMAND_FAILED") : std::string(errorCode),
            std::string(errorMessage),
            errorCompleted,
        };
    }

    RequestRecord out{};
    out.state           = ok ? RequestState::Complete : RequestState::Failed;
    out.finishedAtMs    = nowMs;
    out.finalDocumentId = doc_.id;
    out.error           = fail;
    out.resultAvailable = true;
    out.payloadBytes    = payloadBytes;

    std::string cmdName;
    if (auto sit = sessions_.find(sid); sit != sessions_.end()) {
        if (auto rit = sit->second.requests.find(reqKey); rit != sit->second.requests.end()) {
            auto& rec = rit->second;
            cmdName             = rec.name;
            rec.state           = out.state;
            rec.finishedAtMs    = nowMs;
            rec.finalDocumentId = doc_.id;
            rec.error           = fail;
            rec.payloadBytes    = payloadBytes;
            out.signature       = rec.signature;
            out.name            = rec.name;
            out.documentId      = rec.documentId;
            out.startedAtMs     = rec.startedAtMs;

            if (payloadBytes <= kHistoryBytes) {
                rec.resultAvailable = true;
                if (outRetained) *outRetained = true;
                resultQueue_.push_back({sid, reqKey, payloadBytes});
                resultBytes_ += payloadBytes;
                while (resultBytes_ > kHistoryBytes && !resultQueue_.empty()) {
                    const auto old = resultQueue_.front();
                    resultQueue_.pop_front();
                    resultBytes_ -= std::min(resultBytes_, old.bytes);
                    if (auto os = sessions_.find(old.sessionId); os != sessions_.end()) {
                        if (auto orit = os->second.requests.find(old.requestId); orit != os->second.requests.end()) {
                            orit->second.resultAvailable = false;
                        }
                    }
                    if (outEvicted) outEvicted->push_back({old.sessionId, old.requestId});
                }
            } else {
                rec.resultAvailable = false;
                if (outEvicted) outEvicted->push_back({sid, reqKey});
            }
        }
    }

    emit(ok ? "request.complete" : "request.failed", sid, "", nowMs,
         EventRecord::Request{reqKey, cmdName, fail});
    return out;
}

Status CollabStore::inspectRequest(const DocumentStamp& curDoc,
                                   std::string_view sessionId,
                                   std::string_view requestId,
                                   i64 nowMs,
                                   RequestRecord& outReceipt,
                                   std::string& outError,
                                   std::vector<RetainedKey>* outEvicted) {
    outReceipt = RequestRecord{};
    outError.clear();
    sync(curDoc, nowMs, outEvicted);
    auto sit = sessions_.find(std::string(sessionId));
    if (sit == sessions_.end()) {
        outError = "Join collaboration again; this participant has left or expired";
        return Status::SessionExpired;
    }
    sit->second.renew(nowMs);
    auto rit = sit->second.requests.find(std::string(requestId));
    if (rit == sit->second.requests.end()) {
        outError = "Request ID has not been admitted in this session";
        return Status::NotFound;
    }
    outReceipt = rit->second;
    return Status::Ok;
}

void CollabStore::observeCommand(const DocumentStamp& curDoc,
                                 CommandPhase phase,
                                 std::string_view commandName,
                                 std::string_view sessionId,
                                 std::string_view requestId,
                                 std::span<const std::string_view> targets,
                                 std::string_view errorCode,
                                 i64 nowMs,
                                 std::vector<RetainedKey>* outEvicted) {
    sync(curDoc, nowMs, outEvicted);
    EventRecord::Command detail{};
    detail.name    = std::string(commandName);
    detail.request = sessionId.empty() ? std::string{} : std::string(requestId);
    if (phase == CommandPhase::Failed) {
        detail.code = errorCode.empty() ? std::string("COMMAND_FAILED") : std::string(errorCode);
    }
    std::unordered_set<std::string_view> seen;
    seen.reserve(targets.size() * 2u + 1u);
    detail.targets.reserve(targets.size());
    for (std::string_view t : targets) {
        if (!t.empty() && seen.insert(t).second) {
            detail.targets.emplace_back(t);
        }
    }
    const char* type = (phase == CommandPhase::Started)
                           ? "command.started"
                           : (phase == CommandPhase::Completed ? "command.completed" : "command.failed");
    emit(type, std::string(sessionId), "", nowMs, std::move(detail));
}

} // namespace frame::editor::collab
