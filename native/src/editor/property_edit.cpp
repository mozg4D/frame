#include "editor/property_edit.hpp"

#include "editor/fields_contract.hpp"

#include <cstring>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace frame::editor::property {

namespace {

void appendU32(std::vector<u8>& out, u32 v) {
    const size_t at = out.size();
    out.resize(at + sizeof(u32));
    std::memcpy(out.data() + at, &v, sizeof(u32));
}

bool readU32(std::span<const u8> bytes, size_t& cursor, u32& v) {
    if (cursor > bytes.size() || bytes.size() - cursor < sizeof(u32)) return false;
    std::memcpy(&v, bytes.data() + cursor, sizeof(u32));
    cursor += sizeof(u32);
    return true;
}

} // namespace

u32 PropertyBatch::summaryMask() const noexcept {
    u32 mask = 0;
    for (const auto& edit : edits) mask |= edit.mask;
    return mask;
}

u64 PropertyBatch::heapBytes() const noexcept {
    u64 total = static_cast<u64>(edits.capacity()) * sizeof(PropertyEdit);
    for (const auto& edit : edits) {
        if (edit.beforeName.capacity() > 15u) total += edit.beforeName.capacity() + 1u;
        if (edit.afterName.capacity() > 15u) total += edit.afterName.capacity() + 1u;
    }
    return total;
}

PlanStatus planPropertyEdits(std::span<const PropertyRequest> requests, PropertyBatch& out) {
    out.edits.clear();
    if (requests.empty()) return PlanStatus::Ok;

    struct Merged {
        Guid128 owner{};
        u32 beforeFlags = 0;
        u32 mask = 0;
        u32 afterFlags = 0;
        u64 enabledOrder = 0;
        std::string_view beforeName;
        std::string_view afterName;
    };

    std::vector<Merged> merged;
    merged.reserve(requests.size());
    std::unordered_map<Guid128, size_t, Guid128Hash> byOwner;
    if (requests.size() > 8u) byOwner.reserve(requests.size());

    u64 enableSeq = 0u;
    for (const auto& req : requests) {
        if (!req.owner.isValid()) return PlanStatus::InvalidInput;
        if ((req.beforeFlags & ~(kFlagMask | Camera)) != 0u) return PlanStatus::InvalidInput;
        if ((req.mask & ~kEditMask) != 0u) return PlanStatus::InvalidInput;
        if ((req.afterFlags & ~kFlagMask) != 0u) return PlanStatus::InvalidInput;
        if (req.mask & Name) {
            if (!fields::validateNativeNameUtf8(req.afterName)) return PlanStatus::InvalidName;
            if (!fields::validateNativeNameUtf8(req.beforeName)) return PlanStatus::InvalidInput;
        }

        size_t idx = merged.size();
        if (requests.size() > 8u) {
            auto [it, inserted] = byOwner.try_emplace(req.owner, idx);
            idx = it->second;
        } else {
            for (size_t i = 0; i < merged.size(); ++i) {
                if (merged[i].owner == req.owner) { idx = i; break; }
            }
        }

        if (idx == merged.size()) {
            Merged row{};
            row.owner       = req.owner;
            row.beforeFlags = req.beforeFlags;
            row.mask        = req.mask;
            row.afterFlags  = (req.beforeFlags & kFlagMask & ~(req.mask & kFlagMask)) |
                              (req.afterFlags & req.mask & kFlagMask);
            row.beforeName  = req.beforeName;
            row.afterName   = (req.mask & Name) ? req.afterName : req.beforeName;
            merged.push_back(row);
        } else {
            auto& row = merged[idx];
            if ((row.beforeFlags & Camera) != (req.beforeFlags & Camera)) return PlanStatus::InvalidInput;
            const u32 fm = req.mask & kFlagMask;
            const bool hadName = (row.mask & Name) != 0u;
            row.mask |= req.mask;
            row.afterFlags = (row.afterFlags & ~fm) | (req.afterFlags & fm);
            if (req.mask & Name) {
                if (!hadName) row.beforeName = req.beforeName;
                row.afterName = req.afterName;
            }
        }

        if ((req.beforeFlags & Camera) && (req.mask & Enabled)) {
            merged[idx].enabledOrder = (req.afterFlags & Enabled) ? ++enableSeq : 0u;
        }
    }

    // Resolve competing Camera ownership after coalescing duplicate owners so
    // turning off a later camera never masks an earlier camera that remains on.
    Guid128 winningCamera{};
    u64 winningOrder = 0u;
    for (const auto& row : merged) {
        if ((row.beforeFlags & Camera) && row.enabledOrder > winningOrder) {
            winningOrder  = row.enabledOrder;
            winningCamera = row.owner;
        }
    }

    if (winningCamera.isValid()) {
        for (auto& row : merged) {
            if (!(row.beforeFlags & Camera)) continue;
            row.mask |= Enabled;
            if (row.owner == winningCamera) row.afterFlags |= Enabled;
            else row.afterFlags &= ~Enabled;
        }
    }

    out.edits.reserve(merged.size());
    for (const auto& row : merged) {
        const u32 diffFlags = (row.beforeFlags ^ row.afterFlags) & row.mask & kFlagMask;
        const u32 diffName  = ((row.mask & Name) && row.beforeName != row.afterName) ? Name : 0u;
        const u32 diffMask  = diffFlags | diffName;
        if (!diffMask) continue;

        PropertyEdit edit{};
        edit.owner       = row.owner;
        edit.mask        = diffMask;
        edit.beforeFlags = row.beforeFlags & diffFlags;
        edit.afterFlags  = row.afterFlags & diffFlags;
        if (diffName) {
            edit.beforeName = std::string(row.beforeName);
            edit.afterName  = std::string(row.afterName);
        }
        out.edits.push_back(std::move(edit));
    }
    return PlanStatus::Ok;
}

