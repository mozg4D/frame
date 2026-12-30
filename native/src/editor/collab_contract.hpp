#pragma once

#include "core/types.hpp"

#include <array>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace frame::editor::collab {

inline constexpr i64    kDefaultTtlSeconds = 1800;
inline constexpr size_t kHistoryBytes      = 4u * 1024u * 1024u;
inline constexpr size_t kEventHistory      = kHistoryBytes / 256u;
inline constexpr size_t kResultHistory     = kHistoryBytes / 128u;
inline constexpr i64    kMaxSafeInt        = 9007199254740991ll;
inline constexpr bool   kAdvisory          = true;

enum class Status : u8 {
    Ok              = 0,
    InvalidArgument = 1,
    SessionExpired  = 2,
    NotFound        = 3,
    NotOwner        = 4,
    Conflict        = 5,
    RequestIdReused = 6,
};

constexpr const char* statusErrorCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:              return nullptr;
    case Status::InvalidArgument: return "INVALID_ARGUMENT";
    case Status::SessionExpired:  return "SESSION_EXPIRED";
    case Status::NotFound:        return "NOT_FOUND";
    case Status::NotOwner:        return "NOT_OWNER";
    case Status::Conflict:        return "CONFLICT";
    case Status::RequestIdReused: return "REQUEST_ID_REUSED";
    }
    return "INVALID_ARGUMENT";
}

struct AppDescribeMeta {
    std::string_view version;
    std::string_view units;
    std::span<const std::string_view> notes;
};

AppDescribeMeta appDescribeMeta() noexcept;

struct DocumentStamp {
    std::string id;
    std::string epoch;
    u64         revision = 0u;
    bool        ready    = true;
};

struct OwnerRow {
    std::string hash;
    std::string parentHash;
};

struct FailureInfo {
    std::string code;
    std::string message;
    bool        completed = false;
};

enum class RequestState : u8 {
    Pending  = 0,
    Complete = 1,
    Failed   = 2,
};

struct RequestRecord {
    std::string  signature;
    std::string  name;
    std::string  documentId;
    std::string  finalDocumentId;
    i64          startedAtMs     = 0;
    i64          finishedAtMs    = 0;
    RequestState state           = RequestState::Pending;
    std::optional<FailureInfo> error;
    bool         resultAvailable = false;
    size_t       payloadBytes    = 0u;
};

struct SessionRecord {
    std::string id;
    std::string name;
    std::string task;
    i64         ttlSeconds  = kDefaultTtlSeconds;
    i64         lastSeenMs  = 0;
    i64         expiresAtMs = 0;
    u32         pending     = 0u;
    std::unordered_map<std::string, RequestRecord> requests;

    void renew(i64 nowMs) noexcept {
        lastSeenMs = nowMs;
        expiresAtMs = (ttlSeconds > (kMaxSafeInt - nowMs) / 1000)
            ? kMaxSafeInt
            : (nowMs + ttlSeconds * 1000);
    }
};

struct ClaimRecord {
    std::string              id;
    std::string              sessionId;
    std::vector<std::string> roots;
    bool                     descendants = true;
    std::string              task;
    i64                      createdAtMs = 0;
};

struct ClaimView {
    ClaimRecord              claim;
    std::vector<std::string> missing;
};

struct EventRecord {
    u64         cursor        = 0u;
    i64         timeMs        = 0;
    std::string type;
    std::string documentId;
    std::string sessionId;
    std::string toSessionId;
    size_t      retainedBytes = 0u;

    struct Participant { std::string name, task; };
    struct Departure   { std::string reason; };
    struct Replaced    { size_t released = 0u; };
    struct Observed    { std::string epoch; u64 revision = 0u; };
    struct Command     { std::string name, request, code; std::vector<std::string> targets; };
    struct Claimed     { std::string id, task; size_t count = 0u; std::vector<std::string> roots; };
    struct Released    { size_t count = 0u; std::vector<std::string> claims; };
    struct Message     { std::string text; };
    struct Request     { std::string id, name; std::optional<FailureInfo> error; };

    using Detail = std::variant<
        Participant, Departure, Replaced, Observed, Command, Claimed, Released, Message, Request>;
    Detail detail;
};

struct RetainedKey {
    std::string sessionId;
    std::string requestId;
};

struct ParticipantsPage {
    std::vector<SessionRecord> items;
    size_t                     total      = 0u;
    std::optional<size_t>      nextOffset;
};

struct ClaimsPage {
    std::vector<ClaimView> items;
    size_t                 total      = 0u;
    std::optional<size_t>  nextOffset;
};

struct ClaimResult {
    ClaimView              claim;
    std::vector<ClaimView> overlaps;
};

struct EventsPage {
    std::vector<EventRecord> events;
    u64                      nextCursor = 0u;
    bool                     hasMore    = false;
    bool                     truncated  = false;
    bool                     reset      = false;
};

enum class BeginRunKind : u8 {
    Admitted      = 0,
    ReplayPending = 1,
    ReplayReceipt = 2,
};

struct BeginRunResult {
    BeginRunKind  kind = BeginRunKind::Admitted;
    std::string   initialDocumentId;
    bool          stale = false;
    RequestRecord receipt{};
};

enum class CommandPhase : u8 {
    Started   = 0,
    Completed = 1,
    Failed    = 2,
};

bool isValidText(std::string_view value, bool allowBlank = false) noexcept;

// Portable ephemeral collaboration store shared by Desktop and WASM/PWA.
// Hosts retain opaque result payloads keyed by (sessionId, requestId) and prune
// them in exact lockstep with the evicted keys returned by sync/leave/finishRun.
class CollabStore {
public:
    CollabStore() = default;

