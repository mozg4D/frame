#include "frame_ai_internal.hpp"
#include "editor/author_contract.hpp"
#include "editor/fields_contract.hpp"
#include "editor/scene_control_contract.hpp"
#include "scene/scene_store_internal.hpp"

namespace frame::editor::ai_detail {

namespace {

constexpr size_t historyBytes = 4u * 1024u * 1024u;

FrameValue failure(const CollabFailure& e) {
    return reply::record({{"code", e.code}, {"message", e.message}});
}

size_t eventBytes(const CollabEvent& ev) {
    size_t n = sizeof(ev) + ev.sessionId.size() + ev.toSessionId.size() + ev.type.size() + ev.documentId.size();
    const auto add = [&](const auto& items) { for (const auto& s : items) n += sizeof(s) + s.size(); };
    std::visit([&](const auto& d) {
        if constexpr (requires { d.name; }) n += d.name.size();
        if constexpr (requires { d.id; }) n += d.id.size();
        if constexpr (requires { d.task; }) n += d.task.size();
        if constexpr (requires { d.text; }) n += d.text.size();
        if constexpr (requires { d.roots; }) add(d.roots);
        if constexpr (requires { d.claims; }) add(d.claims);
        if constexpr (requires { d.targets; }) { n += d.request.size() + d.code.size(); add(d.targets); }
        if constexpr (requires { d.error; }) if (d.error) n += d.error->code.size() + d.error->message.size();
    }, ev.detail);
    return n;
}

FrameValue eventValue(const CollabEvent& ev) {
    using Event = CollabEvent;
    using namespace reply;
    auto out = record({{"cursor", ev.cursor}, {"time", ev.timeMs}, {"type", ev.type}, {"document", ev.documentId}});
    if (!ev.sessionId.empty()) field(out, "session", ev.sessionId);
    std::visit([&](const auto& d) {
        using T = std::remove_cvref_t<decltype(d)>;
        if constexpr (std::is_same_v<T, Event::Command>) {
            field(out, "name", d.name);
            if (ev.sessionId.empty()) field(out, "requestId", nullptr);
            else field(out, "requestId", d.request);
            field(out, "targets", list(d.targets));
            if (ev.sessionId.empty()) field(out, "session", nullptr);
            if (!d.code.empty()) field(out, "code", d.code);
        } else if constexpr (std::is_same_v<T, Event::Participant>) {
            field(out, "name", d.name);
            field(out, "task", d.task);
        } else if constexpr (std::is_same_v<T, Event::Departure>) {
            field(out, "reason", d.reason);
        } else if constexpr (std::is_same_v<T, Event::Replaced>) {
            field(out, "releasedClaims", d.released);
        } else if constexpr (std::is_same_v<T, Event::Observed>) {
            field(out, "epoch", d.epoch);
            field(out, "revision", d.revision);
        } else if constexpr (std::is_same_v<T, Event::Claimed>) {
            field(out, "claim", d.id);
            field(out, "rootCount", d.count);
            field(out, "roots", list(d.roots));
            field(out, "task", d.task);
        } else if constexpr (std::is_same_v<T, Event::Released>) {
            field(out, "count", d.count);
            field(out, "claims", list(d.claims));
        } else if constexpr (std::is_same_v<T, Event::Message>) {
            if (ev.toSessionId.empty()) field(out, "to", nullptr);
            else field(out, "to", ev.toSessionId);
            field(out, "text", d.text);
        } else {
            static_assert(std::is_same_v<T, Event::Request>);
            field(out, "requestId", d.id);
            field(out, "name", d.name);
            if (d.error) field(out, "error", failure(*d.error));
            else if (ev.type == "request.complete") field(out, "error", nullptr);
        }
    }, ev.detail);
    return out;
}

i64 integer(const CommandArgs& args, const char* key, i64 fallback) {
    const auto* n = CommandBus::getArg<i64>(args, key);
    return n ? *n : fallback;
}
} // namespace

void registerCollaborationAndData(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();

    // =========================================================================
    // 13. Full Canonical Collaboration Coordination (`collab.*`, index.html:46718-46784, BUG-C001)
    // =========================================================================
    state->collabStreamId = scene.allocateFreshGuid().toHex();
    state->collabDocId    = scene.allocateFreshGuid().toHex();
    state->collabDocEpoch = state->collabDocId;
    state->collabObservedEpoch = state->collabDocEpoch;
    state->collabObservedDocGen = scene.documentGeneration();

    auto nowMs = []() -> i64 {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch()).count();
    };
    auto emitCollabEvent = [state, nowMs](const std::string& type, const std::string& sess,
                                          const std::string& toSess, CollabEvent::Detail detail) {
        CollabEvent ev{};
        ev.cursor      = ++state->collabEventCursor;
        ev.timeMs      = nowMs();
        ev.type        = type;
        ev.documentId  = state->collabDocId;
        ev.sessionId   = sess;
        ev.toSessionId = toSess;
        ev.detail      = std::move(detail);
        ev.retainedBytes = eventBytes(ev);
        state->collabEventBytes += ev.retainedBytes;
        state->collabEvents.push_back(std::move(ev));
        while (state->collabEvents.size() > 1 && state->collabEventBytes > historyBytes) {
            state->collabEventBytes -= state->collabEvents.front().retainedBytes;
            state->collabEvents.pop_front();
        }
    };
    auto dropCollabSession = [state, emitCollabEvent](const std::string& sid, const std::string& reason) {
        // Only the bounded payload queue borrows records. Drop its references
        // before erasing the session and its lifetime request-ID reservations.
        std::erase_if(state->collabResults, [&](const auto& item) {
            if (item.first->id != sid) return false;
            state->collabResultBytes -= item.second->payloadBytes;
            return true;
        });
        state->collabSessions.erase(sid);
        state->collabSessionOrder.erase(
            std::remove(state->collabSessionOrder.begin(), state->collabSessionOrder.end(), sid),
            state->collabSessionOrder.end());
        for (auto it = state->collabClaimOrder.begin(); it != state->collabClaimOrder.end();) {
            auto cit = state->collabClaims.find(*it);
            if (cit == state->collabClaims.end() || cit->second.sessionId == sid) {
                if (cit != state->collabClaims.end()) state->collabClaims.erase(cit);
                it = state->collabClaimOrder.erase(it);
            } else {
                ++it;
            }
        }
        emitCollabEvent("participant.left", sid, "", CollabEvent::Departure{reason});
    };
    // A single observation token backs both fields and collaboration. Multiple
    // dirty counters can change in one edit. A successful no-op changes none.
    // Published history also covers data-only edits such as mesh crease changes.
    auto observeFieldRevisions = [&scene] {
        return std::array<u64, 13>{
            scene.documentGeneration(), scene.structureRevision(), scene.transformRevision(), scene.materialRevision(),
            scene.visibilityRevision(), scene.lightRevision(), scene.cadGeneratorRevision(), scene.fields().revision(),
            scene.authorData().globalCasGeneration(), scene.documentation().revision(), scene.programs().revision(),
            scene.animation().revision(), scene.undoMark().seq
        };
    };
    state->fieldObservedRevisions = observeFieldRevisions();
    state->fieldObservedReplayRev = scene.historyReplayRevision();
    auto fieldGeneration = [&scene, state, observeFieldRevisions]() -> u64 {
        const auto observed = observeFieldRevisions();
        const auto replay = scene.historyReplayRevision();
        const bool replayed = replay != state->fieldObservedReplayRev;
        if (!replayed && observed == state->fieldObservedRevisions) return state->fieldCasGeneration;
        const bool replaced = observed[0] != state->fieldObservedRevisions[0];
        state->fieldObservedRevisions = observed;
        state->fieldObservedReplayRev = replay;
        if (state->typedFieldCasGeneration >= 9007199254740991ull) state->typedFieldCasExhausted = true;
        else ++state->typedFieldCasGeneration;
        if (replaced || replayed || state->fieldCasGeneration >= 9007199254740990ull) {
            state->collabDocEpoch = scene.allocateFreshGuid().toHex();
            state->fieldCasGeneration = 0;
        } else ++state->fieldCasGeneration;
        return state->fieldCasGeneration;
    };
    auto syncCollab = [state, nowMs, emitCollabEvent, dropCollabSession, fieldGeneration]() {
        const auto rev = fieldGeneration();
        const auto docGen = state->fieldObservedRevisions[0];
        if (docGen != state->collabObservedDocGen) {
            state->collabObservedDocGen = docGen;
            state->collabDocId = state->collabDocEpoch;
            const auto released = state->collabClaims.size();
            state->collabClaims.clear();
            state->collabClaimOrder.clear();
            emitCollabEvent("document.changed", "", "", CollabEvent::Replaced{released});
        } else if (rev != state->collabObservedRev || state->collabObservedEpoch != state->collabDocEpoch) {
            emitCollabEvent("scene.observed", "", "", CollabEvent::Observed{state->collabDocEpoch, rev});
        }
        state->collabObservedRev = rev;
        state->collabObservedEpoch = state->collabDocEpoch;
        const i64 now = nowMs();
        std::vector<std::string> expired;
        for (const auto& [sid, s] : state->collabSessions) {
            if (s.pending == 0u && s.expiresAtMs <= now) expired.push_back(sid);
        }
        for (const auto& sid : expired) dropCollabSession(sid, "expired");
    };
    bus.observeApiCommand = [state, syncCollab, emitCollabEvent](std::string_view name,
            std::span<const std::string_view> targets, const CommandResult* result) {
        syncCollab();
        const auto* actor = state->collabActor;
        CollabEvent::Command event{std::string(name), actor ? actor->requestId : "", {}, {}};
        event.targets.assign(targets.begin(), targets.end());
        if (result && !result->ok) event.code = result->code ? result->code : "COMMAND_FAILED";
        emitCollabEvent(!result ? "command.started" : result->ok ? "command.completed" : "command.failed",
                        actor ? actor->sessionId : "", "", std::move(event));
    };
    auto collabStatePrefix = [state]() {
        return reply::record({{"stream", state->collabStreamId}, {"cursor", state->collabEventCursor},
            {"document", reply::record({{"id", state->collabDocId}, {"epoch", state->collabDocEpoch},
                {"revision", state->fieldCasGeneration}, {"ready", true}})},
            {"policy", reply::record({{"defaultTTLSeconds", 1800}, {"eventHistory", historyBytes / 256},
                {"resultHistory", historyBytes / 128}, {"eventBytes", historyBytes}, {"resultBytes", historyBytes},
                {"singleResultBytes", historyBytes}, {"advisory", true}})}});
    };
    auto formatParticipant = [](const CollabSession& s) {
        return reply::record({{"id", s.id}, {"name", s.name}, {"task", s.task},
            {"lastSeenAt", s.lastSeenMs}, {"expiresAt", s.expiresAtMs}, {"pending", s.pending}});
    };
    auto ownerHashExists = [&scene](const std::string& token) -> bool {
        if (token == "scene") return true;
        if (auto g = Guid128::fromHex(token)) return scene.findByGuid(*g).isValid();
        char* end = nullptr;
        const unsigned long raw = std::strtoul(token.c_str(), &end, 10);
        if (end && end != token.c_str() && *end == '\0') return scene.isAlive(EntityId{static_cast<u32>(raw)});
        return false;
    };
    auto normalizeOwnerToken = [&scene](const std::string& token) -> std::string {
        if (token == "scene") return "scene";
        if (auto g = Guid128::fromHex(token)) return g->toHex();
        char* end = nullptr;
        const unsigned long raw = std::strtoul(token.c_str(), &end, 10);
        if (end && end != token.c_str() && *end == '\0') {
            const EntityId eid{static_cast<u32>(raw)};
            if (scene.isAlive(eid)) return scene.guids()[scene.toDense(eid)].toHex();
        }
        return token;
    };
    auto claimCovers = [&scene](const CollabClaim& c, const std::string& hash) -> bool {
        for (const auto& r : c.roots) {
            if (r == "scene" || r == hash) return true;
        }
        if (!c.descendants || hash == "scene") return false;
        auto g = Guid128::fromHex(hash);
        if (!g) return false;
        EntityId cur = scene.findByGuid(*g);
        size_t remaining = scene.guids().size();
        while (remaining && cur.isValid() && scene.isAlive(cur)) {
            --remaining;
            cur = scene.parentOf(cur);
            if (!cur.isValid() || !scene.isAlive(cur)) break;
            const std::string ph = scene.guids()[scene.toDense(cur)].toHex();
            for (const auto& r : c.roots) if (r == ph) return true;
        }
        return false;
    };
    auto claimsIntersect = [claimCovers](const CollabClaim& a, const CollabClaim& b) -> bool {
        for (const auto& id : a.roots) if (claimCovers(b, id)) return true;
        for (const auto& id : b.roots) if (claimCovers(a, id)) return true;
        return false;
    };
    auto formatClaim = [ownerHashExists](const CollabClaim& c) {
        auto missing = reply::array();
        for (const auto& r : c.roots) if (r != "scene" && !ownerHashExists(r)) reply::item(missing, r);
        return reply::record({{"id", c.id}, {"session", c.sessionId}, {"roots", reply::list(c.roots)},
            {"descendants", c.descendants}, {"task", c.task}, {"createdAt", c.createdAtMs}, {"missing", std::move(missing)}});
    };
    auto formatReceipt = [](const CollabRequestRecord& r, const std::string& sid, const std::string& reqId, bool include) {
        auto out = CommandResult::fields({{"session", sid}, {"requestId", reqId}, {"name", r.name},
            {"document", r.documentId}, {"finalDocument", r.finalDocumentId.empty() ? r.documentId : r.finalDocumentId},
            {"state", r.error ? "failed" : "complete"}, {"startedAt", r.startedAtMs}, {"finishedAt", r.finishedAtMs},
            {"resultAvailable", r.resultAvailable}});
        if (r.error) reply::field(out.value->root, "error", failure(*r.error));
        else if (include && r.resultAvailable && r.result) out.value->attach("result", r.result);
        return out;
    };
    auto retainResult = [state](CollabSession& session, CollabRequestRecord& record) {
        record.payloadBytes = record.result ? record.result->freeze(historyBytes)
            : sizeof(CollabRequestRecord) + record.error->message.size() + record.error->code.size();
        if (record.payloadBytes > historyBytes) {
            record.resultAvailable = false;
            record.result.reset();
            return;
        }
        state->collabResults.emplace_back(&session, &record);
        state->collabResultBytes += record.payloadBytes;
        while (state->collabResultBytes > historyBytes) {
            auto& old = *state->collabResults.front().second;
            state->collabResults.pop_front();
            state->collabResultBytes -= old.payloadBytes;
            old.resultAvailable = false;
            old.result.reset();
        }
    };

