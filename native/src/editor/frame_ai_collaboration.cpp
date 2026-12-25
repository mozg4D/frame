#include "frame_ai_internal.hpp"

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
               scene.documentation().revision() + state->collabWriteBump;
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
    auto syncCollab = [&scene, state, nowMs, liveDocRev, emitCollabEvent, dropCollabSession]() {
        const u64 docGen = scene.documentGeneration();
        if (docGen != state->collabObservedDocGen) {
            state->collabObservedDocGen = docGen;
            state->collabDocId    = scene.allocateFreshGuid().toHex();
            state->collabDocEpoch = state->collabDocId;
            state->collabClaims.clear();
            state->collabClaimOrder.clear();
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

    auto fieldGeneration = [&scene, state]() -> u64 {
        const std::array<u64, 12> observed = {
            scene.documentGeneration(), scene.structureRevision(), scene.transformRevision(), scene.materialRevision(),
            scene.visibilityRevision(), scene.lightRevision(), scene.cadGeneratorRevision(), scene.fields().revision(),
            scene.authorData().globalCasGeneration(), scene.documentation().revision(), scene.programs().revision(), scene.animation().revision()
        };
        if (observed != state->fieldObservedRevisions) {
            state->fieldObservedRevisions = observed;
            if (state->typedFieldCasGeneration >= 9007199254740991ull) state->typedFieldCasExhausted = true;
            else ++state->typedFieldCasGeneration;
            if (state->fieldCasGeneration >= 9007199254740990ull) {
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

    struct FieldObservation {
        std::string ownerToken;
        std::string field;
        std::string valueJson;
        u64         revision = 0;
    };
    auto readCanonicalField = [&scene, state, resolveOwnerEntity, fieldGeneration](const std::string& ownerTok, const std::string& field,
                                                                  FieldObservation& out, std::string& outErr) -> bool {
        EntityId eid{};
        Guid128 guid{};
        bool isScene = false;
        if (!resolveOwnerEntity(ownerTok, eid, guid, isScene) || isScene) {
            outErr = "Unknown field owner: " + ownerTok;
            return false;
        }
        const u32 sl = scene.toDense(eid);
        out.ownerToken = guid.toHex();
        out.field      = field;
        out.revision   = fieldGeneration();

        if (field == "name") {
            out.valueJson = jsonEscapeStr(scene.names()[sl]);
            return true;
        }
        if (field == "visible") {
            out.valueJson = ((scene.flags()[sl] & kEntityVisible) != 0u) ? "true" : "false";
            return true;
        }
        if (field == "enabled") {
            out.valueJson = ((scene.flags()[sl] & kEntityEnabled) != 0u) ? "true" : "false";
            return true;
        }
        if (field.starts_with("param:")) {
            const std::string pName = field.substr(6);
            std::ostringstream nv;
            nv.precision(std::numeric_limits<f64>::max_digits10);
            if (const auto* ps = scene.paramSolidDesc(eid)) {
                if (pName == "size x") { nv << ps->exactSizeX.resolve(ps->sizeX, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "size y") { nv << ps->exactSizeY.resolve(ps->sizeY, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "size z") { nv << ps->exactSizeZ.resolve(ps->sizeZ, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "diameter") { nv << ps->exactDiameter.resolve(ps->diameter, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "outer diameter") { nv << ps->exactOuterDiameter.resolve(ps->outerDiameter, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "inner diameter") { nv << ps->exactInnerDiameter.resolve(ps->innerDiameter, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "height" || pName == "cylinder height") { nv << ps->exactHeight.resolve(ps->height, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "total height") { nv << ps->exactTotalHeight.resolve(ps->totalHeight, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "length") { nv << ps->exactBoltLength.resolve(ps->boltLength, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "angle approximation") { nv << ps->approxAngleDeg; out.valueJson = nv.str(); return true; }
            }
            if (const auto* sp = scene.paramSplineDesc(eid)) {
                if (pName == "side 1") { nv << sp->exactSide1.resolve(sp->side1, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "side 2") { nv << sp->exactSide2.resolve(sp->side2, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "diameter") { nv << sp->exactDiameter.resolve(sp->diameter, 1000.0); out.valueJson = nv.str(); return true; }
                if (pName == "turns") { nv << sp->turns; out.valueJson = nv.str(); return true; }
                if (pName == "pitch") { nv << sp->exactPitch.resolve(sp->pitch, 1000.0); out.valueJson = nv.str(); return true; }
            }
            if (const auto* ep = scene.extrudeParams(eid)) {
                if (pName == "offset") { nv << (ep->depth * 1000.0); out.valueJson = nv.str(); return true; }
            }
        }
        outErr = "Unknown field '" + field + "'";
        return false;
    };

    bus.registerCommand(
        {"fields.list", "List canonical owner fields, or native typed fields when owner is omitted",
         {{"owner", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, state, syncCollab, resolveOwnerEntity, readCanonicalField, typedFieldRevision](const CommandArgs& args) -> CommandResult {
            syncCollab();
            std::ostringstream out;
            if (const auto* owner = CommandBus::getArg<std::string>(args, "owner")) {
                EntityId id{}; Guid128 guid{}; bool root = false;
                if (!resolveOwnerEntity(*owner, id, guid, root) || root) return {false, "Unknown field owner: " + *owner};
                static constexpr std::string_view fields[] = {
                    "name", "visible", "enabled", "param:size x", "param:size y", "param:size z", "param:diameter",
                    "param:outer diameter", "param:inner diameter", "param:height", "param:total height", "param:length",
                    "param:angle approximation", "param:side 1", "param:side 2", "param:turns", "param:pitch", "param:offset"
                };
                out << "{\"owner\":" << jsonEscapeStr(guid.toHex()) << ",\"fields\":[";
                bool first = true;
                for (std::string_view field : fields) {
                    FieldObservation observation{};
                    std::string error;
                    if (!readCanonicalField(*owner, std::string(field), observation, error)) continue;
                    if (!first) out << ',';
                    first = false;
                    out << "{\"owner\":" << jsonEscapeStr(observation.ownerToken)
                        << ",\"field\":" << jsonEscapeStr(field) << ",\"id\":" << jsonEscapeStr(field)
                        << ",\"label\":" << jsonEscapeStr(field.starts_with("param:") ? field.substr(6) : field)
                        << ",\"type\":" << jsonEscapeStr(field == "name" ? "string" : field == "visible" || field == "enabled" ? "boolean" : "number")
                        << ",\"access\":\"read-write\",\"phase\":\"authoring\",\"availability\":\"available\""
                        << ",\"value\":" << observation.valueJson << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
                        << ",\"revision\":" << observation.revision << '}';
                }
                out << "]}";
            } else {
                Guid128 ownerGuid{};
                if (const auto* id = CommandBus::getArg<EntityId>(args, "entity")) {
                    if (!scene.isAlive(*id)) return {false, "Unknown FrameField owner"};
                    ownerGuid = scene.guids()[scene.toDense(*id)];
                }
                auto fields = scene.fields().list(ownerGuid);
                std::sort(fields.begin(), fields.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
                const auto revision = typedFieldRevision();
                if (!revision) return {false, "Legacy FrameField CAS revision capacity exhausted"};
                out << '[';
                for (size_t i = 0; i < fields.size(); ++i) {
                    if (i) out << ',';
                    out << "{\"name\":" << jsonEscapeStr(fields[i].name) << ",\"kind\":" << jsonEscapeStr(fields[i].kind)
                        << ",\"rev\":" << *revision << '}';
                }
                out << ']';
            }
            return {true, out.str()};
        });

    bus.registerCommand(
        {"fields.read", "Read a native metadata/parameter field (Web canonical owner+field or legacy typed name)",
         {{"owner", ArgType::String, false}, {"field", ArgType::String, false},
          {"name", ArgType::String, false}, {"entity", ArgType::EntityId, false}}},
        [&scene, state, syncCollab, readCanonicalField, typedFieldRevision](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* owner = CommandBus::getArg<std::string>(args, "owner");
            const auto* field = CommandBus::getArg<std::string>(args, "field");
            if (owner && field) {
                FieldObservation obs{};
                std::string err;
                if (!readCanonicalField(*owner, *field, obs, err)) return {false, err};
                std::ostringstream oss;
                oss << "{\"owner\":" << jsonEscapeStr(obs.ownerToken)
                    << ",\"field\":" << jsonEscapeStr(obs.field)
                    << ",\"value\":" << obs.valueJson
                    << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
                    << ",\"revision\":" << obs.revision << "}";
                return {true, oss.str()};
            }
            const auto* nm = CommandBus::getArg<std::string>(args, "name");
            if (!nm) return {false, "Provide owner+field or name"};
            Guid128 ownerG{};
            if (const auto* e = CommandBus::getArg<EntityId>(args, "entity")) {
                if (!scene.isAlive(*e)) return {false, "Unknown FrameField owner"};
                ownerG = scene.guids()[scene.toDense(*e)];
            }
            const auto* fe = scene.fields().read(ownerG, *nm);
            if (!fe) return {false, "FrameField not found: " + *nm};
            const auto revision = typedFieldRevision();
            if (!revision) return {false, "Legacy FrameField CAS revision capacity exhausted"};
            std::ostringstream oss;
            oss.precision(17);
            oss << "{\"name\":" << jsonEscapeStr(fe->name) << ",\"kind\":" << jsonEscapeStr(fe->kind)
                << ",\"rev\":" << *revision;
            if (fe->kind == "number") oss << ",\"value\":" << fe->numVal;
            else if (fe->kind == "bool" || fe->kind == "boolean") oss << ",\"value\":" << (fe->boolVal ? "true" : "false");
            else oss << ",\"value\":" << jsonEscapeStr(fe->strVal);
            oss << "}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"fields.readBatch", "Read up to 128 ordered native fields in one synchronous epoch observation",
         {{"reads", ArgType::Any, true}, {"epoch", ArgType::String, false}}},
        [state, syncCollab, parseMiniJson, readCanonicalField](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* readsStr = CommandBus::getArg<std::string>(args, "reads");
            if (!readsStr) return {false, "reads array is required"};
            MiniJson arr{};
            if (!parseMiniJson(*readsStr, arr) || arr.kind != MiniJson::Kind::Array || arr.arr.empty() || arr.arr.size() > 128u) {
                return {false, "reads must be a non-empty array of up to 128 items"};
            }
            if (const auto* ep = CommandBus::getArg<std::string>(args, "epoch"); ep && !ep->empty() && *ep != state->collabDocEpoch) {
                return {false, "CONFLICT: Document epoch changed"};
            }
            std::ostringstream oss;
            oss << "{\"epoch\":" << jsonEscapeStr(state->collabDocEpoch) << ",\"items\":[";
            for (size_t i = 0; i < arr.arr.size(); ++i) {
                const MiniJson* o = arr.arr[i].get("owner");
                const MiniJson* f = arr.arr[i].get("field");
                if (!o || o->kind != MiniJson::Kind::String || !f || f->kind != MiniJson::Kind::String) {
                    return {false, "Each read item requires string owner and field"};
                }
                FieldObservation obs{};
                std::string err;
                if (!readCanonicalField(o->sVal, f->sVal, obs, err)) return {false, err};
                if (i > 0) oss << ",";
                oss << "{\"owner\":" << jsonEscapeStr(obs.ownerToken)
                    << ",\"field\":" << jsonEscapeStr(obs.field)
                    << ",\"value\":" << obs.valueJson
                    << ",\"epoch\":" << jsonEscapeStr(state->collabDocEpoch)
                    << ",\"revision\":" << obs.revision << "}";
            }
            oss << "]}";
            return {true, oss.str()};
        });

    bus.registerCommand(
        {"fields.write", "Atomically write native metadata/parameter fields with CAS + 1 Undo (or legacy typed FrameField)",
         {{"writes", ArgType::Any, false}, {"name", ArgType::String, false}, {"kind", ArgType::String, false},
          {"numValue", ArgType::Double, false}, {"boolValue", ArgType::Bool, false},
          {"value", ArgType::String, false}, {"entity", ArgType::EntityId, false},
          {"expectedRevision", ArgType::Int, false}}},
        [&scene, meshes, state, readDouble, syncCollab, parseMiniJson, resolveOwnerEntity, readCanonicalField, typedFieldRevision, fieldGeneration](const CommandArgs& args) -> CommandResult {
            syncCollab();
            if (const auto* writesStr = CommandBus::getArg<std::string>(args, "writes"); writesStr && !writesStr->empty()) {
                MiniJson arr{};
                if (!parseMiniJson(*writesStr, arr) || arr.kind != MiniJson::Kind::Array || arr.arr.empty() || arr.arr.size() > 128u) {
                    return {false, "writes must be a non-empty array of up to 128 items"};
                }
                struct PendingWrite {
                    Guid128 guid;
                    std::string field;
                    MiniJson val;
                    std::string beforeName;
                    bool beforeBool = false;
                    std::optional<parametric::ParamSolidDesc>  beforeSolid;
                    std::optional<parametric::ParamSplineDesc> beforeSpline;
                    std::optional<cad::ExtrudeParams>          beforeExtrude;
                    std::optional<parametric::ParamSolidDesc>  afterSolid;
                    std::optional<parametric::ParamSplineDesc> afterSpline;
                    std::optional<cad::ExtrudeParams>          afterExtrude;
                    std::string afterName;
                    bool afterBool = false;
                    bool publishParameters = true;
                };
                std::vector<PendingWrite> plan;
                plan.reserve(arr.arr.size());
                std::unordered_set<std::string> targets;
                std::unordered_map<Guid128, size_t, Guid128Hash> parameterPlans;
                // Strict preflight across ALL items before mutating anything!
                for (const auto& item : arr.arr) {
                    const MiniJson* ow = item.get("owner");
                    const MiniJson* fl = item.get("field");
                    const MiniJson* vl = item.get("value");
                    const MiniJson* ep = item.get("epoch");
                    const MiniJson* rv = item.get("revision");
                    if (!ow || ow->kind != MiniJson::Kind::String || !fl || fl->kind != MiniJson::Kind::String ||
                        !vl || !ep || ep->kind != MiniJson::Kind::String || !rv || rv->kind != MiniJson::Kind::Number ||
                        std::trunc(rv->nVal) != rv->nVal || rv->nVal < 0.0 || rv->nVal >= 9007199254740991.0) {
                        return {false, "Invalid field write item"};
                    }
                    if (ep->sVal != state->collabDocEpoch) return {false, "CONFLICT: Field epoch mismatch"};
                    EntityId eid{};
                    Guid128 guid{};
                    bool isScene = false;
                    if (!resolveOwnerEntity(ow->sVal, eid, guid, isScene) || isScene) {
                        return {false, "Unknown field owner: " + ow->sVal};
                    }
                    const std::string key = guid.toHex() + "|" + fl->sVal;
                    if (!targets.insert(key).second) return {false, "Duplicate field target"};
                    const u64 curRev = fieldGeneration();
                    if (static_cast<u64>(rv->nVal) != curRev) return {false, "CONFLICT: Stale field revision"};

                    const u32 sl = scene.toDense(eid);
                    PendingWrite pw{};
                    pw.guid  = guid;
                    pw.field = fl->sVal;
                    pw.val   = *vl;
                    if (pw.field == "name") {
                        if (vl->kind != MiniJson::Kind::String) return {false, "name must be a string"};
                        if (vl->sVal.size() > 4096u || vl->sVal.find('\0') != std::string::npos) {
                            return {false, "INVALID_ARGUMENT: name exceeds 4096 bytes or contains NUL"};
                        }
                        pw.beforeName = scene.names()[sl];
                        pw.afterName  = vl->sVal;
                    } else if (pw.field == "visible") {
                        if (vl->kind != MiniJson::Kind::Bool) return {false, "visible must be a boolean"};
                        pw.beforeBool = (scene.flags()[sl] & kEntityVisible) != 0u;
                        pw.afterBool  = vl->bVal;
                    } else if (pw.field == "enabled") {
                        if (vl->kind != MiniJson::Kind::Bool) return {false, "enabled must be a boolean"};
                        pw.beforeBool = (scene.flags()[sl] & kEntityEnabled) != 0u;
                        pw.afterBool  = vl->bVal;
                    } else if (pw.field.starts_with("param:")) {
                        const std::string pName = pw.field.substr(6);
                        if (scene.animation().findTrack(guid, AnimChannelKind::CustomProperty, pw.field) != nullptr ||
                            scene.animation().findTrack(guid, AnimChannelKind::CustomProperty, pName) != nullptr) {
                            return {false, "UNSUPPORTED: Animated field cannot be written directly via fields.write"};
                        }
                        if (vl->kind != MiniJson::Kind::Number || !std::isfinite(vl->nVal)) {
                            return {false, "Numeric parameter requires a finite number"};
                        }
                        if (const auto* ps = scene.paramSolidDesc(eid)) {
                            pw.beforeSolid = *ps;
                            auto ns = *ps;
                            if (const auto it = parameterPlans.find(guid); it != parameterPlans.end() && plan[it->second].afterSolid) {
                                ns = *plan[it->second].afterSolid;
                            }
                            if (pName == "size x" || pName == "size y" || pName == "size z" || pName == "diameter" ||
                                pName == "outer diameter" || pName == "inner diameter" || pName == "height" ||
                                pName == "cylinder height" || pName == "total height" || pName == "length") {
                                if (vl->nVal <= 0.0) return {false, "Dimension parameter must be > 0"};
                                const f64 metersVal = vl->nVal * 0.001;
                                if (!std::isfinite(metersVal) || !std::isfinite(static_cast<f32>(metersVal)) || std::abs(metersVal) > 1e15) {
                                    return {false, "INVALID_ARGUMENT: Dimension parameter exceeds Float32 geometry range"};
                                }
                                if (pName == "size x") { ns.sizeX = metersVal; ns.exactSizeX.record(vl->nVal, ns.sizeX); }
                                else if (pName == "size y") { ns.sizeY = metersVal; ns.exactSizeY.record(vl->nVal, ns.sizeY); }
                                else if (pName == "size z") { ns.sizeZ = metersVal; ns.exactSizeZ.record(vl->nVal, ns.sizeZ); }
                                else if (pName == "diameter") { ns.diameter = metersVal; ns.exactDiameter.record(vl->nVal, ns.diameter); }
                                else if (pName == "outer diameter") { ns.outerDiameter = metersVal; ns.exactOuterDiameter.record(vl->nVal, ns.outerDiameter); }
                                else if (pName == "inner diameter") { ns.innerDiameter = metersVal; ns.exactInnerDiameter.record(vl->nVal, ns.innerDiameter); }
                                else if (pName == "height" || pName == "cylinder height") { ns.height = metersVal; ns.exactHeight.record(vl->nVal, ns.height); }
                                else if (pName == "total height") { ns.totalHeight = metersVal; ns.exactTotalHeight.record(vl->nVal, ns.totalHeight); }
                                else if (pName == "length") { ns.boltLength = metersVal; ns.exactBoltLength.record(vl->nVal, ns.boltLength); }
                            } else if (pName == "angle approximation") {
                                if (vl->nVal < 3.0 || vl->nVal > 60.0) return {false, "angle approximation must be in 3..60"};
                                ns.approxAngleDeg = vl->nVal;
                            } else {
                                return {false, "Unknown solid parameter: " + pName};
                            }
                            pw.afterSolid = ns;
                        } else if (const auto* sp = scene.paramSplineDesc(eid)) {
                            pw.beforeSpline = *sp;
                            auto ns = *sp;
                            if (const auto it = parameterPlans.find(guid); it != parameterPlans.end() && plan[it->second].afterSpline) {
                                ns = *plan[it->second].afterSpline;
                            }
                            if (vl->nVal <= 0.0) return {false, "Spline dimension must be > 0"};
                            if (pName == "turns") {
                                if (!std::isfinite(vl->nVal) || vl->nVal > 1e6) {
                                    return {false, "INVALID_ARGUMENT: turns exceeds safe geometry range"};
                                }
                                ns.turns = vl->nVal;
                            } else {
                                const f64 metersVal = vl->nVal * 0.001;
                                if (!std::isfinite(metersVal) || !std::isfinite(static_cast<f32>(metersVal)) || std::abs(metersVal) > 1e15) {
                                    return {false, "INVALID_ARGUMENT: Dimension parameter exceeds Float32 geometry range"};
                                }
                                if (pName == "side 1") { ns.side1 = metersVal; ns.exactSide1.record(vl->nVal, ns.side1); }
                                else if (pName == "side 2") { ns.side2 = metersVal; ns.exactSide2.record(vl->nVal, ns.side2); }
                                else if (pName == "diameter") { ns.diameter = metersVal; ns.exactDiameter.record(vl->nVal, ns.diameter); }
                                else if (pName == "pitch") { ns.pitch = metersVal; ns.exactPitch.record(vl->nVal, ns.pitch); }
                                else return {false, "Unknown spline parameter: " + pName};
                            }
                            pw.afterSpline = ns;
                        } else if (const auto* exP = scene.extrudeParams(eid)) {
                            pw.beforeExtrude = *exP;
                            auto ne = *exP;
                            if (const auto it = parameterPlans.find(guid); it != parameterPlans.end() && plan[it->second].afterExtrude) {
                                ne = *plan[it->second].afterExtrude;
                            }
                            if (pName == "offset") {
                                const f64 metersVal = vl->nVal * 0.001;
                                if (!std::isfinite(metersVal) || !std::isfinite(static_cast<f32>(metersVal)) || std::abs(metersVal) > 1e15) {
                                    return {false, "INVALID_ARGUMENT: Dimension parameter exceeds Float32 geometry range"};
                                }
                                ne.depth = metersVal;
                            } else return {false, "Unknown extrude parameter: " + pName};
                            pw.afterExtrude = ne;
                        } else {
                            return {false, "Owner does not support parameter: " + pName};
                        }
                    } else {
                        return {false, "Unsupported field: " + pw.field};
                    }
                    FieldObservation before{};
                    std::string error;
                    MiniJson observed{};
                    if (!readCanonicalField(ow->sVal, fl->sVal, before, error) || !parseMiniJson(before.valueJson, observed)) {
                        return {false, error.empty() ? "Field value is unavailable" : error};
                    }
                    const bool unchanged = (vl->kind == MiniJson::Kind::String && observed.kind == vl->kind && observed.sVal == vl->sVal) ||
                                           (vl->kind == MiniJson::Kind::Bool && observed.kind == vl->kind && observed.bVal == vl->bVal) ||
                                           (vl->kind == MiniJson::Kind::Number && observed.kind == vl->kind && observed.nVal == vl->nVal);
                    if (unchanged) continue;
                    if (pw.afterSolid || pw.afterSpline || pw.afterExtrude) {
                        if (const auto it = parameterPlans.find(guid); it != parameterPlans.end()) plan[it->second].publishParameters = false;
                        parameterPlans[guid] = plan.size();
                    }
                    plan.push_back(std::move(pw));
                }

                // Cross-field invariant check on final aggregated parameters (C14-04b: Tube inner < outer).
                for (const auto& pw : plan) {
                    if (pw.publishParameters && pw.afterSolid &&
                        pw.afterSolid->shape == SplineShapeType::Tube &&
                        pw.afterSolid->innerDiameter >= pw.afterSolid->outerDiameter) {
                        return {false, "INVALID_ARGUMENT: Tube inner diameter must be less than outer diameter"};
                    }
                }

                auto applyPlan = [meshes](SceneStore& targetScene,
                                          const std::vector<PendingWrite>& items,
                                          const std::vector<Guid128>& displacedPeerCams,
                                          bool forward) {
                    bool cadDirty = false;
                    for (const auto& pw : items) {
                        const EntityId eid = targetScene.findByGuid(pw.guid);
                        if (!eid.isValid() || !targetScene.isAlive(eid)) continue;
                        if (pw.field == "name") targetScene.setName(eid, forward ? pw.afterName : pw.beforeName);
                        else if (pw.field == "visible") targetScene.setVisible(eid, forward ? pw.afterBool : pw.beforeBool);
                        else if (pw.field == "enabled") targetScene.setEnabled(eid, forward ? pw.afterBool : pw.beforeBool);
                        else if (pw.publishParameters && pw.beforeSolid && pw.afterSolid) {
                            targetScene.setParamSolidDesc(eid, forward ? *pw.afterSolid : *pw.beforeSolid, false);
                            cadDirty = true;
                        } else if (pw.publishParameters && pw.beforeSpline && pw.afterSpline) {
                            targetScene.setParamSplineDesc(eid, forward ? *pw.afterSpline : *pw.beforeSpline, false);
                            cadDirty = true;
                        } else if (pw.publishParameters && pw.beforeExtrude && pw.afterExtrude) {
                            targetScene.setExtrudeParams(eid, forward ? *pw.afterExtrude : *pw.beforeExtrude, false);
                            cadDirty = true;
                        }
                    }
                    if (!forward) {
                        for (const auto& camGuid : displacedPeerCams) {
                            const EntityId cid = targetScene.findByGuid(camGuid);
                            if (cid.isValid() && targetScene.isAlive(cid)) targetScene.setEnabled(cid, true);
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
                if (plan.empty()) return {true, "{\"epoch\":" + jsonEscapeStr(state->collabDocEpoch) + ",\"written\":0}"};
                std::vector<Guid128> displacedPeerCams;
                bool enablesCamera = false;
                std::unordered_set<Guid128, Guid128Hash> explicitlyTouchedCams;
                for (const auto& pw : plan) {
                    if (pw.field == "enabled") {
                        const EntityId eid = scene.findByGuid(pw.guid);
                        if (eid.isValid() && scene.isAlive(eid) && scene.kinds()[scene.toDense(eid)] == EntityKind::Camera) {
                            explicitlyTouchedCams.insert(pw.guid);
                            if (pw.afterBool) enablesCamera = true;
                        }
                    }
                }
                if (enablesCamera) {
                    for (u32 ci = 0; ci < scene.count(); ++ci) {
                        if (scene.kinds()[ci] == EntityKind::Camera && (scene.flags()[ci] & kEntityEnabled) != 0u &&
                            !explicitlyTouchedCams.contains(scene.guids()[ci])) {
                            displacedPeerCams.push_back(scene.guids()[ci]);
                        }
                    }
                }
                applyPlan(scene, plan, displacedPeerCams, true);
                HistoryCustomOp op{};
                op.approxBytes = plan.size() * 256u + displacedPeerCams.size() * 32u + 256u;
                op.sceneUndoFn = [applyPlan, p = plan, displacedPeerCams](SceneStore& self) {
                    applyPlan(self, p, displacedPeerCams, false);
                };
                op.sceneRedoFn = [applyPlan, p = plan, displacedPeerCams](SceneStore& self) {
                    applyPlan(self, p, displacedPeerCams, true);
                };
                scene.commitHistory(HistoryEntry{"Fields Write", {std::move(op)}});
                return {true, "{\"epoch\":" + jsonEscapeStr(state->collabDocEpoch) +
                              ",\"written\":" + std::to_string(plan.size()) + "}"};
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
            // Runtime reservations deliberately outlive this restoration, and
            // a new observation epoch prevents CAS tokens from surviving ABA.
            if (&self == origScene && state) {
                state->collabDocEpoch = self.allocateFreshGuid().toHex();
            }
            self.authorData().restoreEnvelope(owner, envelope);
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
        oss << "}}";
        return {true, oss.str()};
    };

    bus.registerCommand(
        {"authorData.get", "Read inert scene/object author records without activating plugins",
         {{"owner", ArgType::String, true}}},
        [state, syncCollab, resolveOwnerEntity, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (!resolveOwnerEntity(ow, eid, guid, isScene)) return {false, "Unknown authorData owner: " + ow};
            return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
        });

    bus.registerCommand(
        {"authorData.inspect", "Inspect inert author records and typed reference availability",
         {{"owner", ArgType::String, true}}},
        [state, syncCollab, resolveOwnerEntity, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (!resolveOwnerEntity(ow, eid, guid, isScene)) return {false, "Unknown authorData owner: " + ow};
            return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
        });

    bus.registerCommand(
        {"authorData.replace", "Atomically replace author records with CAS + 1 Undo (or legacy single record replace)",
         {{"owner", ArgType::String, false}, {"expected", ArgType::Any, false}, {"records", ArgType::Any, false},
          {"id", ArgType::String, false}, {"payload", ArgType::String, false},
          {"kind", ArgType::String, false}, {"format", ArgType::String, false},
          {"entity", ArgType::EntityId, false}, {"expectedRevision", ArgType::Int, false}}},
        [&scene, state, syncCollab, parseMiniJson, resolveOwnerEntity, serializeAuthorEnvelope,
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
                if (!resolveOwnerEntity(*owStr, eid, guid, isScene)) return {false, "Unknown authorData owner: " + *owStr};
                MiniJson expJ{}, recsJ{};
                if (!parseMiniJson(*expStr, expJ) || expJ.kind != MiniJson::Kind::Object) {
                    return {false, "expected must be an object with epoch and revision"};
                }
                const MiniJson* ep = expJ.get("epoch");
                const MiniJson* rv = expJ.get("revision");
                if (!ep || ep->kind != MiniJson::Kind::String || !rv || rv->kind != MiniJson::Kind::Number ||
                    std::trunc(rv->nVal) != rv->nVal || rv->nVal < 0.0 || rv->nVal >= 9007199254740991.0) {
                    return {false, "expected requires string epoch and integer revision"};
                }
                if (ep->sVal != state->collabDocEpoch) return {false, "CONFLICT: authorData epoch mismatch"};
                const AuthorEnvelope* curPtr = scene.authorData().find(guid);
                const AuthorEnvelope beforeEnv = curPtr ? *curPtr : AuthorEnvelope{};
                if (static_cast<u64>(rv->nVal) != beforeEnv.revision) {
                    return {false, "CONFLICT: authorData revision mismatch"};
                }
                if (!parseMiniJson(*recsStr, recsJ) || recsJ.kind != MiniJson::Kind::Array || recsJ.arr.size() > AuthorDataStore::kMaxRecordsPerOwner) {
                    return {false, "records must be an array of at most 512 records"};
                }
                std::string validationError;
                if (!validAuthorJson(recsJ, validationError)) return {false, validationError};
                AuthorEnvelope afterEnv = beforeEnv;
                afterEnv.records.clear();
                bool changed = recsJ.arr.size() != beforeEnv.records.size();
                for (const auto& item : recsJ.arr) {
                    AuthorRecord record{};
                    if (!parseAuthorRecord(item, record, validationError)) return {false, validationError};
                    if (afterEnv.records.contains(record.id)) return {false, "Duplicate author record identity"};
                    const auto previous = beforeEnv.records.find(record.id);
                    const auto reserved = state->authorAllocations.find(guid.toHex());
                    if (beforeEnv.retired.contains(record.id) ||
                        (previous == beforeEnv.records.end() && reserved != state->authorAllocations.end() && reserved->second.contains(record.id))) {
                        return {false, "CONFLICT: Author record identity was retired; use a fresh ID"};
                    }
                    const bool same = previous != beforeEnv.records.end() &&
                        previous->second.name == record.name && previous->second.kind == record.kind &&
                        previous->second.format == record.format && previous->second.payload == record.payload &&
                        previous->second.payloadVersion == record.payloadVersion &&
                        previous->second.rawDataValue == record.rawDataValue && previous->second.rawRefsValue == record.rawRefsValue;
                    // Preserve the native server-assigned record revision form;
                    // canonical payloads and references use the Web data model.
                    record.revision = previous == beforeEnv.records.end() ? 0u : previous->second.revision + (same ? 0u : 1u);
                    changed = changed || !same;
                    afterEnv.records.emplace(record.id, std::move(record));
                }
                if (!changed) return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
                for (const auto& [id, _] : beforeEnv.records) if (!afterEnv.records.contains(id)) afterEnv.retired.insert(id);
                if (afterEnv.retired.size() > AuthorDataStore::kMaxRetiredPerOwner) return {false, "Owner retired tombstone cap (4096) reached"};
                afterEnv.revision = beforeEnv.revision + 1u;
                AuthorAllocations allocations;
                if (!authorAllocationPlan(guid, afterEnv, allocations, validationError)) return {false, validationError};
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