bool validPropertyEdit(const PropertyEdit& edit) {
    if (!edit.owner.isValid()) return false;
    if (!edit.mask || (edit.mask & ~kEditMask) != 0u) return false;
    const u32 fm = edit.mask & kFlagMask;
    if ((edit.beforeFlags & ~fm) != 0u || (edit.afterFlags & ~fm) != 0u) return false;
    if (((edit.beforeFlags ^ edit.afterFlags) & fm) != fm) return false;
    if (edit.mask & Name) {
        if (edit.beforeName == edit.afterName) return false;
        if (!fields::validateNativeNameUtf8(edit.beforeName) ||
            !fields::validateNativeNameUtf8(edit.afterName)) return false;
    } else if (!edit.beforeName.empty() || !edit.afterName.empty()) {
        return false;
    }
    return true;
}

bool resolvePropertyEdit(const PropertyEdit& edit, const PropertyState& current,
                         bool inverse, PropertyTarget& target) {
    if (!validPropertyEdit(edit)) return false;
    if ((current.flags & ~(kFlagMask | Camera)) != 0u) return false;
    const u32 fm = edit.mask & kFlagMask;
    const u32 expectedFlags = inverse ? edit.afterFlags : edit.beforeFlags;
    const u32 nextFlags     = inverse ? edit.beforeFlags : edit.afterFlags;
    if ((current.flags & fm) != expectedFlags) return false;
    if (edit.mask & Name) {
        const std::string_view expectedName = inverse ? std::string_view(edit.afterName) : std::string_view(edit.beforeName);
        if (current.name != expectedName) return false;
        target.name = inverse ? std::string_view(edit.beforeName) : std::string_view(edit.afterName);
    } else {
        target.name = {};
    }
    target.owner = edit.owner;
    target.mask  = edit.mask;
    target.flags = nextFlags;
    return true;
}

bool finishPropertyPaint(bool enable, std::span<const PaintRow> rows,
                         bool commit, PropertyBatch& out) {
    out.edits.clear();
    if (rows.empty()) return true;

    std::unordered_set<Guid128, Guid128Hash> seen;
    if (rows.size() > 8u) seen.reserve(rows.size());
    std::vector<Guid128> smallSeen;
    if (rows.size() <= 8u) smallSeen.reserve(rows.size());

    const u32 bit = enable ? Enabled : Visible;
    out.edits.reserve(rows.size());
    for (const auto& row : rows) {
        const Guid128 owner = row.owner;
        if (!owner.isValid()) { out.edits.clear(); return false; }
        bool fresh = true;
        if (rows.size() > 8u) {
            fresh = seen.insert(owner).second;
        } else {
            for (const Guid128& prev : smallSeen) {
                if (prev == owner) { fresh = false; break; }
            }
            if (fresh) smallSeen.push_back(owner);
        }
        if (!fresh) continue;

        if (row.before == row.current) continue;

        PropertyEdit edit{};
        edit.owner       = owner;
        edit.mask        = bit;
        edit.beforeFlags = (commit ? row.before : row.current) ? bit : 0u;
        edit.afterFlags  = (commit ? row.current : row.before) ? bit : 0u;
        out.edits.push_back(std::move(edit));
    }
    return true;
}