    const auto validText = [](std::string_view value, bool allowBlank = false) {
        return wellFormedUtf16Length(value).has_value() && (allowBlank || !SceneDocStore::isWhitespaceOnly(value));
    };
    // Direct bus clients supply a serialized JSON array for this Any parameter.
    // Neither a malformed filter nor a non-string item may widen a claim.
    const auto readRoots = [ownerHashExists, normalizeOwnerToken](const CommandArgs& args, CollabClaim& out,
                                                                   bool distinct) -> CommandResult {
        const ValueArgument raw{args, "ids"};
        const auto& list = raw.value();
        if (!raw || list.kind != FrameValue::Kind::Array ||
            list.arrayVal.empty())
            return {false, "Provide one or more native hashes or scene", {}, "INVALID_ARGUMENT"};
        std::unordered_set<std::string> seen;
        out.roots.reserve(list.arrayVal.size());
        for (const auto& token : list.arrayVal) {
            if (token.kind != FrameValue::Kind::String)
                return {false, "Claim IDs must be strings", {}, "INVALID_ARGUMENT"};
            if (!ownerHashExists(token.strVal)) return {false, "Claim object not found: " + token.strVal, {}, "NOT_FOUND"};
            auto root = normalizeOwnerToken(token.strVal);
            if (distinct && !seen.insert(root).second) return {false, "Duplicate claim id", {}, "INVALID_ARGUMENT"};
            out.roots.push_back(std::move(root));
        }
        return {true, ""};
    };

    bus.registerCommand(
        {"collab.join", std::string(publicCommand("collab.join")->description),
         {{"name", ArgType::String, true}, {"task", ArgType::String, false}, {"ttlSeconds", ArgType::Int, false}}},
        [&scene, state, nowMs, syncCollab, emitCollabEvent, collabStatePrefix, formatParticipant, validText](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& name = *CommandBus::getArg<std::string>(args, "name");
            if (!validText(name)) return {false, "Expected a nonblank Unicode name", {}, "INVALID_ARGUMENT"};
            const std::string task = CommandBus::getArg<std::string>(args, "task") ? *CommandBus::getArg<std::string>(args, "task") : "";
            if (!validText(task, true)) return {false, "Invalid task", {}, "INVALID_ARGUMENT"};
            const i64 ttl = integer(args, "ttlSeconds", 1800);
            if (ttl < 1) return {false, "Expected positive ttlSeconds", {}, "INVALID_ARGUMENT"};
            CollabSession s{};
            s.id          = scene.allocateFreshGuid().toHex();
            s.name        = name;
            s.task        = task;
            s.ttlSeconds = ttl;
            s.renew(nowMs());
            const std::string sid = s.id;
            state->collabSessions[sid] = s;
            state->collabSessionOrder.push_back(sid);
            emitCollabEvent("participant.joined", sid, "", CollabEvent::Participant{s.name, s.task});
            auto root = collabStatePrefix();
            reply::field(root, "participant", formatParticipant(s));
            return CommandResult::data(std::move(root));
        });

