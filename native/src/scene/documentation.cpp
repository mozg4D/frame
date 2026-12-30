#include "scene/documentation.hpp"

#include <algorithm>
#include <array>

namespace frame::doc {

Edit replacement(Text current, u32 start, u32 end, Text expected, size_t insertedUnits) {
    if (end < start || end > current.size() || end - start != expected.size() ||
        !std::equal(expected.begin(), expected.end(), current.begin() + start))
        return Edit::Conflict;
    for (const auto i : {start, end})
        if (i && i < current.size() && (current[i - 1] & 0xfc00) == 0xd800 && (current[i] & 0xfc00) == 0xdc00)
            return Edit::Split;
    if (insertedUnits > limit || current.size() - expected.size() > limit - insertedUnits)
        return Edit::TooLong;
    return Edit::Ok;
}

std::vector<u32> search(Text current, Text query) {
    std::vector<u32> result;
    if (query.empty() || query.size() > current.size()) return result;
    // Linear even for a long run of identical characters followed by a mismatch.
    std::vector<u32> prefix(query.size());
    const auto advance = [&](u32 n, u16 c) {
        while (n && c != query[n]) n = prefix[n - 1];
        return n + u32(c == query[n]);
    };
    for (size_t i = 1; i < query.size(); ++i) prefix[i] = advance(prefix[i - 1], query[i]);
    u32 matched = 0;
    for (u32 i = 0; i < current.size(); ++i) {
        matched = advance(matched, current[i]);
        if (matched != query.size()) continue;
        result.push_back(i + 1 - matched);
        matched = 0;
    }
    return result;
}

template<class View>
static std::vector<Reference> referencesIn(View text) {
    std::vector<Reference> out;
    constexpr std::string_view label = "object:";
    const auto space = [](auto c) { return c == ' ' || c == '\t'; };
    size_t line = 0;
    for (size_t pos = 0; pos < text.size();) {
        ++line;
        size_t begin = pos;
        while (pos < text.size() && text[pos] != '\n') ++pos;
        size_t end = pos++;
        if (begin < end && text[end - 1] == '\r') --end;
        while (begin < end && space(text[begin])) ++begin;
        if (end - begin < label.size() ||
            !std::equal(label.begin(), label.end(), text.begin() + begin, [](char a, auto b) {
                return a == (b >= 'A' && b <= 'Z' ? b + 'a' - 'A' : b);
            })) continue;
        begin += static_cast<u32>(label.size());
        while (begin < end && space(text[begin])) ++begin;
        while (begin < end && space(text[end - 1])) --end;
        std::optional<Guid128> id;
        if (end - begin == 32u) {
            std::array<char, 32> hex;
            for (u32 i = 0; i < 32u; ++i) {
                const auto c = static_cast<u16>(text[begin + i]);
                hex[i] = c < 128u ? static_cast<char>(c) : '?';
            }
            id = Guid128::fromHex({hex.data(), hex.size()});
        }
        out.push_back({line, begin, end, id});
    }
    return out;
}

std::vector<Reference> references(Text text) { return referencesIn(text); }
std::vector<Reference> references(std::string_view text) { return referencesIn(text); }

const char* referenceStatus(bool valid, size_t owners) {
    if (!valid) return "invalid";
    if (!owners) return "missing";
    return owners == 1 ? "present" : "ambiguous";
}

Append admission(size_t currentUnits, size_t incomingUnits) {
    if (incomingUnits > limit || currentUnits > limit) return Append::Reject;
    if (!incomingUnits) return Append::Skip;
    if (!currentUnits) return Append::First;
    return divider.size() <= limit - currentUnits && incomingUnits <= limit - currentUnits - divider.size()
        ? Append::Join : Append::Reject;
}

bool isWhitespaceCodePoint(u32 cp) noexcept {
    if (cp <= 0x20u) return cp == 0x20u || (cp >= 0x09u && cp <= 0x0Du);
    if (cp == 0x00A0u || cp == 0x1680u || (cp >= 0x2000u && cp <= 0x200Au) ||
        cp == 0x2028u || cp == 0x2029u || cp == 0x202Fu || cp == 0x205Fu ||
        cp == 0x3000u || cp == 0xFEFFu) {
        return true;
    }
    return false;
}

bool isWhitespaceOnlyUtf8(std::string_view text) noexcept {
    size_t i = 0u;
    while (i < text.size()) {
        const u8 b0 = static_cast<u8>(text[i]);
        if (b0 < 0x80u) {
            if (!isWhitespaceCodePoint(b0)) return false;
            ++i;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1u < text.size()) {
            const u8 b1 = static_cast<u8>(text[i + 1u]);
            if ((b1 & 0xC0u) != 0x80u) return false;
            const u32 cp = ((b0 & 0x1Fu) << 6u) | (b1 & 0x3Fu);
            if (cp < 0x80u || !isWhitespaceCodePoint(cp)) return false;
            i += 2u;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2u < text.size()) {
            const u8 b1 = static_cast<u8>(text[i + 1u]);
            const u8 b2 = static_cast<u8>(text[i + 2u]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            const u32 cp = ((b0 & 0x0Fu) << 12u) | ((b1 & 0x3Fu) << 6u) | (b2 & 0x3Fu);
            if (cp < 0x800u || !isWhitespaceCodePoint(cp)) return false;
            i += 3u;
        } else {
            return false;
        }
    }
    return true;
}

bool isWhitespaceOnlyUtf16(Text text) noexcept {
    for (u16 unit : text) {
        if (!isWhitespaceCodePoint(static_cast<u32>(unit))) return false;
    }
    return true;
}

bool parseVersionToken(std::string_view token, std::string_view& outEpoch, u64& outRevision) noexcept {
    if (token.empty() || token.size() > 280u) return false;
    const size_t colon = token.rfind(':');
    if (colon == std::string_view::npos || colon == 0u || colon > 256u || colon + 1u >= token.size()) return false;
    const std::string_view revStr = token.substr(colon + 1u);
    if (revStr.size() > 1u && revStr[0] == '0') return false;
    u64 rev = 0u;
    constexpr u64 kMaxSafe = 9007199254740991ull;
    for (char c : revStr) {
        if (c < '0' || c > '9') return false;
        const u64 d = static_cast<u64>(c - '0');
        if (rev > (kMaxSafe - d) / 10ull) return false;
        rev = rev * 10ull + d;
    }
    outEpoch = token.substr(0u, colon);
    outRevision = rev;
    return true;
}

std::string formatVersionToken(std::string_view epoch, u64 revision) {
    std::string out;
    out.reserve(epoch.size() + 22u);
    out.append(epoch);
    out.push_back(':');
    out.append(std::to_string(revision));
    return out;
}

bool isVersionTokenNewer(std::string_view candidate, std::string_view baseline) noexcept {
    std::string_view candEpoch, baseEpoch;
    u64 candRev = 0u, baseRev = 0u;
    if (!parseVersionToken(candidate, candEpoch, candRev) ||
        !parseVersionToken(baseline, baseEpoch, baseRev)) {
        return false;
    }
    return candEpoch != baseEpoch || candRev > baseRev;
}

BarrierStatus DocBarrierState::beginSeal(SealMode m, std::string_view epoch, u32& outSealId) {
    outSealId = 0u;
    if (!childOpen) return BarrierStatus::NoChildSkip;
    if (!portReady) return BarrierStatus::DocsPending;
    if (sealed) return BarrierStatus::BusyAlreadySealed;
    if (epoch.empty() || epoch.size() > 256u) return BarrierStatus::StaleEpoch;
    ++nextSealId;
    if (nextSealId == 0u) nextSealId = 1u;
    activeSealId = nextSealId;
    sealed = true;
    acknowledged = false;
    invalid = false;
    mode = m;
    expectedEpoch.assign(epoch);
    ackVersion.clear();
    invalidReason.clear();
    outSealId = activeSealId;
    return BarrierStatus::Ok;
}

BarrierStatus DocBarrierState::ackSeal(u32 sealId, bool ok, std::string_view ackVer,
                                       std::string_view liveVer, std::string_view liveEpoch) {
    if (!sealed || sealId == 0u || sealId != activeSealId) return BarrierStatus::SealInvalid;
    if (invalid) return BarrierStatus::SealInvalid;
    if (!childOpen || !portReady) {
        sealed = false;
        acknowledged = false;
        return BarrierStatus::DeadPort;
    }
    if (!ok) {
        sealed = false;
        acknowledged = false;
        return BarrierStatus::DocsPending;
    }
    std::string_view ackEpoch;
    u64 ackRev = 0u;
    if (!parseVersionToken(ackVer, ackEpoch, ackRev) ||
        ackVer != liveVer || ackEpoch != expectedEpoch ||
        (!liveEpoch.empty() && liveEpoch != expectedEpoch)) {
        sealed = false;
        acknowledged = false;
        return BarrierStatus::StaleEpoch;
    }
    acknowledged = true;
    ackVersion.assign(ackVer);
    return BarrierStatus::Ok;
}

BarrierStatus DocBarrierState::verifySeal(u32 sealId, std::string_view liveVer) const {
    if (!childOpen || !portReady) return BarrierStatus::DeadPort;
    if (invalid) return BarrierStatus::SealInvalid;
    if (!sealed || !acknowledged || sealId == 0u || sealId != activeSealId) return BarrierStatus::SealInvalid;
    if (ackVersion != liveVer) return BarrierStatus::StaleEpoch;
    return BarrierStatus::Ok;
}

void DocBarrierState::markInvalid(u32 sealId, std::string_view reason) {
    if (sealed && sealId != 0u && sealId == activeSealId) {
        invalid = true;
        invalidReason.assign(reason);
        if (!acknowledged) {
            sealed = false;
            activeSealId = 0u;
        }
    }
}

void DocBarrierState::onChildClosed() {
    childOpen = false;
    portReady = false;
    sealed = false;
    acknowledged = false;
    invalid = false;
    activeSealId = 0u;
    ackVersion.clear();
    invalidReason.clear();
}

void DocBarrierState::onReconnect() {
    if (sealed) {
        sealed = false;
        acknowledged = false;
        invalid = true;
        invalidReason = "Docs reconnected";
    }
    portReady = childOpen;
}

void DocBarrierState::onSceneReset() {
    if (sealed) {
        sealed = false;
        acknowledged = false;
        invalid = true;
        activeSealId = 0u;
        invalidReason = "Scene changed";
    }
}

void DocBarrierState::releaseSeal(u32 sealId) {
    if (sealed && sealId != 0u && sealId == activeSealId) {
        sealed = false;
        acknowledged = false;
        invalid = false;
        activeSealId = 0u;
        ackVersion.clear();
        invalidReason.clear();
    }
}

u8 transformDocPatchForRemoteEdit(DocPatchSpan& local, DocPatchSpan& remote) noexcept {
    const u64 aStart = local.offset;
    const u64 aEnd   = aStart + static_cast<u64>(local.removedLen);
    const u64 bStart = remote.offset;
    const u64 bEnd   = bStart + static_cast<u64>(remote.removedLen);
    if (aStart == aEnd && bStart == bEnd && aStart == bStart) return 0u;
    if (aEnd <= bStart) {
        const i64 delta = static_cast<i64>(local.insertedLen) - static_cast<i64>(local.removedLen);
        const i64 nextB = static_cast<i64>(bStart) + delta;
        if (nextB < 0 || static_cast<u64>(remote.removedLen) > static_cast<u64>(limit) ||
            static_cast<u64>(nextB) > static_cast<u64>(limit) - static_cast<u64>(remote.removedLen)) return 0u;
        remote.offset = static_cast<u32>(nextB);
        return 1u;
    }
    if (bEnd <= aStart) {
        const i64 delta = static_cast<i64>(remote.insertedLen) - static_cast<i64>(remote.removedLen);
        const i64 nextA = static_cast<i64>(aStart) + delta;
        if (nextA < 0 || static_cast<u64>(local.removedLen) > static_cast<u64>(limit) ||
            static_cast<u64>(nextA) > static_cast<u64>(limit) - static_cast<u64>(local.removedLen)) return 0u;
        local.offset = static_cast<u32>(nextA);
        return 1u;
    }
    return 0u;
}

} // namespace frame::doc
