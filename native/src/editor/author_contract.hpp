#pragma once

#include "core/frame_value.hpp"
#include "core/pure_math.hpp"
#include "core/types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace frame {
class AuthorDataStore;
struct AuthorEnvelope;
struct AuthorRecord;
}

namespace frame::editor::author {

using StringMap = std::vector<std::pair<std::string, std::string>>;
void sortStringMap(StringMap& map);
const std::string* findStringMap(const StringMap& sortedMap, std::string_view key);

// Authoritative FrameAuthorData contract constants shared by Windows DX12 and
// WebAssembly PWA (zero Win32/DX12/exception/RTTI headers).
using author_rules::kMaxAuthorBytes;
inline constexpr size_t kMaxAuthorStringUtf16 = 1048576u;
inline constexpr size_t kMaxAuthorKeyUtf16    = 256u;
inline constexpr size_t kMaxAuthorRecords     = 512u;
inline constexpr size_t kMaxAuthorRetired     = 4096u;
inline constexpr size_t kMaxAuthorRefs        = 256u;
inline constexpr size_t kMaxAuthorDepth       = 24u;
inline constexpr size_t kMaxAuthorItems       = 100000u;
inline constexpr size_t kMaxAuthorNameUtf16   = 256u;
inline constexpr size_t kMaxAuthorFormatUtf16 = 128u;
inline constexpr i64    kMaxSafeInt           = 9007199254740991ll;

enum class AuthorStatus : u32 {
    Ok              = 0,
    InvalidArgument = 1,
    Conflict        = 2,
    LimitExceeded   = 3,
    NotFound        = 4,
};

const char* statusErrorCode(AuthorStatus status);

void appendJsonEscaped(std::string& out, std::string_view s);
bool appendFrameValueJson(const hash::FrameValue& value, std::string& out);
bool parseJsonToFrameValue(std::string_view src, hash::FrameValue& out);

// Semantic FrameValue equality: treats Int and Double safe-integer representations
// as equal (e.g. Web wire Int(0) vs JSON Double(0.0), -0.0 == 0.0) and compares
// Object keys independently of insertion order.
bool sameFrameValue(const hash::FrameValue& a, const hash::FrameValue& b);
bool sameEncodedFrameValue(std::span<const u8> a, std::span<const u8> b);

// Canonical validators matching FrameAuthorData.{json,reference,record,envelope}.
struct AuthorUsage {
    size_t items, textBytes, encodedBytes;
};
bool validateAuthorJsonValue(const hash::FrameValue& value, std::string& outError, AuthorUsage* usage = nullptr);
bool validateAuthorReference(const hash::FrameValue& ref, std::string& outError);
bool validateAuthorRecord(const hash::FrameValue& rec, std::string& outError);
bool validateAuthorEnvelope(const hash::FrameValue& env, std::string& outError);
// Native HASH only. Earlier desktop writers also emitted non-GUID IDs and opaque refs.
bool validateHashAuthorEnvelope(const hash::FrameValue& env, std::string& outError);

// Project known author fields in Web order. String table indices, and hence
// the encoded byte budget, depend on the order of first occurrence.
hash::FrameValue opaquePayloadFields(std::string format, f64 version, std::optional<hash::FrameValue> data);
hash::FrameValue authorRecordFields(const AuthorRecord& record, std::string id, std::string kind,
                                    hash::FrameValue payload, hash::FrameValue refs);
hash::FrameValue authorEnvelopeFields(const AuthorEnvelope& envelope, hash::FrameValue records);
std::vector<const AuthorRecord*> orderedAuthorRecords(const AuthorEnvelope& envelope);
bool reindexAuthorRecords(AuthorEnvelope& envelope, size_t first = 0);

// The wire value is authoritative when both native representations exist.
bool readAuthorRefs(const AuthorRecord& rec, hash::FrameValue& refs);
struct AuthorRefTarget { std::string_view owner; const std::string* rootRecord = nullptr; };
AuthorRefTarget authorRefTarget(const hash::FrameValue& ref);

// Canonical reference remapping, envelope merge, and transitive closure.
bool remapAuthorRefsArray(hash::FrameValue& refsArr,
                          const StringMap& ownerMap,
                          const StringMap& rootMap,
                          bool hasRootMap);
// Operate only on owned staging values, never on the live document.
AuthorStatus remapAuthorEnvelope(hash::FrameValue& input,
                                 const StringMap& ownerMap,
                                 const StringMap& rootMap,
                                 bool hasRootMap,
                                 std::string& outError);
bool remapAuthorRecordRefsInPlace(AuthorRecord& rec,
                                  const StringMap& ownerMap,
                                  const StringMap& rootMap,
                                  bool hasRootMap);
// Consume staged record arrays in authored order. Only a legacy desktop
// document can contain native IDs. New mapped IDs always use canonical refs.
AuthorStatus mergeAuthorEnvelopes(hash::FrameValue* current,
                                  hash::FrameValue* incoming,
                                  const StringMap& ownerMap,
                                  const StringMap& rootMap,
                                  bool& outHasEnvelope,
                                  hash::FrameValue& out,
                                  std::string& outError,
                                  u32& replayLimit, bool nativeHash = false);
bool computeAuthorClosure(const hash::FrameValue& root,
                          std::span<const hash::FrameValue> objectEnvelopes,
                          bool& outHasClosure,
                          hash::FrameValue& outClosure,
                          std::string& outError);
// The root and its ID strings must outlive the traversal. Payloads stay in
// their original storage. Only reached records need their links decoded.
class AuthorClosure {
public:
    using OwnerSink = std::function<void(std::string_view)>;
    explicit AuthorClosure(const AuthorEnvelope* root, OwnerSink owner = {});
    void include(const AuthorEnvelope& object);
    AuthorEnvelope selected() const;

private:
    friend bool computeAuthorClosure(const hash::FrameValue&, std::span<const hash::FrameValue>,
                                     bool&, hash::FrameValue&, std::string&);
    struct Entry {
        std::string_view id;
        const AuthorRecord* stored = nullptr;
        const hash::FrameValue* record = nullptr;
        bool marked = false;
    };
    const AuthorEnvelope* root_;
    OwnerSink owner_;
    std::vector<Entry> ids_;
    std::vector<size_t> pending_;
    size_t live_ = 0, retired_ = 0;
    void sortIds();
    size_t lookup(std::string_view id) const;
    void follow(const hash::FrameValue& refs);
};

// Convert a validated API or HASH envelope. Only HASH admits legacy maps.
AuthorEnvelope authorEnvelopeFromValue(const hash::FrameValue& value);
hash::FrameValue authorEnvelopeValue(const AuthorEnvelope& envelope);
AuthorStatus validateAuthorCapacity(const AuthorEnvelope& envelope, std::string& error);
// The caller supplies the tightest retained Undo constraint. On success the
// limit belongs to this step alone, so eviction releases exactly that bound.
AuthorStatus preflightAuthorTransition(const AuthorEnvelope& before, const AuthorEnvelope& after,
                                       std::string& error, u32& replayLimit);
void exchangeAuthorHistory(AuthorDataStore& store, Guid128 owner, AuthorEnvelope& snapshot);
void restoreAuthorHistory(AuthorDataStore& store, Guid128 owner, AuthorEnvelope snapshot);
// Added owners have fresh GUIDs. A replacement includes the owner's entire reservation set.
AuthorStatus preflightAuthorLedger(const AuthorDataStore& store, Guid128 owner, const AuthorEnvelope* replacement,
                                   std::span<const AuthorEnvelope* const> addedOwners, std::string& error);

struct AuthorReplacePlan {
    AuthorStatus     status = AuthorStatus::Ok;
    std::string      error;
    bool             changed = false;
    u32              replayLimit = kInvalidU32;
    hash::FrameValue nextEnvelope{};
};

AuthorReplacePlan planAuthorReplace(const hash::FrameValue& previousEnvelope,
                                    const std::vector<std::string>& allocatedIds,
                                    std::string_view currentEpoch,
                                    std::string_view expectedEpoch,
                                    u64 expectedRevision,
                                    hash::FrameValue incomingRecords,
                                    u32 replayLimit = kInvalidU32);

std::string_view classifyReferenceStatus(bool unresolved,
                                         bool ownerIsScene,
                                         bool ownerMissing,
                                         bool ownerAmbiguous,
                                         std::string_view refKind,
                                         bool recordPresent,
                                         std::string_view fieldAvailability);

} // namespace frame::editor::author