    bus.registerCommand(
        {"collab.update", std::string(publicCommand("collab.update")->description),
         {{"session", ArgType::String, true}, {"name", ArgType::String, false},
          {"task", ArgType::String, false}, {"ttlSeconds", ArgType::Int, false}}},
        [state, nowMs, syncCollab, emitCollabEvent, collabStatePrefix, formatParticipant, validText](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto it = state->collabSessions.find(sid);
            if (it == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            auto& s = it->second;
            // Validate all fields BEFORE mutating participant presence (P04)!
            const auto* nArg = CommandBus::getArg<std::string>(args, "name");
            if (nArg && !validText(*nArg)) return {false, "Invalid name", {}, "INVALID_ARGUMENT"};
            const auto* task = CommandBus::getArg<std::string>(args, "task");
            if (task && !validText(*task, true)) return {false, "Invalid task", {}, "INVALID_ARGUMENT"};
            const auto newTtl = integer(args, "ttlSeconds", s.ttlSeconds);
            if (newTtl < 1) return {false, "Expected positive ttlSeconds", {}, "INVALID_ARGUMENT"};
            if (nArg) s.name = *nArg;
            if (task) s.task = *task;
            s.ttlSeconds = newTtl;
            s.renew(nowMs());
            emitCollabEvent("participant.updated", sid, "", CollabEvent::Participant{s.name, s.task});
            auto root = collabStatePrefix();
            reply::field(root, "participant", formatParticipant(s));
            return CommandResult::data(std::move(root));
        });

    bus.registerCommand(
        {"collab.leave", std::string(publicCommand("collab.leave")->description),
         {{"session", ArgType::String, true}}},
        [state, syncCollab, dropCollabSession](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            const bool existed = state->collabSessions.contains(sid);
            if (existed) dropCollabSession(sid, "released");
            return CommandResult::fields({{"left", existed}});
        });

    bus.registerCommand(
        {"collab.participants", std::string(publicCommand("collab.participants")->description),
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}}},
        [state, syncCollab, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto offset = static_cast<size_t>(std::max<i64>(integer(args, "offset", 0), 0));
            const auto limit = static_cast<size_t>(std::max<i64>(integer(args, "limit", 100), 1));
            const size_t total  = state->collabSessionOrder.size();
            const size_t start = std::min(total, offset);
            const size_t end = start + std::min(limit, total - start);
            auto root = collabStatePrefix();
            reply::field(root, "items", reply::array());
            reply::field(root, "total", total);
            if (end < total) reply::field(root, "nextOffset", end);
            else reply::field(root, "nextOffset", nullptr);
            auto result = CommandResult::data(std::move(root));
            result.value->view("items", end - start, [state, formatParticipant, start](size_t i, auto& item) {
                item = formatParticipant(state->collabSessions.at(state->collabSessionOrder[start + i]));
            });
            return result;
        });

    bus.registerCommand(
        {"collab.claims", std::string(publicCommand("collab.claims")->description),
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}, {"session", ArgType::String, false},
          {"ids", ArgType::Any, false}, {"descendants", ArgType::Bool, false}}},
        [state, syncCollab, collabStatePrefix, readRoots, claimsIntersect, formatClaim](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto offset = static_cast<size_t>(std::max<i64>(integer(args, "offset", 0), 0));
            const auto limit = static_cast<size_t>(std::max<i64>(integer(args, "limit", 100), 1));
            const std::string filterSess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            const bool desc = CommandBus::getArg<bool>(args, "descendants") ? *CommandBus::getArg<bool>(args, "descendants") : true;
            CollabClaim scope{};
            scope.descendants = desc;
            if (args.contains("ids")) {
                if (auto result = readRoots(args, scope, false); !result.ok) return result;
            } else scope.roots.push_back("scene");

            std::vector<const CollabClaim*> matched;
            for (const auto& cid : state->collabClaimOrder) {
                auto it = state->collabClaims.find(cid);
                if (it == state->collabClaims.end()) continue;
                if (!filterSess.empty() && it->second.sessionId != filterSess) continue;
                if (claimsIntersect(it->second, scope)) matched.push_back(&it->second);
            }
            const size_t total = matched.size();
            const size_t start = std::min(total, offset);
            const size_t end = start + std::min(limit, total - start);
            auto root = collabStatePrefix();
            reply::field(root, "items", reply::array());
            reply::field(root, "total", total);
            if (end < total) reply::field(root, "nextOffset", end);
            else reply::field(root, "nextOffset", nullptr);
            auto result = CommandResult::data(std::move(root));
            result.value->view("items", end - start, [matched = std::move(matched), formatClaim, start](size_t i, auto& item) {
                item = formatClaim(*matched[start + i]);
            });
            return result;
        });

    bus.registerCommand(
        {"collab.claim", std::string(publicCommand("collab.claim")->description),
         {{"session", ArgType::String, true}, {"ids", ArgType::Any, true},
          {"task", ArgType::String, false}, {"descendants", ArgType::Bool, false}}},
        [&scene, state, nowMs, syncCollab, emitCollabEvent, readRoots, claimsIntersect, formatClaim, validText](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            sit->second.renew(nowMs());

            const auto* task = CommandBus::getArg<std::string>(args, "task");
            if (task && !validText(*task, true)) return {false, "Invalid task", {}, "INVALID_ARGUMENT"};
            CollabClaim c{};
            if (auto result = readRoots(args, c, true); !result.ok) return result;
            c.id          = scene.allocateFreshGuid().toHex();
            c.sessionId   = sid;
            c.descendants = CommandBus::getArg<bool>(args, "descendants") ? *CommandBus::getArg<bool>(args, "descendants") : true;
            c.task        = task && !task->empty() ? *task : sit->second.task;
            c.createdAtMs = nowMs();

            std::vector<const CollabClaim*> overlaps;
            for (const auto& cid : state->collabClaimOrder) {
                auto it = state->collabClaims.find(cid);
                if (it != state->collabClaims.end() && it->second.sessionId != sid && claimsIntersect(c, it->second)) {
                    overlaps.push_back(&it->second);
                }
            }
            const std::string cid = c.id;
            state->collabClaims[cid] = c;
            state->collabClaimOrder.push_back(cid);
            emitCollabEvent("claim.created", sid, "", CollabEvent::Claimed{cid, c.task, c.roots.size(), c.roots});
            const size_t count = overlaps.size();
            auto result = CommandResult::fields({{"claim", formatClaim(c)}, {"advisory", true},
                {"overlaps", reply::array()}, {"overlapCount", count}});
            result.value->bind(result.value->root, "overlaps", std::move(overlaps), [formatClaim](const auto* item, auto& row) {
                row = formatClaim(*item);
            });
            return result;
        });

    bus.registerCommand(
        {"collab.release", std::string(publicCommand("collab.release")->description),
         {{"session", ArgType::String, true}, {"claim", ArgType::String, false}}},
        [state, nowMs, syncCollab, emitCollabEvent](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            sit->second.renew(nowMs());

            const std::string targetClaim = CommandBus::getArg<std::string>(args, "claim") ? *CommandBus::getArg<std::string>(args, "claim") : "";
            if (!targetClaim.empty()) {
                auto cit = state->collabClaims.find(targetClaim);
                if (cit != state->collabClaims.end() && cit->second.sessionId != sid) {
                    return {false, "Only the participant that made this note can release it", {}, "NOT_OWNER"};
                }
            }
            std::vector<std::string> released;
            for (auto it = state->collabClaimOrder.begin(); it != state->collabClaimOrder.end();) {
                auto cit = state->collabClaims.find(*it);
                if (cit != state->collabClaims.end() && cit->second.sessionId == sid &&
                    (targetClaim.empty() || targetClaim == *it)) {
                    released.push_back(*it);
                    state->collabClaims.erase(cit);
                    it = state->collabClaimOrder.erase(it);
                } else {
                    ++it;
                }
            }
            if (!released.empty()) {
                emitCollabEvent("claim.released", sid, "", CollabEvent::Released{released.size(), released});
            }
            return CommandResult::fields({{"released", reply::list(released)}});
        });

    bus.registerCommand(
        {"collab.message", std::string(publicCommand("collab.message")->description),
         {{"session", ArgType::String, true}, {"to", ArgType::String, false}, {"text", ArgType::String, true}}},
        [state, nowMs, syncCollab, emitCollabEvent, validText](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            sit->second.renew(nowMs());
            const std::string& text = *CommandBus::getArg<std::string>(args, "text");
            if (!validText(text)) return {false, "Expected a nonblank Unicode message", {}, "INVALID_ARGUMENT"};
            const std::string to = CommandBus::getArg<std::string>(args, "to") ? *CommandBus::getArg<std::string>(args, "to") : "";
            if (!to.empty() && !state->collabSessions.contains(to)) return {false, "Recipient session not found", {}, "SESSION_EXPIRED"};
            emitCollabEvent("message", sid, to, CollabEvent::Message{text});
            return CommandResult::fields({{"cursor", state->collabEventCursor}, {"delivered", true}});
        });

    bus.registerCommand(
        {"collab.events", std::string(publicCommand("collab.events")->description),
         {{"session", ArgType::String, false}, {"stream", ArgType::String, false},
          {"after", ArgType::Int, false}, {"limit", ArgType::Int, false}}},
        [state, nowMs, syncCollab, collabStatePrefix](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string sess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            if (!sess.empty()) {
                auto sit = state->collabSessions.find(sess);
                if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
                sit->second.renew(nowMs());
            }
            const std::string reqStream = CommandBus::getArg<std::string>(args, "stream") ? *CommandBus::getArg<std::string>(args, "stream") : "";
            const u64 reqAfter = static_cast<u64>(std::max<i64>(0, integer(args, "after", 0)));
            const size_t limit = static_cast<size_t>(std::max<i64>(1, integer(args, "limit", 100)));
            const bool reset   = (!reqStream.empty() && reqStream != state->collabStreamId) || (reqAfter > state->collabEventCursor);
            const u64 after    = reset ? 0u : reqAfter;
            const u64 oldest   = state->collabEvents.empty() ? (state->collabEventCursor + 1u) : state->collabEvents.front().cursor;
            const bool truncated = (after + 1u < oldest);

            std::vector<const CollabEvent*> page;
            u64 nextCursor = state->collabEventCursor;
            size_t visited = 0;
            for (const auto& ev : state->collabEvents) {
                if (ev.cursor <= after) continue;
                nextCursor = ev.cursor;
                // A private message advances the cursor without revealing its contents to observers.
                if (ev.type != "message" || ev.toSessionId.empty() || (!sess.empty() && (ev.toSessionId == sess || ev.sessionId == sess)))
                    page.push_back(&ev);
                if (++visited >= limit) break;
            }
            auto root = collabStatePrefix();
            reply::field(root, "events", reply::array());
            reply::field(root, "nextCursor", nextCursor);
            reply::field(root, "hasMore", nextCursor < state->collabEventCursor);
            reply::field(root, "truncated", truncated);
            reply::field(root, "reset", reset);
            auto result = CommandResult::data(std::move(root));
            result.value->bind(result.value->root, "events", std::move(page), [](const CollabEvent* ev, auto& row) {
                row = eventValue(*ev);
            });
            return result;
        });

    bus.registerCommand(
        {"collab.run", std::string(publicCommand("collab.run")->description),
         {{"session", ArgType::String, true}, {"requestId", ArgType::String, true}, {"name", ArgType::String, true},
          {"args", ArgType::Any, false}, {"document", ArgType::String, false}, {"expected", ArgType::Any, false}}},
        [&bus, &scene, state, nowMs, syncCollab, emitCollabEvent, formatReceipt, retainResult, validText](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid   = *CommandBus::getArg<std::string>(args, "session");
            const std::string& reqId = *CommandBus::getArg<std::string>(args, "requestId");
            const std::string& name  = *CommandBus::getArg<std::string>(args, "name");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            {
                auto& sess = sit->second;
                sess.renew(nowMs());
            }

            if (!validText(reqId)) return {false, "Expected a nonblank Unicode request ID", {}, "INVALID_ARGUMENT"};
            if (name.starts_with("collab."))
                return {false, "Coordination calls do not need collab.run", {}, "INVALID_ARGUMENT"};

            const ValueArgument payload{args, "args"};
            const auto* pin = CommandBus::getArg<std::string>(args, "document");
            const ValueArgument expected{args, "expected"};
            if (args.contains("args") && payload.value().kind != FrameValue::Kind::Object)
                return {false, "arguments.args must be object", {}, "INVALID_ARGUMENT"};
            bool stale = false;
            if (args.contains("expected")) {
                const auto& obj = expected.value();
                if (!expected || obj.objectVal.size() != 2u)
                    return {false, "expected requires only epoch and revision", {}, "INVALID_ARGUMENT"};
                const auto* epoch = obj.findKey("epoch");
                const auto* rev = obj.findKey("revision");
                if (!epoch || epoch->kind != FrameValue::Kind::String || !rev || rev->kind != FrameValue::Kind::Double ||
                    !std::isfinite(rev->dblVal) || rev->dblVal < 0 || rev->dblVal > 9007199254740991. || std::trunc(rev->dblVal) != rev->dblVal)
                    return {false, "expected requires string epoch and non-negative safe integer revision", {}, "INVALID_ARGUMENT"};
                stale = epoch->strVal != state->collabDocEpoch || static_cast<u64>(rev->dblVal) != state->fieldCasGeneration;
            }
            // A request identity ignores object member order but preserves array
            // order, signed zero and absent vs empty pins. Hash the existing
            // FrameValue array encoding without cloning the command tree.
            FrameValue selector, document, defaults{};
            selector.kind = FrameValue::Kind::String;
            selector.strVal = name;
            defaults.kind = FrameValue::Kind::Object;
            if (pin) { document.kind = FrameValue::Kind::String; document.strVal = *pin; }
            auto* input = payload.request() ? payload.request() : &defaults;
            auto sig = [&] {
                const FrameValue* fields[]{&selector, input, &document, &expected.value()};
                std::vector<u8> bytes;
                if (!hash::encodeFrameValueKey(fields, bytes)) return std::string{};
                return sha256Hex(bytes.data(), bytes.size());
            }();
            if (sig.empty()) return {false, "Invalid attributed arguments", {}, "INVALID_ARGUMENT"};
            const auto rit = sit->second.requests.find(reqId);
            if (rit != sit->second.requests.end()) {
                if (rit->second.signature != sig)
                    return {false, "Use the same request ID only for the same command and arguments", {}, "REQUEST_ID_REUSED"};
                return formatReceipt(rit->second, sid, reqId, true);
            }
            if (pin && !pin->empty() && *pin != state->collabDocId)
                return {false, "The document has been replaced; reread collaboration state", {}, "CONFLICT"};

            CollabRequestRecord rec{};
            rec.signature  = std::move(sig);
            rec.name       = name;
            rec.documentId = state->collabDocId;
            rec.startedAtMs = nowMs();
            emitCollabEvent("request.queued", sid, "", CollabEvent::Request{reqId, name, {}});

            // A stale scene stamp is a failed *admitted* request, unlike a
            // malformed stamp or a pin pointing at the wrong document.
            LocalCallStatus status;
            ++sit->second.pending;
            if (stale) {
                status.errorCode = "CONFLICT";
                status.errorMessage = "Scene changed since observation; reread before editing";
            } else {
                const FrameAiSessionState::Actor actor{sid, reqId};
                struct RestoreActor {
                    FrameAiSessionState& owner;
                    const FrameAiSessionState::Actor* previous;
                    ~RestoreActor() { owner.collabActor = previous; }
                } restore{*state, state->collabActor};
                state->collabActor = &actor;
                status.capture = &rec.result;
                executeCommand(name, input, bus, scene, &status);
            }
            syncCollab();
            rec.finishedAtMs = nowMs();
            if (state->collabDocId != rec.documentId) rec.finalDocumentId = state->collabDocId;
            if (!status.completed) rec.error = std::make_shared<CollabFailure>(std::move(status.errorCode), std::move(status.errorMessage));
            // The first caller owns its answer even if it cannot be retained for a later poll.
            auto response = formatReceipt(rec, sid, reqId, true);
            emitCollabEvent(status.completed ? "request.complete" : "request.failed", sid, "",
                            CollabEvent::Request{reqId, name, rec.error});
            if (auto found = state->collabSessions.find(sid); found != state->collabSessions.end()) {
                auto& session = found->second;
                --session.pending;
                session.renew(rec.finishedAtMs);
                auto& saved = session.requests.emplace(reqId, std::move(rec)).first->second;
                retainResult(session, saved);
            }
            return response;
        });

    bus.registerCommand(
        {"collab.request", std::string(publicCommand("collab.request")->description),
         {{"session", ArgType::String, true}, {"requestId", ArgType::String, true}, {"includeResult", ArgType::Bool, false}}},
        [state, nowMs, syncCollab, formatReceipt](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid   = *CommandBus::getArg<std::string>(args, "session");
            const std::string& reqId = *CommandBus::getArg<std::string>(args, "requestId");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            sit->second.renew(nowMs());
            auto rit = sit->second.requests.find(reqId);
            if (rit == sit->second.requests.end()) return {false, "Request ID has not been admitted in this session", {}, "NOT_FOUND"};
            const bool inc = CommandBus::getArg<bool>(args, "includeResult") ? *CommandBus::getArg<bool>(args, "includeResult") : true;
            return formatReceipt(rit->second, sid, reqId, inc);
        });

    // =========================================================================
    // 14. Canonical Web FrameFields (`fields.read/readBatch/write/list`) & AuthorData (`authorData.get/inspect/replace`)
    //     Preserves legacy native parameter forms while conforming to canonical Web CAS + Undo contracts.
    // =========================================================================

    auto typedFieldRevision = [state, fieldGeneration]() -> std::optional<u64> {
        fieldGeneration();
        if (state->typedFieldCasExhausted) return std::nullopt;
        return state->typedFieldCasGeneration;
    };

    auto resolveOwnerEntity = [&scene](const std::string& token, EntityId& outId, Guid128& outGuid, bool& outIsScene) -> bool {
        outId = EntityId::invalid();
        outGuid = Guid128{};
        outIsScene = false;
        if (token == "scene") { outIsScene = true; return true; }
        if (auto g = Guid128::fromHex(token)) {
            EntityId eid = scene.findByGuid(*g);
            if (!eid.isValid() || !scene.isAlive(eid)) return false;
            outId = eid;
            outGuid = *g;
            return true;
        }
        return false;
    };

    auto isFieldAnimated = [&scene](EntityId eid, Guid128 guid, std::string_view typeName, std::string_view fieldId, std::string_view paramKey) -> bool {
        const auto& anim = scene.animation();
        auto hasKeys = [&](AnimChannelKind ch, std::string_view path) -> bool {
            const auto* tr = anim.findTrack(guid, ch, path);
            return tr && !tr->keys.empty();
        };
        if (hasKeys(AnimChannelKind::CustomProperty, fieldId) || hasKeys(AnimChannelKind::CustomProperty, paramKey)) return true;
        if (typeName == "infinite" && paramKey == "intensity") {
            return hasKeys(AnimChannelKind::LightIntensity, "") || hasKeys(AnimChannelKind::CustomProperty, "light.intensity");
        }
        if (typeName == "extrude" && paramKey == "offset") {
            return hasKeys(AnimChannelKind::ExtrudeDepth, "") || hasKeys(AnimChannelKind::CustomProperty, "extrude.depth");
        }
        if (typeName == "render") {
            if (paramKey == "samples") return hasKeys(AnimChannelKind::CustomProperty, "camera.samples");
            if (paramKey == "resolution x") return hasKeys(AnimChannelKind::CustomProperty, "camera.resX");
            if (paramKey == "resolution y") return hasKeys(AnimChannelKind::CustomProperty, "camera.resY");
            if (paramKey == "environment") return hasKeys(AnimChannelKind::CustomProperty, "camera.environment");
        }
        if (typeName == "unite" && paramKey == "smoothing") return hasKeys(AnimChannelKind::CustomProperty, "unite.smoothing");
        if (typeName == "lathe" && paramKey == "angle") return hasKeys(AnimChannelKind::CustomProperty, "lathe.angle");
        if (typeName == "tree") {
            if (paramKey == "growth") return hasKeys(AnimChannelKind::CustomProperty, "plant.growth");
            if (paramKey == "day of year") return hasKeys(AnimChannelKind::CustomProperty, "plant.day");
            if (paramKey == "leaf density") return hasKeys(AnimChannelKind::CustomProperty, "plant.density");
        }
        if (typeName == "symmetry") {
            if (paramKey == "X") return hasKeys(AnimChannelKind::CustomProperty, "symmetry.x");
            if (paramKey == "Y") return hasKeys(AnimChannelKind::CustomProperty, "symmetry.y");
            if (paramKey == "Z") return hasKeys(AnimChannelKind::CustomProperty, "symmetry.z");
        }
        (void)eid;
        return false;
    };

    auto valueMatchesEnum = [](const FrameValue& v, const std::vector<std::string>& choices) -> bool {
        if (v.kind != FrameValue::Kind::String) return false;
        for (const auto& c : choices) {
            if (c == v.strVal) return true;
        }
        return false;
    };

    struct FieldObservation {
        fields::FieldClassification cls{};
        std::string_view availability;
        FrameValue rawValue{};
        std::vector<std::string> choices;
    };
    // Preflight and reference inspection only need the observed state.
    auto observeField = [&scene, meshes, isFieldAnimated, valueMatchesEnum](
                            EntityId eid, std::string_view fieldId) {
        FieldObservation out;
        const u32 sl = scene.toDense(eid);
        const Guid128 guid = scene.guids()[sl];
        const std::string typeName = canonicalObjectType(scene, eid);
        const bool isIgnoredPlugin = pluginAuthoring(scene, eid).has_value();
        const bool isAnim = fieldId.starts_with("param:") &&
                            isFieldAnimated(eid, guid, typeName, fieldId, fieldId.substr(6));
        const auto cls = fields::classifyField(typeName, fieldId, isIgnoredPlugin, isAnim, false);
        out.cls = cls;
        if (!cls.supported || cls.isMetadata) {
            out.availability = cls.supported ? "available" : "unsupported-field";
            return out;
        }
        const auto& spec = *cls.spec;
        std::string hwType;
        if (const auto* ps = scene.paramSolidDesc(eid)) hwType = ps->hardwareType;
        const bool gotVal = readNativeParameter(scene, meshes, eid, typeName, spec.key, out.rawValue);
        const bool hasChoices = fields::resolveParamChoices(typeName, spec, hwType, out.choices);
        const bool validType = hasChoices ? valueMatchesEnum(out.rawValue, out.choices) :
                               (spec.kind == fields::ValueKind::Boolean ? out.rawValue.kind == FrameValue::Kind::Bool :
                                spec.kind == fields::ValueKind::Number  ? (out.rawValue.kind == FrameValue::Kind::Double && std::isfinite(out.rawValue.dblVal)) :
                                out.rawValue.kind == FrameValue::Kind::String);
        out.availability = !gotVal ? "missing-value" : validType ? "available" : "invalid-value";
        return out;
    };

    // Write directly into the final response. Count the descriptor and its emitted values.
    // Capture values at the command revision, including metadata. A later
    // command in this batch can rename, animate or remove any of these owners.
    struct FieldRow {
        std::string owner, id;
        FieldObservation observed;
    };
    auto fieldRow = [&scene, observeField](EntityId eid, const std::string& owner, std::string id) {
        FieldRow row{owner, std::move(id), {}};
        auto& obs = row.observed;
        if (!eid.isValid() || !scene.isAlive(eid)) {
            obs.availability = "missing-owner";
            return row;
        }
        obs = observeField(eid, row.id);
        if (obs.cls.isMetadata) {
            const auto sl = scene.toDense(eid);
            if (row.id == "name") reply::assign(obs.rawValue, scene.names()[sl]);
            else reply::assign(obs.rawValue, (scene.flags()[sl] & kEntityVisible) != 0u);
        }
        return row;
    };
    auto describeFields = [state](u64 generation, f64 observedFrame) {
        return [epoch = state->collabDocEpoch, generation, observedFrame](const FieldRow& row, FrameValue& out) {
            using reply::field;
            const auto& obs = row.observed;
            const auto& cls = obs.cls;
            fields::FieldObserveInput obsIn{};
            if (obs.availability == "missing-owner") obsIn.flags |= fields::kObsOwnerMissing;
            else if (obs.availability == "ambiguous-owner") obsIn.flags |= fields::kObsOwnerAmbiguous;
            if (cls.supported) obsIn.flags |= fields::kObsSupported;
            if (cls.isMetadata) obsIn.flags |= fields::kObsIsMetadata;
            if (cls.spec) {
                obsIn.valueKind = static_cast<u32>(cls.spec->kind);
                obsIn.minVal = cls.spec->minVal;
                obsIn.maxVal = cls.spec->maxVal;
                if (cls.spec->flags & fields::kFieldReadWrite) obsIn.flags |= fields::kObsDeclaredRW;
                if (cls.isAnimated) obsIn.flags |= fields::kObsAnimated;
                obsIn.flags |= fields::kObsRuntimeLoaded;
                if (cls.spec->flags & fields::kFieldHasUnit) obsIn.flags |= fields::kObsUnitKnown;
                if (cls.spec->flags & fields::kFieldHasMin) obsIn.flags |= fields::kObsHasMin;
                if (cls.spec->flags & fields::kFieldHasMax) obsIn.flags |= fields::kObsHasMax;
                if (cls.spec->flags & fields::kFieldIsInteger) obsIn.flags |= fields::kObsIsInteger;
                if (obs.availability != "missing-value") obsIn.flags |= fields::kObsValuePresent;
                if (obs.availability == "available") obsIn.flags |= fields::kObsValueValid;
            }
            fields::FieldDescriptorOut desc{};
            fields::planFieldReadBatch(std::span<const fields::FieldObserveInput>(&obsIn, 1u),
                                       std::span<fields::FieldDescriptorOut>(&desc, 1u));
            const auto avail = static_cast<fields::FieldAvailability>(desc.availability);
            out.kind = FrameValue::Kind::Object;
            out.objectVal.clear();
            out.objectVal.reserve(20);
            field(out, "owner", row.owner);
            field(out, "field", row.id);
            if (!desc.schemaAvailable) {
                field(out, "epoch", epoch);
                field(out, "observedFrame", observedFrame);
                const bool missing = (avail == fields::FieldAvailability::MissingOwner ||
                                      avail == fields::FieldAvailability::AmbiguousOwner);
                if (!missing) field(out, "revision", nullptr);
                field(out, "availability", fields::availabilityName(avail));
                if (!missing) field(out, "schemaAvailable", false);
                return;
            }
            field(out, "id", row.id);
            if (cls.isMetadata) {
                const bool name = row.id == "name";
                field(out, "label", name ? "Name" : "Visible");
                field(out, "type", name ? "string" : "boolean");
                field(out, "unit", nullptr);
                field(out, "access", fields::accessName(static_cast<fields::FieldAccess>(desc.access)));
                field(out, "phase", fields::phaseName(static_cast<fields::FieldPhase>(desc.phase)));
                field(out, "value", obs.rawValue);
                field(out, "epoch", epoch);
                field(out, "revision", generation);
            } else {
                const auto& spec = *cls.spec;
                field(out, "label", spec.key);
                field(out, "type", spec.kind == fields::ValueKind::Boolean ? "boolean" :
                                   spec.kind == fields::ValueKind::Number ? "number" : "string");
                if (!obs.choices.empty()) {
                    auto& choices = field(out, "enum", reply::array(obs.choices.size()));
                    for (const auto& choice : obs.choices) reply::item(choices, choice);
                }
                const bool known = desc.unitKnown != 0u;
                if (known) field(out, "unit", spec.unit);
                else field(out, "unit", nullptr);
                field(out, "unitKnown", known);
                field(out, "access", fields::accessName(static_cast<fields::FieldAccess>(desc.access)));
                field(out, "phase", fields::phaseName(static_cast<fields::FieldPhase>(desc.phase)));
                field(out, "epoch", epoch);
                field(out, "observedFrame", observedFrame);
                if (desc.outFlags & (1u << 3)) field(out, "revision", generation);
                else field(out, "revision", nullptr);
                field(out, "schemaAvailable", true);
                field(out, "runtimeLoaded", desc.runtimeLoaded != 0u);
                if (desc.outFlags & (1u << 0)) field(out, "minimum", desc.minVal);
                if (desc.outFlags & (1u << 1)) field(out, "maximum", desc.maxVal);
                if (desc.outFlags & (1u << 2)) field(out, "integer", true);
                const char* wu = fields::writeUnavailableName(static_cast<fields::WriteUnavailableReason>(desc.writeUnavailable));
                if (wu && *wu) field(out, "writeUnavailable", wu);
                if (desc.outFlags & (1u << 4)) field(out, "value", obs.rawValue);
            }
            field(out, "availability", fields::availabilityName(avail));
        };
    };

    bus.registerCommand(
        {"fields.list", "List canonical owner fields, or native typed fields when owner is omitted",
         {{"owner", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, syncCollab, fieldGeneration, fieldRow, describeFields, typedFieldRevision](const CommandArgs& args) -> CommandResult {
            syncCollab();
            if (const auto* owner = CommandBus::getArg<std::string>(args, "owner")) {
                if (!author_rules::isValidHex32(*owner)) {
                    return {false, "Canonical native owner hash required", {}, "INVALID_ARGUMENT"};
                }
                const auto guid = Guid128::fromHex(*owner);
                const EntityId id = guid ? scene.findByGuid(*guid) : EntityId::invalid();
                if (!id.isValid() || !scene.isAlive(id)) {
                    return {false, "Native owner is missing", {}, "NOT_FOUND"};
                }
                const u64 curRev = fieldGeneration();
                const f64 obsFrame = scene.animation().timeline().currentFrame;
                const std::string typeName = canonicalObjectType(scene, id);
                const bool isIgnoredPlugin = pluginAuthoring(scene, id).has_value();

                auto out = reply::object(2);
                reply::field(out, "owner", *owner);
                auto& fieldsOut = reply::field(out, "fields", reply::array());
                const auto describe = describeFields(curRev, obsFrame);
                auto append = [&](std::string fid) {
                    const auto row = fieldRow(id, *owner, std::move(fid));
                    if (row.observed.cls.supported) describe(row, fieldsOut.arrayVal.emplace_back());
                };
                append("name");
                append("visible");
                if (!isIgnoredPlugin) {
                    for (const auto& spec : fields::nativeParamsForType(typeName))
                        append("param:" + std::string(spec.key));
                }
                return CommandResult::data(std::move(out));
            } else {
                Guid128 ownerGuid{};
                if (const auto* id = CommandBus::getArg<EntityId>(args, "entity")) {
                    if (!scene.isAlive(*id)) return {false, "Unknown FrameField owner", {}, "NOT_FOUND"};
                    ownerGuid = scene.guids()[scene.toDense(*id)];
                }
                auto fList = scene.fields().list(ownerGuid);
                std::sort(fList.begin(), fList.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
                const auto revision = typedFieldRevision();
                if (!revision) return {false, "Legacy FrameField CAS revision capacity exhausted"};
                auto out = reply::array(fList.size());
                for (const auto& entry : fList) {
                    auto& row = reply::item(out, reply::object(3));
                    reply::field(row, "name", entry.name);
                    reply::field(row, "kind", entry.kind);
                    reply::field(row, "rev", *revision);
                }
                return CommandResult::data(std::move(out));
            }
        });

    bus.registerCommand(
        {"fields.read", "Read a native metadata/parameter field (Web canonical owner+field or legacy typed name)",
         {{"owner", ArgType::String, false}, {"field", ArgType::String, false},
          {"name", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, syncCollab, fieldGeneration, fieldRow, describeFields, typedFieldRevision](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* owner = CommandBus::getArg<std::string>(args, "owner");
            const auto* field = CommandBus::getArg<std::string>(args, "field");
            if (owner || field) {
                if (!owner || !field) return {false, "Provide both owner and field", {}, "INVALID_ARGUMENT"};
                if (!author_rules::isValidHex32(*owner)) {
                    return {false, "Canonical native owner hash required", {}, "INVALID_ARGUMENT"};
                }
                // Single reads resolve the owner before field classification.
                // Batch reads validate item shape first as a separate contract.
                const auto guid = Guid128::fromHex(*owner);
                const EntityId eid = guid ? scene.findByGuid(*guid) : EntityId::invalid();
                if (!eid.isValid() || !scene.isAlive(eid)) {
                    return {false, "Native owner is missing", {}, "NOT_FOUND"};
                }
                const u64 curRev = fieldGeneration();
                const f64 obsFrame = scene.animation().timeline().currentFrame;
                const auto row = fieldRow(eid, *owner, *field);
                if (!row.observed.cls.supported) return {false, "Unsupported native field", {}, "UNSUPPORTED"};
                FrameValue out;
                describeFields(curRev, obsFrame)(row, out);
                return CommandResult::data(std::move(out));
            }
            const auto* nm = CommandBus::getArg<std::string>(args, "name");
            if (!nm) return {false, "Provide owner+field or name", {}, "INVALID_ARGUMENT"};
            Guid128 ownerG{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*e)) return {false, "Unknown FrameField owner", {}, "NOT_FOUND"};
                ownerG = scene.guids()[scene.toDense(*e)];
            }
            const auto* fe = scene.fields().read(ownerG, *nm);
            if (!fe) return {false, "FrameField not found: " + *nm, {}, "NOT_FOUND"};
            const auto revision = typedFieldRevision();
            if (!revision) return {false, "Legacy FrameField CAS revision capacity exhausted"};
            auto out = reply::object(4);
            reply::field(out, "name", fe->name);
            reply::field(out, "kind", fe->kind);
            reply::field(out, "rev", *revision);
            if (fe->kind == "number") reply::field(out, "value", fe->numVal);
            else if (fe->kind == "bool" || fe->kind == "boolean") reply::field(out, "value", fe->boolVal);
            else reply::field(out, "value", fe->strVal);
            return CommandResult::data(std::move(out));
        });

    bus.registerCommand(
        {"fields.readBatch", "Read ordered native fields in one synchronous epoch observation",
         {{"reads", ArgType::Any, true}, {"epoch", ArgType::String, false}}},
        [&scene, state, syncCollab, fieldGeneration, fieldRow, describeFields](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const ValueArgument readsInput{args, "reads"};
            if (!readsInput) return {false, "Invalid field batch", {}, "INVALID_ARGUMENT"};
            const auto& arr = readsInput.value();
            if (arr.kind != FrameValue::Kind::Array ||
                arr.arrayVal.empty()) {
                return {false, "Invalid field batch", {}, "INVALID_ARGUMENT"};
            }
            for (const auto& item : arr.arrayVal) {
                if (!commandKeys(item, {"owner", "field"})) {
                    return {false, "Invalid field batch item", {}, "INVALID_ARGUMENT"};
                }
                const FrameValue* o = item.findKey("owner");
                const FrameValue* f = item.findKey("field");
                if (!o || o->kind != FrameValue::Kind::String || !author_rules::isValidHex32(o->strVal) ||
                    !f || f->kind != FrameValue::Kind::String || !fields::validateFieldIdUtf8(f->strVal)) {
                    return {false, "Invalid field batch item", {}, "INVALID_ARGUMENT"};
                }
            }
            if (const auto* ep = CommandBus::getArg<std::string>(args, "epoch"); ep && *ep != state->collabDocEpoch) {
                return {false, "Field observation epoch changed", {}, "CONFLICT"};
            }
            const u64 curRev = fieldGeneration();
            const f64 obsFrame = scene.animation().timeline().currentFrame;
            auto out = reply::object(3);
            reply::field(out, "epoch", state->collabDocEpoch);
            reply::field(out, "observedFrame", obsFrame);
            reply::field(out, "items", reply::array());
            std::vector<FieldRow> rows;
            rows.reserve(arr.arrayVal.size());
            for (const auto& item : arr.arrayVal) {
                const auto& owner = item.findKey("owner")->strVal;
                const auto guid = Guid128::fromHex(owner);
                rows.push_back(fieldRow(guid ? scene.findByGuid(*guid) : EntityId::invalid(),
                                        owner, item.findKey("field")->strVal));
            }
            auto result = CommandResult::data(std::move(out));
            result.value->bind(result.value->root, "items", std::move(rows), describeFields(curRev, obsFrame));
            return result;
        });

    bus.registerCommand(
        {"fields.write", "Atomically write native metadata/parameter fields with CAS + 1 Undo (or legacy typed FrameField)",
         {{"writes", ArgType::Any, false}, {"name", ArgType::String, false}, {"kind", ArgType::String, false},
          {"numValue", ArgType::Double, false}, {"boolValue", ArgType::Bool, false},
          {"value", ArgType::String, false}, {"entity", ArgType::EntityId, false},
          {"expectedRevision", ArgType::Int, false}}},
        [&scene, meshes, state, readDouble, syncCollab, observeField, fieldRow, describeFields, typedFieldRevision, fieldGeneration, observeFieldRevisions, valueMatchesEnum](const CommandArgs& args) -> CommandResult {
            syncCollab();
            if (args.contains("writes")) {
                const ValueArgument writesInput{args, "writes"};
                if (!writesInput) return {false, "Invalid field write batch", {}, "INVALID_ARGUMENT"};
                const auto& arr = writesInput.value();
                if (arr.kind != FrameValue::Kind::Array ||
                    arr.arrayVal.empty()) {
                    return {false, "Invalid field write batch", {}, "INVALID_ARGUMENT"};
                }
                struct OwnerBag {
                    Guid128 guid{};
                    std::optional<parametric::ParamSolidDesc> beforeSolid, afterSolid;
                    std::optional<SplinePatchParams> beforePatch, afterPatch;
                    std::optional<cad::UniteParams> beforeUnite, afterUnite;
                    std::optional<plants::PlantParams> beforePlant, afterPlant;
                    std::optional<CameraParams> beforeCamera, afterCamera;
                    std::optional<StockAssetParams> beforeStock, afterStock;
                    std::vector<std::pair<Guid128, std::pair<u32, f64>>> beforeMeshCrease, afterMeshCrease;
                    bool touchedParams = false, touchedMeshCrease = false;
                    bool capturedParams = false;

                    bool changed() const { return touchedParams; }
                    u64 nestedBytes() const {
                        using namespace store_detail;
                        u64 bytes = vectorHeapBytes(beforeMeshCrease) + vectorHeapBytes(afterMeshCrease);
                        if (beforeSolid) bytes += solidHeapBytes(*beforeSolid) + solidHeapBytes(*afterSolid);
                        if (beforePatch) bytes += patchUvHeapBytes(beforePatch->patchUV) + patchUvHeapBytes(afterPatch->patchUV);
                        if (beforePlant) bytes += plantHeapBytes(*beforePlant) + plantHeapBytes(*afterPlant);
                        if (beforeCamera) bytes += cameraHeapBytes(*beforeCamera) + cameraHeapBytes(*afterCamera);
                        if (beforeStock) bytes += stockAssetHeapBytes(*beforeStock) + stockAssetHeapBytes(*afterStock);
                        return bytes;
                    }
                };
                // Borrow the parsed request for the duration of this synchronous command.
                struct WriteRef {
                    EntityId eid;
                    const FrameValue* owner;
                    const FrameValue* field;
                    const FrameValue* value;
                };
                const u64 curRev = fieldGeneration();
                std::vector<fields::FieldWriteCheckRow> checkRows;
                checkRows.reserve(arr.arrayVal.size());
                std::vector<WriteRef> refs;
                refs.reserve(arr.arrayVal.size());
                std::unordered_set<std::string> uniqueTargets;
                std::unordered_map<Guid128, OwnerBag, Guid128Hash> bags;
                std::vector<Guid128> bagOrder;

                auto getBag = [&](const WriteRef& ref) -> OwnerBag& {
                    const EntityId eid = ref.eid;
                    const u32 sl = scene.toDense(eid);
                    const Guid128 guid = scene.guids()[sl];
                    auto [it, inserted] = bags.try_emplace(guid);
                    OwnerBag& b = it->second;
                    if (inserted) {
                        b.guid = guid;
                        bagOrder.push_back(guid);
                    }
                    // Metadata uses the portable PropertyBatch path without snapshotting params.
                    if (!b.capturedParams) {
                        b.capturedParams = true;
                        if (const auto* ps = scene.paramSolidDesc(eid)) { b.beforeSolid = *ps; b.afterSolid = *ps; }
                        if (const auto* sp = scene.splinePatchParams(eid)) { b.beforePatch = *sp; b.afterPatch = *sp; }
                        if (const auto* up = scene.uniteParams(eid)) { b.beforeUnite = *up; b.afterUnite = *up; }
                        if (const auto* pl = scene.plantParams(eid)) { b.beforePlant = *pl; b.afterPlant = *pl; }
                        if (const auto* cp = scene.cameraParams(eid)) { b.beforeCamera = *cp; b.afterCamera = *cp; }
                        if (const auto* sa = scene.stockAssetParams(eid)) { b.beforeStock = *sa; b.afterStock = *sa; }
                    }
                    return b;
                };

                for (const auto& item : arr.arrayVal) {
                    fields::FieldWriteCheckRow row{};
                    if (!commandKeys(item, {"owner", "field", "value", "epoch", "revision"})) {
                        row.flags = fields::kWriteFlagOwnerInvalid;
                        checkRows.push_back(row);
                        continue;
                    }
                    const FrameValue* ow = item.findKey("owner");
                    const FrameValue* fl = item.findKey("field");
                    const FrameValue* vl = item.findKey("value");
                    const FrameValue* ep = item.findKey("epoch");
                    const FrameValue* rv = item.findKey("revision");
                    const bool ownerOk = ow && ow->kind == FrameValue::Kind::String && author_rules::isValidHex32(ow->strVal);
                    const bool fieldOk = fl && fl->kind == FrameValue::Kind::String && fields::validateFieldIdUtf8(fl->strVal);
                    if (!ownerOk) row.flags |= fields::kWriteFlagOwnerInvalid;
                    if (!fieldOk) row.flags |= fields::kWriteFlagFieldInvalid;
                    if (!vl || !ep || ep->kind != FrameValue::Kind::String || !rv || rv->kind != FrameValue::Kind::Double ||
                        std::trunc(rv->dblVal) != rv->dblVal || rv->dblVal < 0.0 || rv->dblVal >= 9007199254740991.0) {
                        row.flags |= fields::kWriteFlagOwnerInvalid;
                        checkRows.push_back(row);
                        continue;
                    }
                    if (ownerOk && fieldOk) {
                        const std::string tkey = ow->strVal + ":" + fl->strVal;
                        if (!uniqueTargets.insert(tkey).second) row.flags |= fields::kWriteFlagDuplicate;
                    }
                    EntityId eid{};
                    if (ownerOk) {
                        if (auto g = Guid128::fromHex(ow->strVal)) eid = scene.findByGuid(*g);
                        if (!eid.isValid() || !scene.isAlive(eid)) row.flags |= fields::kWriteFlagMissingOwner;
                    }
                    if (ownerOk && fieldOk && eid.isValid() && scene.isAlive(eid)) {
                        refs.push_back({eid, ow, fl, vl});
                        const auto obs = observeField(eid, fl->strVal);
                        if (!obs.cls.supported) {
                            row.flags |= fields::kWriteFlagUnsupported;
                        } else {
                            if (obs.cls.isReadWrite) row.flags |= fields::kWriteFlagReadWrite;
                            if (!obs.cls.unavailableReason.empty()) row.flags |= fields::kWriteFlagAnimated;
                            if (ep->strVal == state->collabDocEpoch) row.flags |= fields::kWriteFlagEpochMatch;
                            if (obs.cls.isReadWrite && static_cast<u64>(rv->dblVal) == curRev) row.flags |= fields::kWriteFlagRevisionMatch;
                            if (obs.cls.isMetadata) {
                                row.flags |= fields::kWriteFlagIsMetadata;
                                if (fl->strVal == "name") {
                                    row.flags |= fields::kWriteFlagIsName;
                                    row.valueKind = static_cast<u32>(fields::ValueKind::String);
                                    if (vl->kind == FrameValue::Kind::String) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        if (fields::validateNativeNameUtf8(vl->strVal)) row.flags |= fields::kWriteFlagValueValid;
                                    }
                                } else {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Boolean);
                                    if (vl->kind == FrameValue::Kind::Bool) row.flags |= fields::kWriteFlagTypeOk | fields::kWriteFlagValueValid;
                                }
                            } else {
                                const auto& spec = *obs.cls.spec;
                                if (obs.availability == "available") row.flags |= fields::kWriteFlagValueAvail;
                                if (!obs.choices.empty()) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Enum);
                                    if (vl->kind == FrameValue::Kind::String) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        if (valueMatchesEnum(*vl, obs.choices)) row.flags |= fields::kWriteFlagEnumOk;
                                    }
                                } else if (spec.kind == fields::ValueKind::Number) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Number);
                                    if (vl->kind == FrameValue::Kind::Double && std::isfinite(vl->dblVal)) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        row.numValue = vl->dblVal;
                                    }
                                    if ((spec.flags & fields::kFieldHasMin) != 0u) { row.flags |= fields::kWriteFlagHasMin; row.minVal = spec.minVal; }
                                    if ((spec.flags & fields::kFieldHasMax) != 0u) { row.flags |= fields::kWriteFlagHasMax; row.maxVal = spec.maxVal; }
                                    if ((spec.flags & fields::kFieldIsInteger) != 0u) row.flags |= fields::kWriteFlagIsInteger;
                                } else if (spec.kind == fields::ValueKind::Boolean) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Boolean);
                                    if (vl->kind == FrameValue::Kind::Bool) row.flags |= fields::kWriteFlagTypeOk | fields::kWriteFlagValueValid;
                                } else if (spec.kind == fields::ValueKind::String) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::String);
                                    if (vl->kind == FrameValue::Kind::String) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        if (fields::validateParamStringUtf8(vl->strVal)) row.flags |= fields::kWriteFlagParamStringOk;
                                    }
                                }
                            }
                        }
                    }
                    checkRows.push_back(row);
                }

                u32 failedIdx = 0u;
                const auto verdict = fields::validateWriteBatch(checkRows, failedIdx);
                if (verdict != fields::FieldStatus::Ok) {
                    std::string errMsg = fields::statusErrorMessage(verdict);
                    if (failedIdx < arr.arrayVal.size()) {
                        const auto& fItem = arr.arrayVal[failedIdx];
                        const FrameValue* ow = fItem.findKey("owner");
                        const FrameValue* fl = fItem.findKey("field");
                        const std::string fName = (fl && fl->kind == FrameValue::Kind::String) ? fl->strVal : "";
                        const std::string pKey = fName.starts_with("param:") ? fName.substr(6) : fName;
                        if (verdict == fields::FieldStatus::InvalidArgument && ow && ow->kind == FrameValue::Kind::String &&
                            !author_rules::isValidHex32(ow->strVal)) {
                            errMsg = "Invalid canonical owner hash";
                        } else if (verdict == fields::FieldStatus::TypeMismatch) {
                            errMsg = (fName == "name" || fName == "visible") ? ("Invalid native " + fName) : ("Invalid parameter " + pKey);
                        } else if (verdict == fields::FieldStatus::OutOfRange || verdict == fields::FieldStatus::NotInteger) {
                            errMsg = "Parameter outside declared range: " + pKey;
                        } else if (verdict == fields::FieldStatus::InvalidEnum || verdict == fields::FieldStatus::InvalidParamString) {
                            errMsg = "Invalid parameter " + pKey;
                        }
                    }
                    return {false, errMsg, {}, fields::statusErrorCode(verdict)};
                }
                // Stage only validated rows. In particular, never convert a rejected
                // out-of-range double to u32, even in a temporary owner snapshot.
                // Apply a tree preset before its sibling fields in either input order.
                for (const auto& ref : refs) {
                    if (ref.field->strVal != "param:type" || !scene.plantParams(ref.eid)) continue;
                    OwnerBag& bag = getBag(ref);
                    bag.touchedParams |= setPlantProperty(*bag.afterPlant, "type", *ref.value);
                }

                std::vector<SceneStore::PropertyUpdate> propUpdates;
                for (const auto& ref : refs) {
                    const FrameValue* fl = ref.field;
                    const FrameValue* vl = ref.value;
                    if (fl->strVal == "name" && vl->kind == FrameValue::Kind::String) {
                        propUpdates.push_back({ref.eid, vl->strVal, {}, {}});
                    } else if (fl->strVal == "visible" && vl->kind == FrameValue::Kind::Bool) {
                        propUpdates.push_back({ref.eid, {}, vl->boolVal, {}});
                    } else if (fl->strVal.starts_with("param:")) {
                        OwnerBag& bag = getBag(ref);
                        const std::string_view pName = std::string_view(fl->strVal).substr(6);
                        if (pName == "crease angle") {
                            const f64 target = vl->dblVal;
                            if (bag.afterStock || bag.afterPlant) {
                                f64& authored = bag.afterStock ? bag.afterStock->creaseAngleDeg : bag.afterPlant->creaseAngleDeg;
                                if (authored == target) continue;
                                authored = target;
                                bag.touchedParams = true;
                            }
                            if (!meshes) continue;
                            // Snapshot only angle changes. Other fields must not capture
                            // or rebind generated mesh slots when their history replays.
                            auto capture = [&](EntityId id) {
                                const u32 slot = scene.toDense(id);
                                const u32 mi = scene.meshIndices()[slot];
                                if (mi >= meshes->size() || (*meshes)[mi].creaseAngleDeg == target) return;
                                const Guid128 guid = scene.guids()[slot];
                                bag.beforeMeshCrease.push_back({guid, {mi, (*meshes)[mi].creaseAngleDeg}});
                                bag.afterMeshCrease.push_back({guid, {mi, target}});
                                bag.touchedParams = bag.touchedMeshCrease = true;
                            };
                            if (bag.afterStock) {
                                // subtreeOf already includes the root.
                                for (EntityId id : scene.subtreeOf(ref.eid)) capture(id);
                            } else capture(ref.eid);
                        } else if (bag.afterSolid && bag.afterSolid->shape == SplineShapeType::Cube && vl->kind == FrameValue::Kind::Double) {
                            const f64 mm = (vl->dblVal == 0.0) ? 0.0 : vl->dblVal;
                            const f64 metersVal = mm * 0.001;
                            auto& ns = *bag.afterSolid;
                            if (pName == "size x" && ns.exactSizeX.resolve(ns.sizeX, 1000.0) != mm) {
                                ns.sizeX = metersVal; ns.exactSizeX.record(mm, ns.sizeX); bag.touchedParams = true;
                            } else if (pName == "size y" && ns.exactSizeY.resolve(ns.sizeY, 1000.0) != mm) {
                                ns.sizeY = metersVal; ns.exactSizeY.record(mm, ns.sizeY); bag.touchedParams = true;
                            } else if (pName == "size z" && ns.exactSizeZ.resolve(ns.sizeZ, 1000.0) != mm) {
                                ns.sizeZ = metersVal; ns.exactSizeZ.record(mm, ns.sizeZ); bag.touchedParams = true;
                            }
                        } else if (bag.afterPatch) {
                            auto& np = *bag.afterPatch;
                            if (pName == "mode" && vl->kind == FrameValue::Kind::String) {
                                const auto m = (vl->strVal == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
                                if (np.mode != m) { np.mode = m; bag.touchedParams = true; }
                            } else if (pName == "subdivision" && vl->kind == FrameValue::Kind::Double) {
                                const u32 s = static_cast<u32>(vl->dblVal);
                                if (np.subdiv != s) { np.subdiv = s; bag.touchedParams = true; }
                            } else if (pName == "auto lod" && vl->kind == FrameValue::Kind::Bool) {
                                if (np.autoLod != vl->boolVal) { np.autoLod = vl->boolVal; bag.touchedParams = true; }
                            }
                        } else if (bag.afterUnite) {
                            auto& nu = *bag.afterUnite;
                            if (pName == "resolution" && vl->kind == FrameValue::Kind::Double) {
                                const u32 r = static_cast<u32>(vl->dblVal);
                                if (nu.resolution != r) { nu.resolution = r; bag.touchedParams = true; }
                            } else if (pName == "smoothing" && vl->kind == FrameValue::Kind::Double) {
                                if (nu.smoothingMm != vl->dblVal) { nu.smoothingMm = vl->dblVal; bag.touchedParams = true; }
                            } else if (pName == "optimize" && vl->kind == FrameValue::Kind::Double) {
                                const u32 op = static_cast<u32>(vl->dblVal);
                                if (nu.optimize != op) { nu.optimize = op; bag.touchedParams = true; }
                            } else if (pName == "fast" && vl->kind == FrameValue::Kind::Bool) {
                                if (nu.fast != vl->boolVal) { nu.fast = vl->boolVal; bag.touchedParams = true; }
                            }
                        } else if (bag.afterCamera && pName == "samples" && vl->kind == FrameValue::Kind::Double) {
                            const u32 smp = static_cast<u32>(vl->dblVal);
                            if (bag.afterCamera->samples != smp) { bag.afterCamera->samples = smp; bag.touchedParams = true; }
                        } else if (bag.afterPlant && pName != "type") {
                            bag.touchedParams |= setPlantProperty(*bag.afterPlant, pName, *vl);
                        }
                    }
                }
                // Validate the combined write before touching any owner.
                for (const auto& g : bagOrder) {
                    const auto& b = bags.at(g);
                    if (b.touchedParams && b.afterPlant && !plants::plantExpansionFits(*b.afterPlant))
                        return {false, "Plant exceeds geometry precision or memory capacity", {}, "INVALID_ARGUMENT"};
                    if (b.touchedParams && b.afterUnite && b.afterUnite->resolution != b.beforeUnite->resolution &&
                        !scene.uniteResolutionFits(b.afterUnite->resolution, scene.findByGuid(b.guid)))
                        return {false, "Unite exceeds grid precision or memory capacity", {}, "INVALID_ARGUMENT"};
                    if (b.touchedParams && b.afterPatch && b.afterPatch->mode == SplinePatchMode::Organic &&
                        (b.beforePatch->mode != b.afterPatch->mode || b.beforePatch->subdiv != b.afterPatch->subdiv) &&
                        !scene.organicPatchFits(b.afterPatch->subdiv, scene.findByGuid(b.guid), b.afterPatch->hasPatchUV))
                        return {false, "Organic subdivision exceeds index or memory capacity", {}, "INVALID_ARGUMENT"};
                    if (b.touchedParams && b.afterSolid && b.afterSolid->shape == SplineShapeType::Cube) {
                        for (f64 dimM : {b.afterSolid->sizeX, b.afterSolid->sizeY, b.afterSolid->sizeZ}) {
                            if (!std::isfinite(dimM) || !std::isfinite(static_cast<f32>(dimM))) {
                                return {false, "Dimension parameter exceeds Float32 geometry range", {}, "INVALID_ARGUMENT"};
                            }
                        }
                    }
                }

                size_t changedCount = 0;
                for (const auto& g : bagOrder) if (bags.at(g).changed()) ++changedCount;
                HistoryEntry entry{};
                entry.label = "Fields Write";
                if (!propUpdates.empty()) {
                    if (!scene.applyProperties(propUpdates, entry))
                        return {false, "Invalid native name", {}, "INVALID_ARGUMENT"};
                }
                bool touchedMeshCrease = false;
                if (changedCount) {
                    // Allocate COW mesh slots upfront for any shared crease-angle owners.
                    std::vector<u32> creaseMeshLeases;
                    if (meshes) {
                        for (const auto& g : bagOrder) {
                            auto& b = bags.at(g);
                            for (size_t ci = 0u; ci < b.afterMeshCrease.size(); ++ci) {
                                const EntityId meid = scene.findByGuid(b.afterMeshCrease[ci].first);
                                if (!meid.isValid() || !scene.isAlive(meid)) continue;
                                const u32 curMi = scene.meshIndices()[scene.toDense(meid)];
                                if (curMi >= meshes->size()) continue;
                                // Deleted siblings still own their slots through history.
                                creaseMeshLeases.push_back(curMi);
                                if (isMeshSlotShared(scene, meid, curMi)) {
                                    const u32 newMi = static_cast<u32>(meshes->size());
                                    meshes->push_back((*meshes)[curMi]);
                                    b.afterMeshCrease[ci].second.first = newMi;
                                    creaseMeshLeases.push_back(newMi);
                                }
                            }
                        }
                    }

                    std::vector<OwnerBag> changedBags;
                    changedBags.reserve(changedCount);
                    for (const auto& g : bagOrder) {
                        auto& b = bags.at(g);
                        if (b.changed()) changedBags.push_back(std::move(b));
                    }

                    auto applyBags = [meshes](SceneStore& targetScene, const std::vector<OwnerBag>& items, bool forward) {
                        bool cadDirty = false;
                        for (const auto& b : items) {
                            const EntityId eid = targetScene.findByGuid(b.guid);
                            if (!eid.isValid() || !targetScene.isAlive(eid)) continue;
                            if (b.touchedParams) {
                                if (b.beforeSolid && b.afterSolid) {
                                    targetScene.setParamSolidDesc(eid, forward ? *b.afterSolid : *b.beforeSolid, false);
                                    cadDirty = true;
                                }
                                if (b.beforePatch && b.afterPatch) {
                                    targetScene.setSplinePatchParams(eid, forward ? *b.afterPatch : *b.beforePatch, false);
                                    cadDirty = true;
                                }
                                if (b.beforeUnite && b.afterUnite) {
                                    targetScene.setUniteParams(eid, forward ? *b.afterUnite : *b.beforeUnite, false);
                                    cadDirty = true;
                                }
                                if (b.beforePlant && b.afterPlant) {
                                    targetScene.setPlantParams(eid, forward ? *b.afterPlant : *b.beforePlant, false);
                                    cadDirty = true;
                                }
                                if (b.beforeCamera && b.afterCamera) {
                                    targetScene.setCameraParams(eid, forward ? *b.afterCamera : *b.beforeCamera, false);
                                }
                                if (b.beforeStock && b.afterStock) {
                                    targetScene.setStockAssetParams(eid, forward ? *b.afterStock : *b.beforeStock, false);
                                }
                                if (meshes) {
                                    const auto& vec = forward ? b.afterMeshCrease : b.beforeMeshCrease;
                                    for (size_t ci = 0u; ci < vec.size(); ++ci) {
                                        const auto& [mg, pairVal] = vec[ci];
                                        const u32 targetMi = pairVal.first;
                                        const f64 targetAng = pairVal.second;
                                        if (targetMi >= meshes->size()) continue;
                                        const EntityId meid = targetScene.findByGuid(mg);
                                        if (meid.isValid() && targetScene.isAlive(meid)) {
                                            if (targetScene.meshIndices()[targetScene.toDense(meid)] != targetMi) {
                                                targetScene.setMeshIndex(meid, targetMi, (*meshes)[targetMi].sphere);
                                            }
                                        }
                                        if ((*meshes)[targetMi].creaseAngleDeg != targetAng) {
                                            (*meshes)[targetMi].setPolygonCreaseAngle(targetAng);
                                        }
                                    }
                                }
                            }
                        }
                        if (cadDirty) {
                            targetScene.markCadDirty();
                            if (meshes) {
                                targetScene.publishCad(*meshes);
                            }
                        }
                    };

                    // Both callbacks use one immutable snapshot. The default callback
                    // allowance covers the shared handle, not its vector or nested data.
                    const auto items = std::make_shared<const std::vector<OwnerBag>>(std::move(changedBags));
                    HistoryCustomOp op{};
                    op.approxBytes += store_detail::vectorHeapBytes(*items);
                    for (const auto& b : *items) op.approxBytes += b.nestedBytes();
                    op.meshLeases = std::move(creaseMeshLeases);
                    op.sceneUndoFn = [applyBags, items](SceneStore& self) { applyBags(self, *items, false); };
                    op.sceneRedoFn = [applyBags, items](SceneStore& self) { applyBags(self, *items, true); };
                    for (const auto& b : *items) {
                        if (b.touchedMeshCrease) { touchedMeshCrease = true; break; }
                    }
                    entry.ops.emplace_back(std::move(op));
                    applyBags(scene, *items, true);
                }
                if (!entry.ops.empty()) scene.commitHistory(std::move(entry));
                if (meshes && touchedMeshCrease && observeFieldRevisions() == state->fieldObservedRevisions) {
                    state->fieldObservedReplayRev = scene.historyReplayRevision();
                    ++state->fieldCasGeneration;
                }

                const u64 postRev = fieldGeneration();
                const f64 postFrame = scene.animation().timeline().currentFrame;
                std::vector<FieldRow> rows;
                rows.reserve(refs.size());
                for (const auto& ref : refs)
                    rows.push_back(fieldRow(ref.eid, ref.owner->strVal, ref.field->strVal));
                auto result = CommandResult::data(reply::array());
                result.value->bind(result.value->root, {}, std::move(rows), describeFields(postRev, postFrame));
                return result;
            }

            // Legacy native FrameFieldsStore path (used by native-specific/field-CAS/*)
            const auto* nm = CommandBus::getArg<std::string>(args, "name");
            if (!nm) return {false, "Provide writes array or name"};
            Guid128 ownerG{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*e)) return {false, "Unknown FrameField owner"};
                ownerG = scene.guids()[scene.toDense(*e)];
            }
            FrameFieldEntry fe{};
            fe.name = *nm;
            if (const auto* k = CommandBus::getArg<std::string>(args, "kind")) fe.kind = *k;
            else if (args.contains("numValue")) fe.kind = "number";
            else if (args.contains("boolValue")) fe.kind = "bool";
            else fe.kind = "string";
            if (args.contains("numValue")) fe.numVal = readDouble(args, "numValue", 0.0);
            if (const auto* b = CommandBus::getArg<bool>(args, "boolValue")) fe.boolVal = *b;
            if (const auto* s = CommandBus::getArg<std::string>(args, "value")) fe.strVal = *s;
            if (fe.kind != "number" && fe.kind != "bool" && fe.kind != "boolean" && fe.kind != "string" && fe.kind != "json") {
                return {false, "Unsupported FrameField kind"};
            }
            if (!std::isfinite(fe.numVal)) return {false, "FrameField number must be finite"};
            if (const auto* r = CommandBus::getArg<i64>(args, "expectedRevision");
                r && (*r < 0 || *r > 9007199254740991ll)) {
                return {false, "FrameField expectedRevision must be a nonnegative safe integer"};
            }
            const bool hasExpRev = args.contains("expectedRevision");
            const u64 expRev = CommandBus::getArg<i64>(args, "expectedRevision")
                                   ? static_cast<u64>(std::max<i64>(0, *CommandBus::getArg<i64>(args, "expectedRevision")))
                                   : 0ull;
            const auto* old = scene.fields().read(ownerG, *nm);
            const std::optional<FrameFieldEntry> before = old ? std::optional<FrameFieldEntry>(*old) : std::nullopt;
            const auto currentRevision = typedFieldRevision();
            if (!currentRevision) return {false, "Legacy FrameField CAS revision capacity exhausted"};
            if (hasExpRev && ((expRev == 0ull && before.has_value()) ||
                              (expRev > 0ull && (!before || *currentRevision != expRev)))) {
                return {false, "FrameField CAS revision mismatch"};
            }
            if (before && before->kind == fe.kind && before->numVal == fe.numVal &&
                before->boolVal == fe.boolVal && before->strVal == fe.strVal) return {true, "FrameField unchanged"};
            if (*currentRevision >= 9007199254740991ull) return {false, "Legacy FrameField CAS revision capacity exhausted"};
            std::string err;
            if (!scene.fields().write(ownerG, std::move(fe), 0, &err)) return {false, err};
            typedFieldRevision();
            const FrameFieldEntry after = *scene.fields().read(ownerG, *nm);
            HistoryCustomOp op{};
            op.approxBytes = sizeof(FrameFieldEntry) * 2u + after.name.size() + after.kind.size() + after.strVal.size() +
                             (before ? before->name.size() + before->kind.size() + before->strVal.size() : 0u);
            const SceneStore* origScenePtr = &scene;
            op.sceneUndoFn = [origScenePtr, ownerG, name = *nm, before, typedFieldRevision](SceneStore& self) {
                if (before) self.fields().write(ownerG, *before);
                else self.fields().remove(ownerG, name);
                if (&self == origScenePtr) typedFieldRevision();
            };
            op.sceneRedoFn = [origScenePtr, ownerG, after, typedFieldRevision](SceneStore& self) {
                self.fields().write(ownerG, after);
                if (&self == origScenePtr) typedFieldRevision();
            };
            scene.commitHistory(HistoryEntry{"Write FrameField", {std::move(op)}});
            return {true, "FrameField saved"};
        });

    auto commitAuthorEnvelope = [&scene](Guid128 owner, AuthorEnvelope after) {
        HistoryEntry history{};
        history.label = "Replace AuthorData";
        scene.publishAuthorChange(&history, owner, std::move(after));
        scene.commitHistory(std::move(history));
    };
    auto serializeAuthorEnvelope = [&scene, state, observeField](const std::string& ownerTok, Guid128 ownerGuid,
                                                              bool inspect = false) -> CommandResult {
        const AuthorEnvelope* env = scene.authorData().find(ownerGuid);
        using Kind = hash::FrameValue::Kind;
        const auto observe = [&](const hash::FrameValue& ref) -> std::string_view {
            const auto* unresolved = ref.findKey("unresolved");
            const bool detached = unresolved && unresolved->kind == Kind::Bool && unresolved->boolVal;
            const auto* kind = ref.findKey("kind");
            const auto* owner = ref.findKey("owner");
            if (!kind || kind->kind != Kind::String || !owner || owner->kind != Kind::String)
                return "invalid-reference";
            const bool root = owner->strVal == "scene";
            Guid128 guid{};
            EntityId id = EntityId::invalid();
            if (!root && !detached) {
                const auto parsed = Guid128::fromHex(owner->strVal);
                if (!parsed) return "invalid-reference";
                guid = *parsed;
                id = scene.findByGuid(guid);
            }
            const bool found = id.isValid() && scene.isAlive(id);
            bool present = false;
            if (!detached && (root || found) && kind->strVal == "record") {
                const auto* key = ref.findKey("id");
                const auto* records = guid == ownerGuid ? env : scene.authorData().find(guid);
                present = records && key && key->kind == Kind::String && records->records.contains(key->strVal);
            }
            const auto* status = author::classifyReferenceStatus(detached, root, found, kind->strVal, present);
            if (*status) return status;
            const auto* field = ref.findKey("field");
            return field && field->kind == Kind::String ? observeField(id, field->strVal).availability : "invalid-reference";
        };
        struct Observation {
            std::string_view record;
            size_t index;
            const FrameValue* ref;
            std::string_view status;
        };
        std::vector<Observation> observations;
        auto records = reply::array(env ? env->records.size() : 0);
        std::string error;
        if (env) for (const auto* rec : author::orderedAuthorRecords(*env)) {
            const auto& r = *rec;
            FrameValue data, refs;
            if (!r.rawDataValue.empty()) {
                if (!hash::decodeFrameValue(r.rawDataValue, data))
                    return {false, "Author payload contains an invalid binary value"};
                if (!author::validateAuthorJsonValue(data, error))
                    return {false, "Author payload contains a non-JSON binary value"};
            }
            if (r.kind == "source") {
                data = reply::record({{"language", r.format}, {"text", r.payload}});
            } else if (!r.rawDataValue.empty()) {
                if (r.kind == "opaque") {
                    if (!std::isfinite(r.payloadVersion)) return {false, "Invalid author payload version"};
                    data = author::opaquePayloadFields(r.format, r.payloadVersion, std::move(data));
                }
            } else if (r.format == "application/json") {
                if (!decodeArgumentText(r.payload, data)) return {false, "Legacy author JSON payload is malformed"};
                if (!author::validateAuthorJsonValue(data, error)) return {false, error};
            } else data = FrameValue::makeString(r.payload);
            if (!author::readAuthorRefs(r, refs)) return {false, "Author references contain an invalid binary value"};
            if (!author::validateAuthorJsonValue(refs, error))
                return {false, "Author references contain a non-JSON binary value"};
            if (inspect) for (size_t i = 0; i < refs.arrayVal.size(); ++i) {
                const auto& ref = refs.arrayVal[i];
                if (ref.kind == Kind::Object) observations.push_back({r.id, i, &ref, observe(ref)});
            }
            reply::item(records, author::authorRecordFields(r, r.id, r.kind, std::move(data), std::move(refs)));
        }
        const AuthorEnvelope empty{};
        auto result = CommandResult::fields({{"owner", ownerTok}, {"epoch", state->collabDocEpoch},
            {"data", author::authorEnvelopeFields(env ? *env : empty, std::move(records))}, {"runtime", "managed"}});
        if (inspect) {
            auto& root = result.value->root;
            reply::field(root, "references", reply::array());
            result.value->bind(root, "references", std::move(observations), [](const auto& ref, auto& row) {
                row = reply::record({{"record", ref.record}, {"index", ref.index}, {"ref", *ref.ref}, {"status", ref.status}});
            });
        }
        return result;
    };

    auto resolveAuthorOwnerStrict = [resolveOwnerEntity](const std::string& ow, EntityId& outId, Guid128& outGuid, bool& outIsScene) -> CommandResult {
        if (!author_rules::isValidOwnerRef(ow)) {
            return {false, "Invalid author owner", {}, "INVALID_ARGUMENT"};
        }
        if (!resolveOwnerEntity(ow, outId, outGuid, outIsScene)) {
            return {false, "Native owner is missing", {}, "NOT_FOUND"};
        }
        return {true, ""};
    };

    bus.registerCommand(
        {"authorData.get", "Read inert scene/object author records without activating plugins",
         {{"owner", ArgType::String, true}}},
        [state, syncCollab, resolveAuthorOwnerStrict, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (auto chk = resolveAuthorOwnerStrict(ow, eid, guid, isScene); !chk.ok) return chk;
            return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
        });

    bus.registerCommand(
        {"authorData.inspect", "Inspect inert author records and typed reference availability",
         {{"owner", ArgType::String, true}}},
        [syncCollab, resolveAuthorOwnerStrict, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (auto chk = resolveAuthorOwnerStrict(ow, eid, guid, isScene); !chk.ok) return chk;
            return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid, true);
        });

    bus.registerCommand(
        {"authorData.replace", "Atomically replace author records with CAS + 1 Undo (or legacy single record replace)",
         {{"owner", ArgType::String, false}, {"expected", ArgType::Any, false}, {"records", ArgType::Any, false},
          {"id", ArgType::String, false}, {"payload", ArgType::String, false},
          {"kind", ArgType::String, false}, {"format", ArgType::String, false},
          {"entity", ArgType::EntityId, false}, {"expectedRevision", ArgType::Int, false}}},
        [&scene, state, syncCollab, resolveAuthorOwnerStrict, serializeAuthorEnvelope,
         commitAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const AuthorEnvelope emptyEnvelope{};
            const auto* owStr   = CommandBus::getArg<std::string>(args, "owner");
            const ValueArgument expectedInput{args, "expected"};
            const ValueArgument recordsInput{args, "records"};
            if (owStr && expectedInput && recordsInput) {
                EntityId eid{};
                Guid128 guid{};
                bool isScene = false;
                if (auto chk = resolveAuthorOwnerStrict(*owStr, eid, guid, isScene); !chk.ok) return chk;
                const auto& expJ = expectedInput.value();
                auto* records = recordsInput.request();
                if (expJ.kind != FrameValue::Kind::Object ||
                    !commandKeys(expJ, {"epoch", "revision"})) {
                    return {false, "expected must be an object with epoch and revision", {}, "INVALID_ARGUMENT"};
                }
                const FrameValue* ep = expJ.findKey("epoch");
                const FrameValue* rv = expJ.findKey("revision");
                if (!ep || ep->kind != FrameValue::Kind::String || !rv || rv->kind != FrameValue::Kind::Double ||
                    std::trunc(rv->dblVal) != rv->dblVal || rv->dblVal < 0.0 || rv->dblVal >= 9007199254740991.0) {
                    return {false, "expected requires string epoch and integer revision", {}, "INVALID_ARGUMENT"};
                }
                if (!records || records->kind != FrameValue::Kind::Array) {
                    return {false, "records must be an array", {}, "INVALID_ARGUMENT"};
                }
                const AuthorEnvelope* curPtr = scene.authorData().find(guid);
                const AuthorEnvelope& beforeEnv = curPtr ? *curPtr : emptyEnvelope;
                const hash::FrameValue prevFv = author::authorEnvelopeValue(beforeEnv);
                normalizeAuthorNumbers(*records);
                const auto plan = author::planAuthorReplace(
                    prevFv, {}, state->collabDocEpoch, ep->strVal,
                    static_cast<u64>(rv->dblVal), *records);
                if (plan.status != author::AuthorStatus::Ok) {
                    const char* code = author::statusErrorCode(plan.status);
                    return {false, plan.error, {}, code ? code : "INVALID_ARGUMENT"};
                }
                if (!plan.changed) return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
                AuthorEnvelope afterEnv = author::authorEnvelopeFromValue(plan.nextEnvelope);
                std::string validationError;
                if (const auto status = author::preflightAuthorLedger(scene.authorData(), guid, &afterEnv, {}, validationError);
                    status != author::AuthorStatus::Ok) return {false, validationError, {}, author::statusErrorCode(status)};
                commitAuthorEnvelope(guid, std::move(afterEnv));
                return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
            }

            // Legacy single-record replace path (command_bus.cpp compatibility)
            const auto* rid = CommandBus::getArg<std::string>(args, "id");
            const auto* rpl = CommandBus::getArg<std::string>(args, "payload");
            if (!rid || !rpl) return {false, "Provide owner+expected+records or id+payload"};
            Guid128 ownerG{};
            if (const auto* eid = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*eid)) return {false, "Unknown authorData owner"};
                ownerG = scene.guids()[scene.toDense(*eid)];
            }
            AuthorRecord rec{};
            rec.id      = *rid;
            rec.payload = *rpl;
            if (const auto* k = CommandBus::getArg<std::string>(args, "kind")) rec.kind = *k;
            if (const auto* f = CommandBus::getArg<std::string>(args, "format")) rec.format = *f;
            if (rec.format == "application/json") {
                FrameValue legacyPayload{};
                std::string error;
                if (!decodeArgumentText(rec.payload, legacyPayload)) return {false, "Legacy author JSON payload is malformed"};
                if (!validAuthorValue(legacyPayload, error)) return {false, error};
            }
            const auto* expRevArg = CommandBus::getArg<i64>(args, "expectedRevision");
            if (expRevArg && *expRevArg < 0) {
                return {false, "AuthorData expectedRevision must be nonnegative"};
            }
            const auto* before = scene.authorData().find(ownerG);
            const AuthorEnvelope& beforeEnv = before ? *before : emptyEnvelope;
            if (expRevArg && static_cast<u64>(*expRevArg) != beforeEnv.revision) return {false, "CAS revision mismatch"};
            if (!author_rules::isValidAuthorRecordId(rec.id)) return {false, "Invalid authorData record id"};
            if (beforeEnv.retired.contains(rec.id)) {
                return {false, "Record id is permanently retired in this document"};
            }
            const auto old = beforeEnv.records.find(rec.id);
            if (old != beforeEnv.records.end() && old->second.kind == rec.kind && old->second.format == rec.format && old->second.payload == rec.payload) {
                return {true, "AuthorData unchanged"};
            }
            AuthorEnvelope afterEnv = beforeEnv;
            rec.ordinal = afterEnv.ordinalForWrite(rec.id);
            rec.revision = ++afterEnv.revision;
            afterEnv.records[rec.id] = std::move(rec);
            std::string err;
            if (const auto status = author::preflightAuthorTransition(beforeEnv, afterEnv, err);
                status != author::AuthorStatus::Ok) return {false, err, {}, author::statusErrorCode(status)};
            if (const auto status = author::preflightAuthorLedger(scene.authorData(), ownerG, &afterEnv, {}, err);
                status != author::AuthorStatus::Ok) return {false, err, {}, author::statusErrorCode(status)};
            commitAuthorEnvelope(ownerG, std::move(afterEnv));
            return {true, "AuthorData saved"};
        });

    // =========================================================================
    // 14. Scene Control Programs (`programs.*` — single canonical registration)
    // =========================================================================
    auto hasAnyProgram = [&scene]() -> bool {
        for (const auto& [_, env] : scene.authorData().all()) {
            for (const auto& [__, rec] : env.records) {
                if (rec.kind == "opaque" && rec.format == "frame.scene-control") return true;
            }
        }
        return false;
    };
    auto hostPrograms = [state]() -> const HostProgramRuntime* {
        const auto* rt = state->viewport.programs.get();
        return (rt && rt->isAvailable && rt->isAvailable()) ? rt : nullptr;
    };

    bus.registerCommand(
        {"programs.describe", "Describe Scene Control execution and native host capabilities without running source", {}},
        [hostPrograms](const CommandArgs&) -> CommandResult {
            if (const auto* rt = hostPrograms()) {
                const bool inlineMode = rt->isPlayerInline && rt->isPlayerInline();
                const bool winVis = rt->isWindowVisible && rt->isWindowVisible();
                const u32 panels = rt->mountedPanelCount ? rt->mountedPanelCount() : 0u;
                const auto modes = [] { return reply::list(std::array{"auto", "overlay", "window"}); };
                const auto contexts = [] { return reply::list(std::array{"main", "named-worker"}); };
                return CommandResult::fields({{"format", "frame.scene-control"}, {"version", 1},
                    {"capabilities", reply::record({{"version", 1}, {"contexts", contexts()}, {"arbitraryJavaScript", true},
                        {"sandboxed", false}, {"mainDOM", true}, {"coreAccess", true}, {"managedResources", true},
                        {"jobExecution", true}, {"structuredCloneMessaging", true}, {"panel", true}, {"surfaces", true},
                        {"surfaceModes", modes()}, {"multipleOverlays", true}, {"multipleWindows", true}, {"fullscreen", true},
                        {"customAttributes", false}, {"fieldSubscriptions", true}, {"frameLifecycle", true}, {"testCopies", false}})},
                    {"player", reply::record({{"active", inlineMode}, {"inlineMode", inlineMode},
                        {"export", "scene.export (.exe, .html)"}})},
                    {"declarative", reply::record({{"available", true}, {"widgets", reply::list(std::array{"slider", "toggle", "button"})}})},
                    {"managed", reply::record({{"available", true}, {"runtime", "webview2"}, {"lazy", true},
                        {"contexts", contexts()}, {"portableApi", "ctx.api.call / transform.setLiveBatch"}})},
                    {"panel", reply::record({{"available", true}, {"open", winVis},
                        {"panels", panels},
                        {"register", R"(ctx.control.register(mount, {id, mode: "auto"|"overlay"|"window", anchor, x, y, right, bottom, width, height, zIndex, visible, title, resizable, background, defaultNavigation}))"}})},
                    {"surfaces", reply::record({{"available", true}, {"modes", modes()}, {"multipleOverlays", true},
                        {"multipleWindows", true}, {"fullscreen", true}, {"command", "programs.surfaces"}})},
                    {"subscriptions", reply::record({{"subscribe", "ctx.subscribe(filter, handler) -> unsubscribe"},
                        {"payload", "{ type, reason, revision, frame, playing, history, objects, poses, fields }"}})},
                    {"lifecycle", reply::record({{"hooks", "ctx.lifecycle.{onHistory, onBeforeSave, onFrame}(fn) or activate return hooks"}})},
                    {"sourceExecution", true}});
            }
            return CommandResult::fields({{"format", "frame.scene-control"}, {"version", 1},
                {"declarative", reply::record({{"available", true}, {"widgets", reply::list(std::array{"slider", "toggle", "button"})}})},
                {"managed", reply::record({{"available", false}, {"reason", "No JavaScript/Worker runtime is attached"}})},
                {"panel", reply::record({{"available", false}})}, {"surfaces", reply::record({{"available", false}})},
                {"sourceExecution", false}});
        });

    std::vector<CommandParamSchema> surfaceParams = {{"action", ArgType::String, false}, {"id", ArgType::String, false},
          {"mode", ArgType::String, false}, {"anchor", ArgType::String, false},
          {"x", ArgType::Any, false}, {"y", ArgType::Any, false}, {"right", ArgType::Any, false}, {"bottom", ArgType::Any, false},
          {"width", ArgType::Any, false}, {"height", ArgType::Any, false},
          {"minWidth", ArgType::Any, false}, {"minHeight", ArgType::Any, false},
          {"maxWidth", ArgType::Any, false}, {"maxHeight", ArgType::Any, false},
          {"zIndex", ArgType::Any, false}, {"visible", ArgType::Bool, false},
          {"title", ArgType::String, false}, {"resizable", ArgType::Bool, false}, {"background", ArgType::String, false}};

    bus.registerCommand(
        {"programs.panel", "Inspect, open, focus, close or configure Scene Control panel or surface", surfaceParams},
        [hostPrograms](const CommandArgs& args) -> CommandResult {
            const auto* actP = CommandBus::getArg<std::string>(args, "action");
            const std::string act = (actP && !actP->empty()) ? *actP : "inspect";
            const auto* idP = CommandBus::getArg<std::string>(args, "id");
            std::string cmdErr;
            if (scene_control::validateControlCommand("panel", act, idP && !idP->empty(), cmdErr) !=
                scene_control::ControlStatus::Ok) {
                return {false, cmdErr};
            }
            const auto* rt = hostPrograms();
            if (!rt) {
                if (act == "inspect")
                    return CommandResult::fields({{"available", false}, {"open", false}, {"panels", 0}, {"mode", "auto"},
                        {"fullscreen", false}, {"surfaces", reply::array()}, {"reason", "No Scene Control panel host is attached"}});
                return {false, "UNAVAILABLE: No Scene Control panel host is attached"};
            }
            const bool hasPatch = args.size() > static_cast<size_t>(actP != nullptr) + (idP != nullptr);
            if (!idP && !hasPatch) {
                if (act == "open" || act == "focus") {
                    if (!rt->openDefaultWindow || !rt->openDefaultWindow()) {
                        return {false, "Failed to open WebView2 Scene Control window"};
                    }
                } else if (act == "close") {
                    if (rt->closeDefaultWindow) rt->closeDefaultWindow();
                }
                if (!rt->isStarted || !rt->isStarted()) {
                    return CommandResult::fields({{"available", true},
                        {"open", rt->isWindowVisible && rt->isWindowVisible()},
                        {"panels", rt->mountedPanelCount ? rt->mountedPanelCount() : 0u},
                        {"mode", "auto"},
                        {"fullscreen", rt->isFullscreen && rt->isFullscreen()},
                        {"surfaces", reply::array()}, {"runtimeReady", false}});
                }
            }
            if (!rt->ensureLiveRuntime || !rt->ensureLiveRuntime() || !rt->requestCommand) {
                return {false, "WebView2 runtime unavailable"};
            }
            return rt->requestCommand("panel", args, 6000u);
        });

    surfaceParams.insert(surfaceParams.begin() + 2, {"enabled", ArgType::Bool, false});
    bus.registerCommand(
        {"programs.surfaces", "Manage unlimited Scene Control inline overlays and external windows", std::move(surfaceParams)},
        [hostPrograms](const CommandArgs& args) -> CommandResult {
            const auto* actP = CommandBus::getArg<std::string>(args, "action");
            const std::string act = (actP && !actP->empty()) ? *actP : "list";
            const auto* idP = CommandBus::getArg<std::string>(args, "id");
            const auto* rt = hostPrograms();
            if (!rt) {
                if (act == "list")
                    return CommandResult::fields({{"available", false}, {"fullscreen", false}, {"surfaces", reply::array()},
                        {"reason", "No Scene Control panel host is attached"}});
                if (act == "inspect")
                    return CommandResult::fields({{"available", false}, {"open", false}, {"panels", 0},
                        {"mode", "auto"}, {"fullscreen", false}, {"surfaces", reply::array()}});
                if (act != "open" && act != "focus" && act != "close" && act != "update" && act != "remove" && act != "fullscreen")
                    return {false, "Unsupported surface action: " + act};
                return {false, "UNAVAILABLE: No Scene Control panel host is attached"};
            }
            std::string cmdErr;
            if (scene_control::validateControlCommand("surfaces", act, idP && !idP->empty(), cmdErr) !=
                scene_control::ControlStatus::Ok) {
                return {false, cmdErr};
            }
            if (act == "fullscreen") {
                if (const auto* en = CommandBus::getArg<bool>(args, "enabled"); en && rt->setFullscreen) {
                    rt->setFullscreen(*en);
                }
                return CommandResult::fields({{"fullscreen", rt->isFullscreen && rt->isFullscreen()}});
            }
            if (!rt->isStarted || !rt->isStarted()) {
                if (act == "list") {
                    return CommandResult::fields({{"fullscreen", rt->isFullscreen && rt->isFullscreen()}, {"surfaces", reply::array()}});
                }
                if (act == "inspect") {
                    if (idP && !idP->empty()) return CommandResult::data({});
                    return CommandResult::fields({{"open", false}, {"panels", 0}, {"mode", "auto"},
                        {"fullscreen", rt->isFullscreen && rt->isFullscreen()}, {"surfaces", reply::array()}});
                }
                if (act == "remove") {
                    return CommandResult::fields({{"id", *idP}, {"removed", false}});
                }
                return {false, "Unknown Scene Control surface: " + *idP};
            }
            if (!rt->ensureLiveRuntime || !rt->ensureLiveRuntime() || !rt->requestCommand) {
                return {false, "WebView2 runtime unavailable"};
            }
            return rt->requestCommand("surfaces", args, 6000u);
        });

    auto makeProgramHandler = [hostPrograms, hasAnyProgram](std::string_view op, u32 timeoutMs) {
        return [hostPrograms, hasAnyProgram, op, timeoutMs](const CommandArgs& args) -> CommandResult {
            const auto* rt = hostPrograms();
            if (!rt) {
                if (op == "status") {
                    return CommandResult::fields({{"available", false}, {"runtime", "unavailable"},
                        {"instances", reply::array()}, {"contexts", reply::array()},
                        {"reason", "No JavaScript/Worker runtime is attached"}});
                }
                return {false, "UNAVAILABLE: Managed Scene Control requires an attached JavaScript/Worker runtime; persisted source remains inert"};
            }
            const bool started = rt->isStarted && rt->isStarted();
            if (op == "status" && !started && !hasAnyProgram()) {
                return rt->idleStatus ? rt->idleStatus() : CommandResult::fields({{"available", true}, {"runtime", "webview2"},
                    {"ready", false}, {"open", false}, {"panels", 0}, {"instances", reply::array()}, {"contexts", reply::array()}});
            }
            if (op == "job" || op == "terminateContext") {
                if (!started) return {false, "Scene Control runtime is not started"};
            } else if (!rt->ensureLiveRuntime || !rt->ensureLiveRuntime()) {
                return {false, "WebView2 runtime unavailable"};
            }
            if (!rt->requestCommand) return {false, "WebView2 runtime unavailable"};
            return rt->requestCommand(op, args, timeoutMs);
        };
    };

    bus.registerCommand(
        {"programs.status", "Inspect managed Scene Control runtime availability without executing source",
         {{"owner", ArgType::String, false}, {"id", ArgType::String, false}}}, makeProgramHandler("status", 6000u));
    bus.registerCommand(
        {"programs.start", "Managed Scene Control lifecycle (requires an attached JavaScript/Worker runtime)",
         {{"owner", ArgType::String, true}, {"id", ArgType::String, true}}}, makeProgramHandler("start", 8000u));
    bus.registerCommand(
        {"programs.stop", "Managed Scene Control lifecycle (requires an attached JavaScript/Worker runtime)",
         {{"owner", ArgType::String, true}, {"id", ArgType::String, true}}}, makeProgramHandler("stop", 8000u));
    bus.registerCommand(
        {"programs.restart", "Managed Scene Control lifecycle (requires an attached JavaScript/Worker runtime)",
         {{"owner", ArgType::String, true}, {"id", ArgType::String, true}}}, makeProgramHandler("restart", 8000u));
    bus.registerCommand(
        {"programs.invoke", "Invoke a managed program method (requires an attached JavaScript/Worker runtime)",
         {{"owner", ArgType::String, true}, {"id", ArgType::String, true},
          {"method", ArgType::String, true}, {"args", ArgType::Any, false}}}, makeProgramHandler("invoke", 8000u));
    bus.registerCommand(
        {"programs.job", "Read a managed program job (requires an attached JavaScript/Worker runtime)",
         {{"jobId", ArgType::String, true}}}, makeProgramHandler("job", 5000u));
    bus.registerCommand(
        {"programs.terminateContext", "Terminate a managed Worker (requires an attached JavaScript/Worker runtime)",
         {{"context", ArgType::String, true}}}, makeProgramHandler("terminateContext", 5000u));
}

} // namespace frame::editor::ai_detail