    void reset(std::string streamId, DocumentStamp initialDoc);

    const std::string&   streamId() const noexcept { return streamId_; }
    u64                  cursor()   const noexcept { return cursor_; }
    const DocumentStamp& document() const noexcept { return doc_; }
    size_t               eventBytes() const noexcept { return eventBytes_; }
    size_t               resultBytes() const noexcept { return resultBytes_; }
    size_t               sessionCount() const noexcept { return sessions_.size(); }
    size_t               claimCount() const noexcept { return claims_.size(); }

    void sync(const DocumentStamp& nextDoc, i64 nowMs,
              std::vector<RetainedKey>* outEvicted = nullptr);

    Status join(const DocumentStamp& curDoc,
                std::string sessionId,
                std::string_view name,
                std::string_view task,
                i64 ttlSeconds,
                i64 nowMs,
                SessionRecord& outParticipant,
                std::string& outError,
                std::vector<RetainedKey>* outEvicted = nullptr);

    Status update(const DocumentStamp& curDoc,
                  std::string_view sessionId,
                  std::optional<std::string_view> name,
                  std::optional<std::string_view> task,
                  std::optional<i64> ttlSeconds,
                  i64 nowMs,
                  SessionRecord& outParticipant,
                  std::string& outError,
                  std::vector<RetainedKey>* outEvicted = nullptr);

    bool leave(const DocumentStamp& curDoc,
               std::string_view sessionId,
               i64 nowMs,
               std::vector<RetainedKey>* outEvicted = nullptr);

    ParticipantsPage participants(const DocumentStamp& curDoc,
                                  i64 offset,
                                  i64 limit,
                                  i64 nowMs,
                                  std::vector<RetainedKey>* outEvicted = nullptr);

    Status listClaims(const DocumentStamp& curDoc,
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
                      std::vector<RetainedKey>* outEvicted = nullptr);

    Status claim(const DocumentStamp& curDoc,
                 std::string_view sessionId,
                 std::string claimId,
                 std::span<const std::string> ids,
                 std::optional<std::string_view> task,
                 bool descendants,
                 std::span<const OwnerRow> owners,
                 i64 nowMs,
                 ClaimResult& outResult,
                 std::string& outError,
                 std::vector<RetainedKey>* outEvicted = nullptr);

    Status release(const DocumentStamp& curDoc,
                   std::string_view sessionId,
                   std::string_view targetClaimId,
                   i64 nowMs,
                   std::vector<std::string>& outReleased,
                   std::string& outError,
                   std::vector<RetainedKey>* outEvicted = nullptr);

    Status message(const DocumentStamp& curDoc,
                   std::string_view sessionId,
                   std::string_view toSessionId,
                   std::string_view text,
                   i64 nowMs,
                   u64& outCursor,
                   std::string& outError,
                   std::vector<RetainedKey>* outEvicted = nullptr);

    Status readEvents(const DocumentStamp& curDoc,
                      std::string_view sessionId,
                      std::string_view reqStream,
                      i64 after,
                      i64 limit,
                      i64 nowMs,
                      EventsPage& outPage,
                      std::string& outError,
                      std::vector<RetainedKey>* outEvicted = nullptr);

    Status beginRun(const DocumentStamp& curDoc,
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
                    std::vector<RetainedKey>* outEvicted = nullptr);

    Status checkQueuedRun(const DocumentStamp& curDoc,
                          std::string_view sessionId,
                          std::string_view initialDocumentId,
                          bool hasExpected,
                          std::string_view expectedEpoch,
                          i64 expectedRevision,
                          bool started,
                          i64 nowMs,
                          std::string& outError,
                          std::vector<RetainedKey>* outEvicted = nullptr);

    RequestRecord finishRun(const DocumentStamp& curDoc,
                            std::string_view sessionId,
                            std::string_view requestId,
                            bool ok,
                            std::string_view errorCode,
                            std::string_view errorMessage,
                            bool errorCompleted,
                            size_t payloadBytes,
                            i64 nowMs,
                            std::vector<RetainedKey>* outEvicted = nullptr,
                            bool* outRetained = nullptr);

    Status inspectRequest(const DocumentStamp& curDoc,
                          std::string_view sessionId,
                          std::string_view requestId,
                          i64 nowMs,
                          RequestRecord& outReceipt,
                          std::string& outError,
                          std::vector<RetainedKey>* outEvicted = nullptr);

    void observeCommand(const DocumentStamp& curDoc,
                        CommandPhase phase,
                        std::string_view commandName,
                        std::string_view sessionId,
                        std::string_view requestId,
                        std::span<const std::string_view> targets,
                        std::string_view errorCode,
                        i64 nowMs,
                        std::vector<RetainedKey>* outEvicted = nullptr);

private:
    struct ResultQueueItem {
        std::string sessionId;
        std::string requestId;
        size_t      bytes = 0u;
    };

    void emit(std::string type, std::string sessionId, std::string toSessionId,
              i64 nowMs, EventRecord::Detail detail);
    void dropSession(const std::string& sid, std::string_view reason, i64 nowMs,
                     std::vector<RetainedKey>* outEvicted);
    static size_t computeEventBytes(const EventRecord& ev) noexcept;

    std::string streamId_;
    DocumentStamp doc_{};
    u64 cursor_ = 0u;

    std::unordered_map<std::string, SessionRecord> sessions_;
    std::vector<std::string> sessionOrder_;

    std::unordered_map<std::string, ClaimRecord> claims_;
    std::vector<std::string> claimOrder_;

    std::deque<EventRecord> events_;
    size_t eventBytes_ = 0u;

    std::deque<ResultQueueItem> resultQueue_;
    size_t resultBytes_ = 0u;
};

} // namespace frame::editor::collab
