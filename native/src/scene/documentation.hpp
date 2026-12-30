#pragma once

#include "core/types.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace frame::doc {

// The public document uses UTF-16 indices, including HASH tag 12. Hosts own
// storage, version tokens and lookups in their live object tables.
using Text = std::span<const u16>;
inline constexpr size_t limit = UINT32_MAX; // shared UTF-16 offset representation
inline constexpr std::string_view divider = "\n\n--- Imported scene documentation ---\n";
enum class Edit : u32 { Conflict, Ok, Split, TooLong };
Edit replacement(Text current, u32 start, u32 end, Text expected, size_t insertedUnits);

std::vector<u32> search(Text current, Text query);

struct Reference {
    size_t line, start, end;
    std::optional<Guid128> id;
};
// Reference offsets index the supplied view. The grammar is ASCII so desktop
// can slice the original bytes and web can slice the original UTF-16 string.
std::vector<Reference> references(Text text);
std::vector<Reference> references(std::string_view text);
const char* referenceStatus(bool valid, size_t owners);

enum class Append : u32 { Reject, Skip, First, Join };
Append admission(size_t currentUnits, size_t incomingUnits);

// Canonical ECMAScript whitespace checks (parity across UTF-8 Desktop and UTF-16 PWA).
bool isWhitespaceCodePoint(u32 cp) noexcept;
bool isWhitespaceOnlyUtf8(std::string_view text) noexcept;
bool isWhitespaceOnlyUtf16(Text text) noexcept;

// Canonical "<epoch>:<revision>" CAS version tokens.
bool parseVersionToken(std::string_view token, std::string_view& outEpoch, u64& outRevision) noexcept;
std::string formatVersionToken(std::string_view epoch, u64 revision);
bool isVersionTokenNewer(std::string_view candidate, std::string_view baseline) noexcept;

// Flush/seal/epoch-lease barrier state machine shared by save/replace file operations.
enum class SealMode : u8 { Save = 0, Replace = 1 };
enum class BarrierStatus : u32 {
    Ok                = 0,
    NoChildSkip       = 1,
    DocsPending       = 2,
    StaleEpoch        = 3,
    SealInvalid       = 4,
    DeadPort          = 5,
    BusyAlreadySealed = 6,
};

struct DocBarrierState {
    bool childOpen    = false;
    bool portReady    = false;
    bool sealed       = false;
    bool acknowledged = false;
    bool invalid      = false;
    u32  activeSealId = 0u;
    u32  nextSealId   = 0u;
    SealMode mode     = SealMode::Save;
    std::string expectedEpoch;
    std::string ackVersion;
    std::string invalidReason;

    BarrierStatus beginSeal(SealMode m, std::string_view epoch, u32& outSealId);
    BarrierStatus ackSeal(u32 sealId, bool ok, std::string_view ackVer,
                          std::string_view liveVer, std::string_view liveEpoch);
    BarrierStatus verifySeal(u32 sealId, std::string_view liveVer) const;
    void markInvalid(u32 sealId, std::string_view reason);
    void onChildClosed();
    void onReconnect();
    void onSceneReset();
    void releaseSeal(u32 sealId);
};

// Local Undo OT commutation against a disjoint remote edit.
// Returns 1 if disjoint (updates both local and remote offsets in-place), 0 if overlapping/ambiguous.
struct DocPatchSpan {
    u32 offset      = 0u;
    u32 removedLen  = 0u;
    u32 insertedLen = 0u;
};
u8 transformDocPatchForRemoteEdit(DocPatchSpan& local, DocPatchSpan& remote) noexcept;
} // namespace frame::doc

// Projected into the synchronous editor in the detached document window.
// Offsets use each host's native string units. The budget includes patch metadata.
namespace frame::doc::history {
inline constexpr int docEditKind(std::string_view type, bool boundary) {
    if (type == "insertText" && !boundary) return 1;
    if (type == "deleteContentBackward") return 2;
    if (type == "deleteContentForward") return 3;
    return 0;
}
inline constexpr bool joinDocEdits(int kind, int previous, double elapsed, i64 start, i64 erased, i64 added, i64 anchor, i64 before, i64 after) {
    if (!kind || kind != previous || elapsed < 0 || elapsed > 1000) return false;
    if (kind == 1) return !erased && !before && start == anchor + after;
    if (added || after) return false;
    return kind == 2 ? start + erased == anchor : start == anchor;
}
inline constexpr i64 docPatchBytes(i64 payload) { return 192 + payload; }
inline constexpr i64 docHistoryBudget() { return 8 * 1024 * 1024; }
inline constexpr bool trimDocEdits(i64 bytes, i64 entries, i64 budget) {
    return bytes > budget && entries > 1;
}
} // namespace frame::doc::history
