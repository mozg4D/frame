#include "frame_ai_internal.hpp"
#include "editor/author_contract.hpp"
#include "editor/fields_contract.hpp"
#include "scene/scene_store_internal.hpp"

namespace frame::editor::ai_detail {

namespace {

std::ostream& operator<<(std::ostream& out, const CollabFailure& error) {
    return out << "{\"code\":" << jsonEscapeStr(error.code) << ",\"message\":" << jsonEscapeStr(error.message) << "}";
}

// Only an authorized poll projects event details onto the wire.
void writeEvent(std::ostream& out, const CollabEvent& ev) {
    using Event = CollabEvent;
    const auto list = [&](const std::vector<std::string>& items) {
        out << '[';
        for (size_t i = 0; i < items.size(); ++i) {
            if (i) out << ',';
            out << jsonEscapeStr(items[i]);
        }
        out << ']';
    };
    std::visit([&](const auto& data) {
        using T = std::remove_cvref_t<decltype(data)>;
        if constexpr (std::is_same_v<T, Event::Command>) {
            out << ",\"name\":" << jsonEscapeStr(data.name) << ",\"requestId\":"
                << (ev.sessionId.empty() ? "null" : jsonEscapeStr(data.request)) << ",\"targets\":";
            list(data.targets);
            if (ev.sessionId.empty()) out << ",\"session\":null";
            if (!data.code.empty()) out << ",\"code\":" << jsonEscapeStr(data.code);
        } else if constexpr (std::is_same_v<T, Event::Participant>) {
            out << ",\"name\":" << jsonEscapeStr(data.name) << ",\"task\":" << jsonEscapeStr(data.task);
        } else if constexpr (std::is_same_v<T, Event::Departure>) {
            out << ",\"reason\":" << jsonEscapeStr(data.reason);
        } else if constexpr (std::is_same_v<T, Event::Replaced>) {
            out << ",\"releasedClaims\":" << data.released;
        } else if constexpr (std::is_same_v<T, Event::Observed>) {
            out << ",\"epoch\":" << jsonEscapeStr(data.epoch) << ",\"revision\":" << data.revision;
        } else if constexpr (std::is_same_v<T, Event::Claimed>) {
            out << ",\"claim\":" << jsonEscapeStr(data.id) << ",\"rootCount\":" << data.count << ",\"roots\":";
            list(data.roots);
            out << ",\"task\":" << jsonEscapeStr(data.task);
        } else if constexpr (std::is_same_v<T, Event::Released>) {
            out << ",\"count\":" << data.count << ",\"claims\":";
            list(data.claims);
        } else if constexpr (std::is_same_v<T, Event::Message>) {
            out << ",\"to\":" << (ev.toSessionId.empty() ? "null" : jsonEscapeStr(ev.toSessionId))
                << ",\"text\":" << jsonEscapeStr(data.text);
        } else {
            static_assert(std::is_same_v<T, Event::Request>);
            out << ",\"requestId\":" << jsonEscapeStr(data.id) << ",\"name\":" << jsonEscapeStr(data.name);
            if (data.error) out << ",\"error\":" << *data.error;
            else if (ev.type == "request.complete") out << ",\"error\":null";
        }
    }, ev.detail);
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
        state->collabEvents.push_back(std::move(ev));
        if (state->collabEvents.size() > 2048u) state->collabEvents.pop_front();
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
    auto collabStatePrefix = [state]() -> std::string {
        std::ostringstream o;
        o << "\"stream\":" << jsonEscapeStr(state->collabStreamId)
          << ",\"cursor\":" << state->collabEventCursor
          << ",\"document\":{\"id\":" << jsonEscapeStr(state->collabDocId)
          << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
          << ",\"revision\":" << state->fieldCasGeneration << ",\"ready\":true}"
          << ",\"policy\":{\"defaultTTLSeconds\":1800,\"eventHistory\":2048,\"resultHistory\":128,"
             "\"resultBytes\":4194304,\"singleResultBytes\":262144,\"advisory\":true}";
        return o.str();
    };
    auto formatParticipant = [](const CollabSession& s) -> std::string {
        std::ostringstream o;
        o << "{\"id\":" << jsonEscapeStr(s.id)
          << ",\"name\":" << jsonEscapeStr(s.name)
          << ",\"task\":" << jsonEscapeStr(s.task)
          << ",\"lastSeenAt\":" << s.lastSeenMs
          << ",\"expiresAt\":" << s.expiresAtMs
          << ",\"pending\":" << s.pending << "}";
        return o.str();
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
    auto formatClaim = [ownerHashExists](const CollabClaim& c) -> std::string {
        std::ostringstream o;
        o << "{\"id\":" << jsonEscapeStr(c.id)
          << ",\"session\":" << jsonEscapeStr(c.sessionId)
          << ",\"roots\":[";
        for (size_t i = 0; i < c.roots.size(); ++i) {
            if (i > 0) o << ",";
            o << jsonEscapeStr(c.roots[i]);
        }
        o << "],\"descendants\":" << (c.descendants ? "true" : "false")
          << ",\"task\":" << jsonEscapeStr(c.task)
          << ",\"createdAt\":" << c.createdAtMs
          << ",\"missing\":[";
        bool firstM = true;
        for (const auto& r : c.roots) {
            if (r != "scene" && !ownerHashExists(r)) {
                if (!firstM) o << ",";
                firstM = false;
                o << jsonEscapeStr(r);
            }
        }
        o << "]}";
        return o.str();
    };
    auto formatReceipt = [](const CollabRequestRecord& r, const std::string& sid, const std::string& reqId, bool includeResult, size_t* payloadBytes = nullptr) -> std::string {
        std::ostringstream o;
        o << "{\"session\":" << jsonEscapeStr(sid)
          << ",\"requestId\":" << jsonEscapeStr(reqId)
          << ",\"name\":" << jsonEscapeStr(r.name)
          << ",\"document\":" << jsonEscapeStr(r.documentId)
          << ",\"finalDocument\":" << jsonEscapeStr(r.finalDocumentId.empty() ? r.documentId : r.finalDocumentId)
          << ",\"state\":" << (!r.error ? "\"complete\"" : "\"failed\"")
          << ",\"startedAt\":" << r.startedAtMs
          << ",\"finishedAt\":" << r.finishedAtMs
          << ",\"resultAvailable\":" << (r.resultAvailable ? "true" : "false");
        if (r.error) {
            const auto start = o.tellp();
            o << ",\"error\":" << *r.error;
            if (payloadBytes) *payloadBytes = static_cast<size_t>(o.tellp() - start) + 1;
        } else if (includeResult && r.resultAvailable) {
            o << ",\"result\":" << (r.resultJson.empty() ? "null" : std::string_view(r.resultJson));
        }
        o << "}";
        return std::move(o).str();
    };
    auto retainResult = [state](CollabSession& session, CollabRequestRecord& record) {
        if (record.payloadBytes <= 262144u) {
            state->collabResults.emplace_back(&session, &record);
            state->collabResultBytes += record.payloadBytes;
        } else {
            record.resultAvailable = false;
            std::string{}.swap(record.resultJson);
        }
        while (state->collabResults.size() > 128u || state->collabResultBytes > 4194304u) {
            auto* old = state->collabResults.front().second;
            state->collabResults.pop_front();
            state->collabResultBytes -= old->payloadBytes;
            old->resultAvailable = false;
            std::string{}.swap(old->resultJson);
        }
    };

    const auto validText = [](std::string_view value, size_t limit, bool allowBlank = false) {
        const auto length = wellFormedUtf16Length(value);
        return length && *length <= limit && (allowBlank || !SceneDocStore::isWhitespaceOnly(value));
    };
    // Direct bus clients supply a serialized JSON array for this Any parameter.
    // Neither a malformed filter nor a non-string item may widen a claim.
    const auto readRoots = [ownerHashExists, normalizeOwnerToken](const CommandArgs& args, CollabClaim& out,
                                                                   bool distinct) -> CommandResult {
        const ValueArgument raw{args, "ids"};
        const auto& list = raw.value();
        if (!raw || list.kind != FrameValue::Kind::Array ||
            list.arrayVal.empty() || list.arrayVal.size() > 1000u)
            return {false, "Provide 1..1000 native hashes or scene", {}, "INVALID_ARGUMENT"};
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
    const auto claimHint = [](const std::vector<std::string>& values) {
        return std::vector<std::string>(values.begin(), values.begin() + std::min<size_t>(16, values.size()));
    };

    bus.registerCommand(
        {"collab.join", std::string(publicCommand("collab.join")->description),
         {{"name", ArgType::String, true}, {"task", ArgType::String, false}, {"ttlSeconds", ArgType::Int, false}}},
        [&scene, state, readDouble, nowMs, syncCollab, emitCollabEvent, collabStatePrefix, formatParticipant, validText](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& name = *CommandBus::getArg<std::string>(args, "name");
            if (!validText(name, 256u)) return {false, "name must be 1..256 chars", {}, "INVALID_ARGUMENT"};
            const std::string task = CommandBus::getArg<std::string>(args, "task") ? *CommandBus::getArg<std::string>(args, "task") : "";
            if (!validText(task, 4096u, true)) return {false, "Invalid task", {}, "INVALID_ARGUMENT"};
            const i64 ttl = static_cast<i64>(std::llround(readDouble(args, "ttlSeconds", 1800.0)));
            if (ttl < 1 || ttl > 86400) return {false, "ttlSeconds must be 1..86400", {}, "INVALID_ARGUMENT"};
            CollabSession s{};
            s.id          = scene.allocateFreshGuid().toHex();
            s.name        = name;
            s.task        = task;
            s.ttlSeconds  = static_cast<u32>(ttl);
            s.lastSeenMs  = nowMs();
            s.expiresAtMs = s.lastSeenMs + static_cast<i64>(s.ttlSeconds) * 1000ll;
            const std::string sid = s.id;
            state->collabSessions[sid] = s;
            state->collabSessionOrder.push_back(sid);
            emitCollabEvent("participant.joined", sid, "", CollabEvent::Participant{s.name, s.task});
            return {true, "{" + collabStatePrefix() + ",\"participant\":" + formatParticipant(s) + "}"};
        });

    bus.registerCommand(
        {"collab.update", std::string(publicCommand("collab.update")->description),
         {{"session", ArgType::String, true}, {"name", ArgType::String, false},
          {"task", ArgType::String, false}, {"ttlSeconds", ArgType::Int, false}}},
        [state, readDouble, nowMs, syncCollab, emitCollabEvent, collabStatePrefix, formatParticipant, validText](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto it = state->collabSessions.find(sid);
            if (it == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            auto& s = it->second;
            // Validate all fields BEFORE mutating participant presence (P04)!
            const auto* nArg = CommandBus::getArg<std::string>(args, "name");
            if (nArg && !validText(*nArg, 256u)) {
                return {false, "invalid name", {}, "INVALID_ARGUMENT"};
            }
            const auto* task = CommandBus::getArg<std::string>(args, "task");
            if (task && !validText(*task, 4096u, true)) return {false, "Invalid task", {}, "INVALID_ARGUMENT"};
            i64 newTtl = static_cast<i64>(s.ttlSeconds);
            if (args.contains("ttlSeconds")) {
                newTtl = static_cast<i64>(std::llround(readDouble(args, "ttlSeconds", 1800.0)));
                if (newTtl < 1 || newTtl > 86400) return {false, "ttlSeconds out of range", {}, "INVALID_ARGUMENT"};
            }
            if (nArg) s.name = *nArg;
            if (task) s.task = *task;
            if (args.contains("ttlSeconds")) s.ttlSeconds = static_cast<u32>(newTtl);
            s.lastSeenMs  = nowMs();
            s.expiresAtMs = s.lastSeenMs + static_cast<i64>(s.ttlSeconds) * 1000ll;
            emitCollabEvent("participant.updated", sid, "", CollabEvent::Participant{s.name, s.task});
            return {true, "{" + collabStatePrefix() + ",\"participant\":" + formatParticipant(s) + "}"};
        });

    bus.registerCommand(
        {"collab.leave", std::string(publicCommand("collab.leave")->description),
         {{"session", ArgType::String, true}}},
        [state, syncCollab, dropCollabSession](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            const bool existed = state->collabSessions.contains(sid);
            if (existed) dropCollabSession(sid, "released");
            return {true, std::string("{\"left\":") + (existed ? "true" : "false") + "}"};
        });

    bus.registerCommand(
        {"collab.participants", std::string(publicCommand("collab.participants")->description),
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}}},
        [state, readDouble, syncCollab, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const size_t offset = static_cast<size_t>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)))));
            const size_t limit  = static_cast<size_t>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 100.0))), 1, 1000));
            const size_t total  = state->collabSessionOrder.size();
            const size_t end    = std::min(total, offset + limit);
            std::ostringstream oss;
            oss << "{" << collabStatePrefix() << ",\"items\":[";
            bool first = true;
            for (size_t i = offset; i < end; ++i) {
                auto it = state->collabSessions.find(state->collabSessionOrder[i]);
                if (it == state->collabSessions.end()) continue;
                if (!first) oss << ",";
                first = false;
                oss << formatParticipant(it->second);
            }
            oss << "],\"total\":" << total << ",\"nextOffset\":";
            if (end < total) oss << end; else oss << "null";
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.claims", std::string(publicCommand("collab.claims")->description),
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}, {"session", ArgType::String, false},
          {"ids", ArgType::Any, false}, {"descendants", ArgType::Bool, false}}},
        [state, readDouble, syncCollab, collabStatePrefix, readRoots, claimsIntersect, formatClaim](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const size_t offset = static_cast<size_t>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)))));
            const size_t limit  = static_cast<size_t>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 100.0))), 1, 1000));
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
            const size_t end   = std::min(total, offset + limit);
            std::ostringstream oss;
            oss << "{" << collabStatePrefix() << ",\"items\":[";
            for (size_t i = offset; i < end; ++i) {
                if (i > offset) oss << ",";
                oss << formatClaim(*matched[i]);
            }
            oss << "],\"total\":" << total << ",\"nextOffset\":";
            if (end < total) oss << end; else oss << "null";
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.claim", std::string(publicCommand("collab.claim")->description),
         {{"session", ArgType::String, true}, {"ids", ArgType::Any, true},
          {"task", ArgType::String, false}, {"descendants", ArgType::Bool, false}}},
        [&scene, state, nowMs, syncCollab, emitCollabEvent, readRoots, claimsIntersect, formatClaim, validText, claimHint](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;

            const auto* task = CommandBus::getArg<std::string>(args, "task");
            if (task && !validText(*task, 4096u, true)) return {false, "Invalid task", {}, "INVALID_ARGUMENT"};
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
            emitCollabEvent("claim.created", sid, "", CollabEvent::Claimed{cid, c.task, c.roots.size(), claimHint(c.roots)});
            std::ostringstream oss;
            oss << "{\"claim\":" << formatClaim(c) << ",\"advisory\":true,\"overlaps\":[";
            const size_t ovLim = std::min<size_t>(overlaps.size(), 100u);
            for (size_t i = 0; i < ovLim; ++i) {
                if (i > 0) oss << ",";
                oss << formatClaim(*overlaps[i]);
            }
            oss << "],\"overlapCount\":" << overlaps.size() << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.release", std::string(publicCommand("collab.release")->description),
         {{"session", ArgType::String, true}, {"claim", ArgType::String, false}}},
        [state, nowMs, syncCollab, emitCollabEvent, claimHint](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;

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
                emitCollabEvent("claim.released", sid, "", CollabEvent::Released{released.size(), claimHint(released)});
            }
            std::ostringstream oss;
            oss << "{\"released\":[";
            for (size_t i = 0; i < released.size(); ++i) {
                if (i > 0) oss << ",";
                oss << jsonEscapeStr(released[i]);
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.message", std::string(publicCommand("collab.message")->description),
         {{"session", ArgType::String, true}, {"to", ArgType::String, false}, {"text", ArgType::String, true}}},
        [state, nowMs, syncCollab, emitCollabEvent, validText](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;
            const std::string& text = *CommandBus::getArg<std::string>(args, "text");
            if (!validText(text, 4096u)) return {false, "text must be 1..4096 chars", {}, "INVALID_ARGUMENT"};
            const std::string to = CommandBus::getArg<std::string>(args, "to") ? *CommandBus::getArg<std::string>(args, "to") : "";
            if (!to.empty() && !state->collabSessions.contains(to)) return {false, "Recipient session not found", {}, "SESSION_EXPIRED"};
            emitCollabEvent("message", sid, to, CollabEvent::Message{text});
            return {true, "{\"cursor\":" + std::to_string(state->collabEventCursor) + ",\"delivered\":true}"};
        });

    bus.registerCommand(
        {"collab.events", std::string(publicCommand("collab.events")->description),
         {{"session", ArgType::String, false}, {"stream", ArgType::String, false},
          {"after", ArgType::Int, false}, {"limit", ArgType::Int, false}}},
        [state, readDouble, nowMs, syncCollab, collabStatePrefix](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string sess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            if (!sess.empty()) {
                auto sit = state->collabSessions.find(sess);
                if (sit == state->collabSessions.end()) return {false, "Join collaboration again", {}, "SESSION_EXPIRED"};
                sit->second.lastSeenMs  = nowMs();
                sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;
            }
            const std::string reqStream = CommandBus::getArg<std::string>(args, "stream") ? *CommandBus::getArg<std::string>(args, "stream") : "";
            const u64 reqAfter = static_cast<u64>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "after", 0.0)))));
            const size_t limit = static_cast<size_t>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 100.0))), 1, 1000));
            const bool reset   = (!reqStream.empty() && reqStream != state->collabStreamId) || (reqAfter > state->collabEventCursor);
            const u64 after    = reset ? 0u : reqAfter;
            const u64 oldest   = state->collabEvents.empty() ? (state->collabEventCursor + 1u) : state->collabEvents.front().cursor;
            const bool truncated = (after + 1u < oldest);

            std::vector<const CollabEvent*> page;
            for (const auto& ev : state->collabEvents) {
                if (ev.cursor > after) {
                    page.push_back(&ev);
                    if (page.size() >= limit) break;
                }
            }
            const u64 nextCursor = page.empty() ? state->collabEventCursor : page.back()->cursor;
            std::ostringstream oss;
            oss << "{" << collabStatePrefix() << ",\"events\":[";
            bool first = true;
            for (const CollabEvent* ev : page) {
                // Private direct messages (non-empty toSessionId) are only visible to sender or recipient,
                // never to anonymous polls or third-party sessions (C-65 / C29-01).
                if (ev->type == "message" && !ev->toSessionId.empty() &&
                    (sess.empty() || (ev->toSessionId != sess && ev->sessionId != sess))) continue;
                if (!first) oss << ",";
                first = false;
                oss << "{\"cursor\":" << ev->cursor
                    << ",\"time\":" << ev->timeMs
                    << ",\"type\":" << jsonEscapeStr(ev->type)
                    << ",\"document\":" << jsonEscapeStr(ev->documentId);
                if (!ev->sessionId.empty()) oss << ",\"session\":" << jsonEscapeStr(ev->sessionId);
                writeEvent(oss, *ev);
                oss << "}";
            }
            oss << "],\"nextCursor\":" << nextCursor
                << ",\"hasMore\":" << (nextCursor < state->collabEventCursor ? "true" : "false")
                << ",\"truncated\":" << (truncated ? "true" : "false")
                << ",\"reset\":" << (reset ? "true" : "false") << "}";
            return {true, oss.str()};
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
                sess.lastSeenMs  = nowMs();
                sess.expiresAtMs = sess.lastSeenMs + static_cast<i64>(sess.ttlSeconds) * 1000ll;
            }

            if (!validText(reqId, 128u))
                return {false, "Expected bounded Unicode text", {}, "INVALID_ARGUMENT"};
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
                return {true, formatReceipt(rit->second, sid, reqId, true)};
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
                rec.resultJson = executeCommand(name, input, bus, scene, &status);
            }
            syncCollab();
            rec.finishedAtMs = nowMs();
            if (state->collabDocId != rec.documentId) rec.finalDocumentId = state->collabDocId;
            if (status.completed) {
                rec.payloadBytes = sizeof("{\"result\":}") - 1 + rec.resultJson.size();
            } else {
                rec.error = std::make_shared<CollabFailure>(std::move(status.errorCode), std::move(status.errorMessage));
                std::string{}.swap(rec.resultJson);
            }
            // The original caller gets the payload even when too large to cache.
            auto response = formatReceipt(rec, sid, reqId, true, &rec.payloadBytes);
            emitCollabEvent(status.completed ? "request.complete" : "request.failed", sid, "",
                            CollabEvent::Request{reqId, name, rec.error});
            if (auto found = state->collabSessions.find(sid); found != state->collabSessions.end()) {
                auto& session = found->second;
                --session.pending;
                session.lastSeenMs = rec.finishedAtMs;
                session.expiresAtMs = rec.finishedAtMs + static_cast<i64>(session.ttlSeconds) * 1000ll;
                auto& saved = session.requests.emplace(reqId, std::move(rec)).first->second;
                retainResult(session, saved);
            }
            return {true, std::move(response)};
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
            sit->second.lastSeenMs = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;
            auto rit = sit->second.requests.find(reqId);
            if (rit == sit->second.requests.end()) return {false, "Request ID has not been admitted in this session", {}, "NOT_FOUND"};
            const bool inc = CommandBus::getArg<bool>(args, "includeResult") ? *CommandBus::getArg<bool>(args, "includeResult") : true;
            return {true, formatReceipt(rit->second, sid, reqId, inc)};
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

    auto readTypedParamValue = [&scene, meshes](EntityId eid, std::string_view typeName, const fields::NativeParamSpec& spec,
                                                FrameValue& outVal, std::string& outHwType) -> bool {
        const std::string_view key = spec.key;
        outVal = FrameValue{};
        outHwType.clear();
        // A stored but invalid scalar is distinct from a missing parameter.
        // The descriptor checks finiteness and kind before serializing any value.
        auto setNum = [&](f64 v) -> bool {
            outVal.kind = FrameValue::Kind::Double;
            outVal.dblVal = (v == 0.0) ? 0.0 : v;
            return true;
        };
        auto setBool = [&](bool b) -> bool {
            outVal.kind = FrameValue::Kind::Bool;
            outVal.boolVal = b;
            return true;
        };
        auto setStr = [&](std::string_view s) -> bool {
            if (!fields::validateParamStringUtf8(s)) return true; // Present, leave the invalid scalar null.
            outVal.kind = FrameValue::Kind::String;
            outVal.strVal.assign(s);
            return true;
        };

        if (const auto* ps = scene.paramSolidDesc(eid)) {
            outHwType = ps->hardwareType;
            if (key == "size x")              return setNum(ps->exactSizeX.resolve(ps->sizeX, 1000.0));
            if (key == "size y")              return setNum(ps->exactSizeY.resolve(ps->sizeY, 1000.0));
            if (key == "size z")              return setNum(ps->exactSizeZ.resolve(ps->sizeZ, 1000.0));
            if (key == "diameter")            return setNum(ps->exactDiameter.resolve(ps->diameter, 1000.0));
            if (key == "outer diameter")      return setNum(ps->exactOuterDiameter.resolve(ps->outerDiameter, 1000.0));
            if (key == "inner diameter")      return setNum(ps->exactInnerDiameter.resolve(ps->innerDiameter, 1000.0));
            if (key == "height")              return setNum(ps->exactHeight.resolve(ps->height, 1000.0));
            if (key == "cylinder height")     return setNum(ps->exactHeight.resolve(ps->height, 1000.0));
            if (key == "total height")        return setNum(ps->exactTotalHeight.resolve(ps->totalHeight, 1000.0));
            if (key == "length")              return setNum(ps->exactBoltLength.resolve(ps->boltLength, 1000.0));
            if (key == "angle approximation") return setNum(ps->approxAngleDeg);
            if (key == "type")                return setStr(ps->hardwareType);
            if (key == "size")                return setStr(ps->hardwareSize);
            return false;
        }
        if (const auto* sp = scene.paramSplineDesc(eid)) {
            if (key == "side 1")              return setNum(sp->exactSide1.resolve(sp->side1, 1000.0));
            if (key == "side 2")              return setNum(sp->exactSide2.resolve(sp->side2, 1000.0));
            if (key == "diameter")            return setNum(sp->exactDiameter.resolve(sp->diameter, 1000.0));
            if (key == "faces")               return setNum(static_cast<f64>(sp->faces));
            if (key == "text")                return setStr(sp->text);
            if (key == "start diameter")      return setNum(sp->exactStartDiameter.resolve(sp->startDiameter, 1000.0));
            if (key == "end diameter")        return setNum(sp->exactEndDiameter.resolve(sp->endDiameter, 1000.0));
            if (key == "pitch")               return setNum(sp->exactPitch.resolve(sp->pitch, 1000.0));
            if (key == "turns")               return setNum(sp->turns);
            if (key == "teeth")               return setNum(static_cast<f64>(sp->teeth));
            if (key == "module")              return setNum(sp->moduleMm);
            if (key == "bore diameter")       return setNum(sp->exactBoreDiameter.resolve(sp->boreDiameter, 1000.0));
            if (key == "profile")             return setStr(sp->pulleyProfile);
            if (key == "angle approximation") return setNum(sp->approxAngleDeg);
            return false;
        }
        if (typeName == "spline") {
            if (const auto* sd = scene.splineData(eid); sd && key == "angle approximation") {
                return setNum(sd->approxAngleDeg);
            }
            return false;
        }
        if (const auto* pp = scene.splinePatchParams(eid)) {
            if (key == "mode")        return setStr(pp->mode == SplinePatchMode::Organic ? "organic" : "cad");
            if (key == "subdivision") return setNum(static_cast<f64>(pp->subdiv));
            if (key == "auto lod")    return setBool(pp->autoLod);
            return false;
        }
        if (const auto* ep = scene.extrudeParams(eid)) {
            const f64 sf = (ep->startBevelSize >= 0.0) ? ep->startBevelSize : ep->bevelSize;
            const f64 ef = (ep->endBevelSize >= 0.0) ? ep->endBevelSize : ep->bevelSize;
            if (key == "offset")            return setNum(ep->depth * 1000.0);
            if (key == "start cap")         return setBool(ep->capStart);
            if (key == "end cap")           return setBool(ep->capEnd);
            if (key == "start fillet")      return setNum(sf * 1000.0);
            if (key == "end fillet")        return setNum(ef * 1000.0);
            if (key == "start fillet type") return setStr(ep->startBevelRound ? "round" : "flat");
            if (key == "end fillet type")   return setStr(ep->endBevelRound ? "round" : "flat");
            return false;
        }
        if (const auto* lp = scene.latheParams(eid)) {
            if (key == "angle") return setNum(lp->angleDeg);
            return false;
        }
        if (const auto* sw = scene.sweepParams(eid)) {
            if (key == "movement") return setStr(sw->parallelMovement ? "parallel" : "tangent");
            return false;
        }
        if (const auto* bp = scene.booleanParams(eid)) {
            if (key == "op") {
                return setStr(bp->op == cad::BooleanOp::Union ? "union" :
                              bp->op == cad::BooleanOp::Intersect ? "intersect" : "subtract");
            }
            return false;
        }
        if (const auto* up = scene.uniteParams(eid)) {
            if (key == "resolution") return setNum(static_cast<f64>(up->resolution));
            if (key == "smoothing")  return setNum(up->smoothingMm);
            if (key == "optimize")   return setNum(static_cast<f64>(up->optimize));
            if (key == "fast")       return setBool(up->fast);
            return false;
        }
        if (const auto* sy = scene.symmetryParams(eid)) {
            if (key == "Morph symmetry") return setBool(sy->morphSymmetry);
            if (key == "X")              return setBool(sy->axisX);
            if (key == "Y")              return setBool(sy->axisY);
            if (key == "Z")              return setBool(sy->axisZ);
            return false;
        }
        if (const auto* cp = scene.clonerParams(eid)) {
            if (key == "type") {
                return setStr(cp->mode == ClonerMode::Radial ? "radial" :
                              cp->mode == ClonerMode::Surface ? "object" : "matrix");
            }
            if (key == "count")             return setNum(static_cast<f64>(cp->effectiveRadialOrObjectCount()));
            if (key == "radius")            return setNum(cp->radius * 1000.0);
            if (key == "angle")             return setNum(cp->endAngleDeg);
            if (key == "count x")           return setNum(static_cast<f64>(cp->countX));
            if (key == "count y")           return setNum(static_cast<f64>(cp->countY));
            if (key == "count z")           return setNum(static_cast<f64>(cp->countZ));
            if (key == "spacing x")         return setNum(cp->spacing.x * 1000.0);
            if (key == "spacing y")         return setNum(cp->spacing.y * 1000.0);
            if (key == "spacing z")         return setNum(cp->spacing.z * 1000.0);
            if (key == "step")              return setNum(cp->splineStep * 1000.0);
            if (key == "offset")            return setNum(cp->splineOffset * 1000.0);
            if (key == "align")             return setStr(cp->splineAlignTangent ? "tangent" : "parallel");
            if (key == "random position x") return setNum(cp->randomPos.x * 1000.0);
            if (key == "random position y") return setNum(cp->randomPos.y * 1000.0);
            if (key == "random position z") return setNum(cp->randomPos.z * 1000.0);
            if (key == "random angle x")    return setNum(cp->randomAngleDeg.x);
            if (key == "random angle y")    return setNum(cp->randomAngleDeg.y);
            if (key == "random angle z")    return setNum(cp->randomAngleDeg.z);
            if (key == "uniform scale")     return setBool(cp->uniformScale);
            if (key == "random scale x")    return setNum(cp->randomScale.x);
            if (key == "random scale y")    return setNum(cp->randomScale.y);
            if (key == "random scale z")    return setNum(cp->randomScale.z);
            if (key == "seed")              return setNum(static_cast<f64>(cp->seed));
            return false;
        }
        if (const auto* ip = scene.instanceParams(eid)) {
            if (key == "file") return setStr(ip->externalFile);
            return false;
        }
        if (const auto* cp = scene.cameraParams(eid)) {
            if (key == "resolution x")               return setNum(static_cast<f64>(cp->resX));
            if (key == "resolution y")               return setNum(static_cast<f64>(cp->resY));
            if (key == "samples")                    return setNum(static_cast<f64>(cp->samples));
            if (key == "renderer")                   return setStr(cp->usePathTracer ? "Path tracer" : "Viewport");
            if (key == "realtime")                   return setStr(cp->realtime ? "on" : "off");
            if (key == "realtime during navigation") return setBool(cp->realtimeDuringNav);
            if (key == "environment")                return setStr(cp->environment);
            if (key == "environment image")          return setStr(cp->envImagePath);
            return false;
        }
        if (const auto* lp = scene.lightParams(eid)) {
            if (key == "intensity")     return setNum(static_cast<f64>(lp->intensity) * 100.0);
            if (key == "temperature K") return setNum(static_cast<f64>(lp->temperatureK));
            if (key == "angular size")  return setNum(static_cast<f64>(lp->radius));
            return false;
        }
        if (const auto* pl = scene.plantParams(eid)) {
            if (key == "type")             return setStr(plants::plantPresetId(pl->preset));
            if (key == "detail")           return setStr(pl->detail.empty() ? "procedural" : pl->detail);
            if (key == "height")           return setNum(pl->heightMm);
            if (key == "trunks")           return setNum(static_cast<f64>(pl->trunks));
            if (key == "spread")           return setNum(pl->spread);
            if (key == "conifer shape")    return setNum(pl->coniferShape);
            if (key == "branching")        return setNum(pl->branching);
            if (key == "crookedness")      return setNum(pl->crookedness);
            if (key == "trunk thickness")  return setNum(pl->trunkThickness);
            if (key == "seed")             return setNum(static_cast<f64>(pl->seed));
            if (key == "growth")           return setNum(pl->growth);
            if (key == "day of year")      return setNum(pl->dayOfYear);
            if (key == "twig thickness")   return setNum(pl->twigThickness);
            if (key == "leaf density")     return setNum(pl->density);
            if (key == "leaf slenderness") return setNum(pl->leafSlenderness);
            if (key == "crease angle")     return setNum(pl->creaseAngleDeg);
            return false;
        }
        if (const auto* sa = scene.stockAssetParams(eid)) {
            if (sa->kind == "car" && key == "color preset") return setStr(sa->preset.empty() ? "blue" : sa->preset);
            if (sa->kind == "human" && key == "type") return setStr(sa->preset.empty() ? "man" : sa->preset);
            if (sa->kind == "human" && key == "pose") return setStr(sa->pose.empty() ? "stand" : sa->pose);
            if (key == "crease angle") return setNum(sa->creaseAngleDeg);
            return false;
        }
        if (typeName == "mesh" && key == "crease angle") {
            const u32 mi = scene.meshIndices()[scene.toDense(eid)];
            if (meshes && mi < meshes->size()) return setNum((*meshes)[mi].creaseAngleDeg);
            return false;
        }
        return false;
    };

    auto appendF64 = [](std::string& out, f64 v) {
        char buf[64]{};
        const f64 n = (v == 0.0) ? 0.0 : v;
        const int len = std::snprintf(buf, sizeof(buf), "%.17g", n);
        if (len > 0) out.append(buf, static_cast<size_t>(len));
        else out.push_back('0');
    };
    auto appendU64 = [](std::string& out, u64 v) {
        char buf[32]{};
        const int len = std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(v));
        if (len > 0) out.append(buf, static_cast<size_t>(len));
        else out.push_back('0');
    };
    auto appendFieldValue = [appendF64](const FrameValue& v, std::string& out) {
        if (v.kind == FrameValue::Kind::String) { author::appendJsonEscaped(out, v.strVal); return; }
        if (v.kind == FrameValue::Kind::Bool) { out += v.boolVal ? "true" : "false"; return; }
        if (v.kind == FrameValue::Kind::Double) { appendF64(out, v.dblVal); return; }
        out += "null";
    };

    auto valueMatchesEnum = [](const FrameValue& v, const std::vector<std::string>& choices) -> bool {
        if (v.kind != FrameValue::Kind::String) return false;
        for (const auto& c : choices) {
            if (c == v.strVal) return true;
        }
        return false;
    };

    auto finishFieldRead = [](std::string&& body, size_t values, size_t depth) -> CommandResult {
        const auto status = fields::validateResponse(body.size(), values, depth);
        if (status != fields::FieldStatus::Ok)
            return {false, fields::statusErrorMessage(status), {}, fields::statusErrorCode(status)};
        return {true, std::move(body)};
    };

    struct FieldObservation {
        fields::FieldClassification cls{};
        std::string_view availability;
        FrameValue rawValue{};
        std::vector<std::string> choices;
    };
    // Preflight and reference inspection only need the observed state.
    auto observeField = [&scene, isFieldAnimated, readTypedParamValue, valueMatchesEnum](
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
        const bool gotVal = readTypedParamValue(eid, typeName, spec, out.rawValue, hwType);
        const bool hasChoices = fields::resolveParamChoices(typeName, spec, hwType, out.choices);
        const bool validType = hasChoices ? valueMatchesEnum(out.rawValue, out.choices) :
                               (spec.kind == fields::ValueKind::Boolean ? out.rawValue.kind == FrameValue::Kind::Bool :
                                spec.kind == fields::ValueKind::Number  ? (out.rawValue.kind == FrameValue::Kind::Double && std::isfinite(out.rawValue.dblVal)) :
                                out.rawValue.kind == FrameValue::Kind::String);
        out.availability = !gotVal ? "missing-value" : validType ? "available" : "invalid-value";
        return out;
    };

    // Write directly into the final response. Count the descriptor and its emitted values.
    auto appendFieldDescriptor = [&scene, state, appendFieldValue, appendF64, appendU64](
                                    std::string& oss, const FieldObservation& obs, const std::string& ownerTok,
                                    EntityId eid, std::string_view fieldId, u64 curRev, f64 observedFrame) -> size_t {
        const auto& cls = obs.cls;
        oss += "{\"owner\":";
        author::appendJsonEscaped(oss, ownerTok);
        oss += ",\"field\":";
        author::appendJsonEscaped(oss, fieldId);
        if (!cls.supported) {
            oss += ",\"epoch\":";
            author::appendJsonEscaped(oss, state->collabDocEpoch);
            oss += ",\"observedFrame\":";
            appendF64(oss, observedFrame);
            oss += ",\"revision\":null,\"availability\":\"unsupported-field\",\"schemaAvailable\":false}";
            return 1u + 7u;
        }

        if (cls.isMetadata) {
            const bool isName = (fieldId == "name");
            if (isName) {
                oss += ",\"id\":\"name\",\"label\":\"Name\",\"type\":\"string\",\"unit\":null"
                       ",\"access\":\"read-write\",\"phase\":\"authoring\",\"maxLength\":4096";
            } else {
                oss += ",\"id\":\"visible\",\"label\":\"Visible\",\"type\":\"boolean\",\"unit\":null"
                       ",\"access\":\"read-write\",\"phase\":\"authoring\"";
            }
            oss += ",\"value\":";
            const auto sl = scene.toDense(eid);
            if (isName) author::appendJsonEscaped(oss, scene.names()[sl]);
            else oss += (scene.flags()[sl] & kEntityVisible) != 0u ? "true" : "false";
            oss += ",\"epoch\":";
            author::appendJsonEscaped(oss, state->collabDocEpoch);
            oss += ",\"revision\":";
            appendU64(oss, curRev);
            oss += ",\"availability\":\"available\"}";
            return 1u + 12u + isName;
        }

        const auto& spec = *cls.spec;
        size_t values = 1u + 15u;
        const std::string_view jType = (spec.kind == fields::ValueKind::Boolean) ? "boolean" :
                                       (spec.kind == fields::ValueKind::Number)  ? "number" : "string";
        oss += ",\"id\":";
        author::appendJsonEscaped(oss, fieldId);
        oss += ",\"label\":";
        author::appendJsonEscaped(oss, spec.key);
        oss += ",\"type\":\"";
        oss += jType;
        oss.push_back('"');
        if (!obs.choices.empty()) {
            values += 1u + obs.choices.size();
            oss += ",\"enum\":[";
            for (size_t ci = 0u; ci < obs.choices.size(); ++ci) {
                if (ci) oss.push_back(',');
                author::appendJsonEscaped(oss, obs.choices[ci]);
            }
            oss.push_back(']');
        }
        const bool unitKnown = (spec.flags & fields::kFieldHasUnit) != 0u;
        oss += ",\"unit\":";
        if (unitKnown) author::appendJsonEscaped(oss, spec.unit);
        else oss += "null";
        oss += unitKnown ? ",\"unitKnown\":true" : ",\"unitKnown\":false";
        oss += cls.isReadWrite ? ",\"access\":\"read-write\",\"phase\":\"authoring\""
                               : ",\"access\":\"read-only\",\"phase\":\"current\"";
        oss += ",\"epoch\":";
        author::appendJsonEscaped(oss, state->collabDocEpoch);
        oss += ",\"observedFrame\":";
        appendF64(oss, observedFrame);
        oss += ",\"revision\":";
        if (cls.isReadWrite) appendU64(oss, curRev);
        else oss += "null";
        oss += ",\"schemaAvailable\":true,\"runtimeLoaded\":true";
        if ((spec.flags & fields::kFieldHasMin) != 0u) { ++values; oss += ",\"minimum\":"; appendF64(oss, spec.minVal); }
        if ((spec.flags & fields::kFieldHasMax) != 0u) { ++values; oss += ",\"maximum\":"; appendF64(oss, spec.maxVal); }
        if ((spec.flags & fields::kFieldIsInteger) != 0u) { ++values; oss += ",\"integer\":true"; }
        if (!cls.unavailableReason.empty()) {
            ++values;
            oss += ",\"writeUnavailable\":";
            author::appendJsonEscaped(oss, cls.unavailableReason);
        }

        if (obs.availability == "available") {
            ++values;
            oss += ",\"value\":";
            appendFieldValue(obs.rawValue, oss);
        }
        oss += ",\"availability\":\"";
        oss += obs.availability;
        oss += "\"}";
        return values;
    };

    bus.registerCommand(
        {"fields.list", "List canonical owner fields, or native typed fields when owner is omitted",
         {{"owner", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, state, syncCollab, fieldGeneration, observeField, appendFieldDescriptor, typedFieldRevision, finishFieldRead, appendU64](const CommandArgs& args) -> CommandResult {
            syncCollab();
            std::string out;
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

                out.reserve(1024u);
                out += "{\"owner\":";
                author::appendJsonEscaped(out, *owner);
                out += ",\"fields\":[";
                size_t count = 0u, values = 3u; // envelope, owner and fields array
                auto appendField = [&](std::string_view fid) -> bool {
                    if (count >= fields::kMaxFieldsPerOwner) return false;
                    const auto obs = observeField(id, fid);
                    if (!obs.cls.supported) return true;
                    if (count > 0u) out.push_back(',');
                    values += appendFieldDescriptor(out, obs, *owner, id, fid, curRev, obsFrame);
                    ++count;
                    return true;
                };
                appendField("name");
                appendField("visible");
                if (!isIgnoredPlugin) {
                    for (const auto& spec : fields::nativeParamsForType(typeName)) {
                        const std::string fid = "param:" + std::string(spec.key);
                        if (!fields::validateFieldIdUtf8(fid)) continue;
                        if (!appendField(fid)) return {false, "Field list exceeds field budget", {}, "LIMIT_EXCEEDED"};
                    }
                }
                out += "]}";
                return finishFieldRead(std::move(out), values, 4u);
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
                out.push_back('[');
                for (size_t i = 0; i < fList.size(); ++i) {
                    if (i) out.push_back(',');
                    out += "{\"name\":";
                    author::appendJsonEscaped(out, fList[i].name);
                    out += ",\"kind\":";
                    author::appendJsonEscaped(out, fList[i].kind);
                    out += ",\"rev\":";
                    appendU64(out, *revision);
                    out.push_back('}');
                }
                out.push_back(']');
                return {true, std::move(out)};
            }
        });

    bus.registerCommand(
        {"fields.read", "Read a native metadata/parameter field (Web canonical owner+field or legacy typed name)",
         {{"owner", ArgType::String, false}, {"field", ArgType::String, false},
          {"name", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, state, syncCollab, fieldGeneration, observeField, appendFieldDescriptor, typedFieldRevision, finishFieldRead, appendF64, appendU64](const CommandArgs& args) -> CommandResult {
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
                const auto obs = observeField(eid, *field);
                if (!obs.cls.supported) return {false, "Unsupported native field", {}, "UNSUPPORTED"};
                std::string out;
                out.reserve(320u);
                const auto values = appendFieldDescriptor(out, obs, *owner, eid, *field, curRev, obsFrame);
                return finishFieldRead(std::move(out), values, 2u);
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
            std::string out;
            out.reserve(128u);
            out += "{\"name\":";
            author::appendJsonEscaped(out, fe->name);
            out += ",\"kind\":";
            author::appendJsonEscaped(out, fe->kind);
            out += ",\"rev\":";
            appendU64(out, *revision);
            if (fe->kind == "number") { out += ",\"value\":"; appendF64(out, fe->numVal); }
            else if (fe->kind == "bool" || fe->kind == "boolean") out += fe->boolVal ? ",\"value\":true" : ",\"value\":false";
            else { out += ",\"value\":"; author::appendJsonEscaped(out, fe->strVal); }
            out.push_back('}');
            return {true, std::move(out)};
        });

    bus.registerCommand(
        {"fields.readBatch", "Read up to 128 ordered native fields in one synchronous epoch observation",
         {{"reads", ArgType::Any, true}, {"epoch", ArgType::String, false}}},
        [&scene, state, syncCollab, fieldGeneration, observeField, appendFieldDescriptor, finishFieldRead, appendF64](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const ValueArgument readsInput{args, "reads"};
            if (!readsInput) return {false, "Invalid field batch", {}, "INVALID_ARGUMENT"};
            const auto& arr = readsInput.value();
            if (arr.kind != FrameValue::Kind::Array ||
                arr.arrayVal.empty() || arr.arrayVal.size() > fields::kMaxBatchRequests) {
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
            std::string body;
            body.reserve(arr.arrayVal.size() * 256u + 128u);
            body += "{\"epoch\":";
            author::appendJsonEscaped(body, state->collabDocEpoch);
            body += ",\"observedFrame\":";
            appendF64(body, obsFrame);
            body += ",\"items\":[";
            size_t values = 4u; // envelope, epoch, frame and items array
            for (size_t i = 0; i < arr.arrayVal.size(); ++i) {
                const std::string& ow = arr.arrayVal[i].findKey("owner")->strVal;
                const std::string& fl = arr.arrayVal[i].findKey("field")->strVal;
                if (i > 0) body.push_back(',');
                const auto guid = Guid128::fromHex(ow);
                const EntityId eid = guid ? scene.findByGuid(*guid) : EntityId::invalid();
                if (!eid.isValid() || !scene.isAlive(eid)) {
                    body += "{\"owner\":";
                    author::appendJsonEscaped(body, ow);
                    body += ",\"field\":";
                    author::appendJsonEscaped(body, fl);
                    body += ",\"epoch\":";
                    author::appendJsonEscaped(body, state->collabDocEpoch);
                    body += ",\"observedFrame\":";
                    appendF64(body, obsFrame);
                    body += ",\"availability\":\"missing-owner\"}";
                    values += 6u;
                    continue;
                }
                values += appendFieldDescriptor(body, observeField(eid, fl), ow, eid, fl, curRev, obsFrame);
            }
            body += "]}";
            return finishFieldRead(std::move(body), values, 4u);
        });

    bus.registerCommand(
        {"fields.write", "Atomically write native metadata/parameter fields with CAS + 1 Undo (or legacy typed FrameField)",
         {{"writes", ArgType::Any, false}, {"name", ArgType::String, false}, {"kind", ArgType::String, false},
          {"numValue", ArgType::Double, false}, {"boolValue", ArgType::Bool, false},
          {"value", ArgType::String, false}, {"entity", ArgType::EntityId, false},
          {"expectedRevision", ArgType::Int, false}}},
        [&scene, meshes, state, readDouble, syncCollab, observeField, appendFieldDescriptor, typedFieldRevision, fieldGeneration, observeFieldRevisions, valueMatchesEnum](const CommandArgs& args) -> CommandResult {
            syncCollab();
            if (args.contains("writes")) {
                const ValueArgument writesInput{args, "writes"};
                if (!writesInput) return {false, "Invalid field write batch", {}, "INVALID_ARGUMENT"};
                const auto& arr = writesInput.value();
                if (arr.kind != FrameValue::Kind::Array ||
                    arr.arrayVal.empty() || arr.arrayVal.size() > fields::kMaxBatchRequests) {
                    return {false, "Invalid field write batch", {}, "INVALID_ARGUMENT"};
                }
                struct OwnerBag {
                    Guid128 guid{};
                    std::optional<std::string> beforeName, afterName;
                    std::optional<bool> beforeVis, afterVis;
                    std::optional<parametric::ParamSolidDesc> beforeSolid, afterSolid;
                    std::optional<SplinePatchParams> beforePatch, afterPatch;
                    std::optional<cad::UniteParams> beforeUnite, afterUnite;
                    std::optional<plants::PlantParams> beforePlant, afterPlant;
                    std::optional<CameraParams> beforeCamera, afterCamera;
                    std::optional<StockAssetParams> beforeStock, afterStock;
                    std::vector<std::pair<Guid128, std::pair<u32, f64>>> beforeMeshCrease, afterMeshCrease;
                    bool touchedName = false, touchedVis = false, touchedParams = false, touchedMeshCrease = false;
                    bool capturedParams = false;

                    bool changed() const { return touchedName || touchedVis || touchedParams; }
                    u64 nestedBytes() const {
                        using namespace store_detail;
                        u64 bytes = vectorHeapBytes(beforeMeshCrease) + vectorHeapBytes(afterMeshCrease);
                        if (beforeName) bytes += stringHeapBytes(*beforeName);
                        if (afterName) bytes += stringHeapBytes(*afterName);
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
                    // Metadata alone must not snapshot an owner's patch UVs or library slots.
                    const auto& field = ref.field->strVal;
                    if (field == "name") b.beforeName = scene.names()[sl];
                    else if (field == "visible") b.beforeVis = (scene.flags()[sl] & kEntityVisible) != 0u;
                    else if (!b.capturedParams) {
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
                    const FrameValue* vl = ref.value;
                    auto& pl = *bag.afterPlant;
                    const auto pr = plants::parsePlantPreset(vl->strVal);
                    if (pl.preset != pr) {
                        const u32 savedSeed = pl.seed;
                        const f64 savedGrowth = pl.growth, savedDay = pl.dayOfYear, savedDensity = pl.density, savedTwig = pl.twigThickness;
                        const f64 savedCrease = pl.creaseAngleDeg;
                        pl = plants::defaultPlantParams(pr, pl.unitScale);
                        pl.seed = savedSeed; pl.growth = savedGrowth; pl.dayOfYear = savedDay;
                        pl.density = savedDensity; pl.twigThickness = savedTwig; pl.creaseAngleDeg = savedCrease;
                        bag.touchedParams = true;
                    }
                }

                for (const auto& ref : refs) {
                    OwnerBag& bag = getBag(ref);
                    const FrameValue* fl = ref.field;
                    const FrameValue* vl = ref.value;
                    if (fl->strVal == "name" && vl->kind == FrameValue::Kind::String) {
                        if (vl->strVal != *bag.beforeName) { bag.afterName = vl->strVal; bag.touchedName = true; }
                    } else if (fl->strVal == "visible" && vl->kind == FrameValue::Kind::Bool) {
                        if (vl->boolVal != *bag.beforeVis) { bag.afterVis = vl->boolVal; bag.touchedVis = true; }
                    } else if (fl->strVal.starts_with("param:")) {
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
                        } else if (bag.afterPlant) {
                            auto& pl = *bag.afterPlant;
                            if (pName == "type" && vl->kind == FrameValue::Kind::String) {
                                // Already applied in pre-pass before sibling plant fields.
                            } else if (pName == "detail" && vl->kind == FrameValue::Kind::String) {
                                if (pl.detail != vl->strVal) { pl.detail = vl->strVal; bag.touchedParams = true; }
                            } else if (pName == "height" && vl->kind == FrameValue::Kind::Double && pl.heightMm != vl->dblVal) { pl.heightMm = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "trunks" && vl->kind == FrameValue::Kind::Double && pl.trunks != static_cast<u32>(vl->dblVal)) { pl.trunks = static_cast<u32>(vl->dblVal); bag.touchedParams = true; }
                            else if (pName == "spread" && vl->kind == FrameValue::Kind::Double && pl.spread != vl->dblVal) { pl.spread = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "conifer shape" && vl->kind == FrameValue::Kind::Double && pl.coniferShape != vl->dblVal) { pl.coniferShape = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "branching" && vl->kind == FrameValue::Kind::Double && pl.branching != vl->dblVal) { pl.branching = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "crookedness" && vl->kind == FrameValue::Kind::Double && pl.crookedness != vl->dblVal) { pl.crookedness = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "trunk thickness" && vl->kind == FrameValue::Kind::Double && pl.trunkThickness != vl->dblVal) { pl.trunkThickness = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "seed" && vl->kind == FrameValue::Kind::Double && pl.seed != static_cast<u32>(vl->dblVal)) { pl.seed = static_cast<u32>(vl->dblVal); bag.touchedParams = true; }
                            else if (pName == "growth" && vl->kind == FrameValue::Kind::Double && pl.growth != vl->dblVal) { pl.growth = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "day of year" && vl->kind == FrameValue::Kind::Double && pl.dayOfYear != vl->dblVal) { pl.dayOfYear = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "twig thickness" && vl->kind == FrameValue::Kind::Double && pl.twigThickness != vl->dblVal) { pl.twigThickness = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "leaf density" && vl->kind == FrameValue::Kind::Double && pl.density != vl->dblVal) { pl.density = vl->dblVal; bag.touchedParams = true; }
                            else if (pName == "leaf slenderness" && vl->kind == FrameValue::Kind::Double && pl.leafSlenderness != vl->dblVal) { pl.leafSlenderness = vl->dblVal; bag.touchedParams = true; }
                        }
                    }
                }
                // Extra Float32 geometry range guard for Cube dimensions when non-zero.
                for (const auto& g : bagOrder) {
                    const auto& b = bags.at(g);
                    if (b.touchedParams && b.afterSolid && b.afterSolid->shape == SplineShapeType::Cube) {
                        for (f64 dimM : {b.afterSolid->sizeX, b.afterSolid->sizeY, b.afterSolid->sizeZ}) {
                            if (!std::isfinite(dimM) || !std::isfinite(static_cast<f32>(dimM)) || std::abs(dimM) > 1e15) {
                                return {false, "Dimension parameter exceeds Float32 geometry range", {}, "INVALID_ARGUMENT"};
                            }
                        }
                    }
                }

                size_t changedCount = 0;
                for (const auto& g : bagOrder) if (bags.at(g).changed()) ++changedCount;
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
                            if (b.touchedName) targetScene.setName(eid, forward ? *b.afterName : *b.beforeName);
                            if (b.touchedVis)  targetScene.setVisible(eid, forward ? *b.afterVis : *b.beforeVis);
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
                                std::vector<u32> reb;
                                targetScene.evaluateCadGenerators(*meshes, reb);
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
                    HistoryEntry entry{};
                    entry.label = "Fields Write";
                    entry.ops.emplace_back(std::move(op));
                    applyBags(scene, *items, true);
                    scene.commitHistory(std::move(entry));
                    if (meshes && observeFieldRevisions() == state->fieldObservedRevisions) {
                        for (const auto& b : *items) {
                            if (b.touchedMeshCrease) {
                                state->fieldObservedReplayRev = scene.historyReplayRevision();
                                ++state->fieldCasGeneration;
                                break;
                            }
                        }
                    }
                }

                const u64 postRev = fieldGeneration();
                const f64 postFrame = scene.animation().timeline().currentFrame;
                std::string out;
                out.reserve(refs.size() * 256u + 16u);
                out.push_back('[');
                for (size_t i = 0u; i < refs.size(); ++i) {
                    if (i > 0u) out.push_back(',');
                    const auto& ref = refs[i];
                    appendFieldDescriptor(out, observeField(ref.eid, ref.field->strVal), ref.owner->strVal,
                                          ref.eid, ref.field->strVal, postRev, postFrame);
                }
                out.push_back(']');
                return {true, std::move(out)};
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

    auto commitAuthorEnvelope = [&scene](Guid128 owner, AuthorEnvelope after, u32 inverseLimit) {
        HistoryEntry history{};
        history.label = "Replace AuthorData";
        scene.publishAuthorChange(&history, owner, std::move(after), inverseLimit);
        scene.commitHistory(std::move(history));
    };
    auto serializeAuthorEnvelope = [&scene, state, observeField](const std::string& ownerTok, Guid128 ownerGuid,
                                                              bool inspect = false) -> CommandResult {
        const AuthorEnvelope* env = scene.authorData().find(ownerGuid);
        const u64 rev = env ? env->revision : 0ull;
        using author::appendJsonEscaped;
        using Kind = hash::FrameValue::Kind;
        std::string out = "{\"owner\":", observations;
        appendJsonEscaped(out, ownerTok);
        out += ",\"epoch\":";
        appendJsonEscaped(out, state->collabDocEpoch);
        out += ",\"data\":{\"records\":[";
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
        if (env) {
            bool first = true;
            for (const auto* rec : author::orderedAuthorRecords(*env)) {
                if (!first) out += ',';
                first = false;
                const AuthorRecord& r = *rec;
                out += "{\"id\":";
                appendJsonEscaped(out, r.id);
                out += ",\"kind\":";
                appendJsonEscaped(out, r.kind);
                out += ",\"name\":";
                appendJsonEscaped(out, r.name);
                out += ",\"payload\":";
                if (r.kind == "source") {
                    if (!r.rawDataValue.empty()) {
                        // Even an unused payload must pass binary and JSON admission.
                        hash::FrameValue data{};
                        if (!hash::decodeFrameValue(r.rawDataValue, data))
                            return {false, "Author payload contains an invalid binary value"};
                        if (!frameValueJson(data)) return {false, "Author payload contains a non-JSON binary value"};
                    }
                    out += "{\"language\":";
                    appendJsonEscaped(out, r.format);
                    out += ",\"text\":";
                    appendJsonEscaped(out, r.payload);
                    out += '}';
                } else if (!r.rawDataValue.empty()) {
                    hash::FrameValue data{};
                    if (!hash::decodeFrameValue(r.rawDataValue, data))
                        return {false, "Author payload contains an invalid binary value"};
                    if (r.kind == "opaque") out += "{\"data\":";
                    if (!author::appendFrameValueJson(data, out))
                        return {false, "Author payload contains a non-JSON binary value"};
                    if (r.kind == "opaque") {
                        out += ",\"format\":";
                        appendJsonEscaped(out, r.format);
                        out += ",\"version\":";
                        if (!std::isfinite(r.payloadVersion)) return {false, "Invalid author payload version"};
                        appendJsonNumber(out, r.payloadVersion);
                        out += '}';
                    }
                } else if (r.format == "application/json") {
                    FrameValue legacyPayload{};
                    std::string error;
                    if (!decodeArgumentText(r.payload, legacyPayload)) return {false, "Legacy author JSON payload is malformed"};
                    if (!validAuthorValue(legacyPayload, error)) return {false, error};
                    out += r.payload;
                } else appendJsonEscaped(out, r.payload);
                out += ",\"refs\":[";
                hash::FrameValue refs{};
                if (!author::readAuthorRefs(r, refs)) return {false, "Author references contain an invalid binary value"};
                for (size_t i = 0; i < refs.arrayVal.size(); ++i) {
                    if (i) out += ',';
                    const auto& ref = refs.arrayVal[i];
                    const auto start = out.size();
                    if (!author::appendFrameValueJson(ref, out))
                        return {false, "Author references contain a non-JSON binary value"};
                    if (!inspect || ref.kind != Kind::Object) continue;
                    // The reply also carries each exact reference beside its
                    // observed status. Reuse the bytes just written.
                    if (!observations.empty()) observations += ',';
                    observations += "{\"record\":";
                    appendJsonEscaped(observations, r.id);
                    observations += ",\"index\":";
                    observations += std::to_string(i);
                    observations += ",\"ref\":";
                    observations.append(out, start, out.size() - start);
                    observations += ",\"status\":";
                    appendJsonEscaped(observations, observe(ref));
                    observations += '}';
                }
                out += "],\"revision\":";
                out += std::to_string(r.revision);
                out += '}';
            }
        }
        out += ']';
        if (env && !env->retired.empty()) {
            std::vector<std::string_view> retired(env->retired.begin(), env->retired.end());
            std::sort(retired.begin(), retired.end());
            out += ",\"retired\":[";
            for (size_t i = 0; i < retired.size(); ++i) {
                if (i) out += ',';
                appendJsonEscaped(out, retired[i]);
            }
            out += ']';
        }
        out += ",\"revision\":";
        out += std::to_string(rev);
        out += ",\"version\":";
        out += std::to_string(env ? env->version : 1u);
        out += "},\"runtime\":\"managed\"";
        if (inspect) {
            out += ",\"references\":[";
            out += observations;
            out += ']';
        }
        out += '}';
        return {true, std::move(out)};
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
                if (!records || records->kind != FrameValue::Kind::Array || records->arrayVal.size() > AuthorDataStore::kMaxRecordsPerOwner) {
                    return {false, "records must be an array of at most 512 records", {}, "INVALID_ARGUMENT"};
                }
                const AuthorEnvelope* curPtr = scene.authorData().find(guid);
                const AuthorEnvelope& beforeEnv = curPtr ? *curPtr : emptyEnvelope;
                const hash::FrameValue prevFv = author::authorEnvelopeValue(beforeEnv);
                normalizeAuthorNumbers(*records);
                const auto plan = author::planAuthorReplace(
                    prevFv, {}, state->collabDocEpoch, ep->strVal,
                    static_cast<u64>(rv->dblVal), *records, scene.authorReplayLimit(guid));
                if (plan.status != author::AuthorStatus::Ok) {
                    const char* code = author::statusErrorCode(plan.status);
                    return {false, plan.error, {}, code ? code : "INVALID_ARGUMENT"};
                }
                if (!plan.changed) return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
                AuthorEnvelope afterEnv = author::authorEnvelopeFromValue(plan.nextEnvelope);
                std::string validationError;
                if (const auto status = author::preflightAuthorLedger(scene.authorData(), guid, &afterEnv, {}, validationError);
                    status != author::AuthorStatus::Ok) return {false, validationError, {}, author::statusErrorCode(status)};
                commitAuthorEnvelope(guid, std::move(afterEnv), plan.replayLimit);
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
            if (rec.id.empty() || rec.id.size() > 128u) return {false, "Invalid authorData record id"};
            if (beforeEnv.retired.contains(rec.id)) {
                return {false, "Record id is permanently retired in this document"};
            }
            const auto old = beforeEnv.records.find(rec.id);
            if (old != beforeEnv.records.end() && old->second.kind == rec.kind && old->second.format == rec.format && old->second.payload == rec.payload) {
                return {true, "AuthorData unchanged"};
            }
            AuthorEnvelope afterEnv = beforeEnv;
            if (!afterEnv.records.contains(rec.id) && afterEnv.records.size() >= AuthorDataStore::kMaxRecordsPerOwner) {
                return {false, "Owner authorData record limit (512) reached"};
            }
            rec.ordinal = afterEnv.ordinalForWrite(rec.id);
            rec.revision = ++afterEnv.revision;
            afterEnv.records[rec.id] = std::move(rec);
            std::string err;
            auto limit = scene.authorReplayLimit(ownerG);
            if (const auto status = author::preflightAuthorTransition(beforeEnv, afterEnv, err, limit);
                status != author::AuthorStatus::Ok) return {false, err, {}, author::statusErrorCode(status)};
            if (const auto status = author::preflightAuthorLedger(scene.authorData(), ownerG, &afterEnv, {}, err);
                status != author::AuthorStatus::Ok) return {false, err, {}, author::statusErrorCode(status)};
            commitAuthorEnvelope(ownerG, std::move(afterEnv), limit);
            return {true, "AuthorData saved"};
        });
}

} // namespace frame::editor::ai_detail
