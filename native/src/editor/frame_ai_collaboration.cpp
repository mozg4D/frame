#include "frame_ai_internal.hpp"
#include "editor/author_contract.hpp"
#include "editor/fields_contract.hpp"

namespace frame::editor::ai_detail {

void registerCollaborationAndData(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {
    auto readDouble = makeReadDouble();

    // =========================================================================
    // 13. Full Canonical Collaboration Coordination (`collab.*`, index.html:46718-46784, BUG-C001)
    // =========================================================================
    state->collabStreamId = scene.allocateFreshGuid().toHex();
    state->collabDocId    = scene.allocateFreshGuid().toHex();
    state->collabDocEpoch = state->collabDocId;

    auto nowMs = []() -> i64 {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch()).count();
    };
    auto liveDocRev = [&scene, state]() -> u64 {
        return scene.structureRevision() + scene.transformRevision() + scene.materialRevision() +
               scene.visibilityRevision() + scene.lightRevision() + scene.cadGeneratorRevision() +
               scene.fields().revision() + scene.authorData().globalCasGeneration() +
               scene.documentation().revision() + scene.programs().revision() +
               scene.animation().revision() + state->fieldCasGeneration + state->collabWriteBump;
    };
    auto emitCollabEvent = [state, nowMs](const std::string& type, const std::string& sess,
                                          const std::string& toSess, const std::string& extraJson) {
        CollabEvent ev{};
        ev.cursor      = ++state->collabEventCursor;
        ev.timeMs      = nowMs();
        ev.type        = type;
        ev.documentId  = state->collabDocId;
        ev.sessionId   = sess;
        ev.toSessionId = toSess;
        ev.extraJson   = extraJson;
        state->collabEvents.push_back(std::move(ev));
        if (state->collabEvents.size() > 2048u) state->collabEvents.erase(state->collabEvents.begin());
    };
    auto dropCollabSession = [state, emitCollabEvent](const std::string& sid, const std::string& reason) {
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
        emitCollabEvent("participant.left", sid, "", "\"reason\":" + jsonEscapeStr(reason));
    };
    auto observeFieldRevisions = [&scene]() -> std::array<u64, 12> {
        return {
            scene.documentGeneration(), scene.structureRevision(), scene.transformRevision(), scene.materialRevision(),
            scene.visibilityRevision(), scene.lightRevision(), scene.cadGeneratorRevision(), scene.fields().revision(),
            scene.authorData().globalCasGeneration(), scene.documentation().revision(), scene.programs().revision(), scene.animation().revision()
        };
    };
    auto syncCollab = [&scene, state, nowMs, liveDocRev, emitCollabEvent, dropCollabSession, observeFieldRevisions]() {
        const u64 docGen = scene.documentGeneration();
        const u64 replayRev = scene.historyReplayRevision();
        if (docGen != state->collabObservedDocGen) {
            state->collabObservedDocGen = docGen;
            state->fieldObservedReplayRev = replayRev;
            state->fieldObservedRevisions = observeFieldRevisions();
            state->fieldCasGeneration = 0;
            state->collabDocId    = scene.allocateFreshGuid().toHex();
            state->collabDocEpoch = state->collabDocId;
            state->collabClaims.clear();
            state->collabClaimOrder.clear();
            emitCollabEvent("document.changed", "", "",
                            "\"epoch\":" + jsonEscapeStr(state->collabDocEpoch));
        } else if (replayRev != state->fieldObservedReplayRev) {
            state->fieldObservedReplayRev = replayRev;
            state->fieldObservedRevisions = observeFieldRevisions();
            if (state->typedFieldCasGeneration >= 9007199254740991ull) state->typedFieldCasExhausted = true;
            else ++state->typedFieldCasGeneration;
            state->collabDocEpoch = scene.allocateFreshGuid().toHex();
            state->fieldCasGeneration = 0;
            emitCollabEvent("document.changed", "", "",
                            "\"epoch\":" + jsonEscapeStr(state->collabDocEpoch));
        }
        const u64 rev = liveDocRev();
        if (rev != state->collabObservedRev) {
            state->collabObservedRev = rev;
            emitCollabEvent("scene.observed", "", "",
                            "\"epoch\":" + jsonEscapeStr(state->collabDocEpoch) + ",\"revision\":" + std::to_string(rev));
        }
        const i64 now = nowMs();
        std::vector<std::string> expired;
        for (const auto& [sid, s] : state->collabSessions) {
            if (s.pending == 0u && s.expiresAtMs <= now) expired.push_back(sid);
        }
        for (const auto& sid : expired) dropCollabSession(sid, "expired");
    };
    auto collabStatePrefix = [state, liveDocRev]() -> std::string {
        std::ostringstream o;
        o << "\"stream\":" << jsonEscapeStr(state->collabStreamId)
          << ",\"cursor\":" << state->collabEventCursor
          << ",\"document\":{\"id\":" << jsonEscapeStr(state->collabDocId)
          << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
          << ",\"revision\":" << liveDocRev() << ",\"ready\":true}"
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
        u32 guard = 0;
        while (cur.isValid() && scene.isAlive(cur) && ++guard < 256u) {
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
    auto formatReceipt = [](const CollabRequestRecord& r, bool includeResult) -> std::string {
        std::ostringstream o;
        o << "{\"session\":" << jsonEscapeStr(r.sessionId)
          << ",\"requestId\":" << jsonEscapeStr(r.requestId)
          << ",\"name\":" << jsonEscapeStr(r.name)
          << ",\"document\":" << jsonEscapeStr(r.documentId)
          << ",\"finalDocument\":" << jsonEscapeStr(r.finalDocumentId)
          << ",\"state\":" << jsonEscapeStr(r.state)
          << ",\"startedAt\":" << r.startedAtMs
          << ",\"finishedAt\":" << r.finishedAtMs
          << ",\"resultAvailable\":" << (r.resultAvailable ? "true" : "false");
        if (!r.ok) {
            o << ",\"error\":{\"code\":" << jsonEscapeStr(r.errorCode)
              << ",\"message\":" << jsonEscapeStr(r.errorMessage) << "}";
        } else if (includeResult && r.resultAvailable) {
            o << ",\"result\":" << (r.resultJson.empty() ? "null" : r.resultJson);
        }
        o << "}";
        return o.str();
    };
    auto extractJsonStringField = [](std::string_view json, std::string_view key, std::string& outVal) -> bool {
        const std::string pat = "\"" + std::string(key) + "\"";
        size_t p = json.find(pat);
        if (p == std::string_view::npos) return false;
        p = json.find(':', p + pat.size());
        if (p == std::string_view::npos) return false;
        ++p;
        while (p < json.size() && std::isspace(static_cast<unsigned char>(json[p]))) ++p;
        if (p >= json.size() || json[p] != '"') return false;
        ++p;
        outVal.clear();
        while (p < json.size() && json[p] != '"') {
            if (json[p] == '\\' && p + 1 < json.size()) { ++p; outVal.push_back(json[p++]); }
            else outVal.push_back(json[p++]);
        }
        return p < json.size() && json[p] == '"';
    };

    bus.registerCommand(
        {"collab.join", "Join this Frame instance as a chat/agent participant (advisory presence & attributed requests).",
         {{"name", ArgType::String, true}, {"task", ArgType::String, false}, {"ttlSeconds", ArgType::Int, false}}},
        [&scene, state, readDouble, nowMs, syncCollab, emitCollabEvent, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& name = *CommandBus::getArg<std::string>(args, "name");
            if (name.empty() || name.size() > 256u) return {false, "INVALID_ARGUMENT: name must be 1..256 chars"};
            const std::string task = CommandBus::getArg<std::string>(args, "task") ? *CommandBus::getArg<std::string>(args, "task") : "";
            const i64 ttl = static_cast<i64>(std::llround(readDouble(args, "ttlSeconds", 1800.0)));
            if (ttl < 1 || ttl > 86400) return {false, "INVALID_ARGUMENT: ttlSeconds must be 1..86400"};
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
            emitCollabEvent("participant.joined", sid, "",
                            "\"name\":" + jsonEscapeStr(name) + ",\"task\":" + jsonEscapeStr(task));
            return {true, "{" + collabStatePrefix() + ",\"participant\":" + formatParticipant(s) + "}"};
        });

    bus.registerCommand(
        {"collab.update", "Heartbeat or update participant name, task, or TTL.",
         {{"session", ArgType::String, true}, {"name", ArgType::String, false},
          {"task", ArgType::String, false}, {"ttlSeconds", ArgType::Int, false}}},
        [state, readDouble, nowMs, syncCollab, emitCollabEvent, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto it = state->collabSessions.find(sid);
            if (it == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            auto& s = it->second;
            // Validate all fields BEFORE mutating participant presence (P04)!
            const auto* nArg = CommandBus::getArg<std::string>(args, "name");
            if (nArg && (nArg->empty() || nArg->size() > 256u)) {
                return {false, "INVALID_ARGUMENT: invalid name"};
            }
            i64 newTtl = static_cast<i64>(s.ttlSeconds);
            if (args.contains("ttlSeconds")) {
                newTtl = static_cast<i64>(std::llround(readDouble(args, "ttlSeconds", 1800.0)));
                if (newTtl < 1 || newTtl > 86400) return {false, "INVALID_ARGUMENT: ttlSeconds out of range"};
            }
            if (nArg) s.name = *nArg;
            if (const auto* t = CommandBus::getArg<std::string>(args, "task")) s.task = *t;
            if (args.contains("ttlSeconds")) s.ttlSeconds = static_cast<u32>(newTtl);
            s.lastSeenMs  = nowMs();
            s.expiresAtMs = s.lastSeenMs + static_cast<i64>(s.ttlSeconds) * 1000ll;
            emitCollabEvent("participant.updated", sid, "",
                            "\"name\":" + jsonEscapeStr(s.name) + ",\"task\":" + jsonEscapeStr(s.task));
            return {true, "{" + collabStatePrefix() + ",\"participant\":" + formatParticipant(s) + "}"};
        });

    bus.registerCommand(
        {"collab.leave", "Leave collaboration and remove this participant's advisory notes.",
         {{"session", ArgType::String, true}}},
        [state, syncCollab, dropCollabSession](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            const bool existed = state->collabSessions.contains(sid);
            if (existed) dropCollabSession(sid, "released");
            return {true, std::string("{\"left\":") + (existed ? "true" : "false") + "}"};
        });

    bus.registerCommand(
        {"collab.participants", "List active participants, current document token, and coordination policy.",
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
        {"collab.claims", "List advisory work notes, optionally filtered by session or hierarchy scope.",
         {{"offset", ArgType::Int, false}, {"limit", ArgType::Int, false}, {"session", ArgType::String, false},
          {"ids", ArgType::Any, false}, {"descendants", ArgType::Bool, false}}},
        [state, readDouble, syncCollab, collabStatePrefix, ownerHashExists, normalizeOwnerToken, claimsIntersect, formatClaim](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const size_t offset = static_cast<size_t>(std::max<i64>(0, static_cast<i64>(std::llround(readDouble(args, "offset", 0.0)))));
            const size_t limit  = static_cast<size_t>(std::clamp<i64>(static_cast<i64>(std::llround(readDouble(args, "limit", 100.0))), 1, 1000));
            const std::string filterSess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            const bool desc = CommandBus::getArg<bool>(args, "descendants") ? *CommandBus::getArg<bool>(args, "descendants") : true;
            CollabClaim scope{};
            scope.descendants = desc;
            if (const auto* idsRaw = CommandBus::getArg<std::string>(args, "ids")) {
                for (const auto& tok : parseJsonStringList(*idsRaw)) {
                    if (!ownerHashExists(tok)) return {false, "NOT_FOUND: Claim filter object not found: " + tok};
                    scope.roots.push_back(normalizeOwnerToken(tok));
                }
            }
            if (scope.roots.empty()) scope.roots.push_back("scene");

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
        {"collab.claim", "Mark objects/groups (or scene) as advisory working scope.",
         {{"session", ArgType::String, true}, {"ids", ArgType::Any, true},
          {"task", ArgType::String, false}, {"descendants", ArgType::Bool, false}}},
        [&scene, state, nowMs, syncCollab, emitCollabEvent, ownerHashExists, normalizeOwnerToken, claimsIntersect, formatClaim](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;

            const std::string& idsRaw = *CommandBus::getArg<std::string>(args, "ids");
            auto rawList = parseJsonStringList(idsRaw);
            if (rawList.empty()) return {false, "INVALID_ARGUMENT: Provide distinct native hashes or scene"};
            std::unordered_set<std::string> seen;
            std::vector<std::string> normRoots;
            for (const auto& tok : rawList) {
                if (!ownerHashExists(tok)) return {false, "NOT_FOUND: Claim object not found: " + tok};
                const std::string n = normalizeOwnerToken(tok);
                if (!seen.insert(n).second) return {false, "INVALID_ARGUMENT: Duplicate claim id"};
                normRoots.push_back(n);
            }
            CollabClaim c{};
            c.id          = scene.allocateFreshGuid().toHex();
            c.sessionId   = sid;
            c.roots       = std::move(normRoots);
            c.descendants = CommandBus::getArg<bool>(args, "descendants") ? *CommandBus::getArg<bool>(args, "descendants") : true;
            c.task        = CommandBus::getArg<std::string>(args, "task") ? *CommandBus::getArg<std::string>(args, "task") : sit->second.task;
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
            emitCollabEvent("claim.created", sid, "",
                            "\"claim\":" + jsonEscapeStr(cid) + ",\"rootCount\":" + std::to_string(c.roots.size()) +
                            ",\"task\":" + jsonEscapeStr(c.task));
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
        {"collab.release", "Release one advisory work note or all notes owned by this participant.",
         {{"session", ArgType::String, true}, {"claim", ArgType::String, false}}},
        [state, nowMs, syncCollab, emitCollabEvent](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;

            const std::string targetClaim = CommandBus::getArg<std::string>(args, "claim") ? *CommandBus::getArg<std::string>(args, "claim") : "";
            if (!targetClaim.empty()) {
                auto cit = state->collabClaims.find(targetClaim);
                if (cit != state->collabClaims.end() && cit->second.sessionId != sid) {
                    return {false, "NOT_OWNER: Only the participant that made this note can release it"};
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
                emitCollabEvent("claim.released", sid, "", "\"count\":" + std::to_string(released.size()));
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
        {"collab.message", "Publish an advisory coordination message, optionally addressed to another participant.",
         {{"session", ArgType::String, true}, {"to", ArgType::String, false}, {"text", ArgType::String, true}}},
        [state, nowMs, syncCollab, emitCollabEvent](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            sit->second.lastSeenMs  = nowMs();
            sit->second.expiresAtMs = sit->second.lastSeenMs + static_cast<i64>(sit->second.ttlSeconds) * 1000ll;
            const std::string& text = *CommandBus::getArg<std::string>(args, "text");
            if (text.empty() || text.size() > 4096u) return {false, "INVALID_ARGUMENT: text must be 1..4096 chars"};
            const std::string to = CommandBus::getArg<std::string>(args, "to") ? *CommandBus::getArg<std::string>(args, "to") : "";
            if (!to.empty() && !state->collabSessions.contains(to)) return {false, "SESSION_EXPIRED: Recipient session not found"};
            emitCollabEvent("message", sid, to,
                            "\"to\":" + (to.empty() ? "null" : jsonEscapeStr(to)) + ",\"text\":" + jsonEscapeStr(text));
            return {true, "{\"cursor\":" + std::to_string(state->collabEventCursor) + ",\"delivered\":true}"};
        });

    bus.registerCommand(
        {"collab.events", "Poll bounded collaboration command/presence/message history using stream and after cursor.",
         {{"session", ArgType::String, false}, {"stream", ArgType::String, false},
          {"after", ArgType::Int, false}, {"limit", ArgType::Int, false}}},
        [state, readDouble, nowMs, syncCollab, collabStatePrefix](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string sess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            if (!sess.empty()) {
                auto sit = state->collabSessions.find(sess);
                if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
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
                if (!ev->extraJson.empty()) oss << "," << ev->extraJson;
                oss << "}";
            }
            oss << "],\"nextCursor\":" << nextCursor
                << ",\"hasMore\":" << (nextCursor < state->collabEventCursor ? "true" : "false")
                << ",\"truncated\":" << (truncated ? "true" : "false")
                << ",\"reset\":" << (reset ? "true" : "false") << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"collab.run", "Run one native command or api.batch with participant attribution, idempotent requestId, and document/revision CAS.",
         {{"session", ArgType::String, true}, {"requestId", ArgType::String, true}, {"name", ArgType::String, true},
          {"args", ArgType::Any, false}, {"document", ArgType::String, false}, {"expected", ArgType::Any, false}}},
        [&bus, &scene, state, nowMs, liveDocRev, syncCollab, emitCollabEvent, formatReceipt, extractJsonStringField](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid   = *CommandBus::getArg<std::string>(args, "session");
            const std::string& reqId = *CommandBus::getArg<std::string>(args, "requestId");
            const std::string& name  = *CommandBus::getArg<std::string>(args, "name");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            {
                auto& sess = sit->second;
                sess.lastSeenMs  = nowMs();
                sess.expiresAtMs = sess.lastSeenMs + static_cast<i64>(sess.ttlSeconds) * 1000ll;
            }

            if (reqId.empty() || reqId.size() > 128u) return {false, "INVALID_ARGUMENT: Invalid requestId"};
            if (name.starts_with("collab.")) return {false, "INVALID_ARGUMENT: Coordination calls do not need collab.run"};

            const std::string argsJson = CommandBus::getArg<std::string>(args, "args") ? *CommandBus::getArg<std::string>(args, "args") : "{}";
            const std::string docPin   = CommandBus::getArg<std::string>(args, "document") ? *CommandBus::getArg<std::string>(args, "document") : "";
            const std::string expJson  = CommandBus::getArg<std::string>(args, "expected") ? *CommandBus::getArg<std::string>(args, "expected") : "";
            const std::string sig = name + "|" + canonicalizeJsonText(argsJson) + "|" + docPin + "|" + canonicalizeJsonText(expJson);

            // Idempotent receipt replay / reuse protection
            auto rit = sit->second.requests.find(reqId);
            if (rit != sit->second.requests.end()) {
                if (rit->second.signature != sig) {
                    return {false, "REQUEST_ID_REUSED: Use the same request ID only for the same command and arguments"};
                }
                return {true, formatReceipt(rit->second, true)};
            }

            // Document token & CAS expected {epoch, revision} preflight before any mutation!
            if (!docPin.empty() && docPin != state->collabDocId) {
                return {false, "CONFLICT: The document has been replaced; reread collaboration state"};
            }
            if (!expJson.empty()) {
                SimpleJson expObj{};
                if (!parseSimpleJson(expJson, expObj) || expObj.k != SimpleJson::K::Obj) {
                    return {false, "INVALID_ARGUMENT: expected must specify epoch and revision"};
                }
                size_t epochCount = 0u, revCount = 0u;
                for (const auto& kv : expObj.o) {
                    if (kv.first == "epoch") ++epochCount;
                    else if (kv.first == "revision") ++revCount;
                }
                const SimpleJson* epochV = expObj.find("epoch");
                const SimpleJson* revV   = expObj.find("revision");
                if (epochCount != 1u || revCount != 1u ||
                    !epochV || epochV->k != SimpleJson::K::Str ||
                    !revV || revV->k != SimpleJson::K::Num || !std::isfinite(revV->n) ||
                    revV->n < 0.0 || revV->n > 9007199254740991.0 || std::trunc(revV->n) != revV->n) {
                    return {false, "INVALID_ARGUMENT: expected must specify string epoch and non-negative integer revision"};
                }
                const u64 expRev = static_cast<u64>(revV->n);
                const u64 curRev = liveDocRev();
                if (epochV->s != state->collabDocEpoch || expRev != curRev) {
                    return {false, "CONFLICT: Scene changed since observation; reread before editing"};
                }
            }

            CollabRequestRecord rec{};
            rec.signature  = sig;
            rec.sessionId  = sid;
            rec.requestId  = reqId;
            rec.name       = name;
            rec.documentId = state->collabDocId;
            rec.startedAtMs = nowMs();
            emitCollabEvent("request.queued", sid, "",
                            "\"requestId\":" + jsonEscapeStr(reqId) + ",\"name\":" + jsonEscapeStr(name));

            const u64 docGenBefore = scene.documentGeneration();
            const u64 revBefore = liveDocRev();
            const std::string callPayload = "{\"op\":\"call\",\"tool\":" + jsonEscapeStr(name) +
                                            ",\"args\":" + (argsJson.empty() ? "{}" : argsJson) + "}";
            // Pin session across executeFrameAiJson and syncCollab so TTL expiry cannot UAF (C-271).
            ++sit->second.pending;
            LocalCallStatus status;
            const std::string rawResp = executeFrameAiJson(callPayload, bus, scene, &status);
            const bool callOk = status.completed;

            // Sync collaboration document token/epoch BEFORE recording finalDocumentId so
            // commands like scene.new/scene.open report the live post-command document ID (C-65 / C29-02).
            syncCollab();

            rec.finishedAtMs    = nowMs();
            rec.finalDocumentId = state->collabDocId;
            rec.ok              = callOk;
            rec.state           = callOk ? "complete" : "failed";
            if (callOk) {
                if (scene.documentGeneration() == docGenBefore && liveDocRev() == revBefore &&
                    !isReadOnlyToolName(name)) {
                    ++state->collabWriteBump;
                }
                rec.resultJson = rawResp;
                rec.resultAvailable = (rawResp.size() <= 262144u);
                if (!rec.resultAvailable) rec.resultJson.clear();
            } else {
                rec.errorCode    = status.errorCode;
                std::string msg;
                if (extractJsonStringField(rawResp, "message", msg)) rec.errorMessage = msg;
                else rec.errorMessage = rawResp;
            }
            if (auto sitAfter = state->collabSessions.find(sid); sitAfter != state->collabSessions.end()) {
                auto& sessAfter = sitAfter->second;
                if (sessAfter.pending > 0u) --sessAfter.pending;
                const i64 doneNow = nowMs();
                sessAfter.lastSeenMs  = doneNow;
                sessAfter.expiresAtMs = doneNow + static_cast<i64>(sessAfter.ttlSeconds) * 1000ll;
                sessAfter.requests[reqId] = rec;
                sessAfter.requestOrder.push_back(reqId);
                if (rec.resultAvailable) {
                    sessAfter.cachedResultOrder.push_back(reqId);
                    sessAfter.cachedResultBytes += rec.resultJson.size();
                }
                // Enforce advertised policy bounds: resultHistory <= 128 cached payloads, resultBytes <= 4 MiB (C-29 / C29-03).
                while ((sessAfter.cachedResultOrder.size() > 128u || sessAfter.cachedResultBytes > 4194304u) &&
                       !sessAfter.cachedResultOrder.empty()) {
                    const std::string oldId = std::move(sessAfter.cachedResultOrder.front());
                    sessAfter.cachedResultOrder.pop_front();
                    if (auto oit = sessAfter.requests.find(oldId); oit != sessAfter.requests.end() && oit->second.resultAvailable) {
                        const size_t sz = oit->second.resultJson.size();
                        sessAfter.cachedResultBytes = (sessAfter.cachedResultBytes >= sz) ? (sessAfter.cachedResultBytes - sz) : 0u;
                        oit->second.resultJson.clear();
                        oit->second.resultAvailable = false;
                    }
                }
                // Bound total stored receipt metadata per session so repeated calls cannot grow RAM unboundedly.
                while (sessAfter.requestOrder.size() > 512u) {
                    const std::string dropId = std::move(sessAfter.requestOrder.front());
                    sessAfter.requestOrder.pop_front();
                    if (auto dit = sessAfter.requests.find(dropId); dit != sessAfter.requests.end()) {
                        if (dit->second.resultAvailable) {
                            const size_t sz = dit->second.resultJson.size();
                            sessAfter.cachedResultBytes = (sessAfter.cachedResultBytes >= sz) ? (sessAfter.cachedResultBytes - sz) : 0u;
                        }
                        sessAfter.requests.erase(dit);
                    }
                }
            }
            emitCollabEvent(callOk ? "request.complete" : "request.failed", sid, "",
                            "\"requestId\":" + jsonEscapeStr(reqId) + ",\"name\":" + jsonEscapeStr(name));
            return {true, formatReceipt(rec, true)};
        });

    bus.registerCommand(
        {"collab.request", "Inspect an attributed request receipt by session and requestId.",
         {{"session", ArgType::String, true}, {"requestId", ArgType::String, true}, {"includeResult", ArgType::Bool, false}}},
        [state, syncCollab, formatReceipt](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& sid   = *CommandBus::getArg<std::string>(args, "session");
            const std::string& reqId = *CommandBus::getArg<std::string>(args, "requestId");
            auto sit = state->collabSessions.find(sid);
            if (sit == state->collabSessions.end()) return {false, "SESSION_EXPIRED: Join collaboration again"};
            auto rit = sit->second.requests.find(reqId);
            if (rit == sit->second.requests.end()) return {false, "NOT_FOUND: Request ID has not been admitted in this session"};
            const bool inc = CommandBus::getArg<bool>(args, "includeResult") ? *CommandBus::getArg<bool>(args, "includeResult") : true;
            return {true, formatReceipt(rit->second, inc)};
        });

    // =========================================================================
    // 14. Canonical Web FrameFields (`fields.read/readBatch/write/list`) & AuthorData (`authorData.get/inspect/replace`)
    //     Preserves legacy native parameter forms while conforming to canonical Web CAS + Undo contracts.
    // =========================================================================
    const auto parseMiniJson = parseMiniJsonValue;

    auto fieldGeneration = [state, observeFieldRevisions, &scene]() -> u64 {
        const u64 replayRev = scene.historyReplayRevision();
        const std::array<u64, 12> observed = observeFieldRevisions();
        const bool replayChanged = (replayRev != state->fieldObservedReplayRev);
        const bool docChanged = (observed[0] != state->fieldObservedRevisions[0]);
        if (replayChanged) {
            state->fieldObservedReplayRev = replayRev;
            state->fieldObservedRevisions = observed;
            if (state->typedFieldCasGeneration >= 9007199254740991ull) state->typedFieldCasExhausted = true;
            else ++state->typedFieldCasGeneration;
            if (!docChanged) {
                state->collabDocEpoch = scene.allocateFreshGuid().toHex();
                state->fieldCasGeneration = 0;
            }
            return state->fieldCasGeneration;
        }
        if (observed != state->fieldObservedRevisions) {
            state->fieldObservedRevisions = observed;
            if (state->typedFieldCasGeneration >= 9007199254740991ull) state->typedFieldCasExhausted = true;
            else ++state->typedFieldCasGeneration;
            if (docChanged) {
                state->fieldCasGeneration = 0;
            } else if (state->fieldCasGeneration >= 9007199254740990ull) {
                state->collabDocEpoch = scene.allocateFreshGuid().toHex();
                state->fieldCasGeneration = 0;
            } else ++state->fieldCasGeneration;
        }
        return state->fieldCasGeneration;
    };

    auto typedFieldRevision = [state, fieldGeneration]() -> std::optional<u64> {
        // fieldGeneration observes documentGeneration itself, including when
        // scene.new resets the separate canonical epoch/revision pair.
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
                                                MiniJson& outVal, std::string& outHwType) -> bool {
        const std::string_view key = spec.key;
        outVal = MiniJson{};
        outHwType.clear();
        auto setNum = [&](f64 v) -> bool {
            if (!std::isfinite(v)) return false;
            outVal.kind = MiniJson::Kind::Number;
            outVal.nVal = (v == 0.0) ? 0.0 : v;
            return true;
        };
        auto setBool = [&](bool b) -> bool {
            outVal.kind = MiniJson::Kind::Bool;
            outVal.bVal = b;
            return true;
        };
        auto setStr = [&](std::string_view s) -> bool {
            if (!fields::validateParamStringUtf8(s)) return false;
            outVal.kind = MiniJson::Kind::String;
            outVal.sVal.assign(s);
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
            if (key == "smoothing")  return setNum(up->smoothing * 1000.0);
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
            if (key == "crease angle")     return setNum(static_cast<f64>(pl->creaseAngleDeg));
            return false;
        }
        if (const auto* sa = scene.stockAssetParams(eid)) {
            if (sa->kind == "car" && key == "color preset") return setStr(sa->preset.empty() ? "blue" : sa->preset);
            if (sa->kind == "human" && key == "type") return setStr(sa->preset.empty() ? "man" : sa->preset);
            if (sa->kind == "human" && key == "pose") return setStr(sa->pose.empty() ? "stand" : sa->pose);
            if (key == "crease angle") return setNum(static_cast<f64>(sa->creaseAngleDeg));
            return false;
        }
        if (typeName == "mesh" && key == "crease angle") {
            const u32 mi = scene.meshIndices()[scene.toDense(eid)];
            if (meshes && mi < meshes->size()) return setNum(static_cast<f64>((*meshes)[mi].creaseAngleDeg));
            return setNum(44.0);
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
    auto serializeMiniJsonValue = [appendF64](const MiniJson& v, std::string& out) {
        out.clear();
        if (v.kind == MiniJson::Kind::String) { author::appendJsonEscaped(out, v.sVal); return; }
        if (v.kind == MiniJson::Kind::Bool) { out = v.bVal ? "true" : "false"; return; }
        if (v.kind == MiniJson::Kind::Number) { appendF64(out, v.nVal); return; }
        out = "null";
    };

    auto valueMatchesEnum = [](const MiniJson& v, const std::vector<std::string>& choices) -> bool {
        if (v.kind != MiniJson::Kind::String) return false;
        for (const auto& c : choices) {
            if (c == v.sVal) return true;
        }
        return false;
    };

    auto checkFieldResponseBudget = [](std::string_view jsonText) -> bool {
        return jsonText.size() <= fields::kMaxResponseBytes;
    };

    struct FieldObservation {
        std::string ownerToken;
        std::string field;
        std::string valueJson;
        std::string descriptorJson;
        std::string availability;
        std::string writeUnavailable;
        bool        hasValue = false;
        bool        isReadWrite = false;
        bool        isMetadata = false;
        MiniJson    rawValue{};
        u64         revision = 0;
        bool        hasRevision = false;
        fields::FieldClassification cls{};
        std::vector<std::string> choices;
    };

    auto buildFieldDescriptor = [&scene, state, fieldGeneration, isFieldAnimated, readTypedParamValue,
                                 serializeMiniJsonValue, valueMatchesEnum, appendF64, appendU64](
                                    const std::string& ownerTok,
                                    EntityId eid,
                                    std::string_view fieldId,
                                    u64 curRev,
                                    f64 observedFrame,
                                    FieldObservation& out) {
        out = FieldObservation{};
        out.ownerToken = ownerTok;
        out.field.assign(fieldId);
        const u32 sl = scene.toDense(eid);
        const Guid128 guid = scene.guids()[sl];
        const std::string typeName = canonicalObjectType(scene, eid);
        const bool isIgnoredPlugin = pluginAuthoring(scene, eid).has_value();
        const bool isAnim = fieldId.starts_with("param:") &&
                            isFieldAnimated(eid, guid, typeName, fieldId, fieldId.substr(6));
        const auto cls = fields::classifyField(typeName, fieldId, isIgnoredPlugin, isAnim, false);
        out.cls = cls;

        std::string& oss = out.descriptorJson;
        oss.reserve(320u);
        oss += "{\"owner\":";
        author::appendJsonEscaped(oss, ownerTok);
        oss += ",\"field\":";
        author::appendJsonEscaped(oss, fieldId);
        if (!cls.supported) {
            out.availability = "unsupported-field";
            oss += ",\"epoch\":";
            author::appendJsonEscaped(oss, state->collabDocEpoch);
            oss += ",\"observedFrame\":";
            appendF64(oss, observedFrame);
            oss += ",\"revision\":null,\"availability\":\"unsupported-field\",\"schemaAvailable\":false}";
            return;
        }

        out.isMetadata = cls.isMetadata;
        out.isReadWrite = cls.isReadWrite;
        out.revision = curRev;
        out.hasRevision = cls.isReadWrite;
        if (!cls.unavailableReason.empty()) out.writeUnavailable.assign(cls.unavailableReason);

        if (cls.isMetadata) {
            const bool isName = (fieldId == "name");
            out.availability = "available";
            out.hasValue = true;
            if (isName) {
                out.rawValue.kind = MiniJson::Kind::String;
                out.rawValue.sVal = scene.names()[sl];
                author::appendJsonEscaped(out.valueJson, out.rawValue.sVal);
                oss += ",\"id\":\"name\",\"label\":\"Name\",\"type\":\"string\",\"unit\":null"
                       ",\"access\":\"read-write\",\"phase\":\"authoring\",\"maxLength\":4096";
            } else {
                out.rawValue.kind = MiniJson::Kind::Bool;
                out.rawValue.bVal = (scene.flags()[sl] & kEntityVisible) != 0u;
                out.valueJson = out.rawValue.bVal ? "true" : "false";
                oss += ",\"id\":\"visible\",\"label\":\"Visible\",\"type\":\"boolean\",\"unit\":null"
                       ",\"access\":\"read-write\",\"phase\":\"authoring\"";
            }
            oss += ",\"value\":";
            oss += out.valueJson;
            oss += ",\"epoch\":";
            author::appendJsonEscaped(oss, state->collabDocEpoch);
            oss += ",\"revision\":";
            appendU64(oss, curRev);
            oss += ",\"availability\":\"available\"}";
            return;
        }

        const auto& spec = *cls.spec;
        std::string hwType;
        const bool gotVal = readTypedParamValue(eid, typeName, spec, out.rawValue, hwType);
        const bool hasChoices = fields::resolveParamChoices(typeName, spec, hwType, out.choices);
        const std::string_view jType = (spec.kind == fields::ValueKind::Boolean) ? "boolean" :
                                       (spec.kind == fields::ValueKind::Number)  ? "number" : "string";
        oss += ",\"id\":";
        author::appendJsonEscaped(oss, fieldId);
        oss += ",\"label\":";
        author::appendJsonEscaped(oss, spec.key);
        oss += ",\"type\":\"";
        oss += jType;
        oss.push_back('"');
        if (hasChoices) {
            oss += ",\"enum\":[";
            for (size_t ci = 0u; ci < out.choices.size(); ++ci) {
                if (ci) oss.push_back(',');
                author::appendJsonEscaped(oss, out.choices[ci]);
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
        if ((spec.flags & fields::kFieldHasMin) != 0u) { oss += ",\"minimum\":"; appendF64(oss, spec.minVal); }
        if ((spec.flags & fields::kFieldHasMax) != 0u) { oss += ",\"maximum\":"; appendF64(oss, spec.maxVal); }
        if ((spec.flags & fields::kFieldIsInteger) != 0u) oss += ",\"integer\":true";
        if (!cls.unavailableReason.empty()) {
            oss += ",\"writeUnavailable\":";
            author::appendJsonEscaped(oss, cls.unavailableReason);
        }

        if (!gotVal) {
            out.availability = "missing-value";
            oss += ",\"availability\":\"missing-value\"}";
        } else {
            const bool validType = hasChoices ? valueMatchesEnum(out.rawValue, out.choices) :
                                   (spec.kind == fields::ValueKind::Boolean ? out.rawValue.kind == MiniJson::Kind::Bool :
                                    spec.kind == fields::ValueKind::Number  ? (out.rawValue.kind == MiniJson::Kind::Number && std::isfinite(out.rawValue.nVal)) :
                                    out.rawValue.kind == MiniJson::Kind::String);
            if (!validType) {
                out.availability = "invalid-value";
                oss += ",\"availability\":\"invalid-value\"}";
            } else {
                out.hasValue = true;
                out.availability = "available";
                serializeMiniJsonValue(out.rawValue, out.valueJson);
                oss += ",\"value\":";
                oss += out.valueJson;
                oss += ",\"availability\":\"available\"}";
            }
        }
        (void)fieldGeneration;
    };

    bus.registerCommand(
        {"fields.list", "List canonical owner fields, or native typed fields when owner is omitted",
         {{"owner", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, state, syncCollab, fieldGeneration, buildFieldDescriptor, typedFieldRevision, checkFieldResponseBudget, appendU64](const CommandArgs& args) -> CommandResult {
            syncCollab();
            std::string out;
            if (const auto* owner = CommandBus::getArg<std::string>(args, "owner")) {
                if (!author_rules::isValidHex32(*owner)) {
                    return {false, "Invalid canonical owner hash", {}, "INVALID_ARGUMENT"};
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
                size_t count = 0u;
                FieldObservation obs{};
                auto appendField = [&](std::string_view fid) -> bool {
                    if (count >= fields::kMaxFieldsPerOwner) return false;
                    buildFieldDescriptor(*owner, id, fid, curRev, obsFrame, obs);
                    if (!obs.cls.supported) return true;
                    if (count > 0u) out.push_back(',');
                    out += obs.descriptorJson;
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
                if (!checkFieldResponseBudget(out)) return {false, "Field response exceeds byte budget", {}, "LIMIT_EXCEEDED"};
                return {true, std::move(out)};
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
        [&scene, state, syncCollab, fieldGeneration, buildFieldDescriptor, typedFieldRevision, checkFieldResponseBudget, appendF64, appendU64](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* owner = CommandBus::getArg<std::string>(args, "owner");
            const auto* field = CommandBus::getArg<std::string>(args, "field");
            if (owner || field) {
                if (!owner || !field) return {false, "Provide both owner and field", {}, "INVALID_ARGUMENT"};
                if (!author_rules::isValidHex32(*owner)) {
                    return {false, "Invalid canonical owner hash", {}, "INVALID_ARGUMENT"};
                }
                if (!fields::validateFieldIdUtf8(*field)) {
                    return {false, "Unsupported native field", {}, "UNSUPPORTED"};
                }
                const auto guid = Guid128::fromHex(*owner);
                const EntityId eid = guid ? scene.findByGuid(*guid) : EntityId::invalid();
                if (!eid.isValid() || !scene.isAlive(eid)) {
                    return {false, "Native owner is missing", {}, "NOT_FOUND"};
                }
                const u64 curRev = fieldGeneration();
                const f64 obsFrame = scene.animation().timeline().currentFrame;
                FieldObservation obs{};
                buildFieldDescriptor(*owner, eid, *field, curRev, obsFrame, obs);
                if (!obs.cls.supported) return {false, "Unsupported native field", {}, "UNSUPPORTED"};
                if (!checkFieldResponseBudget(obs.descriptorJson)) {
                    return {false, "Field response exceeds byte budget", {}, "LIMIT_EXCEEDED"};
                }
                return {true, std::move(obs.descriptorJson)};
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
        [&scene, state, syncCollab, parseMiniJson, fieldGeneration, buildFieldDescriptor, checkFieldResponseBudget, appendF64](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* readsStr = CommandBus::getArg<std::string>(args, "reads");
            if (!readsStr) return {false, "Invalid field batch", {}, "INVALID_ARGUMENT"};
            MiniJson arr{};
            if (!parseMiniJson(*readsStr, arr) || arr.kind != MiniJson::Kind::Array ||
                arr.arr.empty() || arr.arr.size() > fields::kMaxBatchRequests) {
                return {false, "Invalid field batch", {}, "INVALID_ARGUMENT"};
            }
            for (const auto& item : arr.arr) {
                if (!jsonKeys(item, {"owner", "field"})) {
                    return {false, "Invalid field batch item", {}, "INVALID_ARGUMENT"};
                }
                const MiniJson* o = item.get("owner");
                const MiniJson* f = item.get("field");
                if (!o || o->kind != MiniJson::Kind::String || !author_rules::isValidHex32(o->sVal) ||
                    !f || f->kind != MiniJson::Kind::String || !fields::validateFieldIdUtf8(f->sVal)) {
                    return {false, "Invalid field batch item", {}, "INVALID_ARGUMENT"};
                }
            }
            if (const auto* ep = CommandBus::getArg<std::string>(args, "epoch"); ep && *ep != state->collabDocEpoch) {
                return {false, "Field observation epoch changed", {}, "CONFLICT"};
            }
            const u64 curRev = fieldGeneration();
            const f64 obsFrame = scene.animation().timeline().currentFrame;
            std::string body;
            body.reserve(arr.arr.size() * 256u + 128u);
            body += "{\"epoch\":";
            author::appendJsonEscaped(body, state->collabDocEpoch);
            body += ",\"observedFrame\":";
            appendF64(body, obsFrame);
            body += ",\"items\":[";
            FieldObservation obs{};
            for (size_t i = 0; i < arr.arr.size(); ++i) {
                const std::string& ow = arr.arr[i].get("owner")->sVal;
                const std::string& fl = arr.arr[i].get("field")->sVal;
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
                    continue;
                }
                buildFieldDescriptor(ow, eid, fl, curRev, obsFrame, obs);
                body += obs.descriptorJson;
            }
            body += "]}";
            if (!checkFieldResponseBudget(body)) {
                return {false, "Field response exceeds byte budget", {}, "LIMIT_EXCEEDED"};
            }
            return {true, std::move(body)};
        });

    bus.registerCommand(
        {"fields.write", "Atomically write native metadata/parameter fields with CAS + 1 Undo (or legacy typed FrameField)",
         {{"writes", ArgType::Any, false}, {"name", ArgType::String, false}, {"kind", ArgType::String, false},
          {"numValue", ArgType::Double, false}, {"boolValue", ArgType::Bool, false},
          {"value", ArgType::String, false}, {"entity", ArgType::EntityId, false},
          {"expectedRevision", ArgType::Int, false}}},
        [&scene, meshes, state, readDouble, syncCollab, parseMiniJson, buildFieldDescriptor, typedFieldRevision, fieldGeneration, observeFieldRevisions, valueMatchesEnum](const CommandArgs& args) -> CommandResult {
            syncCollab();
            if (args.contains("writes")) {
                const auto* writesStr = CommandBus::getArg<std::string>(args, "writes");
                if (!writesStr) return {false, "Invalid field write batch", {}, "INVALID_ARGUMENT"};
                MiniJson arr{};
                if (!parseMiniJson(*writesStr, arr) || arr.kind != MiniJson::Kind::Array ||
                    arr.arr.empty() || arr.arr.size() > fields::kMaxBatchRequests) {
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
                    std::vector<std::pair<Guid128, std::pair<u32, f32>>> beforeMeshCrease, afterMeshCrease;
                    bool touchedName = false, touchedVis = false, touchedParams = false, touchedMeshCrease = false;
                };
                struct WriteRef {
                    std::string owner;
                    std::string field;
                };
                const u64 curRev = fieldGeneration();
                const f64 obsFrame = scene.animation().timeline().currentFrame;
                std::vector<fields::FieldWriteCheckRow> checkRows;
                checkRows.reserve(arr.arr.size());
                std::vector<WriteRef> refs;
                refs.reserve(arr.arr.size());
                std::unordered_set<std::string> uniqueTargets;
                std::unordered_map<Guid128, OwnerBag, Guid128Hash> bags;
                std::vector<Guid128> bagOrder;

                auto getBag = [&](EntityId eid, Guid128 guid) -> OwnerBag& {
                    auto [it, inserted] = bags.try_emplace(guid);
                    OwnerBag& b = it->second;
                    if (inserted) {
                        b.guid = guid;
                        bagOrder.push_back(guid);
                        const u32 sl = scene.toDense(eid);
                        b.beforeName = scene.names()[sl];
                        b.beforeVis = (scene.flags()[sl] & kEntityVisible) != 0u;
                        if (const auto* ps = scene.paramSolidDesc(eid)) { b.beforeSolid = *ps; b.afterSolid = *ps; }
                        if (const auto* sp = scene.splinePatchParams(eid)) { b.beforePatch = *sp; b.afterPatch = *sp; }
                        if (const auto* up = scene.uniteParams(eid)) { b.beforeUnite = *up; b.afterUnite = *up; }
                        if (const auto* pl = scene.plantParams(eid)) { b.beforePlant = *pl; b.afterPlant = *pl; }
                        if (const auto* cp = scene.cameraParams(eid)) { b.beforeCamera = *cp; b.afterCamera = *cp; }
                        if (const auto* sa = scene.stockAssetParams(eid)) { b.beforeStock = *sa; b.afterStock = *sa; }
                        if (meshes) {
                            const u32 mi = scene.meshIndices()[sl];
                            if (mi < meshes->size()) {
                                b.beforeMeshCrease.push_back({guid, {mi, (*meshes)[mi].creaseAngleDeg}});
                                b.afterMeshCrease.push_back({guid, {mi, (*meshes)[mi].creaseAngleDeg}});
                            }
                            if (scene.kinds()[sl] == EntityKind::StockAsset) {
                                for (EntityId subId : scene.subtreeOf(eid)) {
                                    if (!scene.isAlive(subId)) continue;
                                    const u32 subSlot = scene.toDense(subId);
                                    const u32 sm = scene.meshIndices()[subSlot];
                                    if (sm < meshes->size()) {
                                        const Guid128 sg = scene.guids()[subSlot];
                                        b.beforeMeshCrease.push_back({sg, {sm, (*meshes)[sm].creaseAngleDeg}});
                                        b.afterMeshCrease.push_back({sg, {sm, (*meshes)[sm].creaseAngleDeg}});
                                    }
                                }
                            }
                        }
                    }
                    return b;
                };

                // Pre-apply tree param:type changes before other plant fields so
                // preset defaults never clobber sibling values in the same batch.
                for (const auto& item : arr.arr) {
                    if (!jsonKeys(item, {"owner", "field", "value", "epoch", "revision"})) continue;
                    const MiniJson* ow = item.get("owner");
                    const MiniJson* fl = item.get("field");
                    const MiniJson* vl = item.get("value");
                    const MiniJson* ep = item.get("epoch");
                    const MiniJson* rv = item.get("revision");
                    if (!ow || ow->kind != MiniJson::Kind::String || !author_rules::isValidHex32(ow->sVal) ||
                        !fl || fl->kind != MiniJson::Kind::String || fl->sVal != "param:type" ||
                        !vl || vl->kind != MiniJson::Kind::String ||
                        !ep || ep->kind != MiniJson::Kind::String || ep->sVal != state->collabDocEpoch ||
                        !rv || rv->kind != MiniJson::Kind::Number || std::trunc(rv->nVal) != rv->nVal ||
                        rv->nVal < 0.0 || rv->nVal >= 9007199254740991.0) continue;
                    const auto g = Guid128::fromHex(ow->sVal);
                    const EntityId eid = g ? scene.findByGuid(*g) : EntityId::invalid();
                    if (!eid.isValid() || !scene.isAlive(eid) || !scene.plantParams(eid)) continue;
                    FieldObservation obs{};
                    buildFieldDescriptor(ow->sVal, eid, fl->sVal, curRev, obsFrame, obs);
                    if (!obs.cls.supported || !obs.cls.isReadWrite || !obs.hasRevision ||
                        static_cast<u64>(rv->nVal) != obs.revision || !valueMatchesEnum(*vl, obs.choices)) continue;
                    OwnerBag& bag = getBag(eid, *g);
                    auto& pl = *bag.afterPlant;
                    const auto pr = plants::parsePlantPreset(vl->sVal);
                    if (pl.preset != pr) {
                        const u32 savedSeed = pl.seed;
                        const f64 savedGrowth = pl.growth, savedDay = pl.dayOfYear, savedDensity = pl.density, savedTwig = pl.twigThickness;
                        const f32 savedCrease = pl.creaseAngleDeg;
                        pl = plants::defaultPlantParams(pr, pl.unitScale);
                        pl.seed = savedSeed; pl.growth = savedGrowth; pl.dayOfYear = savedDay;
                        pl.density = savedDensity; pl.twigThickness = savedTwig; pl.creaseAngleDeg = savedCrease;
                        bag.touchedParams = true;
                    }
                }

                for (const auto& item : arr.arr) {
                    fields::FieldWriteCheckRow row{};
                    if (!jsonKeys(item, {"owner", "field", "value", "epoch", "revision"})) {
                        row.flags = fields::kWriteFlagOwnerInvalid;
                        checkRows.push_back(row);
                        refs.push_back({});
                        continue;
                    }
                    const MiniJson* ow = item.get("owner");
                    const MiniJson* fl = item.get("field");
                    const MiniJson* vl = item.get("value");
                    const MiniJson* ep = item.get("epoch");
                    const MiniJson* rv = item.get("revision");
                    const bool ownerOk = ow && ow->kind == MiniJson::Kind::String && author_rules::isValidHex32(ow->sVal);
                    const bool fieldOk = fl && fl->kind == MiniJson::Kind::String && fields::validateFieldIdUtf8(fl->sVal);
                    if (!ownerOk) row.flags |= fields::kWriteFlagOwnerInvalid;
                    if (!fieldOk) row.flags |= fields::kWriteFlagFieldInvalid;
                    if (!vl || !ep || ep->kind != MiniJson::Kind::String || !rv || rv->kind != MiniJson::Kind::Number ||
                        std::trunc(rv->nVal) != rv->nVal || rv->nVal < 0.0 || rv->nVal >= 9007199254740991.0) {
                        row.flags |= fields::kWriteFlagOwnerInvalid;
                        checkRows.push_back(row);
                        refs.push_back({});
                        continue;
                    }
                    refs.push_back({ownerOk ? ow->sVal : "", fieldOk ? fl->sVal : ""});
                    if (ownerOk && fieldOk) {
                        const std::string tkey = ow->sVal + ":" + fl->sVal;
                        if (!uniqueTargets.insert(tkey).second) row.flags |= fields::kWriteFlagDuplicate;
                    }
                    EntityId eid{};
                    Guid128 guid{};
                    if (ownerOk) {
                        if (auto g = Guid128::fromHex(ow->sVal)) {
                            guid = *g;
                            eid = scene.findByGuid(guid);
                        }
                        if (!eid.isValid() || !scene.isAlive(eid)) row.flags |= fields::kWriteFlagMissingOwner;
                    }
                    if (ownerOk && fieldOk && eid.isValid() && scene.isAlive(eid)) {
                        FieldObservation obs{};
                        buildFieldDescriptor(ow->sVal, eid, fl->sVal, curRev, obsFrame, obs);
                        if (!obs.cls.supported) {
                            row.flags |= fields::kWriteFlagUnsupported;
                        } else {
                            if (obs.cls.isReadWrite) row.flags |= fields::kWriteFlagReadWrite;
                            if (!obs.writeUnavailable.empty()) row.flags |= fields::kWriteFlagAnimated;
                            if (ep->sVal == state->collabDocEpoch) row.flags |= fields::kWriteFlagEpochMatch;
                            if (obs.hasRevision && static_cast<u64>(rv->nVal) == obs.revision) row.flags |= fields::kWriteFlagRevisionMatch;
                            if (obs.cls.isMetadata) {
                                row.flags |= fields::kWriteFlagIsMetadata;
                                if (fl->sVal == "name") {
                                    row.flags |= fields::kWriteFlagIsName;
                                    row.valueKind = static_cast<u32>(fields::ValueKind::String);
                                    if (vl->kind == MiniJson::Kind::String) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        if (fields::validateNativeNameUtf8(vl->sVal)) row.flags |= fields::kWriteFlagValueValid;
                                    }
                                } else {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Boolean);
                                    if (vl->kind == MiniJson::Kind::Bool) row.flags |= fields::kWriteFlagTypeOk | fields::kWriteFlagValueValid;
                                }
                            } else {
                                const auto& spec = *obs.cls.spec;
                                if (obs.availability == "available") row.flags |= fields::kWriteFlagValueAvail;
                                if (!obs.choices.empty()) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Enum);
                                    if (vl->kind == MiniJson::Kind::String) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        if (valueMatchesEnum(*vl, obs.choices)) row.flags |= fields::kWriteFlagEnumOk;
                                    }
                                } else if (spec.kind == fields::ValueKind::Number) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Number);
                                    if (vl->kind == MiniJson::Kind::Number && std::isfinite(vl->nVal)) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        row.numValue = vl->nVal;
                                    }
                                    if ((spec.flags & fields::kFieldHasMin) != 0u) { row.flags |= fields::kWriteFlagHasMin; row.minVal = spec.minVal; }
                                    if ((spec.flags & fields::kFieldHasMax) != 0u) { row.flags |= fields::kWriteFlagHasMax; row.maxVal = spec.maxVal; }
                                    if ((spec.flags & fields::kFieldIsInteger) != 0u) row.flags |= fields::kWriteFlagIsInteger;
                                } else if (spec.kind == fields::ValueKind::Boolean) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Boolean);
                                    if (vl->kind == MiniJson::Kind::Bool) row.flags |= fields::kWriteFlagTypeOk | fields::kWriteFlagValueValid;
                                } else if (spec.kind == fields::ValueKind::String) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::String);
                                    if (vl->kind == MiniJson::Kind::String) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        if (fields::validateParamStringUtf8(vl->sVal)) row.flags |= fields::kWriteFlagParamStringOk;
                                    }
                                }
                            }
                            if ((row.flags & (fields::kWriteFlagDuplicate | fields::kWriteFlagUnsupported)) == 0u &&
                                (row.flags & fields::kWriteFlagReadWrite) != 0u &&
                                (row.flags & fields::kWriteFlagEpochMatch) != 0u &&
                                (row.flags & fields::kWriteFlagRevisionMatch) != 0u) {
                                OwnerBag& bag = getBag(eid, guid);
                                if (fl->sVal == "name" && vl->kind == MiniJson::Kind::String) {
                                    if (vl->sVal != *bag.beforeName) { bag.afterName = vl->sVal; bag.touchedName = true; }
                                } else if (fl->sVal == "visible" && vl->kind == MiniJson::Kind::Bool) {
                                    if (vl->bVal != *bag.beforeVis) { bag.afterVis = vl->bVal; bag.touchedVis = true; }
                                } else if (fl->sVal.starts_with("param:")) {
                                    const std::string_view pName = std::string_view(fl->sVal).substr(6);
                                    if (bag.afterSolid && bag.afterSolid->shape == SplineShapeType::Cube && vl->kind == MiniJson::Kind::Number) {
                                        const f64 mm = (vl->nVal == 0.0) ? 0.0 : vl->nVal;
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
                                        if (pName == "mode" && vl->kind == MiniJson::Kind::String) {
                                            const auto m = (vl->sVal == "organic") ? SplinePatchMode::Organic : SplinePatchMode::Cad;
                                            if (np.mode != m) { np.mode = m; bag.touchedParams = true; }
                                        } else if (pName == "subdivision" && vl->kind == MiniJson::Kind::Number) {
                                            const u32 s = static_cast<u32>(vl->nVal);
                                            if (np.subdiv != s) { np.subdiv = s; bag.touchedParams = true; }
                                        } else if (pName == "auto lod" && vl->kind == MiniJson::Kind::Bool) {
                                            if (np.autoLod != vl->bVal) { np.autoLod = vl->bVal; bag.touchedParams = true; }
                                        }
                                    } else if (bag.afterUnite) {
                                        auto& nu = *bag.afterUnite;
                                        if (pName == "resolution" && vl->kind == MiniJson::Kind::Number) {
                                            const u32 r = static_cast<u32>(vl->nVal);
                                            if (nu.resolution != r) { nu.resolution = r; bag.touchedParams = true; }
                                        } else if (pName == "smoothing" && vl->kind == MiniJson::Kind::Number) {
                                            const f64 sm = vl->nVal * 0.001;
                                            if (nu.smoothing != sm) { nu.smoothing = sm; bag.touchedParams = true; }
                                        } else if (pName == "optimize" && vl->kind == MiniJson::Kind::Number) {
                                            const u32 op = static_cast<u32>(vl->nVal);
                                            if (nu.optimize != op) { nu.optimize = op; bag.touchedParams = true; }
                                        } else if (pName == "fast" && vl->kind == MiniJson::Kind::Bool) {
                                            if (nu.fast != vl->bVal) { nu.fast = vl->bVal; bag.touchedParams = true; }
                                        }
                                    } else if (bag.afterCamera && pName == "samples" && vl->kind == MiniJson::Kind::Number) {
                                        const u32 smp = static_cast<u32>(vl->nVal);
                                        if (bag.afterCamera->samples != smp) { bag.afterCamera->samples = smp; bag.touchedParams = true; }
                                    } else if (bag.afterPlant) {
                                        auto& pl = *bag.afterPlant;
                                        if (pName == "type" && vl->kind == MiniJson::Kind::String) {
                                            // Already applied in pre-pass before sibling plant fields.
                                        } else if (pName == "detail" && vl->kind == MiniJson::Kind::String) {
                                            if (pl.detail != vl->sVal) { pl.detail = vl->sVal; bag.touchedParams = true; }
                                        } else if (pName == "height" && vl->kind == MiniJson::Kind::Number && pl.heightMm != vl->nVal) { pl.heightMm = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "trunks" && vl->kind == MiniJson::Kind::Number && pl.trunks != static_cast<u32>(vl->nVal)) { pl.trunks = static_cast<u32>(vl->nVal); bag.touchedParams = true; }
                                        else if (pName == "spread" && vl->kind == MiniJson::Kind::Number && pl.spread != vl->nVal) { pl.spread = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "conifer shape" && vl->kind == MiniJson::Kind::Number && pl.coniferShape != vl->nVal) { pl.coniferShape = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "branching" && vl->kind == MiniJson::Kind::Number && pl.branching != vl->nVal) { pl.branching = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "crookedness" && vl->kind == MiniJson::Kind::Number && pl.crookedness != vl->nVal) { pl.crookedness = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "trunk thickness" && vl->kind == MiniJson::Kind::Number && pl.trunkThickness != vl->nVal) { pl.trunkThickness = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "seed" && vl->kind == MiniJson::Kind::Number && pl.seed != static_cast<u32>(vl->nVal)) { pl.seed = static_cast<u32>(vl->nVal); bag.touchedParams = true; }
                                        else if (pName == "growth" && vl->kind == MiniJson::Kind::Number && pl.growth != vl->nVal) { pl.growth = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "day of year" && vl->kind == MiniJson::Kind::Number && pl.dayOfYear != vl->nVal) { pl.dayOfYear = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "twig thickness" && vl->kind == MiniJson::Kind::Number && pl.twigThickness != vl->nVal) { pl.twigThickness = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "leaf density" && vl->kind == MiniJson::Kind::Number && pl.density != vl->nVal) { pl.density = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "leaf slenderness" && vl->kind == MiniJson::Kind::Number && pl.leafSlenderness != vl->nVal) { pl.leafSlenderness = vl->nVal; bag.touchedParams = true; }
                                        else if (pName == "crease angle" && vl->kind == MiniJson::Kind::Number) {
                                            const f32 ang = static_cast<f32>(vl->nVal);
                                            if (pl.creaseAngleDeg != ang) {
                                                pl.creaseAngleDeg = ang;
                                                for (auto& mc : bag.afterMeshCrease) {
                                                    if (mc.second.second != ang) { mc.second.second = ang; bag.touchedMeshCrease = true; }
                                                }
                                                bag.touchedParams = true;
                                            }
                                        }
                                    } else if (pName == "crease angle" && vl->kind == MiniJson::Kind::Number) {
                                        const f32 ang = static_cast<f32>(vl->nVal);
                                        if (bag.afterStock && bag.afterStock->creaseAngleDeg != ang) {
                                            bag.afterStock->creaseAngleDeg = ang;
                                            bag.touchedParams = true;
                                        }
                                        for (auto& mc : bag.afterMeshCrease) {
                                            if (mc.second.second != ang) { mc.second.second = ang; bag.touchedParams = true; bag.touchedMeshCrease = true; }
                                        }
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
                    if (failedIdx < arr.arr.size()) {
                        const auto& fItem = arr.arr[failedIdx];
                        const MiniJson* ow = fItem.get("owner");
                        const MiniJson* fl = fItem.get("field");
                        const std::string fName = (fl && fl->kind == MiniJson::Kind::String) ? fl->sVal : "";
                        const std::string pKey = fName.starts_with("param:") ? fName.substr(6) : fName;
                        if (verdict == fields::FieldStatus::InvalidArgument && ow && ow->kind == MiniJson::Kind::String &&
                            !author_rules::isValidHex32(ow->sVal)) {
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

                bool wrote = false;
                for (const auto& g : bagOrder) {
                    const auto& b = bags.at(g);
                    if (b.touchedName || b.touchedVis || b.touchedParams) { wrote = true; break; }
                }

                if (wrote) {
                    // Allocate COW mesh slots upfront for any shared crease-angle owners.
                    std::vector<u32> cowMeshLeases;
                    if (meshes) {
                        for (const auto& g : bagOrder) {
                            auto& b = bags.at(g);
                            for (size_t ci = 0u; ci < b.afterMeshCrease.size(); ++ci) {
                                const auto& [mg, pairVal] = b.afterMeshCrease[ci];
                                const f32 targetAng = pairVal.second;
                                const f32 beforeAng = b.beforeMeshCrease[ci].second.second;
                                if (targetAng == beforeAng) continue;
                                const EntityId meid = scene.findByGuid(mg);
                                if (!meid.isValid() || !scene.isAlive(meid)) continue;
                                const u32 curMi = scene.meshIndices()[scene.toDense(meid)];
                                if (curMi >= meshes->size()) continue;
                                bool shared = false;
                                for (u32 si = 0u; si < scene.count(); ++si) {
                                    if (scene.entityIds()[si] != meid && scene.meshIndices()[si] == curMi) {
                                        shared = true;
                                        break;
                                    }
                                }
                                if (shared) {
                                    const u32 newMi = static_cast<u32>(meshes->size());
                                    meshes->push_back((*meshes)[curMi]);
                                    b.afterMeshCrease[ci].second.first = newMi;
                                    cowMeshLeases.push_back(newMi);
                                }
                            }
                        }
                    }

                    std::vector<OwnerBag> changedBags;
                    for (const auto& g : bagOrder) {
                        const auto& b = bags.at(g);
                        if (b.touchedName || b.touchedVis || b.touchedParams) changedBags.push_back(b);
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
                                        const f32 targetAng = pairVal.second;
                                        if (targetMi >= meshes->size()) continue;
                                        const EntityId meid = targetScene.findByGuid(mg);
                                        if (meid.isValid() && targetScene.isAlive(meid)) {
                                            if (targetScene.meshIndices()[targetScene.toDense(meid)] != targetMi) {
                                                targetScene.setMeshIndex(meid, targetMi, (*meshes)[targetMi].sphere);
                                            }
                                        }
                                        if ((*meshes)[targetMi].creaseAngleDeg != targetAng) {
                                            (*meshes)[targetMi].creaseAngleDeg = targetAng;
                                            mesh_edit::recomputeCreaseNormalsPreservingUvs((*meshes)[targetMi]);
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

                    applyBags(scene, changedBags, true);
                    HistoryCustomOp op{};
                    op.approxBytes = changedBags.size() * 512u + 256u;
                    op.meshLeases = std::move(cowMeshLeases);
                    op.sceneUndoFn = [applyBags, items = changedBags](SceneStore& self) {
                        applyBags(self, items, false);
                    };
                    op.sceneRedoFn = [applyBags, items = changedBags](SceneStore& self) {
                        applyBags(self, items, true);
                    };
                    scene.commitHistory(HistoryEntry{"Fields Write", {std::move(op)}});
                    if (meshes && observeFieldRevisions() == state->fieldObservedRevisions) {
                        for (const auto& b : changedBags) {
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
                FieldObservation obs{};
                for (size_t i = 0u; i < refs.size(); ++i) {
                    if (i > 0u) out.push_back(',');
                    const auto guid = Guid128::fromHex(refs[i].owner);
                    const EntityId eid = guid ? scene.findByGuid(*guid) : EntityId::invalid();
                    buildFieldDescriptor(refs[i].owner, eid, refs[i].field, postRev, postFrame, obs);
                    out += obs.descriptorJson;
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

    using AuthorAllocations = std::unordered_map<std::string, std::unordered_set<std::string>>;
    auto syncAuthorReservations = [&scene, state]() {
        if (state->authorReservationDocGen != scene.documentGeneration()) {
            state->authorAllocations.clear();
            state->authorReservationDocGen = scene.documentGeneration();
        }
        // Observe committed/restored records only. Proposed IDs are reserved by
        // the successful writer after the entire envelope has passed preflight.
        for (const auto& [owner, envelope] : scene.authorData().all()) {
            auto& ids = state->authorAllocations[owner.toHex()];
            for (const auto& [id, _] : envelope.records) ids.insert(id);
            ids.insert(envelope.retired.begin(), envelope.retired.end());
            if (ids.empty()) state->authorAllocations.erase(owner.toHex());
        }
    };
    auto authorAllocationPlan = [state](Guid128 owner, const AuthorEnvelope& envelope, AuthorAllocations& next,
                                       std::string& error) -> bool {
        next = state->authorAllocations;
        auto& ids = next[owner.toHex()];
        for (const auto& [id, _] : envelope.records) ids.insert(id);
        ids.insert(envelope.retired.begin(), envelope.retired.end());
        if (ids.empty()) next.erase(owner.toHex());
        size_t count = 0;
        for (const auto& [_, allocated] : next) {
            if (allocated.size() > 4608u) { error = "Author identity reservation owner limit"; return false; }
            count += allocated.size();
        }
        if (next.size() > 4096u || count > 65536u) { error = "Author identity reservation document limit"; return false; }
        return true;
    };
    auto authorEnvelopeBytes = [](const AuthorEnvelope& envelope) -> u64 {
        u64 size = sizeof(AuthorEnvelope);
        for (const auto& [id, record] : envelope.records) {
            size += sizeof(AuthorRecord) + id.size() + record.id.size() + record.name.size() + record.kind.size() +
                    record.format.size() + record.payload.size() + record.rawDataValue.size() + record.rawRefsValue.size();
            for (const auto& ref : record.refsJson) size += sizeof(std::string) + ref.size();
        }
        for (const auto& id : envelope.retired) size += sizeof(std::string) + id.size();
        return size;
    };
    auto commitAuthorEnvelope = [&scene, state, authorEnvelopeBytes](Guid128 owner, const AuthorEnvelope& before,
                                                                    const AuthorEnvelope& after, const std::string& label) {
        scene.authorData().restoreEnvelope(owner, after);
        const SceneStore* origScene = &scene;
        auto restore = [origScene, state, owner](SceneStore& self, const AuthorEnvelope& envelope) {
            // Runtime reservations deliberately outlive this restoration and persist
            // as retired tombstones across HASH save/reopen; a new observation epoch
            // prevents CAS tokens from surviving ABA.
            AuthorEnvelope restored = envelope;
            if (&self == origScene && state) {
                state->collabDocEpoch = self.allocateFreshGuid().toHex();
                if (const auto allocIt = state->authorAllocations.find(owner.toHex());
                    allocIt != state->authorAllocations.end()) {
                    for (const auto& id : allocIt->second) {
                        if (!restored.records.contains(id)) restored.retired.insert(id);
                    }
                }
            }
            self.authorData().restoreEnvelope(owner, restored);
        };
        HistoryCustomOp operation{};
        operation.approxBytes = authorEnvelopeBytes(before) + authorEnvelopeBytes(after) + 256u;
        operation.sceneUndoFn = [restore, before](SceneStore& self) { restore(self, before); };
        operation.sceneRedoFn = [restore, after](SceneStore& self) { restore(self, after); };
        scene.commitHistory(HistoryEntry{label, {std::move(operation)}});
    };
    auto serializeAuthorEnvelope = [&scene, state](const std::string& ownerTok, Guid128 ownerGuid) -> CommandResult {
        const AuthorEnvelope* env = scene.authorData().find(ownerGuid);
        const u64 rev = env ? env->revision : 0ull;
        std::ostringstream oss;
        oss.precision(std::numeric_limits<f64>::max_digits10);
        oss << "{\"owner\":" << jsonEscapeStr(ownerTok)
            << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
            << ",\"data\":{\"version\":" << (env ? env->version : 1u)
            << ",\"revision\":" << rev
            << ",\"records\":[";
        if (env) {
            std::vector<const AuthorRecord*> ordered;
            ordered.reserve(env->records.size());
            for (const auto& [rk, rv] : env->records) ordered.push_back(&rv);
            std::sort(ordered.begin(), ordered.end(), [](const AuthorRecord* a, const AuthorRecord* b) { return a->id < b->id; });
            for (size_t i = 0; i < ordered.size(); ++i) {
                if (i > 0) oss << ",";
                const AuthorRecord& r = *ordered[i];
                oss << "{\"id\":" << jsonEscapeStr(r.id)
                    << ",\"revision\":" << r.revision
                    << ",\"name\":" << jsonEscapeStr(r.name)
                    << ",\"kind\":" << jsonEscapeStr(r.kind)
                    << ",\"refs\":";
                hash::FrameValue refs{};
                if (!r.rawRefsValue.empty()) {
                    if (!hash::decodeFrameValue(r.rawRefsValue, refs) || refs.kind != hash::FrameValue::Kind::Array) {
                        return {false, "Author references contain an invalid binary value"};
                    }
                    const auto refsJson = frameValueJson(refs);
                    if (!refsJson) return {false, "Author references contain a non-JSON binary value"};
                    oss << *refsJson;
                } else {
                    oss << '[';
                    for (size_t ri = 0; ri < r.refsJson.size(); ++ri) { if (ri) oss << ','; oss << r.refsJson[ri]; }
                    oss << ']';
                }
                oss << ",\"payload\":";
                hash::FrameValue data{};
                const bool hasData = !r.rawDataValue.empty();
                if (hasData && !hash::decodeFrameValue(r.rawDataValue, data)) {
                    return {false, "Author payload contains an invalid binary value"};
                }
                const auto dataJson = hasData ? frameValueJson(data) : std::optional<std::string>{};
                if (hasData && !dataJson) return {false, "Author payload contains a non-JSON binary value"};
                if (r.kind == "source") {
                    oss << "{\"language\":" << jsonEscapeStr(r.format) << ",\"text\":" << jsonEscapeStr(r.payload) << '}';
                } else if (r.kind == "opaque" && hasData) {
                    oss << "{\"format\":" << jsonEscapeStr(r.format) << ",\"version\":" << r.payloadVersion
                        << ",\"data\":" << *dataJson << '}';
                } else if (hasData) oss << *dataJson;
                else if (r.format == "application/json") {
                    MiniJson legacyPayload{};
                    std::string error;
                    if (!parseMiniJsonValue(r.payload, legacyPayload)) return {false, "Legacy author JSON payload is malformed"};
                    if (!validAuthorJson(legacyPayload, error)) return {false, error};
                    oss << r.payload;
                }
                else oss << jsonEscapeStr(r.payload);
                oss << "}";
            }
        }
        oss << ']';
        if (env && !env->retired.empty()) {
            std::vector<std::string> retired(env->retired.begin(), env->retired.end());
            std::sort(retired.begin(), retired.end());
            oss << ",\"retired\":[";
            for (size_t i = 0; i < retired.size(); ++i) { if (i) oss << ','; oss << jsonEscapeStr(retired[i]); }
            oss << ']';
        }
        oss << "},\"runtime\":\"managed\"}";
        return {true, oss.str()};
    };

    auto authorEnvelopeToFrameValue = [](const AuthorEnvelope& env) -> hash::FrameValue {
        using FV = hash::FrameValue;
        using K  = FV::Kind;
        auto mkInt = [](u64 v) { FV x{}; x.kind = K::Int; x.intVal = static_cast<i64>(v); return x; };
        auto mkStr = [](std::string s) { FV x{}; x.kind = K::String; x.strVal = std::move(s); return x; };
        FV out{}; out.kind = K::Object;
        out.objectVal.emplace_back("version", mkInt(env.version > 0u ? env.version : 1u));
        out.objectVal.emplace_back("revision", mkInt(env.revision));
        FV recs{}; recs.kind = K::Array;
        std::vector<const AuthorRecord*> ordered;
        ordered.reserve(env.records.size());
        for (const auto& [_, r] : env.records) ordered.push_back(&r);
        std::sort(ordered.begin(), ordered.end(), [](const AuthorRecord* a, const AuthorRecord* b) { return a->id < b->id; });
        for (const AuthorRecord* r : ordered) {
            FV rv{}; rv.kind = K::Object;
            rv.objectVal.emplace_back("id", mkStr(r->id));
            rv.objectVal.emplace_back("revision", mkInt(r->revision));
            rv.objectVal.emplace_back("name", mkStr(r->name));
            rv.objectVal.emplace_back("kind", mkStr(r->kind));
            FV refs{}; refs.kind = K::Array;
            if (!r->rawRefsValue.empty()) {
                hash::FrameValue decoded{};
                if (hash::decodeFrameValue(r->rawRefsValue, decoded) && decoded.kind == K::Array) refs = std::move(decoded);
            } else {
                for (const auto& rj : r->refsJson) {
                    hash::FrameValue elem{};
                    if (author::parseJsonToFrameValue(rj, elem)) refs.arrayVal.push_back(std::move(elem));
                }
            }
            rv.objectVal.emplace_back("refs", std::move(refs));
            FV pv{}; pv.kind = K::Object;
            if (r->kind == "source") {
                pv.objectVal.emplace_back("language", mkStr(r->format));
                pv.objectVal.emplace_back("text", mkStr(r->payload));
            } else if (r->kind == "opaque" && !r->rawDataValue.empty()) {
                pv.objectVal.emplace_back("format", mkStr(r->format));
                FV dv{}; dv.kind = K::Double; dv.dblVal = r->payloadVersion;
                pv.objectVal.emplace_back("version", std::move(dv));
                FV data{};
                if (hash::decodeFrameValue(r->rawDataValue, data)) pv.objectVal.emplace_back("data", std::move(data));
            } else if (!r->rawDataValue.empty()) {
                hash::FrameValue data{};
                if (hash::decodeFrameValue(r->rawDataValue, data)) pv = std::move(data);
            }
            rv.objectVal.emplace_back("payload", std::move(pv));
            recs.arrayVal.push_back(std::move(rv));
        }
        out.objectVal.emplace_back("records", std::move(recs));
        if (!env.retired.empty()) {
            std::vector<std::string> ret(env.retired.begin(), env.retired.end());
            std::sort(ret.begin(), ret.end());
            FV retArr{}; retArr.kind = K::Array;
            for (auto& id : ret) retArr.arrayVal.push_back(mkStr(std::move(id)));
            out.objectVal.emplace_back("retired", std::move(retArr));
        }
        return out;
    };

    auto frameValueToAuthorEnvelope = [](const hash::FrameValue& envFv) -> AuthorEnvelope {
        AuthorEnvelope env{};
        if (const auto* v = envFv.findKey("version")) env.version = static_cast<u32>(std::max<f64>(1.0, v->asNumber(1.0)));
        if (const auto* rv = envFv.findKey("revision")) env.revision = static_cast<u64>(std::max<f64>(0.0, rv->asNumber(0.0)));
        if (const auto* recs = envFv.findKey("records"); recs && recs->kind == hash::FrameValue::Kind::Array) {
            for (const auto& rf : recs->arrayVal) {
                AuthorRecord rec{};
                rec.id = rf.findKey("id")->strVal;
                rec.revision = static_cast<u64>(std::max<f64>(0.0, rf.findKey("revision")->asNumber(0.0)));
                rec.name = rf.findKey("name")->strVal;
                rec.kind = rf.findKey("kind")->strVal;
                const auto* refs = rf.findKey("refs");
                if (refs && refs->kind == hash::FrameValue::Kind::Array) {
                    hash::encodeFrameValue(*refs, rec.rawRefsValue);
                    for (const auto& el : refs->arrayVal) {
                        std::string s;
                        if (author::appendFrameValueJson(el, s)) rec.refsJson.push_back(std::move(s));
                    }
                }
                const auto* payload = rf.findKey("payload");
                if (payload && payload->kind == hash::FrameValue::Kind::Object) {
                    if (rec.kind == "source") {
                        rec.format = payload->findKey("language")->strVal;
                        rec.payload = payload->findKey("text")->strVal;
                    } else if (rec.kind == "opaque") {
                        rec.format = payload->findKey("format")->strVal;
                        rec.payloadVersion = payload->findKey("version")->asNumber(1.0);
                        const auto* data = payload->findKey("data");
                        if (data) {
                            hash::encodeFrameValue(*data, rec.rawDataValue);
                            if (data->kind == hash::FrameValue::Kind::String) rec.payload = data->strVal;
                        }
                    } else if (rec.kind == "schema") {
                        rec.format = "json-schema";
                        hash::encodeFrameValue(*payload, rec.rawDataValue);
                    } else if (rec.kind == "binding") {
                        hash::encodeFrameValue(*payload, rec.rawDataValue);
                    }
                }
                env.records.emplace(rec.id, std::move(rec));
            }
        }
        if (const auto* ret = envFv.findKey("retired"); ret && ret->kind == hash::FrameValue::Kind::Array) {
            for (const auto& item : ret->arrayVal) {
                if (item.kind == hash::FrameValue::Kind::String) env.retired.insert(item.strVal);
            }
        }
        return env;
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
        [&scene, state, syncCollab, fieldGeneration, buildFieldDescriptor, resolveAuthorOwnerStrict, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (auto chk = resolveAuthorOwnerStrict(ow, eid, guid, isScene); !chk.ok) return chk;
            CommandResult base = serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
            if (!base.ok || base.message.empty() || base.message.back() != '}') return base;
            const u64 curRev = fieldGeneration();
            const f64 obsFrame = scene.animation().timeline().currentFrame;
            const AuthorEnvelope* env = scene.authorData().find(guid);
            const AuthorEnvelope* sceneEnv = isScene ? env : scene.authorData().find(Guid128{});
            std::string refsOut;
            refsOut.reserve(256u);
            refsOut += ",\"references\":[";
            bool firstRef = true;
            if (env) {
                std::vector<const AuthorRecord*> ordered;
                ordered.reserve(env->records.size());
                for (const auto& [rk, rv] : env->records) ordered.push_back(&rv);
                std::sort(ordered.begin(), ordered.end(), [](const AuthorRecord* a, const AuthorRecord* b) { return a->id < b->id; });
                for (const AuthorRecord* r : ordered) {
                    hash::FrameValue refsVal{};
                    bool okRefs = false;
                    if (!r->rawRefsValue.empty()) {
                        okRefs = hash::decodeFrameValue(r->rawRefsValue, refsVal) && refsVal.kind == hash::FrameValue::Kind::Array;
                    }
                    if (!okRefs && !r->refsJson.empty()) {
                        refsVal = hash::FrameValue{};
                        refsVal.kind = hash::FrameValue::Kind::Array;
                        for (const auto& rj : r->refsJson) {
                            hash::FrameValue el{};
                            if (author::parseJsonToFrameValue(rj, el)) refsVal.arrayVal.push_back(std::move(el));
                        }
                        okRefs = true;
                    }
                    if (!okRefs) continue;
                    for (size_t ri = 0u; ri < refsVal.arrayVal.size(); ++ri) {
                        const auto& rv = refsVal.arrayVal[ri];
                        if (rv.kind != hash::FrameValue::Kind::Object) continue;
                        std::string refJson;
                        if (!author::appendFrameValueJson(rv, refJson)) continue;
                        const auto* unres = rv.findKey("unresolved");
                        const auto* rk = rv.findKey("kind");
                        const auto* row = rv.findKey("owner");
                        const auto* rid = rv.findKey("id");
                        const auto* rfl = rv.findKey("field");
                        const bool isUnres = (unres && unres->kind == hash::FrameValue::Kind::Bool && unres->boolVal);
                        std::string fieldAvail;
                        std::string_view status = "invalid-reference";
                        if (isUnres) {
                            status = "unresolved-reference";
                        } else if (rk && rk->kind == hash::FrameValue::Kind::String &&
                                   row && row->kind == hash::FrameValue::Kind::String) {
                            if (row->strVal == "scene") {
                                const bool present = rk->strVal == "record" && rid && rid->kind == hash::FrameValue::Kind::String &&
                                                     sceneEnv && sceneEnv->records.contains(rid->strVal);
                                status = author::classifyReferenceStatus(false, true, false, false, rk->strVal, present, "");
                            } else if (const auto og = Guid128::fromHex(row->strVal)) {
                                const EntityId oe = scene.findByGuid(*og);
                                const bool missing = (!oe.isValid() || !scene.isAlive(oe));
                                bool recPresent = false;
                                if (!missing && rk->strVal == "record" && rid && rid->kind == hash::FrameValue::Kind::String) {
                                    const AuthorEnvelope* oEnv = scene.authorData().find(*og);
                                    recPresent = (oEnv && oEnv->records.contains(rid->strVal));
                                } else if (!missing && rk->strVal == "field" && rfl && rfl->kind == hash::FrameValue::Kind::String) {
                                    FieldObservation fObs{};
                                    buildFieldDescriptor(row->strVal, oe, rfl->strVal, curRev, obsFrame, fObs);
                                    fieldAvail = fObs.availability;
                                }
                                status = author::classifyReferenceStatus(false, false, missing, false, rk->strVal, recPresent, fieldAvail);
                            }
                        }
                        if (!firstRef) refsOut.push_back(',');
                        firstRef = false;
                        refsOut += "{\"record\":";
                        author::appendJsonEscaped(refsOut, r->id);
                        refsOut += ",\"index\":";
                        refsOut += std::to_string(ri);
                        refsOut += ",\"ref\":";
                        refsOut += refJson;
                        refsOut += ",\"status\":";
                        author::appendJsonEscaped(refsOut, status);
                        refsOut.push_back('}');
                    }
                }
            }
            refsOut += "]}";
            base.message.pop_back();
            base.message += refsOut;
            return base;
        });

    bus.registerCommand(
        {"authorData.replace", "Atomically replace author records with CAS + 1 Undo (or legacy single record replace)",
         {{"owner", ArgType::String, false}, {"expected", ArgType::Any, false}, {"records", ArgType::Any, false},
          {"id", ArgType::String, false}, {"payload", ArgType::String, false},
          {"kind", ArgType::String, false}, {"format", ArgType::String, false},
          {"entity", ArgType::EntityId, false}, {"expectedRevision", ArgType::Int, false}}},
        [&scene, state, syncCollab, parseMiniJson, resolveAuthorOwnerStrict, serializeAuthorEnvelope,
         authorEnvelopeToFrameValue, frameValueToAuthorEnvelope,
         syncAuthorReservations, authorAllocationPlan, commitAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            syncAuthorReservations();
            const auto* owStr   = CommandBus::getArg<std::string>(args, "owner");
            const auto* expStr  = CommandBus::getArg<std::string>(args, "expected");
            const auto* recsStr = CommandBus::getArg<std::string>(args, "records");
            if (owStr && expStr && recsStr) {
                EntityId eid{};
                Guid128 guid{};
                bool isScene = false;
                if (auto chk = resolveAuthorOwnerStrict(*owStr, eid, guid, isScene); !chk.ok) return chk;
                MiniJson expJ{}, recsJ{};
                if (!parseMiniJson(*expStr, expJ) || expJ.kind != MiniJson::Kind::Object ||
                    !jsonKeys(expJ, {"epoch", "revision"})) {
                    return {false, "expected must be an object with epoch and revision", {}, "INVALID_ARGUMENT"};
                }
                const MiniJson* ep = expJ.get("epoch");
                const MiniJson* rv = expJ.get("revision");
                if (!ep || ep->kind != MiniJson::Kind::String || !rv || rv->kind != MiniJson::Kind::Number ||
                    std::trunc(rv->nVal) != rv->nVal || rv->nVal < 0.0 || rv->nVal >= 9007199254740991.0) {
                    return {false, "expected requires string epoch and integer revision", {}, "INVALID_ARGUMENT"};
                }
                if (!parseMiniJson(*recsStr, recsJ) || recsJ.kind != MiniJson::Kind::Array || recsJ.arr.size() > AuthorDataStore::kMaxRecordsPerOwner) {
                    return {false, "records must be an array of at most 512 records", {}, "INVALID_ARGUMENT"};
                }
                const AuthorEnvelope* curPtr = scene.authorData().find(guid);
                const AuthorEnvelope beforeEnv = curPtr ? *curPtr : AuthorEnvelope{};
                const hash::FrameValue prevFv = authorEnvelopeToFrameValue(beforeEnv);
                std::vector<std::string> allocIds;
                if (const auto allocIt = state->authorAllocations.find(guid.toHex());
                    allocIt != state->authorAllocations.end()) {
                    allocIds.assign(allocIt->second.begin(), allocIt->second.end());
                }
                const auto plan = author::planAuthorReplace(
                    prevFv, allocIds, state->collabDocEpoch, ep->sVal,
                    static_cast<u64>(rv->nVal), jsonFrameValue(recsJ, JsonNumbers::Author));
                if (plan.status != author::AuthorStatus::Ok) {
                    const char* code = author::statusErrorCode(plan.status);
                    return {false, plan.error, {}, code ? code : "INVALID_ARGUMENT"};
                }
                if (!plan.changed) return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
                AuthorEnvelope afterEnv = frameValueToAuthorEnvelope(plan.nextEnvelope);
                std::string validationError;
                AuthorAllocations allocations;
                if (!authorAllocationPlan(guid, afterEnv, allocations, validationError)) {
                    return {false, validationError, {}, "LIMIT_EXCEEDED"};
                }
                commitAuthorEnvelope(guid, beforeEnv, afterEnv, "Replace AuthorData");
                state->authorAllocations = std::move(allocations);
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
                MiniJson legacyPayload{};
                std::string error;
                if (!parseMiniJsonValue(rec.payload, legacyPayload)) return {false, "Legacy author JSON payload is malformed"};
                if (!validAuthorJson(legacyPayload, error)) return {false, error};
            }
            const auto* expRevArg = CommandBus::getArg<i64>(args, "expectedRevision");
            if (expRevArg && *expRevArg < 0) {
                return {false, "AuthorData expectedRevision must be nonnegative"};
            }
            syncAuthorReservations();
            const auto* before = scene.authorData().find(ownerG);
            const AuthorEnvelope beforeEnv = before ? *before : AuthorEnvelope{};
            if (expRevArg && static_cast<u64>(*expRevArg) != beforeEnv.revision) return {false, "CAS revision mismatch"};
            if (rec.id.empty() || rec.id.size() > 128u) return {false, "Invalid authorData record id"};
            const auto allocated = state->authorAllocations.find(ownerG.toHex());
            if (beforeEnv.retired.contains(rec.id) || (!beforeEnv.records.contains(rec.id) &&
                allocated != state->authorAllocations.end() && allocated->second.contains(rec.id))) {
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
            rec.revision = ++afterEnv.revision;
            afterEnv.records[rec.id] = std::move(rec);
            std::string err;
            AuthorAllocations allocations;
            if (!authorAllocationPlan(ownerG, afterEnv, allocations, err)) return {false, err};
            commitAuthorEnvelope(ownerG, beforeEnv, afterEnv, "Replace AuthorData");
            state->authorAllocations = std::move(allocations);
            return {true, "AuthorData saved"};
        });
}

} // namespace frame::editor::ai_detail
