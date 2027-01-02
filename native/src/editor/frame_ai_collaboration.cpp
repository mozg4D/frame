#include "frame_ai_internal.hpp"
#include "editor/author_contract.hpp"
#include "editor/collab_contract.hpp"
#include "editor/fields_contract.hpp"
#include "editor/scene_control_contract.hpp"
#include "scene/scene_store_internal.hpp"

namespace frame::editor::ai_detail {

namespace {

FrameValue failureValue(const collab::FailureInfo& e) {
    auto out = reply::record({{"code", e.code}, {"message", e.message}});
    if (e.completed) reply::field(out, "completed", true);
    return out;
}

FrameValue eventValue(const collab::EventRecord& ev) {
    using Event = collab::EventRecord;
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
            if (d.error) field(out, "error", failureValue(*d.error));
            else if (ev.type == "request.complete") field(out, "error", nullptr);
        }
    }, ev.detail);
    return out;
}

i64 integer(const CommandArgs& args, const char* key, i64 fallback) {
    const auto* n = CommandBus::getArg<i64>(args, key);
    return n ? *n : fallback;
}

std::string payloadKey(std::string_view sid, std::string_view reqId) {
    std::string k;
    k.reserve(sid.size() + 1u + reqId.size());
    k.append(sid);
    k.push_back('\0');
    k.append(reqId);
    return k;
}

} // namespace

