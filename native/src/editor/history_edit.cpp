#include "editor/history_edit.hpp"

#include "editor/fields_contract.hpp"
#include "editor/selection.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ranges>

namespace frame::editor::history {
namespace {

u64 satAdd(u64 a, u64 b) noexcept {
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

u64 strBytes(const std::string& s) noexcept {
    return s.size();
}

void wrU8(std::vector<u8>& out, u8 v) { out.push_back(v); }
void wrU16(std::vector<u8>& out, u16 v) {
    const size_t at = out.size();
    out.resize(at + 2u);
    std::memcpy(out.data() + at, &v, 2u);
}
void wrU32(std::vector<u8>& out, u32 v) {
    const size_t at = out.size();
    out.resize(at + 4u);
    std::memcpy(out.data() + at, &v, 4u);
}
void wrI32(std::vector<u8>& out, i32 v) {
    const size_t at = out.size();
    out.resize(at + 4u);
    std::memcpy(out.data() + at, &v, 4u);
}
void wrF64(std::vector<u8>& out, f64 v) {
    const size_t at = out.size();
    out.resize(at + 8u);
    std::memcpy(out.data() + at, &v, 8u);
}
void wrGuid(std::vector<u8>& out, const Guid128& g) {
    u8 buf[16];
    g.toWireBytes(buf);
    const size_t at = out.size();
    out.resize(at + 16u);
    std::memcpy(out.data() + at, buf, 16u);
}
void wrBytes(std::vector<u8>& out, std::span<const u8> b) {
    wrU32(out, static_cast<u32>(b.size()));
    if (!b.empty()) {
        const size_t at = out.size();
        out.resize(at + b.size());
        std::memcpy(out.data() + at, b.data(), b.size());
    }
}
void wrStr(std::vector<u8>& out, std::string_view s) {
    wrU32(out, static_cast<u32>(s.size()));
    if (!s.empty()) {
        const size_t at = out.size();
        out.resize(at + s.size());
        std::memcpy(out.data() + at, s.data(), s.size());
    }
}

struct BinReader {
    const u8* cur = nullptr;
    const u8* end = nullptr;

    size_t remaining() const noexcept { return static_cast<size_t>(end - cur); }
    bool rdU8(u8& v) noexcept {
        if (remaining() < 1u) return false;
        v = *cur++;
        return true;
    }
    bool rdU16(u16& v) noexcept {
        if (remaining() < 2u) return false;
        std::memcpy(&v, cur, 2u);
        cur += 2u;
        return true;
    }
    bool rdU32(u32& v) noexcept {
        if (remaining() < 4u) return false;
        std::memcpy(&v, cur, 4u);
        cur += 4u;
        return true;
    }
    bool rdI32(i32& v) noexcept {
        if (remaining() < 4u) return false;
        std::memcpy(&v, cur, 4u);
        cur += 4u;
        return true;
    }
    bool rdF64(f64& v) noexcept {
        if (remaining() < 8u) return false;
        std::memcpy(&v, cur, 8u);
        cur += 8u;
        return true;
    }
    bool rdGuid(Guid128& g) noexcept {
        if (remaining() < 16u) return false;
        g = Guid128::fromWireBytes(cur);
        cur += 16u;
        return true;
    }
    bool rdBytes(std::vector<u8>& out) {
        u32 n = 0u;
        if (!rdU32(n) || remaining() < n) return false;
        out.assign(cur, cur + n);
        cur += n;
        return true;
    }
    bool rdStr(std::string& out) {
        u32 n = 0u;
        if (!rdU32(n) || remaining() < n) return false;
        out.assign(reinterpret_cast<const char*>(cur), n);
        cur += n;
        return true;
    }
};

bool validTextUtf8(std::string_view s) noexcept {
    return fields::validateNativeNameUtf8(s);
}

bool validSelectionPair(std::span<const Guid128> ordered, const Guid128& primary) {
    u32 ordinal = 0u;
    if (!selectionFocus({ordered, primary}, ordinal)) return false;
    for (const Guid128& g : ordered) {
        if (!g.isValid()) return false;
    }
    return true;
}

} // namespace

// =============================================================================
// Record Helpers
// =============================================================================

bool SelectionEdit::isNoOp() const noexcept {
    const bool keysUnchanged = std::all_of(keys.begin(), keys.end(), [](const RowOrderKey& k) { return k.before == k.after; });
    return beforeOrdered == afterOrdered && beforePrimary == afterPrimary && keysUnchanged;
}

u64 SelectionEdit::heapBytes() const noexcept {
    return static_cast<u64>(beforeOrdered.size() + afterOrdered.size()) * sizeof(Guid128) +
           static_cast<u64>(keys.size()) * sizeof(RowOrderKey);
}

bool RowOrderEdit::isNoOp() const noexcept {
    const bool keysUnchanged = std::all_of(keys.begin(), keys.end(), [](const RowOrderKey& k) { return k.before == k.after; });
    const bool customChanged = (flags & kRowOrderHasCustom) != 0u &&
        (((flags & kRowOrderBeforeCustom) != 0u) != ((flags & kRowOrderAfterCustom) != 0u));
    const bool foldChanged = (flags & kRowOrderHasFold) != 0u &&
        (((flags & kRowOrderBeforeFolded) != 0u) != ((flags & kRowOrderAfterFolded) != 0u));
    return keysUnchanged && !customChanged && !foldChanged;
}

u64 RowOrderEdit::heapBytes() const noexcept {
    return static_cast<u64>(keys.size()) * sizeof(RowOrderKey);
}

bool ParamDeltaEdit::isNoOp() const noexcept {
    if (beforeType != afterType) return false;
    if ((flags & kParamHasName) && beforeName != afterName) return false;
    if ((flags & kParamHasParamsFv) && beforeParamsFv != afterParamsFv) return false;
    if ((flags & kParamHasSplineBlob) && beforeSplineBlob != afterSplineBlob) return false;
    if (flags & kParamHasFieldEntry) {
        const bool hadB = (flags & kParamHadBeforeFld) != 0u;
        const bool hasA = (flags & kParamHasAfterFld) != 0u;
        if (hadB != hasA) return false;
        if (hadB) {
            if (beforeFieldKind != afterFieldKind || beforeFieldStr != afterFieldStr ||
                beforeFieldBool != afterFieldBool ||
                std::memcmp(&beforeFieldNum, &afterFieldNum, sizeof(f64)) != 0) {
                return false;
            }
        }
    }
    return true;
}

u64 ParamDeltaEdit::heapBytes() const noexcept {
    return strBytes(beforeName) + strBytes(afterName) +
           beforeParamsFv.size() + afterParamsFv.size() +
           beforeSplineBlob.size() + afterSplineBlob.size() +
           strBytes(fieldName) + strBytes(beforeFieldKind) + strBytes(afterFieldKind) +
           strBytes(beforeFieldStr) + strBytes(afterFieldStr);
}

bool MaterialDeltaEdit::isNoOp() const noexcept {
    switch (opKind) {
    case MaterialOpKind::Rename:
        return beforeName == afterName;
    case MaterialOpKind::AssignBase:
        return beforeMatUid == afterMatUid && beforeMatIdx == afterMatIdx;
    case MaterialOpKind::HiddenCards:
        return hideBefore == hideAfter || cardTextureUids.empty();
    case MaterialOpKind::NamedSurface:
        return hadSurfaceBefore == hasSurfaceAfter &&
               beforeCells == afterCells &&
               beforeCellKeys == afterCellKeys;
    }
    return true;
}

u64 MaterialDeltaEdit::heapBytes() const noexcept {
    u64 bytes = strBytes(beforeName) + strBytes(afterName) +
                static_cast<u64>(cardTextureUids.size()) * sizeof(Guid128) +
                static_cast<u64>(beforeCells.size() + afterCells.size()) * sizeof(u32);
    for (const auto& s : beforeCellKeys) bytes += strBytes(s) + sizeof(std::string);
    for (const auto& s : afterCellKeys) bytes += strBytes(s) + sizeof(std::string);
    return bytes;
}

u64 HistoryBatch::heapBytes() const noexcept {
    u64 total = static_cast<u64>(records.size()) * sizeof(HistoryRecord);
    for (const auto& rec : records) {
        total = satAdd(total, std::visit([](const auto& r) { return r.heapBytes(); }, rec));
    }
    return total;
}

// =============================================================================
// Validation & Planning
// =============================================================================

namespace {

Status validateRecord(const HistoryRecord& rec) {
    return std::visit([](const auto& r) -> Status {
        using T = std::decay_t<decltype(r)>;
        if constexpr (std::is_same_v<T, SelectionEdit>) {
            if (!validSelectionPair(r.beforeOrdered, r.beforePrimary) ||
                !validSelectionPair(r.afterOrdered, r.afterPrimary)) {
                return Status::InvalidInput;
            }
            for (const auto& k : r.keys) {
                if (!k.owner.isValid()) return Status::InvalidInput;
            }
            return Status::Ok;
        } else if constexpr (std::is_same_v<T, RowOrderEdit>) {
            for (const auto& k : r.keys) {
                if (!k.owner.isValid()) return Status::InvalidInput;
            }
            if ((r.flags & kRowOrderHasFold) && !r.foldOwner.isValid()) return Status::InvalidInput;
            return Status::Ok;
        } else if constexpr (std::is_same_v<T, ParamDeltaEdit>) {
            if (!r.owner.isValid()) return Status::InvalidInput;
            if ((r.flags & kParamHasName) && (!validTextUtf8(r.beforeName) || !validTextUtf8(r.afterName))) {
                return Status::InvalidInput;
            }
            if (r.flags & kParamHasFieldEntry) {
                if (r.fieldName.empty() || !validTextUtf8(r.fieldName)) return Status::InvalidInput;
                if ((r.flags & kParamHadBeforeFld) &&
                    (!validTextUtf8(r.beforeFieldKind) || !validTextUtf8(r.beforeFieldStr) || !std::isfinite(r.beforeFieldNum))) {
                    return Status::InvalidInput;
                }
                if ((r.flags & kParamHasAfterFld) &&
                    (!validTextUtf8(r.afterFieldKind) || !validTextUtf8(r.afterFieldStr) || !std::isfinite(r.afterFieldNum))) {
                    return Status::InvalidInput;
                }
            }
            return Status::Ok;
        } else if constexpr (std::is_same_v<T, MaterialDeltaEdit>) {
            switch (r.opKind) {
            case MaterialOpKind::Rename:
                if (!r.targetGuid.isValid() || r.beforeName.empty() || r.afterName.empty() ||
                    !validTextUtf8(r.beforeName) || !validTextUtf8(r.afterName)) {
                    return Status::InvalidInput;
                }
                return Status::Ok;
            case MaterialOpKind::AssignBase:
                return r.targetGuid.isValid() ? Status::Ok : Status::InvalidInput;
            case MaterialOpKind::HiddenCards:
                for (const Guid128& g : r.cardTextureUids) {
                    if (!g.isValid()) return Status::InvalidInput;
                }
                return Status::Ok;
            case MaterialOpKind::NamedSurface:
                if (!r.targetGuid.isValid() || r.beforeName.empty() || !validTextUtf8(r.beforeName)) {
                    return Status::InvalidInput;
                }
                for (const auto& k : r.beforeCellKeys) if (!validTextUtf8(k)) return Status::InvalidInput;
                for (const auto& k : r.afterCellKeys) if (!validTextUtf8(k)) return Status::InvalidInput;
                return Status::Ok;
            default:
                return Status::InvalidInput;
            }
        }
    }, rec);
}

} // namespace

Status planHistoryBatch(const HistoryBatch& input, HistoryBatch& out) {
    out.records.clear();
    out.records.reserve(input.records.size());
    for (const auto& rec : input.records) {
        const Status st = validateRecord(rec);
        if (st != Status::Ok) {
            out.records.clear();
            return st;
        }
        const bool noop = std::visit([](const auto& r) { return r.isNoOp(); }, rec);
        if (!noop) out.records.push_back(rec);
    }
    return out.records.empty() ? Status::NoOp : Status::Ok;
}

// =============================================================================
// Binary FHB\x01 Codec
// =============================================================================

bool encodeHistoryBatch(const HistoryBatch& batch, std::vector<u8>& out) {
    out.clear();
    if (batch.records.size() > UINT32_MAX) return false;
    u32 summaryMask = kHistoryBatchVersion;
    for (const auto& rec : batch.records) {
        if (validateRecord(rec) != Status::Ok) return false;
        const u16 k = std::visit([](const auto& r) -> u16 {
            using T = std::decay_t<decltype(r)>;
            if constexpr (std::is_same_v<T, SelectionEdit>) return static_cast<u16>(RecordKind::Selection);
            else if constexpr (std::is_same_v<T, RowOrderEdit>) return static_cast<u16>(RecordKind::RowOrder);
            else if constexpr (std::is_same_v<T, ParamDeltaEdit>) return static_cast<u16>(RecordKind::ParamDelta);
            else return static_cast<u16>(RecordKind::MaterialDelta);
        }, rec);
        summaryMask |= (1u << (7u + k));
    }

    wrU32(out, kHistoryBatchMagic);
    wrU32(out, summaryMask);
    wrU32(out, static_cast<u32>(batch.records.size()));
    wrU32(out, 0u);

    std::vector<u8> payload;
    for (const auto& rec : batch.records) {
        payload.clear();
        u16 kind = 0u;
        u16 flags = 0u;
        std::visit([&](const auto& r) {
            using T = std::decay_t<decltype(r)>;
            if constexpr (std::is_same_v<T, SelectionEdit>) {
                kind = static_cast<u16>(RecordKind::Selection);
                flags = r.modeFlags;
                wrU32(payload, static_cast<u32>(r.beforeOrdered.size()));
                wrU32(payload, static_cast<u32>(r.afterOrdered.size()));
                wrU32(payload, static_cast<u32>(r.keys.size()));
                wrGuid(payload, r.beforePrimary);
                wrGuid(payload, r.afterPrimary);
                for (const auto& g : r.beforeOrdered) wrGuid(payload, g);
                for (const auto& g : r.afterOrdered) wrGuid(payload, g);
                for (const auto& k : r.keys) {
                    wrGuid(payload, k.owner);
                    wrI32(payload, k.before);
                    wrI32(payload, k.after);
                }
            } else if constexpr (std::is_same_v<T, RowOrderEdit>) {
                kind = static_cast<u16>(RecordKind::RowOrder);
                flags = r.flags;
                wrU32(payload, static_cast<u32>(r.keys.size()));
                wrGuid(payload, r.foldOwner);
                for (const auto& k : r.keys) {
                    wrGuid(payload, k.owner);
                    wrI32(payload, k.before);
                    wrI32(payload, k.after);
                }
            } else if constexpr (std::is_same_v<T, ParamDeltaEdit>) {
                kind = static_cast<u16>(RecordKind::ParamDelta);
                wrGuid(payload, r.owner);
                wrU32(payload, r.flags);
                wrU8(payload, r.beforeType);
                wrU8(payload, r.afterType);
                wrU16(payload, 0u);
                if (r.flags & kParamHasName) {
                    wrStr(payload, r.beforeName);
                    wrStr(payload, r.afterName);
                }
                if (r.flags & kParamHasParamsFv) {
                    wrBytes(payload, r.beforeParamsFv);
                    wrBytes(payload, r.afterParamsFv);
                }
                if (r.flags & kParamHasSplineBlob) {
                    wrBytes(payload, r.beforeSplineBlob);
                    wrBytes(payload, r.afterSplineBlob);
                }
                if (r.flags & kParamHasFieldEntry) {
                    wrStr(payload, r.fieldName);
                    if (r.flags & kParamHadBeforeFld) {
                        wrStr(payload, r.beforeFieldKind);
                        wrStr(payload, r.beforeFieldStr);
                        wrF64(payload, r.beforeFieldNum);
                        wrU8(payload, r.beforeFieldBool ? 1u : 0u);
                    }
                    if (r.flags & kParamHasAfterFld) {
                        wrStr(payload, r.afterFieldKind);
                        wrStr(payload, r.afterFieldStr);
                        wrF64(payload, r.afterFieldNum);
                        wrU8(payload, r.afterFieldBool ? 1u : 0u);
                    }
                }
            } else if constexpr (std::is_same_v<T, MaterialDeltaEdit>) {
                kind = static_cast<u16>(RecordKind::MaterialDelta);
                flags = static_cast<u16>(r.opKind);
                wrGuid(payload, r.targetGuid);
                switch (r.opKind) {
                case MaterialOpKind::Rename:
                    wrStr(payload, r.beforeName);
                    wrStr(payload, r.afterName);
                    break;
                case MaterialOpKind::AssignBase:
                    wrGuid(payload, r.beforeMatUid);
                    wrGuid(payload, r.afterMatUid);
                    wrU32(payload, r.beforeMatIdx);
                    wrU32(payload, r.afterMatIdx);
                    break;
                case MaterialOpKind::HiddenCards:
                    wrU8(payload, (r.hideBefore ? 1u : 0u) | (r.hideAfter ? 2u : 0u));
                    wrU32(payload, static_cast<u32>(r.cardTextureUids.size()));
                    for (const auto& g : r.cardTextureUids) wrGuid(payload, g);
                    break;
                case MaterialOpKind::NamedSurface:
                    wrStr(payload, r.beforeName);
                    wrU8(payload, (r.hadSurfaceBefore ? 1u : 0u) | (r.hasSurfaceAfter ? 2u : 0u));
                    wrU32(payload, static_cast<u32>(r.beforeCells.size()));
                    wrU32(payload, static_cast<u32>(r.afterCells.size()));
                    wrU32(payload, static_cast<u32>(r.beforeCellKeys.size()));
                    wrU32(payload, static_cast<u32>(r.afterCellKeys.size()));
                    for (u32 c : r.beforeCells) wrU32(payload, c);
                    for (u32 c : r.afterCells) wrU32(payload, c);
                    for (const auto& s : r.beforeCellKeys) wrStr(payload, s);
                    for (const auto& s : r.afterCellKeys) wrStr(payload, s);
                    break;
                }
            }
        }, rec);

        if (payload.size() > UINT32_MAX) return false;
        wrU16(out, kind);
        wrU16(out, flags);
        wrU32(out, static_cast<u32>(payload.size()));
        if (!payload.empty()) {
            const size_t at = out.size();
            out.resize(at + payload.size());
            std::memcpy(out.data() + at, payload.data(), payload.size());
        }
        const size_t pad = (8u - (out.size() & 7u)) & 7u;
        for (size_t p = 0u; p < pad; ++p) out.push_back(0u);
    }
    return true;
}

bool decodeHistoryBatch(std::span<const u8> bytes, HistoryBatch& out) {
    out.records.clear();
    if (bytes.size() < 16u || (bytes.size() & 7u) != 0u) return false;
    BinReader rd{bytes.data(), bytes.data() + bytes.size()};
    u32 magic = 0u, verAndMask = 0u, count = 0u, reserved = 0u;
    if (!rd.rdU32(magic) || !rd.rdU32(verAndMask) || !rd.rdU32(count) || !rd.rdU32(reserved)) return false;
    if (magic != kHistoryBatchMagic || (verAndMask & 0xFFu) != kHistoryBatchVersion || reserved != 0u) return false;
    if (count > bytes.size() / 8u) return false;

    out.records.reserve(count);
    for (u32 i = 0u; i < count; ++i) {
        u16 kind = 0u, flags = 0u;
        u32 payLen = 0u;
        if (!rd.rdU16(kind) || !rd.rdU16(flags) || !rd.rdU32(payLen)) return false;
        const u64 padded = (static_cast<u64>(payLen) + 7u) & ~u64{7};
        if (padded > rd.remaining()) return false;
        BinReader pr{rd.cur, rd.cur + payLen};
        const u8* padStart = rd.cur + payLen;
        for (size_t p = payLen; p < static_cast<size_t>(padded); ++p) {
            if (padStart[p - payLen] != 0u) return false;
        }
        rd.cur += static_cast<size_t>(padded);

        HistoryRecord rec{};
        switch (static_cast<RecordKind>(kind)) {
        case RecordKind::Selection: {
            SelectionEdit e{};
            e.modeFlags = static_cast<u8>(flags & 0xFFu);
            u32 nb = 0u, na = 0u, nk = 0u;
            if (!pr.rdU32(nb) || !pr.rdU32(na) || !pr.rdU32(nk) ||
                !pr.rdGuid(e.beforePrimary) || !pr.rdGuid(e.afterPrimary)) return false;
            const u64 need = static_cast<u64>(nb) * 16u + static_cast<u64>(na) * 16u + static_cast<u64>(nk) * 24u;
            if (need > pr.remaining()) return false;
            e.beforeOrdered.resize(nb);
            for (u32 j = 0u; j < nb; ++j) if (!pr.rdGuid(e.beforeOrdered[j])) return false;
            e.afterOrdered.resize(na);
            for (u32 j = 0u; j < na; ++j) if (!pr.rdGuid(e.afterOrdered[j])) return false;
            e.keys.resize(nk);
            for (u32 j = 0u; j < nk; ++j) {
                if (!pr.rdGuid(e.keys[j].owner) || !pr.rdI32(e.keys[j].before) || !pr.rdI32(e.keys[j].after)) return false;
            }
            if (pr.remaining() != 0u) return false;
            rec = std::move(e);
            break;
        }
        case RecordKind::RowOrder: {
            RowOrderEdit e{};
            e.flags = static_cast<u8>(flags & 0xFFu);
            u32 nk = 0u;
            if (!pr.rdU32(nk) || !pr.rdGuid(e.foldOwner)) return false;
            if (static_cast<u64>(nk) * 24u > pr.remaining()) return false;
            e.keys.resize(nk);
            for (u32 j = 0u; j < nk; ++j) {
                if (!pr.rdGuid(e.keys[j].owner) || !pr.rdI32(e.keys[j].before) || !pr.rdI32(e.keys[j].after)) return false;
            }
            if (pr.remaining() != 0u) return false;
            rec = std::move(e);
            break;
        }
        case RecordKind::ParamDelta: {
            ParamDeltaEdit e{};
            u16 pad16 = 0u;
            if (!pr.rdGuid(e.owner) || !pr.rdU32(e.flags) || !pr.rdU8(e.beforeType) ||
                !pr.rdU8(e.afterType) || !pr.rdU16(pad16) || pad16 != 0u) return false;
            if (e.flags & kParamHasName) {
                if (!pr.rdStr(e.beforeName) || !pr.rdStr(e.afterName)) return false;
            }
            if (e.flags & kParamHasParamsFv) {
                if (!pr.rdBytes(e.beforeParamsFv) || !pr.rdBytes(e.afterParamsFv)) return false;
            }
            if (e.flags & kParamHasSplineBlob) {
                if (!pr.rdBytes(e.beforeSplineBlob) || !pr.rdBytes(e.afterSplineBlob)) return false;
            }
            if (e.flags & kParamHasFieldEntry) {
                if (!pr.rdStr(e.fieldName)) return false;
                if (e.flags & kParamHadBeforeFld) {
                    u8 b = 0u;
                    if (!pr.rdStr(e.beforeFieldKind) || !pr.rdStr(e.beforeFieldStr) ||
                        !pr.rdF64(e.beforeFieldNum) || !pr.rdU8(b)) return false;
                    e.beforeFieldBool = (b != 0u);
                }
                if (e.flags & kParamHasAfterFld) {
                    u8 b = 0u;
                    if (!pr.rdStr(e.afterFieldKind) || !pr.rdStr(e.afterFieldStr) ||
                        !pr.rdF64(e.afterFieldNum) || !pr.rdU8(b)) return false;
                    e.afterFieldBool = (b != 0u);
                }
            }
            if (pr.remaining() != 0u) return false;
            rec = std::move(e);
            break;
        }
        case RecordKind::MaterialDelta: {
            MaterialDeltaEdit e{};
            e.opKind = static_cast<MaterialOpKind>(flags & 0xFFu);
            if (!pr.rdGuid(e.targetGuid)) return false;
            switch (e.opKind) {
            case MaterialOpKind::Rename:
                if (!pr.rdStr(e.beforeName) || !pr.rdStr(e.afterName)) return false;
                break;
            case MaterialOpKind::AssignBase:
                if (!pr.rdGuid(e.beforeMatUid) || !pr.rdGuid(e.afterMatUid) ||
                    !pr.rdU32(e.beforeMatIdx) || !pr.rdU32(e.afterMatIdx)) return false;
                break;
            case MaterialOpKind::HiddenCards: {
                u8 hf = 0u; u32 nc = 0u;
                if (!pr.rdU8(hf) || !pr.rdU32(nc) || static_cast<u64>(nc) * 16u > pr.remaining()) return false;
                e.hideBefore = (hf & 1u) != 0u;
                e.hideAfter  = (hf & 2u) != 0u;
                e.cardTextureUids.resize(nc);
                for (u32 j = 0u; j < nc; ++j) if (!pr.rdGuid(e.cardTextureUids[j])) return false;
                break;
            }
            case MaterialOpKind::NamedSurface: {
                u8 sf = 0u; u32 nbc = 0u, nac = 0u, nbk = 0u, nak = 0u;
                if (!pr.rdStr(e.beforeName) || !pr.rdU8(sf) ||
                    !pr.rdU32(nbc) || !pr.rdU32(nac) || !pr.rdU32(nbk) || !pr.rdU32(nak)) return false;
                if ((static_cast<u64>(nbc) + static_cast<u64>(nac) +
                     static_cast<u64>(nbk) + static_cast<u64>(nak)) * 4u > pr.remaining()) return false;
                e.hadSurfaceBefore = (sf & 1u) != 0u;
                e.hasSurfaceAfter  = (sf & 2u) != 0u;
                e.beforeCells.resize(nbc);
                for (u32 j = 0u; j < nbc; ++j) if (!pr.rdU32(e.beforeCells[j])) return false;
                e.afterCells.resize(nac);
                for (u32 j = 0u; j < nac; ++j) if (!pr.rdU32(e.afterCells[j])) return false;
                e.beforeCellKeys.resize(nbk);
                for (u32 j = 0u; j < nbk; ++j) if (!pr.rdStr(e.beforeCellKeys[j])) return false;
                e.afterCellKeys.resize(nak);
                for (u32 j = 0u; j < nak; ++j) if (!pr.rdStr(e.afterCellKeys[j])) return false;
                break;
            }
            default:
                return false;
            }
            if (pr.remaining() != 0u) return false;
            rec = std::move(e);
            break;
        }
        default:
            return false;
        }
        if (validateRecord(rec) != Status::Ok) return false;
        out.records.push_back(std::move(rec));
    }
    return rd.remaining() == 0u;
}

// =============================================================================
// Bidirectional Replay Resolution
// =============================================================================

Status resolveParamDelta(const ParamDeltaEdit& edit, const LiveParamState& live, bool inverse, ParamTarget& out) {
    out = {};
    if (!live.exists) return Status::HistoryConflict;
    const u8 expectedType = inverse ? edit.afterType : edit.beforeType;
    if (live.type != expectedType) return Status::HistoryConflict;
    if ((edit.flags & kParamHasName) && live.name != (inverse ? edit.afterName : edit.beforeName)) {
        return Status::HistoryConflict;
    }
    out.owner      = edit.owner;
    out.flags      = edit.flags;
    out.targetType = inverse ? edit.beforeType : edit.afterType;
    if (edit.flags & kParamHasName) out.name = inverse ? edit.beforeName : edit.afterName;
    if (edit.flags & kParamHasParamsFv) out.paramsFv = inverse ? std::span<const u8>(edit.beforeParamsFv) : std::span<const u8>(edit.afterParamsFv);
    if (edit.flags & kParamHasSplineBlob) out.splineBlob = inverse ? std::span<const u8>(edit.beforeSplineBlob) : std::span<const u8>(edit.afterSplineBlob);
    if (edit.flags & kParamHasFieldEntry) {
        out.fieldName = edit.fieldName;
        out.hasField  = inverse ? ((edit.flags & kParamHadBeforeFld) != 0u) : ((edit.flags & kParamHasAfterFld) != 0u);
        if (out.hasField) {
            out.fieldKind = inverse ? edit.beforeFieldKind : edit.afterFieldKind;
            out.fieldStr  = inverse ? edit.beforeFieldStr  : edit.afterFieldStr;
            out.fieldNum  = inverse ? edit.beforeFieldNum  : edit.afterFieldNum;
            out.fieldBool = inverse ? edit.beforeFieldBool : edit.afterFieldBool;
        }
    }
    return Status::Ok;
}

Status resolveMaterialDelta(const MaterialDeltaEdit& edit, const LiveMaterialState& live, bool inverse, MaterialTarget& out) {
    out = {};
    out.opKind     = edit.opKind;
    out.targetGuid = edit.targetGuid;
    switch (edit.opKind) {
    case MaterialOpKind::Rename: {
        if (!live.exists) return Status::HistoryConflict;
        const std::string_view expected = inverse ? edit.afterName : edit.beforeName;
        if (live.name != expected) return Status::HistoryConflict;
        out.name = inverse ? edit.beforeName : edit.afterName;
        return Status::Ok;
    }
    case MaterialOpKind::AssignBase: {
        if (!live.exists) return Status::HistoryConflict;
        out.matUid = inverse ? edit.beforeMatUid : edit.afterMatUid;
        out.matIdx = inverse ? edit.beforeMatIdx : edit.afterMatIdx;
        return Status::Ok;
    }
    case MaterialOpKind::HiddenCards: {
        out.hidden          = inverse ? edit.hideBefore : edit.hideAfter;
        out.cardTextureUids = edit.cardTextureUids;
        return Status::Ok;
    }
    case MaterialOpKind::NamedSurface: {
        if (!live.exists) return Status::HistoryConflict;
        out.name       = edit.beforeName;
        out.hasSurface = inverse ? edit.hadSurfaceBefore : edit.hasSurfaceAfter;
        out.cells      = inverse ? std::span<const u32>(edit.beforeCells) : std::span<const u32>(edit.afterCells);
        out.cellKeys   = inverse ? std::span<const std::string>(edit.beforeCellKeys) : std::span<const std::string>(edit.afterCellKeys);
        return Status::Ok;
    }
    }
    return Status::InvalidInput;
}

// =============================================================================
// Portable Byte-Budget Eviction & Unified Transaction Ledger
// =============================================================================

size_t computeBudgetEvictionPrefix(std::span<const u64> entryBytes,
                                   size_t available,
                                   size_t minCount,
                                   u64 currentTotal,
                                   u64 limit,
                                   u64 hysteresisDenom) noexcept {
    const size_t cap = std::min(available, entryBytes.size());
    if (cap == 0u) return 0u;
    const u64 target = (hysteresisDenom > 0u) ? (limit - limit / hysteresisDenom) : limit;
    size_t n = 0u;
    u64 remaining = currentTotal;
    do {
        const u64 b = entryBytes[n++];
        remaining = remaining > b ? (remaining - b) : 0u;
    } while (n < cap && (n < minCount || (remaining > target && (remaining > limit || n + 1u < cap))));
    return n;
}

void JournalLedger::recomputeTotals() noexcept {
    undoTotalBytes_ = undoUiBytes_ = 0u;
    for (const auto& e : journal_.branch(true)) {
        undoTotalBytes_ = satAdd(undoTotalBytes_, e.totalBytes);
        undoUiBytes_    = satAdd(undoUiBytes_, e.uiBytes);
    }
    redoTotalBytes_ = redoUiBytes_ = 0u;
    for (const auto& e : journal_.branch(false)) {
        redoTotalBytes_ = satAdd(redoTotalBytes_, e.totalBytes);
        redoUiBytes_    = satAdd(redoUiBytes_, e.uiBytes);
    }
    pendingTotalBytes_ = pendingUiBytes_ = 0u;
    for (const auto& e : journal_.pending()) {
        pendingTotalBytes_ = satAdd(pendingTotalBytes_, e.totalBytes);
        pendingUiBytes_    = satAdd(pendingUiBytes_, e.uiBytes);
    }
}

LedgerStatus JournalLedger::status() const noexcept {
    const auto* u = journal_.head(true);
    const auto* r = journal_.head(false);
    return {
        journal_.depth(true),
        journal_.depth(false),
        u ? static_cast<u32>(u->label()) : 0u,
        r ? static_cast<u32>(r->label()) : 0u,
        undoTotalBytes_,
        redoTotalBytes_,
        pendingTotalBytes_,
        satAdd(undoUiBytes_, redoUiBytes_),
        policy_.totalLimit,
        policy_.uiLimit,
        journal_.failed,
    };
}

u64 JournalLedger::record(HistoryStorage storage, u64 bytes) {
    if (storage < HistoryStorage::Ui || storage > HistoryStorage::Geometry) return 0u;
    if (journal_.mark() > 9007199254740991ull) return 0u;
    LedgerEntry entry{};
    const u64 uiCharge = (storage == HistoryStorage::Ui) ? bytes : 0u;
    entry.ops.push_back({journal_.mark(), storage, bytes});
    entry.totalBytes = bytes;
    entry.uiBytes    = uiCharge;
    const u64 seq = journal_.append(std::move(entry), [&](const auto&) {
        redoTotalBytes_ = 0u;
        redoUiBytes_    = 0u;
    });
    if (!seq) return 0u;
    if (journal_.recording()) {
        pendingTotalBytes_ = satAdd(pendingTotalBytes_, bytes);
        pendingUiBytes_    = satAdd(pendingUiBytes_, uiCharge);
        const u64 totalWithPending = satAdd(satAdd(undoTotalBytes_, redoTotalBytes_),
                                            satAdd(pendingTotalBytes_, satAdd(reservedBytes_, externalBytes_)));
        const u64 uiWithPending    = satAdd(satAdd(undoUiBytes_, redoUiBytes_), pendingUiBytes_);
        if (totalWithPending > policy_.totalLimit || uiWithPending > policy_.uiLimit) {
            journal_.failed = true;
        }
    } else {
        undoTotalBytes_ = satAdd(undoTotalBytes_, bytes);
        undoUiBytes_    = satAdd(undoUiBytes_, uiCharge);
    }
    return seq;
}

bool JournalLedger::beginAtomic(u32 calls, u64 extraReserve) {
    if (!calls) return false;
    const u64 used = satAdd(satAdd(undoTotalBytes_, redoTotalBytes_), satAdd(reservedBytes_, externalBytes_));
    if (policy_.totalLimit < UINT64_MAX && satAdd(used, extraReserve) > policy_.totalLimit) return false;
    const u64 uiUsed = satAdd(undoUiBytes_, redoUiBytes_);
    if (policy_.uiLimit < UINT64_MAX && uiUsed > policy_.uiLimit) return false;
    // Do not pre-reserve untrusted call count directly; pass 0 to HistoryJournal::begin as before.
    if (!journal_.begin(0u, policy_.totalLimit, std::min(used, policy_.totalLimit))) return false;
    pendingTotalBytes_ = 0u;
    pendingUiBytes_    = 0u;
    return true;
}

int64_t JournalLedger::commitAtomic(u64 scratchBytes) {
    const u64 used = satAdd(satAdd(undoTotalBytes_, redoTotalBytes_),
                            satAdd(pendingTotalBytes_, satAdd(reservedBytes_, externalBytes_)));
    if (policy_.totalLimit < UINT64_MAX && (used > policy_.totalLimit || scratchBytes > policy_.totalLimit - used)) {
        return -1;
    }
    if (!journal_.prepareCommit(0u, 0u)) return -1;
    const u64 nextUi = satAdd(undoUiBytes_, pendingUiBytes_);
    if (policy_.uiLimit < UINT64_MAX && nextUi > policy_.uiLimit) return -1;
    const size_t count = journal_.pending().size();
    if (!count) {
        journal_.close();
        pendingTotalBytes_ = 0u;
        pendingUiBytes_    = 0u;
        return 0;
    }
    LedgerEntry combined{};
    combined.atomic     = true;
    combined.totalBytes = pendingTotalBytes_;
    combined.uiBytes    = pendingUiBytes_;
    if (count > 1u) combined.ops.reserve(count);
    journal_.combine(combined);
    pendingTotalBytes_ = 0u;
    pendingUiBytes_    = 0u;
    const u64 addTotal = combined.totalBytes;
    const u64 addUi    = combined.uiBytes;
    journal_.append(std::move(combined), [&](const auto&) {
        redoTotalBytes_ = 0u;
        redoUiBytes_    = 0u;
    });
    undoTotalBytes_ = satAdd(undoTotalBytes_, addTotal);
    undoUiBytes_    = satAdd(undoUiBytes_, addUi);
    return static_cast<int64_t>(count);
}

bool JournalLedger::cancelAtomic() {
    if (!journal_.recording()) return false;
    journal_.close();
    pendingTotalBytes_ = 0u;
    pendingUiBytes_    = 0u;
    return true;
}

void JournalLedger::clear() {
    journal_.clear();
    undoTotalBytes_ = redoTotalBytes_ = pendingTotalBytes_ = 0u;
    undoUiBytes_    = redoUiBytes_    = pendingUiBytes_    = 0u;
}

bool JournalLedger::plan(bool back, size_t recover, std::vector<LedgerPlanStep>& outSteps,
                         u64& outSerial, u64& outGroup) {
    outSteps.clear();
    outSerial = 0u;
    outGroup  = 0u;
    const bool rollback = journal_.recording();
    if (rollback && (!back || recover)) return false;
    const auto order = rollback ? journal_.rollback() : journal_.plan(back, recover);
    if (!order.count) return recover == 0u;
    const auto* entry = rollback ? &journal_.pending().front() : journal_.head(back);
    outSerial = entry->seq;
    outGroup  = (rollback || entry->atomic) ? outSerial : 0u;
    if (!rollback && !recover) journal_.reserveInverse(back);
    outSteps.reserve(order.count);
    for (size_t i = 0u; i < order.count; ++i) {
        const size_t idx = order.index(i);
        const auto& op = rollback ? journal_.pending()[idx].ops.front() : entry->ops[idx];
        const u8 lane = (op.storage == HistoryStorage::Ui) ? 0u
                      : (op.storage == HistoryStorage::Geometry && order.undo) ? 2u : 1u;
        outSteps.push_back({op.id, lane});
    }
    return true;
}

bool JournalLedger::admitTransfer(bool /*back*/, u64 incomingUiBytes, u64 fixedBytes) const noexcept {
    if (policy_.totalLimit < UINT64_MAX && fixedBytes > policy_.totalLimit) return false;
    const u64 remTotal = (policy_.totalLimit < UINT64_MAX) ? (policy_.totalLimit - fixedBytes) : UINT64_MAX;
    const u64 capacity = std::min(policy_.uiLimit, remTotal);
    return historyCut({1u, 1u}, {0u, 0u}, incomingUiBytes, capacity).action != HistoryAction::Blocked;
}

bool JournalLedger::complete(bool back, u64 serial) {
    const auto* top = journal_.head(back);
    if (!top || top->seq != serial) return false;
    const u64 movedTotal = top->totalBytes;
    const u64 movedUi    = top->uiBytes;
    if (!journal_.complete(back, serial)) return false;
    if (back) {
        undoTotalBytes_ = undoTotalBytes_ > movedTotal ? undoTotalBytes_ - movedTotal : 0u;
        undoUiBytes_    = undoUiBytes_ > movedUi ? undoUiBytes_ - movedUi : 0u;
        redoTotalBytes_ = satAdd(redoTotalBytes_, movedTotal);
        redoUiBytes_    = satAdd(redoUiBytes_, movedUi);
    } else {
        redoTotalBytes_ = redoTotalBytes_ > movedTotal ? redoTotalBytes_ - movedTotal : 0u;
        redoUiBytes_    = redoUiBytes_ > movedUi ? redoUiBytes_ - movedUi : 0u;
        undoTotalBytes_ = satAdd(undoTotalBytes_, movedTotal);
        undoUiBytes_    = satAdd(undoUiBytes_, movedUi);
    }
    return true;
}

u64 JournalLedger::retireById(bool back, u64 id) {
    if (!id || journal_.recording()) return 0u;
    const auto& branch = journal_.branch(back);
    size_t count = 0u;
    for (const auto& entry : branch) {
        ++count;
        if (id < entry.seq || entry.ops.empty() || id > entry.ops.back().id) continue;
        const u64 through = back ? entry.ops.back().id : entry.seq;
        journal_.retire(back, count);
        recomputeTotals();
        return through;
    }
    return 0u;
}

bool JournalLedger::joinSnapshots(u64 id) {
    const size_t i = journal_.since(id);
    auto& branch = journal_.branch(true);
    if (i + 2u != branch.size() || branch[i].seq != id || branch[i + 1u].seq != id + 1u ||
        branch[i].label() != HistoryStorage::Ui || branch[i + 1u].label() != HistoryStorage::Ui) {
        return false;
    }
    // Preserve the original before-image's byte charge (host pops the newer snapshot).
    const u64 keptTotal = branch[branch.size() - 2u].totalBytes;
    const u64 keptUi    = branch[branch.size() - 2u].uiBytes;
    const u64 dropTotal = branch.back().totalBytes;
    const u64 dropUi    = branch.back().uiBytes;
    branch.back().totalBytes = keptTotal;
    branch.back().uiBytes    = keptUi;
    branch.erase(branch.end() - 2);
    undoTotalBytes_ = undoTotalBytes_ > dropTotal ? undoTotalBytes_ - dropTotal : 0u;
    undoUiBytes_    = undoUiBytes_ > dropUi ? undoUiBytes_ - dropUi : 0u;
    return true;
}

u64 JournalLedger::keepRedoUiCount() const noexcept {
    for (const auto& entry : std::views::reverse(journal_.branch(false))) {
        u64 n = 0u;
        for (const auto& op : entry.ops) {
            if (op.storage == HistoryStorage::Ui) ++n;
        }
        if (n) return n;
    }
    return 0u;
}

u32 JournalLedger::keepRedoEntryCount() const noexcept {
    const auto& redo = journal_.branch(false);
    u32 suffix = 0u;
    for (auto it = redo.rbegin(); it != redo.rend(); ++it) {
        ++suffix;
        for (const auto& op : it->ops) {
            if (op.storage == HistoryStorage::Ui) return suffix;
        }
    }
    return 0u;
}

bool JournalLedger::dropRedo() {
    if (journal_.recording()) return false;
    journal_.forgetRedo();
    redoTotalBytes_ = 0u;
    redoUiBytes_    = 0u;
    return true;
}

bool JournalLedger::updateEntryBytes(bool back, u64 seq, u64 newTotalBytes, u64 newUiBytes) {
    if (!seq) return false;
    auto& branch = journal_.branch(back);
    for (auto& e : std::views::reverse(branch)) {
        if (e.seq == seq) {
            e.totalBytes = newTotalBytes;
            e.uiBytes    = newUiBytes;
            recomputeTotals();
            return true;
        }
    }
    return false;
}

void JournalLedger::trim(u32 keepUndo, u32 keepRedo, u64 externalBytes, u64 reservedBytes,
                         std::vector<EvictionCut>& outCuts) {
    outCuts.clear();
    if (journal_.recording()) return;
    externalBytes_ = externalBytes;
    reservedBytes_ = reservedBytes;

    for (;;) {
        const u64 curTotal = satAdd(satAdd(undoTotalBytes_, redoTotalBytes_), satAdd(externalBytes_, reservedBytes_));
        const u64 curUi    = satAdd(undoUiBytes_, redoUiBytes_);
        const bool overTotal = policy_.totalLimit < UINT64_MAX && curTotal > policy_.totalLimit;
        const bool overUi    = policy_.uiLimit < UINT64_MAX && curUi > policy_.uiLimit;
        if (!overTotal && !overUi) break;

        const u64 bytesForCut = overTotal ? curTotal : curUi;
        const u64 limitForCut = overTotal ? policy_.totalLimit : policy_.uiLimit;
        const auto cut = historyCut({journal_.depth(true), keepUndo},
                                    {journal_.depth(false), keepRedo},
                                    bytesForCut, limitForCut);
        if (cut.action == HistoryAction::Keep || cut.action == HistoryAction::Blocked) break;

        const bool fromUndo = (cut.action == HistoryAction::RetireUndo);
        const auto& stack = journal_.branch(fromUndo);
        std::vector<u64> weights;
        weights.reserve(cut.available);
        for (size_t i = 0u; i < cut.available; ++i) {
            weights.push_back(overTotal ? stack[i].totalBytes : stack[i].uiBytes);
        }
        const size_t n = computeBudgetEvictionPrefix(weights, cut.available, cut.count,
                                                     bytesForCut, limitForCut, policy_.hysteresisDenom);
        if (n == 0u) break;
        const auto& lastVictim = stack[n - 1u];
        const u64 through = fromUndo
            ? (lastVictim.ops.empty() ? lastVictim.seq : lastVictim.ops.back().id)
            : lastVictim.seq;
        journal_.retire(fromUndo, n);
        recomputeTotals();
        outCuts.push_back({fromUndo, through, static_cast<u32>(n)});
    }
}

// =============================================================================
// Portable Batch FrameValue Path Resolver
// =============================================================================

const hash::FrameValue* resolveCompiledPath(const hash::FrameValue& root,
                                            std::string_view fullRef,
                                            std::span<const BatchPathSegment> segments,
                                            hash::FrameValue& scratch,
                                            const FrameValueRowView* lazyRows) {
    const hash::FrameValue* ptr = &root;
    for (const BatchPathSegment& seg : segments) {
        if (!ptr) return nullptr;
        if (lazyRows && lazyRows->resolve) ptr = lazyRows->resolve(ptr);
        if (!ptr) return nullptr;
        if (seg.offset > fullRef.size() || seg.length > fullRef.size() - seg.offset) return nullptr;
        const std::string_view token = fullRef.substr(seg.offset, seg.length);
        if (ptr->kind == hash::FrameValue::Kind::Object) {
            if (lazyRows && lazyRows->readObjectKey && lazyRows->readObjectKey(ptr, token, scratch)) {
                ptr = &scratch;
            } else {
                ptr = ptr->findKey(token);
            }
        } else if (ptr->kind == hash::FrameValue::Kind::Array) {
            if ((seg.flags & kBatchSegValidArrayIndex) == 0u) return nullptr;
            const size_t idx = static_cast<size_t>(seg.arrayIndex);
            if (lazyRows && lazyRows->readArrayItem && lazyRows->readArrayItem(ptr, idx, scratch)) {
                ptr = &scratch;
            } else if (idx < ptr->arrayVal.size()) {
                ptr = &ptr->arrayVal[idx];
            } else {
                return nullptr;
            }
        } else {
            return nullptr;
        }
    }
    return (ptr && lazyRows && lazyRows->resolve) ? lazyRows->resolve(ptr) : ptr;
}

const char* statusCode(Status st) noexcept {
    switch (st) {
    case Status::Ok:
    case Status::NoOp:
        return nullptr;
    case Status::HistoryConflict:
        return "HISTORY_CONFLICT";
    case Status::BudgetExceeded:
        return "HISTORY_BUDGET";
    case Status::InvalidInput:
    default:
        return "INVALID_ARGUMENT";
    }
}

const char* statusMessage(Status st) noexcept {
    switch (st) {
    case Status::Ok:
        return "";
    case Status::NoOp:
        return "Unchanged";
    case Status::HistoryConflict:
        return "History no longer matches this document";
    case Status::BudgetExceeded:
        return "The complete history inverse exceeds the RAM budget.";
    case Status::InvalidInput:
    default:
        return "Invalid history record";
    }
}

} // namespace frame::editor::history