bool encodePropertyBatch(const PropertyBatch& batch, std::vector<u8>& out) {
    out.clear();
    if (batch.edits.empty() || batch.edits.size() > (std::numeric_limits<u32>::max() - 12u) / 28u)
        return false;

    u32 summary = 0;
    u64 nameBytes = 0;
    std::unordered_set<Guid128, Guid128Hash> seen;
    if (batch.edits.size() > 8u) seen.reserve(batch.edits.size());

    for (size_t i = 0; i < batch.edits.size(); ++i) {
        const auto& edit = batch.edits[i];
        if (!validPropertyEdit(edit)) return false;
        if (batch.edits.size() > 8u) {
            if (!seen.insert(edit.owner).second) return false;
        } else {
            for (size_t j = 0; j < i; ++j) {
                if (batch.edits[j].owner == edit.owner) return false;
            }
        }
        summary |= edit.mask;
        if (edit.mask & Name) {
            if (edit.beforeName.size() > std::numeric_limits<u32>::max() ||
                edit.afterName.size() > std::numeric_limits<u32>::max()) return false;
            nameBytes += static_cast<u64>(edit.beforeName.size()) + static_cast<u64>(edit.afterName.size());
        }
    }

    const u64 tableBytes = 12ull + static_cast<u64>(batch.edits.size()) * 28ull;
    if (nameBytes > std::numeric_limits<u32>::max() - tableBytes) return false;

    out.reserve(static_cast<size_t>(tableBytes + nameBytes));
    appendU32(out, kBatchMagic);
    appendU32(out, summary);
    appendU32(out, static_cast<u32>(batch.edits.size()));

    for (const auto& edit : batch.edits) {
        const size_t at = out.size();
        out.resize(at + 16u);
        edit.owner.toWireBytes(out.data() + at);
    }
    for (const auto& edit : batch.edits) {
        const u32 packed = (edit.mask & 0xFFu) | ((edit.beforeFlags & 0xFFu) << 8u) |
                           ((edit.afterFlags & 0xFFu) << 16u);
        appendU32(out, packed);
        appendU32(out, (edit.mask & Name) ? static_cast<u32>(edit.beforeName.size()) : 0u);
        appendU32(out, (edit.mask & Name) ? static_cast<u32>(edit.afterName.size()) : 0u);
    }
    for (const auto& edit : batch.edits) {
        if (!(edit.mask & Name)) continue;
        out.insert(out.end(), edit.beforeName.begin(), edit.beforeName.end());
        out.insert(out.end(), edit.afterName.begin(), edit.afterName.end());
    }
    return true;
}

bool decodePropertyBatch(std::span<const u8> bytes, PropertyBatch& out) {
    out.edits.clear();
    size_t cursor = 0;
    u32 magic = 0, summary = 0, count = 0;
    if (!readU32(bytes, cursor, magic) || magic != kBatchMagic) return false;
    if (!readU32(bytes, cursor, summary) || (summary & ~kEditMask) != 0u || summary == 0u) return false;
    if (!readU32(bytes, cursor, count) || count == 0u) return false;

    const u64 tableBytes = static_cast<u64>(count) * 28ull;
    if (tableBytes > bytes.size() - cursor) return false;

    const size_t ownersOffset  = cursor;
    const size_t recordsOffset = ownersOffset + static_cast<size_t>(count) * 16u;
    size_t nameCursor          = recordsOffset + static_cast<size_t>(count) * 12u;

    out.edits.reserve(count);
    std::unordered_set<Guid128, Guid128Hash> seen;
    if (count > 8u) seen.reserve(count);

    u32 computedSummary = 0;
    size_t recCursor = recordsOffset;
    for (u32 i = 0; i < count; ++i) {
        PropertyEdit edit{};
        edit.owner = Guid128::fromWireBytes(bytes.data() + ownersOffset + static_cast<size_t>(i) * 16u);

        u32 packed = 0, beforeLen = 0, afterLen = 0;
        if (!readU32(bytes, recCursor, packed) ||
            !readU32(bytes, recCursor, beforeLen) ||
            !readU32(bytes, recCursor, afterLen)) {
            out.edits.clear();
            return false;
        }
        if ((packed >> 24u) != 0u) { out.edits.clear(); return false; }

        edit.mask        = packed & 0xFFu;
        edit.beforeFlags = (packed >> 8u) & 0xFFu;
        edit.afterFlags  = (packed >> 16u) & 0xFFu;

        if (edit.mask & Name) {
            const u64 need = static_cast<u64>(beforeLen) + static_cast<u64>(afterLen);
            if (need > bytes.size() - nameCursor) { out.edits.clear(); return false; }
            edit.beforeName.assign(reinterpret_cast<const char*>(bytes.data() + nameCursor), beforeLen);
            nameCursor += beforeLen;
            edit.afterName.assign(reinterpret_cast<const char*>(bytes.data() + nameCursor), afterLen);
            nameCursor += afterLen;
        } else if (beforeLen != 0u || afterLen != 0u) {
            out.edits.clear();
            return false;
        }

        if (!validPropertyEdit(edit)) { out.edits.clear(); return false; }
        if (count > 8u) {
            if (!seen.insert(edit.owner).second) { out.edits.clear(); return false; }
        } else {
            for (u32 j = 0; j < i; ++j) {
                if (out.edits[j].owner == edit.owner) { out.edits.clear(); return false; }
            }
        }
        computedSummary |= edit.mask;
        out.edits.push_back(std::move(edit));
    }

    if (nameCursor != bytes.size() || computedSummary != summary) {
        out.edits.clear();
        return false;
    }
    return true;
}

} // namespace frame::editor::property