void registerCollaborationAndData(CommandBus& bus, SceneStore& scene, std::vector<CanonicalMesh>* meshes,
    const std::shared_ptr<FrameAiSessionState>& state) {

    // =========================================================================
    // 13. Full Canonical Collaboration Coordination (`collab.*`, backed by collab::CollabStore)
    // =========================================================================
    state->collabDocId          = scene.allocateFreshGuid().toHex();
    state->collabDocEpoch       = state->collabDocId;
    state->collabObservedDocGen = scene.documentGeneration();
    state->collabStore.reset(scene.allocateFreshGuid().toHex(),
                             collab::DocumentStamp{state->collabDocId, state->collabDocEpoch, 0u, true});
    state->collabPayloads.clear();

    auto nowMs = [state]() -> i64 {
        if (state->hostNowMsOverride.has_value()) return *state->hostNowMsOverride;
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch()).count();
    };
    auto pruneEvicted = [state](const std::vector<collab::RetainedKey>& evicted) {
        for (const auto& k : evicted) {
            state->collabPayloads.erase(payloadKey(k.sessionId, k.requestId));
        }
    };
    // A single observation token backs both fields and collaboration. Multiple
    // dirty counters can change in one edit. A successful no-op changes none.
    // Published history also covers data-only edits such as mesh crease changes.
    auto observeFieldRevisions = [&scene] {
        return std::array<u64, 14>{
            scene.documentGeneration(), scene.structureRevision(), scene.transformRevision(), scene.materialRevision(),
            scene.visibilityRevision(), scene.lightRevision(), scene.cadGeneratorRevision(), scene.fields().revision(),
            scene.authorData().globalCasGeneration(), scene.documentation().revision(), scene.programs().revision(),
            scene.animation().revision(), scene.undoMark().seq, scene.hostMeshMetaRevision()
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
        if (replaced || replayed || state->fieldCasGeneration >= 9007199254740990ull) {
            state->collabDocEpoch = scene.allocateFreshGuid().toHex();
            state->fieldCasGeneration = 0;
        } else ++state->fieldCasGeneration;
        return state->fieldCasGeneration;
    };
    auto currentDocStamp = [state, fieldGeneration]() -> collab::DocumentStamp {
        if (state->hostDocStampOverride.has_value()) {
            const auto& s = *state->hostDocStampOverride;
            state->collabDocId = s.id;
            state->collabDocEpoch = s.epoch;
            state->fieldCasGeneration = s.revision;
            return s;
        }
        const auto rev = fieldGeneration();
        const auto docGen = state->fieldObservedRevisions[0];
        if (docGen != state->collabObservedDocGen) {
            state->collabObservedDocGen = docGen;
            state->collabDocId = state->collabDocEpoch;
        }
        return collab::DocumentStamp{state->collabDocId, state->collabDocEpoch, rev, true};
    };
    auto syncCollab = [state, nowMs, currentDocStamp, pruneEvicted]() {
        std::vector<collab::RetainedKey> evicted;
        state->collabStore.sync(currentDocStamp(), nowMs(), &evicted);
        pruneEvicted(evicted);
    };
    auto collectOwners = [&scene]() -> std::vector<collab::OwnerRow> {
        const u32 n = scene.count();
        std::vector<collab::OwnerRow> rows;
        rows.reserve(n);
        for (u32 i = 0u; i < n; ++i) {
            const EntityId eid = scene.entityIds()[i];
            const EntityId pid = scene.parentOf(eid);
            std::string pHex;
            if (pid.isValid() && scene.isAlive(pid)) {
                pHex = scene.guids()[scene.toDense(pid)].toHex();
            }
            rows.push_back({scene.guids()[i].toHex(), std::move(pHex)});
        }
        return rows;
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
    auto readIdStrings = [normalizeOwnerToken](const CommandArgs& args, std::vector<std::string>& out) -> CommandResult {
        const ValueArgument raw{args, "ids"};
        const auto& list = raw.value();
        if (!raw || list.kind != FrameValue::Kind::Array || list.arrayVal.empty())
            return {false, "Provide one or more native hashes or scene", {}, "INVALID_ARGUMENT"};
        out.clear();
        out.reserve(list.arrayVal.size());
        for (const auto& token : list.arrayVal) {
            if (token.kind != FrameValue::Kind::String)
                return {false, "Claim IDs must be strings", {}, "INVALID_ARGUMENT"};
            out.push_back(normalizeOwnerToken(token.strVal));
        }
        return {true, ""};
    };

    bus.observeApiCommand = [state, nowMs, currentDocStamp, pruneEvicted](std::string_view name,
            std::span<const std::string_view> targets, const CommandResult* result) {
        const auto* actor = state->collabActor;
        const auto phase = !result ? collab::CommandPhase::Started
                         : result->ok ? collab::CommandPhase::Completed
                         : collab::CommandPhase::Failed;
        const std::string_view errCode = (result && !result->ok)
            ? std::string_view(result->code ? result->code : "COMMAND_FAILED")
            : std::string_view{};
        std::vector<collab::RetainedKey> evicted;
        state->collabStore.observeCommand(
            currentDocStamp(), phase, name,
            actor ? std::string_view(actor->sessionId) : std::string_view{},
            actor ? std::string_view(actor->requestId) : std::string_view{},
            targets, errCode, nowMs(), &evicted);
        pruneEvicted(evicted);
    };

    auto collabStatePrefix = [state]() {
        const auto& d = state->collabStore.document();
        return reply::record({{"stream", state->collabStore.streamId()}, {"cursor", state->collabStore.cursor()},
            {"document", reply::record({{"id", d.id}, {"epoch", d.epoch},
                {"revision", d.revision}, {"ready", d.ready}})},
            {"policy", reply::record({{"defaultTTLSeconds", collab::kDefaultTtlSeconds},
                {"eventHistory", collab::kEventHistory}, {"resultHistory", collab::kResultHistory},
                {"eventBytes", collab::kHistoryBytes}, {"resultBytes", collab::kHistoryBytes},
                {"singleResultBytes", collab::kHistoryBytes}, {"advisory", collab::kAdvisory}})}});
    };
    auto formatParticipant = [](const collab::SessionRecord& s) {
        return reply::record({{"id", s.id}, {"name", s.name}, {"task", s.task},
            {"lastSeenAt", s.lastSeenMs}, {"expiresAt", s.expiresAtMs}, {"pending", s.pending}});
    };
    auto formatClaim = [](const collab::ClaimView& cv) {
        return reply::record({{"id", cv.claim.id}, {"session", cv.claim.sessionId},
            {"roots", reply::list(cv.claim.roots)}, {"descendants", cv.claim.descendants},
            {"task", cv.claim.task}, {"createdAt", cv.claim.createdAtMs},
            {"missing", reply::list(cv.missing)}});
    };
    auto formatReceipt = [](const collab::RequestRecord& r, const std::string& sid,
                            const std::string& reqId, const std::shared_ptr<reply::Data>& payload,
                            bool include) {
        return formatCollabReceipt(r, sid, reqId, payload, include, false);
    };

    bus.registerCommand(Operation::CollabJoin,
        [&scene, state, nowMs, currentDocStamp, pruneEvicted, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            const std::string& name = *CommandBus::getArg<std::string>(args, "name");
            const std::string task = CommandBus::getArg<std::string>(args, "task") ? *CommandBus::getArg<std::string>(args, "task") : "";
            const i64 ttl = integer(args, "ttlSeconds", collab::kDefaultTtlSeconds);
            collab::SessionRecord part{};
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.join(
                currentDocStamp(), scene.allocateFreshGuid().toHex(), name, task, ttl, nowMs(),
                part, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            auto root = collabStatePrefix();
            reply::field(root, "participant", formatParticipant(part));
            return CommandResult::data(std::move(root));
        });

    bus.registerCommand(Operation::CollabUpdate,
        [state, nowMs, currentDocStamp, pruneEvicted, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            const auto* nArg = CommandBus::getArg<std::string>(args, "name");
            const auto* tArg = CommandBus::getArg<std::string>(args, "task");
            const auto* ttlArg = CommandBus::getArg<i64>(args, "ttlSeconds");
            collab::SessionRecord part{};
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.update(
                currentDocStamp(), sid,
                nArg ? std::optional<std::string_view>(*nArg) : std::nullopt,
                tArg ? std::optional<std::string_view>(*tArg) : std::nullopt,
                ttlArg ? std::optional<i64>(*ttlArg) : std::nullopt,
                nowMs(), part, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            auto root = collabStatePrefix();
            reply::field(root, "participant", formatParticipant(part));
            return CommandResult::data(std::move(root));
        });

    bus.registerCommand(Operation::CollabLeave,
        [state, nowMs, currentDocStamp, pruneEvicted](const CommandArgs& args) -> CommandResult {
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            std::vector<collab::RetainedKey> evicted;
            const bool existed = state->collabStore.leave(currentDocStamp(), sid, nowMs(), &evicted);
            pruneEvicted(evicted);
            return CommandResult::fields({{"left", existed}});
        });

    bus.registerCommand(Operation::CollabParticipants,
        [state, nowMs, currentDocStamp, pruneEvicted, collabStatePrefix, formatParticipant](const CommandArgs& args) -> CommandResult {
            std::vector<collab::RetainedKey> evicted;
            auto page = state->collabStore.participants(
                currentDocStamp(), integer(args, "offset", 0), integer(args, "limit", 100), nowMs(), &evicted);
            pruneEvicted(evicted);
            auto root = collabStatePrefix();
            reply::field(root, "items", reply::array());
            reply::field(root, "total", page.total);
            if (page.nextOffset) reply::field(root, "nextOffset", *page.nextOffset);
            else reply::field(root, "nextOffset", nullptr);
            auto result = CommandResult::data(std::move(root));
            result.value->bind(result.value->root, "items", std::move(page.items),
                [formatParticipant](const collab::SessionRecord& item, auto& row) {
                    row = formatParticipant(item);
                });
            return result;
        });

    bus.registerCommand(Operation::CollabClaims,
        [state, nowMs, currentDocStamp, collectOwners, readIdStrings, pruneEvicted, collabStatePrefix, formatClaim](const CommandArgs& args) -> CommandResult {
            const std::string filterSess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            const bool desc = CommandBus::getArg<bool>(args, "descendants") ? *CommandBus::getArg<bool>(args, "descendants") : true;
            std::vector<std::string> ids;
            const bool hasIds = args.contains("ids");
            if (hasIds) {
                if (auto r = readIdStrings(args, ids); !r.ok) return r;
            }
            const auto owners = collectOwners();
            collab::ClaimsPage page{};
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.listClaims(
                currentDocStamp(), filterSess, hasIds, ids, desc, owners,
                integer(args, "offset", 0), integer(args, "limit", 100), nowMs(), page, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            auto root = collabStatePrefix();
            reply::field(root, "items", reply::array());
            reply::field(root, "total", page.total);
            if (page.nextOffset) reply::field(root, "nextOffset", *page.nextOffset);
            else reply::field(root, "nextOffset", nullptr);
            auto result = CommandResult::data(std::move(root));
            result.value->bind(result.value->root, "items", std::move(page.items),
                [formatClaim](const collab::ClaimView& item, auto& row) {
                    row = formatClaim(item);
                });
            return result;
        });

    bus.registerCommand(Operation::CollabClaim,
        [&scene, state, nowMs, currentDocStamp, collectOwners, readIdStrings, pruneEvicted, formatClaim](const CommandArgs& args) -> CommandResult {
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            const auto* taskArg = CommandBus::getArg<std::string>(args, "task");
            const bool desc = CommandBus::getArg<bool>(args, "descendants") ? *CommandBus::getArg<bool>(args, "descendants") : true;
            std::vector<std::string> ids;
            if (auto r = readIdStrings(args, ids); !r.ok) return r;
            const auto owners = collectOwners();
            collab::ClaimResult res{};
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.claim(
                currentDocStamp(), sid, scene.allocateFreshGuid().toHex(), ids,
                taskArg ? std::optional<std::string_view>(*taskArg) : std::nullopt,
                desc, owners, nowMs(), res, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            const size_t count = res.overlaps.size();
            auto result = CommandResult::fields({{"claim", formatClaim(res.claim)}, {"advisory", collab::kAdvisory},
                {"overlaps", reply::array()}, {"overlapCount", count}});
            result.value->bind(result.value->root, "overlaps", std::move(res.overlaps),
                [formatClaim](const collab::ClaimView& item, auto& row) {
                    row = formatClaim(item);
                });
            return result;
        });

    bus.registerCommand(Operation::CollabRelease,
        [state, nowMs, currentDocStamp, pruneEvicted](const CommandArgs& args) -> CommandResult {
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            const std::string targetClaim = CommandBus::getArg<std::string>(args, "claim") ? *CommandBus::getArg<std::string>(args, "claim") : "";
            std::vector<std::string> released;
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.release(
                currentDocStamp(), sid, targetClaim, nowMs(), released, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            return CommandResult::fields({{"released", reply::list(released)}});
        });

    bus.registerCommand(Operation::CollabMessage,
        [state, nowMs, currentDocStamp, pruneEvicted](const CommandArgs& args) -> CommandResult {
            const std::string& sid = *CommandBus::getArg<std::string>(args, "session");
            const std::string& text = *CommandBus::getArg<std::string>(args, "text");
            const std::string to = CommandBus::getArg<std::string>(args, "to") ? *CommandBus::getArg<std::string>(args, "to") : "";
            u64 msgCursor = 0u;
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.message(
                currentDocStamp(), sid, to, text, nowMs(), msgCursor, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            return CommandResult::fields({{"cursor", msgCursor}, {"delivered", true}});
        });

    bus.registerCommand(Operation::CollabEvents,
        [state, nowMs, currentDocStamp, pruneEvicted, collabStatePrefix](const CommandArgs& args) -> CommandResult {
            const std::string sess = CommandBus::getArg<std::string>(args, "session") ? *CommandBus::getArg<std::string>(args, "session") : "";
            const std::string reqStream = CommandBus::getArg<std::string>(args, "stream") ? *CommandBus::getArg<std::string>(args, "stream") : "";
            collab::EventsPage page{};
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.readEvents(
                currentDocStamp(), sess, reqStream,
                integer(args, "after", 0), integer(args, "limit", 100), nowMs(), page, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            auto root = collabStatePrefix();
            reply::field(root, "events", reply::array());
            reply::field(root, "nextCursor", page.nextCursor);
            reply::field(root, "hasMore", page.hasMore);
            reply::field(root, "truncated", page.truncated);
            reply::field(root, "reset", page.reset);
            auto result = CommandResult::data(std::move(root));
            result.value->bind(result.value->root, "events", std::move(page.events),
                [](const collab::EventRecord& ev, auto& row) {
                    row = eventValue(ev);
                });
            return result;
        });

    bus.registerCommand(Operation::CollabRun,
        [&bus, &scene, state, nowMs, currentDocStamp, pruneEvicted, formatReceipt](const CommandArgs& args) -> CommandResult {
            const std::string& sid   = *CommandBus::getArg<std::string>(args, "session");
            const std::string& reqId = *CommandBus::getArg<std::string>(args, "requestId");
            const std::string& name  = *CommandBus::getArg<std::string>(args, "name");

            const ValueArgument payload{args, "args"};
            const auto* pin = CommandBus::getArg<std::string>(args, "document");
            const ValueArgument expected{args, "expected"};
            if (args.contains("args") && payload.value().kind != FrameValue::Kind::Object)
                return {false, "arguments.args must be object", {}, "INVALID_ARGUMENT"};
            bool hasExpected = false;
            std::string expEpoch;
            i64 expRev = 0;
            if (args.contains("expected")) {
                const auto& obj = expected.value();
                if (!expected || obj.objectVal.size() != 2u)
                    return {false, "expected requires only epoch and revision", {}, "INVALID_ARGUMENT"};
                const auto* epoch = obj.findKey("epoch");
                const auto* rev = obj.findKey("revision");
                if (!epoch || epoch->kind != FrameValue::Kind::String || !rev || rev->kind != FrameValue::Kind::Double ||
                    !std::isfinite(rev->dblVal) || rev->dblVal < 0 || rev->dblVal > 9007199254740991. || std::trunc(rev->dblVal) != rev->dblVal)
                    return {false, "expected requires string epoch and non-negative safe integer revision", {}, "INVALID_ARGUMENT"};
                hasExpected = true;
                expEpoch = epoch->strVal;
                expRev   = static_cast<i64>(rev->dblVal);
            }

            FrameValue selector, document, defaults{};
            selector.kind = FrameValue::Kind::String;
            selector.strVal = name;
            defaults.kind = FrameValue::Kind::Object;
            if (pin) { document.kind = FrameValue::Kind::String; document.strVal = *pin; }
            auto* input = payload.request() ? payload.request() : &defaults;
            std::vector<u8> keyBytes;
            {
                const FrameValue* fields[]{&selector, input, &document, &expected.value()};
                if (!hash::encodeFrameValueKey(fields, keyBytes))
                    return {false, "Invalid attributed arguments", {}, "INVALID_ARGUMENT"};
            }

            collab::BeginRunResult beg{};
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.beginRun(
                currentDocStamp(), sid, reqId, name, keyBytes,
                pin != nullptr, pin ? std::string_view(*pin) : std::string_view{},
                hasExpected, expEpoch, expRev, nowMs(), beg, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            if (beg.kind == collab::BeginRunKind::ReplayReceipt) {
                std::shared_ptr<reply::Data> cached;
                if (auto pit = state->collabPayloads.find(payloadKey(sid, reqId)); pit != state->collabPayloads.end()) {
                    cached = pit->second;
                }
                return formatReceipt(beg.receipt, sid, reqId, cached, true);
            }

            LocalCallStatus status;
            std::shared_ptr<reply::Data> captured;
            if (beg.stale) {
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
                status.capture = &captured;
                executeCommand(name, input, bus, scene, &status);
                if (!status.ok && isSuspendForHostEffects(status.errorCode)) {
                    return CommandResult::suspendForHostEffects();
                }
            }

            const std::string_view errCodeView = status.errorCode ? std::string_view(status.errorCode) : std::string_view{};
            const size_t payBytes = collabReplyBytes(captured.get(), errCodeView, status.errorMessage);
            evicted.clear();
            bool retained = false;
            const auto rec = state->collabStore.finishRun(
                currentDocStamp(), sid, reqId, status.completed,
                errCodeView, status.errorMessage, false, payBytes, nowMs(), &evicted, &retained);
            if (status.completed && captured && retained) {
                state->collabPayloads[payloadKey(sid, reqId)] = captured;
            }
            pruneEvicted(evicted);
            // The first caller owns its answer even if payload exceeded retention budget.
            return formatReceipt(rec, sid, reqId, captured, true);
        });

    bus.registerCommand(Operation::CollabRequest,
        [state, nowMs, currentDocStamp, pruneEvicted, formatReceipt](const CommandArgs& args) -> CommandResult {
            const std::string& sid   = *CommandBus::getArg<std::string>(args, "session");
            const std::string& reqId = *CommandBus::getArg<std::string>(args, "requestId");
            collab::RequestRecord rec{};
            std::string err;
            std::vector<collab::RetainedKey> evicted;
            const auto st = state->collabStore.inspectRequest(
                currentDocStamp(), sid, reqId, nowMs(), rec, err, &evicted);
            pruneEvicted(evicted);
            if (st != collab::Status::Ok) return {false, err, {}, collab::statusErrorCode(st)};
            const bool inc = CommandBus::getArg<bool>(args, "includeResult") ? *CommandBus::getArg<bool>(args, "includeResult") : true;
            std::shared_ptr<reply::Data> cached;
            if (inc && rec.resultAvailable) {
                if (auto pit = state->collabPayloads.find(payloadKey(sid, reqId)); pit != state->collabPayloads.end()) {
                    cached = pit->second;
                }
            }
            return formatReceipt(rec, sid, reqId, cached, inc);
        });

    // =========================================================================
    // Owner fields and author records share the document epoch and replay journal.
    // =========================================================================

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

    struct HostParamSpec {
        std::string             key;
        std::string             unit;
        fields::ValueKind       kind      = fields::ValueKind::Number;
        bool                    readWrite = false;
        bool                    unitKnown = false;
        bool                    hasMin    = false;
        bool                    hasMax    = false;
        bool                    isInteger = false;
        f64                     minVal    = 0.0;
        f64                     maxVal    = 0.0;
        std::vector<FrameValue> choices;
    };

    struct FieldObservation {
        fields::FieldClassification  cls{};
        std::string_view             availability;
        FrameValue                   rawValue{};
        std::vector<std::string>     choices;
        bool                         runtimeLoaded = true;
        std::optional<HostParamSpec> hostSpec;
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
    auto describeFields = [state](u64 generation, f64 observedFrame,
                                  std::optional<std::string> epochOverride = std::nullopt) {
        std::string epoch = epochOverride ? std::move(*epochOverride) : state->collabDocEpoch;
        return [epoch = std::move(epoch), generation, observedFrame](const FieldRow& row, FrameValue& out) {
            using reply::field;
            const auto& obs = row.observed;
            const auto& cls = obs.cls;
            fields::FieldObserveInput obsIn{};
            if (obs.availability == "missing-owner") obsIn.flags |= fields::kObsOwnerMissing;
            else if (obs.availability == "ambiguous-owner") obsIn.flags |= fields::kObsOwnerAmbiguous;
            if (cls.supported) obsIn.flags |= fields::kObsSupported;
            if (cls.isMetadata) obsIn.flags |= fields::kObsIsMetadata;
            if (obs.hostSpec) {
                const auto& hs = *obs.hostSpec;
                obsIn.valueKind = static_cast<u32>(hs.kind);
                obsIn.minVal = hs.minVal;
                obsIn.maxVal = hs.maxVal;
                if (hs.readWrite) obsIn.flags |= fields::kObsDeclaredRW;
                if (cls.isAnimated) obsIn.flags |= fields::kObsAnimated;
                if (obs.runtimeLoaded) obsIn.flags |= fields::kObsRuntimeLoaded;
                if (hs.unitKnown) obsIn.flags |= fields::kObsUnitKnown;
                if (hs.hasMin) obsIn.flags |= fields::kObsHasMin;
                if (hs.hasMax) obsIn.flags |= fields::kObsHasMax;
                if (hs.isInteger) obsIn.flags |= fields::kObsIsInteger;
                if (obs.availability != "missing-value") obsIn.flags |= fields::kObsValuePresent;
                if (obs.availability == "available") obsIn.flags |= fields::kObsValueValid;
            } else if (cls.spec) {
                obsIn.valueKind = static_cast<u32>(cls.spec->kind);
                obsIn.minVal = cls.spec->minVal;
                obsIn.maxVal = cls.spec->maxVal;
                if (cls.spec->flags & fields::kFieldReadWrite) obsIn.flags |= fields::kObsDeclaredRW;
                if (cls.isAnimated) obsIn.flags |= fields::kObsAnimated;
                if (obs.runtimeLoaded) obsIn.flags |= fields::kObsRuntimeLoaded;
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
            out.objectVal.reserve(21);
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
                const std::string_view label = obs.hostSpec ? std::string_view(obs.hostSpec->key) : cls.spec->key;
                const std::string_view unit  = obs.hostSpec ? std::string_view(obs.hostSpec->unit) : cls.spec->unit;
                field(out, "label", label);
                if (obs.hostSpec && !obs.hostSpec->choices.empty()) {
                    std::vector<std::string_view> tNames;
                    for (const auto& c : obs.hostSpec->choices) {
                        const std::string_view tn = (c.kind == FrameValue::Kind::String) ? "string" : "number";
                        if (std::find(tNames.begin(), tNames.end(), tn) == tNames.end()) tNames.push_back(tn);
                    }
                    if (tNames.size() == 1u) {
                        field(out, "type", tNames[0]);
                    } else {
                        auto& arr = field(out, "type", reply::array(tNames.size()));
                        for (const auto tn : tNames) reply::item(arr, tn);
                    }
                    auto& choices = field(out, "enum", reply::array(obs.hostSpec->choices.size()));
                    for (const auto& choice : obs.hostSpec->choices) reply::item(choices, choice);
                } else {
                    const auto vk = obs.hostSpec ? obs.hostSpec->kind : cls.spec->kind;
                    field(out, "type", vk == fields::ValueKind::Boolean ? "boolean" :
                                       vk == fields::ValueKind::Number  ? "number" : "string");
                    if (!obs.choices.empty()) {
                        auto& choices = field(out, "enum", reply::array(obs.choices.size()));
                        for (const auto& choice : obs.choices) reply::item(choices, choice);
                    }
                }
                const bool known = desc.unitKnown != 0u;
                if (known) field(out, "unit", unit);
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

    auto valueMatchesHostChoices = [](const FrameValue& v, const std::vector<FrameValue>& choices) -> bool {
        for (const auto& c : choices) {
            if (v.kind != c.kind) continue;
            if (v.kind == FrameValue::Kind::String && v.strVal == c.strVal) return true;
            if (v.kind == FrameValue::Kind::Double && v.dblVal == c.dblVal) return true;
        }
        return false;
    };

    auto parseHostParamSpec = [](const FrameValue& entry, HostParamSpec& out) -> bool {
        if (entry.kind != FrameValue::Kind::Object) return false;
        const auto* keyV = entry.findKey("key");
        const auto* kindV = entry.findKey("valueKind");
        if (!keyV || keyV->kind != FrameValue::Kind::String || keyV->strVal.empty() || keyV->strVal == "object")
            return false;
        if (!fields::validateFieldIdUtf8("param:" + keyV->strVal)) return false;
        if (!kindV || kindV->kind != FrameValue::Kind::String) return false;

        HostParamSpec spec{};
        spec.key = keyV->strVal;
        if (kindV->strVal == "number") spec.kind = fields::ValueKind::Number;
        else if (kindV->strVal == "boolean") spec.kind = fields::ValueKind::Boolean;
        else if (kindV->strVal == "string") spec.kind = fields::ValueKind::String;
        else if (kindV->strVal == "enum") spec.kind = fields::ValueKind::Enum;
        else return false;

        if (spec.kind == fields::ValueKind::Enum) {
            const auto* enumV = entry.findKey("enum");
            if (!enumV || enumV->kind != FrameValue::Kind::Array || enumV->arrayVal.empty()) return false;
            spec.choices.reserve(enumV->arrayVal.size());
            for (const auto& c : enumV->arrayVal) {
                if (c.kind == FrameValue::Kind::String) {
                    if (!fields::validateParamStringUtf8(c.strVal)) return false;
                    spec.choices.push_back(c);
                } else if (c.isNumber()) {
                    const f64 n = c.asNumber();
                    if (!std::isfinite(n)) return false;
                    spec.choices.push_back(FrameValue::makeNumber(n));
                } else {
                    return false;
                }
            }
        }
        spec.readWrite = entry.getBool("readWrite", false);
        if (const auto* unitV = entry.findKey("unit"); unitV && unitV->kind == FrameValue::Kind::String) {
            if (!fields::validateParamStringUtf8(unitV->strVal)) return false;
            spec.unitKnown = entry.getBool("unitKnown", true);
            if (spec.unitKnown) spec.unit = unitV->strVal;
        }
        if (const auto* minV = entry.findKey("minimum"); minV && minV->isNumber()) {
            const f64 n = minV->asNumber();
            if (!std::isfinite(n)) return false;
            spec.hasMin = true;
            spec.minVal = n;
        }
        if (const auto* maxV = entry.findKey("maximum"); maxV && maxV->isNumber()) {
            const f64 n = maxV->asNumber();
            if (!std::isfinite(n)) return false;
            spec.hasMax = true;
            spec.maxVal = n;
        }
        spec.isInteger = entry.getBool("integer", false);
        out = std::move(spec);
        return true;
    };

    auto parseHostFieldsHeader = [&scene, state, fieldGeneration](
                                     const FrameValue& data, std::string& outEpoch, u64& outRev, f64& outObsFrame) -> bool {
        if (data.kind != FrameValue::Kind::Object) return false;
        if (const auto* epV = data.findKey("epoch")) {
            if (epV->kind != FrameValue::Kind::String) return false;
            outEpoch = epV->strVal;
        } else {
            outEpoch = state->collabDocEpoch;
        }
        if (const auto* revV = data.findKey("revision")) {
            if (!revV->isNumber()) return false;
            const f64 rv = revV->asNumber();
            if (!std::isfinite(rv) || std::trunc(rv) != rv || rv < 0.0 || rv > 9007199254740990.0) return false;
            outRev = static_cast<u64>(rv);
        } else {
            outRev = fieldGeneration();
        }
        if (const auto* frmV = data.findKey("observedFrame")) {
            if (!frmV->isNumber()) return false;
            const f64 fv = frmV->asNumber();
            if (!std::isfinite(fv)) return false;
            outObsFrame = fv;
        } else {
            outObsFrame = scene.animation().timeline().currentFrame;
        }
        return true;
    };

    auto hostFieldRow = [&scene, valueMatchesEnum, valueMatchesHostChoices, parseHostParamSpec](
                            const FrameValue& ownerObj, EntityId fallbackEid,
                            const std::string& ownerHex, std::string id) -> FieldRow {
        FieldRow row{ownerHex, std::move(id), {}};
        auto& obs = row.observed;
        if (ownerObj.kind != FrameValue::Kind::Object) {
            obs.availability = "missing-owner";
            return row;
        }
        const std::string status = ownerObj.getString("status");
        if (status == "ambiguous") {
            obs.availability = "ambiguous-owner";
            return row;
        }
        if (status != "ok") {
            obs.availability = "missing-owner";
            return row;
        }
        if (row.id == "name" || row.id == "visible") {
            obs.cls = fields::classifyField("", row.id, false, false, false);
            obs.availability = "available";
            if (row.id == "name") {
                if (const auto* nv = ownerObj.findKey("name"); nv && nv->kind == FrameValue::Kind::String) {
                    obs.rawValue = *nv;
                } else if (fallbackEid.isValid() && scene.isAlive(fallbackEid)) {
                    reply::assign(obs.rawValue, scene.names()[scene.toDense(fallbackEid)]);
                } else {
                    reply::assign(obs.rawValue, "");
                }
            } else {
                if (const auto* vv = ownerObj.findKey("visible"); vv && vv->kind == FrameValue::Kind::Bool) {
                    obs.rawValue = *vv;
                } else if (fallbackEid.isValid() && scene.isAlive(fallbackEid)) {
                    reply::assign(obs.rawValue, (scene.flags()[scene.toDense(fallbackEid)] & kEntityVisible) != 0u);
                } else {
                    reply::assign(obs.rawValue, true);
                }
            }
            return row;
        }
        if (!row.id.starts_with("param:") || !fields::validateFieldIdUtf8(row.id)) {
            obs.availability = "unsupported-field";
            return row;
        }
        const std::string_view paramKey = std::string_view(row.id).substr(6);
        if (paramKey.empty() || paramKey == "object" || ownerObj.getBool("ignoredPlugin", false)) {
            obs.availability = "unsupported-field";
            return row;
        }
        const bool isPlugin = ownerObj.getBool("isPlugin", false);
        obs.runtimeLoaded = ownerObj.getBool("runtimeLoaded", !isPlugin);
        bool isAnim = false;
        if (const auto* animV = ownerObj.findKey("animated"); animV && animV->kind == FrameValue::Kind::Array) {
            for (const auto& el : animV->arrayVal) {
                if (el.kind == FrameValue::Kind::String && el.strVal == row.id) {
                    isAnim = true;
                    break;
                }
            }
        }
        const auto readParamScalar = [&](std::string_view key, FrameValue& dst, bool& present) -> bool {
            present = false;
            const auto* paramsV = ownerObj.findKey("params");
            if (!paramsV || paramsV->kind != FrameValue::Kind::Object) return false;
            const auto* valV = paramsV->findKey(key);
            if (!valV) return false;
            present = true;
            if (valV->kind == FrameValue::Kind::Null || valV->kind == FrameValue::Kind::Undefined) return false;
            if (valV->kind == FrameValue::Kind::Int) {
                dst = FrameValue::makeNumber(static_cast<f64>(valV->intVal));
                return true;
            }
            if (valV->kind == FrameValue::Kind::Bool ||
                valV->kind == FrameValue::Kind::Double ||
                valV->kind == FrameValue::Kind::String) {
                dst = *valV;
                return true;
            }
            return false;
        };

        if (const auto* schemaV = ownerObj.findKey("schema"); schemaV && schemaV->kind == FrameValue::Kind::Array) {
            HostParamSpec hspec{};
            bool found = false;
            for (const auto& entry : schemaV->arrayVal) {
                if (entry.kind == FrameValue::Kind::Object && entry.getString("key") == paramKey &&
                    parseHostParamSpec(entry, hspec)) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                obs.availability = "unsupported-field";
                return row;
            }
            const bool writable = hspec.readWrite && !isAnim;
            obs.cls.supported = true;
            obs.cls.isMetadata = false;
            obs.cls.isAnimated = isAnim;
            obs.cls.isReadWrite = writable;
            obs.cls.schemaAvail = true;
            obs.cls.access = writable ? fields::FieldAccess::ReadWrite : fields::FieldAccess::ReadOnly;
            obs.cls.phase = writable ? fields::FieldPhase::Authoring : fields::FieldPhase::Current;
            obs.cls.kind = hspec.kind;
            if (hspec.readWrite && isAnim) obs.cls.unavailableReason = "animated-field";

            bool present = false;
            const bool gotScalar = readParamScalar(hspec.key, obs.rawValue, present);
            if (!present) {
                obs.availability = "missing-value";
            } else if (!gotScalar) {
                obs.availability = "invalid-value";
            } else {
                const bool validType = !hspec.choices.empty()
                    ? valueMatchesHostChoices(obs.rawValue, hspec.choices)
                    : (hspec.kind == fields::ValueKind::Boolean ? obs.rawValue.kind == FrameValue::Kind::Bool
                     : hspec.kind == fields::ValueKind::Number  ? (obs.rawValue.kind == FrameValue::Kind::Double && std::isfinite(obs.rawValue.dblVal))
                     : (obs.rawValue.kind == FrameValue::Kind::String && fields::validateParamStringUtf8(obs.rawValue.strVal)));
                obs.availability = validType ? "available" : "invalid-value";
            }
            obs.hostSpec = std::move(hspec);
            return row;
        }

        const std::string typeName = ownerObj.getString("type");
        obs.cls = fields::classifyField(typeName, row.id, false, isAnim, false);
        if (!obs.cls.supported) {
            obs.availability = "unsupported-field";
            return row;
        }
        const auto& spec = *obs.cls.spec;
        std::string hwType;
        if (spec.flags & fields::kFieldDynHwSize) {
            SplineShapeType st = SplineShapeType::Nut;
            if (typeName == "washer") st = SplineShapeType::Washer;
            else if (typeName == "bolt") st = SplineShapeType::Bolt;
            std::string_view rawType;
            if (const auto* htV = ownerObj.findKey("hardwareType"); htV && htV->kind == FrameValue::Kind::String) {
                rawType = htV->strVal;
            } else if (const auto* paramsV = ownerObj.findKey("params"); paramsV && paramsV->kind == FrameValue::Kind::Object) {
                if (const auto* tv = paramsV->findKey("type"); tv && tv->kind == FrameValue::Kind::String) {
                    rawType = tv->strVal;
                }
            }
            if (!rawType.empty()) {
                const auto validTypes = parametric::hardwareTypesForShape(st);
                if (std::find(validTypes.begin(), validTypes.end(), rawType) != validTypes.end()) {
                    hwType = std::string(rawType);
                }
            }
        }
        const bool hasChoices = fields::resolveParamChoices(typeName, spec, hwType, obs.choices);
        bool present = false;
        const bool gotScalar = readParamScalar(spec.key, obs.rawValue, present);
        if (!present) {
            obs.availability = "missing-value";
        } else if (!gotScalar) {
            obs.availability = "invalid-value";
        } else {
            const bool validType = hasChoices
                ? valueMatchesEnum(obs.rawValue, obs.choices)
                : (spec.kind == fields::ValueKind::Boolean ? obs.rawValue.kind == FrameValue::Kind::Bool
                 : spec.kind == fields::ValueKind::Number  ? (obs.rawValue.kind == FrameValue::Kind::Double && std::isfinite(obs.rawValue.dblVal))
                 : (obs.rawValue.kind == FrameValue::Kind::String && fields::validateParamStringUtf8(obs.rawValue.strVal)));
            obs.availability = validType ? "available" : "invalid-value";
        }
        return row;
    };

    bus.registerCommand(Operation::FieldsList,
        [&scene, meshes, state, syncCollab, fieldGeneration, fieldRow, describeFields,
         parseHostFieldsHeader, hostFieldRow](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* owner = CommandBus::getArg<std::string>(args, "owner");
            if (!owner || !author_rules::isValidHex32(*owner)) {
                return {false, "Canonical native owner hash required", {}, "INVALID_ARGUMENT"};
            }
            const auto guid = Guid128::fromHex(*owner);
            const EntityId id = guid ? scene.findByGuid(*guid) : EntityId::invalid();
            if (!id.isValid() || !scene.isAlive(id)) {
                return {false, "Native owner is missing", {}, "NOT_FOUND"};
            }
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 rSlot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(rSlot);
                if (!rep) {
                    auto ownersReq = reply::array(1);
                    reply::item(ownersReq, *owner);
                    fx->queueRequest(rSlot, reply::record({
                        {"phase", "query"},
                        {"owners", std::move(ownersReq)},
                        {"allFields", true},
                        {"fields", reply::array()}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                std::string liveEpoch;
                u64 liveRev = 0u;
                f64 liveObsFrame = 0.0;
                if (!parseHostFieldsHeader(rep->data, liveEpoch, liveRev, liveObsFrame)) {
                    return {false, "Invalid fields query reply", {}, "INVALID_ARGUMENT"};
                }
                const auto* ownersV = rep->data.findKey("owners");
                if (!ownersV || ownersV->kind != FrameValue::Kind::Array || ownersV->arrayVal.size() != 1u ||
                    ownersV->arrayVal[0].kind != FrameValue::Kind::Object) {
                    return {false, "Invalid fields query owners reply", {}, "INVALID_ARGUMENT"};
                }
                const auto& ownerObj = ownersV->arrayVal[0];
                const std::string status = ownerObj.getString("status");
                if (status == "missing") return {false, "Native owner is missing", {}, "NOT_FOUND"};
                if (status == "ambiguous") return {false, "Ambiguous native owner", {}, "NOT_FOUND"};
                if (status != "ok") return {false, "Invalid fields query owner status", {}, "INVALID_ARGUMENT"};

                auto out = reply::object(2);
                reply::field(out, "owner", *owner);
                auto& fieldsOut = reply::field(out, "fields", reply::array());
                const auto describe = describeFields(liveRev, liveObsFrame, std::move(liveEpoch));
                auto appendHost = [&](std::string fid) {
                    const auto row = hostFieldRow(ownerObj, id, *owner, std::move(fid));
                    if (row.observed.cls.supported) describe(row, fieldsOut.arrayVal.emplace_back());
                };
                appendHost("name");
                appendHost("visible");
                if (!ownerObj.getBool("ignoredPlugin", false)) {
                    if (const auto* schemaV = ownerObj.findKey("schema"); schemaV && schemaV->kind == FrameValue::Kind::Array) {
                        for (const auto& entry : schemaV->arrayVal) {
                            if (entry.kind != FrameValue::Kind::Object) continue;
                            const auto* keyV = entry.findKey("key");
                            if (!keyV || keyV->kind != FrameValue::Kind::String || keyV->strVal.empty()) continue;
                            appendHost("param:" + keyV->strVal);
                        }
                    } else {
                        const std::string typeName = ownerObj.getString("type");
                        for (const auto& spec : fields::nativeParamsForType(typeName))
                            appendHost("param:" + std::string(spec.key));
                    }
                }
                return CommandResult::data(std::move(out));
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
        });

    bus.registerCommand(Operation::FieldsRead,
        [&scene, meshes, state, syncCollab, fieldGeneration, fieldRow, describeFields,
         parseHostFieldsHeader, hostFieldRow](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const auto* owner = CommandBus::getArg<std::string>(args, "owner");
            const auto* field = CommandBus::getArg<std::string>(args, "field");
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
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                const u32 rSlot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(rSlot);
                if (!rep) {
                    auto ownersReq = reply::array(1);
                    reply::item(ownersReq, *owner);
                    auto fieldsReq = reply::array(1);
                    reply::item(fieldsReq, *field);
                    fx->queueRequest(rSlot, reply::record({
                        {"phase", "query"},
                        {"owners", std::move(ownersReq)},
                        {"allFields", false},
                        {"fields", std::move(fieldsReq)}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                std::string liveEpoch;
                u64 liveRev = 0u;
                f64 liveObsFrame = 0.0;
                if (!parseHostFieldsHeader(rep->data, liveEpoch, liveRev, liveObsFrame)) {
                    return {false, "Invalid fields query reply", {}, "INVALID_ARGUMENT"};
                }
                const auto* ownersV = rep->data.findKey("owners");
                if (!ownersV || ownersV->kind != FrameValue::Kind::Array || ownersV->arrayVal.size() != 1u ||
                    ownersV->arrayVal[0].kind != FrameValue::Kind::Object) {
                    return {false, "Invalid fields query owners reply", {}, "INVALID_ARGUMENT"};
                }
                const auto& ownerObj = ownersV->arrayVal[0];
                const std::string status = ownerObj.getString("status");
                if (status == "missing") return {false, "Native owner is missing", {}, "NOT_FOUND"};
                if (status == "ambiguous") return {false, "Ambiguous native owner", {}, "NOT_FOUND"};
                if (status != "ok") return {false, "Invalid fields query owner status", {}, "INVALID_ARGUMENT"};

                const auto row = hostFieldRow(ownerObj, eid, *owner, *field);
                if (!row.observed.cls.supported) return {false, "Unsupported native field", {}, "UNSUPPORTED"};
                FrameValue out;
                describeFields(liveRev, liveObsFrame, std::move(liveEpoch))(row, out);
                return CommandResult::data(std::move(out));
            }
            const u64 curRev = fieldGeneration();
            const f64 obsFrame = scene.animation().timeline().currentFrame;
            const auto row = fieldRow(eid, *owner, *field);
            if (!row.observed.cls.supported) return {false, "Unsupported native field", {}, "UNSUPPORTED"};
            FrameValue out;
            describeFields(curRev, obsFrame)(row, out);
            return CommandResult::data(std::move(out));
        });

    bus.registerCommand(Operation::FieldsReadBatch,
        [&scene, meshes, state, syncCollab, fieldGeneration, fieldRow, describeFields,
         parseHostFieldsHeader, hostFieldRow](const CommandArgs& args) -> CommandResult {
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
            const auto* ep = CommandBus::getArg<std::string>(args, "epoch");
            if (!meshes && state->effects) {
                std::unordered_map<std::string_view, size_t> ownerSlots;
                ownerSlots.reserve(arr.arrayVal.size());
                std::vector<EntityId> queriedEids;
                queriedEids.reserve(arr.arrayVal.size());
                auto ownersReq = reply::array();
                std::unordered_set<std::string_view> seenFields;
                seenFields.reserve(arr.arrayVal.size());
                auto fieldsReq = reply::array();

                for (const auto& item : arr.arrayVal) {
                    const std::string& ow = item.findKey("owner")->strVal;
                    const std::string& fld = item.findKey("field")->strVal;
                    if (seenFields.insert(fld).second) reply::item(fieldsReq, fld);
                    if (ownerSlots.contains(ow)) continue;
                    const auto guid = Guid128::fromHex(ow);
                    const EntityId eid = guid ? scene.findByGuid(*guid) : EntityId::invalid();
                    if (eid.isValid() && scene.isAlive(eid)) {
                        ownerSlots.emplace(ow, queriedEids.size());
                        queriedEids.push_back(eid);
                        reply::item(ownersReq, ow);
                    }
                }
                auto* fx = state->effects;
                const u32 rSlot = fx->nextRequestSlot();
                auto* rep = fx->replyFor(rSlot);
                if (!rep) {
                    auto req = reply::record({
                        {"phase", "query"},
                        {"owners", std::move(ownersReq)},
                        {"allFields", false},
                        {"fields", std::move(fieldsReq)}
                    });
                    if (ep) reply::field(req, "epoch", *ep);
                    fx->queueRequest(rSlot, std::move(req));
                    return CommandResult::suspendForHostEffects();
                }
                if (!rep->ok) return finishHostReply(*rep);
                std::string liveEpoch;
                u64 liveRev = 0u;
                f64 liveObsFrame = 0.0;
                if (!parseHostFieldsHeader(rep->data, liveEpoch, liveRev, liveObsFrame)) {
                    return {false, "Invalid fields query reply", {}, "INVALID_ARGUMENT"};
                }
                if (ep && *ep != liveEpoch) {
                    return {false, "Field observation epoch changed", {}, "CONFLICT"};
                }
                const auto* ownersV = rep->data.findKey("owners");
                if (!ownersV || ownersV->kind != FrameValue::Kind::Array ||
                    ownersV->arrayVal.size() != queriedEids.size()) {
                    return {false, "Invalid fields query owners reply", {}, "INVALID_ARGUMENT"};
                }
                auto out = reply::object(3);
                reply::field(out, "epoch", liveEpoch);
                reply::field(out, "observedFrame", liveObsFrame);
                reply::field(out, "items", reply::array());
                std::vector<FieldRow> rows;
                rows.reserve(arr.arrayVal.size());
                for (const auto& item : arr.arrayVal) {
                    const std::string& ow = item.findKey("owner")->strVal;
                    const std::string& fld = item.findKey("field")->strVal;
                    const auto it = ownerSlots.find(ow);
                    if (it == ownerSlots.end()) {
                        FieldRow missingRow{ow, fld, {}};
                        missingRow.observed.availability = "missing-owner";
                        rows.push_back(std::move(missingRow));
                    } else {
                        rows.push_back(hostFieldRow(ownersV->arrayVal[it->second], queriedEids[it->second], ow, fld));
                    }
                }
                auto result = CommandResult::data(std::move(out));
                result.value->bind(result.value->root, "items", std::move(rows),
                                   describeFields(liveRev, liveObsFrame, std::move(liveEpoch)));
                return result;
            }
            if (ep && *ep != state->collabDocEpoch) {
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

    bus.registerCommand(Operation::FieldsWrite,
        [&bus, &scene, meshes, state, syncCollab, observeField, fieldRow, describeFields, fieldGeneration,
         observeFieldRevisions, valueMatchesEnum, valueMatchesHostChoices, parseHostFieldsHeader,
         hostFieldRow](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const ValueArgument writesInput{args, "writes"};
            if (!writesInput) return {false, "Invalid field write batch", {}, "INVALID_ARGUMENT"};
            const auto& arr = writesInput.value();
            if (arr.kind != FrameValue::Kind::Array ||
                arr.arrayVal.empty()) {
                return {false, "Invalid field write batch", {}, "INVALID_ARGUMENT"};
            }
            if (!meshes && state->effects) {
                auto* fx = state->effects;
                auto parseRevision = [](const FrameValue* rv, u64& outRev) -> bool {
                    if (!rv || !rv->isNumber()) return false;
                    const f64 n = rv->asNumber();
                    if (!std::isfinite(n) || std::trunc(n) != n || n < 0.0 || n >= 9007199254740991.0) return false;
                    outRev = static_cast<u64>(n);
                    return true;
                };
                auto formatWriteError = [&](fields::FieldStatus verdict, u32 failedIdx) -> CommandResult {
                    std::string errMsg = fields::statusErrorMessage(verdict);
                    if (verdict == fields::FieldStatus::AmbiguousOwner) {
                        errMsg = "Ambiguous native owner";
                    } else if (failedIdx < arr.arrayVal.size()) {
                        const auto& fItem = arr.arrayVal[failedIdx];
                        const FrameValue* ow = fItem.kind == FrameValue::Kind::Object ? fItem.findKey("owner") : nullptr;
                        const FrameValue* fl = fItem.kind == FrameValue::Kind::Object ? fItem.findKey("field") : nullptr;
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
                    return {false, std::move(errMsg), {}, fields::statusErrorCode(verdict)};
                };

                // Pre-validate item 0 structural syntax before touching the host:
                // item 0 can never be a duplicate, so structural errors on item 0 always win.
                {
                    const auto& item0 = arr.arrayVal[0];
                    const bool keysOk = commandKeys(item0, {"owner", "field", "value", "epoch", "revision"});
                    const FrameValue* ow = keysOk ? item0.findKey("owner") : nullptr;
                    const FrameValue* fl = keysOk ? item0.findKey("field") : nullptr;
                    const FrameValue* vl = keysOk ? item0.findKey("value") : nullptr;
                    const FrameValue* ep = keysOk ? item0.findKey("epoch") : nullptr;
                    const FrameValue* rv = keysOk ? item0.findKey("revision") : nullptr;
                    u64 parsedRev = 0u;
                    const bool ownerOk = ow && ow->kind == FrameValue::Kind::String && author_rules::isValidHex32(ow->strVal);
                    const bool fieldOk = fl && fl->kind == FrameValue::Kind::String && fields::validateFieldIdUtf8(fl->strVal);
                    if (!keysOk || !ownerOk || !fieldOk || !vl || !ep || ep->kind != FrameValue::Kind::String ||
                        !parseRevision(rv, parsedRev)) {
                        return formatWriteError(fields::FieldStatus::InvalidArgument, 0u);
                    }
                }

                std::unordered_map<std::string_view, size_t> ownerSlots;
                ownerSlots.reserve(arr.arrayVal.size());
                std::vector<std::string_view> queriedOwners;
                queriedOwners.reserve(arr.arrayVal.size());
                std::vector<EntityId> queriedEids;
                queriedEids.reserve(arr.arrayVal.size());
                std::unordered_set<std::string_view> seenFields;
                seenFields.reserve(arr.arrayVal.size());
                std::vector<std::string_view> queriedFields;
                queriedFields.reserve(arr.arrayVal.size());

                for (const auto& item : arr.arrayVal) {
                    if (item.kind != FrameValue::Kind::Object) continue;
                    const FrameValue* ow = item.findKey("owner");
                    const FrameValue* fl = item.findKey("field");
                    if (fl && fl->kind == FrameValue::Kind::String && fields::validateFieldIdUtf8(fl->strVal)) {
                        if (seenFields.insert(fl->strVal).second) queriedFields.push_back(fl->strVal);
                    }
                    if (ow && ow->kind == FrameValue::Kind::String && author_rules::isValidHex32(ow->strVal)) {
                        if (!ownerSlots.contains(ow->strVal)) {
                            const auto guid = Guid128::fromHex(ow->strVal);
                            const EntityId eid = guid ? scene.findByGuid(*guid) : EntityId::invalid();
                            ownerSlots.emplace(ow->strVal, queriedOwners.size());
                            queriedOwners.push_back(ow->strVal);
                            queriedEids.push_back(eid);
                        }
                    }
                }

                const u32 querySlot = fx->nextRequestSlot();
                auto* queryRep = fx->replyFor(querySlot);
                if (!queryRep) {
                    auto ownersReq = reply::array(queriedOwners.size());
                    for (const std::string_view ow : queriedOwners) reply::item(ownersReq, ow);
                    auto fieldsReq = reply::array(queriedFields.size());
                    for (const std::string_view fl : queriedFields) reply::item(fieldsReq, fl);
                    fx->queueRequest(querySlot, reply::record({
                        {"phase", "query"},
                        {"owners", std::move(ownersReq)},
                        {"allFields", false},
                        {"fields", std::move(fieldsReq)}
                    }));
                    return CommandResult::suspendForHostEffects();
                }
                if (!queryRep->ok) return finishHostReply(*queryRep);

                const u32 applySlot = fx->nextRequestSlot();
                if (auto* applyRep = fx->replyFor(applySlot)) {
                    if (!applyRep->ok) return finishHostReply(*applyRep);
                    std::string postEpoch;
                    u64 postRev = 0u;
                    f64 postObsFrame = 0.0;
                    if (!parseHostFieldsHeader(applyRep->data, postEpoch, postRev, postObsFrame)) {
                        return {false, "Invalid fields apply reply", {}, "INVALID_ARGUMENT"};
                    }
                    const auto* postOwnersV = applyRep->data.findKey("owners");
                    if (!postOwnersV || postOwnersV->kind != FrameValue::Kind::Array ||
                        postOwnersV->arrayVal.size() != queriedOwners.size()) {
                        return {false, "Invalid fields apply owners reply", {}, "INVALID_ARGUMENT"};
                    }
                    std::vector<FieldRow> postRows;
                    postRows.reserve(arr.arrayVal.size());
                    for (const auto& item : arr.arrayVal) {
                        const std::string& ow = item.findKey("owner")->strVal;
                        const std::string& fl = item.findKey("field")->strVal;
                        const auto oIt = ownerSlots.find(ow);
                        if (oIt == ownerSlots.end()) {
                            return {false, "Invalid fields apply owner mapping", {}, "INVALID_ARGUMENT"};
                        }
                        postRows.push_back(hostFieldRow(postOwnersV->arrayVal[oIt->second], queriedEids[oIt->second], ow, fl));
                    }
                    auto result = CommandResult::data(reply::array());
                    result.value->bind(result.value->root, {}, std::move(postRows),
                                       describeFields(postRev, postObsFrame, std::move(postEpoch)));
                    return result;
                }

                std::string liveEpoch;
                u64 liveRev = 0u;
                f64 liveObsFrame = 0.0;
                if (!parseHostFieldsHeader(queryRep->data, liveEpoch, liveRev, liveObsFrame)) {
                    return {false, "Invalid fields query reply", {}, "INVALID_ARGUMENT"};
                }
                const auto* ownersV = queryRep->data.findKey("owners");
                if (!ownersV || ownersV->kind != FrameValue::Kind::Array ||
                    ownersV->arrayVal.size() != queriedOwners.size()) {
                    return {false, "Invalid fields query owners reply", {}, "INVALID_ARGUMENT"};
                }

                std::vector<fields::FieldWriteCheckRow> checkRows;
                checkRows.reserve(arr.arrayVal.size());
                std::vector<FieldRow> observedRows;
                observedRows.reserve(arr.arrayVal.size());
                std::unordered_set<std::string> uniqueTargets;
                uniqueTargets.reserve(arr.arrayVal.size());

                for (const auto& item : arr.arrayVal) {
                    fields::FieldWriteCheckRow row{};
                    FieldRow obsRow{};
                    if (!commandKeys(item, {"owner", "field", "value", "epoch", "revision"})) {
                        row.flags = fields::kWriteFlagOwnerInvalid;
                        checkRows.push_back(row);
                        observedRows.push_back(std::move(obsRow));
                        continue;
                    }
                    const FrameValue* ow = item.findKey("owner");
                    const FrameValue* fl = item.findKey("field");
                    const FrameValue* vl = item.findKey("value");
                    const FrameValue* ep = item.findKey("epoch");
                    const FrameValue* rv = item.findKey("revision");
                    u64 reqRev = 0u;
                    const bool ownerOk = ow && ow->kind == FrameValue::Kind::String && author_rules::isValidHex32(ow->strVal);
                    const bool fieldOk = fl && fl->kind == FrameValue::Kind::String && fields::validateFieldIdUtf8(fl->strVal);
                    if (!ownerOk) row.flags |= fields::kWriteFlagOwnerInvalid;
                    if (!fieldOk) row.flags |= fields::kWriteFlagFieldInvalid;
                    if (ownerOk && fieldOk) {
                        std::string tkey;
                        tkey.reserve(ow->strVal.size() + 1u + fl->strVal.size());
                        tkey.append(ow->strVal);
                        tkey.push_back(':');
                        tkey.append(fl->strVal);
                        if (!uniqueTargets.insert(std::move(tkey)).second) row.flags |= fields::kWriteFlagDuplicate;
                    }
                    if (!vl || !ep || ep->kind != FrameValue::Kind::String || !parseRevision(rv, reqRev)) {
                        row.flags |= fields::kWriteFlagOwnerInvalid;
                        checkRows.push_back(row);
                        observedRows.push_back(std::move(obsRow));
                        continue;
                    }
                    const FrameValue* ownerObj = nullptr;
                    EntityId fallbackEid = EntityId::invalid();
                    if (ownerOk) {
                        const auto oIt = ownerSlots.find(ow->strVal);
                        if (oIt == ownerSlots.end()) {
                            row.flags |= fields::kWriteFlagMissingOwner;
                        } else {
                            ownerObj = &ownersV->arrayVal[oIt->second];
                            fallbackEid = queriedEids[oIt->second];
                            if (ownerObj->kind != FrameValue::Kind::Object) {
                                return {false, "Invalid fields query owner entry", {}, "INVALID_ARGUMENT"};
                            }
                            const std::string status = ownerObj->getString("status");
                            if (status == "missing") row.flags |= fields::kWriteFlagMissingOwner;
                            else if (status == "ambiguous") row.flags |= fields::kWriteFlagAmbiguousOwner;
                            else if (status != "ok") {
                                return {false, "Invalid fields query owner status", {}, "INVALID_ARGUMENT"};
                            }
                        }
                    }
                    if (ownerOk && fieldOk && ownerObj &&
                        (row.flags & (fields::kWriteFlagMissingOwner | fields::kWriteFlagAmbiguousOwner)) == 0u) {
                        obsRow = hostFieldRow(*ownerObj, fallbackEid, ow->strVal, fl->strVal);
                        const auto& obs = obsRow.observed;
                        if (!obs.cls.supported) {
                            row.flags |= fields::kWriteFlagUnsupported;
                        } else {
                            if (obs.cls.isReadWrite) row.flags |= fields::kWriteFlagReadWrite;
                            if (!obs.cls.unavailableReason.empty()) row.flags |= fields::kWriteFlagAnimated;
                            if (ep->strVal == liveEpoch) row.flags |= fields::kWriteFlagEpochMatch;
                            if (obs.cls.isReadWrite && reqRev == liveRev) row.flags |= fields::kWriteFlagRevisionMatch;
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
                            } else if (obs.hostSpec) {
                                const auto& hs = *obs.hostSpec;
                                if (obs.availability == "available") row.flags |= fields::kWriteFlagValueAvail;
                                if (!hs.choices.empty()) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Enum);
                                    if (vl->kind == FrameValue::Kind::String || (vl->isNumber() && std::isfinite(vl->asNumber()))) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        const FrameValue cmpVal = vl->kind == FrameValue::Kind::Int
                                            ? FrameValue::makeNumber(static_cast<f64>(vl->intVal)) : *vl;
                                        if (valueMatchesHostChoices(cmpVal, hs.choices)) row.flags |= fields::kWriteFlagEnumOk;
                                    }
                                } else if (hs.kind == fields::ValueKind::Number) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Number);
                                    if (vl->isNumber() && std::isfinite(vl->asNumber())) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        row.numValue = vl->asNumber();
                                    }
                                    if (hs.hasMin) { row.flags |= fields::kWriteFlagHasMin; row.minVal = hs.minVal; }
                                    if (hs.hasMax) { row.flags |= fields::kWriteFlagHasMax; row.maxVal = hs.maxVal; }
                                    if (hs.isInteger) row.flags |= fields::kWriteFlagIsInteger;
                                } else if (hs.kind == fields::ValueKind::Boolean) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::Boolean);
                                    if (vl->kind == FrameValue::Kind::Bool) row.flags |= fields::kWriteFlagTypeOk | fields::kWriteFlagValueValid;
                                } else if (hs.kind == fields::ValueKind::String) {
                                    row.valueKind = static_cast<u32>(fields::ValueKind::String);
                                    if (vl->kind == FrameValue::Kind::String) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        if (fields::validateParamStringUtf8(vl->strVal)) row.flags |= fields::kWriteFlagParamStringOk;
                                    }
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
                                    if (vl->isNumber() && std::isfinite(vl->asNumber())) {
                                        row.flags |= fields::kWriteFlagTypeOk;
                                        row.numValue = vl->asNumber();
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
                    observedRows.push_back(std::move(obsRow));
                }

                u32 failedIdx = 0u;
                const auto verdict = fields::validateWriteBatch(checkRows, failedIdx);
                if (verdict != fields::FieldStatus::Ok) {
                    return formatWriteError(verdict, failedIdx);
                }

                auto fieldValueEqual = [](const FrameValue& a, const FrameValue& b) -> bool {
                    if (a.isNumber() && b.isNumber()) return a.asNumber() == b.asNumber();
                    if (a.kind != b.kind) return false;
                    switch (a.kind) {
                    case FrameValue::Kind::Bool:   return a.boolVal == b.boolVal;
                    case FrameValue::Kind::String: return a.strVal == b.strVal;
                    default: return false;
                    }
                };
                bool anyChanged = false;
                for (size_t i = 0u; i < arr.arrayVal.size(); ++i) {
                    const FrameValue* vl = arr.arrayVal[i].findKey("value");
                    if (!vl || !fieldValueEqual(observedRows[i].observed.rawValue, *vl)) {
                        anyChanged = true;
                        break;
                    }
                }
                if (!anyChanged) {
                    auto result = CommandResult::data(reply::array());
                    result.value->bind(result.value->root, {}, std::move(observedRows),
                                       describeFields(liveRev, liveObsFrame, std::move(liveEpoch)));
                    return result;
                }

                auto ownersReq = reply::array(queriedOwners.size());
                for (const std::string_view ow : queriedOwners) reply::item(ownersReq, ow);
                auto fieldsReq = reply::array(queriedFields.size());
                for (const std::string_view fl : queriedFields) reply::item(fieldsReq, fl);
                auto applyWrites = reply::array(arr.arrayVal.size());
                for (const auto& item : arr.arrayVal) {
                    const FrameValue* ow = item.findKey("owner");
                    const FrameValue* fl = item.findKey("field");
                    const FrameValue* vl = item.findKey("value");
                    reply::item(applyWrites, reply::record({
                        {"owner", ow->strVal},
                        {"field", fl->strVal},
                        {"value", *vl}
                    }));
                }
                fx->queueRequest(applySlot, reply::record({
                    {"phase", "apply"},
                    {"owners", std::move(ownersReq)},
                    {"fields", std::move(fieldsReq)},
                    {"writes", std::move(applyWrites)}
                }));
                return CommandResult::suspendForHostEffects();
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
                        // Snapshot only angle changes. Other fields must not capture
                        // or rebind generated mesh slots when their history replays.
                        auto capture = [&](EntityId id) {
                            const u32 slot = scene.toDense(id);
                            const u32 mi = scene.meshIndices()[slot];
                            f64 curAngle = 0.0;
                            if (meshes) {
                                if (mi >= meshes->size()) return;
                                curAngle = (*meshes)[mi].creaseAngleDeg;
                            } else {
                                HostMeshMeta meta{};
                                if (!scene.resolveMeshMeta(mi, meta)) return;
                                curAngle = meta.creaseAngleDeg;
                            }
                            if (curAngle == target) return;
                            const Guid128 guid = scene.guids()[slot];
                            bag.beforeMeshCrease.push_back({guid, {mi, curAngle}});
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

                auto applyBags = [meshes, state](SceneStore& targetScene, const std::vector<OwnerBag>& items, bool forward) {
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
                            } else {
                                const auto& vec = forward ? b.afterMeshCrease : b.beforeMeshCrease;
                                for (size_t ci = 0u; ci < vec.size(); ++ci) {
                                    const auto& [mg, pairVal] = vec[ci];
                                    const u32 targetMi = pairVal.first;
                                    const f64 targetAng = pairVal.second;
                                    HostMeshMeta meta{};
                                    if (!targetScene.resolveMeshMeta(targetMi, meta)) continue;
                                    if (meta.creaseAngleDeg != targetAng) {
                                        meta.creaseAngleDeg = targetAng;
                                        targetScene.setHostMeshMeta(targetMi, meta);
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
            const bool didMutate = !entry.ops.empty();
            if (didMutate) scene.commitHistory(std::move(entry));
            if (touchedMeshCrease && observeFieldRevisions() == state->fieldObservedRevisions) {
                state->fieldObservedReplayRev = scene.historyReplayRevision();
                ++state->fieldCasGeneration;
            }

            const u64 postRev = fieldGeneration();
            const f64 postFrame = scene.animation().timeline().currentFrame;
            std::vector<FieldRow> rows;
            rows.reserve(refs.size());
            for (const auto& ref : refs)
                rows.push_back(fieldRow(ref.eid, ref.owner->strVal, ref.field->strVal));
            if (didMutate && bus.onFieldsWritten && !rows.empty()) {
                std::vector<CommandBus::FieldChangeNotice> notices;
                notices.reserve(rows.size());
                for (const auto& row : rows) {
                    notices.push_back({row.owner, row.id, postRev, row.observed.rawValue});
                }
                bus.onFieldsWritten(notices);
            }
            auto result = CommandResult::data(reply::array());
            result.value->bind(result.value->root, {}, std::move(rows), describeFields(postRev, postFrame));
            return result;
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
            if (!root && !detached && guid.isValid() && state->hostAmbiguousGuids.contains(guid)) {
                return "ambiguous-owner";
            }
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

    auto resolveAuthorOwnerStrict = [state, resolveOwnerEntity](const std::string& ow, EntityId& outId, Guid128& outGuid, bool& outIsScene) -> CommandResult {
        if (!author_rules::isValidOwnerRef(ow)) {
            return {false, "Invalid author owner", {}, "INVALID_ARGUMENT"};
        }
        if (ow != "scene") {
            if (const auto g = Guid128::fromHex(ow); g && state->hostAmbiguousGuids.contains(*g)) {
                return {false, "Ambiguous native owner", {}, "NOT_FOUND"};
            }
        }
        if (!resolveOwnerEntity(ow, outId, outGuid, outIsScene)) {
            return {false, "Native owner is missing", {}, "NOT_FOUND"};
        }
        return {true, ""};
    };

    bus.registerCommand(Operation::AuthorDataGet,
        [state, syncCollab, resolveAuthorOwnerStrict, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (auto chk = resolveAuthorOwnerStrict(ow, eid, guid, isScene); !chk.ok) return chk;
            return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid);
        });

    bus.registerCommand(Operation::AuthorDataInspect,
        [syncCollab, resolveAuthorOwnerStrict, serializeAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const std::string& ow = *CommandBus::getArg<std::string>(args, "owner");
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (auto chk = resolveAuthorOwnerStrict(ow, eid, guid, isScene); !chk.ok) return chk;
            return serializeAuthorEnvelope(isScene ? "scene" : guid.toHex(), guid, true);
        });

    bus.registerCommand(Operation::AuthorDataReplace,
        [&scene, meshes, state, syncCollab, resolveAuthorOwnerStrict, serializeAuthorEnvelope,
         commitAuthorEnvelope](const CommandArgs& args) -> CommandResult {
            syncCollab();
            const AuthorEnvelope emptyEnvelope{};
            const auto* owStr   = CommandBus::getArg<std::string>(args, "owner");
            const ValueArgument expectedInput{args, "expected"};
            const ValueArgument recordsInput{args, "records"};
            if (!owStr || !expectedInput || !recordsInput) return {false, "Invalid author record batch", {}, "INVALID_ARGUMENT"};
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
            if (ep->strVal != state->collabDocEpoch) {
                return {false, "Author data epoch changed", {}, "CONFLICT"};
            }
            EntityId eid{};
            Guid128 guid{};
            bool isScene = false;
            if (auto chk = resolveAuthorOwnerStrict(*owStr, eid, guid, isScene); !chk.ok) return chk;
            const AuthorEnvelope* curPtr = scene.authorData().find(guid);
            const AuthorEnvelope& beforeEnv = curPtr ? *curPtr : emptyEnvelope;
            const hash::FrameValue prevFv = author::authorEnvelopeValue(beforeEnv);
            normalizeAuthorNumbers(*records);
            static const std::vector<std::string> kEmptyAlloc{};
            const auto ait = state->hostExtraAuthorAllocated.find(guid);
            const auto& extraAlloc = (ait != state->hostExtraAuthorAllocated.end()) ? ait->second : kEmptyAlloc;
            const auto plan = author::planAuthorReplace(
                prevFv, extraAlloc, state->collabDocEpoch, ep->strVal,
                static_cast<u64>(rv->dblVal), *records);
            if (plan.status != author::AuthorStatus::Ok) {
                const char* code = author::statusErrorCode(plan.status);
                return {false, plan.error, {}, code ? code : "INVALID_ARGUMENT"};
            }
            const std::string ownerTok = isScene ? "scene" : guid.toHex();
            if (!plan.changed) return serializeAuthorEnvelope(ownerTok, guid);
            AuthorEnvelope afterEnv = author::authorEnvelopeFromValue(plan.nextEnvelope);
            std::string validationError;
            if (const auto status = author::preflightAuthorLedger(scene.authorData(), guid, &afterEnv, {}, validationError);
                status != author::AuthorStatus::Ok) return {false, validationError, {}, author::statusErrorCode(status)};
            if (!meshes && state->effects) {
                auto fxRes = suspendForHostEffect(*state, reply::record({{"owner", ownerTok}, {"data", plan.nextEnvelope}}));
                if (!fxRes.ok) return fxRes;
                scene.publishAuthorChange(nullptr, guid, std::move(afterEnv));
                return serializeAuthorEnvelope(ownerTok, guid);
            }
            commitAuthorEnvelope(guid, std::move(afterEnv));
            return serializeAuthorEnvelope(ownerTok, guid);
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
        return rt && rt->isStarted ? rt : nullptr;
    };
    auto extractSurfacePatch = [](const CommandArgs& args, FrameValue& outPatch, std::string& outErr) -> bool {
        static constexpr std::array<std::string_view, 17> kPatchKeys = {
            "mode", "anchor", "x", "y", "right", "bottom",
            "width", "height", "minWidth", "minHeight", "maxWidth", "maxHeight",
            "zIndex", "visible", "title", "resizable", "background"
        };
        FrameValue raw = FrameValue::makeObject();
        for (const std::string_view key : kPatchKeys) {
            const auto it = args.find(std::string(key));
            if (it == args.end()) continue;
            const auto& v = it->second;
            if (std::holds_alternative<std::monostate>(v)) {
                raw.objectVal.emplace_back(std::string(key), FrameValue::makeNull());
            } else if (const auto* b = std::get_if<bool>(&v)) {
                raw.objectVal.emplace_back(std::string(key), FrameValue::makeBool(*b));
            } else if (const auto* i = std::get_if<i64>(&v)) {
                raw.objectVal.emplace_back(std::string(key), FrameValue::makeInt(*i));
            } else if (const auto* u = std::get_if<u32>(&v)) {
                raw.objectVal.emplace_back(std::string(key), FrameValue::makeInt(static_cast<i64>(*u)));
            } else if (const auto* d = std::get_if<f64>(&v)) {
                if (!std::isfinite(*d)) {
                    outErr = "Invalid Scene Control surface option: " + std::string(key);
                    return false;
                }
                raw.objectVal.emplace_back(std::string(key), FrameValue::makeNumber(*d));
            } else if (const auto* s = std::get_if<std::string>(&v)) {
                raw.objectVal.emplace_back(std::string(key), FrameValue::makeString(*s));
            } else {
                outErr = "Invalid Scene Control surface option: " + std::string(key);
                return false;
            }
        }
        if (raw.objectVal.empty()) {
            outPatch = FrameValue::makeObject();
            return true;
        }
        scene_control::SurfaceConfig cfg{};
        return scene_control::validateSurfaceOptions(raw, true, cfg, outPatch, outErr) ==
               scene_control::ControlStatus::Ok;
    };

    bus.registerCommand(Operation::ProgramsDescribe,
        [hostPrograms, state](const CommandArgs&) -> CommandResult {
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
                    {"subscriptions", reply::record({
                        {"subscribe", R"(ctx.subscribe(filter, handler) -> unsubscribe (auto-cleaned on stop). Filter: { objects?: string[]|"all", fields?: string[]|"all", events?: ("transform"|"objects"|"fields"|"history"|"frame")[] }.)"},
                        {"payload", R"({ type, reason, revision, frame, playing, history: "undo"|"redo"|null, objects: string[], poses: Record<string, { pos, matrix, pivot, worldMatrix }>, fields: Array<{ owner, name, revision, value }> })"}})},
                    {"lifecycle", reply::record({
                        {"hooks", "ctx.lifecycle.{onHistory, onBeforeSave, onFrame}(fn) or return { onHistory, onBeforeSave, onFrame } from activate(ctx)."},
                        {"onHistory", R"(Invoked after Undo/Redo replay with { action: "undo"|"redo", objects, poses, frame, playing, revision }.)"},
                        {"onBeforeSave", "Awaited sequentially before HASH/export serialization (5000ms budget per hook) so controllers can flush dependent geometry before bytes are written."},
                        {"onFrame", "Invoked when timeline frame changes with { frame, playing, objects, poses, revision }."}})},
                    {"sourceExecution", true}});
            }
            if (state->effects) {
                return requestHost(*state, [] { return reply::record({{"phase", "query"}}); });
            }
            return CommandResult::fields({{"format", "frame.scene-control"}, {"version", 1},
                {"declarative", reply::record({{"available", true}, {"widgets", reply::list(std::array{"slider", "toggle", "button"})}})},
                {"managed", reply::record({{"available", false}, {"reason", "No JavaScript/Worker runtime is attached"}})},
                {"panel", reply::record({{"available", false}})}, {"surfaces", reply::record({{"available", false}})},
                {"sourceExecution", false}});
        });

    bus.registerCommand(Operation::ProgramsPanel,
        [hostPrograms, state, extractSurfacePatch](const CommandArgs& args) -> CommandResult {
            const auto* actP = CommandBus::getArg<std::string>(args, "action");
            const std::string act = (actP && !actP->empty()) ? *actP : "inspect";
            const auto* idP = CommandBus::getArg<std::string>(args, "id");
            std::string cmdErr;
            if (scene_control::validateControlCommand("panel", act, idP && !idP->empty(), cmdErr) !=
                scene_control::ControlStatus::Ok) {
                return {false, cmdErr, {}, "INVALID_ARGUMENT"};
            }
            const auto* rt = hostPrograms();
            if (!rt) {
                if (state->effects) {
                    if (args.contains("id") && !idP) {
                        return {false, "Surface id must be a string", {}, "INVALID_ARGUMENT"};
                    }
                    FrameValue patchFv;
                    std::string patchErr;
                    if (!extractSurfacePatch(args, patchFv, patchErr)) {
                        return {false, std::move(patchErr), {}, "INVALID_ARGUMENT"};
                    }
                    const bool isQuery = (act == "inspect" && patchFv.objectVal.empty());
                    return requestHost(*state, [&] {
                        auto req = reply::record({
                            {"phase", isQuery ? "query" : "apply"},
                            {"action", act}
                        });
                        if (idP) reply::field(req, "id", *idP);
                        if (!patchFv.objectVal.empty()) reply::field(req, "patch", std::move(patchFv));
                        return req;
                    });
                }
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
                if (!rt->isStarted()) {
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

    bus.registerCommand(Operation::ProgramsSurfaces,
        [hostPrograms, state, extractSurfacePatch](const CommandArgs& args) -> CommandResult {
            const auto* actP = CommandBus::getArg<std::string>(args, "action");
            const std::string act = (actP && !actP->empty()) ? *actP : "list";
            const auto* idP = CommandBus::getArg<std::string>(args, "id");
            const auto* rt = hostPrograms();
            if (!rt) {
                if (state->effects) {
                    if (args.contains("id") && !idP) {
                        return {false, "Surface id must be a string", {}, "INVALID_ARGUMENT"};
                    }
                    const auto* enP = CommandBus::getArg<bool>(args, "enabled");
                    if (args.contains("enabled") && !enP) {
                        return {false, "fullscreen enabled must be a boolean", {}, "INVALID_ARGUMENT"};
                    }
                    std::string cmdErr;
                    if (scene_control::validateControlCommand("surfaces", act, idP && !idP->empty(), cmdErr) !=
                        scene_control::ControlStatus::Ok) {
                        return {false, cmdErr, {}, "INVALID_ARGUMENT"};
                    }
                    FrameValue patchFv;
                    std::string patchErr;
                    if (!extractSurfacePatch(args, patchFv, patchErr)) {
                        return {false, std::move(patchErr), {}, "INVALID_ARGUMENT"};
                    }
                    const bool isQuery = (act == "list" || act == "inspect" || (act == "fullscreen" && !enP));
                    return requestHost(*state, [&] {
                        auto req = reply::record({
                            {"phase", isQuery ? "query" : "apply"},
                            {"action", act}
                        });
                        if (idP && act != "list" && act != "fullscreen") reply::field(req, "id", *idP);
                        if (enP && act == "fullscreen") reply::field(req, "enabled", *enP);
                        if (act == "update") reply::field(req, "patch", std::move(patchFv));
                        return req;
                    });
                }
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
            if (!rt->isStarted()) {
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

    auto makeProgramHandler = [hostPrograms, hasAnyProgram, state](std::string_view op, u32 timeoutMs) {
        return [hostPrograms, hasAnyProgram, state, op, timeoutMs](const CommandArgs& args) -> CommandResult {
            const auto* rt = hostPrograms();
            if (!rt) {
                if (state->effects) {
                    if (op == "status") {
                        const auto* ownerP = CommandBus::getArg<std::string>(args, "owner");
                        const auto* idP = CommandBus::getArg<std::string>(args, "id");
                        if ((args.contains("owner") && !ownerP) || (args.contains("id") && !idP) ||
                            ((ownerP || idP) && (!ownerP || !idP ||
                                !author_rules::isValidOwnerRef(*ownerP) || !author_rules::isValidHex32(*idP)))) {
                            return {false, "Canonical owner and program descriptor ID required", {}, "INVALID_ARGUMENT"};
                        }
                        return requestHost(*state, [&] {
                            auto req = reply::record({{"phase", "query"}});
                            if (ownerP && idP) {
                                reply::field(req, "owner", *ownerP);
                                reply::field(req, "id", *idP);
                            }
                            return req;
                        });
                    }
                    if (op == "start" || op == "stop" || op == "restart") {
                        const auto* ownerP = CommandBus::getArg<std::string>(args, "owner");
                        const auto* idP = CommandBus::getArg<std::string>(args, "id");
                        if (!ownerP || !idP || !author_rules::isValidOwnerRef(*ownerP) || !author_rules::isValidHex32(*idP)) {
                            return {false, "Canonical owner and program descriptor ID required", {}, "INVALID_ARGUMENT"};
                        }
                        return requestHost(*state, [&] {
                            return reply::record({
                                {"phase", "apply"},
                                {"owner", *ownerP},
                                {"id", *idP}
                            });
                        });
                    }
                    if (op == "invoke") {
                        const auto* ownerP = CommandBus::getArg<std::string>(args, "owner");
                        const auto* idP = CommandBus::getArg<std::string>(args, "id");
                        if (!ownerP || !idP || !author_rules::isValidOwnerRef(*ownerP) || !author_rules::isValidHex32(*idP)) {
                            return {false, "Canonical owner and program descriptor ID required", {}, "INVALID_ARGUMENT"};
                        }
                        const auto* methodP = CommandBus::getArg<std::string>(args, "method");
                        if (!methodP) {
                            return {false, "Program export method is required", {}, "INVALID_ARGUMENT"};
                        }
                        const ValueArgument callArgs{args, "args"};
                        if (args.contains("args") && (!callArgs || callArgs.value().kind != FrameValue::Kind::Array)) {
                            return {false, "Export args must be an array", {}, "INVALID_ARGS"};
                        }
                        return requestHost(*state, [&] {
                            return reply::record({
                                {"phase", "apply"},
                                {"owner", *ownerP},
                                {"id", *idP},
                                {"method", *methodP},
                                {"args", callArgs ? callArgs.value() : reply::array()}
                            });
                        });
                    }
                    if (op == "job") {
                        const auto* jobIdP = CommandBus::getArg<std::string>(args, "jobId");
                        if (!jobIdP) {
                            return {false, "Scene program jobId is required", {}, "INVALID_ARGUMENT"};
                        }
                        return requestHost(*state, [&] {
                            return reply::record({
                                {"phase", "query"},
                                {"jobId", *jobIdP}
                            });
                        });
                    }
                    if (op == "terminateContext") {
                        const auto* ctxP = CommandBus::getArg<std::string>(args, "context");
                        if (!ctxP || *ctxP == "main" || !scene_control::isValidProgramContext(*ctxP)) {
                            return {false, "Only a named Worker context can be terminated", {}, "INVALID_CONTEXT"};
                        }
                        return requestHost(*state, [&] {
                            return reply::record({
                                {"phase", "apply"},
                                {"context", *ctxP}
                            });
                        });
                    }
                    return {false, "Unsupported program operation", {}, "INVALID_OPERATION"};
                }
                if (op == "status") {
                    return CommandResult::fields({{"available", false}, {"runtime", "unavailable"},
                        {"instances", reply::array()}, {"contexts", reply::array()},
                        {"reason", "No JavaScript/Worker runtime is attached"}});
                }
                return {false, "UNAVAILABLE: Managed Scene Control requires an attached JavaScript/Worker runtime; persisted source remains inert"};
            }
            const bool started = rt->isStarted();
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

    bus.registerCommand(Operation::ProgramsStatus, makeProgramHandler("status", 6000u));
    bus.registerCommand(Operation::ProgramsStart, makeProgramHandler("start", 8000u));
    bus.registerCommand(Operation::ProgramsStop, makeProgramHandler("stop", 8000u));
    bus.registerCommand(Operation::ProgramsRestart, makeProgramHandler("restart", 8000u));
    bus.registerCommand(Operation::ProgramsInvoke, makeProgramHandler("invoke", 8000u));
    bus.registerCommand(Operation::ProgramsJob, makeProgramHandler("job", 5000u));
    bus.registerCommand(Operation::ProgramsTerminateContext, makeProgramHandler("terminateContext", 5000u));
}

} // namespace frame::editor::ai_detail
